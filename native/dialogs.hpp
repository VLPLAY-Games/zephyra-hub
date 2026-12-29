#pragma once
#ifdef _WIN32
#include <commdlg.h>
#include <shlobj.h>
#endif
struct PickResult { bool available = false; Path path; };
static PickResult systemPicker(bool folder) {
#ifdef _WIN32
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    PickResult result{true,{}};
    if (folder) {
        IFileOpenDialog *dialog = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_IFileOpenDialog,(void**)&dialog))) {
            DWORD flags; dialog->GetOptions(&flags); dialog->SetOptions(flags|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM);
            if (SUCCEEDED(dialog->Show(nullptr))) {
                IShellItem *item = nullptr;
                if (SUCCEEDED(dialog->GetResult(&item))) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))) { result.path = path; CoTaskMemFree(path); }
                    item->Release();
                }
            }
            dialog->Release();
        } else result.available = false;
    } else {
        wchar_t path[32768]{};
        OPENFILENAMEW of{}; of.lStructSize=sizeof of; of.lpstrFile=path; of.nMaxFile=32768;
        of.lpstrFilter=L"Zephyra catalogs and packages\0*.json;*.zip;*.zproject\0All files\0*.*\0";
        of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
        if(GetOpenFileNameW(&of)) result.path=path;
    }
    if(SUCCEEDED(initialized)) CoUninitialize();
    return result;
#else
    const char *paths=getenv("PATH");
    Path tool;
    bool kde=false;
    for(auto name:{"zenity","kdialog"}) {
        std::istringstream list(paths?paths:""); Str dir;
        while(std::getline(list,dir,':')) if(!dir.empty() && access((fs::path(dir)/name).c_str(),X_OK)==0) { tool=fs::path(dir)/name; break; }
        if(!tool.empty()) { kde=Str(name)=="kdialog"; break; }
    }
    if(tool.empty()) return {};
    int pipefd[2]; if(pipe(pipefd)) return {};
    auto child=fork();
    if(child==0) {
        dup2(pipefd[1],STDOUT_FILENO); close(pipefd[0]); close(pipefd[1]);
        if(kde) execl(tool.c_str(),tool.c_str(),folder?"--getexistingdirectory":"--getopenfilename",nullptr);
        else if(folder) execl(tool.c_str(),tool.c_str(),"--file-selection","--directory",nullptr);
        else execl(tool.c_str(),tool.c_str(),"--file-selection",nullptr);
        _exit(127);
    }
    close(pipefd[1]); Str text; char buf[1024]; ssize_t n;
    while((n=read(pipefd[0],buf,sizeof buf))>0) if(text.size()<32768) text.append(buf,size_t(n));
    close(pipefd[0]); int status=0;
    if(child<0 || waitpid(child,&status,0)!=child) return {};
    if(!WIFEXITED(status)||WEXITSTATUS(status)!=0) return {true,{}};
    while(!text.empty() && (text.back()=='\n'||text.back()=='\r')) text.pop_back();
    return {true,fs::u8path(text)};
#endif
}
