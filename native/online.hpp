#pragma once
#include "packages.hpp"

// GitHub's /latest excludes prereleases. Read published releases explicitly.
static Json releaseCatalog(const Json &release, const Json &catalog) {
    require(!release.value("draft", true), "Release is not published");
    require(catalog.is_object() && catalog.value("schema", 0) == 1 &&
                catalog.contains("packages") && catalog.at("packages").is_array(), "Invalid online catalog");
    Json result = catalog;
    for (auto &p : result["packages"]) {
        const auto filename = p.at("url").get<Str>();
        require(filename.find('/') == Str::npos && filename.find('\\') == Str::npos,
                "Release catalog must reference adjacent ZIP assets");
        bool found = false;
        for (const auto &asset : release.at("assets")) {
            if (asset.at("name") != filename) continue;
            require(asset.at("size") == p.at("bytes") && asset.value("state", "") == "uploaded",
                    "Release asset size mismatch: " + filename);
            const auto url = asset.at("browser_download_url").get<Str>();
            require(url.rfind("https://github.com/VLPLAY-Games/Zephyra-Engine/releases/download/", 0) == 0,
                    "Untrusted release asset URL");
            p["url"] = url;
            p["test_only"] = release.value("prerelease", false);
            p["release"] = release.at("tag_name");
            found = true;
            break;
        }
        require(found, "Release is missing " + filename);
    }
    return result;
}
static Json onlineCatalog(StarterJob &job) {
    auto request = [&](const Str &host, const Str &path) {
        require(!job.cancel, "Cancelled");
        job.received = 0;
        std::ostringstream stream;
        Transfer transfer{job, stream, 2097152, host, path};
        const bool fetched = fetch(transfer);
        require(fetched, "Cannot refresh " + host + path + ": " +
                    (transfer.error.empty() ? "connection or TLS failure" : transfer.error));
        return Json::parse(stream.str());
    };
    Str error;
    try {
        const auto releases = request("api.github.com", "/repos/VLPLAY-Games/Zephyra-Engine/releases?per_page=20");
        require(releases.is_array(), "Invalid GitHub release response");
        for (const auto &release : releases) {
            if (release.value("draft", true)) continue;
            for (const auto &asset : release.at("assets")) {
                if (asset.at("name") != "index.json") continue;
                auto url = asset.at("browser_download_url").get<Str>();
                const Str prefix = "https://github.com";
                require(url.rfind(prefix + "/VLPLAY-Games/Zephyra-Engine/releases/download/", 0) == 0,
                        "Untrusted release catalog URL");
                return releaseCatalog(release, request("github.com", url.substr(prefix.size())));
            }
        }
        error = "No published engine release contains index.json";
    } catch (const std::exception &e) { error = e.what(); }
    require(!job.cancel, "Cancelled");
    for (const auto &endpoint : {std::pair<Str,Str>{"raw.githubusercontent.com", "/VLPLAY-Games/zephyra-hub/main/docs/index.json"},
                                 std::pair<Str,Str>{"vlplay-games.github.io", "/zephyra-hub/index.json"}}) {
        require(!job.cancel, "Cancelled");
        try {
            auto catalog = request(endpoint.first, endpoint.second);
            require(catalog.value("schema", 0) == 1 && catalog.at("packages").is_array(), "Invalid mirror catalog");
            for (const auto &p : catalog.at("packages"))
                require(p.at("url").get<Str>().rfind("https://github.com/VLPLAY-Games/", 0) == 0,
                        "Online catalog contains a local path");
            return catalog;
        } catch (const std::exception &e) { error += "; " + Str(e.what()); }
    }
    throw std::runtime_error(error + ". Existing catalog retained; retry or open a local catalog.");

}
static void testReleaseCatalog() {
    Json release{{"draft", false}, {"prerelease", true}, {"tag_name", "test-fixture"},
        {"assets", Json::array({{{"name", "engine.zip"}, {"size", 42}, {"state", "uploaded"},
          {"browser_download_url", "https://github.com/VLPLAY-Games/Zephyra-Engine/releases/download/test-fixture/engine.zip"}}})}};
    Json source{{"schema",1},{"packages",Json::array({{{"url","engine.zip"},{"bytes",42}}})}};
    auto result = releaseCatalog(release, source);
    require(result["packages"][0]["test_only"] == true && source["packages"][0]["url"] == "engine.zip",
            "Prerelease normalization or source preservation failed");
    auto rejected = [&](Json r, Json c) { bool bad=false; try { releaseCatalog(r,c); } catch (...) { bad=true; }
        require(bad, "Invalid release catalog accepted"); };
    auto bad=release; bad["assets"][0]["size"]=43; rejected(bad,source);
    bad=release; bad["draft"]=true; rejected(bad,source);
    bad=release; bad["assets"]=Json::array(); rejected(bad,source);
    bad=release; bad["assets"][0]["browser_download_url"]="https://example.com/engine.zip"; rejected(bad,source);
    source["packages"][0]["url"]="../engine.zip"; rejected(release,source);
}
