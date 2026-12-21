#include <fcc/language.hpp>
// Per-user installation of the executable. Factorio manages its own Mods.
#include "desktop.hpp"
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
string utf8(const wstring& v){
    string s(WideCharToMultiByte(CP_UTF8,0,v.data(),int(v.size()),nullptr,0,nullptr,nullptr),0);
    WideCharToMultiByte(CP_UTF8,0,v.data(),int(v.size()),s.data(),int(s.size()),nullptr,nullptr);
    return s;
}
namespace {
constexpr auto title=L"FactoryCC " FCC_VERSION;

void installProgram(const fs::path& app,const fs::path& source){
    fs::create_directories(app);
    struct File {
        HANDLE h;
        ~File(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    } lock{CreateFileW((app/L".install.lock").c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                       FILE_FLAG_DELETE_ON_CLOSE,nullptr)};
    if(lock.h==INVALID_HANDLE_VALUE)throw wstring(fcc::tr(L"无法锁定安装目录，请确认没有其他安装任务\n",L"Could not lock the installation folder. Check for another installation in progress.\n"))+app.native();
    const auto program=app/L"FactoryCC.exe";
    if(fs::exists(program)&&fs::equivalent(source,program))return;
    // Stage on the destination volume. A failed copy never touches the current installation.
    const auto staged=app/(".install-"+id()+".exe");
    fs::copy_file(source,staged);
    try{
        ensure(readFile(staged)==readFile(source),tr("安装暂存文件校验失败","Verification of the staged executable failed"));
        ensure(MoveFileExW(staged.c_str(),program.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE,
               tr("无法更新 FactoryCC.exe，请先退出已运行的后端","Could not update FactoryCC.exe. Close the running backend first"));
    }catch(...){
        DeleteFileW(staged.c_str());
        throw;
    }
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
int install(const fs::path& source,bool silent){
    try{
        auto app=appDirectory();
        const wstring option=L"--enable-lua-udp 18434";
        if(!silent){
            auto msg=fcc::tr(L"将本机程序安装到\n",L"Install the local backend in\n")+app.native()+
                     fcc::tr(L"\n\n请启用 Factory Planner 和同一构建的 FactoryCC。内部测试请使用随包附带的 Mod。"
                             L"\n不会改动游戏目录和 Steam 设置。\n\n现在安装吗？",
                             L"\n\nEnable Factory Planner and the matching FactoryCC mod. For test builds, use the mod in this package."
                             L"\nThe installer leaves your game folder and Steam settings unchanged.\n\nInstall now?");
            if(MessageBoxW(nullptr,msg.c_str(),title,MB_YESNO|MB_ICONQUESTION)!=IDYES)return 0;
        }
        installProgram(app,source);
        if(silent)output(STD_OUTPUT_HANDLE,option);
        else{
            auto msg=fcc::tr(L"安装完成。请在 Steam 的「异星工厂 → 属性 → 通用 → 启动选项」中粘贴这一整行\n\n",L"Installation complete. In Steam, open Factorio → Properties → General → Launch Options and paste the entire line below.\n\n")+
                     option+fcc::tr(L"\n\n请替换旧的 FCC 启动命令，保留其他游戏参数。需要编译时再双击下方程序，在 FCC 中导入规划并点击「连接后端」。\n",
                                    L"\n\nReplace the previous FCC launch command and keep other game options. When ready to compile, run the program below, import a plan in FCC and click Connect.\n")+
                     (app/L"FactoryCC.exe").native()+fcc::tr(L"\n\n复制启动选项到剪贴板吗？",L"\n\nCopy launch options to the clipboard?");
            if(MessageBoxW(nullptr,msg.c_str(),title,MB_YESNO|MB_ICONINFORMATION)==IDYES&&!copyOption(option))
                MessageBoxW(nullptr,option.c_str(),title,MB_OK);
        }
        return 0;
    }catch(const wstring& e){throw runtime_error(utf8(e));}
    catch(const fs::filesystem_error& e){throw runtime_error(utf8(fcc::tr(L"安装目录不可用\n",L"Installation folder unavailable\n")+e.path1().native()));}
}
}
