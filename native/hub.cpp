#include "content_search.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "backends/imgui_impl_opengl3.h"
#include "editor.h"
#include "online.hpp"
#include "dialogs.hpp"
#include "project_association.h"
#include "window_chrome.h"
#include "console_log.h"
#include "zephyra/gl.h"
#include <iomanip>
namespace ui = ImGui;
static Path env(const char *key, Path fallback = {}) {
    const char *v = getenv(key);
    return v && *v ? fs::u8path(v) : fallback;
}
static void launch(const Path &path, const Str &arg, const Str &target = {}) {
    require(fs::is_regular_file(path), "Missing " + path.u8string());
#ifdef _WIN32
    auto cmd = L"\"" + path.wstring() + L"\"";
    if (!arg.empty()) cmd += L" \"" + fs::u8path(arg).wstring() + L"\"";
    if (!target.empty()) cmd += L" \"" + fs::u8path(target).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           path.parent_path().c_str(), &si, &pi),
            "Launch failed");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    auto pid = fork();
    require(pid >= 0, "Launch failed");
    if (!pid) {
        if (chdir(path.parent_path().c_str()))
            _exit(1);
        execl(path.c_str(), path.c_str(), arg.empty() ? nullptr : arg.c_str(), target.empty() ? nullptr : target.c_str(), nullptr);
        _exit(1);
    }
