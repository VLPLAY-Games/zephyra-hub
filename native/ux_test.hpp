#pragma once
static void testHubUx(const Path &exe, const Path &probe) {
    Path temp=fs::temp_directory_path()/("zephyra-hub-ux-"+std::to_string(std::random_device{}()));
    fs::create_directories(temp); Cleanup cleanup{temp};
    Library h; h.root=temp/"initial"; h.config=temp/"config.json"; h.recent=temp/"recent.txt";
    fs::create_directories(h.root/"engines/0.1");
    writeJson(h.root/"engines/0.1/.hub.json",{{"version","0.1.0"}});
    h.prefs=Json::object(); h.lang=2; h.save(); h.refresh();
    require(h.engines.size()==1,"Initial engine discovery");
    h.installRoot(temp/"Custom installation 日本");
    require(h.engines.size()==1 && h.engines[0]==temp/"initial/engines/0.1","Changing location lost existing installation");
    Library next; next.root=temp/"initial"; next.config=h.config; next.recent=h.recent; next.init(exe);
    require(next.lang==2,"Japanese interface selection did not persist");
    next.lang=1;next.save();Library russian;russian.root=temp/"initial";russian.config=h.config;russian.recent=h.recent;russian.init(exe);require(russian.lang==1,"Russian interface selection did not persist");
    require(next.root==h.root && next.engines==h.engines,"Installation path did not persist");
    Json aot={{"kind","aot"},{"host",hostId},{"version","0.1.0"},{"engine","0.1.0"},{"target","native"}};
#ifdef _WIN32
    require(location(h.root,aot,"0.1.0")==h.root/"engines/0.1/sdk/native/aot","AOT kit location");
#else
    bool rejected=false; try { location(h.root,aot,"0.1.0"); } catch(...) { rejected=true; }
    require(rejected,"Windows native compiler accepted on Linux");
#endif
    Path project=temp/"Project"; fs::create_directories(project);
    std::ofstream(project/"Game.zproject") << "ZPROJECT 1\nname \"Game\"\nengine \"0.1.0\"\n";
    require(readProject(project/"Game.zproject").folder==project,"Project file picker path");
    Path report=temp/"launch.txt";
#ifdef _WIN32
    SetEnvironmentVariableW(L"ZEPHYRA_LAUNCH_REPORT",report.c_str());
#else
    setenv("ZEPHYRA_LAUNCH_REPORT",report.c_str(),1);
#endif
    launch(probe,"");
    int argc=0;
    for(int i=0;i<250 && !argc;i++) { std::ifstream(report)>>argc; z_sleep_ms(20); }
    require(argc==1,"Launch Editor passed an empty project argument");
    fs::remove(report); launch(probe,"project with spaces"); argc=0;
    for(int i=0;i<250 && !argc;i++) { std::ifstream(report)>>argc; z_sleep_ms(20); }
    require(argc==2,"Launch project did not preserve a single argument");
#ifndef _WIN32
    while(waitpid(-1,nullptr,WNOHANG)>0) {}
#endif
}
