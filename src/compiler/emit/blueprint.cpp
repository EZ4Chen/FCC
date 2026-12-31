#include <fcc/language.hpp>
#include "emit/blueprint.hpp"
#include "assessment/variability.hpp"
#include "assessment/signals.hpp"
#include <fcc/bench.hpp>
#include <fcc/build.hpp>
#include <format>
#include <limits>

#include <fcc/economy.hpp>
#include <fcc/model/beacons.hpp>
#include <fcc/model/rates.hpp>
namespace fcc {
namespace {
J realized(const J& ir,const J& reply){
    if(ir.at("fixed_machines")==true)return ir;
    J installed=ir;
    installed["modules"]=reply.at("machines");
    installed["nets"]=reply.at("nets");
    installed["fixed_machines"]=true;
    validate(installed);
    ensure(installed.at("nets").size()==ir.at("nets").size(),fcc::tr("设备选择改变了物料集合","Equipment selection changed the set of materials"));
    for(auto& [k,n]:ir.at("nets").items()){
        auto curr=installed.at("nets").at(k);
        ensure((curr.at("supply")==0)==(n.at("supply")==0),fcc::tr("设备选择改变原料来源 ","Equipment selection changed the input source for ")+k);
        curr["supply"]=n.at("supply");
        ensure(curr==n,fcc::tr("设备选择改变交付目标 ","Equipment selection changed the delivery target for ")+k);
    }
    map<string,const J*> original;
    for(auto& m:ir.at("modules"))original.emplace(str(m.at("id")),&m);
    for(auto& m:installed.at("modules")){
        auto keys=m.value("sources",J::array({m.at("id")}));
        ensure(keys.is_array()&&!keys.empty()&&keys.front()==m.at("id"),fcc::tr("设备选择缺少工序来源","Equipment selection is missing the original step"));
        for(auto& k:keys){
            const auto& src=*original.at(str(k));
            auto matches=[&](const J& candidate){
                for(auto field:{"machine","quality","size","upgrades","inventory","fluid_ports","use_mirroring","bonus","electric","machine_type","ejection","silo","landing","heat","module_slots","exposure"})
                    if(m.value(field,J(nullptr))!=candidate.value(field,J(nullptr)))return false;
                int count=m.at("count");
                if(count>=beacons::required(m,candidate.at("speed")))
                    return m.at("speed")==candidate.at("speed")&&m.at("watts")==candidate.at("watts")&&
                           m.value("beacon",J(nullptr))==candidate.value("beacon",J(nullptr));
                if(!ir.value("optimize_beacons",true)||!beacons::measured(candidate))return false;
                auto requested=candidate.at("beacon");
                auto* sample=beacons::reading(m,count);
                if(!sample)return false;
                requested["count"]=sample->at("count");
                return requested==m.at("beacon")&&m.at("speed")==sample->at("speed")&&m.at("watts")==sample->at("watts");
            };
            bool permitted=keys.size()==1&&matches(src);
            if(src.contains("equipment"))for(auto& v:src.at("equipment"))permitted|=matches(v);
            ensure(permitted&&src.at("recipe")==m.at("recipe")&&src.at("cycle")==m.at("cycle")&&
                   src.value("service",J(nullptr))==m.value("service",J(nullptr))&&
                   src.value("fuel",J(nullptr))==m.value("fuel",J(nullptr)),fcc::tr("工序或设备超出可选清单 ","Step or equipment is outside the allowed list: ")+str(k));
            auto expected=src.at("ports");
            for(auto& pin:expected)if(pin.at("side")=="out"){
                double exempt=pin.value("exempt",0.);
                pin["amount"]=exempt+(pin.at("amount").get<double>()-exempt)*(1.+m.at("bonus").get<double>())/
                               (1.+src.at("bonus").get<double>());
            }
            ensure(expected.size()==m.at("ports").size(),fcc::tr("设备选择改变了工序接口","Equipment selection changed a step's ports"));
            for(size_t i=0;i<expected.size();++i){
                auto pin=m.at("ports").at(i);
                ensure(nearly(pin.at("amount"),expected.at(i).at("amount")),fcc::tr("产能计价与插件效果不符","Throughput estimate does not match module effects"));
                pin["amount"]=expected.at(i).at("amount");
                ensure(pin==expected.at(i),fcc::tr("设备选择改变物料类型","Equipment selection changed a material type"));
            }
            original.erase(str(k));
        }
    }
    ensure(original.empty(),fcc::tr("设备选择遗漏原有工序","Equipment selection omitted an original step"));
    return installed;
}
J boundary(const J& ir,const string& key){
    J totals=J::object();
    for(auto& [k,n]:ir.at("nets").items())if(n.contains(key)&&n.at(key)>0)totals[k]=n.at(key);
    return totals;
}
J wires(const J& layout,bool copper){
    J result=J::array();
    auto append=[&](const char* key){for(auto& w:layout.at(key))result.push_back(w);};
    for(auto key:{"quota_wires","reserve_wires","startup_wires"})append(key);
    if(layout.contains("feed_wires"))append("feed_wires");
    if(layout.contains("freshness_wires"))append("freshness_wires");
    if(copper)append("copper");
    return result;
}
// A synthesis.v1 signature covers complete entities, including the original
// Chinese marker text. Render user-facing labels only after signing.
constexpr Language designLanguage=Language::Chinese;
void annotate(J& layout,Language target){
    LanguageScope locale(target);
    auto mark=[&](int id,string text){
        layout.at("entities").at(id-1)["player_description"]=move(text);
    };
    map<int,std::array<string,2>> inletLabels;
    for(auto& port:layout.at("ports"))if(port.contains("marker_id")){
        string note=localizedFormat("计划输入 {:.3f}/s","Planned input {:.3f}/s",port.at("required_rate").get<double>());
        if(port.contains("stack_height"))note+=localizedFormat(" · 入口堆叠 {} 层"," · Supply {} layers per belt stack",
            port.at("stack_height").get<int>());
        if(port.contains("continuation")){
            auto& c=port.at("continuation");
            note+=localizedFormat(" · 贯通 {:.3f}/s · 理论共 {} 座"," · Through belt {:.3f}/s · Up to {} factories",
                                  c.at("capacity").get<double>(),c.at("copies").get<int64_t>());
        }
        if(port.contains("lane")){
            auto& pair=inletLabels[port.at("marker_id").get<int>()];
            pair[port.at("lane")=="left"?0:1]="[item="+str(port.at("item"))+"] "+note;
        }else mark(port.at("marker_id"),move(note));
    }
    for(auto& [marker,lanes]:inletLabels)
        mark(marker,tr("顺带方向左侧 ","Left lane ")+lanes[0]+tr("\n顺带方向右侧 ","\nRight lane ")+lanes[1]);
    auto& network=layout.at("startup_network");
    if(!network.is_null())mark(network.at("marker"),
        tr("启动时将标记的物品放入相邻供货箱，在机器人指令平台放入 1 架物流机器人",
           "Place the marked items in the adjacent provider chest and one logistic robot in the roboport at startup."));
    for(auto& charge:layout.at("startup")){
        if(charge.at("kind")=="fluid")
            mark(charge.at("marker"),localizedFormat(
                "持续供入启动液 {}，储罐达到 {} 后停泵并断开外源。标记值仅计罐内库存。",
                "Feed {} until the tank reaches {}. Stop the pump and disconnect the external supply. The mark counts only fluid in the tank.",
                str(charge.at("material")),charge.at("threshold").get<int>()));
        else if(charge.at("mode")=="manual")
            mark(charge.at("indicator"),localizedFormat(
                "启动时向相邻启动箱放入 {} × {}，只放一次","Add {} × {} to the adjacent startup chest once at startup.",
                str(charge.at("material")),charge.at("count").get<int>()));
    }
}
string blueprint(const J& ir,const J& layout,J& signals){
    auto entities=layout.at("entities");
    // Mods can change a vanilla furnace into a recipe-selectable assembler.
    // Use the installed prototype per line, including for modded furnaces.
    set<string> automatic;
    string pad;
    int grid=1;
    for(auto& m:ir.at("modules")){
        if(m.contains("landing")){
            pad=str(m.at("id"));
            grid=m.at("landing").at("grid");
        }
        if(m.value("machine_type","assembling-machine")!="assembling-machine")
            automatic.insert(str(m.at("id")));
    }
    size_t index=0;
    for(auto& row:layout.at("machines")){
        if(automatic.contains(str(row.at(0)))){
            entities.at(index).erase("recipe");
            entities.at(index).erase("recipe_quality");
        }
        // Factorio snaps the pad on import. Shift the whole blueprint by
        // the same integral offset so its adjacent arms stay adjacent.
        if(grid>1&&row.at(0)==pad)for(auto axis:{"x","y"}){
            auto offset=-int(floor(entities.at(index).at("position").at(axis).get<double>()))%grid;
            if(offset)for(auto& e:entities){
                auto& x=e.at("position").at(axis);
                x=x.get<double>()+offset;
            }
        }
        ++index;
    }
    string name=str(ir.at("name"));
    if(name.empty())for(auto& [k,n]:ir.at("nets").items())if(n.at("demand")>0){if(!name.empty())name+=" + ";name+=k;}
    if(name.empty()&&ir.contains("objectives"))name="FactoryCC · "+ir.at("objectives").begin().key();
    // Keep the field sequence of the single-blueprint exporter for byte-exact replay.
    string text=R"({"blueprint":{"item":"blueprint","label":)"+J(name).dump()+R"(,"version":)"+
         to_string((2LL<<48)+(1LL<<32))+R"(,"entities":)"+canonical(entities);
    auto links=wires(layout,true);
    auto checked=fcc::signals::assess(ir,layout,entities,links);
    if(!checked.empty())signals.update(checked);
    if(!links.empty())text+=R"(,"wires":)"+canonical(links);
    if(ranges::any_of(layout.at("ports"),[](const J& p){return p.contains("continuation");}))
        text+=R"(,"snap-to-grid":)"+canonical({{"x",layout.at("width")},{"y",layout.at("height")}});
    text+="}}";
    return "0"+encode(text);
}
// layout.watts sizes the FB power fixture and includes headroom. The
// player's report uses the installed electric loads without that margin.
J rating(const J& ir,const J& hardware,const J& layout,const J& towers){
    double machines=0,logistics=0,beacons=towers.is_null()?0.:towers.at("watts").get<double>();
    for(auto& m:ir.at("modules"))if(m.value("electric",false))
        machines+=m.at("watts").get<double>()*m.at("count").get<int>();
    if(!towers.is_null())machines+=towers.at("machine_delta_watts").get<double>();
    map<pair<string,string>,double> ratings,idle;
    set<string> controls;
    if(hardware.contains("startup"))for(auto& item:hardware.at("startup"))
        if(one(str(item.at("kind")),{"arithmetic-combinator","decider-combinator"}))controls.insert(str(item.at("name")));
    for(auto group:{"arms","pumps","startup"})if(hardware.contains(group))for(auto& e:hardware.at(group))
        if(e.contains("watts")){
            auto key=pair{e.value("prototype",str(e.at("name"))),e.value("quality","normal")};
            ratings[key]=e.at("watts");
            idle[key]=e.value("idle_watts",0.);
        }
    double floor=beacons;
    // The inactive fraction of an installed machine still drains power.
    // Exclude arm swings and other variable loads from this lower bound.
    for(auto& m:ir.at("modules"))if(m.value("electric",false)){
        double drain=m.value("idle_watts",0.);
        floor+=drain*m.at("count").get<double>();
        if(towers.is_null())floor+=(m.at("watts").get<double>()-drain)*m.at("crafts").get<double>()*
                                    m.at("cycle").get<double>()/m.at("speed").get<double>();
    }
    int unknown=0;
    auto& entities=layout.at("entities");
    for(size_t i=layout.at("machines").size();i<entities.size();++i){
        auto name=str(entities[i].at("name"));
        auto key=pair{name,entities[i].value("quality","normal")};
        if(auto it=ratings.find(key);it!=ratings.end()){logistics+=it->second;floor+=idle.at(key);}
        else if(controls.contains(name)){
            if(ir.contains("construction")){
                auto& placing=ir.at("construction").at("placing");
                if(placing.contains(name)&&placing.at(name).contains("watts")){
                    logistics+=placing.at(name).at("watts").get<double>();continue;
                }
            }
            ++unknown;
        }
    }
    return {{"machines",machines},{"beacons",beacons},{"logistics",logistics},
            {"watts",machines+beacons+logistics},{"minimum_load",floor},{"unrated",unknown}};
}
} // namespace

Result materialize(const J& source,const J& hardware,const J& decision,const J& compiled){
    auto ir=realized(source,compiled);
    Result result;
    result.layout=compiled.at("layout");
    result.metrics=compiled.at("metrics");
    auto& layout=result.layout;auto& metrics=result.metrics;
    // The saved production plan remains in full-fresh research units.
    // Audit the physical ledger in actual items at the installed ports.
    if(layout.contains("freshness")){
        assessment::applyResearchFlows(ir,layout);
        validate(ir);
    }
    auto proof=audit(ir,hardware,layout,metrics);
    Catalog::checkEquipment(ir,layout);
    auto signal=wires(layout,false);
    const auto mode=ir.value("signals","auto");
    ensure(mode!="none"||signal.empty(),fcc::tr("无信号模式出现了信号线","Circuit wires found in a layout with circuits disabled"));
    ensure(mode!="minimal"||metrics.at("signal_links")==signal.size(),fcc::tr("复核的信号连线数量与选型不符","Verified circuit wire count does not match the chosen design"));
    annotate(layout,designLanguage);
    string sig=signal.empty()?digest(layout.at("entities")):digest(J::array({layout.at("entities"),signal}));
    J stamp={{"sig",sig},{"area",metrics.at("area")},{"bill",metrics.at("bill")}};
    J placement={{"physical",decision}};
    if(compiled.contains("transport"))placement["transport"]=compiled.at("transport");
    result.design={{"schema","factorycc.synthesis.v1"},{"production",source},{"placement",placement},{"options",J::object()},
                 {"verification",{{"design",digest(J::array({source,placement}))},{"result",stamp}}}};
    result.summary=stamp;
    result.summary["compiler"]=buildInfo();
    for(auto& [k,n]:ir.at("nets").items())if(n.contains("stack_size")){
        auto& stack=result.summary["stacks"][k];
        stack={{"measured",n.at("stack_size")},{"planned",retention::slotSize(ir,k)}};
        if(n.contains("stack_base"))stack["base"]=n.at("stack_base");
        if(ir.contains("stack_multipliers")&&ir.at("stack_multipliers").contains(k))
            stack["multiplier"]=ir.at("stack_multipliers").at(k);
    }
    if(ir.contains("belt_stacks"))result.summary["belt_stacks"]=ir.at("belt_stacks");
    if(layout.contains("sorting"))result.summary["sorting"]=layout.at("sorting").at("summary");
    if(layout.contains("freshness"))result.summary["freshness"]=layout.at("freshness");
    if(layout.contains("heat"))result.summary["heat"]=layout.at("heat");
    if(ir.contains("risk_horizon"))
        result.summary["variability"]=assessment::variability(ir,assessment::measuredRoutes(ir,layout));
    result.summary["signals"]={{"mode",mode},{"links",signal.size()}};
    if(ir.contains("objectives"))result.summary["services"]=proof.at("services");
    result.summary["sizing"]=metrics.at("sizing");
    auto construction=economy::Book(ir).describe(layout.at("entities"),beacons::joint(source)?0:layout.at("machines").size(),
                                                metrics.at("sizing").at("changes"));
    ensure(construction.at("variable_us")==metrics.at("variable_us"),fcc::tr("蓝图建造工时与搜索结果不一致","Blueprint construction time differs from the search result"));
    result.summary["construction"]=move(construction);
    result.summary["rated_power"]=rating(ir,hardware,layout,proof.at("beacons"));
    if(ir.contains("objectives")&&ir.at("objectives").contains("custom-electric-power")){
        auto& grid=result.summary["services"]["custom-electric-power"];
        auto& load=result.summary.at("rated_power");
        grid["rated_margin"]=grid.at("installed").get<double>()+grid.at("import").get<double>()-
                             load.at("watts").get<double>()-grid.at("planned").get<double>();
        grid["minimum_shortfall"]=max(0.,load.at("minimum_load").get<double>()-grid.at("internal").get<double>());
    }
    map<string,double> emissions;
    for(const auto& m:ir.at("modules"))if(m.contains("emissions"))
        for(auto& [key,q]:m.at("emissions").items())emissions[key]+=q.get<double>();
    if(!emissions.empty())result.summary["emissions_per_minute"]=emissions;
    if(!proof.at("beacons").is_null()){
        auto& towers=result.summary["beacons"]=proof.at("beacons");
        towers["optimized"]=beacons::optimize(source);
        towers["joint"]=beacons::joint(source);
        for(auto& line:towers.at("lines")){
            auto& original=source.at("modules");
            auto ref=ranges::find_if(original,[&](const J& row){return row.at("id")==line.at("line");});
            line["reference"]=ref->contains("beacon")?ref->at("beacon").at("count"):J(0);
            line["planned_machines"]=ref->at("count");
        }
    }
    for(auto& [k,n]:ir.at("nets").items())if(n.contains("quality"))
        result.summary["material_qualities"][k]=n.at("quality");
    map<string,map<string,double>> grades;
    for(auto& m:ir.at("modules"))for(auto& pin:m.at("ports"))
        if(pin.contains("qualities"))grades.try_emplace(str(pin.at("net")));
    if(!grades.empty()){
        for(auto& m:ir.at("modules"))for(auto& pin:m.at("ports")){
            auto it=grades.find(str(pin.at("net")));
            if(it==grades.end()||pin.at("side")!="out")continue;
            double rate=m.at("crafts").get<double>()*pin.at("amount").get<double>();
            if(!pin.contains("qualities"))it->second[ir.at("nets").at(it->first).value("quality","normal")]+=rate;
            else for(auto& [grade,chance]:pin.at("qualities").items())it->second[grade]+=rate*chance.get<double>();
        }
        result.summary["quality_rates"]=grades;
    }
    if(ir.contains("input_limits"))result.summary["input_limits"]=ir.at("input_limits");
    if(auto intake=boundary(ir,"consumption_target");!intake.empty())result.summary["consumption"]=move(intake);
    if(layout.contains("feed_shares"))result.summary["feed_shares"]=layout.at("feed_shares");
    if(metrics.contains("service_analysis"))result.summary["service_analysis"]=metrics.at("service_analysis");
    if(metrics.contains("delivery_timing"))result.summary["delivery_timing"]=metrics.at("delivery_timing");
    if(layout.contains("fluid_networks"))result.summary["fluid_networks"]=layout.at("fluid_networks");
    if(layout.contains("cleanup"))result.summary["cleanup"]=layout.at("cleanup");
    for(auto k:{"width","height","body_area","body_span","body_origin","occupied","material_span","power","utilization","topology"})result.summary[k]=metrics.at(k);
    if(metrics.contains("exchange"))result.summary["exchange"]=metrics.at("exchange");
    result.summary.update(J{{"machines",layout.at("machines").size()},{"entities",layout.at("entities").size()},
        {"ports",layout.at("ports")},{"targets",boundary(ir,"demand")},{"surplus",boundary(ir,"surplus")},{"inputs",boundary(ir,"supply")},
        {"branches",0},{"reserves",layout.at("reserves")},{"retention",layout.at("retention")},{"startup",layout.at("startup")}});
    auto location=[&](J& obj,int id){
        auto& pos=layout.at("entities").at(id-1).at("position");
        obj["column"]=1+layout.at("width").get<int>()/2+int(floor(pos.at("x").get<double>()));
        obj["row"]=1+layout.at("height").get<int>()/2+int(floor(pos.at("y").get<double>()));
    };
    for(auto& port:result.summary["ports"])location(port,stoi(str(port.at("entity_id"))));
    if(ir.contains("surplus_output")){
        // Verify the actual blueprint mouths independently of the placer's
        // port ordering, including parallel belts and isolated pipe mouths.
        bool top=ir.at("surplus_output")=="top-right",horizontal=false;
        if(ir.contains("input_rules"))for(auto& rule:ir.at("input_rules"))
            horizontal|=rule.value("through",false)&&(rule.at("edge")=="left"||rule.at("edge")=="right");
        const int w=layout.at("width"),h=layout.at("height");
        map<int,string> lanes;
        map<string,double> rates;
        result.summary["surplus_output"]=ir.at("surplus_output");
        for(auto& port:result.summary["ports"])if(port.at("role")=="output"){
            auto k=port.value("net",str(port.at("item")));
            auto& net=ir.at("nets").at(k);
            if(!net.contains("surplus"))continue;
            int id=stoi(str(port.at("entity_id")));
            int x=port.at("column"),y=port.at("row");
            int lane=horizontal?w-x:top?y-1:h-y;
            ensure(port.at("position")==layout.at("entities").at(id-1).at("position")&&
                   (horizontal?y==(top?1:h):x==w)&&port.at("edge")==(horizontal?(top?"top":"bottom"):"right")&&
                   lanes.emplace(lane,k).second,fcc::tr("副产物出口位置不符 ","Incorrect byproduct outlet position for ")+k);
            rates[k]+=port.at("required_rate").get<double>();
            port["surplus"]=true;
            if(ir.at("delivery")=="belt"&&net.at("demand")>net.at("surplus"))port["combined"]=true;
        }
        for(auto& [k,n]:ir.at("nets").items())if(n.contains("surplus"))
            ensure(nearly(rates[k],n.at(ir.at("delivery")=="belt"?"demand":"surplus").get<double>()),fcc::tr("副产物外排流量不符 ","Incorrect byproduct discharge rate for ")+k);
        set<string> groups;
        int previous=0;
        string last;
        bool pipe=false;
        for(auto& [lane,k]:lanes){
            bool fluid=ir.at("nets").at(k).at("kind")=="fluid";
            ensure(lane==previous+1+int(pipe&&fluid)&&(k==last||groups.insert(k).second),fcc::tr("副产物出口未按物料集中 ","Byproduct outlets are not grouped by material: ")+k);
            previous=lane;last=k;pipe=fluid;
        }
    }
    for(auto& u:result.summary["retention"])location(u,u.at("reader"));
    if(result.summary.contains("heat"))for(auto& u:result.summary.at("heat").at("inlets"))location(u,u.at("entity_id"));
    if(result.summary.contains("cleanup"))for(auto& u:result.summary["cleanup"])location(u,u.at("entity_id"));
    if(ir.contains("accumulation"))for(auto& rule:result.summary.at("retention")){
        auto key=str(rule.at("material"));
        if(!ir.at("accumulation").contains(key))continue;
        auto& fill=ir.at("accumulation").at(key);
        ensure(rule.at("stop_at")>=fill.at("required"),fcc::tr("启动缓冲不足 ","Insufficient startup buffer for ")+key);
        rule["accumulation"]=fill;
    }
    for(auto& u:result.summary["startup"]){
        bool fluid=u.at("kind")=="fluid";
        location(u,u.at(fluid?"port":"box"));
        for(auto& start:ir.at("startup"))if(start.at("material")==u.at("material")&&start.contains("blocked_sources")&&
           (fluid||start.at("line")==layout.at("machines").at(u.at("machine").get<int>()-1).at(0))){
            u["blocked_sources"]=start.at("blocked_sources");
            for(auto& blocked:u.at("blocked_sources")){
                if(blocked.value("capacity",false))continue;
                auto& rules=result.summary.at("retention");
                auto gate=ranges::find_if(rules,[&](const J& r){return r.at("material")==blocked.at("stock");});
                ensure(gate!=rules.end()&&gate->contains("stop_at")&&!gate->at("upstream").empty(),
                       fcc::tr("启动供料与库存控制不一致","Startup supply disagrees with inventory control"));
                blocked["stop_at"]=gate->at("stop_at");
            }
        }
    }
    if(!layout.at("startup_network").is_null()){
        auto& net=result.summary["startup_network"]=layout.at("startup_network");
        location(net,net.at("provider"));
        auto& devices=hardware.at("startup");
        auto it=find_if(devices.begin(),devices.end(),[](auto& item){return item.at("kind")=="roboport";});
        ensure(it!=devices.end(),fcc::tr("启动网络缺少机器人指令平台原型","Startup network lacks a roboport prototype"));
        auto& hub=*it;
        net["radius"]=hub.at("radius");
        net["side"]=hub.at("size").at(0);
        net["watts"]=hub.at("watts");
        auto& robot=net["robot_entry"]=J::object();
        location(robot,net.at("roboports").at(0));
    }
    // Count the exported vectors, including belt-side offsets. The dot and
    // cross products give the two thresholds exactly on the 1/256 grid.
    int adjusted=0,quarter=0,eighth=0;
    for(const auto& e:layout.at("entities"))if(e.contains("pickup_position")){
        const auto& a=e.at("pickup_position");const auto& b=e.at("drop_position");
        double x=a.at(0),y=a.at(1),u=b.at(0),v=b.at(1);
        double dot=x*u+y*v;
        ++adjusted;
        if(dot>=0)++quarter;
        if(dot>=abs(x*v-y*u))++eighth;
    }
    result.summary["adjustable_arms"]=adjusted;
    result.summary["arms_le_90"]=quarter;
    result.summary["arms_le_45"]=eighth;
    // Count handoffs from the actual edge list. Belt arms never enter these
    // numbers, even when they happen to have the same swing angle.
    int direct=0,shortTurn=0;
    double directRate=0;
    for(auto& path:layout.at("paths"))if(path.contains("direct")){
        ++direct;directRate+=path.at("direct").at(2).get<double>();
        auto& e=layout.at("entities").at(path.at("assets")[0].get<int>()-1);
        if(e.contains("pickup_position")){
            auto& a=e.at("pickup_position");auto& b=e.at("drop_position");
            if(a[0].get<double>()*b[0].get<double>()+a[1].get<double>()*b[1].get<double>()>=0)++shortTurn;
        }
    }
    if(direct)result.summary["direct_transfers"]={{"count",direct},{"le_90",shortTurn},{"rate",directRate}};
    for(auto& path:layout.at("paths"))if(path.contains("full_speed")){
        auto stress=path.at("full_speed");
        stress["key"]=path.at("key");
        result.summary["full_speed_paths"].push_back(move(stress));
    }
    J branches=J::array();
    for(auto& path:layout.at("paths"))if(path.contains("branches"))for(auto& b:path.at("branches")){
        J row={{"key",path.at("key")}};
        for(auto key:{"splitter","incoming","rate","onward"})row[key]=b.at(key);
        row["balanced"]=b.value("balanced",false);
        branches.push_back(move(row));
    }
    set<int> joins,shared;
    for(auto& path:layout.at("paths"))if(path.contains("segments")){
        map<int,int> indegree;
        map<int,map<int,double>> outgoing;
        for(auto& e:path.at("segments")){
            int from=e.at(0),to=e.at(1);
            if(++indegree[to]>1)joins.insert(to);
            outgoing[from][e.at(2)]=e.at(4);
        }
        for(auto& [id,ports]:outgoing)if(ports.size()==2){
            double a=ports.at(0),b=ports.at(1);
            branches.push_back({{"key",path.at("key")},{"splitter",id},{"incoming",a+b},
                                {"rate",b},{"onward",a},{"balanced",rates::atMost(a,b)&&rates::atMost(b,a)}});
        }
        for(auto& e:path.at("connections"))if(e.at("lane")>=0)
            for(int id:e.at("assets"))shared.insert(id);
    }
    if(!joins.empty())result.summary["junction_merges"]=joins.size();
    if(!shared.empty())result.summary["shared_passage_assets"]=shared.size();
    // One physical fork can serve two independent lane ledgers.
    set<int> physicalForks;
    for(auto& b:branches)physicalForks.insert(b.at("splitter").get<int>());
    result.summary["branches"]=physicalForks.size();
    result.summary["branch_flows"]=move(branches);
    map<pair<string,string>,vector<double>> groups;
    for(auto& p:result.summary["ports"])if(p.at("role")=="input"&&p.value("material_type","item")=="item"){
        if(ir.value("input_layout","distributed")=="centralized"){
            double q=p.at("required_rate");
            ensure(q<=p.at("capacity").get<double>()+1.e-6,fcc::tr("取料量超过入口带速","Pickup rate exceeds inlet belt speed"));
            groups[{p.value("net",str(p.at("item"))),str(p.at("edge"))}].push_back(q);
        }
    }
    for(auto& [key,ports]:groups)if(ports.size()>1){
        double target=ir.at("nets").at(key.first).at("supply").get<double>()/ports.size(),error=0;
        for(double q:ports)error=max(error,abs(q-target));
        ensure(error<=1.e-6,fcc::tr("同料集中入口未均分 ","Uneven split across grouped inlets for ")+key.first);
        result.summary["input_balance"].push_back({{"material",key.first},{"edge",key.second},
            {"count",ports.size()},{"per_port",target},{"max_deviation",error}});
    }
    if(language!=designLanguage)annotate(layout,language);
    result.code=blueprint(ir,layout,result.summary.at("signals"));
    if(result.summary.at("signals").contains("audit"))proof["signals"]=result.summary.at("signals").at("audit");
    stamp["body_area"]=metrics.at("body_area");
    stamp["static"]=move(proof);
    result.report={{"compiler",buildInfo()},{"mode","static"},{"passed",true},{"attempts",J::array({stamp})},{"accepted",sig}};
    result.layout["ir"]=move(ir);
    return result;
}
// FB meters read gross intake. A through belt also has an outgoing flow,
// so its raw meter must never be compared to this factory's net demand.
} // namespace fcc
