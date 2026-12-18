#include <fcc/language.hpp>
#include "service.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <httplib.h>
#include <thread>
#include <iostream>
namespace fcc {
namespace {
using Endpoint=tuple<int,int,string,string>;
struct Transfer {
    Clock::time_point touched=Clock::now();
    int size=0;
    unsigned hash=0,replyHash=0;
    string upload,response;
    J reply(int i,J tag){
        int count=int((response.size()+pageSize-1)/pageSize);
        ensure(i>0&&i<=count,fcc::tr("未知的响应页","Unknown response page"));
        tag.update(J{{"page",i},{"pages",count},{"size",response.size()},{"checksum",replyHash},
                     {"data",response.substr((i-1)*pageSize,pageSize)}});
        return tag;
    }
};
class Loopback {
    SOCKET socket_=INVALID_SOCKET;
    map<Endpoint,Transfer> transfers;
    Jobs& jobs;
    // Identify the service on an occupied port without starting a session
    // unless the launcher actually intends to reuse it.
    static bool ready(const sockaddr_in& endpoint,bool allowSharing,string& otherBuild){
        SOCKET s=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        if(s==INVALID_SOCKET)return false;
        struct Close{SOCKET socket;~Close(){closesocket(socket);}} close{s};
        DWORD timeout=700;
        if(setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout))||
           ::connect(s,reinterpret_cast<const sockaddr*>(&endpoint),sizeof(endpoint)))return false;
        J request=allowSharing?J{{"op","hello"},{"mod_version",FCC_BUILD}}:J{{"op","health"}};
        auto rid=id(),data=encode(request.dump());
        auto wire=J{{"v",protocol},{"player",1},{"session",""},{"request",rid},{"page",1},{"pages",1},
                    {"size",data.size()},{"checksum",checksum(data)},{"data",data}}.dump();
        if(::send(s,wire.data(),int(wire.size()),0)!=int(wire.size()))return false;
        char buffer[4096];
        int n=::recv(s,buffer,sizeof(buffer),0);
        if(n<=0)return false;
        try{
            auto reply=parse(string_view(buffer,n));
            if(reply.at("v")!=protocol||reply.at("request")!=rid||reply.at("player")!=1||
               reply.at("session")!=""||reply.at("page")!=1||reply.at("pages")!=1)return false;
            auto response=str(reply.at("data"));
            if(reply.at("size")!=response.size()||reply.at("checksum")!=checksum(response))return false;
            auto hello=parse(decode(response));
            otherBuild=hello.value("build",hello.value("version",""));
            if(otherBuild.empty()&&hello.contains("diagnostic"))
                otherBuild=hello.at("diagnostic").value("backend","");
            if(!allowSharing||hello.value("build","")!=FCC_BUILD)return false;
            const auto& operations=hello.at("operations");
            for(auto op:{"prepare","compile","status","verify","blueprint"})
                if(find(operations.begin(),operations.end(),op)==operations.end())return false;
            sockaddr_in local{};int length=sizeof(local);
            if(getsockname(s,reinterpret_cast<sockaddr*>(&local),&length))return false;
            return hello.at("ok")==true&&hello.at("page_size")==pageSize&&
                   hello.at("game_port")==ntohs(local.sin_port)&&!str(hello.at("session")).empty();
        }catch(const exception&){return false;}
    }
    J accept(const J& packet,int port,J& tag){
        LanguageScope locale(clientLanguage(packet.value("locale","")));
        int player=number(packet.at("player"),1,INT_MAX,fcc::tr("玩家编号","Player ID"));
        string sid=str(packet.at("session")),rid=str(packet.at("request"));
        ensure(sid.size()<=64&&rid.size()<=64&&!rid.empty(),fcc::tr("请求编号过长","Request ID is too long"));
        tag={{"v",protocol},{"player",player},{"session",sid},{"request",rid}};
        ensure(packet.at("v")==protocol,fcc::tr("协议版本不一致，后端 " FCC_VERSION " 要求协议 1","Protocol mismatch. Backend " FCC_VERSION " requires protocol 1"));
        Endpoint key{port,player,sid,rid};
        auto now=Clock::now();
        size_t bytes=0;
        for(auto it=transfers.begin();it!=transfers.end();){
            auto& t=it->second;
            if(now-t.touched>chrono::minutes(2)){it=transfers.erase(it);continue;}
            bytes+=t.upload.size()+t.response.size();++it;
        }
        if(packet.contains("pull")){
            keys(packet,{"v","player","session","request","locale","pull"},fcc::tr("下载","Download"));
            ensure(transfers.contains(key),fcc::tr("找不到传输，请重新提交请求","Transfer not found. Submit the request again"));
            auto& t=transfers.at(key);t.touched=now;
            return t.reply(number(packet.at("pull"),1,INT_MAX,fcc::tr("下载页","Download page")),tag);
        }
        keys(packet,{"v","player","session","request","locale","page","pages","size","checksum","data"},fcc::tr("上传","Upload"));
        int size=number(packet.at("size"),1,int(maxEncoded),fcc::tr("上传长度","Upload size"));
        int pages=int((size+pageSize-1)/pageSize);
        int page=number(packet.at("page"),1,pages,fcc::tr("页号","Page number"));
        size_t pos=(page-1)*pageSize;
        auto& data=packet.at("data").get_ref<const string&>();
        auto& sum=packet.at("checksum");
        ensure(packet.at("pages")==pages&&data.size()==min(pageSize,size-pos)&&sum.is_number_unsigned()&&
               sum.get<uint64_t>()<=UINT_MAX,fcc::tr("传输分页或校验值无效","Invalid page count or checksum"));
        // Game ticks and saved counters can repeat after a reload. Never
        // reuse an earlier handshake for the new client at this UDP port.
        if(sid.empty()&&page==1){
            ensure(pages==1,fcc::tr("请先建立会话","Start a session first"));
            transfers.erase(key);
        }
        if(!transfers.contains(key)){
            ensure(page==1,fcc::tr("请从第一页开始传输","Start the transfer from the first page"));
            while(transfers.size()>=1024||bytes>maxBytes){
                auto oldest=min_element(transfers.begin(),transfers.end(),
                    [](auto& a,auto& b){return a.second.touched<b.second.touched;});
                bytes-=oldest->second.upload.size()+oldest->second.response.size();
                transfers.erase(oldest);
            }
            auto& t=transfers[key];t.size=size;t.hash=sum.get<unsigned>();
        }
        auto& t=transfers.at(key);t.touched=now;
        ensure(t.hash==sum&&t.size==size&&pos<=t.upload.size(),fcc::tr("请求内容变化或缺页","Request content changed or a page is missing"));
        if(pos==t.upload.size()){
            ensure(bytes+data.size()<=2*maxBytes,fcc::tr("本机正在接收其他大任务","Another large transfer is in progress"));
            t.upload+=data;
        }else ensure(t.upload.compare(pos,data.size(),data)==0,fcc::tr("重复页内容不一致","Duplicate pages have different content"));
        if(page<pages){tag["ack"]=page;return tag;}
        if(t.response.empty()){
            ensure(checksum(t.upload)==t.hash,fcc::tr("请求校验失败","Request checksum mismatch"));
            auto body=parse(decode(t.upload));
            auto result=jobs.call("udp-"+to_string(port),player,sid,rid,body);
            // Only the game socket itself can supply this endpoint. Never
            // accept a return address in the request or expose it over HTTP.
            if(sid.empty()&&result.at("ok")==true&&body.at("op")=="hello")
                result["game_port"]=port;
            auto packed=encode(result.dump());
            ensure(packed.size()<=maxEncoded,fcc::tr("响应超过 16 MiB","Response exceeds 16 MiB"));
            t.response=move(packed);t.replyHash=checksum(t.response);
        }
        return t.reply(1,tag);
    }
public:
    Loopback(Jobs& api,int port,bool allowSharing):jobs(api){
        if(!port)return;
        socket_=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        ensure(socket_!=INVALID_SOCKET,fcc::tr("无法打开游戏通信端口","Could not open the game communication port"));
        DWORD on=1,timeout=200;
        setsockopt(socket_,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&on),sizeof(on));
        setsockopt(socket_,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
        sockaddr_in addr{};
        addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);addr.sin_port=htons(u_short(port));
        if(::bind(socket_,reinterpret_cast<const sockaddr*>(&addr),sizeof(addr))){
            closesocket(socket_);socket_=INVALID_SOCKET;
            string other;
            if(ready(addr,allowSharing,other))return;
            if(!other.empty()&&other!=FCC_BUILD)throw runtime_error(fcc::tr("端口 ","Port ")+to_string(port)+fcc::tr(" 的后端 "," is used by backend ")+other+
                fcc::tr(" 与当前程序 " FCC_BUILD " 构建不匹配。请关闭旧后端后重试。",", which differs from the current build " FCC_BUILD ". Close the old backend and try again."));
            if(other==FCC_BUILD)throw runtime_error(fcc::tr("FactoryCC " FCC_BUILD " 已占用游戏通信端口 ","FactoryCC " FCC_BUILD " already uses game communication port ")+to_string(port));
            throw runtime_error(fcc::tr("游戏通信端口已占用 ","Game communication port already in use: ")+to_string(port));
        }
    }
    bool ownsPort()const{return socket_!=INVALID_SOCKET;}
    ~Loopback(){if(socket_!=INVALID_SOCKET)closesocket(socket_);}
    void run(stop_token stop){
        if(socket_==INVALID_SOCKET)return;
        while(!stop.stop_requested()){
            char buffer[4096];
            sockaddr_in from{};int addrSize=sizeof(from);
            int n=recvfrom(socket_,buffer,sizeof(buffer),0,reinterpret_cast<sockaddr*>(&from),&addrSize);
            if(n<=0||from.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)||from.sin_port==0)continue;
            J response=J::object();
            try{
                response=accept(parse(string_view(buffer,n)),ntohs(from.sin_port),response);
            }catch(const exception& e){
                if(response.empty())continue;
                response.update(J{{"error",string(e.what())},{"kind","protocol"}});
            }
            string text=response.dump(-1,' ',false,J::error_handler_t::replace);
            if(text.size()<=sizeof(buffer))
                sendto(socket_,text.c_str(),int(text.size()),0,reinterpret_cast<sockaddr*>(&from),addrSize);
        }
    }
};

