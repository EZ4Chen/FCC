#include <fcc/compiler.hpp>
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
        J lane;
        for(auto& e:search.at("trace")){
            if(e.value("reason","")=="machine footprint")throw Issue("AREA_LIMIT","仅生产机器的占地已超过面积上限",
                {{"machine_area",e.at("machine_area")},{"limit",e.at("limit")}});
            if(e.contains("error"))++failures[str(e.at("error"))];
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
        throw Issue("NO_LAYOUT","本次预算内没有完整可行的布局"+(cause.empty()?string{}:"。常见原因是"+cause),
                    {{"failures",failures},{"affected",affected},{"by_reason",byReason},{"search",config}});
    }
    for(size_t i=1;i<frontier.size();++i)ensure(frontier.at(i-1).at("body_area")<frontier.at(i).at("body_area")&&
        frontier.at(i-1).at("bill")>frontier.at(i).at("bill"),"面积和费用前沿无效");
    bool economy=ir.value("objective","area")=="economy";
    auto& winner=economy?frontier.back():frontier.front();
    auto phase=Clock::now();
    J attempts=J::array(),points=J::array();
    for(auto& row:frontier)points.push_back({{"width",row.at("width")},{"height",row.at("height")},
                                           {"area",row.at("area")},{"bill",row.at("bill")},
                                           {"body_area",row.at("body_area")},{"body_span",row.at("body_span")}});
    progress.stage("整厂静态复核");
    auto rebuild=[&](const J& row){
        const auto& placement=row.at("placement");
        auto replay=invoke(ir,profile,placement,true);
        for(auto k:{"area","bill","width","height","body_area","body_span","body_origin","occupied","material_span"})
            ensure(replay.at("metrics").at(k)==row.at(k),"重放与入选方案不一致");
        if(row.contains("layout"))ensure(row.at("layout")==replay.at("layout"),"重放实体或物流分配不符");
        return materialize(ir,profile,placement,replay);
    };
    Result result=rebuild(winner);
    if(mode!="static"){
        // A rejected design leaves the feasible set. With a lexicographic
        // preference the best remaining closed design is always on its frontier.
        vector<const J*> order;
        for(auto& row:search.at("archive"))
            if(row.value("shape_band",-1)==winner.value("shape_band",-1)&&
               row.value("input_ports",-1)==winner.value("input_ports",-1))order.push_back(&row);
        if(economy)stable_sort(order.begin(),order.end(),[](auto a,auto b){return a->at("bill")<b->at("bill");});
        set<string> seen;
        // All candidates share one time budget, starting at the first FB run.
        auto deadline=Clock::now()+external.timeout;
        measure(result,external,progress,deadline);
        seen.insert(str(result.summary.at("sig")));
        for(auto row:order){
            if(result.report.at("passed")==true)break;
            if(row->at("placement")==winner.at("placement"))continue;
            auto next=rebuild(*row);
            if(!seen.insert(str(next.summary.at("sig"))).second)continue;
            attempts.push_back(result.report.at("attempts").back());
            result=move(next);
            measure(result,external,progress,deadline);
        }
        attempts.push_back(result.report.at("attempts").back());
        result.report["attempts"]=move(attempts);
    }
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