#endif
}
struct ProjectEntry {
    Path folder;
    Str name, engine;
};
static ProjectEntry readProject(Path dir) {
    if(fs::is_regular_file(dir) && dir.extension()==".zproject") dir=dir.parent_path();
    ProjectEntry p{dir, dir.filename().u8string(), ""};
    int count = 0;
    for (auto &e : fs::directory_iterator(dir))
        if (e.path().extension() == ".zproject") {
            std::ifstream in(e.path());
            Str key;
            int fmt = 0;
            in >> key >> fmt;
            require(key == "ZPROJECT" && fmt == 1, "Invalid project");
            while (in >> key) {
                if (key == "name")
                    in >> std::quoted(p.name);
                if (key == "engine")
                    in >> std::quoted(p.engine);
                Str rest;
                std::getline(in, rest);
            }
            ++count;
        }
    require(count == 1, "Select a folder with one .zproject");
    if (!p.engine.empty())
        lineOf(p.engine);
    return p;
}
struct Library {
#ifdef _WIN32
    Path root = env("LOCALAPPDATA") / "VLPLAY-Games/ZephyraHub",
         recent = env("APPDATA") / "Zephyra/recent.txt";
#else
    Path root = env("XDG_DATA_HOME", env("HOME") / ".local/share") / "VLPLAY-Games/ZephyraHub",
         recent = env("XDG_CONFIG_HOME", env("HOME") / ".config") / "zephyra/recent.txt";
#endif
    std::map<Path, ZTexture> thumbnails;
    ZWindow *window = nullptr;
    bool startup_refresh = true;
    Path icon;
    Path browse;
    bool choose_install_root = false;
    void installRoot(Path next) {
        next=fs::absolute(next); fs::create_directories(next/"engines");
        prefs["installation_roots"].push_back(root.u8string()); root=next; save(); refresh();
    }
    void preview(Path file, float w, float h) {
        if (!fs::is_regular_file(file))
            file = icon;
        auto it = thumbnails.find(file);
        if (it == thumbnails.end()) {
            if (thumbnails.size() >= 128)
                file = icon;
            it = thumbnails.emplace(file, z_texture_load(file.u8string().c_str(), true)).first;
        }
        auto tex = it->second;
        if (tex.id)
            ui::Image((ImTextureID)(uintptr_t)tex.id, {w, h});
    }
    void picker() {
        bool file_pick = button("Browse file..."); ui::SameLine();
        bool folder_pick = button("Browse folder...");
        if (file_pick || folder_pick) {
            auto chosen = systemPicker(folder_pick);
            if (chosen.available) {
                if (!chosen.path.empty()) snprintf(path,sizeof path,"%s",chosen.path.u8string().c_str());
                return;
            }
            browse = catalog.parent_path();
            if (!fs::is_directory(browse))
                browse = fs::current_path();
            ui::OpenPopup("Browse");
        }
        ui::SetNextWindowSize({680, 490}, ImGuiCond_Appearing);
        if (ui::BeginPopupModal("Browse", nullptr)) {
            if (button(".."))
                browse = browse.parent_path();
            ui::SameLine();
            ui::TextUnformatted(browse.u8string().c_str());
            ui::BeginChild("paths", {0, -60});
            std::error_code ec;
            std::vector<Path> choices;
            for (fs::directory_iterator it(browse, ec), end; !ec && it != end; it.increment(ec)) {
                auto file = it->path();
                if (it->is_directory(ec) || file.extension() == ".json" || file.extension() == ".zip")
                    choices.push_back(file);
            }
            std::sort(choices.begin(), choices.end());
            bool accept = false;
            for (auto &file : choices) {
                bool dir = fs::is_directory(file, ec);
                if (ui::Selectable(((dir ? "[+] " : "") + file.filename().u8string()).c_str())) {
                    browse = file;
                    accept = !dir;
                    break;
                }
            }
            ui::EndChild();
            if (button("Use folder") || accept) {
                auto text = browse.u8string();
                if (choose_install_root) { installRoot(browse); choose_install_root=false; }
                if (text.size() < sizeof path)
                    strcpy(path, text.c_str());
                ui::CloseCurrentPopup();
            }
            ui::SameLine();
            if (button("Cancel")) { choose_install_root=false; ui::CloseCurrentPopup(); }
            ui::EndPopup();
        }
    }
    Path config = root / "library.json", catalog, engine, activate;
    Json prefs, packages = Json::array(), assets = Json::array();
    std::vector<ProjectEntry> projects;
    std::vector<Path> engines;
    std::set<Str> selected;
    int tab = 0, project = 0, lang = 0;
    char path[2048] = {}, filter[128] = {};
    Str message, failure;
    StarterJob job;
    std::thread worker;
    std::atomic<unsigned> expected{0};
    std::atomic<bool> done{false};
    bool quit = false;
    ~Library() {
        job.cancel = true;
        if (worker.joinable())
            worker.join();
    }
    const char *tr(const char *key) {
        static const char *const rows[][3] = {
            {"Browse...", "Обзор...", "参照..."},
            {"Use folder", "Выбрать папку", "フォルダーを選択"},
            {"Add a project in Library.", "Добавьте проект в библиотеку.",
             "ライブラリにプロジェクトを追加してください。"},
            {"Working...", "Выполняется...", "処理中..."},
            {"Done", "Готово", "完了"},
            {"Review installation", "Проверьте состав установки", "インストール内容を確認"},
            {"Packages", "Пакеты", "パッケージ"},
            {"Required / free", "Требуется / свободно", "必要容量と空き容量"},
            {"Cancel", "Отмена", "キャンセル"},
            {"Library", "Библиотека", "ライブラリ"},
            {"Assets", "Ассеты", "アセット"},
            {"Updates", "Обновления", "更新"},
            {"Engines & Plugins", "Движки и плагины", "エンジンとプラグイン"},
            {"Open local catalog", "Открыть каталог", "カタログを開く"},
            {"Launch editor", "Запустить редактор", "エディターを起動"},
            {"+   Install engine", "+   Установить движок", "+   エンジンを追加"},
            {"Add project", "Добавить проект", "プロジェクトを追加"},
            {"Open project", "Открыть проект", "プロジェクトを開く"},
            {"Install / Update", "Установить / обновить", "インストール・更新"},
            {"Install plugins for selected engine", "Установить плагины", "プラグインをインストール"},
            {"Roll back", "Откатить", "元に戻す"},
            {"Remove engine", "Удалить движок", "エンジンを削除"},
            {"Refresh assets", "Обновить список", "一覧を更新"},
            {"Install local ZIP", "Установить из ZIP", "ZIPから追加"},
            {"Install into project", "Установить в проект", "プロジェクトに追加"},
            {"Refresh online", "Обновить каталог", "カタログを更新"},
            {"Update Hub", "Обновить Hub", "Hubを更新"},
            {"Retry remaining", "Повторить оставшиеся", "残りを再試行"},
            {"ENGINE VERSIONS", "ВЕРСИИ ДВИЖКА", "エンジンのバージョン"},
            {"MY PROJECTS", "МОИ ПРОЕКТЫ", "マイプロジェクト"},
            {"AVAILABLE ENGINES    /    Select optional plugins before installation",
             "Доступные версии и дополнительные плагины", "利用可能なエンジンと追加プラグイン"},
        };
        for (auto &r : rows)
            if (!strcmp(r[0], key))
                return r[lang];
        return key;
    }
    bool button(const char *key, bool primary = false) {
        if (primary) {
            ui::PushStyleColor(ImGuiCol_Button, IM_COL32(255, 195, 59, 255));
            ui::PushStyleColor(ImGuiCol_Text, IM_COL32(20, 20, 20, 255));
        }
        bool pressed = ui::Button(tr(key));
        if (primary)
            ui::PopStyleColor(2);
        return pressed;
    }
    void save() {
        prefs["catalog"] = catalog.u8string();
        prefs["language"] = lang;
        prefs["installation_root"] = root.u8string();
        writeJson(config, prefs);
    }
    void refresh() {
        engines.clear();
        projects.clear();
        std::set<Path> seen;
        std::set<Path> roots{root};
        if (prefs["installation_roots"].is_array()) for (auto &v : prefs["installation_roots"]) if(v.is_string()) roots.insert(fs::u8path(v.get<Str>()));
        for (auto &base : roots) {
        std::error_code scan_error;
        for (fs::directory_iterator it(base / "engines",scan_error), end; !scan_error && it != end; it.increment(scan_error)) {
            auto &e = *it;
            auto v = installed(e.path());
            if (!v.empty() && lineOf(v) == e.path().filename() && !e.is_symlink())
                engines.push_back(e.path());
        }
        }
        if (std::find(engines.begin(), engines.end(), engine) == engines.end())
            engine = engines.empty() ? Path{} : engines.front();
        auto add = [&](Str p) {
            try {
                auto dir = fs::canonical(fs::u8path(p));
                if (seen.insert(dir).second)
                    projects.push_back(readProject(dir));
            } catch (const std::exception &) {
            }
        };
        for (auto &p : prefs["projects"])
            if (p.is_string())
                add(p);
        std::ifstream in(recent);
        Str line;
        while (std::getline(in, line))
            add(line.substr(0, line.find_first_of("\t\r")));
        if (project >= int(projects.size()))
            project = 0;
    }
    void init(Path exe) {
        icon = exe.parent_path() / "icon.png";
        prefs = readJson(config);
        root = fs::u8path(prefs.value("installation_root",root.u8string()));
        fs::create_directories(root / "engines");
        try { recoverLibrary(root); } catch (const std::exception &e) { message = e.what(); }
        lang = std::clamp(prefs.value("language", 0), 0, 2);
        catalog = fs::u8path(prefs.value("catalog", (exe.parent_path() / "index.json").u8string()));
        auto data = readJson(catalog);
        if (data["packages"].is_array())
            packages = data["packages"];
        auto cache=readJson(root/"assets-cache.json");
        if(cache["packages"].is_array()) assets=cache["packages"];
        refresh();
    }
    template <class F> void start(F f) {
        expected = 0;
        job.cancel = false;
        job.received = 0;
        done = false;
        failure.clear();
        message.clear();
        worker = std::thread([this, f] {
            try {
                f();
            } catch (const std::exception &e) {
                failure = e.what();
            }
            done = true;
        });
    }
    struct Plan {
        std::vector<Json> packages;
        Str engine;
        Path catalog, root;
        uint64_t download = 0, space = 0;
    };
    Plan plan;
    std::atomic<size_t> next{0};
    bool reviewing = false;
#ifdef _WIN32
    bool associate_projects = true;
#endif
    void install(Json item, Str v) {
        Plan candidate;
        candidate.engine = v;
        candidate.catalog = catalog;
        candidate.root = (!engine.empty() && (item.empty() || item.value("kind", "") == "module")) ? engine.parent_path().parent_path() : root;
        std::set<Str> pending, complete;
        auto find = [&](const Str &id) {
            for (auto &p : packages)
                if (p.at("id") == id && p.at("host") == hostId)
                    return p;
            throw std::runtime_error("Missing dependency " + id);
        };
        std::function<void(Json)> visit = [&](Json p) {
            Str id = p.at("id");
            if (complete.count(id))
                return;
            require(pending.insert(id).second, "Dependency cycle at " + id);
            location(candidate.root, p, v);
            require(p.at("dependencies").is_array(), "Invalid dependencies");
            for (auto &dep : p.at("dependencies"))
                visit(find(dep));
            auto length = p.at("bytes").get<uint64_t>(), raw = p.at("unpacked").get<uint64_t>();
            require(length > 0 && length <= 256ull * 1024 * 1024 && raw > 0 && raw <= 8589934592ULL,
                    "Invalid package size");
            candidate.download += length;
            candidate.space += raw;
            candidate.packages.push_back(p);
            complete.insert(id);
        };
        if (!item.empty())
            visit(item);
        if (item.empty() || item.at("kind") == "engine")
            for (auto &id : selected)
                visit(find(id));
        plan = std::move(candidate);
        next = 0;
        reviewing = true;
    }
    void runPlan() {
        reviewing = false;
        start([this] {
            while (next < plan.packages.size()) {
                const auto &p = plan.packages[next];
                job.received = 0;
                expected = p.at("bytes").get<unsigned>();
                installPackage(plan.root, plan.catalog, p, plan.engine, job);
#ifdef _WIN32
                if (p.at("kind")=="engine" && associate_projects)
                    require(register_project_association(location(plan.root,p,plan.engine)/"zephyra_editor.exe"),"Engine installed, but .zproject association could not be registered.");
#endif
                if (p.at("kind") == "hub")
                    activate = location(plan.root, p, plan.engine) / (Str("zephyra-hub") + suffix);
                ++next;
            }
        });
    }
    void review() {
        auto first = next.load();
        ui::TextUnformatted(tr("Review installation"));
        uint64_t space = 0, bytes = 0;
        for (size_t i = first; i < plan.packages.size(); i++) {
            auto &p = plan.packages[i];
            auto length = p.at("bytes").get<uint64_t>();
            bytes += length;
            space += p.at("unpacked").get<uint64_t>();
            ui::BulletText("%s   %s   %.2f MiB", p.at("id").get<Str>().c_str(),
                           p.at("version").get<Str>().c_str(), length / 1048576.);
        }
        auto available = fs::space(plan.root).available;
        ui::TextWrapped("Install location: %s",plan.root.u8string().c_str());
        ui::Text("%s   %.2f MiB", tr("Packages"), bytes / 1048576.);
        ui::Text("%s   %.2f MiB / %.2f MiB", tr("Required / free"), (bytes + space) / 1048576.,
                 available / 1048576.);
        ui::BeginDisabled(available < bytes + space);
#ifdef _WIN32
        ui::Checkbox("Open .zproject files with Zephyra",&associate_projects);
#endif
        bool go = button(first ? "Retry remaining" : "Install / Update", true);
        ui::EndDisabled();
        ui::SameLine();
        if (button("Cancel")) {
            reviewing = false;
            plan = {};
            next = 0;
        } else if (go)
            runPlan();
    }
    void open(Str arg) {
        if (!arg.empty()) {
            auto projectInfo = readProject(fs::u8path(arg));
            if (!projectInfo.engine.empty()) {
                auto match = root / "engines" / lineOf(projectInfo.engine);
                for (auto &candidate : engines) if(lineOf(installed(candidate))==lineOf(projectInfo.engine)) { match=candidate; break; }
                require(std::find(engines.begin(), engines.end(), match) != engines.end(),
                        "Install engine line " + lineOf(projectInfo.engine));
                require(version(installed(match)) >= version(projectInfo.engine),
                        "Update the matching engine first");
                engine = match;
            }
        }
        require(!engine.empty(), "Select an installed version");
        launch(engine / (Str("zephyra_editor") + suffix), arg);
        if(window) z_window_set_state(window,Z_WINDOW_MINIMIZED);
    }
    void draw() {
        if(window_chrome(window,"ZEPHYRA / HUB")) quit=true;
        auto *vp=ui::GetMainViewport();
        ui::SetNextWindowPos(vp->WorkPos);
        ui::SetNextWindowSize(vp->WorkSize);
        ui::Begin("Hub", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        try {
            panel();
        } catch (const std::exception &e) {
            message = e.what();
        }
        ui::End();
    }
    void checkOnline() {
        start([this] {
            Str issues;
            try {
                auto data=onlineCatalog(job); auto cache=root/"online.json";
                writeJson(cache,data); catalog=cache; packages=data.at("packages"); selected.clear(); save();
            } catch(const std::exception &e) { issues=e.what(); }
            try { auto data=Json::parse(job.catalog()); require(data["schema"]==1 && data["packages"].is_array(),"Invalid asset catalog"); assets=data["packages"]; writeJson(root/"assets-cache.json",data); }
            catch(const std::exception &e) { issues += Str("\nAssets: ")+e.what(); }
            if(!issues.empty()) throw std::runtime_error(issues);
        });
    }
    void panel() {
        if(startup_refresh) { startup_refresh=false; checkOnline(); }
        preview(icon, 32, 32);
        ui::SameLine();
        ui::TextColored({1, .77f, .22f, 1}, "ZEPHYRA   /   HUB    " HUB_VERSION);
        if (worker.joinable()) {
            if (!done) {
                size_t index = next.load();
                if (index < plan.packages.size())
                    ui::Text("[%zu/%zu] %s", index + 1, plan.packages.size(),
                             plan.packages[index].at("id").get<Str>().c_str());
                ui::Text("%s   %.2f MiB", tr("Working..."), job.received.load() / 1048576.);
                auto total = expected.load();
                ui::ProgressBar(total && job.received ? float(job.received) / total : -float(ui::GetTime()));
                if (button("Cancel"))
                    job.cancel = true;
                return;
            }
            worker.join();
            message = failure.empty() ? tr("Done") : failure;
            if (!failure.empty() && next < plan.packages.size())
                reviewing = true;
            else {
                plan = {};
                next = 0;
            }
            if (!activate.empty()) {
                auto next = activate;
                activate.clear();
                launch(next, "--activate");
                quit = true;
            }
            refresh();
        }
        if (reviewing) {
            ui::TextWrapped("%s", message.c_str());
            review();
            return;
        }
        ui::SameLine();
        ui::SetNextItemWidth(120);
        if (ui::Combo("##language", &lang, "English\0Русский\0日本語\0"))
            save();
        ui::SameLine();
        ui::SetNextItemWidth(120);
        Str v = engine.empty() ? "" : installed(engine);
        if (ui::BeginCombo("##engine", v.empty() ? "--" : v.c_str())) {
            for (auto &e : engines) {
                ui::PushID(e.u8string().c_str());
                if (ui::Selectable(installed(e).c_str(), e == engine)) { engine=e; v=installed(e); selected.clear(); }
                if(ui::IsItemHovered()) ui::SetTooltip("%s",e.u8string().c_str());
                ui::PopID();
            }
            ui::EndCombo();
        }
        ui::SameLine();
        if (button("Launch editor", true))
            open("");
        const char *tabs[] = {"Library", "Engines & Plugins", "Assets", "Updates"};
        for (int i = 0; i < 4; i++) {
            if (i)
                ui::SameLine();
            if (button(tabs[i], tab == i))
                tab = i;
        }
        ui::Separator();
        ui::TextWrapped("%s", message.c_str());
        picker();
        ui::SameLine();
        ui::SetNextItemWidth(-1);
        ui::InputTextWithHint("##path", "Project folder, index.json or ZIP", path, sizeof path);
        if (tab == 1) {
            ui::TextWrapped("Installation library: %s",root.u8string().c_str());
            if(button("Choose installation location...")) {
                auto chosen=systemPicker(true);
                if(chosen.available && !chosen.path.empty()) {
                    installRoot(chosen.path);
                } else if(!chosen.available) { browse=root; choose_install_root=true; ui::OpenPopup("Browse"); }
            }
            ui::TextWrapped("Selected engine: %s",engine.u8string().c_str());
        }
        if (tab == 0) {
            ui::TextUnformatted(tr("ENGINE VERSIONS"));
            ui::SameLine();
            if (button("+   Install engine", true))
                tab = 1;
            for (auto &e : engines) {
                ui::PushID(e.u8string().c_str());
                if (ui::Button(("Zephyra Engine   " + installed(e)).c_str(), {250, 65}))
                    engine = e;
                if(ui::IsItemHovered()) ui::SetTooltip("%s",e.u8string().c_str());
                ui::PopID();
            }
            ui::Separator();
            ui::TextUnformatted(tr("MY PROJECTS"));
            ui::SameLine();
            if (button("Add project")) {
                auto p = readProject(fs::canonical(fs::u8path(path)));
                prefs["projects"].push_back(p.folder.u8string());
                save();
                refresh();
            }
            ui::SameLine();
            if (button("Open project") && !projects.empty())
                open(projects.at(project).folder.u8string());
            ui::InputTextWithHint("##filter", "Search", filter, sizeof filter);
            Str toOpen;
            if (ui::BeginTable("gallery", std::max(1, int(ui::GetContentRegionAvail().x / 225)))) {
                for (int i = 0; i < int(projects.size()); ++i) {
                    auto &p = projects[i];
                    if (!content_search_contains(p.name,filter))
                        continue;
                    ui::TableNextColumn();
                    ui::PushID(i);
                    preview(p.folder / "Thumbnail.png", 84, 84);
                    ui::SameLine();
                    if (ui::Selectable((p.name + "\n" + p.engine).c_str(), i == project,
                                       ImGuiSelectableFlags_AllowDoubleClick, {0, 85})) {
                        project = i;
                        if (ui::IsMouseDoubleClicked(0))
                            toOpen = p.folder.u8string();
                    }
                    ui::PopID();
                }
                ui::EndTable();
            }
            if (!toOpen.empty())
                open(toOpen);
        } else if (tab == 1 || tab == 3) {
            if (button("Check for updates")) { checkOnline(); return; }
            ui::SameLine();
            if (button("Open local catalog")) {
                auto candidate = fs::absolute(fs::u8path(path));
                auto obj = readJson(candidate);
                require(obj["schema"] == 1 && obj["packages"].is_array(), "Invalid catalog");
                packages = obj["packages"];
                catalog = candidate;
                selected.clear();
                save();
            }
            ui::SameLine();
            ui::TextUnformatted(catalog.u8string().c_str());
            for (auto &p : packages)
                if (p["host"] == hostId && (p["kind"] == "toolchain" || p["kind"] == "aot") && tab == 1) {
                    Str id = p.at("id");
                    bool on = selected.count(id);
                    bool present=false;
                    if(!engine.empty() && lineOf(v)==lineOf(p.at("engine"))) {
                        auto dest=location(engine.parent_path().parent_path(),p,v);
                        present=!installed(dest).empty();
                    }
                    if (ui::Checkbox((id + (present?"   [Installed]":"   [Optional]") + "   [Beta]   " + p.at("engine").get<Str>()).c_str(), &on)) {
                        if (on)
                            selected.insert(id);
                        else
                            selected.erase(id);
                    }
                }
            if (tab == 1 && !selected.empty() && !v.empty() &&
                button("Install plugins for selected engine")) {
                install(Json{}, v);
                return;
            }
            for (auto &p : packages)
                if (p["host"] == hostId && p["kind"] == (tab == 1 ? "engine" : "hub")) {
                    Str ver = p.at("version");
                    ui::PushID(p.at("id").get<Str>().c_str());
                    ui::Text("%s  %s%s", p.at("id").get<Str>().c_str(), ver.c_str(), p.value("test_only", false) ? "   [TEST ONLY]" : "");
                    ui::SameLine();
                    bool update = tab == 1 ? (engine.empty() || version(ver)>version(v.empty()?"0.0.0":v) || readJson(engine/".hub.json").value("sha256","") != p.value("sha256", "")) : version(ver)>version(HUB_VERSION);
                    bool go = false;
                    if(update) go=button(tab==1?"Install / Update":"Update Hub",true);
                    else { ui::TextDisabled("Up to date"); ui::SameLine(); if(button("Check for updates")) { checkOnline(); ui::PopID(); return; } }
                    ui::PopID();
                    if (go) {
                        install(p, ver);
                        return;
                    }
                }
            if (tab == 3 && !engine.empty() && fs::exists(engine / "modules.abi")) {
                for (auto &p : packages) {
                    if (p["kind"] != "module" || p["host"] != hostId || p["engine"] != v)
                        continue;
                    auto dest = location(engine.parent_path().parent_path(), p, v);
                    Path prev = dest;
                    prev += ".previous";
                    ui::PushID(p.at("id").get<Str>().c_str());
                    ui::Text("%s   %u KiB", dest.filename().string().c_str(), p.value("bytes", 0u) / 1024);
                    ui::SameLine();
                    bool go = button("Install / Update");
                    bool rollback = false;
                    if (fs::is_regular_file(prev)) {
                        ui::SameLine();
                        rollback = button("Roll back");
                    }
                    ui::PopID();
                    if (go) {
                        install(p, v);
                        return;
                    }
                    if (rollback) {
                        start([=] { LibraryLock guard(root); updateModule(dest, prev); });
                        return;
                    }
                }
            }
            if (tab == 1 && !engine.empty()) {
                for (auto target : {"linux", "windows", "switch"}) {
                    auto plugin = engine / "sdk" / target;
                    auto prev = sibling(plugin, ".previous");
                    if (installed(plugin).empty() || installed(prev).empty() ||
                        readJson(prev / ".hub.json").value("engine", "") != v) continue;
                    ui::PushID(target);
                    ui::Text("%s   %s", target, installed(plugin).c_str());
                    ui::SameLine();
                    bool restore = button("Roll back");
                    ui::PopID();
                    if (restore) {
                        start([this, plugin] { LibraryLock guard(root); rollbackPackage(plugin); });
                        return;
                    }
                }
                if (button("Roll back"))
                    ui::OpenPopup("Rollback?");
                ui::SameLine();
                if (button("Remove engine"))
                    ui::OpenPopup("Remove?");
                for (auto title : {"Rollback?", "Remove?"})
                    if (ui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                        ui::TextUnformatted(engine.u8string().c_str());
                        bool yes = ui::Button("Confirm");
                        ui::SameLine();
                        if (button("Cancel") || yes)
                            ui::CloseCurrentPopup();
                        ui::EndPopup();
                        if (yes) {
                            require(!fs::is_symlink(engine) && !installed(engine).empty(), "Not managed");
                            LibraryLock guard(root);
                            if (!strcmp(title, "Remove?"))
                                fs::remove_all(engine);
                            else {
                                rollbackPackage(engine);
                            }
                            refresh();
                            return;
                        }
                    }
            }
        } else {
            if (button("Refresh assets")) {
                start([this] {
                    auto obj = Json::parse(job.catalog());
                    require(obj["schema"] == 1 && obj["packages"].is_array(), "Invalid asset catalog");
                    assets = obj["packages"];
                });
                return;
            }
            if (projects.empty()) {
                ui::TextUnformatted(tr("Add a project in Library."));
                return;
            }
            auto &target = projects.at(project);
            if (ui::BeginCombo("Project", target.name.c_str())) {
                for (int i = 0; i < int(projects.size()); i++)
                    if (ui::Selectable(projects[i].name.c_str()))
                        project = i;
                ui::EndCombo();
            }
            static char query[128] = {};
            ui::InputTextWithHint("##assets", "Search assets and categories", query, sizeof query);
            for (auto &p : assets)
                if (!v.empty() && p["engine"] == v && p["dependencies"].empty() &&
                    (p["kind"] == "assets" || p["kind"] == "plugin")) {
                    if (std::find(p["hosts"].begin(), p["hosts"].end(), Json(hostId)) == p["hosts"].end())
                        continue;
                    if (*query && !content_search_contains(p.dump(),query))
                        continue;
                    ui::PushID(p.at("id").get<Str>().c_str());
                    auto id = p.at("id").get<Str>();
                    if (std::regex_match(id, std::regex("[a-zA-Z0-9._-]+")))
                        preview(engine / "assets/catalog" / (id + ".png"), 184, 104);
                    ui::TextWrapped("%s", p.value("name", "").c_str());
                    ui::TextWrapped("%s", p.value("description", "").c_str());
                    ui::TextDisabled("%s   %s   %u KiB", p.value("version", "").c_str(),
                                     p.value("license", "").c_str(), p.value("bytes", 0u) / 1024);
                    bool local = button("Install local ZIP");
                    ui::SameLine();
                    bool go = button("Install into project", true);
                    ui::PopID();
                    if (local || go) {
                        auto dest = projects.at(project);
                        require(dest.engine.empty() || lineOf(dest.engine) == lineOf(v),
                                "Incompatible project");
                        auto offline = local ? fs::absolute(fs::u8path(path)) : Path{};
                        start([=] {
                            expected = p.at("bytes").get<unsigned>();
                            job.package = {p.at("folder"), p.at("kind"), p.at("sha256"), p.at("url"),
                                           p.at("bytes")};
                            auto why = job.install(dest.folder, offline);
                            require(why.empty(), why);
                        });
                        return;
                    }
                }
        }
    }
};
#include "recovery_test.hpp"
#include "ux_test.hpp"
int main(int argc, char **argv) try {
    Path exe = fs::canonical(fs::u8path(argv[0]));
    Str arg = argc > 1 ? argv[1] : "";
    if (arg == "--test-ux" && argc == 3) { testHubUx(exe,fs::absolute(fs::u8path(argv[2]))); return 0; }
    if (arg == "--test-online-catalog") { testReleaseCatalog(); return 0; }
    if (arg == "--check-online") { StarterJob job; std::cout << onlineCatalog(job).dump(2) << "\n"; return 0; }
    if (arg == "--test-recovery") { testRecovery(); return 0; }
    if (arg == "--test-module-updates" && argc == 5) {
        testModuleUpdates(fs::absolute(fs::u8path(argv[2])), fs::absolute(fs::u8path(argv[3])), fs::absolute(fs::u8path(argv[4])));
        return 0;
    }
    Library h;
    h.init(exe);
    bool activating = arg == "--activate" && exe.parent_path() == h.root / "hub" / HUB_VERSION &&
                      installed(exe.parent_path()) == HUB_VERSION;
    auto current = h.prefs.value("active", HUB_VERSION);
    if (!activating && arg != "--smoke" && arg != "--check-packages" && version(current) > version(HUB_VERSION)) {
        auto next = h.root / "hub" / current / (Str("zephyra-hub") + suffix);
        if (fs::is_regular_file(next)) {
            Str target = arg == "--plugins" && argc > 2 ? argv[2] : "";
            require(target.empty() || target == "linux" || target == "windows" || target == "switch", "Invalid target");
            launch(next, arg, target);
            return 0;
        }
    }
    if (arg == "--plugins") {
        h.tab = 1;
        if (argc > 2)
            for (auto &p : h.packages)
                if (p["host"] == hostId && p["kind"] == "toolchain" && p["target"] == argv[2])
                    h.selected.insert(p.at("id").get<Str>());
    }
    if (arg == "--check-packages" && argc == 3) {
        Path src = fs::absolute(fs::u8path(argv[2]));
        auto list = readJson(src).at("packages");
        auto tmp = fs::temp_directory_path() / ("zephyra-check-" + std::to_string(std::random_device{}()));
        require(fs::create_directory(tmp), "Temp error");
        Cleanup cleanup{tmp};
        for (auto kind : {"engine", "toolchain", "aot", "module", "hub"})
            for (auto &p : list)
                if (p.at("host") == hostId && p.at("kind") == kind)
                    if (p["kind"] != "hub" || version(p.at("version")) > version(HUB_VERSION))
                        installPackage(tmp, src, p, p.value("engine", ""), h.job);
        return 0;
    }
#ifdef _WIN32
    SetEnvironmentVariableW(L"ZEPHYRA_HUB", exe.c_str());
#else
    setenv("ZEPHYRA_HUB", exe.c_str(), 1);
#endif
    ZWindow *win = z_window_create("Zephyra Hub", 1180, 760);
    if (!win)
        return 2;
    h.window=win;
    h.startup_refresh = arg != "--smoke";
    z_window_set_decorated(win,false);
    z_window_set_vsync(win, true);
    ui::CreateContext();
    ui::GetIO().IniFilename = nullptr;
    load_fonts(exe.parent_path().u8string());
    apply_theme();
    auto &style = ui::GetStyle();
    style.WindowPadding = {22, 20};
    style.FramePadding = {14, 9};
    style.ItemSpacing = {10, 12};
    style.Colors[ImGuiCol_WindowBg] = {.075f, .075f, .085f, 1};
    style.Colors[ImGuiCol_Button] = {.17f, .17f, .19f, 1};
    int iw, ih;
    if (auto pixels = z_image_load_rgba(h.icon.u8string().c_str(), &iw, &ih)) {
        z_window_set_icon(win, pixels, iw, ih);
        z_image_free(pixels);
    }
    imgui_platform_init(win);
    ImGui_ImplOpenGL3_Init("#version 330 core");
    double last = z_time_now();
    int frames = 0;
    while (!h.quit) {
        double now = z_time_now();
        z_window_new_frame(win);
        ZEvent ev;
        while (z_window_poll(win, &ev)) {
            if (ev.type == Z_EVENT_CLOSE)
                h.quit = true;
            imgui_platform_event(ev);
        }
        if(z_window_state(win)==Z_WINDOW_MINIMIZED) { z_sleep_ms(80); last=now; continue; }
        imgui_platform_new_frame(win, float(now - last));
        last = now;
        ImGui_ImplOpenGL3_NewFrame();
        ui::NewFrame();
        imgui_platform_apply_cursor();
        h.draw();
        ui::Render();
        int w, height;
        z_window_size(win, &w, &height);
        glViewport(0, 0, w, height);
        glClearColor(.07f, .07f, .08f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ui::GetDrawData());
        z_window_swap(win);
        if (activating) {
            h.prefs["active"] = HUB_VERSION;
            h.save();
            activating = false;
        }
        if (arg == "--smoke" && ++frames >= 4)
            h.quit = true;
#ifndef _WIN32
        while (!h.worker.joinable() && waitpid(-1, nullptr, WNOHANG) > 0) {
        }
#endif
    }
    for (auto &kv : h.thumbnails)
        z_texture_destroy(&kv.second);
    ImGui_ImplOpenGL3_Shutdown();
    ui::DestroyContext();
    z_window_destroy(win);
    return 0;
} catch (const std::exception &e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
}
