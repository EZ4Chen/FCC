#include "service.hpp"
#include <iostream>
#include <limits>

namespace fcc {
namespace {
int port(const string& text){
    unsigned value=0;
    const auto end=text.data()+text.size();
    const auto [next,error]=from_chars(text.data(),end,value);
    ensure(error==errc{}&&next==end&&value>0&&value<=65535,fcc::tr("端口无效","Invalid port"));
    return value;
}
}
int run(const vector<string>& argv){
    const size_t argc=argv.size();
    ServerOptions opts;
    if(argc==2&&string_view(argv[1])=="--version"){
        desktopConsole(false);
        cout<<"FactoryCC " FCC_VERSION "\nBuild " FCC_BUILD "\nCommit " FCC_COMMIT "\n"
              "Platform " FCC_PLATFORM " "<<architecture<<"\nCUDA "<<backendInfo().at("cuda_compiled")<<'\n';
        return 0;
    }
    if(argc==2&&(string_view(argv[1])=="--licenses"||string_view(argv[1])=="--readme")){
        desktopConsole(false);
        if(string_view(argv[1])=="--readme")cout<<resource(tr("FCC_GUIDE_MD","FCC_GUIDE_EN_MD"));
        else{
            cout<<"FactoryCC (FCC) - GPL-3.0-only\nhttps://github.com/EZ4Chen/FCC\n"
                <<resource("FCC_COPYING")<<"\ncpp-httplib\n"<<resource("FCC_LICENSE_HTTPLIB")<<"\nnlohmann/json\n"
                <<resource("FCC_LICENSE_JSON")<<"\nPicoSHA2\n"<<resource("FCC_LICENSE_PICOSHA2")
                <<"\ncppcodec\n"<<resource("FCC_LICENSE_CPPCODEC")<<"\nzlib\n"<<resource("FCC_LICENSE_ZLIB");
#ifdef FCC_CUDA
            cout<<"\nCUDA EULA\n"<<resource("FCC_EULA_TXT")<<"\nCUDA LICENSE\n"<<resource("FCC_LICENSE");
#endif
        }
        return 0;
    }
    bool web=false,companion=false;
    Evaluation fb{};
    for(size_t i=1;i<argc;++i){
        auto arg=string_view(argv[i]);
        auto value=[&]() -> string {ensure(i+1<argc,fcc::tr("参数缺少值","Missing argument value"));return argv[++i];};
        if(arg=="--quiet")opts.quiet=true;
        else if(arg=="--web")web=true;
        else if(arg=="--companion")companion=true;
        else if(arg=="--http")opts.httpPort=port(value());
        else if(arg=="--udp")opts.udpPort=port(value());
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
                  "  FactoryCC [--companion] [--launch factorio ...]  (Mod UDP 18433)\n"
                  "  FactoryCC --web [--http 18432] [--udp PORT]\n"
                  "  Options: [--quiet] [--fb FactoryBench-project-root] [--fb-timeout seconds]\n";
            return 0;
        }else throw invalid_argument(fcc::tr("未知参数，请用 --help 查看","Unknown argument. Use --help to see available options"));
    }
    if(web){
        ensure(!companion&&opts.game.empty(),fcc::tr("--web 不能与 --companion 或 --launch 同时使用","--web cannot be combined with --companion or --launch"));
        if(!opts.httpPort)opts.httpPort=18432;
    }else{
        ensure(!opts.httpPort,fcc::tr("--http 仅用于指定网页端口，请同时提供 --web","--http sets the web port. Specify --web as well"));
        ensure(!opts.udpPort||opts.udpPort==ServerOptions::modPort,
               tr("游戏 Mod 只连接本机 UDP 18433。独立测试请使用 --web --udp <端口>。",
                  "The game mod connects to UDP 18433 only. Use --web --udp <port> for isolated tests."));
        opts.udpPort=ServerOptions::modPort;
    }
    if(!opts.quiet)desktopConsole(true);
    Jobs jobs{Compiler(move(fb))};
    return serve(jobs,opts);
}
}
