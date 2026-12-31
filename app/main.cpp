#include "service.hpp"
#include <iostream>
#include <limits>

namespace fcc {
int portNumber(const string& text){
    unsigned value=0;
    const auto end=text.data()+text.size();
    const auto [next,error]=from_chars(text.data(),end,value);
    ensure(error==errc{}&&next==end&&value>0&&value<=65535,fcc::tr("端口无效","Invalid port"));
    return value;
}
int run(const vector<string>& argv){
    const size_t argc=argv.size();
    ServerOptions opts;
    if(argc==3&&argv[1]=="--export-font"){
        desktopConsole(false);
        ensure(!argv[2].empty(),tr("请输入导出目录","Choose an export folder"));
        auto path=fs::absolute(fs::path(u8string(argv[2].begin(),argv[2].end())));
        exportFont(path);
        cout<<tr("已导出字体和终端配置。","Font and terminal profile exported.")<<endl;
        return 0;
    }
    if(argc==2&&string_view(argv[1])=="--version"){
        desktopConsole(false);
        cout<<"FactoryCC " FCC_VERSION "\nBuild " FCC_BUILD "\nCommit " FCC_COMMIT "\n"
              "API "<<FCC_API<<"\nPlatform " FCC_PLATFORM " "<<architecture<<"\nCUDA "<<backendInfo().at("cuda_compiled")<<'\n';
        return 0;
    }
    if(argc==2&&(string_view(argv[1])=="--licenses"||string_view(argv[1])=="--readme")){
        desktopConsole(false);
        if(string_view(argv[1])=="--readme")cout<<resource(tr("FCC_GUIDE_MD","FCC_GUIDE_EN_MD"));
        else{
            cout<<"FactoryCC (FCC) - GPL-3.0-only\nhttps://github.com/EZ4Chen/FCC\n"
                <<resource("FCC_COPYING")<<"\ncpp-httplib\n"<<resource("FCC_LICENSE_HTTPLIB")<<"\nnlohmann/json\n"
                <<resource("FCC_LICENSE_JSON")<<"\nPicoSHA2\n"<<resource("FCC_LICENSE_PICOSHA2")
                <<"\ncppcodec\n"<<resource("FCC_LICENSE_CPPCODEC")<<"\nzlib\n"<<resource("FCC_LICENSE_ZLIB")
                <<"\nHiGHS 1.11.0\n"<<resource("FCC_LICENSE_HIGHS")
                <<"\nFTXUI 6.1.9\n"<<resource("FCC_LICENSE_FTXUI")
                <<"\nFusion Pixel 12px Mono zh-Hans\n"<<resource("FCC_LICENSE_PIXEL");
#ifdef FCC_CUDA
            cout<<"\nCUDA EULA\n"<<resource("FCC_EULA_TXT")<<"\nCUDA LICENSE\n"<<resource("FCC_LICENSE");
#endif
        }
        return 0;
    }
    bool web=false,companion=false,tui=false;
    Evaluation fb{};
    for(size_t i=1;i<argc;++i){
        auto arg=string_view(argv[i]);
        auto value=[&]() -> string {ensure(i+1<argc,fcc::tr("参数缺少值","Missing argument value"));return argv[++i];};
        if(arg=="--quiet")opts.quiet=true;
        else if(arg=="--web")web=true;
        else if(arg=="--companion")companion=true;
        else if(arg=="--tui")tui=true;
#ifdef _WIN32
        else if(arg=="--window")opts.window=true;
        else if(arg=="--pixel")opts.pixel=true;
#endif
        else if(arg=="--http")opts.httpPort=portNumber(value());
        else if(arg=="--udp")opts.udpPort=portNumber(value());
        else if(arg=="--history-dir"){
            auto path=value();
            ensure(!path.empty(),tr("请输入历史目录","Specify a history directory"));
            opts.historyOverride=fs::path(u8string(path.begin(),path.end()));
        }
        else if(arg=="--fb"){
            auto path=value();
            fb.root=fs::absolute(fs::path(u8string(path.begin(),path.end())));
            ensure(fb.available(),fcc::tr("找不到指明的 FactoryBench 工作环境","The specified FactoryBench workspace was not found"));
        }else if(arg=="--fb-timeout"){
            auto text=value();
            ensure(!text.empty()&&text.size()<=7&&text.find_first_not_of("0123456789")==string::npos,
                   fcc::tr("验收时限需要填写正整数秒数","Enter a positive whole number of seconds for the acceptance test"));
            auto seconds=stoul(text);
            ensure(seconds>0&&seconds<=numeric_limits<uint32_t>::max()/1000,fcc::tr("验收时限超过允许范围","Acceptance test time limit is out of range"));
            fb.timeout=chrono::seconds(seconds);
        }else if(arg=="--launch"){
            ensure(i+1<argc,fcc::tr("请在 --launch 后提供 Factorio 程序与游戏参数","Specify the Factorio executable and game arguments after --launch"));
            ensure(string_view(argv[i+1])!="%command%",fcc::tr("请把启动选项粘贴到 Steam 的异星工厂属性中，由 Steam 展开 %command%","Paste the launch options into Factorio's properties in Steam so Steam can expand %command%"));
            opts.quiet=true;
            for(++i;i<argc;++i)opts.game.emplace_back(argv[i]);
        }else if(arg=="--help"){
            desktopConsole(false);
            cout<<"FactoryCC " FCC_VERSION "\n"
#ifdef FCC_INSTALL
                  "  FactoryCC --install [--quiet]\n"
#endif
                  "  FactoryCC --version | --readme | --licenses\n"
                  "  FactoryCC --export-font DIR\n"
#ifdef _WIN32
                  "  FactoryCC [--window | --pixel] [--udp PORT]\n"
#endif
                  "  FactoryCC [--tui] [--udp PORT] [--companion] [--launch factorio ...]\n"
                  "  FactoryCC --web [--http 18432] [--udp PORT]\n"
                  "  Options: [--quiet] [--history-dir DIR] [--fb FactoryBench-install-dir] [--fb-timeout seconds]\n";
            return 0;
        }else throw invalid_argument(fcc::tr("未知参数，请用 --help 查看","Unknown argument. Use --help to see available options"));
    }
    opts.settings=readPreferences();
    if(opts.settings.locale!="auto")language=clientLanguage(opts.settings.locale);
    if(web){
        ensure(!companion&&opts.game.empty(),fcc::tr("--web 不能与 --companion 或 --launch 同时使用","--web cannot be combined with --companion or --launch"));
        if(!opts.httpPort)opts.httpPort=opts.settings.http;
    }else{
        ensure(!opts.httpPort,fcc::tr("--http 仅用于指定网页端口，请同时提供 --web","--http sets the web port. Specify --web as well"));
        if(!opts.udpPort)opts.udpPort=opts.settings.udp;
    }
#ifdef _WIN32
    const bool interactive=!opts.quiet&&!web&&!companion&&!tui;
    ensure(!(opts.window&&opts.pixel)&&(!(opts.window||opts.pixel)||interactive),
           tr("请单独启动 --window 或 --pixel。","Use --window or --pixel on its own in interactive mode."));
    if(interactive){
        // Select the host before applying its font. The desktop preference
        // must never pull an attached terminal or pipe into a window.
        const bool desktop=launchedFromDesktop();
        if(!opts.window){
            opts.window=opts.pixel||desktop;
            opts.pixel=opts.window&&(opts.pixel||opts.settings.pixelWindow);
        }
    }
#endif
    if(!opts.quiet&&!opts.window)desktopConsole(true);
    opts.terminal=opts.window||(!opts.quiet&&!web&&!companion&&terminalAttached());
    ensure(!tui||opts.terminal,tr("--tui 需要交互终端和普通游戏模式","--tui requires an interactive game-mode terminal"));
    Jobs jobs{Compiler(move(fb)),opts};
    return serve(jobs,opts);
}
}
