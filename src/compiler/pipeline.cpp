#include <fcc/language.hpp>
#include <fcc/cancellation.hpp>
#include <fcc/compiler.hpp>
#include <fcc/bench.hpp>
#include <fcc/economy.hpp>
#include "emit/blueprint.hpp"
#include "assessment/events.hpp"
#include "assessment/timing.hpp"
#include "assessment/delivery_order.hpp"
#include "physical.hpp"
#include <format>

namespace fcc {
namespace {
void screen(Result& r,const Progress& progress){
    auto& ir=r.layout.at("ir");
    if(!assessment::needsSimulation(ir,r.layout))return;
    auto routes=assessment::measuredRoutes(ir,r.layout);
    r.summary["simulation"]=assessment::simulate(ir,r.layout,routes,progress.stop);
}
// Forecasts only schedule comparisons. Neither a forecast nor static
// Pareto dominance proves that another layout delivers at least as well.
// Timing is a preference only; it never invalidates an admissible layout.
template<class Rebuild>
void compareDelivery(Result& next,size_t& chosen,const vector<const J*>& rows,const vector<size_t>& admissible,
                     const vector<economy::Candidate>& options,const economy::Balance& balance,
                     const assessment::timing::EventBudget& budget,Rebuild rebuild){
    if(!next.summary.contains("delivery_timing")||next.summary.at("delivery_timing").at("truncated")==true)return;
    const auto& initial=options[chosen];
    using assessment::timing::forecastOrder;
    auto cost=[&](size_t i){return balance.deliveryBase(options[i],initial);};
    vector<size_t> shortlist{chosen};
    for(auto i:admissible)if(i!=chosen)shortlist.push_back(i);
    stable_sort(shortlist.begin()+1,shortlist.end(),[&](size_t a,size_t b){
        return pair{cost(a),forecastOrder(*rows[a])}<pair{cost(b),forecastOrder(*rows[b])};
    });
    struct Observation {
        size_t id;
        assessment::timing::DeliveryScore delivery;
        Result sample;
    };
    vector<Observation> examined;
    double fastest=numeric_limits<double>::infinity();
    const auto& observation=next.summary.at("delivery_timing");
    // Stress and recovery are hypothetical. A change to the economic
    // recommendation must preserve its worst output under actual demand.
    const double nominal=observation.at("nominal").at("minimum_fulfillment");
    const auto& full=observation.at("nominal");
    string repeatedShortage;
    if(full.contains("adjacent")&&full.at("adjacent").at("status")=="below_both")
        repeatedShortage=full.at("adjacent").value("split_wait_material",full.value("limiting_input",string{}));
    const double horizon=observation.at("warmup_seconds").get<double>()+observation.at("window_seconds").get<double>();
    optional<economy::Rank> upper;
    size_t bounded=0,deferred=0,duplicates=0,truncated=0;
    J nominalCuts=J::array();
    // Entity/wire signatures do not include assigned loads. Only identical
    // decisions can skip replay. Observations checks the full timing model.
    set<string> placements;
    assessment::timing::DeliveryOrder order(rows,shortlist);
    while(auto scheduled=order.next(budget.next()!=0)){
        auto id=*scheduled;
        if(upper&&cost(id)>*upper){++bounded;continue;}
        if(!placements.insert(rows[id]->at("placement").dump()).second){++duplicates;continue;}
        if(id!=chosen&&!budget.next()){++deferred;continue;}
        Result candidate;
        if(id!=chosen)candidate=rebuild(*rows[id],upper?get<0>(*upper):1.);
        auto& summary=id==chosen?next.summary:candidate.summary;
        if(!summary.contains("delivery_timing"))continue;
        auto& t=summary.at("delivery_timing");
        if(t.at("truncated")==true){++truncated;continue;}
        if(upper&&t.contains("nominal_loss_bound")){
            nominalCuts.push_back({{"area",options[id].body},{"lower",t.at("nominal_loss_bound")},
                                   {"upper",get<0>(*upper)},{"events",t.at("events")}});
            continue;
        }
        double first=0,end=t.at("warmup_seconds").get<double>()+t.at("window_seconds").get<double>();
        for(auto& [_,d]:t.at("nominal").at("deliveries").items())first=max(first,d.value("first_seconds",end));
        fastest=min(fastest,first);
        examined.push_back({id,{cost(id),first,t.at("nominal").at("minimum_fulfillment"),
                             t.at("limited").at("minimum_fulfillment"),t.at("recovery").back().at("minimum_fulfillment")},
                             move(candidate)});
        // An ineligible challenger cannot establish a bound for later ones.
        auto& delivery=examined.back().delivery;
        order.record(id,delivery.recoveryBinds(),repeatedShortage,
                     full.contains("adjacent")&&full.at("adjacent").contains("split_wait_material"));
        if(delivery.full<nominal)continue;
        auto limit=delivery.rank(0.,horizon);
        if(!upper||limit<*upper)upper=limit;
    }
    if(!upper)return;
    // Same minimax regret as the economic choice. A slowest delivery
    // is measured against its own order, never compensated by extra output
    // elsewhere. Recovery is measured against the original order too.
    // A startup delay of dt with order rate q represents q*dt units
    // missed out of q*horizon. Dividing by the fastest arrival instead
    // can make a short delay cost more than losing the entire order.
    // Reapply the final upper bound to earlier observations as well.
    // A layout pruned for cost or nominal loss could never set this clock.
    auto contends=[&](const Observation& row){return row.delivery.contends(nominal,*upper);};
    double reference=numeric_limits<double>::infinity();
    for(auto& row:examined)if(contends(row))reference=min(reference,row.delivery.first);
    auto rank=[&](const Observation& row){return row.delivery.rank(reference,horizon);};
    auto best=ranges::min_element(examined,{},[&](const Observation& row){
        return pair{!contends(row),rank(row)};
    });
    J report={{"changed",best->id!=chosen},{"bounded",bounded},{"deferred",deferred},{"duplicates",duplicates},
              {"fastest_observed_seconds",fastest},{"startup_reference_seconds",reference},{"baseline_nominal",nominal},
              {"nominal_cuts",move(nominalCuts)},{"truncated",truncated},{"event_budget",budget.limit},{"events",budget.used}};
    if(!balance.priced())report["baseline_placements"]=initial.installations();
    for(auto& row:examined){
        auto& summary=row.id==chosen?next.summary:row.sample.summary;
        auto& topo=rows[row.id]->at("topology");
        auto& d=row.delivery;
        report["compared"].push_back({{"sig",summary.at("sig")},{"area",options[row.id].body},
            {"takeoffs",topo.at("takeoffs")},{"internal_belts",topo.at("internal_belts")},
            {"max_join_wait_seconds",topo.contains("timing")?topo.at("timing").at("max_join_wait_seconds"):J(nullptr)},
            {"from_feedback",rows[row.id]->contains("runtime_of")},
            {"recovery_probe",order.recoveryProbe(row.id)},
            {"last_first_seconds",d.first},{"nominal",d.full},{"preserves_nominal",d.full>=nominal},
            {"competitive",contends(row)},{"limited",d.limited},
            {"recovered",d.recovery},{"max_loss",get<0>(rank(row))}});
        if(auto key=order.outputProbe(row.id);!key.empty())report["compared"].back()["shared_output_probe"]=key;
        if(!balance.priced())report["compared"].back()["placements"]=options[row.id].installations();
    }
    if(best->id!=chosen){next=move(best->sample);chosen=best->id;}
    next.summary["delivery_selection"]=move(report);
}
}
J invokePhysical(const J& ir,const J& devices,const J& opt,bool placement,const Progress* progress,
                 assessment::timing::Observations* observations,const J* signedPlacement){
    if(progress)checkStop(progress->stop);
    J request={{"production",ir},{"hardware",devices},{"locale",tr("zh","en")}};
    if(placement){
        request["placement"]=opt;
        // New decisions include the bound transport graph. Verify exactly
        // the fields signed by the author of an existing synthesis document.
        request["record_transport"]=!signedPlacement||signedPlacement->contains("transport");
        if(signedPlacement&&signedPlacement->contains("transport"))
            request["transport"]=signedPlacement->at("transport");
    }
    else{request["config"]=opt;request["profile"]=true;}
    auto result=J::parse(runPhysical(request.dump(),progress,observations));
    if(progress)checkStop(progress->stop);
    return result;
}
namespace {
void measuredInputs(J& summary,const J& windows){
    if(windows.empty())return;
    map<pair<string,string>,vector<double>> groups;
    for(auto& port:summary.at("ports")){
        if(port.at("role")!="input"||port.value("material_type","item")!="item"||port.contains("continuation"))continue;
        const auto id=str(port.at("entity_id"));
        double items=0,seconds=0;
        for(auto& w:windows){
            if(!w.contains("inlets")||!w.at("inlets").contains(id)){seconds=0;break;}
            double q=w.at("inlets").at(id),t=w.at("seconds");
            ensure(isfinite(q)&&q>=0&&isfinite(t)&&t>0,fcc::tr("FB 入口计量无效 ","Invalid FactoryBench inlet measurement: ")+id);
            items+=q*t;seconds+=t;
        }
        if(seconds==0)continue;
        port["measured_rate"]=items/seconds;
        groups[{port.value("net",str(port.at("item"))),str(port.at("edge"))}].push_back(items/seconds);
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
    for(auto& port:r.layout.at("ports"))if(port.value("unrated",false))
        throw Issue(Outcome::Unsupported,"BENCH_PUMP",fcc::tr("运行验收缺少供液泵的实测流量","Missing measured pump speed for runtime verification"));
    for(auto& port:r.layout.at("ports"))if(port.value("material_type","item")=="item"&&!port.contains("loader"))
        throw Issue(Outcome::Unsupported,"BENCH_LOADER",
            fcc::tr("当前评测环境没有满足该带速的装卸机，无法进行运行验收。物料 ",
                    "The test environment lacks a matching loader for runtime verification of ")+str(port.at("item")));
    auto observation=fb.run(r,progress,deadline);
    auto& attempt=r.report.at("attempts").back();
    const string mode=r.layout.at("startup").empty()?"warm":"cold";
    ensure(observation.at("sig")==attempt.at("sig")&&observation.at(mode).at("mode")==mode,fcc::tr("FB 验收对象或启动方式不符","FactoryBench test target or startup mode mismatch"));
    attempt[mode]=observation.at(mode);
    auditRates(r.layout.at("ir"),attempt.at(mode));
    if(attempt.at(mode).contains("windows"))measuredInputs(r.summary,attempt.at(mode).at("windows"));
    if(observation.contains("control"))attempt["control"]=observation.at("control");
    bool passed=attempt.at(mode).at("passed")==true&&(!attempt.contains("control")||attempt.at("control").at("passed")==true);
    r.report["passed"]=passed;r.report["mode"]=mode;
    if(!passed)r.report["accepted"]=nullptr;
}
void validateMode(const J& ir,const string& mode,const Evaluation& fb){
    ensure(mode=="static"||mode=="warm"||mode=="cold",fcc::tr("不支持的验收方式","Unsupported acceptance method"));
    if(mode!="static"){
        ensure((mode=="cold")==ir.contains("startup"),fcc::tr("初始投料必须使用冷启动，其余计划使用热启动","Use a cold start for an initial charge and a warm start for all other plans"));
        ensure(ir.at("delivery")=="belt",fcc::tr("入箱交付仅支持静态复核","Chest delivery only supports static verification"));
        ensure(!ir.contains("objectives"),fcc::tr("设备直接交付按实装产能静态复核。FB 物流计量无法验证设备交付。","Direct machine delivery is verified statically against installed capacity. FactoryBench cannot measure this delivery type."));
        ensure(fb.available(),fcc::tr("未连接独立 FactoryBench 环境","No isolated FactoryBench environment connected"));
    }
}
}
Plan Compiler::prepare(const J& snapshot)const{
    const bool report=snapshot.is_object()&&snapshot.value("schema","")=="factorycc.diagnostic.v1";
    if(report)ensure(snapshot.contains("snapshot")&&(snapshot.at("snapshot").contains("evaluated")||
                      snapshot.at("snapshot").value("schema","")=="factorycc.production.v1"),fcc::tr("这份诊断报告不含可重放的生产计划。请查看错误阶段和原因。","This diagnostic report has no production plan to replay. See the failed stage and reason."));
    auto ir=lower(report?snapshot.at("snapshot"):snapshot);
    // A multiplier refers to the unmodified prototype. Never multiply
    // a large stack already supplied by a mod a second time.
    auto& reference=(ir.at("mods").contains("space-age")?catalog.expansion:catalog.base).at("item_stack_sizes");
    for(auto& [key,n]:ir.at("nets").items())if(n.contains("stack_size")){
        string name=n.value("prototype",key);
        n["stack_base"]=reference.contains(name)?reference.at(name):n.at("stack_size");
    }
    resolveQualities(ir);
    validate(ir);
    if(report&&snapshot.contains("settings"))ir=fcc::apply(ir,snapshot.at("settings"));
    J form=prepareForm(ir,catalog);
    return {move(ir),move(form)};
}
Result Compiler::verify(const J& design,const string& mode,const Progress& progress)const{
    checkStop(progress.stop);
    const auto& ir=design.at("production");
    const auto& decision=design.at("placement");
    ensure(design.at("schema")=="factorycc.synthesis.v1"&&design.at("verification").at("design")==digest(J::array({ir,decision})),
           fcc::tr("生产合同或物理决策与签名不一致","The production contract or physical decisions do not match the signature"));
    validate(ir);validateMode(ir,mode,external);
    auto start=Clock::now();
    progress.stage(fcc::tr("重放物理决策","Replaying physical decisions"));
    auto hw=catalog.resolve(ir,catalog.describe(ir).at("options"));
    const J& placement=decision.at("physical");
    auto result=materialize(ir,hw,placement,invokePhysical(ir,hw,placement,true,&progress,nullptr,&decision));
    screen(result,progress);
    // The author belongs to the document. The assessment always identifies
    // the running verifier. Neither is part of the physical signature.
    if(design.contains("compiler")){
        const auto& author=design.at("compiler");
        keys(author,{"version","release","build","commit"},fcc::tr("设计构建信息","Design build information"));
        for(auto key:{"version","release","build","commit"})
            ensure(author.at(key).is_string()&&author.at(key).get_ref<const string&>().size()<=80,fcc::tr("设计构建信息无效","Invalid design build information"));
        result.design["compiler"]=author;
        result.summary["compiler"]=author;
    }
    ensure(result.design==design,fcc::tr("独立重放的设计与原结果不一致","Independent replay differs from the original design"));
    if(mode!="static")measure(result,external,progress,Clock::now()+external.timeout);
    result.report["elapsed_ms"]=elapsed(start);
    return result;
}
Result Compiler::compile(const Plan& plan,const J& settings,const string& mode,const Progress& progress)const{
    checkStop(progress.stop);
    J ir=fcc::apply(plan.source,settings);
    validateMode(ir,mode,external);
    auto profile=ir.at("planet")==plan.source.at("planet")
        ?catalog.resolve(ir,plan.form.at("options"))
        :catalog.resolve(ir,catalog.describe(ir).at("options"));
    auto config=searchSettings(ir);
    if(mode!="static")config["external_review"]=true;
    progress.stage(fcc::tr("联合布局、布线与供电","Optimizing layout, routing and power"));
    auto start=Clock::now();
    auto search=invokePhysical(ir,profile,config,false,&progress);
    double nativeMs=elapsed(start);
    auto& frontier=search.at("frontier");
    if(frontier.empty()){
        map<string,int> failures;
        map<string,int> affected;
        map<string,map<string,int>> byReason;
        J lane,exit,closest;
        J mappings=J::object();
        int reversed=0,routed=0;
        for(auto& e:search.at("trace")){
            if(e.at("phase")=="unsupported"){
                auto id=str(e.at("module"));
                if(e.contains("net"))throw Issue(Outcome::Unsupported,"FLUID_PORT",
                    fcc::localizedFormat("工序 {} 的流体 {} 缺少可映射的接口。","No supported port for fluid {1} in step {0}.",id,str(e.at("net"))),e);
                throw Issue(Outcome::Unsupported,"SOLID_PORTS",
                    fcc::tr("当前无法布置这组物料进出口，工序 ","Unsupported combination of item ports in step ")+id,e);
            }
            if(e.at("phase")=="infeasible"&&e.value("reason","")=="quota control"){
                auto d=e.at("capacity");
                d["attempts"]=search.at("attempts");
                auto reason=!d.at("completion").get<bool>()?
                    fcc::tr("未采集到完工信号","No measured completion signal"):
                    d.at("constant_wire")==0?
                    fcc::tr("缺少可接线的标准常量运算器","No usable standard constant combinator with a circuit connection"):
                    d.at("wire")==0?
                    fcc::tr("缺少可接线的机器或运算器","No circuit connection on the machine or required combinator"):
                    fcc::localizedFormat("接线距离 {:.5g} 格，至少需要 {:.5g} 格","Wire reach {:.5g} tiles, at least {:.5g} required",
                        d.at("wire").get<double>(),d.at("minimum_wire").get<double>());
                throw Issue(Outcome::Infeasible,"QUOTA_CONTROL",fcc::localizedFormat(
                    "工序 {} 的 {} 无法按配额限产。{}","Step {} cannot regulate {} by quota. {}",
                    str(d.at("module")),str(d.at("machine")),reason),d);
            }
            if(e.at("phase")=="infeasible"&&e.value("reason","")=="transfer capacity"){
                auto d=e.at("capacity");
                d["attempts"]=search.at("attempts");
                string message=fcc::localizedFormat(
                    "{} 的 {} 台 {} 共需进料 {:.6g} 件/秒、出料 {:.6g} 件/秒。按所选机械臂的取放上限，至少需要 {:.0f} 个周边位置，实际只有 {} 个。",
                    "{} across {} × {} needs {:.6g}/s in and {:.6g}/s out. The selected inserters require at least {:.0f} perimeter positions, but only {} are available.",
                    str(d.at("recipe")),d.at("count").get<int>(),str(d.at("machine")),
                    d.at("input_rate").get<double>(),d.at("output_rate").get<double>(),
                    d.at("required_positions").get<double>(),d.at("available_positions").get<int>());
                if(d.at("input_only")==true)message+=fcc::tr("仅进料就超出了周边取放能力，自动出料无法消除这个缺口。"," Input alone exceeds the available positions even with automatic discharge.");
                else if(d.at("automatic_discharge")==true)message+=fcc::tr("自动出料箱的取出能力也不足。"," The automatic discharge bin also lacks pickup capacity.");
                throw Issue(Outcome::Infeasible,"TRANSFER_CAPACITY",move(message),move(d));
            }
            if(e.value("reason","")=="machine footprint")throw Issue(Outcome::Infeasible,"AREA_LIMIT",fcc::tr("仅生产机器的占地已超过面积上限","Production machines alone exceed the area limit"),
                {{"machine_area",e.at("machine_area")},{"limit",e.at("limit")}});
            if(e.contains("error"))++failures[str(e.at("error"))];
            if(e.contains("row")&&e.value("stage","")=="mapping"){
                auto row=e.at("row");
                auto& module=mappings[str(row.at("module"))];
                row.erase("module");
                row["error"]=e.at("error");
                row["constraint"]=e.value("constraint","other");
                row["request"]=e.at("request");
                if(!e.value("net","").empty())row["net"]=e.at("net");
                // One example per distinct failure and local decision.
                auto key=J::array({row.at("error"),row.value("faces",""),row.value("transfer",""),
                                  row.value("sockets",J{})}).dump();
                if(!module.contains(key))module[key]=move(row);
            }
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
        if(!shortage.is_null())throw Issue(Outcome::SearchExhausted,"FRESH_SCIENCE_CAPACITY",fcc::localizedFormat(
            "保持研究目标需 {} 至少 {:.6g} 件/秒，{}仅 {:.6g} 件/秒。","To maintain the research target, {} must reach {:.6g}/s. The {} is only {:.6g}/s.",str(shortage.at("net")),
            shortage.at("required_rate").get<double>(),shortage.at("error")=="fresh science input limit"?fcc::tr("指定上限","specified limit"):
            shortage.at("error")=="fresh science production deficit"?fcc::tr("已分配的厂内供给","allocated internal supply"):fcc::tr("当前物流能力","current transport capacity"),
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
        for(auto& [id,choices]:mappings.items())for(auto& row:choices)
            details["mapping_failures"][id].push_back(move(row));
        for(auto key:{"rejected_mappings","skipped_mappings","diagnostics","routes","route_expansions","route_splits",
                      "route_hits","route_lookups","route_cut_checks","route_cut_expansions","detail_us","allocation"})
            if(search.at("profile").contains(key))details[key]=search.at("profile").at(key);
        for(auto k:{"attempts","feasible_seen","unique_layouts","equipment_limited"})details[k]=search.at(k);
        string remaining=search.at("equipment_limited").get<bool>()?fcc::tr("搜索预算内还有未试排的设备或机数组合。","Some equipment or machine counts were not tried within the search budget."):"";
        if(!closest.is_null()){
            details["closest_branch"]=closest;
            throw Issue(Outcome::SearchExhausted,"INSUFFICIENT_SAMPLES",fcc::localizedFormat(
                "已找到可行布局。单个搜索分支最多有 {} 次通过静态复核，其中 {} 个布局不同，未达到所需的 {} 次。","Feasible layout found. The best branch passed static verification {} times with {} distinct layouts, below the required {} passes.",
                closest.at("feasible_seen").get<int>(),closest.at("unique_layouts").get<int>(),config.at("samples").get<int>())+remaining,
                move(details));
        }
        if(!lane.is_null()){
            details.update(lane);
            throw Issue(Outcome::SearchExhausted,"CATALYST_LANE_CAPACITY",fcc::localizedFormat("已试排的方案中，催化剂 {} 回流需要 {:.9g} 件/秒，超过所选传送带的单侧容量 {:.9g} 件/秒。","In the layouts tried, returning catalyst {} requires {:.9g}/s. One lane of the selected belt can carry {:.9g}/s.",
                str(lane.at("material")),lane.at("required_rate").get<double>(),lane.at("available_rate").get<double>())+remaining,
                move(details));
        }
        if(cause=="storage bank capacity")cause=fcc::tr("按当前箱容量和堆叠上限，缓冲区无法容纳所需库存","The chosen chests and stack limits cannot hold the required inventory");
        if(cause=="occupied exit")cause=fcc::tr("预留的传送带出口被占用","A reserved belt outlet is occupied");
        if(cause=="routing work limit")cause=fcc::tr("寻路工作量已达到预算，仍有候选未搜完","The routing work budget was reached with candidates still unexplored");
        if(cause=="routing access")cause=fcc::tr("试排时未找到接入物流端点的通道","Routing did not reach a transport endpoint in the layouts tried");
        if(cause=="routing congestion")cause=fcc::tr("物流通道相互阻挡","Transport routes block each other");
        if(cause=="insufficient boundary space")cause=fcc::tr("指定厂界放不下所有独立进出口","The selected edge has too little space for the separate inlets and outlets");
        if(cause=="machine spoil outlet"||cause=="transport spoil outlet")cause=fcc::tr("缺少可达厂区边界的过期产物清理路径","No route to the factory boundary for expired products");
        if(cause=="spoils before research"||cause=="spoils in transit")cause=fcc::tr("在到达用料工位前已过期","Material expires before reaching the consumer");
        if(cause=="spoils during craft")cause=fcc::tr("产物在加工结束前已过期","Product expires before crafting finishes");
        if(cause=="fresh science production deficit")cause=fcc::tr("厂内科技包有效供给不足，无法按原规划维持研究目标","Internal science supply cannot sustain the planned research target");
        if(cause=="unresolved freshness cycle")cause=fcc::tr("无法从已知原料和刷新规则确定回流物料的新鲜度","Cannot determine freshness in the loop from the known inputs and reset rules");
        if(cause=="face capacity")cause=fcc::tr("机器周围没有足够的机械臂安装位置来满足取放需求","Insufficient space around machines for all required inserters");
        if(cause=="shared feed requires signals")cause=fcc::tr("无信号模式下未找到可以消除抢料的物理分配","No physical split could resolve competing demand with circuits disabled");
        if(cause=="input limit")cause=fcc::tr("所试设备组合的原料用量超过指定上限","Tested equipment combinations exceeded the specified input limit");
        if(cause=="no feasible terminal pair")cause=fcc::tr("同一条混合带无法在这排机器上同时供应两种原料","One mixed belt cannot supply both ingredients to this row");
        if(cause=="no capacity-feasible supply order")cause=fcc::tr("当前站点及取放方向下，没有满足各段运力的供料顺序","No order meets segment capacities for these stations and tap directions");
        if(cause=="supply order search limit")cause=fcc::tr("供料顺序尚未穷尽，已试顺序未满足各段运力","The tested supply orders exceeded segment capacity. Other orders remain unexplored.");
        if(cause=="supply boundary search limit")cause=fcc::tr("外送分组尚未穷尽，已试分组未满足流量平衡","The tested outlet groups did not balance the flow. Other groups remain unexplored.");
        if(cause=="shared inlet capacity")cause=fcc::tr("当前进料带无法同时承载厂外供给与厂内补料","The input belt cannot carry both external supply and internal replenishment");
        if(cause=="through belt capacity")cause=fcc::tr("本厂补料后没有留下足够的贯通运力","Insufficient through capacity after replenishing this factory");
        if(cause=="inventory belt capacity")cause=fcc::tr("库存回路的总流量超过所选带组的可用容量","Total loop flow exceeds the selected belt group's capacity");
        if(cause=="deposit lane capacity")cause=fcc::tr("回路机械臂向同一侧放料过多，无法在该侧完成输送","Loop inserters overload one lane of the belt");
        if(cause=="quality sorting unavailable")cause=fcc::tr("当前设备和物流条件无法为各品质分别布置出口","The selected equipment and logistics cannot provide separate quality outlets");
        if(cause=="mixed lane capacity")cause=fcc::tr("混合带的单侧带道运力不足","One lane of the mixed belt is overloaded");
        if(cause=="inserter capacity")cause=fcc::tr("当前排布下机械臂的取放速率不足","Inserter throughput is too low in this layout");
        if(cause=="heat coverage")cause=fcc::tr("热管无法从边界接到换热器或覆盖所有需防冻的设备","Heat pipes cannot reach all exchangers and freezable entities from the boundary");
        if(cause=="heat connection")cause=fcc::tr("存在未接到外部供热口的热管","Some heat pipes lack an external connection");
        if(cause=="heat capacity")cause=fcc::tr("热管额定功率或温度不足","Insufficient heat pipe rating or temperature");
        if(cause=="heat balance")cause=fcc::tr("换热器热功率与规划不符","Heat exchanger duty differs from the plan");
        if(cause=="reserve signal reach")cause=fcc::tr("库存控制信号超出了电路线的连接距离","Inventory control exceeds circuit wire reach");
        if(cause=="missing pickup control")cause=fcc::tr("分料需要判断运算器，请重新导出含该设备和电路距离的快照","Splitting requires a decider combinator. Export a new snapshot with this device and its wire reach");
        if(cause=="missing completion signal or circuit device")cause=fcc::tr("信号控制需要实测的完工信号、接线距离和匹配的运算器","Control requires a measured completion signal, wire reach and matching combinators");
        if(cause=="no powered clock site")cause=fcc::tr("接线范围内没有可供电的时钟控制器位置","No powered clock site is within circuit wire reach");
        if(cause=="no powered reserve gate site")cause=fcc::tr("接线范围内没有可供电的库存判断器位置","No powered reserve decider site is within circuit wire reach");
        if(cause=="missing reserve gate")cause=fcc::tr("合并库存条件需要可接线的判断运算器","Combining stock conditions requires a decider with measured circuit wire reach");
        if(cause=="ambiguous reserve signal")cause=fcc::tr("当前接线无法独立读取同名流体的库存","This wiring cannot distinguish separate tank readings for the same fluid");
        if(cause=="shared clock credit")cause=fcc::tr("当前接线无法隔离各台机器的完工额度","This wiring cannot isolate each machine's completion credit");
        if(cause=="unsupported delivery pulse rate")cause=fcc::tr("单台机器的目标完工脉冲频率超出时钟范围","The target completion pulse rate exceeds the machine clock range");
        if(cause=="delivery clock resolution")cause=fcc::tr("当前时钟精度无法表示目标完工频率","The target completion rate cannot be represented at the available clock resolution");
        if(cause=="missing circuit reach")cause=fcc::tr("设备快照缺少电路连接距离","Equipment snapshot lacks circuit wire reach");
        if(cause=="pickup signal out of reach")cause=fcc::tr("共用传送带的分料信号超出接线距离","Shared belt control exceeds wire reach");
        if(cause=="no powered pickup counter site")cause=fcc::tr("没有足够的供电空位放置分料运算器","Insufficient powered space for the distribution combinator");
        if(cause=="no shared belt measurement span")cause=fcc::tr("共用传送带缺少能分别读取进料和末端库存的带段","The shared belt lacks separate segments to read incoming and end inventory");
        if(cause=="pickup also serves another material")cause=fcc::tr("分料机械臂还需为另一种物料取货","The distribution inserter also needs to pick up another material");
        if(cause=="unrepresentable pickup share")cause=fcc::tr("分料比例超出电路的整数范围","The split ratio exceeds circuit integer limits");
        if(cause=="pipe access")cause=fcc::tr("管道无法连接所有流体接口","Pipes cannot connect all required fluid ports");
        if(cause=="no filtered inserter")cause=fcc::tr("分拣需要支持筛选且臂长合适的机械臂","Sorting needs an inserter with filters and suitable reach");
        if(cause=="insufficient surplus space")cause=fcc::tr("指定角落没有足够的空间放置副产物出口","Insufficient space for byproduct outlets in the selected corner");
        if(cause=="beacon coverage")cause=fcc::tr("无法在保留取放口和物流通道的同时满足每台机器的插件塔数量","Cannot fit the required beacons per machine while preserving inserter access and transport routes");
        if(cause=="beacon interference")cause=fcc::tr("相邻机列或拼接副本的插件塔会额外影响机器","Beacons on adjacent rows or repeated copies would affect extra machines");
        if(cause=="body area")cause=fcc::tr("工厂主体超过面积上限","The main factory exceeds the area limit");
        if(!location.empty())cause+=fcc::tr("（"," (")+location+fcc::tr("）",")");
        if(!exit.is_null()){
            if(!exit.contains("outcome"))exit["outcome"]=exit.at("queued").get<bool>()?"not tried":"not queued";
            details["exit_conflict"]=move(exit);
            details["reversal_attempts"]=reversed;
            details["routing_attempts"]=routed;
        }
        throw Issue(Outcome::SearchExhausted,"NO_LAYOUT",fcc::tr("预算内未找到完整布局","No complete layout found within budget")+(cause.empty()?string{}:fcc::tr("。最常见的阻碍是",". Most frequent obstacle: ")+cause)+fcc::tr("。",". ")+remaining,move(details));
    }
    auto phase=Clock::now();
    J attempts=J::array(),points=J::array();
    for(auto& row:frontier){
        points.push_back({{"width",row.at("width")},{"height",row.at("height")},
                          {"area",row.at("area")},{"bill",row.at("bill")},
                          {"variable_us",row.at("variable_us")},{"towers",row.value("tower_count",0)},
                          {"body_area",row.at("body_area")},{"body_span",row.at("body_span")},{"shape_loss",row.at("shape_loss")}});
        if(row.contains("machine_count"))points.back()["machines"]=row.at("machine_count");
        if(row.at("topology").contains("holding_items"))points.back()["holding_items"]=economy::holding(row);
        if(row.at("topology").contains("outage_fraction"))points.back()["exposure_fraction"]=economy::exposure(row);
    }
    if(progress.reviewing)progress.reviewing();
    progress.stage(fcc::tr("整厂静态复核","Verifying the whole factory"));
    assessment::timing::Observations contacts{progress.stop,{search.at("allocation").at("budget").get<size_t>(),standardSearchTrials}};
    auto rebuild=[&](const J& row,double upper=1.){
        const auto& placement=row.at("placement");
        contacts.upper=upper;
        auto replay=invokePhysical(ir,profile,placement,true,&progress,&contacts);
        for(auto k:{"area","bill","variable_us","unpriced_key","purchases","sizing","width","height","body_area","body_span","body_origin","occupied","material_span","topology"})
            ensure(replay.at("metrics").at(k)==row.at(k),fcc::tr("重放与入选方案不一致","Replay differs from the selected candidate"));
        if(row.contains("layout"))ensure(row.at("layout")==replay.at("layout"),fcc::tr("重放实体或物流分配不符","Replayed entities or material allocations differ"));
        return materialize(ir,profile,placement,replay);
    };
    // Rejected layouts must not define an unattainable ideal for the next
    // FB attempt. The physical search selects the admissible class once.
    vector<const J*> candidates;
    for(auto& row:search.at("archive"))if(row.value("eligible",false))candidates.push_back(&row);
    auto effort=[](const J& row)->economy::Effort{return {row.at("variable_us"),str(row.at("unpriced_key")),row.at("purchases")};};
    Result result;
    auto deadline=Clock::time_point::max();
    set<string> seen;
    ensure(!candidates.empty(),fcc::tr("候选集与前沿不一致","Candidate set does not match the Pareto frontier"));
    while(!candidates.empty()){
        checkStop(progress.stop);
        vector<economy::Candidate> options;
        for(auto row:candidates)options.push_back({row->at("body_area"),effort(*row),
            row->at("area"),row->value("tower_count",0),row->value("machine_count",0),row->at("shape_loss"),
            economy::routeOrder(*row),row->at("topology").at("infrastructure"),economy::holding(*row),economy::exposure(*row)});
        vector<size_t> admissible;
        auto choice=economy::select(options,&admissible);
        // The reference class is the full eligible archive before any
        // external rejection. Verify both the membership and the axes.
        if(seen.empty()){
            ensure(choice.frontier.size()==frontier.size(),fcc::tr("前沿数量不符","Frontier size mismatch"));
            for(size_t i=0;i<frontier.size();++i){
                auto id=choice.frontier[i];
                auto& b=options[id];
                ensure(frontier.at(i).at("placement")==candidates[id]->at("placement"),
                       fcc::tr("前沿布局不符","Frontier placement mismatch"));
                for(size_t j=0;j<i;++j){
                    auto& a=options[choice.frontier[j]];
                    bool priced=choice.balance.priced();
                    ensure(a.body<=b.body&&!a.atMost(b,priced)&&!b.atMost(a,priced),
                           fcc::tr("候选方案的多目标前沿无效","Invalid Pareto frontier for the installed layouts"));
                }
            }
        }
        size_t chosen=choice.winner;
        const auto& winner=*candidates[chosen];
        auto match=ranges::find_if(frontier,[&](auto& row){return row.at("placement")==winner.at("placement");});
        ensure(!seen.empty()||match!=frontier.end(),fcc::tr("综合推荐未进入可行前沿","The recommended layout is missing from the feasible frontier"));
        auto next=rebuild(match==frontier.end()?winner:*match);
        if(seen.contains(str(next.summary.at("sig")))){
            candidates.erase(candidates.begin()+chosen);
            continue;
        }
        screen(next,progress);
        if(seen.empty()&&!next.summary.contains("simulation")&&config.at("feedback")==true){
            compareDelivery(next,chosen,candidates,admissible,options,choice.balance,contacts.work,rebuild);
            if(next.summary.contains("delivery_selection"))for(auto& e:search.at("trace")){
                auto& selection=next.summary["delivery_selection"];
                if(e.contains("runtime_feedback"))selection["feedback"]=e.at("runtime_feedback");
                if(e.value("request","")=="reroute from simulation")selection["reroute"]=e.at("phase");
            }
        }
        if(seen.empty()&&next.summary.contains("simulation")&&config.at("feedback")==true){
            progress.stage(fcc::tr("比较候选布局的启动和库存风险","Comparing startup and inventory risks across layouts"));
            J screened=J::array();
            auto record=[&](const Result& entry){
                auto& q=entry.summary.at("simulation");
                J evidence={{"sig",entry.summary.at("sig")},{"body_area",entry.metrics.at("body_area")}};
                for(auto key:{"trials","steady","truncated","blocked","shortage","spoiled","pending"})evidence[key]=q.at(key);
                screened.push_back(move(evidence));
            };
            record(next);
            // Include the checked response to the simulation, then the
            // nearest economic alternatives. The same risk test applies.
            vector<size_t> others;
            for(size_t i=0;i<candidates.size();++i)if(i!=chosen)others.push_back(i);
            ranges::stable_sort(others,{},[&](size_t i){
                auto& q=options[i];
                return pair{!candidates[i]->contains("runtime_of"),choice.balance.rank(q)};
            });
            for(auto i:others){
                if(screened.size()>=3)break;
                auto& current=next.summary.at("simulation");
                bool restarted=!current.contains("restart")||current.at("restart").value("restarted",false);
                if(current.at("truncated")==true||
                   (restarted&&current.at("steady")==current.at("trials")&&current.at("shortage")==0&&
                    current.at("blocked")==0&&current.at("spoiled")==0&&current.at("pending")==0))break;
                auto test=rebuild(*candidates[i]);
                if(ranges::any_of(screened,[&](const auto& q){return q.at("sig")==test.summary.at("sig");}))continue;
                screen(test,progress);
                if(!test.summary.contains("simulation"))continue;
                record(test);
                if(assessment::safer(test.summary.at("simulation"),current)){
                    next=move(test);chosen=i;
                }
            }
            next.summary["runtime_selection"]={{"compared",move(screened)},{"changed",chosen!=choice.winner}};
            for(auto& e:search.at("trace")){
                if(e.contains("runtime_feedback"))next.summary["runtime_selection"]["feedback"]=e.at("runtime_feedback");
                if(e.value("request","")=="reroute from simulation")
                    next.summary["runtime_selection"]["reroute"]=e.at("phase");
            }
        }
        auto& selected=*candidates[chosen];
        candidates.erase(candidates.begin()+chosen);
        seen.insert(str(next.summary.at("sig")));
        result=move(next);
        if(selected.contains("shape_band"))search["shape"]["band"]=selected.at("shape_band");
        result.summary["selection"]=choice.balance.report(options[chosen]);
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
    if(contacts.runs){
        result.profile["contact_work"]={{"events",contacts.work.used},{"budget",contacts.work.limit},
            {"runs",contacts.runs},{"hits",contacts.hits},{"ms",contacts.milliseconds},
            {"component_lookups",contacts.components.lookups},{"component_hits",contacts.components.hits},
            {"component_events_reused",contacts.components.saved}};
        result.summary["profile"]["contact_work"]=result.profile.at("contact_work");
    }
    result.profile.update(J{{"native_ms",nativeMs},{"total_ms",elapsed(start)},{"valid",search.at("valid")},
                            {"partitions",search.at("partitions")},{"structures",search.at("structures")},
                            {"config",config},{"shape",search.at("shape")}});
    result.summary["shape"]=search.at("shape");
    result.summary["frontier"]=result.frontier;
    for(auto key:{"total_ms","valid","partitions","structures","attempts","feasible_seen","unique_layouts",
                   "paired_attempts","paired_valid","local_variants","branches","equipment_limited","allocation","config",
                   "equivalent_buffers_skipped","placement_us","detail_us","review_us","route_hits","routes",
                   "route_expansions","route_splits","route_cut_checks","route_cut_expansions","route_lookups",
                   "diagnostics","pipes_us","guide_us","equipment_us","power_us"})
        result.summary["profile"][key]=result.profile.at(key);
    result.summary["profile"]["limit"]=ir.at("limit");
    return result;
}
}