atomic_bool ending=false;
BOOL WINAPI stopServer(DWORD event){
    if(event!=CTRL_C_EVENT&&event!=CTRL_BREAK_EVENT)return FALSE;
    ending=true;return TRUE;
}
void routes(httplib::Server& app,Jobs& jobs,const ServerOptions& opts,string address){
    using namespace httplib;
    app.set_payload_max_length(maxBytes);
    app.set_read_timeout(8,0);
    app.set_write_timeout(15,0);
    app.new_task_queue=[] {return new ThreadPool(4);};
    app.set_default_headers({{"Cache-Control","no-store"},{"X-Content-Type-Options","nosniff"},
        {"Content-Security-Policy","default-src 'self'; connect-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; object-src 'none'; frame-ancestors 'none'; base-uri 'none'"}});
    app.set_pre_routing_handler([address](const Request& req,Response& res){
        if(req.get_header_value("Host")!=address||
           (req.has_header("Origin")&&req.get_header_value("Origin")!="http://"+address)){
            res.status=403;return Server::HandlerResponse::Handled;
        }
        return Server::HandlerResponse::Unhandled;
    });
    for(auto [url,key,mime]:{tuple{"/",L"FCC_INDEX_HTML","text/html; charset=utf-8"},
        tuple{"/app.js",L"FCC_APP_JS","text/javascript; charset=utf-8"},tuple{"/drawing.js",L"FCC_DRAWING_JS","text/javascript; charset=utf-8"},
        tuple{"/locale.js",L"FCC_LOCALE_JS","text/javascript; charset=utf-8"},
        tuple{"/style.css",L"FCC_STYLE_CSS","text/css; charset=utf-8"},
        tuple{"/example.json",L"FCC_EXAMPLE_JSON","application/json"}}){
        auto content=resource(key);
        app.Get(url,[content,mime](const Request&,Response& res){res.set_content(content.data(),content.size(),mime);});
    }
    app.Post("/api",[&jobs](const Request& req,Response& res){
        LanguageScope locale(clientLanguage(req.get_header_value("Accept-Language")));
        try{
            ensure(req.get_header_value("Content-Type")=="application/json",fcc::tr("需要 application/json","Expected application/json"));
            auto msg=parse(req.body);
            keys(msg,{"v","player","request","session","body"},fcc::tr("接口","API"));
            ensure(msg.at("v")==protocol,fcc::tr("网页与服务的协议版本不符，请刷新","Web protocol mismatch. Refresh the page"));
            auto reply=jobs.call("web",number(msg.at("player"),1,1,fcc::tr("本机用户","Local user")),str(msg.at("session")),str(msg.at("request")),msg.at("body"));
            res.set_content(reply.dump(),"application/json");
        }catch(const exception& e){
            res.status=400;
            res.set_content(J{{"ok",false},{"error",string(e.what())}}.dump(-1,' ',false,J::error_handler_t::replace),"application/json");
        }
    });
    if(opts.game.empty())app.Post("/exit",[](const Request& req,Response& res){
        if(req.get_header_value("Content-Type")!="application/json"){res.status=415;return;}
        ending=true;res.set_content("{}","application/json");
    });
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
int launch(const vector<wstring>& args,int servicePort){
    bool configured=false;
    wstring cmd;
    constexpr wstring_view udpFlag=L"--enable-lua-udp";
    for(size_t i=0;i<args.size();++i){
        if(i&&(args[i]==udpFlag||args[i].starts_with(L"--enable-lua-udp="))){
            ensure(!configured,fcc::tr("游戏启动参数重复指定 UDP","Duplicate UDP option in game arguments"));
            configured=true;
            bool attached=args[i]!=udpFlag;
            ensure(attached||i+1<args.size(),fcc::tr("缺少游戏 UDP 端口","Missing game UDP port"));
            auto token=attached?args[i].substr(udpFlag.size()+1):args[i+1];
            ensure(!token.empty()&&token.find_first_not_of(L"0123456789")==wstring::npos,fcc::tr("游戏端口无效","Invalid game port"));
            int port=0;
            for(auto digit:token){
                port=port*10+(digit-L'0');
                ensure(port<=65535,fcc::tr("游戏端口无效","Invalid game port"));
            }
            ensure(port>0&&port!=servicePort,fcc::tr("游戏端口无效或冲突","Invalid or conflicting game port"));
        }
        if(!cmd.empty())cmd+=L' ';
        cmd+=quote(args[i]);
    }
    if(!configured){
        ensure(servicePort!=18434,fcc::tr("游戏默认端口与服务端口冲突","The default game port conflicts with the service port"));
        cmd+=L" --enable-lua-udp 18434";
    }
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION p{};
    ensure(CreateProcessW(args[0].c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&p)!=0,
           fcc::tr("游戏启动失败，检查程序路径","Could not start the game. Check the executable path"));
    CloseHandle(p.hThread);
    DWORD code=0;
    bool complete=WaitForSingleObject(p.hProcess,INFINITE)==WAIT_OBJECT_0&&GetExitCodeProcess(p.hProcess,&code);
    CloseHandle(p.hProcess);
    ensure(complete,fcc::tr("读取游戏退出状态失败","Could not read the game's exit status"));
    return int(code);
}

}

