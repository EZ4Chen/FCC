#include <fcc/language.hpp>
// Per-user installation of the native pair. Factorio manages its own Mods.
#include "service.hpp"
#include <windows.h>

namespace fcc {
fs::path appDirectory(){
    auto count=GetEnvironmentVariableW(L"LOCALAPPDATA",nullptr,0);
    ensure(count>1,fcc::tr("找不到用户数据目录 LOCALAPPDATA","LOCALAPPDATA was not found"));
    wstring path(count,L'\0');
    auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",path.data(),count);
    ensure(n>0&&n<count,fcc::tr("无法读取用户数据目录 LOCALAPPDATA","Could not read LOCALAPPDATA"));
    path.resize(n);
    ensure(fs::path(path).is_absolute(),fcc::tr("LOCALAPPDATA 必须是绝对路径","LOCALAPPDATA must be an absolute path"));
    return fs::path(path)/L"FactoryCC";
}
namespace {
constexpr auto title=L"FactoryCC " FCC_VERSION;

string utf8(const wstring& v){
    string s(WideCharToMultiByte(CP_UTF8,0,v.data(),int(v.size()),nullptr,0,nullptr,nullptr),0);
    WideCharToMultiByte(CP_UTF8,0,v.data(),int(v.size()),s.data(),int(s.size()),nullptr,nullptr);
    return s;
}
void installPair(const fs::path& app,const string& exe,const string& dll){
    fs::create_directories(app);
    struct File {
        HANDLE h;
        ~File(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    } lock{CreateFileW((app/L".install.lock").c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                       FILE_FLAG_DELETE_ON_CLOSE,nullptr)};
    if(lock.h==INVALID_HANDLE_VALUE)throw wstring(fcc::tr(L"无法锁定安装目录，请确认没有其他安装任务\n",L"Could not lock the installation folder. Check for another installation in progress.\n"))+app.native();
    auto program=app/L"FactoryCC.exe",engine=app/L"factorycc.dll";
    bool hasProgram=fs::exists(program),hasEngine=fs::exists(engine);
    if(hasProgram&&hasEngine&&readFile(program)==exe&&readFile(engine)==dll)return;
    for(auto& file:{program,engine})if(fs::exists(file)){
        File probe{CreateFileW(file.c_str(),GENERIC_WRITE|DELETE,0,nullptr,OPEN_EXISTING,0,nullptr)};
        if(probe.h==INVALID_HANDLE_VALUE)throw wstring(fcc::tr(L"请退出游戏和 FactoryCC 后重试。无法更新\n",L"Close the game and FactoryCC, then try again. Could not update\n"))+file.native();
    }
    auto dir=app/(".install-"+id());
    auto newExe=dir/L"new.exe",newDll=dir/L"new.dll",oldExe=dir/L"old.exe",oldDll=dir/L"old.dll";
    ensure(fs::create_directory(dir),fcc::tr("无法创建安装暂存目录","Could not create the staging folder"));
    auto rename=[](const fs::path& src,const fs::path& dest){
        return MoveFileExW(src.c_str(),dest.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
    };
    // Withdraw the entry point first. Publish it last, when its matching
    // engine is in place. Never replace a file another process put there.
    bool savedExe=false,savedDll=false,publishedDll=false;
    try{
        saveFile(newExe,exe);
        saveFile(newDll,dll);
        ensure(readFile(newExe)==exe&&readFile(newDll)==dll,fcc::tr("安装暂存文件校验失败","Verification of staged installation files failed"));
        if(hasProgram)ensure(savedExe=rename(program,oldExe),fcc::tr("无法备份 FactoryCC.exe","Could not back up FactoryCC.exe"));
        if(hasEngine)ensure(savedDll=rename(engine,oldDll),fcc::tr("无法备份 factorycc.dll","Could not back up factorycc.dll"));
        ensure(publishedDll=rename(newDll,engine),fcc::tr("无法安装 factorycc.dll","Could not install factorycc.dll"));
        ensure(rename(newExe,program),fcc::tr("无法安装 FactoryCC.exe","Could not install FactoryCC.exe"));
    }catch(...){
        bool restored=(!publishedDll||rename(engine,newDll))&&(!savedDll||rename(oldDll,engine))
                       &&(!savedExe||rename(oldExe,program));
        DeleteFileW(newExe.c_str());
        DeleteFileW(newDll.c_str());
        if(!restored)throw wstring(fcc::tr(L"原程序恢复受阻，已保留备份\n",L"Could not restore the previous installation. The backup is at\n"))+dir.native();
        RemoveDirectoryW(dir.c_str());
        throw;
    }
    if(savedExe)DeleteFileW(oldExe.c_str());
    if(savedDll)DeleteFileW(oldDll.c_str());
    RemoveDirectoryW(dir.c_str());
}
bool copyOption(const wstring& option){
    auto window=CreateWindowW(L"STATIC",L"FactoryCC",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window)return false;
    bool copied=false;
    if(OpenClipboard(window)){
        auto bytes=(option.size()+1)*sizeof(wchar_t);
        auto buffer=GlobalAlloc(GMEM_MOVEABLE,bytes);
        if(buffer){
            if(auto text=GlobalLock(buffer)){
                memcpy(text,option.c_str(),bytes);
                GlobalUnlock(buffer);
                copied=EmptyClipboard()&&SetClipboardData(CF_UNICODETEXT,buffer);
            }
            if(!copied)GlobalFree(buffer);
        }
        CloseClipboard();
    }
    DestroyWindow(window);
    return copied;
}
void output(DWORD channel,const wstring& message){
    auto text=utf8(message+L"\n");
    DWORD out;
    WriteFile(GetStdHandle(channel),text.data(),DWORD(text.size()),&out,nullptr);
}
}
int install(const fs::path& source,const string& dll,bool silent){
    try{
        auto app=appDirectory();
        const auto option=L"\""+(app/L"FactoryCC.exe").native()+L"\" --launch %command%";
        if(!silent){
            auto msg=fcc::tr(L"将本机程序安装到\n",L"Install the local backend in\n")+app.native()+
                     fcc::tr(L"\n\n请启用 Factory Planner 和同一构建的 FactoryCC。内部测试请使用随包附带的 Mod。"
                             L"\n不会改动游戏目录和 Steam 设置。\n\n现在安装吗？",
                             L"\n\nEnable Factory Planner and the matching FactoryCC mod. For test builds, use the mod in this package."
                             L"\nThe installer leaves your game folder and Steam settings unchanged.\n\nInstall now?");
            if(MessageBoxW(nullptr,msg.c_str(),title,MB_YESNO|MB_ICONQUESTION)!=IDYES)return 0;
        }
        installPair(app,readFile(source),dll);
        if(silent)output(STD_OUTPUT_HANDLE,option);
        else{
            auto msg=fcc::tr(L"安装完成。请在 Steam 的「异星工厂 → 属性 → 通用 → 启动选项」中粘贴这一整行\n\n",L"Installation complete. In Steam, open Factorio → Properties → General → Launch Options and paste the entire line below.\n\n")+
                     option+fcc::tr(L"\n\n请保留 %command% 原样。游戏内启用 Factory Planner 和 FactoryCC。\n\n复制启动选项到剪贴板吗？",L"\n\nKeep %command% exactly as shown. Enable Factory Planner and FactoryCC in the game.\n\nCopy launch options to the clipboard?");
            if(MessageBoxW(nullptr,msg.c_str(),title,MB_YESNO|MB_ICONINFORMATION)==IDYES&&!copyOption(option))
                MessageBoxW(nullptr,option.c_str(),title,MB_OK);
        }
        return 0;
    }catch(const wstring& e){throw runtime_error(utf8(e));}
    catch(const fs::filesystem_error& e){throw runtime_error(utf8(fcc::tr(L"安装目录不可用\n",L"Installation folder unavailable\n")+e.path1().native()));}
}
}
