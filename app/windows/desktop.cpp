#include "desktop.hpp"
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <iostream>
#include <thread>

namespace fcc {
namespace {
bool redirected(DWORD channel){
    auto type=GetFileType(GetStdHandle(channel));
    return type==FILE_TYPE_PIPE||type==FILE_TYPE_DISK;
}
// Windows quotes backslashes immediately before a quote or closing delimiter.
wstring quote(const wstring& s){
    wstring out=L"\"";
    size_t slashes=0;
    for(auto c:s){
        if(c==L'\\'){++slashes;continue;}
        if(c==L'"')out.append(slashes+1,L'\\');
        out.append(slashes,L'\\');slashes=0;out+=c;
    }
    out.append(2*slashes,L'\\');out+=L'"';
    return out;
}
BOOL WINAPI stopServer(DWORD event){
    if(event!=CTRL_C_EVENT&&event!=CTRL_BREAK_EVENT)return FALSE;
    requestShutdown();return TRUE;
}
}
void watchForShutdown(){
    ensure(SetConsoleCtrlHandler(stopServer,TRUE)!=0,tr("无法监听退出信号","Could not register console handler"));
}
void openBrowser(const string& url){
    ShellExecuteA(nullptr,"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
void notifyDesktop(const string& message){
    // Only the single job worker publishes a completion. A short-lived icon
    // owns its own window and never takes focus away from Factorio.
    static jthread visible;
    visible=jthread([message](stop_token stop){
        HWND window=CreateWindowExW(0,L"STATIC",L"FactoryCC",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
        if(!window)return;
        NOTIFYICONDATAW icon{};
        icon.cbSize=sizeof(icon);icon.hWnd=window;icon.uID=1;
        icon.uFlags=NIF_ICON|NIF_TIP;
        icon.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));
        wcscpy_s(icon.szTip,L"FactoryCC");
        if(Shell_NotifyIconW(NIM_ADD,&icon)){
            icon.uFlags=NIF_INFO;
            icon.dwInfoFlags=NIIF_INFO|NIIF_NOSOUND;
            wcscpy_s(icon.szInfoTitle,L"FactoryCC");
            MultiByteToWideChar(CP_UTF8,0,message.c_str(),-1,icon.szInfo,int(size(icon.szInfo)));
            Shell_NotifyIconW(NIM_MODIFY,&icon);
            const auto until=Clock::now()+chrono::seconds(12);
            while(!stop.stop_requested()&&Clock::now()<until){
                MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
                MSG event;
                while(PeekMessageW(&event,nullptr,0,0,PM_REMOVE))DispatchMessageW(&event);
            }
            Shell_NotifyIconW(NIM_DELETE,&icon);
        }
        DestroyWindow(window);
    });
}
string systemCurl(){
    wchar_t path[MAX_PATH];
    auto n=GetSystemDirectoryW(path,MAX_PATH);
    if(!n||n>=MAX_PATH)return {};
    return utf8(wstring(path,n)+L"\\curl.exe");
}
int runProcess(const vector<string>& args,stop_token cancel){
    auto wide=[](const string& s){
        if(s.empty())return wstring{};
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
        ensure(n>0,tr("启动参数编码无效","Invalid game argument encoding"));
        wstring result(n,0);
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),result.data(),n);
        return result;
    };
    wstring cmd;
    for(auto& arg:args){
        if(!cmd.empty())cmd+=L' ';
        cmd+=quote(wide(arg));
    }
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION p{};
    ensure(CreateProcessW(wide(args[0]).c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&p)!=0,
           fcc::tr("无法启动程序，请检查路径","Could not start the program. Check the executable path"));
    CloseHandle(p.hThread);
    DWORD code=0;
    bool complete;
    {
        stop_callback quit(cancel,[&]{TerminateProcess(p.hProcess,1);});
        complete=WaitForSingleObject(p.hProcess,INFINITE)==WAIT_OBJECT_0&&GetExitCodeProcess(p.hProcess,&code);
    }
    CloseHandle(p.hProcess);
    ensure(complete,fcc::tr("读取退出状态失败","Could not read the exit status"));
    return int(code);
}
// A console-subsystem executable inherits the shell console. Explorer
// creates a private one instead. Never detach a caller's console or pipe.
bool launchedFromDesktop(){
    DWORD self{};
    if(redirected(STD_OUTPUT_HANDLE)||redirected(STD_INPUT_HANDLE))return false;
    if(!GetConsoleWindow())return true;
    if(GetConsoleProcessList(&self,1)!=1||self!=GetCurrentProcessId())return false;
    return FreeConsole()!=FALSE;
}
// Only an explicit console launch or a non-interactive service needs a console.
// Preserve redirected pipes used by command line tools and tests.
void desktopConsole(bool open){
    if(redirected(STD_OUTPUT_HANDLE))return;
    // The CRT already owns live stdin/stdout in an inherited console.
    // Reopening CONIN$/CONOUT$ closes handles also used by GetStdHandle.
    if(GetConsoleWindow()){
        SetConsoleOutputCP(CP_UTF8);
        return;
    }
    if(open&&AllocConsole()){
        SetConsoleTitleW(L"FactoryCC " FCC_VERSION);
        // Respect existing shells and terminal profiles. Only resize the
        // private classic console created for this launch.
        if(IsWindowVisible(GetConsoleWindow())){
            CONSOLE_FONT_INFOEX face{};
            face.cbSize=sizeof(face);
            auto output=GetStdHandle(STD_OUTPUT_HANDLE);
            if(GetCurrentConsoleFontEx(output,FALSE,&face)){
                face.dwFontSize.Y=SHORT(face.dwFontSize.Y*9/8+1);
                face.dwFontSize.X=0;
                SetCurrentConsoleFontEx(output,FALSE,&face);
            }
        }
    }
    if(!GetConsoleWindow())return;
    SetConsoleOutputCP(CP_UTF8);
    FILE* f=nullptr;
    if(open&&!redirected(STD_INPUT_HANDLE)){
        freopen_s(&f,"CONIN$","r",stdin);
        cin.clear();
    }
    freopen_s(&f,"CONOUT$","w",stdout);
    if(!redirected(STD_ERROR_HANDLE))freopen_s(&f,"CONOUT$","w",stderr);
}
bool terminalAttached(){
    DWORD mode{};
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE),&mode)&&GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE),&mode);
}
void failure(const char* error){
    if(redirected(STD_ERROR_HANDLE)){
        cerr<<"FactoryCC: "<<error<<endl;
        return;
    }
    int len=MultiByteToWideChar(CP_UTF8,0,error,-1,nullptr,0);
    wstring message(size_t(len),0);
    MultiByteToWideChar(CP_UTF8,0,error,-1,message.data(),len);
    MessageBoxW(nullptr,message.c_str(),fcc::tr(L"FactoryCC · 启动失败",L"FactoryCC · Startup failed"),MB_ICONERROR|MB_OK);
}

