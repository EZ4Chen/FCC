#include <fcc/language.hpp>
#include "service.hpp"
#include <deque>
#include <mutex>
#include <thread>

namespace fcc {
namespace {
struct Ticket {
    Language lang=language;
    string name=id(),snapshot,request,hash,stage=fcc::tr("已接受","Accepted"),result,error;
    Clock::time_point start=Clock::now();
    double elapsedMs=0;
    int attempts=0,completed=0,batches=0;
    bool done=false;
    // A completed ticket owns a single coherent summary and assessment.
    // A pending/interrupted verification keeps the design for retry only.
    shared_ptr<const Result> output;
    J problem;
};
struct Scope {
    string peer;
    int player=0;
    Clock::time_point seen=Clock::now();
    string snapshot;
    shared_ptr<const Plan> plan;
    // The two frontends display one design at a time. Keep a small, bounded
    // retry window, retiring request IDs and their heavy layouts together.
    static constexpr size_t history=4;
    deque<shared_ptr<Ticket>> tasks;
    bool busy()const{return !tasks.empty()&&!tasks.back()->done;}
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
const char* requestStage(string_view op){
    if(op=="prepare")return tr("读取计划与校验供需","Reading the plan and checking supply and demand");
    if(op=="hello")return tr("连接编译器","Connecting to the compiler");
    if(op=="compile")return tr("提交编译","Submitting the compilation job");
    if(op=="verify")return tr("提交复核","Submitting verification");
    if(op=="status")return tr("读取编译进度","Reading compilation progress");
    if(op=="blueprint")return tr("交付蓝图","Retrieving the blueprint");
    if(op=="view")return tr("读取布局","Reading the layout");
    return nullptr;
}
}
struct Jobs::State {
    Compiler backend;
    mutex guard;
    map<string,Scope> scopes;
    shared_ptr<Ticket> active;
    jthread worker;
    const bool gpu=fcc::cudaAvailable();
    explicit State(Compiler b):backend(move(b)){}
    ~State(){if(worker.joinable()){worker.request_stop();worker.join();}}
    J hello(const string& peer,int player,const J& msg){
        // Both clients send the complete build ID, even for a public release.
        // No session is allocated for a missing ID or the wrong transport.
        const bool web=peer=="web";
        if(web)keys(msg,{"op","web_version"},fcc::tr("网页握手","Web handshake"));
        else keys(msg,{"op","mod_version","game_version"},fcc::tr("游戏握手","Game handshake"));
        auto client=msg.value(web?"web_version":"mod_version","");
        if(client!=FCC_BUILD){
            if(client.empty()||client.size()>80||client.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz.-")!=string::npos)
                client=fcc::tr("未提供有效构建号","missing or invalid build ID");
            return failed(string(fcc::tr("构建不匹配。后端 " FCC_BUILD "，","Build mismatch. Backend " FCC_BUILD ", "))+(web?fcc::tr("网页 ","Web client "):"Mod ")+client+
                (web?fcc::tr("。请刷新网页。",". Refresh the page."):fcc::tr("。请关闭旧后端，使用与 Mod 同一套构建的程序。",". Close the old backend and start the one packaged with this mod.")),"build");
        }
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
            if(it!=scopes.end())scopes.erase(it);
        }
        string session=id();
        auto& s=scopes[session];
        s.player=player;s.peer=peer;
        J modes=J::array({"static"}),guides=J::array({"off","cpu"});
        if(backend.hasBench()){modes.push_back("warm");modes.push_back("cold");}
        if(gpu)guides.push_back("cuda");
        auto response=buildInfo();
        response.update(J{{"session",session},{"page_size",pageSize},
            {"operations",{"prepare","compile","status","verify","blueprint"}},{"accepts",modes},{"guides",guides}});
        return success(move(response));
    }
    J submit(Scope& s,const string& sid,const string& request,const J& msg){
        bool verify=msg.at("op")=="verify";
        if(verify)keys(msg,{"op","result_id","accept"},fcc::tr("复核","Verification"));
        else keys(msg,{"op","snapshot_id","settings","accept"},fcc::tr("编译","Compilation"));
        string hash=digest(msg);
        for(auto& old:s.tasks)if(old->snapshot==s.snapshot&&old->request==request){
            ensure(old->hash==hash,fcc::tr("同一请求编号不能更换参数","Cannot change parameters for the same request ID"));
            return success({{"job_id",old->name}});
        }
        if(active)return failed(fcc::tr("本机编译器正在处理另一项任务","The local compiler is busy with another job"),"busy");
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
            ensure(gpu,fcc::tr("当前编译器或显卡不支持 CUDA 反向距离","This compiler or GPU does not support CUDA reverse distances"));
        // Work is private to the accepted snapshot, even when the user imports
        // another factory before this job finishes. Only publication takes the lock.
        jthread task([this,sid,job,plan,previous,mode,peer=s.peer,options=move(options)](stop_token stop){
            LanguageScope locale(job->lang);
            Progress progress;progress.stop=stop;
            progress.stage=[&](string text){lock_guard lock(guard);job->stage=move(text);};
            // Search workers may finish out of order. Publish one coherent
            // snapshot per poll, independent of the order of their callbacks.
            progress.search=[&](bool finishedBatch,int batches){
                lock_guard lock(guard);
                job->batches=batches;
                if(finishedBatch)++job->completed;
                else ++job->attempts;
            };
            shared_ptr<Result> result;
            J problem;
            const string operation=previous?"verify":"compile";
            auto describe=[&](const exception& e){
                auto& m=plan->source.at("modules");
                J context={{"accept",mode},{"steps",m.size()},{"materials",plan->source.at("nets").size()},
                           {"attempts",job->attempts},{"completed",job->completed},{"batches",job->batches}};
                return diagnostic(peer,operation,job->stage,gpu,e,elapsed(job->start),move(context));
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
                if(stop.stop_requested())return;
                result.reset();problem=describe(e);
            }
            lock_guard lock(guard);
            job->elapsedMs=elapsed(job->start);job->done=true;
            auto& scope=scopes.at(sid);
            if(scope.snapshot!=job->snapshot){
                erase(scope.tasks,job);
            }else if(result){
                job->stage=result->report.at("passed")==true?fcc::tr("已完成","Completed"):fcc::tr("验收未通过","Acceptance failed");
                job->output=move(result);
            }else{
                job->error=str(problem.at("error"));
                if(problem.contains("title"))job->stage=str(problem.at("title"));
            }
            job->problem=move(problem);
            while(scope.tasks.size()>Scope::history)scope.tasks.pop_front();
            active.reset();
        });
        worker=move(task);
        s.tasks.push_back(job);active=job;
        return success({{"job_id",job->name}});
    }
    J handle(const string& peer,int player,const string& sid,const string& rid,const J& body){
        ensure(player>0&&validId(sid)&&!rid.empty()&&validId(rid),fcc::tr("无效的会话或请求编号","Invalid session or request ID"));
        string op=str(body.at("op"));
        unique_lock lock(guard);
        if(op=="hello"){
            ensure(sid.empty(),fcc::tr("请先发起新的握手","Start a new handshake first"));
            return hello(peer,player,body);
        }
        auto it=scopes.find(sid);
        const bool attached=it!=scopes.end()&&it->second.player==player&&it->second.peer==peer;
        // A visible status indicator must never allocate a session, keep an
        // idle one alive, or disclose another player's job or factory.
        if(op=="health"){
            keys(body,{"op"},fcc::tr("后端状态","Backend status"));
            auto response=buildInfo();
            response.update(J{{"busy",bool(active)},{"cuda",gpu},{"attached",attached}});
            return success(move(response));
        }
        if(!attached)
            return failed(fcc::tr("会话已失效，请重新连接","Session expired. Reconnect to continue"),"session");
        auto& s=it->second;s.seen=Clock::now();
        if(op=="prepare"){
            // The browser transfers file text unchanged, including signed numbers
            // and integer tokens that ECMAScript cannot represent exactly.
            J document;
            bool file=peer=="web"&&body.contains("document");
            if(file){
                keys(body,{"op","document"},fcc::tr("文件导入","File import"));
                document=parse(str(body.at("document")));
            }else keys(body,{"op","snapshot"},fcc::tr("导入","Import"));
            const J& snapshot=file?document:body.at("snapshot");
            bool replay=file&&snapshot.is_object()&&snapshot.value("schema","")=="factorycc.synthesis.v1";
            if(replay&&active)return failed(fcc::tr("本机编译器正在处理另一项任务","The local compiler is busy with another job"),"busy");
            auto plan=make_shared<Plan>(backend.prepare(replay?snapshot.at("production"):snapshot));
            shared_ptr<const Result> restored;
            if(replay)restored=make_shared<Result>(backend.verify(snapshot,"static",{[](string){},{}}));
            s.snapshot=id();s.plan=plan;
            erase_if(s.tasks,[](auto& v){return v->done;});
            J response=plan->form;
            response["snapshot_id"]=s.snapshot;
            if(restored){
                auto saved=make_shared<Ticket>();
                saved->snapshot=s.snapshot;saved->result=id();saved->output=restored;saved->done=true;
                s.tasks.push_back(saved);
                response["restored"]={{"result_id",saved->result},{"summary",restored->summary},{"assessment",restored->report}};
            }
            return success(move(response));
        }
        if(op=="compile"||op=="verify")return submit(s,sid,rid,body);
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
Jobs::Jobs(Compiler b):state(make_unique<State>(move(b))){}
Jobs::~Jobs()=default;
bool Jobs::cudaAvailable()const{return state->gpu;}
J Jobs::call(const string& peer,int player,const string& sid,const string& rid,const J& body){
    auto start=Clock::now();
    string op=body.contains("op")&&body.at("op").is_string()?str(body.at("op")):"";
    auto stage=requestStage(op);
    auto explain=[&](const exception& e,const string& kind){
        auto detail=diagnostic(peer,op,stage,state->gpu,e,elapsed(start));
        J r=failed(str(detail.at("error")),detail.at("outcome")=="failed"?kind:"rejected");
        r["outcome"]=detail.at("outcome");
        if(op=="hello")r.update(buildInfo());
        r["diagnostic"]=move(detail);return r;
    };
    try{
        auto r=state->handle(peer,player,sid,rid,body);
        if(stage&&!r.at("ok").get<bool>()){
            auto kind=str(r.at("kind"));
            return explain(Issue(Outcome::Failed,kind=="build"?"BUILD_MISMATCH":kind,str(r.at("error"))),kind);
        }
        return r;
    }catch(const exception& e){
        if(!stage)return failed(e.what());
        return explain(e,"request");
    }
}
}
