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
    auto native=dest/"sdk"/"native";fs::create_directories(native);
    auto aot=native/"aot";seed(aot,"1.0.2");seed(sibling(aot,".previous"),"1.0.1");
    auto aotlock=sibling(aot,".lock");fs::create_directory(aotlock);writeJson(aotlock/".hub-stage",Json::object());
    fs::rename(aot,aotlock/"partial");recoverLibrary(root);
    require(installed(aot)=="1.0.1"&&!fs::exists(aotlock),"Native AOT interrupted update did not recover");
    auto metadata=root/"replace.json";writeJson(metadata,Json{{"version",1}});writeJson(metadata,Json{{"version",2}});
    require(readJson(metadata).at("version")==2,"Atomic metadata replacement failed");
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

static void testPackageLifecycle() {
    auto root=fs::temp_directory_path()/("zephyra-lifecycle-"+std::to_string(std::random_device{}()));
    require(fs::create_directory(root),"Cannot create lifecycle fixture");Cleanup cleanup{root};
    fs::create_directories(root/"library");
    auto zip=[&](const Str &filename,const Str &payload) {
        Str data;auto put=[&](uint32_t x,int n){while(n--){data+=(char)(x&255);x>>=8;}};
        Str name=Str("zephyra_editor")+suffix;
        put(0x04034b50,4);put(20,2);put(0,2);put(0,2);put(0,4);put(0,4);put(payload.size(),4);put(payload.size(),4);put(name.size(),2);put(0,2);data+=name;data+=payload;
        auto central=data.size();put(0x02014b50,4);put(20,2);put(20,2);put(0,2);put(0,2);put(0,4);put(0,4);put(payload.size(),4);put(payload.size(),4);put(name.size(),2);put(0,2);put(0,2);put(0,2);put(0,2);put(0,4);put(0,4);data+=name;
        auto central_size=data.size()-central;put(0x06054b50,4);put(0,4);put(1,2);put(1,2);put(central_size,4);put(central,4);put(0,2);
        auto file=root/filename;std::ofstream out(file,std::ios::binary);out.write(data.data(),data.size());out.close();
        unsigned char hash[32];
#ifdef _WIN32
        BCRYPT_ALG_HANDLE provider;require(!BCryptOpenAlgorithmProvider(&provider,BCRYPT_SHA256_ALGORITHM,nullptr,0),"No hash provider");
        auto status=BCryptHash(provider,nullptr,0,(PUCHAR)data.data(),(ULONG)data.size(),hash,sizeof hash);BCryptCloseAlgorithmProvider(provider,0);require(!status,"Hash failed");
#else
        void *lib=dlopen("libcrypto.so.3",RTLD_LOCAL|RTLD_NOW);require(lib,"No hash library");
        using Digest=unsigned char *(*)(const unsigned char*,size_t,unsigned char*);auto sha=(Digest)dlsym(lib,"SHA256");require(sha&&sha((const unsigned char*)data.data(),data.size(),hash),"Hash failed");dlclose(lib);
#endif
        Str digest;static const char hex[]="0123456789abcdef";for(auto c:hash){digest+=hex[c>>4];digest+=hex[c&15];}
        return Json{{"kind","engine"},{"id",filename},{"host",hostId},{"version","1.0.0"},{"url",filename},{"bytes",data.size()},{"unpacked",payload.size()},{"sha256",digest}};
    };
    auto v0=zip("first.zip","first"),v1=zip("second.zip","second");v1["version"]="1.0.1";
    StarterJob job;auto library=root/"library";auto catalog=root/"index.json";
    installPackage(library,catalog,v0,"",job);installPackage(library,catalog,v1,"",job);
    auto active=library/"engines/1.0";require(installed(active)=="1.0.1"&&installed(sibling(active,".previous"))=="1.0.0","Patch replacement failed");
    rollbackPackage(active);require(installed(active)=="1.0.0","Package rollback failed");
    auto minor=v1;minor["version"]="1.1.0";installPackage(library,catalog,minor,"",job);
    require(installed(active)=="1.0.0"&&installed(library/"engines/1.1")=="1.1.0","Minor install overwrote another line");
    auto reject=[&](Json item){bool refused=false;try{installPackage(library,catalog,item,"",job);}catch(...){refused=true;}require(refused&&installed(active)=="1.0.0","Failed install changed active engine");};
    auto damaged=v1;damaged["sha256"]=Str(64,'0');reject(damaged);
    auto absent=v1;absent["url"]="missing.zip";reject(absent);
    job.cancel=true;reject(v1);job.cancel=false;
    installPackage(library,catalog,v1,"",job);require(installed(active)=="1.0.1","Retry failed");
    std::cout<<"Package install/update/rollback, parallel minor lines, corrupt/offline/cancel failures and retry passed\n";
}