int desktopMain(int argc,wchar_t** argv){
    if(argc>=2&&wstring_view(argv[1])==L"--install"){
        ensure(argc==2||(argc==3&&wstring_view(argv[2])==L"--quiet"),tr("用法 FactoryCC.exe --install [--quiet]","Usage: FactoryCC.exe --install [--quiet]"));
        if(argc==3)desktopConsole(false);
        wstring path(32768,0);
        auto length=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
        ensure(length>0&&length<path.size(),tr("无法定位程序","Could not locate the application"));
        path.resize(length);
        if(argc==2)launchedFromDesktop();
        return install(path,argc==3);
    }
    vector<string> args;
    for(int i=0;i<argc;++i)args.push_back(utf8(argv[i]));
    return run(args);
}
void readyBanner(const ServerOptions& opts){
    HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if(opts.quiet||!GetConsoleScreenBufferInfo(out,&info)){
        cout<<"FactoryCC " FCC_VERSION " HTTP "<<opts.httpPort<<" UDP "<<opts.udpPort<<endl;
        return;
    }
    const WORD normal=info.wAttributes;
    auto ink=[&](WORD colour,wstring_view text){
        DWORD written;
        SetConsoleTextAttribute(out,colour);
        WriteConsoleW(out,text.data(),DWORD(text.size()),&written,nullptr);
    };
    constexpr WORD cyan=11,green=10,gold=14,white=15,grey=7;
    const bool wide=info.srWindow.Right-info.srWindow.Left+1>=68;
    if(wide){
        ink(cyan,L"\r\n   ███████╗ ██████╗ ██████╗");
        ink(white,L"     FactoryCC  " FCC_VERSION L"\r\n");
        ink(cyan,L"   ██╔════╝██╔════╝██╔════╝");
        ink(grey,L"     FACTORIO  /  BLUEPRINT COMPILER\r\n");
        ink(cyan,L"   █████╗  ██║     ██║      \r\n");
        ink(green,L"   ██╔══╝  ██║     ██║     ");
        ink(gold,L"     PLAN  >>>  ROUTE  >>>  BUILD\r\n");
        ink(green,L"   ██║     ╚██████╗╚██████╗\r\n");
        ink(green,L"   ╚═╝      ╚═════╝ ╚═════╝");
        ink(gold,L"     [=]=>[=]=>[=]=>[=]=>[=]=>[=]\r\n\r\n");
    }else ink(cyan,L"\r\n  FactoryCC  " FCC_VERSION L"\r\n");
    ink(green,L"   READY    ");
    ink(white,fcc::tr(L"等待客户端连接\r\n",L"Waiting for a client\r\n"));
    if(opts.udpPort){
        ink(cyan,L"   GAME     ");
        ink(white,L"udp://127.0.0.1:"+to_wstring(opts.udpPort)+L"\r\n");
    }
    if(opts.httpPort){
        ink(cyan,L"   WEB      ");
        ink(white,L"http://127.0.0.1:"+to_wstring(opts.httpPort)+L"/\r\n");
    }
    ink(grey,L"\r\n   Press Ctrl+C to stop FactoryCC.\r\n\r\n");
    SetConsoleTextAttribute(out,normal);
}
}
int wmain(int argc,wchar_t** argv){
    fcc::LanguageScope locale(PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_CHINESE
        ?fcc::Language::Chinese:fcc::Language::English);
    const UINT previous=GetConsoleOutputCP();
    int result=1;
    try{result=fcc::desktopMain(argc,argv);}
    catch(const std::exception& e){fcc::failure(e.what());}
    if(previous&&GetConsoleWindow()&&GetConsoleOutputCP()!=previous)SetConsoleOutputCP(previous);
    return result;
}
