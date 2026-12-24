#include <fcc/language.hpp>
#include "service.hpp"
#include <fcc/platform/loopback.hpp>
#include <optional>
#include <mutex>
#include <httplib.h>
#include <thread>
#include <iostream>
namespace fcc {
namespace {
using Endpoint=tuple<int,int,string,string>;
constexpr size_t wireLimit=4096,envelopeReserve=wireLimit-pageSize;
struct Transfer {
    Clock::time_point touched=Clock::now();
    bool processing=false;
    int size=0;
    unsigned hash=0,replyHash=0;
    string upload,response;
    J reply(int i,J tag,size_t payload){
        int count=int((response.size()+payload-1)/payload);
        ensure(i>0&&i<=count,fcc::tr("未知的响应页","Unknown response page"));
        tag.update(J{{"page",i},{"pages",count},{"size",response.size()},{"checksum",replyHash},
                     {"data",response.substr((i-1)*payload,payload)}});
        return tag;
    }
};
class Loopback {
    optional<platform::LoopbackSocket> socket_;
    size_t payload=pageSize;
    mutex transferLock;
    map<Endpoint,shared_ptr<Transfer>> transfers;
    Jobs& jobs;
    // A launcher probe must never appear as a connected player or create a session.
    static bool ready(int endpoint,string& otherBuild,string& otherVersion){
        platform::LoopbackSocket probe(700);
        if(!probe.connect(endpoint))return false;
        J request={{"op","health"}};
        auto rid=id(),data=encode(request.dump());
        auto wire=J{{"v",protocol},{"player",1},{"session",""},{"request",rid},{"page",1},{"pages",1},
                    {"size",data.size()},{"checksum",checksum(data)},{"data",data}}.dump();
        if(!probe.send(wire))return false;
        char buffer[wireLimit];
        int from=0;
        int n=probe.receive(buffer,sizeof(buffer),from);
        if(n<=0||from!=endpoint)return false;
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
            otherVersion=hello.value("version",otherBuild);
            if(!hello.value("ok",false)||otherBuild.empty()||hello.value("api",0)!=FCC_API)return false;
            const auto& operations=hello.at("operations");
            return operations.is_array()&&ranges::all_of(gameOperations,[&](auto op){
                return find(operations.begin(),operations.end(),op)!=operations.end();
            });
        }catch(const exception&){return false;}
    }
    J accept(const J& packet,int port,J& tag){
        LanguageScope locale(clientLanguage(packet.value("locale","")));
        int player=number(packet.at("player"),1,INT_MAX,fcc::tr("玩家编号","Player ID"));
        string sid=str(packet.at("session")),rid=str(packet.at("request"));
        ensure(sid.size()<=64&&rid.size()<=64&&!rid.empty(),fcc::tr("请求编号过长","Request ID is too long"));
        tag={{"v",protocol},{"player",player},{"session",sid},{"request",rid}};
        ensure(packet.at("v")==protocol,fcc::tr("协议版本不一致，后端 " FCC_VERSION " 要求协议 1","Protocol mismatch. Backend " FCC_VERSION " requires protocol 1"));
        // Before the first response is decoded, the client does not yet
        // know the size to use for a multi-page handshake diagnostic.
        if(sid.empty())tag["page_size"]=payload;
        Endpoint key{port,player,sid,rid};
        unique_lock lock(transferLock);
        auto now=Clock::now();
        size_t bytes=0;
        for(auto it=transfers.begin();it!=transfers.end();){
            auto& t=*it->second;
            if(!t.processing&&now-t.touched>chrono::minutes(2)){it=transfers.erase(it);continue;}
            bytes+=t.upload.size()+t.response.size();++it;
        }
        if(packet.contains("pull")){
            keys(packet,{"v","player","session","request","locale","pull"},fcc::tr("下载","Download"));
            ensure(transfers.contains(key),fcc::tr("找不到传输，请重新提交请求","Transfer not found. Submit the request again"));
            auto& t=*transfers.at(key);t.touched=now;
            return t.reply(number(packet.at("pull"),1,INT_MAX,fcc::tr("下载页","Download page")),tag,payload);
        }
        keys(packet,{"v","player","session","request","locale","page","pages","size","checksum","data"},fcc::tr("上传","Upload"));
        int size=number(packet.at("size"),1,int(maxEncoded),fcc::tr("上传长度","Upload size"));
        int pages=int((size+payload-1)/payload);
        int page=number(packet.at("page"),1,pages,fcc::tr("页号","Page number"));
        size_t pos=(page-1)*payload;
        auto& data=packet.at("data").get_ref<const string&>();
        auto& sum=packet.at("checksum");
        ensure(packet.at("pages")==pages&&data.size()==min(payload,size-pos)&&sum.is_number_unsigned()&&
               sum.get<uint64_t>()<=UINT_MAX,fcc::tr("传输分页或校验值无效","Invalid page count or checksum"));
        // Game ticks and saved counters can repeat after a reload. Never
        // reuse an earlier handshake for the new client at this UDP port.
        if(sid.empty()&&page==1){
            ensure(pages==1,fcc::tr("请先建立会话","Start a session first"));
            if(auto prev=transfers.find(key);prev!=transfers.end()){
                if(prev->second->processing){tag["pending"]=true;return tag;}
                bytes-=prev->second->upload.size()+prev->second->response.size();
                transfers.erase(prev);
            }
        }
        if(!transfers.contains(key)){
            ensure(page==1,fcc::tr("请从第一页开始传输","Start the transfer from the first page"));
            while(transfers.size()>=1024||bytes>maxBytes){
                auto oldest=min_element(transfers.begin(),transfers.end(),
                    [](auto& a,auto& b){
                        return tie(a.second->processing,a.second->touched)<tie(b.second->processing,b.second->touched);
                    });
                ensure(oldest!=transfers.end()&&!oldest->second->processing,tr("本机正在接收其他大任务","Another large transfer is in progress"));
                bytes-=oldest->second->upload.size()+oldest->second->response.size();
                transfers.erase(oldest);
            }
            auto t=make_shared<Transfer>();t->size=size;t->hash=sum.get<unsigned>();
            transfers.emplace(key,move(t));
        }
        auto transfer=transfers.at(key);
        auto& t=*transfer;t.touched=now;
        ensure(t.hash==sum&&t.size==size&&pos<=t.upload.size(),fcc::tr("请求内容变化或缺页","Request content changed or a page is missing"));
        if(pos==t.upload.size()){
            ensure(bytes+data.size()<=2*maxBytes,fcc::tr("本机正在接收其他大任务","Another large transfer is in progress"));
            t.upload+=data;
        }else ensure(t.upload.compare(pos,data.size(),data)==0,fcc::tr("重复页内容不一致","Duplicate pages have different content"));
        if(page<pages){tag["ack"]=page;return tag;}
        if(t.processing){tag["pending"]=true;return tag;}
        if(t.response.empty()){
            // The final page freezes the upload. A retry can observe progress
            // but never submits the same operation while it is in flight.
            t.processing=true;
            struct Completion {
                Transfer& transfer;
                unique_lock<mutex>& lock;
                ~Completion(){
                    if(!lock.owns_lock())lock.lock();
                    transfer.processing=false;
                }
            } completion{t,lock};
            lock.unlock();
            ensure(checksum(t.upload)==t.hash,fcc::tr("请求校验失败","Request checksum mismatch"));
            auto body=parse(decode(t.upload));
            auto result=jobs.call("udp-"+to_string(port),player,sid,rid,body);
            // Only the game socket itself can supply this endpoint. Never
            // accept a return address in the request or expose it over HTTP.
            if(sid.empty()&&result.at("ok")==true&&body.at("op")=="hello"){
                result["game_port"]=port;
                result["page_size"]=payload;
            }
            auto packed=encode(result.dump());
            ensure(packed.size()<=maxEncoded,tr("响应超过 16 MiB","Response exceeds 16 MiB"));
            const auto hash=checksum(packed);
            lock.lock();
            if(!transfers.contains(key)||transfers.at(key)!=transfer)return nullptr;
            // Completed uploads and paged replies otherwise outlive the plan.
            // Keep this small acknowledgement available for a repeated packet.
            if(result.at("ok")==true&&body.at("op")=="disconnect"){
                erase_if(transfers,[&](const auto& entry){
                    const auto& [from,owner,session,request]=entry.first;
                    return from==port&&owner==player&&session==sid&&request!=rid;
                });
            }
            t.response=move(packed);t.replyHash=hash;t.touched=Clock::now();
        }
        return t.reply(1,tag,payload);
    }
public:
    Loopback(Jobs& api,int port,bool allowSharing):jobs(api){
        if(!port)return;
        auto limit=platform::LoopbackSocket::payloadLimit(port,wireLimit);
        ensure(limit>envelopeReserve,tr("本机 UDP 页面空间不足","Local UDP path cannot fit the page envelope"));
        payload=limit-envelopeReserve;
        socket_.emplace(200);
        if(!socket_->bind(port)){
            socket_.reset();
            string other,version;
            const bool compatible=ready(port,other,version);
            if(allowSharing&&compatible)return;
            if(!other.empty()){
                const auto label=version==FCC_VERSION&&other!=FCC_BUILD?other:version;
                string reason=compatible?tr("已占用游戏通信端口 ","already uses game communication port "):
                                         tr("接口不兼容，请先关闭该后端。端口 ","has an incompatible API. Stop it first. Port ");
                throw runtime_error("FactoryCC "+label+" "+reason+to_string(port));
            }
            throw runtime_error(fcc::tr("游戏通信端口已占用 ","Game communication port already in use: ")+to_string(port));
        }
    }
    bool ownsPort()const{return socket_.has_value();}
    void run(stop_token stop){
        if(!socket_)return;
        // Bound the queue. One slow import need not prevent a cancellation
        // or a status reply. The socket stays alive until both workers exit.
        httplib::ThreadPool pool(2,2,32);
        struct Drain {
            httplib::ThreadPool& pool;
            ~Drain(){pool.shutdown();}
        } drain{pool};
        while(!stop.stop_requested()){
            char buffer[wireLimit];
            int port=0;
            int n=socket_->receive(buffer,sizeof(buffer),port);
            if(n<=0)continue;
            // The transport already retries lost datagrams on a bounded schedule.
            pool.enqueue([this,port,packet=string(buffer,n),stop]{
                if(stop.stop_requested())return;
                J response=J::object();
                try{
                    response=accept(parse(packet),port,response);
                }catch(const exception& e){
                    if(response.empty())return;
                    response.update(J{{"error",string(e.what())},{"kind","protocol"}});
                }
                if(response.is_null())return;
                string text=response.dump(-1,' ',false,J::error_handler_t::replace);
                if(text.size()<=payload+envelopeReserve)socket_->send(text,port);
            });
        }
    }
};

atomic_bool ending=false;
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
    for(auto [url,key,mime]:{tuple{"/","FCC_INDEX_HTML","text/html; charset=utf-8"},
        tuple{"/app.js","FCC_APP_JS","text/javascript; charset=utf-8"},tuple{"/drawing.js","FCC_DRAWING_JS","text/javascript; charset=utf-8"},
        tuple{"/locale.js","FCC_LOCALE_JS","text/javascript; charset=utf-8"},
        tuple{"/history.js","FCC_HISTORY_JS","text/javascript; charset=utf-8"},
        tuple{"/style.css","FCC_STYLE_CSS","text/css; charset=utf-8"},
        tuple{"/example.json","FCC_EXAMPLE_JSON","application/json"}}){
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
    if(opts.game.empty()&&!opts.terminal)app.Post("/exit",[](const Request& req,Response& res){
        if(req.get_header_value("Content-Type")!="application/json"){res.status=415;return;}
        ending=true;res.set_content("{}","application/json");
    });
}
// The terminal owns the HTTP listener separately from the UDP channel. A
// stopped listener can't be reused, so bind a fresh instance on each start.
class LocalWeb {
    Jobs& jobs;
    const ServerOptions& opts;
    unique_ptr<httplib::Server> server;
    jthread thread;
    exception_ptr error;
    string address;
public:
    LocalWeb(Jobs& api,const ServerOptions& options):jobs(api),opts(options){}
    ~LocalWeb(){stop();}
    bool running()const{return server&&server->is_running();}
    void stop(){
        if(server)server->stop();
        if(thread.joinable())thread.join();
        server.reset();
    }
    void check(){
        if(!running()){
            stop();
            if(error)rethrow_exception(exchange(error,nullptr));
            throw runtime_error(tr("无法启动本机网页","Local web server could not start"));
        }
    }
    void start(int port){
        if(running())return;
        stop();
        error={};
        address="127.0.0.1:"+to_string(port);
        auto next=make_unique<httplib::Server>();
        routes(*next,jobs,opts,address);
        ensure(next->bind_to_port("127.0.0.1",port),string(tr("网页端口不可用 ","Web port unavailable "))+address);
        server=move(next);
        thread=jthread([this,lang=language]{
            LanguageScope locale(lang);
            try{
                if(!server->listen_after_bind())
                    throw runtime_error(tr("本机网页监听失败","Web listener failed"));
            }catch(...){error=current_exception();server->decommission();}
            if(!opts.terminal)requestShutdown();
        });
        server->wait_until_ready();
        check();
    }
    void open(int port,const string& route,bool show){
        start(port);
        if(show)openBrowser("http://"+address+"/"+route);
    }
    void finish(){
        stop();
        if(error)rethrow_exception(exchange(error,nullptr));
    }
};
void configureGame(vector<string>& args,int servicePort){
    bool configured=false;
    int gamePort=ServerOptions::gamePort;
    constexpr string_view udpFlag="--enable-lua-udp";
    for(size_t i=0;i<args.size();++i){
        if(i&&(args[i]==udpFlag||args[i].starts_with("--enable-lua-udp="))){
            ensure(!configured,fcc::tr("游戏启动参数重复指定 UDP","Duplicate UDP option in game arguments"));
            configured=true;
            bool attached=args[i]!=udpFlag;
            ensure(attached||i+1<args.size(),fcc::tr("缺少游戏 UDP 端口","Missing game UDP port"));
            auto token=attached?args[i].substr(udpFlag.size()+1):args[i+1];
            gamePort=portNumber(token);
        }
    }
    ensure(gamePort!=servicePort,localizedFormat("游戏和后端的 UDP 端口都是 {}。请为 --enable-lua-udp 选择其他端口。",
        "Factorio and the backend both use UDP {}. Choose a different port for --enable-lua-udp.",gamePort));
    if(!configured){
        args.emplace_back(udpFlag);
        args.emplace_back(to_string(gamePort));
    }
}
}

