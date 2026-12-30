#pragma once
#include "starter.cpp"
#include <array>
#include <nlohmann/json.hpp>
#include <set>
using Json = nlohmann::json;
using Str = std::string;
using Path = fs::path;
#ifdef _WIN32
constexpr auto hostId = "windows-x64";
constexpr auto suffix = ".exe";
#else
constexpr auto hostId = "linux-x64";
constexpr auto suffix = "";
#endif
static void require(bool valid, const Str &why) {
    if (!valid)
        throw std::runtime_error(why);
}
static Json readJson(const Path &p) {
    std::ifstream in(p);
    if (!in)
        return Json::object();
    auto obj = Json::parse(in, nullptr, false);
    return obj.is_object() ? obj : Json::object();
}
static void writeJson(const Path &p, const Json &obj) {
    auto temp = p;
    temp += ".tmp-" + std::to_string(std::random_device{}());
    require(!fs::exists(temp) && !fs::is_symlink(temp), "Invalid temporary filename");
    std::ofstream out(temp);
    out << obj.dump(2);
    out.close();
    std::error_code ec;
    if(out) {
#ifdef _WIN32
        if(!MoveFileExW(temp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))ec=std::error_code(GetLastError(),std::system_category());
#else
        fs::rename(temp,p,ec);
#endif
    }
    if (!out || ec) {
        fs::remove(temp, ec);
        throw std::runtime_error("Cannot save " + p.u8string());
    }
}
static std::array<int, 3> version(const Str &v) {
    static const std::regex pattern(R"(^(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})$)");
    std::smatch m;
    require(std::regex_match(v, m, pattern), "Invalid version " + v);
    return {std::stoi(m[1]), std::stoi(m[2]), std::stoi(m[3])};
}
static Str lineOf(const Str &v) {
    version(v);
    return v.substr(0, v.rfind('.'));
}
static Str installed(const Path &p) { return readJson(p / ".hub.json").value("version", ""); }
static Path location(const Path &root, const Json &item, const Str &engine) {
    auto v = item.at("version").get<Str>();
    auto line = lineOf(v);
    require(item.at("host") == hostId, "Wrong host");
    if (item.at("kind") == "engine")
        return root / "engines" / line;
    if (item.at("kind") == "hub")
        return root / "hub" / v;
    auto target = item.at("target").get<Str>();
    if (item.at("kind") == "module") {
        static const std::set<Str> names{"core", "render", "audio", "physics", "ui", "editor", "player"};
        require(names.count(target) && engine == item.at("engine"), "Wrong module or engine");
#ifdef _WIN32
        auto name = "zephyra_" + target + ".dll";
#else
        auto name = "libzephyra_" + target + ".so";
#endif
        return root / "engines" / lineOf(engine) / name;
    }
    if(item.at("kind")=="aot") {
        require(target=="native" && hostId=="windows-x64" && lineOf(engine)==lineOf(item.at("engine")),"Incompatible native AOT kit");
        return root/"engines"/lineOf(engine)/"sdk/native/aot";
    }
    require(item.at("kind") == "toolchain" &&
                (target == "windows" || target == "linux" || target == "switch") &&
                lineOf(engine) == lineOf(item.at("engine")),
            "Incompatible plugin");
    return root / "engines" / lineOf(engine) / "sdk" / target;
}
struct Cleanup {
    Path p;
    ~Cleanup() {
        std::error_code ec;
        fs::remove_all(p, ec);
    }
};
static void extract(const Str &zip, const Path &stage, uint64_t limit, StarterJob &job) {
    auto get = [&](size_t i, int n) {
        unsigned x = 0;
        while (n)
            x = x * 256 + (unsigned char)zip.at(i + --n);
        return x;
    };
    require(zip.size() >= 22, "Short ZIP");
    size_t end = zip.size() - 22;
    require(get(end, 4) == 0x06054b50 && !get(end + 4, 4), "Unsupported ZIP footer");
    size_t pos = get(end + 16, 4);
    int count = get(end + 10, 2);
    require(count > 0 && pos + get(end + 12, 4) == end, "Bad ZIP directory");
    static const std::regex reserved("(con|prn|aux|nul|com[0-9]|lpt[0-9])([.].*)?", std::regex::icase);
    for (int i = 0; i < count; i++) {
        require(!job.cancel, "Cancelled");
        require(get(pos, 4) == 0x02014b50 && !(get(pos + 8, 2) & 1), "Invalid ZIP entry");
        unsigned method = get(pos + 10, 2), packed = get(pos + 20, 4), size = get(pos + 24, 4),
                 len = get(pos + 28, 2);
        unsigned mode = get(pos + 38, 4) >> 16;
        size_t at = get(pos + 42, 4);
        Str name = zip.substr(pos + 46, len);
        pos += 46 + len + get(pos + 30, 2) + get(pos + 32, 2);
        require(!name.empty() && name.front() != '/' && name.find_first_of("\\:") == Str::npos &&
                    name.find(char(0)) == Str::npos,
                "Unsafe ZIP name");
        if (name.back() == '/')
            continue;
        require((mode & 0170000) == 0 || (mode & 0170000) == 0100000, "Unsupported ZIP type");
        Path dest = stage;
        for (auto &part : fs::u8path(name)) {
            auto n = part.u8string();
            require(!n.empty() && n.back() != '.' && n.back() != ' ' && !std::regex_match(n, reserved),
                    "Unsafe ZIP path");
            dest /= part;
        }
        require(get(at, 4) == 0x04034b50 && size <= limit && size <= 256u * 1024 * 1024, "Invalid ZIP size");
        limit -= size;
        at += 30 + get(at + 26, 2) + get(at + 28, 2);
        require(at + packed <= end && !fs::exists(dest), "Invalid ZIP range or duplicate");
        auto data = zip.data() + at;
        Str raw(size, '\0');
        if (!method && size == packed)
            raw.assign(data, size);
        else
            require(method == 8 &&
                        stbi_zlib_decode_noheader_buffer(raw.data(), size, data, packed) == int(size),
                    "ZIP decode failed");
        fs::create_directories(dest.parent_path());
        std::ofstream f(dest, std::ios::binary);
        f.write(raw.data(), raw.size());
        f.close();
        require(bool(f), "Disk write failed");
#ifndef _WIN32
        if (mode & 0111)
            fs::permissions(dest, fs::perms::owner_exec, fs::perm_options::add);
#endif
    }
    require(pos == end, "Incomplete ZIP");
}
static bool checkLaunchers(const Path &dir) {
    for (auto name : {"zephyra_editor", "ZephyraPlayer"}) {
        auto exe = dir / (Str(name) + suffix);
        if (!fs::is_regular_file(exe) || fs::is_symlink(exe))
            return false;
#ifdef _WIN32
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        auto cmd = L"\"" + exe.wstring() + L"\" --verify-modules";
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            dir.c_str(), &si, &pi))
            return false;
        DWORD result = 1;
        if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0)
            GetExitCodeProcess(pi.hProcess, &result);
        else
            TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (result)
            return false;
