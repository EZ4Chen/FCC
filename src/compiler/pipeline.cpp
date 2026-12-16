#include <fcc/compiler.hpp>
#include <fcc/economy.hpp>
#include "emit/blueprint.hpp"
#include <format>

extern "C" __declspec(dllimport) int fcc_compile_v3(const char*,size_t,char**,size_t*,
    int (*)(const void*,int,int) noexcept,const void*) noexcept;
extern "C" __declspec(dllimport) void fcc_free_v1(char*) noexcept;

#ifdef FCC_CUDA
extern "C" __declspec(dllimport) int fcc_cuda_available_v1() noexcept;
#endif

namespace fcc {
bool cudaAvailable() noexcept {
#ifdef FCC_CUDA
    return fcc_cuda_available_v1()!=0;
#else
    return false;
#endif
}
namespace {
int notify(const void* context,int finishedBatch,int batches) noexcept {
    auto& p=*static_cast<const Progress*>(context);
    if(p.stop.stop_requested())return 0;
    p.search(finishedBatch!=0,batches);
    return 1;
}
J invoke(const J& ir,const J& devices,const J& opt,bool placement,const Progress* progress=nullptr){
    J request={{"production",ir},{"hardware",devices}};
    if(placement)request["placement"]=opt;
    else{request["config"]=opt;request["profile"]=true;}
    string text=request.dump();
    char* out=nullptr;size_t size=0;
    int rc=fcc_compile_v3(text.data(),text.size(),&out,&size,progress?notify:nullptr,progress);
    unique_ptr<char,decltype(&fcc_free_v1)> guard(out,fcc_free_v1);
    ensure(out!=nullptr,"物理编译器未返回结果");
    if(rc)throw invalid_argument(string(out,size));
    return J::parse(out,out+size);
}
void measuredInputs(J& summary,const J& windows){
    if(windows.empty())return;
    map<pair<string,string>,vector<double>> groups;
    for(auto& port:summary.at("ports")){
        if(port.at("role")!="input"||!port.contains("loader")||port.contains("continuation"))continue;
        const auto id=str(port.at("entity_id"));
        double items=0,seconds=0;
        for(auto& w:windows){
            if(!w.contains("inlets")||!w.at("inlets").contains(id)){seconds=0;break;}
            double q=w.at("inlets").at(id),t=w.at("seconds");
            ensure(isfinite(q)&&q>=0&&isfinite(t)&&t>0,"FB 入口计量无效 "+id);
            items+=q*t;seconds+=t;
        }
        if(seconds==0)continue;
        port["measured_rate"]=items/seconds;
        groups[{str(port.at("item")),str(port.at("edge"))}].push_back(items/seconds);
    }
    if(summary.contains("input_balance"))for(auto& row:summary.at("input_balance")){
        auto& rates=groups[{str(row.at("material")),str(row.at("edge"))}];
        if(row.at("count")!=rates.size())continue;
        double target=row.at("per_port"),error=0;
        for(auto q:rates)error=max(error,abs(q-target));
        row["measured_deviation"]=error;
    }
}
void measure(Result& r,const Evaluation& fb,const Progress& progress,Clock::time_point deadline){
    auto observation=fb.run(r,progress,deadline);
    auto& attempt=r.report.at("attempts").back();
    const string mode=r.layout.at("startup").empty()?"warm":"cold";
    ensure(observation.at("sig")==attempt.at("sig")&&observation.at(mode).at("mode")==mode,"FB 验收对象或启动方式不符");
    attempt[mode]=observation.at(mode);
    if(attempt.at(mode).contains("windows"))measuredInputs(r.summary,attempt.at(mode).at("windows"));
    if(observation.contains("control"))attempt["control"]=observation.at("control");
    bool passed=attempt.at(mode).at("passed")==true&&(!attempt.contains("control")||attempt.at("control").at("passed")==true);
    r.report["passed"]=passed;r.report["mode"]=mode;
    if(!passed)r.report["accepted"]=nullptr;
}
void validateMode(const J& ir,const string& mode,const Evaluation& fb){
    ensure(mode=="static"||mode=="warm"||mode=="cold","不支持的验收方式");
    if(mode!="static"){
        ensure((mode=="cold")==ir.contains("startup"),"初始投料必须使用冷启动，其余计划使用热启动");
        ensure(ir.at("delivery")=="belt","入箱交付仅支持静态复核");
        ensure(fb.available(),"未连接独立 FactoryBench 环境");
    }
}
}
Plan Compiler::prepare(const J& snapshot)const{
    const bool report=snapshot.is_object()&&snapshot.value("schema","")=="factorycc.diagnostic.v1";
    if(report)ensure(snapshot.contains("snapshot")&&(snapshot.at("snapshot").contains("evaluated")||
                      snapshot.at("snapshot").value("schema","")=="factorycc.production.v1"),"这份诊断报告不含可重放的生产计划。请查看错误阶段和原因。");
    auto ir=lower(report?snapshot.at("snapshot"):snapshot);
    validate(ir);
    if(report&&snapshot.contains("settings"))ir=fcc::apply(ir,snapshot.at("settings"));
    J form=prepareForm(ir,catalog);
    return {move(ir),move(form)};
}
Result Compiler::verify(const J& design,const string& mode,const Progress& progress)const{
    const auto& ir=design.at("production");
    const auto& decision=design.at("placement");
    ensure(design.at("schema")=="factorycc.synthesis.v1"&&design.at("verification").at("design")==digest(J::array({ir,decision})),
           "生产合同或物理决策与签名不一致");
    validate(ir);validateMode(ir,mode,external);
    auto start=Clock::now();
    progress.stage("重放物理决策");
    auto hw=catalog.resolve(ir,catalog.describe(ir).at("options"));
    const J& placement=decision.at("physical");
    auto result=materialize(ir,hw,placement,invoke(ir,hw,placement,true));
    ensure(result.design==design,"独立重放的设计与原结果不一致");
    if(mode!="static")measure(result,external,progress,Clock::now()+external.timeout);
    result.report["elapsed_ms"]=elapsed(start);
    return result;
}
Result Compiler::compile(const Plan& plan,const J& settings,const string& mode,const Progress& progress)const{
    J ir=fcc::apply(plan.source,settings);
    validateMode(ir,mode,external);
    auto profile=catalog.resolve(ir,plan.form.at("options"));
    auto config=searchSettings(ir);
    progress.stage("联合布局、布线与供电");
    auto start=Clock::now();
    auto search=invoke(ir,profile,config,false,&progress);
    double nativeMs=elapsed(start);
    auto& frontier=search.at("frontier");
    if(frontier.empty()){
        map<string,int> failures;
        map<string,int> affected;
        map<string,map<string,int>> byReason;
        J lane,exit;
        int reversed=0,routed=0;
        for(auto& e:search.at("trace")){
            if(e.value("reason","")=="machine footprint")throw Issue("AREA_LIMIT","仅生产机器的占地已超过面积上限",
                {{"machine_area",e.at("machine_area")},{"limit",e.at("limit")}});
            if(e.contains("error"))++failures[str(e.at("error"))];
            if(e.contains("exit_conflict")&&(exit.is_null()||(!exit.at("queued").get<bool>()&&
               e.at("exit_conflict").at("queued").get<bool>()))){
                exit=e.at("exit_conflict");
                for(auto k:{"island","generation","version"})exit[k]=e.at(k);
            }
            if(e.contains("repair_of")){
                ++reversed;
                if(!exit.is_null()&&exit.at("version")==e.at("repair_of")&&exit.at("island")==e.at("island")&&
                   exit.at("generation")==e.at("generation"))exit["outcome"]=e.value("error",e.value("phase",""));
            }
            if(e.contains("request")&&(e.contains("routed")||e.contains("routing_rounds")))++routed;
            if(!e.value("net","").empty()){
                auto key=str(e.at("net"));
                ++affected[key];
                if(e.contains("error"))++byReason[str(e.at("error"))][key];
            }
            if(e.value("error","")=="catalyst lane capacity"&&
               (lane.is_null()||e.at("required_rate")>lane.at("required_rate")))
                lane={{"material",e.at("net")},{"required_rate",e.at("required_rate")},{"available_rate",e.at("available_rate")}};
        }
        auto most=max_element(failures.begin(),failures.end(),[](auto& a,auto& b){return a.second<b.second;});
        string cause=most==failures.end()?"":most->first;
        string location;
        if(auto it=byReason.find(cause);it!=byReason.end()){
            location=ranges::max_element(it->second,{},[](auto& v){return v.second;})->first;
            for(auto& row:ir.at("modules"))if(str(row.at("id"))==location){
                location=str(row.at("recipe"));break;
            }
        }
        if(!lane.is_null())
            throw Issue("CATALYST_LANE_CAPACITY",format("催化剂 {} 回流需要 {:.9g} 件/秒，超过所选传送带的单侧容量 {:.9g} 件/秒。请允许更快的传送带。",
                str(lane.at("material")),lane.at("required_rate").get<double>(),lane.at("available_rate").get<double>()),
                lane);
        if(cause=="storage bank capacity")cause="按当前箱容量和堆叠上限，缓冲区无法容纳所需库存";
        if(cause=="occupied exit")cause="预留的传送带出口被占用";
        if(cause=="face capacity")cause="机器周围没有足够的机械臂安装位置来满足取放需求";
        if(cause=="no feasible terminal pair")cause="同一条混合带无法在这排机器上同时供应两种原料";
        if(cause=="inserter capacity")cause="当前排布下机械臂的取放速率不足";
        if(cause=="reserve signal reach")cause="库存控制信号超出了电路线的连接距离";
        if(cause=="pipe access")cause="管道无法连接所有流体接口";
        if(cause=="no filtered inserter")cause="分拣需要支持筛选且臂长合适的机械臂";
        if(cause=="insufficient surplus space")cause="指定角落没有足够的空间放置副产物出口";
        if(cause=="beacon coverage")cause="无法在保留取放口和物流通道的同时满足每台机器的插件塔数量";
        if(cause=="beacon interference")cause="相邻机列或拼接副本的插件塔会额外影响机器";
        if(!location.empty())cause+="（"+location+"）";
        if(failures.contains("body area"))cause="工厂主体超过面积上限";
        J details={{"failures",failures},{"affected",affected},{"by_reason",byReason},{"search",config}};
        if(!exit.is_null()){
            if(!exit.contains("outcome"))exit["outcome"]=exit.at("queued").get<bool>()?"not tried":"not queued";
            details["exit_conflict"]=move(exit);
            details["reversal_attempts"]=reversed;
            details["routing_attempts"]=routed;
        }
        throw Issue("NO_LAYOUT","本次预算内没有完整可行的布局"+(cause.empty()?string{}:"。常见原因是"+cause),move(details));
    }
    for(size_t i=1;i<frontier.size();++i)ensure(frontier.at(i-1).at("body_area")<frontier.at(i).at("body_area")&&
        frontier.at(i-1).at("variable_us")>frontier.at(i).at("variable_us"),"主体面积与采集工时前沿无效");
    auto phase=Clock::now();
    J attempts=J::array(),points=J::array();
    for(auto& row:frontier)points.push_back({{"width",row.at("width")},{"height",row.at("height")},
                                           {"area",row.at("area")},{"bill",row.at("bill")},
                                           {"variable_us",row.at("variable_us")},{"towers",row.value("tower_count",0)},
                                           {"body_area",row.at("body_area")},{"body_span",row.at("body_span")}});
    progress.stage("整厂静态复核");
    auto rebuild=[&](const J& row){
        const auto& placement=row.at("placement");
        auto replay=invoke(ir,profile,placement,true);
        for(auto k:{"area","bill","variable_us","unpriced_key","width","height","body_area","body_span","body_origin","occupied","material_span"})
            ensure(replay.at("metrics").at(k)==row.at(k),"重放与入选方案不一致");
        if(row.contains("layout"))ensure(row.at("layout")==replay.at("layout"),"重放实体或物流分配不符");
        return materialize(ir,profile,placement,replay);
    };
    // Rejected layouts must not define an unattainable ideal for the next
    // FB attempt. Only the original shape and inlet class can compete.
    vector<const J*> candidates;
    const auto& first=frontier.front();
    for(auto& row:search.at("archive"))
        if(row.value("shape_band",-1)==first.value("shape_band",-1)&&
           row.value("input_ports",-1)==first.value("input_ports",-1))candidates.push_back(&row);
    auto effort=[](const J& row)->economy::Effort{return {row.at("variable_us"),str(row.at("unpriced_key"))};};
    Result result;
    auto deadline=Clock::time_point::max();
    set<string> seen;
    ensure(!candidates.empty(),"候选集与前沿不一致");
    while(!candidates.empty()){
        vector<economy::Candidate> options;
        for(auto row:candidates)options.push_back({row->at("body_area"),effort(*row),
                                                   row->at("area"),row->value("tower_count",0)});
        auto choice=economy::select(options);
        auto it=candidates.begin()+choice.winner;
        const auto& winner=**it;
        auto match=ranges::find_if(frontier,[&](auto& row){return row.at("placement")==winner.at("placement");});
        ensure(!seen.empty()||match!=frontier.end(),"综合推荐未进入可行前沿");
        auto next=rebuild(match==frontier.end()?winner:*match);
        candidates.erase(it);
        if(!seen.insert(str(next.summary.at("sig"))).second)continue;
        result=move(next);
        result.summary["selection"]=choice.balance.report(winner.at("body_area"),effort(winner));
        if(mode=="static")break;
        if(deadline==Clock::time_point::max())deadline=Clock::now()+external.timeout;
        measure(result,external,progress,deadline);
        attempts.push_back(result.report.at("attempts").back());
        if(result.report.at("passed")==true)break;
    }
    if(mode!="static")result.report["attempts"]=move(attempts);
    result.report["elapsed_ms"]=elapsed(phase);
    result.frontier=move(points);
    result.profile=search.at("profile");
    result.profile.update(J{{"native_ms",nativeMs},{"total_ms",elapsed(start)},{"valid",search.at("valid")},
                            {"partitions",search.at("partitions")},{"structures",search.at("structures")},
                            {"config",config},{"shape",search.at("shape")}});
    result.summary["shape"]=search.at("shape");
    result.summary["frontier"]=result.frontier;
    result.summary["profile"]={{"total_ms",result.profile.at("total_ms")},{"valid",result.profile.at("valid")},
                               {"partitions",result.profile.at("partitions")},{"structures",result.profile.at("structures")}};
    return result;
}
}
