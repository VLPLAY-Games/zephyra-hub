#pragma once
#include <map>
#include <iostream>
static void testRecovery() {
    auto root = fs::temp_directory_path() / ("zephyra-recovery-" + std::to_string(std::random_device{}()));
    require(fs::create_directory(root), "Test directory unavailable");
    Cleanup cleanup{root};
    auto dest = root / "engines" / "1.0";
    auto prev = sibling(dest, ".previous"), temp = sibling(dest, ".rollback");
    auto lock = sibling(dest, ".lock");
    auto seed = [&](Path folder, Str v) {
        fs::create_directories(folder);
        writeJson(folder / ".hub.json", Json{{"kind","engine"},{"version",v},{"host",hostId}});
    };
    seed(dest, "1.0.1");
    seed(prev, "1.0.0");
    rollbackPackage(dest);
    require(installed(dest) == "1.0.0" && installed(prev) == "1.0.1", "Rollback failed");
    fs::rename(dest, temp);
    recoverLibrary(root);
    require(installed(dest) == "1.0.0", "Lost active engine during rollback");
    fs::rename(dest, temp);
    fs::rename(prev, dest);
    recoverLibrary(root);
    require(installed(prev) == "1.0.0" && installed(dest) == "1.0.1", "Lost rollback backup");
    fs::create_directories(lock / "stage");
    writeJson(lock / ".hub-stage", Json::object());
    fs::rename(dest, lock / "stage" / "partial");
    {
        LibraryLock held(root);
        bool refused = false;
        try { recoverLibrary(root); } catch (const std::exception &) { refused = true; }
        require(refused && fs::exists(lock), "Recovery interfered with live installer");
    }
    recoverLibrary(root);
    require(installed(dest) == "1.0.0" && !fs::exists(lock), "Interrupted install failed");
#ifdef _WIN32
    auto module = dest / "zephyra_core.dll";
#else
    auto module = dest / "libzephyra_core.so";
#endif
    std::ofstream(sibling(module, ".pending")) << "good";
    std::ofstream(module) << "candidate";
    recoverLibrary(root);
    Str data;
    std::ifstream(module) >> data;
    require(data == "good" && fs::exists(sibling(module, ".unverified")), "Module recovery failed");
    auto plugin = dest / "sdk" / "linux";
    auto pluginBackup = sibling(plugin, ".previous");
    seed(plugin, "1.0.2");
    seed(pluginBackup, "1.0.0");
    for (auto dir : {plugin, pluginBackup}) {
        auto metadata = readJson(dir / ".hub.json");
        metadata["kind"] = "toolchain";
        metadata["target"] = "linux";
        writeJson(dir / ".hub.json", metadata);
    }
    rollbackPackage(plugin);
    require(installed(plugin) == "1.0.0" && installed(pluginBackup) == "1.0.2", "Plugin rollback failed");
    fs::create_directory(lock);
    recoverLibrary(root);
    require(fs::exists(lock), "Unmanaged directory removed");
}

static void testModuleUpdates(const Path &source, const Path &compatible, const Path &incompatible) {
    const auto root = fs::temp_directory_path() / ("zephyra-module-update-" + std::to_string(std::random_device{}()));
    require(fs::create_directory(root), "Cannot create module update fixture");
    Cleanup cleanup{root};
    auto read = [](const Path &path) {
        require(fs::is_regular_file(path) && !fs::is_symlink(path), "Invalid fixture file " + path.u8string());
        std::ifstream input(path, std::ios::binary);
        return Str(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    std::map<Str, Str> snapshots;
    for (const auto &name : {Str("zephyra_editor")+suffix, Str("ZephyraPlayer")+suffix}) {
        fs::copy_file(source/name, root/name); snapshots[name] = read(root/name);
    }
    Str player;
    for (const auto &part : {"core", "render", "physics", "audio", "ui", "editor", "player"}) {
#ifdef _WIN32
        Str name = Str("zephyra_") + part + ".dll";
#else
        Str name = Str("libzephyra_") + part + ".so";
#endif
        fs::copy_file(source/name, root/name); snapshots[name] = read(root/name);
        if (Str(part) == "player") player = name;
    }
    require(checkLaunchers(root), "Initial module set failed verification");
    const auto updated = read(compatible);
    require(updated != snapshots.at(player), "Compatible update must change the binary");
    auto candidate = root/"compatible.bin";
    fs::copy_file(compatible, candidate);
    updateModule(root/player, candidate);
    require(read(root/player) == updated && read(sibling(root/player, ".previous")) == snapshots.at(player), "Compatible module update did not retain rollback");
    for (const auto &[name, contents] : snapshots)
        if (name != player) require(read(root/name) == contents, "Update changed an unaffected module or launcher");
    candidate = root/"incompatible.bin";
    fs::copy_file(incompatible, candidate);
    bool rejected = false;
    try { updateModule(root/player, candidate); } catch (const std::exception &) { rejected = true; }
    require(rejected && read(root/player) == updated && checkLaunchers(root), "Invalid module was not rolled back");
    for (const auto &[name, contents] : snapshots)
        if (name != player) require(read(root/name) == contents, "Rollback changed an unaffected module or launcher");
    std::cout << "Compatible module update, unchanged launchers/dependencies and incompatible-update rollback passed\n";
}
