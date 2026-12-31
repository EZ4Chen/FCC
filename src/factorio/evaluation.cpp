#include <fcc/language.hpp>
#include <fcc/model/retention.hpp>
#include <fcc/factorio.hpp>
#include <fcc/service.hpp>
#include <fcc/platform/measurement.hpp>

namespace fcc {
// A measurement row describes one physical speed and power rating. Split
// the verified receivers by actual coverage, preserving every entity ID,
// assigned load, recipe and material boundary. The signed plan stays intact.
J measurementLayout(const Result& result){
    J layout=result.layout;
    if(!result.summary.contains("beacons"))return layout;
    auto& ir=layout.at("ir");
    auto& machines=layout.at("machines");
    auto& rows=ir.at("modules");
    map<string,const J*> coverage;
    set<string> names;
    map<string,const J*> sources;
    for(auto& row:rows){
        names.insert(str(row.at("id")));
        if(row.contains("beacon"))sources.emplace(str(row.at("id")),&row.at("beacon"));
    }
    for(auto& line:result.summary.at("beacons").at("lines"))
        coverage.emplace(str(line.at("line")),&line.at("coverage"));
    J installed=J::array();
    for(auto& row:rows){
        auto key=str(row.at("id"));
        if(!coverage.contains(key)){row.erase("exposure");installed.push_back(row);continue;}
        auto& groups=*coverage.at(key);
        if(groups.size()==1&&!groups.front().contains("sources")&&row.contains("beacon")&&
           groups.front().at("hits")==row.at("beacon").at("count")){
            row.erase("exposure");installed.push_back(row);continue;
        }
        int total=0;
        double work=0;
        for(auto& group:groups){
            auto hits=group.at("hits").get<int>();
            auto line=row;
            line.erase("exposure");
            if(total){
                auto id=key+"/beacon/"+to_string(hits);
                while(!names.insert(id).second)id+="/";
                line["id"]=id;
                if(ir.contains("reserves"))for(auto& rule:ir.at("reserves")){
                    auto& ids=rule.at("consumers");
                    if(ranges::find(ids,row.at("id"))!=ids.end())ids.push_back(id);
                }
            }
            line.erase("equipment");
            line["origin"]=key;
            if(group.contains("sources")){
                auto& samples=row.at("exposure");
                auto reading=ranges::find_if(samples,[&](const J& v){return v.at("sources")==group.at("sources");});
                ensure(reading!=samples.end(),fcc::tr("送测机组缺少组合实测数据 ","Missing measurements for tested machine group: ")+key);
                line["speed"]=reading->at("speed");
                line["watts"]=reading->at("watts");
                line.erase("beacon");
                for(auto& [origin,n]:group.at("sources").items()){
                    J b=*sources.at(origin);b.erase("profile");b["count"]=n;
                    if(group.at("sources").size()==1)line["beacon"]=move(b);
                    else line["beacon_effects"].push_back(move(b));
                }
            }else if(hits){
                auto& b=line.at("beacon");
                if(b.at("count")!=hits){
                    auto& profile=b.at("profile");
                    auto reading=ranges::find_if(profile,[&](const J& v){return v.at("count")==hits;});
                    ensure(reading!=profile.end(),fcc::tr("送测机组缺少实际覆盖读数 ","Missing actual beacon coverage for tested group: ")+key);
                    b["count"]=hits;
                    line["speed"]=reading->at("speed");line["watts"]=reading->at("watts");
                }
            }
            int n=0;
            double load=0;
            for(auto& entity:group.at("entities")){
                auto& m=machines.at(entity.get<size_t>()-1);
                ensure(m.at(0)==key,fcc::tr("送测机器与原工序不符 ","Tested machine differs from original step: ")+key);
                m[0]=line.at("id");m[1]=n++;
                load+=m.at(2).get<double>();
            }
            line["count"]=n;line["crafts"]=load;
            installed.push_back(move(line));
            total+=n;work+=load;
        }
        ensure(total==row.at("count")&&nearly(work,row.at("crafts")),fcc::tr("送测机组与原计划不符 ","Tested group differs from original plan: ")+key);
    }
    rows=move(installed);
    validate(ir);
    return layout;
}
J measurementContract(const Result& result){
    auto layout=measurementLayout(result);
    auto& ir=layout.at("ir");
    auto& hw=ir.at("hardware");
    if(!hw.contains("bench_environment"))
        throw Issue(Outcome::Unsupported,"FB_ENVIRONMENT",tr(
            "请在游戏中按住 Shift 点击「导出快照」，再导入含验收环境的文件。",
            "Shift-click Export snapshot in game, then import the file with the benchmark environment."));
    auto env=hw.at("bench_environment");
    env["surface"]={{"planet",ir.at("planet")}};
    J doc={{"schema","factorybench.acceptance.v1"},{"environment",env},{"blueprint",result.code},
           {"identity",{{"request_id",id()},{"design_id",result.design.at("verification").at("result").at("sig")},
                        {"blueprint_digest",sha256(result.code)}}},{"startup",layout.at("startup")}};
    auto bp=parse(decode(string_view(result.code).substr(1))).at("blueprint");
    auto& materials=doc["materials"]=J::array();
    auto& production=doc["production"];
    auto& targets=production["targets"]=J::array();
    auto stacks=ir.value("belt_stacks",J::object());
    map<string,J> signals;
    for(auto& [key,n]:ir.at("nets").items()){
        auto name=n.value("prototype",key);
        auto quality=n.value("quality","normal");
        auto kind=str(n.at("kind"));
        J m={{"id",key},{"kind",kind},{"prototype",name}};
        if(kind=="item")m.update(J{{"quality",quality},{"stack_height",stacks.value(key,1)},{"stack_size",n.at("stack_size")},{"slot_budget",retention::slotSize(ir,key)}});
        if(n.contains("temperature"))m["temperature"]=n.at("temperature");
        signals[key]={{"type",kind},{"name",name},{"quality",quality}};
        materials.push_back(move(m));
        if(n.at("demand")>0)targets.push_back({{"material",key},{"kind","delivery"},{"rate",n.at("demand")}});
        if(n.contains("consumption_target"))targets.push_back({{"material",key},{"kind","consumption"},{"rate",n.at("consumption_target")}});
    }
    int ticks=3600;
    map<string,J> groups;
    int entity=0;
    for(auto& m:layout.at("machines"))groups[str(m[0])].push_back({{"entity",++entity},{"load",m[2]}});
    for(auto& m:ir.at("modules")){
        J op={{"machines",groups.at(str(m.at("id")))},{"quality",m.value("quality","normal")},
              {"recipe_quality",m.value("recipe_quality","normal")}};
        for(auto field:{"id","machine","recipe","cycle","speed","bonus","crafts","size","fuel","upgrades","beacon","beacon_effects"})if(m.contains(field))op[field]=m.at(field);
        for(auto& p:m.at("ports"))op["ports"].push_back({{"net",p.at("net")},{"side",p.at("side")},{"amount",p.at("amount")}});
        double window=ceil(m.at("cycle").get<double>()*60/m.at("speed").get<double>())*50;
        if(!(window>0&&window<=1800000))
            throw Issue(Outcome::Unsupported,"FB_WINDOW",tr("工序超出验收窗口范围","Operation exceeds the benchmark window range"));
        ticks=max(ticks,int(window));
        production["operations"].push_back(move(op));
    }
    int w=layout.at("width"),h=layout.at("height"),x=-w/2,y=-h/2;
    auto& anchor=layout.at("anchor");
    auto& items=hw.at("items");
    J allowed=ir.value("allowed_devices",J::object());
    auto& eq=doc["equipment"];
    eq["allowed"]=allowed;
    J power;
    for(auto feature:{"heat","sorting","cleanup"})
        if(layout.contains(feature))throw Issue(Outcome::Unsupported,"FB_OBSERVATION",tr("验收尚缺少专用计量 ","Missing runtime metering for ")+string(feature));
    for(auto& e:bp.at("entities")){
        auto name=str(e.at("name")),q=e.value("quality","normal");
        J installed={{"entity",e.at("entity_number")},{"prototype",name},{"quality",q}};
        if(items.contains(name)){
            auto& hwItem=items.at(name);
            auto kind=str(hwItem.at("kind"));
            const map<string,string> group={{"arm","arms"},{"belt","belts"},{"pole","poles"},{"pipe","pipes"},
                {"pipe-to-ground","buried_pipes"},{"tank","tanks"},{"startup-pump","pumps"},{"startup-box","buffers"}};
            if(group.contains(kind)&&allowed.contains(group.at(kind)))installed["group"]=group.at(kind);
            if(kind=="pole"){
                double span=hwItem.at("size")[0].get<double>();
                auto& p=e.at("position");
                if(p.at("x")==x+anchor[0].get<int>()+span/2&&p.at("y")==y+anchor[1].get<int>()+span/2)
                    power={{"anchor",e.at("entity_number")},{"watts",layout.at("watts")}};
            }
        }
        eq["installed"].push_back(move(installed));
    }
    ensure(!power.is_null(),tr("找不到电网接入点","Missing grid anchor"));
    J boundary={{"bounds",{x,y,x+w,y+h}},{"power",power},{"limits",ir.value("input_limits",J::object())}};
    for(auto& v:layout.at("ports")){
        int id=stoi(str(v.at("entity_id")));
        auto k=v.value("net",str(v.at("item")));
        J p={{"entity",id},{"material",k},{"role",v.at("role")},{"edge",v.at("edge")},{"required_rate",v.at("required_rate")},{"rate",v.at("rate")}};
        if(v.contains("lane"))p["lane"]=v.at("lane");
        if(v.contains("capacity")){
            p["capacity"]=v.at("capacity");
            p["base_speed"]=v.at("capacity").get<double>()/v.value("stack_height",1);
        }else p["capacity"]=v.at("rate");
        if(v.contains("loader"))p["loader"]=v.at("loader");
        if(ir.contains("freshness")&&ir.at("freshness").contains(k)&&ir.at("freshness").at(k)!=1)
            throw Issue(Outcome::Unsupported,"FB_FRESHNESS",tr("尚不能独立计量新鲜度 ","Missing runtime freshness measurement for ")+k);
        boundary["ports"].push_back(p);
        if(v.contains("continuation")){
            auto& a=v.at("continuation");
            p["entity"]=stoi(str(a.at("entity_id")));p["edge"]=a.at("edge");
            p["remaining"]=a.at("remaining");
            p["from"]=id;p["role"]="continuation";boundary["ports"].push_back(p);
        }
    }
    doc["boundary"]=move(boundary);
    // Device services are obligations, not a routing or flow certificate.
    // The independent evaluator must recover all connectivity from the game.
    auto junctions=J::array();
    for(auto& path:layout.at("paths")){
        auto add=[&](const J& entity,const J& kind){
            junctions.push_back({{"entity",entity},{"material",path.at("key")},{"kind",kind}});
        };
        if(path.contains("services"))for(auto& s:path.at("services"))add(s.at("entity"),s.at("kind"));
        if(path.contains("branches"))for(auto& b:path.at("branches"))
            add(b.at("splitter"),b.value("balanced",false)?"equal_split":"split");
    }
    doc["service"]={{"input_layout",ir.value("input_layout","distributed")=="centralized"?"centralized":"distributed"},{"junctions",move(junctions)}};
    auto& controls=doc["controls"]=J::array();
    auto control=[&](string kind,string k,J readers,J actuators,string cmp,int threshold,J floor=nullptr){
        if(actuators.empty())return;
        J goal={{"comparator",cmp},{"threshold",threshold}};
        if(!floor.is_null())goal["minimum_stock"]=floor;
        controls.push_back({{"kind",kind},{"id",k+"/"+to_string(controls.size())},{"readers",readers},{"actuators",actuators},
            {"signal",signals.at(k)},{"requirements",goal},{"color","green"}});
    };
    for(auto& v:layout.at("retention")){
        auto k=str(v.at("material"));
        auto readers=v.value("boxes",J::array({v.at("reader")}));
        if(v.contains("pump"))control("inventory_reserve",k,readers,J::array({v.at("pump")}),">",v.at("open_above"),v.at("minimum"));
        auto growth=v.value("growth",J::object());
        string loop=growth.value("loop_wire","red"),stock=loop=="green"?"red":"green";
        if(v.contains("refill_service")&&v.at("refill_service").contains("below")){
            auto& refill=v.at("refill_service");
            control("interlock",k,J::array({v.at("belt_reader")}),J::array({refill.at("arm")}),"<",refill.at("below"));
            controls.back()["color"]=stock;
        }
        for(auto name:{"outlets","consumers"})if(v.contains(name)){
            bool external=string_view(name)=="outlets";
            int limit=v.at(external?"open_above":"consume_above");
            J direct=J::array();
            for(auto& id:v.at(name)){
                if(id!=growth.value("arm",0)){direct.push_back(id);continue;}
                // The arm consumes a virtual enable from the decider output.
                // Export both predicates and every real reader for independent
                // validation of the completion counter and the stock branch.
                J q={{"comparator",">"},{"threshold",0},{"stock",readers},{"item",signals.at(k)},
                     {"release_above",limit},{"period",growth.at("period")},{"counter",growth.at("counter")},
                     {"machines",growth.at("machines")}};
                if(growth.contains("early_above"))q["early_above"]=growth.at("early_above");
                if(growth.contains("free_reserve"))q["free_reserve"]=growth.at("free_reserve");
                if(external)q["minimum_stock"]=v.at("minimum");
                controls.push_back({{"id",k+"/"+to_string(controls.size())},{"kind","growth_release"},
                    {"readers",J::array({growth.at("gate")})},{"actuators",J::array({id})},
                    {"signal",{{"type","virtual"},{"name","signal-check"}}},{"color",stock},{"requirements",move(q)}});
            }
            if(!direct.empty()){
                control(external?"inventory_reserve":"priority_release",k,readers,direct,">",limit,
                        external?v.at("minimum"):J(nullptr));
                controls.back()["color"]=stock;
            }
        }
        for(auto& cap:v.value("pickup_limits",J::array()))
            control("interlock",k,J::array({cap.at("machine")}),J::array({cap.at("arm")}),"<",cap.at("below"));
        if(v.contains("stages")){
            readers.push_back(v.at("belt_reader"));
            for(auto& stage:v.at("stages")){
                control("priority_release",k,readers,J::array({stage.at("arm")}),">",stage.at("above"));
                controls.back()["color"]=loop;
            }
            readers=v.at("boxes");
        }
        for(auto a:{"intake","upstream"})if(v.contains(a))control("interlock",k,readers,v.at(a),"<",v.at("stop_at"));
    }
    if(layout.contains("freshness"))for(auto& [k,v]:layout.at("freshness").items())
        for(auto& gate:v.value("controls",J::array()))control("freshness_limit",k,J::array({gate.at("reader")}),J::array({gate.at("machine")}),"<",gate.at("below"));
    for(auto& v:layout.at("reserves")){
        auto k=str(v.at("fluid"));
        if(!v.contains("meters"))control("priority_release",k,J::array({v.at("reader")}),v.at("consumers"),">",v.at("minimum"));
    }
    if(!layout.at("startup_network").is_null())doc["startup_network"]=layout.at("startup_network");
    for(auto& op:production.at("operations"))for(auto& m:op.at("machines")){
        int mid=m.at("entity");
        const auto& e=layout.at("entities").at(mid-1);
        if(!e.contains("control_behavior"))continue;
        auto& cb=e.at("control_behavior");
        if(!cb.value("read_recipe_finished",false)||!cb.contains("circuit_condition"))continue;
        auto& cond=cb.at("circuit_condition");
        if(cond.at("first_signal").at("name")!="signal-T")continue;
        double rate=m.at("load").get<double>()*(1.+op.at("bonus").get<double>());
        controls.push_back({{"kind","completion_rate"},{"id","quota/"+to_string(mid)},{"color","green"},
            {"readers",J::array({mid})},{"actuators",J::array({mid})},{"signal",{{"type","virtual"},{"name","signal-T"}}},
            {"requirements",{{"rate",rate},{"comparator",">"},{"threshold",cond.at("constant")}}}});
    }
    if(layout.contains("feed_shares"))for(auto& share:layout.at("feed_shares")){
        auto k=str(share.at("item"));
        controls.push_back({{"kind","feed_share"},{"id","feed/"+to_string(controls.size())},{"color","green"},
            {"readers",J::array({share.at("arrivals"),share.at("stock")})},{"actuators",share.at("pickups")},
            {"signal",{{"type","virtual"},{"name","signal-X"}}},
            {"requirements",{{"threshold",-1},{"comparator",">"},{"material",k},{"part",share.at("part")},{"total",share.at("total")},
                {"credit",share.at("credit")},{"debit",share.at("debit")},{"gate",share.at("gate")},{"watermark",share.at("watermark")}}}});
    }
    if(layout.contains("transfer_limits"))for(auto& r:layout.at("transfer_limits")){
        int id=r.at("actuator");
        if(r.contains("source")){
            J q=r;
            q["material"]=r.at("item");
            q["account"]={{"type","virtual"},{"name","signal-Z"}};
            q["cap"]=r.at("debit");
            controls.push_back({{"kind","pickup_rate"},{"id","pickup/"+to_string(id)},{"color","red"},
                {"readers",J::array({id})},{"actuators",J::array({id})},
                {"signal",{{"type","virtual"},{"name","signal-G"}}},{"requirements",move(q)}});
            continue;
        }
        controls.push_back({{"kind","outlet_rate"},{"id","outlet/"+to_string(id)},{"color","green"},
            {"readers",J::array({id})},{"actuators",J::array({id})},
            {"signal",{{"type","virtual"},{"name","signal-Z"}}},
            {"requirements",{{"threshold",0},{"comparator",">"},{"material",r.at("item")},{"cost",r.at("cost")},
                {"clock",r.at("clock")},{"balance",r.at("balance")},{"increment",r.at("increment")},{"debit",r.at("debit")}}}});
    }
    if(layout.contains("freshness"))for(auto& [k,v]:layout.at("freshness").items())if(v.contains("hatch"))
        for(auto& gate:v.at("hatch").value("intakes",J::array())){
            control("freshness_limit",k,J::array({gate.at("machine")}),J::array({gate.at("arm")}),"<",gate.at("below"));
            controls.back()["color"]="red";
        }
    doc["assessment"]={{"mode",layout.at("startup").empty()?"warm":"cold"},{"signals",ir.value("signals","auto")},
                        {"window_ticks",ticks},{"startup_limit_ticks",432000}};
    return doc;
}
// Only an explicitly configured, separate FactoryBench installation runs
// games. No request supplies an executable, command line or filesystem path.
J Evaluation::run(const Result& result,const Progress& progress,Clock::time_point deadline)const{
    ensure(available(),fcc::tr("未配置 FactoryBench","FactoryBench is not configured"));
    auto expired=[&]{
        return Issue(Outcome::Failed,"FB_TIMEOUT",fcc::tr("FactoryBench 验收超过 ","FactoryBench stopped after exceeding the time limit of ")+to_string(timeout.count())+fcc::tr(" 秒，已停止本次验收。"," seconds."),
                     {{"timeout_seconds",timeout.count()}});
    };
    ensure(!progress.stop.stop_requested(),fcc::tr("验收中止","Acceptance cancelled"));
    if(Clock::now()>=deadline)throw expired();
    auto folder=fs::temp_directory_path()/("factorycc-"+id());
    ensure(fs::create_directory(folder),fcc::tr("无法创建独立验收目录","Could not create an isolated test directory"));
    struct Temp{
        fs::path path;
        ~Temp(){
            error_code ec;
            fs::remove_all(path,ec);
        }
    } temp{folder};
    auto contract=measurementContract(result);
    auto raw=contract.dump();
    saveFile(folder/"request.json",raw);
    progress.stage(result.layout.at("startup").empty()?fcc::tr("FactoryBench 独立地图热启动 · 三个完整窗口","FactoryBench isolated map · warm start · three full windows"):
             fcc::tr("FactoryBench 独立地图冷启动 · 检查一次性投料与三个完整窗口","FactoryBench isolated map · cold start · check initial charge and three full windows"));
    const auto status=platform::runMeasurement(root,folder,progress.stop,deadline);
    if(!status)throw expired();
    ensure(fs::is_regular_file(folder/"report.json"),fcc::tr("FactoryBench 未提供验收报告","FactoryBench returned no acceptance report"));
    auto report=parse(readFile(folder/"report.json"));
    ensure(report.at("schema")=="factorybench.report.v1"&&report.at("request_digest")==sha256(raw)&&
           report.at("identity")==contract.at("identity"),
           tr("验收报告与请求不匹配","Acceptance report does not match the request"));
    auto verdict=str(report.at("verdict"));
    ensure(*status==(verdict=="passed"?0:1)&&report.at("passed")==(*status==0),tr("验收状态不一致","Inconsistent acceptance status"));
    // The external validator can reject the contract before it has a mode.
    if(!report.contains("mode")&&verdict!="passed")
        throw Issue(verdict=="unsupported"?Outcome::Unsupported:Outcome::Failed,"FB_CONTRACT",report.value("reason",verdict));
    ensure(report.at("mode")==contract.at("assessment").at("mode"),tr("验收模式不一致","Inconsistent acceptance mode"));
    report["service"]=service::diagnose(contract,report);
    report.erase("service_trace");
    if(verdict!="passed"&&verdict!="failed"){
        // The temporary game directory is removed on return. Preserve only
        // completed measurements, never the private environment or file paths.
        J evidence={{"verdict",verdict},{"mode",report.at("mode")},{"identity",report.at("identity")}};
        for(auto field:{"static","first","end_tick","startup_probe","warmup","windows","unit","service"})
            if(report.contains(field))evidence[field]=report.at(field);
        throw Issue(verdict=="unsupported"?Outcome::Unsupported:Outcome::Failed,"FB_"+verdict,
                    report.value("reason",verdict),{{"measurement",move(evidence)}});
    }
    if(verdict=="passed")ensure(report.at("windows").is_array()&&report.at("windows").size()==3,
                                tr("缺少完整测量窗口","Missing measurement windows"));
    return {{"sig",contract.at("identity").at("design_id")},{str(report.at("mode")),report}};
}
}