int serve(Jobs& jobs,const ServerOptions& opts){
    WSADATA info{};ensure(!WSAStartup(MAKEWORD(2,2),&info),fcc::tr("本机通信初始化失败","Could not initialize local communication"));
    struct Network{~Network(){WSACleanup();}} network;
    Loopback channel(jobs,opts.udpPort,!opts.game.empty());
    if(!opts.game.empty()&&!channel.ownsPort())return launch(opts.game,opts.udpPort);
    httplib::Server server;
    string address="127.0.0.1:"+to_string(opts.httpPort);
    if(opts.httpPort){
        routes(server,jobs,opts,address);
        ensure(server.bind_to_port("127.0.0.1",opts.httpPort),fcc::tr("网页端口已占用 ","Web port already in use: ")+address);
    }
    if(opts.game.empty())SetConsoleCtrlHandler(stopServer,TRUE);
    jthread udp([&](stop_token stop){channel.run(stop);});
    jthread http;
    if(opts.httpPort){
        http=jthread([&]{server.listen_after_bind();ending=true;});
        server.wait_until_ready();
        if(!opts.quiet)ShellExecuteA(nullptr,"open",("http://"+address+"/").c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    }
    readyBanner(opts,jobs.cudaAvailable());
    int rc=0;
    try{
        if(!opts.game.empty())rc=launch(opts.game,opts.udpPort);
        else while(!ending)this_thread::sleep_for(chrono::milliseconds(80));
    }catch(...){server.stop();throw;}
    server.stop();
    return rc;
}
}