#else
        auto child = fork();
        if (child < 0)
            return false;
        if (!child) {
            execl(exe.c_str(), exe.c_str(), "--verify-modules", nullptr);
            _exit(1);
        }
        int status = 0;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
            return false;
#endif
    }
    return true;
}
static void updateModule(const Path &dest, const Path &candidate) {
    Path prev = dest;
    prev += ".previous";
    Path temp = dest;
    temp += ".pending";
    require(fs::is_regular_file(candidate) && !fs::is_symlink(candidate) && fs::is_regular_file(dest) &&
                !fs::is_symlink(dest) && !fs::is_symlink(prev) && !fs::exists(temp),
            "Missing module or unresolved update");
    fs::rename(dest, temp);
    try {
        fs::rename(candidate, dest);
        require(checkLaunchers(dest.parent_path()), "Module verification failed");
        if (fs::exists(prev))
            fs::remove(prev);
        fs::rename(temp, prev);
    } catch (...) {
        if (fs::exists(dest))
            fs::rename(dest, candidate);
        fs::rename(temp, dest);
        throw;
    }
}
#include "recovery.hpp"
static void installPackage(const Path &root, const Path &catalog, Json item, Str engine, StarterJob &job) {
    LibraryLock guard(root);
    auto dest = location(root, item, engine);
    auto kind = item.at("kind").get<Str>();
    if (kind == "hub")
        require(version(item.at("version")) > version(HUB_VERSION), "Already up to date");
    if (kind == "module") {
        require(installed(dest.parent_path()) == engine &&
                    fs::is_regular_file(dest.parent_path() / "modules.abi"),
                "Requires a matching modular engine");
        std::ifstream marker(dest.parent_path() / "modules.abi");
        Str abi, extra;
        require((marker >> abi) && !(marker >> extra) && abi == std::to_string(item.value("abi", 1)),
                "Incompatible module ABI. Install the full engine package first.");
    }
    if (kind == "aot")
        require(installed(dest.parent_path().parent_path().parent_path()) == engine, "Install matching engine first");
    if (kind == "toolchain")
        require(installed(dest.parent_path().parent_path()) == engine, "Install matching engine first");
    auto url = item.at("url").get<Str>();
    Path file;
    std::unique_ptr<Cleanup> temp;
    if (url.rfind("https://", 0) == 0) {
        static const std::regex official(
            "https://github[.]com/VLPLAY-Games/(zephyra-hub|Zephyra-Engine|zephyra-assets)/releases/download/"
            "[a-zA-Z0-9._-]+/[a-zA-Z0-9._-]+[.]zip");
        require(std::regex_match(url, official), "Untrusted download URL");
        auto length = item.at("bytes").get<uint64_t>();
        require(length && length <= 256u * 1024 * 1024, "Invalid download size");
        auto dir = root / ("download-" + std::to_string(std::random_device{}()));
        require(fs::create_directory(dir), "Cannot create download directory");
        temp.reset(new Cleanup{dir});
        file = dir / "download.zip";
        for (int attempt = 0; attempt < 3; ++attempt) {
            job.received = 0;
            std::ofstream stream(file, std::ios::binary);
            Transfer t{job, stream, unsigned(length), "github.com",
                       url.substr(sizeof("https://github.com") - 1)};
            bool success = fetch(t);
            stream.close();
            require(!job.cancel, "Cancelled");
            if (success && stream && job.received == length)
                break;
            require(attempt < 2, "Download failed. Retry or choose a local catalog.");
        }
    } else {
        require(catalog != root / "online.json" && std::regex_match(url, std::regex("[a-zA-Z0-9._-]+[.]zip")),
                "Use a trusted local package catalog");
        file = catalog.parent_path() / url;
    }
    auto digest = item.at("sha256").get<Str>();
    require(digest.size() == 64 && fs::file_size(file) == item.at("bytes").get<uint64_t>(),
            "Invalid package metadata");
    Str bytes;
    auto failure = sdk_check(file, digest.c_str(), &bytes);
    require(failure.empty(), failure);
    auto limit = item.at("unpacked").get<uint64_t>();
    auto parent = dest.parent_path();
    fs::create_directories(parent);
    require(limit && limit <= 8589934592ULL && fs::space(parent).available >= limit,
            "Insufficient disk space");
    Path lock = parent / (dest.filename().string() + ".lock");
    require(fs::create_directory(lock), "Install in progress");
    Cleanup unlock{lock};
    writeJson(lock / ".hub-stage", Json::object());
    auto stage = lock / "stage";
    fs::create_directory(stage);
    extract(bytes, stage, limit, job);
    if (kind == "module") {
        require(!job.cancel, "Cancelled");
        updateModule(dest, stage / dest.filename());
        return;
    }
    if (kind == "engine" && fs::exists(stage / "modules.abi"))
        require(checkLaunchers(stage), "Invalid modular package");
    auto entry = kind == "engine" ? Str("zephyra_editor") + suffix
                 : kind == "hub"  ? Str("zephyra-hub") + suffix
                                  : kind == "aot" ? "kit.manifest" : "player.manifest";
    require(fs::is_regular_file(stage / entry) && !fs::exists(stage / ".hub.json"),
            "Invalid package contents");
    writeJson(stage / ".hub.json", item);
    Path backup = parent / (dest.filename().string() + ".previous");
    require(!job.cancel && !fs::is_symlink(dest) && !fs::is_symlink(backup),
            "Cancelled or unsafe destination");
    if (!fs::exists(dest) && !installed(backup).empty())
        fs::rename(backup, dest);
    bool old = fs::exists(dest);
    if (old) {
        auto previous = installed(dest);
        require(!previous.empty(), "Unmanaged destination");
        require(version(previous) <= version(item.at("version")), "Use rollback to downgrade");
        if (fs::exists(backup)) {
            require(!installed(backup).empty(), "Unmanaged backup");
            fs::remove_all(backup);
        }
        fs::rename(dest, backup);
    }
    try {
        fs::rename(stage, dest);
    } catch (...) {
        if (old)
            fs::rename(backup, dest);
        throw;
    }
}
