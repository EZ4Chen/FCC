#include <fcc/compiler.hpp>
#include <fcc/bench.hpp>
#include <fcc/economy.hpp>
#include "emit/blueprint.hpp"
#include "assessment/events.hpp"
#include "physical.hpp"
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
void screen(Result& r,const Progress& progress){
    auto& ir=r.layout.at("ir");
    if(!ir.contains("risk_horizon")&&!r.layout.contains("freshness"))return;
    auto routes=assessment::measuredRoutes(ir,r.layout);
    r.summary["simulation"]=assessment::simulate(ir,r.layout,routes,progress.stop);
}
// Use the same sample streams and horizon. A shorter or incomplete
// simulation cannot displace a candidate. If risks trade off, retain
// the existing area / construction choice rather than inventing weights.
bool safer(const J& a,const J& b){
    if(a.at("truncated")==true||b.at("truncated")==true||a.at("trials")!=b.at("trials"))return false;
    if(a.at("steady")!=b.at("steady"))return a.at("steady")>b.at("steady");
    bool better=false;
    if(a.contains("restart")&&b.contains("restart")){
        auto& x=a.at("restart");auto& y=b.at("restart");
        if(x.at("truncated")==true||y.at("truncated")==true)return false;
        if(x.at("restarted")!=y.at("restarted"))return x.at("restarted")==true;
    }
    for(auto key:{"blocked","shortage","spoiled","pending"}){
        if(a.at(key)>b.at(key))return false;
        better|=a.at(key)<b.at(key);
    }
    return better;
}
int notify(const void* context,int finishedBatch,int batches) noexcept {
    auto& p=*static_cast<const Progress*>(context);
    if(p.stop.stop_requested())return 0;
    p.search(finishedBatch!=0,batches);
    return 1;
}
}
J invokePhysical(const J& ir,const J& devices,const J& opt,bool placement,const Progress* progress){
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
namespace {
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
    auditRates(r.layout.at("ir"),attempt.at(mode));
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
        ensure(!ir.contains("objectives"),"设备直接交付按实装产能静态复核。FB 物流计量无法验证设备交付。");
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
    auto result=materialize(ir,hw,placement,invokePhysical(ir,hw,placement,true));
    screen(result,progress);
    // The author belongs to the document. The assessment always identifies
    // the running verifier. Neither is part of the physical signature.
    if(design.contains("compiler")){
        const auto& author=design.at("compiler");
        keys(author,{"version","release","build","commit"},"设计构建信息");
        for(auto key:{"version","release","build","commit"})
            ensure(author.at(key).is_string()&&author.at(key).get_ref<const string&>().size()<=80,"设计构建信息无效");
        result.design["compiler"]=author;
        result.summary["compiler"]=author;
    }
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
    auto search=invokePhysical(ir,profile,config,false,&progress);
    double nativeMs=elapsed(start);
    auto& frontier=search.at("frontier");
    if(frontier.empty()){
        map<string,int> failures;
        map<string,int> affected;
        map<string,map<string,int>> byReason;
        J lane,exit,closest;
        int reversed=0,routed=0;
        for(auto& e:search.at("trace")){
            if(e.value("reason","")=="machine footprint")throw Issue("AREA_LIMIT","仅生产机器的占地已超过面积上限",
                {{"machine_area",e.at("machine_area")},{"limit",e.at("limit")}});
            if(e.contains("error"))++failures[str(e.at("error"))];
            if(e.at("phase")=="incomplete"&&e.value("feasible_seen",0)>0&&
               (closest.is_null()||e.at("feasible_seen")>closest.at("feasible_seen")))closest=e;
            if(e.contains("exit_conflict")&&(exit.is_null()||(!exit.at("queued").get<bool>()&&
               e.at("exit_conflict").at("queued").get<bool>()))){
                exit=e.at("exit_conflict");
                for(auto k:{"island","generation","version"})exit[k]=e.at(k);
                for(auto k:{"equipment","line_counts"})if(e.contains(k))exit[k]=e.at(k);
            }
            if(e.contains("repair_of")){
                ++reversed;
                if(!exit.is_null()&&exit.at("version")==e.at("repair_of")&&exit.at("island")==e.at("island")&&
                   exit.at("generation")==e.at("generation")&&exit.value("equipment",J{})==e.value("equipment",J{})&&
                   exit.value("line_counts",J{})==e.value("line_counts",J{}))
                    exit["outcome"]=e.value("error",e.value("phase",""));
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
        J shortage;
        for(auto& e:search.at("trace"))if(e.contains("required_rate")&&e.value("error","").starts_with("fresh science")&&
           (shortage.is_null()||e.at("required_rate")<shortage.at("required_rate")))shortage=e;
        if(!shortage.is_null())throw Issue("FRESH_SCIENCE_CAPACITY",format(
            "保持研究目标需 {} 至少 {:.6g} 件/秒，{}仅 {:.6g} 件/秒。",str(shortage.at("net")),
            shortage.at("required_rate").get<double>(),shortage.at("error")=="fresh science input limit"?"指定上限":
            shortage.at("error")=="fresh science production deficit"?"已分配的厂内供给":"当前物流能力",
            shortage.at("available_rate").get<double>()),shortage);
        auto most=max_element(failures.begin(),failures.end(),[](auto& a,auto& b){return a.second<b.second;});
        string cause=most==failures.end()?"":most->first;
        string location;
        if(auto it=byReason.find(cause);it!=byReason.end()){
            location=ranges::max_element(it->second,{},[](auto& v){return v.second;})->first;
            for(auto& row:ir.at("modules"))if(str(row.at("id"))==location){
                location=str(row.at("recipe"));break;
            }
        }
        J details={{"failures",failures},{"affected",affected},{"by_reason",byReason},{"search",config}};
        for(auto k:{"attempts","feasible_seen","unique_layouts","equipment_limited"})details[k]=search.at(k);
        string remaining=search.at("equipment_limited").get<bool>()?"搜索预算内还有未试排的设备或机数组合。":"";
        if(!closest.is_null()){
            details["closest_branch"]=closest;
            throw Issue("INSUFFICIENT_SAMPLES",format(
                "已找到可行布局。单个搜索分支最多有 {} 次通过静态复核，其中 {} 个布局不同，未达到所需的 {} 次。",
                closest.at("feasible_seen").get<int>(),closest.at("unique_layouts").get<int>(),config.at("samples").get<int>())+remaining,
                move(details));
        }
        if(!lane.is_null()){
            details.update(lane);
            throw Issue("CATALYST_LANE_CAPACITY",format("已试排的方案中，催化剂 {} 回流需要 {:.9g} 件/秒，超过所选传送带的单侧容量 {:.9g} 件/秒。",
                str(lane.at("material")),lane.at("required_rate").get<double>(),lane.at("available_rate").get<double>())+remaining,
                move(details));
        }
        if(cause=="storage bank capacity")cause="按当前箱容量和堆叠上限，缓冲区无法容纳所需库存";
        if(cause=="occupied exit")cause="预留的传送带出口被占用";
        if(cause=="machine spoil outlet"||cause=="transport spoil outlet")cause="缺少可达厂区边界的过期产物清理路径";
        if(cause=="spoils before research"||cause=="spoils in transit")cause="在到达用料工位前已过期";
        if(cause=="spoils during craft")cause="产物在加工结束前已过期";
        if(cause=="fresh science production deficit")cause="厂内科技包有效供给不足，无法按原规划维持研究目标";
        if(cause=="unresolved freshness cycle")cause="无法从已知原料和刷新规则确定回流物料的新鲜度";
        if(cause=="face capacity")cause="机器周围没有足够的机械臂安装位置来满足取放需求";
        if(cause=="shared feed requires signals")cause="无信号模式下未找到可以消除抢料的物理分配";
        if(cause=="input limit")cause="所试设备组合的原料用量超过指定上限";
        if(cause=="no feasible terminal pair")cause="同一条混合带无法在这排机器上同时供应两种原料";
        if(cause=="no capacity-feasible supply order")cause="未找到同时满足供料顺序与各段运力的排布";
        if(cause=="shared inlet capacity")cause="当前进料带无法同时承载厂外供给与厂内补料";
        if(cause=="through belt capacity")cause="本厂补料后没有留下足够的贯通运力";
        if(cause=="inventory belt capacity")cause="库存回路的总流量超过所选带组的可用容量";
        if(cause=="deposit lane capacity")cause="回路机械臂向同一侧放料过多，无法在该侧完成输送";
        if(cause=="inserter capacity")cause="当前排布下机械臂的取放速率不足";
        if(cause=="reserve signal reach")cause="库存控制信号超出了电路线的连接距离";
        if(cause=="missing pickup control")cause="分料需要判断运算器，请重新导出含该设备和电路距离的快照";
        if(cause=="missing circuit reach")cause="设备快照缺少电路连接距离";
        if(cause=="pickup signal out of reach")cause="共用传送带的分料信号超出接线距离";
        if(cause=="no powered pickup counter site")cause="没有足够的供电空位放置分料运算器";
        if(cause=="no shared belt measurement span")cause="共用传送带缺少能分别读取进料和末端库存的带段";
        if(cause=="pickup also serves another material")cause="分料机械臂还需为另一种物料取货";
        if(cause=="unrepresentable pickup share")cause="分料比例超出电路的整数范围";
        if(cause=="pipe access")cause="管道无法连接所有流体接口";
        if(cause=="no filtered inserter")cause="分拣需要支持筛选且臂长合适的机械臂";
        if(cause=="insufficient surplus space")cause="指定角落没有足够的空间放置副产物出口";
        if(cause=="beacon coverage")cause="无法在保留取放口和物流通道的同时满足每台机器的插件塔数量";
        if(cause=="beacon interference")cause="相邻机列或拼接副本的插件塔会额外影响机器";
        if(cause=="body area")cause="工厂主体超过面积上限";
        if(!location.empty())cause+="（"+location+"）";
        if(!exit.is_null()){
            if(!exit.contains("outcome"))exit["outcome"]=exit.at("queued").get<bool>()?"not tried":"not queued";
            details["exit_conflict"]=move(exit);
            details["reversal_attempts"]=reversed;
            details["routing_attempts"]=routed;
        }
        throw Issue("NO_LAYOUT","本次预算内没有完整可行的布局"+(cause.empty()?string{}:"。常见原因是"+cause)+"。"+remaining,move(details));
    }
    for(size_t i=1;i<frontier.size();++i)ensure(frontier.at(i-1).at("body_area")<frontier.at(i).at("body_area")&&
        frontier.at(i-1).at("variable_us")>frontier.at(i).at("variable_us"),"主体面积与采集工时前沿无效");
    auto phase=Clock::now();
    J attempts=J::array(),points=J::array();
    for(auto& row:frontier){
        points.push_back({{"width",row.at("width")},{"height",row.at("height")},
                          {"area",row.at("area")},{"bill",row.at("bill")},
                          {"variable_us",row.at("variable_us")},{"towers",row.value("tower_count",0)},
                          {"body_area",row.at("body_area")},{"body_span",row.at("body_span")}});
        if(row.contains("machine_count"))points.back()["machines"]=row.at("machine_count");
    }
    progress.stage("整厂静态复核");
    auto rebuild=[&](const J& row){
        const auto& placement=row.at("placement");
        auto replay=invokePhysical(ir,profile,placement,true);
        for(auto k:{"area","bill","variable_us","unpriced_key","width","height","body_area","body_span","body_origin","occupied","material_span"})
            ensure(replay.at("metrics").at(k)==row.at(k),"重放与入选方案不一致");
        if(row.contains("layout"))ensure(row.at("layout")==replay.at("layout"),"重放实体或物流分配不符");
        auto candidate=materialize(ir,profile,placement,replay);
        screen(candidate,progress);
        return candidate;
    };
    // Rejected layouts must not define an unattainable ideal for the next
    // FB attempt. The physical search selects the admissible class once.
    vector<const J*> candidates;
    for(auto& row:search.at("archive"))if(row.value("eligible",false))candidates.push_back(&row);
    auto effort=[](const J& row)->economy::Effort{return {row.at("variable_us"),str(row.at("unpriced_key"))};};
    Result result;
    auto deadline=Clock::time_point::max();
    set<string> seen;
    ensure(!candidates.empty(),"候选集与前沿不一致");
    while(!candidates.empty()){
        vector<economy::Candidate> options;
        for(auto row:candidates)options.push_back({row->at("body_area"),effort(*row),
                                                   row->at("area"),row->value("tower_count",0),row->value("machine_count",0)});
        auto choice=economy::select(options);
        size_t chosen=choice.winner;
        const auto& winner=*candidates[chosen];
        auto match=ranges::find_if(frontier,[&](auto& row){return row.at("placement")==winner.at("placement");});
        ensure(!seen.empty()||match!=frontier.end(),"综合推荐未进入可行前沿");
        auto next=rebuild(match==frontier.end()?winner:*match);
        if(seen.empty()&&next.summary.contains("simulation")&&config.at("feedback")==true){
            progress.stage("比较候选布局的启动和库存风险");
            J screened=J::array();
            auto record=[&](const Result& entry){
                auto& q=entry.summary.at("simulation");
                J evidence={{"sig",entry.summary.at("sig")},{"body_area",entry.metrics.at("body_area")}};
                for(auto key:{"trials","steady","truncated","blocked","shortage","spoiled","pending"})evidence[key]=q.at(key);
                screened.push_back(move(evidence));
            };
            record(next);
            // These are existing closed layouts, not additional search
            // passes. Compare the nearest economic alternatives first.
            vector<size_t> others;
            for(size_t i=0;i<candidates.size();++i)if(i!=chosen)others.push_back(i);
            ranges::stable_sort(others,{},[&](size_t i){
                auto& q=options[i];return choice.balance.rank(q.body,q.effort);
            });
            for(auto i:others){
                if(screened.size()>=3)break;
                auto& current=next.summary.at("simulation");
                bool restarted=!current.contains("restart")||current.at("restart").value("restarted",false);
                if(current.at("truncated")==true||
                   (restarted&&current.at("steady")==current.at("trials")&&current.at("shortage")==0&&
                    current.at("blocked")==0&&current.at("spoiled")==0))break;
                auto test=rebuild(*candidates[i]);
                record(test);
                if(safer(test.summary.at("simulation"),current)){
                    next=move(test);chosen=i;
                }
            }
            next.summary["runtime_selection"]={{"compared",move(screened)},{"changed",chosen!=choice.winner}};
        }
        auto& selected=*candidates[chosen];
        candidates.erase(candidates.begin()+chosen);
        if(!seen.insert(str(next.summary.at("sig"))).second)continue;
        result=move(next);
        result.summary["selection"]=choice.balance.report(selected.at("body_area"),effort(selected));
        if(mode=="static")break;
        if(deadline==Clock::time_point::max())deadline=Clock::now()+external.timeout;
        measure(result,external,progress,deadline);
        attempts.push_back(result.report.at("attempts").back());
        if(result.report.at("passed")==true)break;
    }
    if(mode!="static")result.report["attempts"]=move(attempts);
    result.design["compiler"]=result.summary.at("compiler");
    result.report["elapsed_ms"]=elapsed(phase);
    result.frontier=move(points);
    result.profile=search.at("profile");
    result.profile.update(J{{"native_ms",nativeMs},{"total_ms",elapsed(start)},{"valid",search.at("valid")},
                            {"partitions",search.at("partitions")},{"structures",search.at("structures")},
                            {"config",config},{"shape",search.at("shape")}});
    result.summary["shape"]=search.at("shape");
    result.summary["frontier"]=result.frontier;
    for(auto key:{"total_ms","valid","partitions","structures","attempts","feasible_seen","unique_layouts",
                  "paired_attempts","paired_valid","local_variants","branches","equipment_limited","allocation","config"})
        result.summary["profile"][key]=result.profile.at(key);
    result.summary["profile"]["limit"]=ir.at("limit");
    return result;
}
}
