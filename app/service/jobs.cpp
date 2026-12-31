#include <fcc/language.hpp>
#include "service.hpp"
#include "history.hpp"
#include "version.hpp"
#include <ctime>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

namespace fcc {
namespace {
// Probing the kernel can create a CUDA context. A listening backend should
// only pay that cost on the first request for device capabilities.
bool gpuAvailable() noexcept {
    static const bool available=fcc::cudaAvailable();
    return available;
}
struct Ticket {
    Language lang=language;
    string owner;
    string name=id(),snapshot,request,hash,stage=fcc::tr("已接受","Accepted"),result,error;
    Clock::time_point start=Clock::now();
    double elapsedMs=0;
    int attempts=0,completed=0,batches=0;
    bool done=false,cancelled=false;
    string archive,archiveError;
    // A completed ticket owns a single coherent summary and assessment.
    // A pending/interrupted verification keeps the design for retry only.
    shared_ptr<const Result> output;
    J problem;
};
struct Scope {
    string peer;
    string gameVersion,gameBuild;
    int64_t contactMs=0;
    int player=0;
    Clock::time_point seen=Clock::now();
    string snapshot;
    shared_ptr<const Plan> plan;
    optional<stop_source> preparing;
    // The two frontends display one design at a time. Keep a small, bounded
    // retry window, retiring request IDs and their heavy layouts together.
    static constexpr size_t history=4;
    deque<shared_ptr<Ticket>> tasks;
    bool busy()const{return preparing||(!tasks.empty()&&!tasks.back()->done);}
    shared_ptr<const Ticket> latest(const string& key)const{
        for(auto i=tasks.rbegin();i!=tasks.rend();++i)
            if((*i)->snapshot==snapshot&&(*i)->result==key&&(*i)->output)return *i;
        throw invalid_argument(fcc::tr("此编译结果已过期，请重新编译当前计划","This result has expired. Compile the current plan again"));
    }
};
J failed(string message,string kind="request"){
    return {{"ok",false},{"kind",move(kind)},{"error",move(message)}};
}
J success(J payload){payload["ok"]=true;return payload;}
bool validId(string_view key){
    return key.size()<=64&&ranges::all_of(key,[](unsigned char c){return isalnum(c)||c=='-'||c=='_';});
}
int gamePort(const string& peer){
    return peer.starts_with("udp-")?atoi(peer.c_str()+4):0;
}
const char* acceptedHandshake(const string& build){
    return build==FCC_BUILD?tr("握手成功","Handshake accepted"):
        tr("接口兼容，构建不同","Compatible API, different builds");
}
const char* requestStage(string_view op){
    if(op=="prepare")return tr("读取计划与校验供需","Reading the plan and checking supply and demand");
    if(op=="hello")return tr("连接编译器","Connecting to the compiler");
    if(op=="compile")return tr("提交编译","Submitting the compilation job");
    if(op=="verify")return tr("提交复核","Submitting verification");
    if(op=="status")return tr("读取编译进度","Reading compilation progress");
    if(op=="blueprint")return tr("交付蓝图","Retrieving the blueprint");
    if(op=="view")return tr("读取布局","Reading the layout");
    if(op=="history")return tr("读取蓝图历史","Reading blueprint history");
    if(op=="history_view")return tr("读取蓝图与生产图","Opening the blueprint and production graph");
    return nullptr;
}
}
struct Jobs::State {
    Compiler backend;
    mutex guard;
    map<string,Scope> scopes;
    shared_ptr<Ticket> active;
    bool restoring=false,closing=false;
    jthread worker;
    const fs::path location;
    const bool silent,interactive;
    const Language desktop=language;
    Preferences prefs;
    fs::path folder;
    Clock::time_point lastUse=Clock::now();
    size_t requests=0;
    Overview panel;
    string lastGame;
    State(Compiler b,const ServerOptions& opts):backend(move(b)),location(opts.historyOverride),
        silent(opts.quiet),interactive(opts.terminal),prefs(opts.settings),folder(historyPath(prefs,location)){
        setLogLevel(prefs.logLevel);
    }
    // Updated only while holding guard. Observing the panel does not create
    // a client, poll a running job over the network or keep any session alive.
    void note(string text){
        auto& log=panel.messages;
        if(log.size()==24)log.erase(log.begin());
        log.push_back(move(text));
        ++panel.revision;
    }
    // Only actual game requests establish contact. An idle Mod sends no
    // heartbeat. Silence changes the display, never the session or the job.
    void contact(const string& sid,Scope& s){
        lastGame=sid;
        s.contactMs=chrono::duration_cast<chrono::milliseconds>(
            chrono::system_clock::now().time_since_epoch()).count();
        ++panel.revision;
    }
    ~State(){if(worker.joinable()){worker.request_stop();worker.join();}}
    void stop(){
        lock_guard lock(guard);
        closing=true;
        for(auto& [_,s]:scopes)if(s.preparing)s.preparing->request_stop();
        if(worker.joinable())worker.request_stop();
    }
    static J busy(){
        return failed(tr("本机编译器正在处理另一项任务","The local compiler is busy with another job"),"busy");
    }
    static J expired(){
        return failed(tr("会话已失效，请重新连接","Session expired. Reconnect to continue"),"session");
    }
    J hello(const string& peer,int player,const J& msg){
        // Identity is for tracing. The contract covers payload semantics, while
        // the transport version only governs UDP framing / HTTP envelopes.
        const bool web=peer=="web";
        if(web)keys(msg,{"op","web_version","api","requires"},tr("网页握手","Web handshake"));
        else keys(msg,{"op","mod_version","game_version","api","requires"},tr("游戏握手","Game handshake"));
        const auto client=msg.value(web?"web_version":"mod_version","");
        const int api=msg.contains("api")?number(msg.at("api"),1,INT_MAX,"API"):0;
        auto reject=[&](string reason,string kind){
            if(!web){
                LanguageScope ui(desktop);
                lock_guard lock(guard);
                panel.connection=kind=="api"?tr("接口版本不匹配","API mismatch"):
                    kind=="identity"?tr("构建号无效","Invalid build ID"):tr("缺少必要能力","Missing capability");
                panel.gameBuild=client.size()<=64?client:"";panel.gameApi=api;
                panel.gamePort=gamePort(peer);
                note(panel.connection+" · "+panel.gameBuild+" · API "+(api?to_string(api):"—"));
            }
            return failed(move(reason),move(kind));
        };
        if(api!=FCC_API){
            auto who=web?tr("网页","Web client"):"Mod";
            auto reason=localizedFormat("接口版本不匹配。后端 API {}，{} API {}。","API mismatch. Backend API {}, {} API {}.",
                FCC_API,who,api?to_string(api):tr("未声明","not specified"));
            return reject(reason+(web?tr("请刷新本机网页。"," Refresh the local page."):
                tr("请将 Mod 和后端更新到同一接口版本。"," Update the mod and backend to the same API version.")),"api");
        }
        if(!validBuild(client))
            return reject(tr("缺少有效的客户端构建号。","A full client build ID is required."),"identity");
        J operations=gameOperations;
        if(web)for(auto op:{"view","history","history_view"})operations.push_back(op);
        if(msg.contains("requires")){
            const auto& required=msg.at("requires");
            ensure(required.is_array()&&required.size()<=64,tr("必要操作列表无效","Invalid required operations"));
            for(const auto& op:required){
                ensure(op.is_string()&&!str(op).empty()&&validId(str(op)),tr("操作名无效","Invalid operation name"));
                if(find(operations.begin(),operations.end(),op)==operations.end())
                    return reject(string(tr("后端不支持所需操作 ","Backend lacks required operation "))+str(op),"capability");
            }
        }
        // Driver discovery and the optional bench probe must not hold up a
        // disconnect, or progress callbacks on a job that is already running.
        J modes=J::array({"static"}),guides=J::array({"off","cpu"});
        if(backend.hasBench()){modes.push_back("warm");modes.push_back("cold");}
        if(gpuAvailable())guides.push_back("cuda");
        auto response=backendInfo();
        string session=id();
        const string gameVersion=web?string{}:msg.value("game_version","");
        lock_guard lock(guard);
        if(closing)return expired();
        for(auto i=scopes.begin();i!=scopes.end();){
            bool busy=i->second.busy();
            if(!busy&&Clock::now()-i->second.seen>chrono::hours(8))i=scopes.erase(i);
            else ++i;
        }
        if(scopes.size()>=32){
            auto it=scopes.end();
            for(auto i=scopes.begin();i!=scopes.end();++i)
                if(!i->second.busy()&&
                   (it==scopes.end()||i->second.seen<it->second.seen))it=i;
            if(it==scopes.end())return busy();
            scopes.erase(it);
        }
        auto& s=scopes[session];
        s.player=player;s.peer=peer;
        if(!web){
            LanguageScope ui(desktop);
            s.gameVersion=gameVersion;
            s.gameBuild=client;
            contact(session,s);
            note(string(acceptedHandshake(client))+" · "+client);
        }
        response.update(J{{"session",session},
            {"operations",move(operations)},{"accepts",modes},{"guides",guides}});
        return success(move(response));
    }
    J submit(Scope& s,const string& sid,const string& request,const J& msg,const string& hash){
        bool verify=msg.at("op")=="verify";
        if(verify)keys(msg,{"op","result_id","accept"},fcc::tr("复核","Verification"));
        else keys(msg,{"op","snapshot_id","settings","accept"},fcc::tr("编译","Compilation"));
        for(auto& old:s.tasks)if(old->snapshot==s.snapshot&&old->request==request){
            ensure(old->hash==hash,fcc::tr("同一请求编号不能更换参数","Cannot change parameters for the same request ID"));
            return success({{"job_id",old->name}});
        }
        if(active||restoring||s.preparing)return busy();
        string mode=str(msg.at("accept"));
        ensure(mode=="static"||((mode=="warm"||mode=="cold")&&backend.hasBench()),fcc::tr("验收方式不可用","This acceptance method is unavailable"));
        auto job=make_shared<Ticket>();
        job->snapshot=s.snapshot;job->request=request;job->hash=hash;
        auto plan=s.plan;
        shared_ptr<const Result> previous;
        if(verify){
            job->result=str(msg.at("result_id"));
            // Verification must reproduce the exact blueprint string, including
            // its labels, even if a later request uses a different locale.
            auto original=s.latest(job->result);
            job->lang=original->lang;
            previous=original->output;
            job->output=previous;
        }else{
            ensure(plan&&msg.at("snapshot_id")==s.snapshot,fcc::tr("请重新导入计划，当前快照已失效","This snapshot has expired. Import the plan again"));
            job->result=id();
        }
        if(worker.joinable())worker.join();
        auto options=msg.value("settings",J::object());
        if(!verify&&options.contains("optimization")&&options.at("optimization").value("guide","")=="cuda")
            ensure(gpuAvailable(),fcc::tr("当前编译器或显卡不支持 CUDA 反向距离","This compiler or GPU does not support CUDA reverse distances"));
        // Work is private to the accepted snapshot, even when the user imports
        // another factory before this job finishes. Only publication takes the lock.
        jthread task([this,sid,job,plan,previous,mode,peer=s.peer,archive=prefs.archive,
                      trialCap=prefs.autoTrialLimit,eventCap=prefs.eventLimit,
                      archiveRoot=folder,limit=prefs.historyLimit,options=move(options)](stop_token stop){
            LanguageScope locale(job->lang);
            Progress progress;progress.stop=stop;
            progress.autoTrialLimit=trialCap;progress.eventLimit=eventCap;
            progress.stage=[&](string text){lock_guard lock(guard);job->stage=move(text);};
            // Search workers may finish out of order. Publish one coherent
            // snapshot per poll, independent of the order of their callbacks.
            progress.search=[&](bool finishedBatch,int batches){
                lock_guard lock(guard);
                job->batches=batches;
                if(finishedBatch)++job->completed;
                else ++job->attempts;
            };
            if(interactive){
                progress.searching=[&](SearchInfo info){
                    lock_guard lock(guard);
                    panel.live.phase=LiveSearch::Searching;
                    panel.live.info=info;
                    panel.live.searchStartMs=elapsed(job->start);
                };
                progress.reviewing=[&]{
                    lock_guard lock(guard);
                    panel.live.phase=LiveSearch::Reviewing;
                };
                progress.reviewed=[&](int area,const auto& snapshot){
                    auto& live=panel.live;
                    auto improves=[&]{return live.curve.empty()||area<live.curve.back().area;};
                    {
                        lock_guard lock(guard);
                        ++live.feasible;
                        if(!improves())return;
                    }
                    // Copy outside the lock. Publish the chart point and its
                    // layout together unless another worker already beat it.
                    auto view=snapshot();
                    lock_guard lock(guard);
                    if(!improves())return;
                    live.curve.push_back({job->attempts,area,elapsed(job->start)});
                    live.layout=move(view);
                };
            }
            shared_ptr<Result> result;
            J problem;
            const string operation=previous?"verify":"compile";
            auto describe=[&](const exception& e){
                auto& m=plan->source.at("modules");
                J context={{"accept",mode},{"steps",m.size()},{"materials",plan->source.at("nets").size()},
                           {"attempts",job->attempts},{"completed",job->completed},{"batches",job->batches}};
                return diagnostic(peer,operation,job->stage,gpuAvailable(),e,elapsed(job->start),move(context));
            };
            try{
                result=make_shared<Result>(previous?backend.verify(previous->design,mode,progress):
                                                     backend.compile(*plan,options,mode,progress));
                if(previous){
                    ensure(result->code==previous->code,fcc::tr("复核输出与原始蓝图不一致","Verification produced a different blueprint"));
                    // Verification replays the exact design. Preserve search
                    // provenance only, never port readings from the old run.
                    result->profile=previous->profile;
                    result->frontier=previous->frontier;
                    for(auto k:{"shape","frontier","selection","profile"})if(previous->summary.contains(k))
                        result->summary[k]=previous->summary.at(k);
                }
                if(result->report.at("passed")!=true)
                    problem=describe(Issue(Outcome::Failed,"ASSESSMENT_FAILED",fcc::tr("蓝图未通过验收，请检查报告中的产量和控制记录。","The blueprint failed acceptance. Check the output and control logs in the report.")));
            }catch(const exception& e){
                result.reset();
                if(!stop.stop_requested())problem=describe(e);
            }
            // Rechecks and repeated deliveries refer to the same compilation.
            // Stage I/O outside the job mutex, then publish only if the
            // client still owns this exact snapshot at completion.
            const auto compileMs=elapsed(job->start);
            if(interactive&&result&&problem.is_null()){
                lock_guard lock(guard);
                panel.live.phase=LiveSearch::Delivering;
            }
            HistoryDraft draft;
            const bool saving=archive&&!previous&&result&&problem.is_null()&&!stop.stop_requested();
            auto saveError=[&](const exception& e){
                // Never forward a filesystem diagnostic containing the host path to the game.
                job->archiveError=dynamic_cast<const fs::filesystem_error*>(&e)?
                    tr("请检查历史目录和写入权限。","Check the history directory and write permissions."):e.what();
            };
            if(saving){
                try{draft.stage(archiveRoot,*plan,*result,peer=="web",compileMs);}
                catch(const exception& e){saveError(e);}
            }
            unique_lock lock(guard);
            if(job->cancelled){
                lock.unlock();
                problem=describe(Issue(Outcome::Failed,"JOB_CANCELLED",tr("已从后端终端停止任务","Task stopped in the backend terminal")));
                lock.lock();
            }
            if(saving&&job->archiveError.empty()&&!stop.stop_requested()&&scopes.at(sid).snapshot==job->snapshot){
                try{job->archive=draft.publish();}
                catch(const exception& e){saveError(e);}
                if(!job->archive.empty()&&limit>0){
                    // The record is now committed. Keep the worker slot, but
                    // don't block the network while reading older previews.
                    lock.unlock();
                    bool trimmed=trimHistory(archiveRoot,limit,job->archive);
                    lock.lock();
                    if(!trimmed)note(tr("部分旧记录受保护或无法清理","Some older entries were protected or could not be removed"));
                }
            }
            // A disconnected client no longer owns the snapshot. Keep the
            // worker slot occupied until this thread reaches publication.
            active.reset();
            lastUse=Clock::now();
            panel.running=false;
            panel.cancelling=false;
            panel.live={};
            panel.attempts=job->attempts;panel.completed=job->completed;panel.batches=job->batches;
            panel.elapsedMs=stop.stop_requested()?elapsed(job->start):compileMs;
            if(stop.stop_requested()){
                const string stopped=tr("已停止","Stopped");
                LanguageScope ui(desktop);
                panel.stage=tr("已停止","Stopped");
                note(panel.stage+" · "+panel.title);
                if(job->cancelled){
                    job->elapsedMs=panel.elapsedMs;
                    job->done=true;
                    job->stage=stopped;
                    job->error=str(problem.at("error"));
                    job->problem=move(problem);
                }
                return;
            }
            job->elapsedMs=elapsed(job->start);job->done=true;
            auto& scope=scopes.at(sid);
            if(scope.snapshot!=job->snapshot){
                erase(scope.tasks,job);
                LanguageScope ui(desktop);
                panel.stage=tr("规划已切换","Plan replaced");
                note(panel.stage);
                return;
            }else if(result){
                job->stage=result->report.at("passed")==true?fcc::tr("已完成","Completed"):fcc::tr("验收未通过","Acceptance failed");
                job->output=move(result);
            }else{
                job->error=str(problem.at("error"));
                if(problem.contains("title"))job->stage=str(problem.at("title"));
            }
            job->problem=move(problem);
            LanguageScope display(desktop);
            panel.stage=job->problem.is_null()?tr("已完成","Completed"):
                job->output?tr("验收未通过","Acceptance failed"):
                job->lang==desktop?job->stage:tr("编译失败，请查看报告","Compilation failed. See report");
            if(!job->archive.empty())panel.lastArchive=job->archive;
            panel.archiveError=job->archiveError;
            note(panel.stage+" · "+panel.title);
            if(!panel.archiveError.empty())note(tr("未能写入蓝图历史","Could not save blueprint history"));
            while(scope.tasks.size()>Scope::history)scope.tasks.pop_front();
            const bool notify=prefs.notifications&&!silent&&!previous;
            const bool passed=job->problem.is_null();
            lock.unlock();
            logTiming(peer,previous?"verify.finished":"compile.finished",passed,job->elapsedMs);
            if(notify)try{
                LanguageScope ui(desktop);
                notifyDesktop(passed?tr("编译完成，蓝图已通过验收。","Compilation complete. The blueprint passed acceptance."):
                    tr("编译结束，未交付蓝图。请查看报告。","Compilation finished without a blueprint. Check the report."));
            }catch(const exception&){}
        });
        worker=move(task);
        job->owner=sid;
        s.tasks.push_back(job);active=job;
        panel.running=true;
        panel.live={};
        panel.live.verify=verify;
        if(verify)panel.live.phase=LiveSearch::Reviewing;
        panel.task=job->name;
        LanguageScope ui(desktop);
        panel.title=historyTitle(plan->form);
        panel.source=s.peer=="web"?"HTTP":"UDP";
        panel.archiveError.clear();
        note(string(verify?tr("开始复核","Verifying"):tr("开始编译","Compiling"))+" · "+panel.title);
        return success({{"job_id",job->name}});
    }
    J prepare(unique_lock<mutex>& lock,const string& sid,bool web,const J& body){
        if(scopes.at(sid).preparing)return busy();
        // Never keep a reference into scopes across unlock. Disconnect revokes
        // this import, even while the snapshot is being parsed or replayed.
        auto stop=scopes.at(sid).preparing.emplace().get_token();
        struct Reservation {
            State& owner;
            unique_lock<mutex>& lock;
            const string& sid;
            bool replay=false;
            ~Reservation(){
                if(!lock.owns_lock())lock.lock();
                if(replay)owner.restoring=false;
                auto i=owner.scopes.find(sid);
                if(i!=owner.scopes.end())i->second.preparing.reset();
            }
        } reservation{*this,lock,sid};
        lock.unlock();
        J document;
        const bool file=web&&body.contains("document");
        if(file){
            keys(body,{"op","document"},tr("文件导入","File import"));
            document=parse(body.at("document").get_ref<const string&>());
        }else keys(body,{"op","snapshot"},tr("导入","Import"));
        const J& snapshot=file?document:body.at("snapshot");
        const bool replay=file&&snapshot.is_object()&&snapshot.value("schema","")=="factorycc.synthesis.v1";
        if(replay){
            lock.lock();
            if(stop.stop_requested())return expired();
            if(active||restoring)return busy();
            restoring=reservation.replay=true;
            lock.unlock();
        }
        if(stop.stop_requested())return expired();
        auto plan=make_shared<Plan>(backend.prepare(replay?snapshot.at("production"):snapshot));
        const auto snapshotId=id();
        J response=plan->form;
        response["snapshot_id"]=snapshotId;
        shared_ptr<Ticket> saved;
        if(replay&&!stop.stop_requested()){
            auto result=make_shared<Result>(backend.verify(snapshot,"static",{[](string){},{},stop}));
            saved=make_shared<Ticket>();
            saved->snapshot=snapshotId;saved->result=id();saved->output=result;saved->done=true;
            response["restored"]={{"result_id",saved->result},{"summary",result->summary},{"assessment",result->report}};
        }
        lock.lock();
        if(stop.stop_requested())return expired();
        auto& s=scopes.at(sid);
        s.snapshot=snapshotId;s.plan=move(plan);
        erase_if(s.tasks,[](auto& v){return v->done;});
        if(saved)s.tasks.push_back(move(saved));
        return success(move(response));
    }
    J handle(const string& peer,int player,const string& sid,const string& rid,const J& body){
        ensure(player>0&&validId(sid)&&!rid.empty()&&validId(rid),fcc::tr("无效的会话或请求编号","Invalid session or request ID"));
        string op=str(body.at("op"));
        const bool submission=op=="compile"||op=="verify";
        const auto hash=submission?digest(body):string{};
        if(op=="hello"){
            ensure(sid.empty(),fcc::tr("请先发起新的握手","Start a new handshake first"));
            return hello(peer,player,body);
        }
        unique_lock lock(guard);
        if(closing)return expired();
        auto it=scopes.find(sid);
        const bool attached=it!=scopes.end()&&it->second.player==player&&it->second.peer==peer;
        // A visible status indicator must never allocate a session, keep an
        // idle one alive, or disclose another player's job or factory.
        if(op=="health"){
            keys(body,{"op"},fcc::tr("后端状态","Backend status"));
            auto response=backendInfo();
            const bool working=active||restoring;
            lock.unlock();
            if(peer!="web")response["operations"]=gameOperations;
            response.update(J{{"busy",working},{"cuda",gpuAvailable()},{"attached",attached}});
            return success(move(response));
        }
        if(!attached)return expired();
        if(peer=="web"&&(op=="history"||op=="history_view")){
            const bool list=op=="history";
            if(list)keys(body,{"op"},tr("蓝图历史","Blueprint history"));
            else keys(body,{"op","id"},tr("历史预览","History preview"));
            const bool enabled=prefs.archive;
            const auto directory=folder;
            lock.unlock();
            if(!list)return success(historyEntry(directory,str(body.at("id"))));
            auto index=historyIndex(directory);
            index["enabled"]=enabled;
            return success(move(index));
        }
        if(op=="disconnect"){
            keys(body,{"op"},fcc::tr("断开连接","Disconnect"));
            auto& s=it->second;
            if(s.preparing)s.preparing->request_stop();
            if(!s.tasks.empty()&&s.tasks.back()==active)worker.request_stop();
            if(lastGame==sid){
                LanguageScope ui(desktop);
                panel.connection=tr("已断开","Disconnected");
                lastGame.clear();
                panel.gameBuild=s.gameBuild;panel.gameApi=FCC_API;
                panel.gamePort=gamePort(peer);
                note(panel.connection);
            }
            scopes.erase(it);
            return success(J::object());
        }
        auto& s=it->second;s.seen=Clock::now();
        if(peer!="web")contact(sid,s);
        if(op=="prepare")return prepare(lock,sid,peer=="web",body);
        if(submission)return submit(s,sid,rid,body,hash);
        if(op=="status"){
            keys(body,{"op","job_id"},fcc::tr("进度","Progress"));
            string jobId=str(body.at("job_id"));
            auto ticket=ranges::find(s.tasks,jobId,&Ticket::name);
            ensure(ticket!=s.tasks.end(),fcc::tr("任务不存在或已过期","Job not found or expired"));
            auto& job=**ticket;
            ensure(job.snapshot==s.snapshot,fcc::tr("此任务与当前计划不匹配","This job does not match the current plan"));
            J r={{"job_id",job.name},{"stage",job.stage},{"state",job.done?"done":"running"},
                 {"elapsed_ms",job.done?job.elapsedMs:elapsed(job.start)}};
            if(job.batches)r["progress"]={{"attempts",job.attempts},{"completed",job.completed},{"batches",job.batches}};
            if(!job.problem.is_null()){
                r["diagnostic"]=job.problem;
                r["outcome"]=job.problem.at("outcome");
            }else if(job.done)r["outcome"]="success";
            if(!job.error.empty()){
                auto& outcome=job.problem.at("outcome");
                r["state"]=outcome=="failed"?"failed":outcome=="search_exhausted"?"exhausted":"rejected";
                r["error"]=job.error;
            }
            else if(job.done){
                r.update(J{{"result_id",job.result},{"summary",job.output->summary},{"assessment",job.output->report}});
                if(!job.archive.empty())r["history_id"]=job.archive;
                if(!job.archiveError.empty())r["history_error"]=job.archiveError;
            }
            return success(move(r));
        }
        if(op=="blueprint"||(peer=="web"&&op=="view")){
            keys(body,{"op","result_id"},fcc::tr("读取结果","Read result"));
            string key=str(body.at("result_id"));
            auto ticket=s.latest(key);
            auto result=ticket->output;
            if(op=="blueprint"){
                ensure(ticket->done,fcc::tr("复核尚未结束，无法交付蓝图","Wait for verification to finish before retrieving the blueprint"));
                ensure(ticket->error.empty(),fcc::tr("最近一次复核未完成，请重新复核后交付蓝图","The last verification was interrupted. Run verification again before retrieving the blueprint"));
                ensure(result->report.at("passed")==true,fcc::tr("验收未通过，无法交付蓝图","The blueprint cannot be retrieved because acceptance failed"));
                lock.unlock();
                return success({{"result_id",key},{"code",result->code}});
            }
            lock.unlock();
            return success({{"result_id",key},{"layout",result->layout},{"document",canonical(result->design)},
                            {"frontier",result->frontier},{"profile",result->profile},{"metrics",result->metrics}});
        }
        return failed(fcc::tr("未知请求 ","Unknown request ")+op);
    }
};
Jobs::Jobs(Compiler b,const ServerOptions& opts):state(make_unique<State>(move(b),opts)){}
Jobs::~Jobs()=default;
void Jobs::stop(){state->stop();}
fs::path Jobs::historyFolder()const{
    lock_guard lock(state->guard);
    return state->folder;
}
void Jobs::configure(const Preferences& prefs){
    auto path=historyPath(prefs,state->location);
    lock_guard lock(state->guard);
    state->prefs=prefs;
    state->folder=move(path);
    state->lastUse=Clock::now();
    setLogLevel(prefs.logLevel);
}
void Jobs::interacted(){
    lock_guard lock(state->guard);
    state->lastUse=Clock::now();
}
bool Jobs::idleExpired(){
    lock_guard lock(state->guard);
    const int minutes=state->prefs.idleMinutes;
    if(!minutes||state->active||state->requests||state->restoring||state->closing)return false;
    if(chrono::duration_cast<chrono::minutes>(Clock::now()-state->lastUse).count()<minutes)return false;
    state->closing=true;
    return true;
}
Overview Jobs::overview()const{
    lock_guard lock(state->guard);
    auto info=state->panel;
    const auto& sid=state->active&&info.source=="UDP"?state->active->owner:state->lastGame;
    if(auto it=state->scopes.find(sid);it!=state->scopes.end()){
        const auto& game=it->second;
        info.game=Clock::now()-game.seen<chrono::seconds(30)?Overview::Recent:Overview::Silent;
        info.lastContactMs=game.contactMs;
        info.gameVersion=game.gameVersion;
        info.gameBuild=game.gameBuild;info.gameApi=FCC_API;
        info.gamePort=gamePort(game.peer);
        LanguageScope ui(state->desktop);
        info.connection=acceptedHandshake(info.gameBuild);
    }
    if(auto& job=state->active){
        info.elapsedMs=elapsed(job->start);
        info.stage=job->stage;
        info.attempts=job->attempts;
        info.completed=job->completed;
        info.batches=job->batches;
    }
    return info;
}
bool Jobs::cancel(const string& task){
    lock_guard lock(state->guard);
    auto& job=state->active;
    if(!job||job->name!=task||job->cancelled||!job->archive.empty())return false;
    job->cancelled=true;
    state->panel.cancelling=true;
    state->worker.request_stop();
    return true;
}
J Jobs::call(const string& peer,int player,const string& sid,const string& rid,const J& body){
    auto start=Clock::now();
    string op=body.contains("op")&&body.at("op").is_string()?str(body.at("op")):"";
    auto stage=requestStage(op);
    // A health probe alone must not keep a server alive. Cover the entire
    // request, including file reads and planning outside the jobs mutex.
    struct Activity {
        State* owner;
        explicit Activity(State* s):owner(s){
            if(owner){lock_guard lock(owner->guard);++owner->requests;}
        }
        ~Activity(){
            if(!owner)return;
            lock_guard lock(owner->guard);
            --owner->requests;
            owner->lastUse=Clock::now();
        }
    } activity(stage||op=="disconnect"?state.get():nullptr);
    auto explain=[&](const exception& e,const string& kind){
        auto detail=diagnostic(peer,op,stage,gpuAvailable(),e,elapsed(start));
        J r=failed(str(detail.at("error")),detail.at("outcome")=="failed"?kind:"rejected");
        r["outcome"]=detail.at("outcome");
        if(op=="hello")r.update(backendInfo());
        r["diagnostic"]=move(detail);return r;
    };
    try{
        auto r=state->handle(peer,player,sid,rid,body);
        if(stage||op=="disconnect")logTiming(peer,op,r.at("ok").get<bool>(),elapsed(start));
        if(stage&&!r.at("ok").get<bool>()){
            auto kind=str(r.at("kind"));
            return explain(Issue(Outcome::Failed,kind=="api"?"API_MISMATCH":kind=="capability"?"MISSING_CAPABILITY":kind,str(r.at("error"))),kind);
        }
        return r;
    }catch(const exception& e){
        if(!stage)return failed(e.what());
        return explain(e,"request");
    }
}
}
