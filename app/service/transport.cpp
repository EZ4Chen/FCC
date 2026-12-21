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
    // Identify the service on an occupied port without starting a session
    // unless the launcher actually intends to reuse it.
    static bool ready(int endpoint,bool allowSharing,string& otherBuild){
        platform::LoopbackSocket probe(700);
        if(!probe.connect(endpoint))return false;
        J request=allowSharing?J{{"op","hello"},{"mod_version",FCC_BUILD}}:J{{"op","health"}};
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
            if(!allowSharing||hello.value("build","")!=FCC_BUILD)return false;
            const auto& operations=hello.at("operations");
            for(auto op:{"prepare","compile","status","verify","blueprint"})
                if(find(operations.begin(),operations.end(),op)==operations.end())return false;
            return hello.at("ok")==true&&hello.at("page_size")>0&&hello.at("page_size")<=pageSize&&
                   hello.at("game_port")==probe.port()&&!str(hello.at("session")).empty();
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
            string other;
            if(ready(port,allowSharing,other))return;
            if(!other.empty()&&other!=FCC_BUILD)throw runtime_error(fcc::tr("端口 ","Port ")+to_string(port)+fcc::tr(" 的后端 "," is used by backend ")+other+
                fcc::tr(" 与当前程序 " FCC_BUILD " 构建不匹配。请关闭旧后端后重试。",", which differs from the current build " FCC_BUILD ". Close the old backend and try again."));
            if(other==FCC_BUILD)throw runtime_error(fcc::tr("FactoryCC " FCC_BUILD " 已占用游戏通信端口 ","FactoryCC " FCC_BUILD " already uses game communication port ")+to_string(port));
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
    if(opts.game.empty())app.Post("/exit",[](const Request& req,Response& res){
        if(req.get_header_value("Content-Type")!="application/json"){res.status=415;return;}
        ending=true;res.set_content("{}","application/json");
    });
}
int launch(vector<string> args,int servicePort){
    bool configured=false;
    constexpr string_view udpFlag="--enable-lua-udp";
    for(size_t i=0;i<args.size();++i){
        if(i&&(args[i]==udpFlag||args[i].starts_with("--enable-lua-udp="))){
            ensure(!configured,fcc::tr("游戏启动参数重复指定 UDP","Duplicate UDP option in game arguments"));
            configured=true;
            bool attached=args[i]!=udpFlag;
            ensure(attached||i+1<args.size(),fcc::tr("缺少游戏 UDP 端口","Missing game UDP port"));
            auto token=attached?args[i].substr(udpFlag.size()+1):args[i+1];
            ensure(!token.empty()&&token.find_first_not_of("0123456789")==string::npos,fcc::tr("游戏端口无效","Invalid game port"));
            int port=0;
            for(auto digit:token){
                port=port*10+(digit-'0');
                ensure(port<=65535,fcc::tr("游戏端口无效","Invalid game port"));
            }
            ensure(port>0&&port!=servicePort,fcc::tr("游戏端口无效或冲突","Invalid or conflicting game port"));
        }
    }
    if(!configured){
        ensure(servicePort!=ServerOptions::gamePort,fcc::tr("游戏默认端口与服务端口冲突","The default game port conflicts with the service port"));
        args.emplace_back(udpFlag);
        args.emplace_back(to_string(ServerOptions::gamePort));
    }
    return launchGame(args);
}
}

void requestShutdown() noexcept {ending=true;}

int serve(Jobs& jobs,const ServerOptions& opts){
    platform::Network network;
    Loopback channel(jobs,opts.udpPort,!opts.game.empty());
    if(!opts.game.empty()&&!channel.ownsPort())return launch(opts.game,opts.udpPort);
    httplib::Server server;
    string address="127.0.0.1:"+to_string(opts.httpPort);
    if(opts.httpPort){
        routes(server,jobs,opts,address);
        ensure(server.bind_to_port("127.0.0.1",opts.httpPort),fcc::tr("网页端口已占用 ","Web port already in use: ")+address);
    }
    if(opts.game.empty())watchForShutdown();
    exception_ptr udpError,httpError;
    jthread udp,http;
    if(opts.udpPort)udp=jthread([&](stop_token stop){
        try{channel.run(stop);}
        catch(...){udpError=current_exception();requestShutdown();}
    });
    // Stop accepting work and revoke pending imports before waiting on
    // network workers. Reading thread exceptions is safe only after join.
    auto close=[&]{
        jobs.stop();
        udp.request_stop();
        server.stop();
        if(udp.joinable())udp.join();
        if(http.joinable())http.join();
    };
    int rc=0;
    try{
        if(opts.httpPort){
            http=jthread([&]{
                try{
                    if(!server.listen_after_bind()&&!ending)
                        throw runtime_error(tr("网页服务启动或运行失败","Web service failed to listen"));
                }catch(...){
                    httpError=current_exception();
                    server.decommission();
                }
                requestShutdown();
            });
            server.wait_until_ready();
            if(!ending&&!opts.quiet)openBrowser("http://"+address+"/");
        }
        if(!ending)readyBanner(opts);
        if(!opts.game.empty())rc=launch(opts.game,opts.udpPort);
        else while(!ending)this_thread::sleep_for(chrono::milliseconds(80));
    }catch(...){close();throw;}
    close();
    if(udpError)rethrow_exception(udpError);
    if(httpError)rethrow_exception(httpError);
    return rc;
}
}
