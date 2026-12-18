#include "service.hpp"
#include <windows.h>
#include <cstdio>
#include <iostream>
namespace fcc {
namespace {
bool redirected(DWORD channel){
    auto type=GetFileType(GetStdHandle(channel));
    return type==FILE_TYPE_PIPE||type==FILE_TYPE_DISK;
}
// Only the manually started server needs a console for closing it.
// Preserve redirected pipes used by command line tools and tests.
void desktopConsole(bool open){
    if(redirected(STD_OUTPUT_HANDLE))return;
    if(!AttachConsole(ATTACH_PARENT_PROCESS)&&open&&!GetConsoleWindow()&&AllocConsole())
        SetConsoleTitleW(L"FactoryCC " FCC_VERSION);
    if(!GetConsoleWindow())return;
    SetConsoleOutputCP(CP_UTF8);
    FILE* f=nullptr;
    freopen_s(&f,"CONOUT$","w",stdout);
    if(!redirected(STD_ERROR_HANDLE))freopen_s(&f,"CONOUT$","w",stderr);
}
void failure(const char* error){
    if(redirected(STD_ERROR_HANDLE)){
        cerr<<"FactoryCC: "<<error<<endl;
        return;
    }
    int len=MultiByteToWideChar(CP_UTF8,0,error,-1,nullptr,0);
    wstring message(size_t(len),0);
    MultiByteToWideChar(CP_UTF8,0,error,-1,message.data(),len);
    MessageBoxW(nullptr,message.c_str(),L"FactoryCC · 启动失败",MB_ICONERROR|MB_OK);
}
int port(const wstring& text){
    ensure(!text.empty()&&text.find_first_not_of(L"0123456789")==wstring::npos,"端口无效");
    int value=stoi(text);
    ensure(value>0&&value<=65535,"端口无效");
    return value;
}
int run(int argc,wchar_t** argv){
    wstring path(32768,0);
    path.resize(GetModuleFileNameW(nullptr,path.data(),DWORD(path.size())));
    ServerOptions opts;
    if(argc==2&&wstring_view(argv[1])==L"--version"){
        desktopConsole(false);
        cout<<"FactoryCC " FCC_VERSION "\nBuild " FCC_BUILD "\nCommit " FCC_COMMIT "\n";
        return 0;
    }
    if(argc==2&&(wstring_view(argv[1])==L"--licenses"||wstring_view(argv[1])==L"--readme")){
        desktopConsole(false);
        if(wstring_view(argv[1])==L"--readme")cout<<resource(L"FCC_GUIDE_MD");
        else{
            cout<<"FactoryCC (FCC) - GPL-3.0-only\nhttps://github.com/EZ4Chen/FCC\n"
                <<resource(L"FCC_COPYING")<<"\ncpp-httplib\n"<<resource(L"FCC_LICENSE_HTTPLIB")<<"\nnlohmann/json\n"
                <<resource(L"FCC_LICENSE_JSON")<<"\nzlib\n"<<resource(L"FCC_LICENSE_ZLIB");
#ifdef FCC_CUDA
            cout<<"\nCUDA EULA\n"<<resource(L"FCC_EULA_TXT")<<"\nCUDA LICENSE\n"<<resource(L"FCC_LICENSE");
#endif
        }
        return 0;
    }
    // Delay-load the compiler only after verifying the exact DLL paired at build time.
    {
        auto engine=fs::path(path).parent_path()/L"factorycc.dll";
        ensure(fs::is_regular_file(engine),"请将 factorycc.dll 与 FactoryCC.exe 解压到同一个目录");
        auto dll=readFile(engine);
        ensure(sha256(dll)==resource(L"FCC_ENGINE_HASH"),"factorycc.dll 校验失败，请重新解压同一发行包");
        if(argc>=2&&wstring_view(argv[1])==L"--install"){
            ensure(argc==2||(argc==3&&wstring_view(argv[2])==L"--quiet"),"用法 FactoryCC.exe --install [--quiet]");
            if(argc==3)desktopConsole(false);
            return install(path,dll,argc==3);
        }
    }
    bool web=false,companion=false;
    Evaluation fb{};
    for(int i=1;i<argc;++i){
        auto arg=wstring_view(argv[i]);
        auto value=[&]() -> wstring {ensure(i+1<argc,"参数缺少值");return argv[++i];};
        if(arg==L"--quiet")opts.quiet=true;
        else if(arg==L"--web")web=true;
        else if(arg==L"--companion")companion=true;
        else if(arg==L"--http")opts.httpPort=port(value());
        else if(arg==L"--udp")opts.udpPort=port(value());
        else if(arg==L"--fb"){
            fb.root=fs::absolute(value());
            ensure(fb.available(),"找不到指明的 FactoryBench 工作环境");
        }else if(arg==L"--fb-timeout"){
            auto text=value();
            ensure(!text.empty()&&text.size()<=7&&text.find_first_not_of(L"0123456789")==wstring::npos,
                   "验收时限需要填写正整数秒数");
            auto seconds=stoul(text);
            ensure(seconds>0&&seconds<=MAXDWORD/1000,"验收时限超过允许范围");
            fb.timeout=chrono::seconds(seconds);
        }else if(arg==L"--launch"){
            ensure(i+1<argc,"请在 --launch 后提供 Factorio 程序与游戏参数");
            ensure(wstring_view(argv[i+1])!=L"%command%","请把启动选项粘贴到 Steam 的异星工厂属性中，由 Steam 展开 %command%");
            opts.quiet=true;
            for(++i;i<argc;++i)opts.game.emplace_back(argv[i]);
        }else if(arg==L"--help"){
            desktopConsole(false);
            cout<<"FactoryCC " FCC_VERSION "\n"
                  "  FactoryCC.exe --install [--quiet]\n"
                  "  FactoryCC.exe --version | --readme | --licenses\n"
                  "  FactoryCC.exe [--companion] [--udp 18433] [--launch factorio.exe ...]\n"
                  "  FactoryCC.exe --web [--http 18432] [--udp PORT]\n"
                  "  Options: [--quiet] [--fb FactoryBench-project-root] [--fb-timeout seconds]\n";
            return 0;
        }else throw invalid_argument("未知参数，请用 --help 查看");
    }
    if(web){
        ensure(!companion&&opts.game.empty(),"--web 不能与 --companion 或 --launch 同时使用");
        if(!opts.httpPort)opts.httpPort=18432;
    }else{
        ensure(!opts.httpPort,"--http 仅用于指定网页端口，请同时提供 --web");
        if(!opts.udpPort)opts.udpPort=18433;
    }
    if(!opts.quiet)desktopConsole(true);
    Jobs jobs{Compiler(move(fb))};
    return serve(jobs,opts);
}
}
void readyBanner(const ServerOptions& opts,bool cuda){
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
    ink(white,cuda?L"CPU + CUDA available\r\n":L"CPU\r\n");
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
    try{return fcc::run(argc,argv);}
    catch(const std::exception& e){fcc::failure(e.what());return 1;}
}