void requestShutdown() noexcept {ending=true;}

int serve(Jobs& jobs,const ServerOptions& opts){
    auto game=opts.game;
    if(!game.empty())configureGame(game,opts.udpPort);
    platform::Network network;
    Loopback channel(jobs,opts.udpPort,!opts.game.empty());
    if(!game.empty()&&!channel.ownsPort())return runProcess(game);
    LocalWeb web(jobs,opts);
    if(opts.game.empty()&&!opts.pixel)watchForShutdown();
    exception_ptr udpError;
    jthread udp;
    if(opts.udpPort)udp=jthread([&](stop_token stop){
        try{channel.run(stop);}
        catch(...){udpError=current_exception();requestShutdown();}
    });
    // Stop accepting work and revoke pending imports before waiting on
    // network workers. Reading thread exceptions is safe only after join.
    auto close=[&]{
        jobs.stop();
        udp.request_stop();
        web.stop();
        if(udp.joinable())udp.join();
    };
    int rc=0;
    try{
        if(opts.terminal){
            runTerminal(jobs,opts,{[&]{return web.running();},
                [&](int port,const string& route,bool show){web.open(port,route,show);},
                [&]{web.stop();}},ending);
        }else{
            if(opts.httpPort){
                web.open(opts.httpPort,"",!opts.quiet&&opts.settings.openBrowser);
            }
            if(!ending)readyBanner(opts);
            if(!game.empty())rc=runProcess(game);
            else while(!ending&&!jobs.idleExpired())this_thread::sleep_for(chrono::milliseconds(80));
        }
    }catch(...){close();throw;}
    close();
    if(udpError)rethrow_exception(udpError);
    web.finish();
    return rc;
}
}
