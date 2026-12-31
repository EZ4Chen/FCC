#include <fcc/language.hpp>
#include <fcc/bench.hpp>
#include <fcc/model/rates.hpp>
#include <format>
#include <limits>

namespace fcc {
namespace {
J installedModules(const J& m){
    int slot=0;J requests=J::array();
    for(auto& mod:m.at("upgrades")){
        J slots=J::array();
        for(int i=0;i<mod.at("count").get<int>();++i)
            slots.push_back({{"inventory",m.at("inventory")},{"stack",slot++}});
        requests.push_back({{"id",{{"name",mod.at("name")},{"quality",mod.at("quality")}}},
                            {"items",{{"in_inventory",move(slots)}}}});
    }
    return requests;
}
// Reconstruct the effect graph from exported entity centres, sizes, quality
// and installed inventory. Do not trust a requested or estimated tower count.
J auditBeacons(const J& layout,const map<string,const J*>& modules,map<string,int>& prices,map<string,int>& sizes,bool optimize){
    const auto& rows=layout.at("machines");
    const auto& entities=layout.at("entities");
    map<pair<string,string>,const J*> types;
    map<string,int> identities,emitter;
    set<string> towers;
    for(auto& [id,m]:modules)if(m->contains("beacon")){
        auto& b=m->at("beacon");
        auto spec=J::array({b.at("name"),b.at("quality"),installedModules(b)}).dump();
        emitter[id]=identities.try_emplace(spec,int(identities.size())).first->second;
        string name=str(b.at("name"));int z=b.at("size").at(0);
        auto [it,first]=types.emplace(pair{name,str(b.at("quality"))},&b);
        if(!first)for(auto k:{"watts","radius","size","inventory"})
            ensure(it->second->at(k)==b.at(k),fcc::tr("同一插件塔的原型数据不同 ","Conflicting prototype data for beacon ")+name);
        if(towers.insert(name).second)
            ensure(prices.emplace(name,0).second&&sizes.emplace(name,z).second,fcc::tr("插件塔与其他实体重名 ","Beacon name conflicts with another entity: ")+name);
        ensure(sizes.at(name)==z,fcc::tr("插件塔尺寸不一致 ","Inconsistent dimensions for beacon ")+name);
    }
    if(types.empty())return nullptr;
    int count=0,connections=0,devices=0,items=0,tiles=0,maxShared=0;
    double watts=0;
    using Field=map<int,int>;
    vector<Field> coverage(rows.size());
    vector<const J*> receiver;
    for(auto& row:rows)receiver.push_back(modules.at(str(row.at(0))));
    for(size_t j=rows.size();j<entities.size();++j){
        auto& e=entities.at(j);
        string name=str(e.at("name"));
        if(!towers.contains(name))continue;
        auto& b=*types.at({name,str(e.at("quality"))});
        auto spec=J::array({name,e.at("quality"),e.value("items",J::array())}).dump();
        ensure(identities.contains(spec),fcc::tr("未声明的插件塔或插件组合 ","Undeclared beacon or module combination: ")+name);
        int type=identities.at(spec);
        int z=b.at("size").at(0),radius=b.at("radius");
        auto& pos=e.at("position");double x=pos.at("x"),y=pos.at("y");
        ++count;tiles+=z*z;watts+=b.at("watts").get<double>();
        int hits=0;
        for(size_t i=0;i<rows.size();++i){
            auto& m=*receiver[i];
            if(one(m.value("machine_type",""),{"boiler","generator","container","cargo-landing-pad"}))continue;
            auto& center=entities.at(i).at("position");
            double limit=.5*(m.at("size").at(0).get<int>()+z)+radius;
            if(abs(center.at("x").get<double>()-x)>=limit||abs(center.at("y").get<double>()-y)>=limit)continue;
            ensure(optimize||(m.contains("beacon")&&emitter.at(str(m.at("id")))==type),
                   fcc::tr("插件塔型号、品质或插件与计划不一致 ","Beacon type, quality or modules differ from the plan: ")+str(m.at("id")));
            ++hits;++coverage[i][type];
        }
        ensure(hits>0,fcc::tr("存在未覆盖任何机器的插件塔","A beacon does not cover any machine"));
        for(auto& part:e.value("items",J::array()))items+=int(part.at("items").at("in_inventory").size());
        maxShared=max(maxShared,hits);connections+=hits;
    }
    struct Line {
        map<pair<int,int>,vector<int>> receivers;
        double load=0,capacity=0,watts=0;
    };
    map<string,Line> lines;
    for(size_t i=0;i<rows.size();++i)if(receiver[i]->contains("beacon")||!coverage[i].empty())
        lines.try_emplace(str(receiver[i]->at("id")));
    double deltaWatts=0;
    for(size_t i=0;i<rows.size();++i){
        const auto& m=*receiver[i];
        string key=str(m.at("id"));
        if(!lines.contains(key))continue;
        auto& line=lines[key];
        auto& field=coverage[i];
        bool planned=m.contains("beacon");
        int n=0,index=-1;
        for(auto [_,amount]:field)n+=amount;
        double speed=m.at("speed"),power=m.at("watts");
        if(planned)ensure(field.contains(emitter.at(key)),fcc::tr("缺少计划指定的插件塔 ","Missing a planned beacon: ")+key);
        if(n&&(!planned||field.size()>1)){
            ensure(optimize&&m.contains("exposure"),fcc::tr("缺少实际插件塔组合的测量 ","Missing measurements for the installed beacon combination: ")+key);
            auto& samples=m.at("exposure");
            for(size_t j=0;j<samples.size();++j){
                Field measured;
                for(auto& [id,q]:samples[j].at("sources").items())measured[emitter.at(id)]+=q.get<int>();
                if(measured==field){
                    index=int(j);speed=samples[j].at("speed");power=samples[j].at("watts");break;
                }
            }
            ensure(index>=0,fcc::tr("没有该插件塔组合的实测数据 ","No measurements for this beacon combination: ")+key);
        }else if(planned&&n!=m.at("beacon").at("count")){
            auto& b=m.at("beacon");
            ensure(optimize&&b.contains("profile"),fcc::tr("没有该覆盖数的实测数据 ","No measurements for this coverage count: ")+key);
            auto& profile=b.at("profile");
            auto sample=ranges::find_if(profile,[&](const auto& v){return v.at("count")==n;});
            ensure(sample!=profile.end(),fcc::tr("没有该覆盖数的实测数据 ","No measurements for this coverage count: ")+key);
            speed=sample->at("speed");power=sample->at("watts");
        }
        double capacity=speed/m.at("cycle").get<double>(),load=rows[i].at(2);
        ensure(rates::atMost(load,capacity),fcc::tr("单机实测产能不足 ","Insufficient measured machine throughput: ")+key+" #"+to_string(i+1));
        line.load+=load;line.capacity+=capacity;line.watts+=power;
        deltaWatts+=power-m.at("watts").get<double>();
        line.receivers[{n,index}].push_back(int(i)+1);
        if(n)++devices;
    }
    J coverageLines=J::array();
    for(auto& [key,line]:lines){
        auto& m=*modules.at(key);
        ensure(nearly(line.load,m.at("crafts"))&&rates::atMost(line.load,line.capacity),fcc::tr("插件塔工序产能与计划不符 ","Throughput of the beaconed step differs from the plan: ")+key);
        J counts=J::array();
        for(auto& [reading,ids]:line.receivers){
            auto [hits,index]=reading;
            counts.push_back({{"hits",hits},{"machines",ids.size()},{"entities",move(ids)}});
            if(index>=0)counts.back()["sources"]=m.at("exposure").at(index).at("sources");
        }
        coverageLines.push_back({{"line",key},{"recipe",m.at("recipe")},{"reference",m.contains("beacon")?m.at("beacon").at("count"):J(0)},
             {"coverage",move(counts)},{"planned",line.load},{"capacity",line.capacity},{"watts",line.watts}});
    }
    ensure(count>0,fcc::tr("缺少已计划的插件塔","A planned beacon is missing"));
    return {{"count",count},{"machines",devices},{"connections",connections},{"average",double(connections)/count},
            {"maximum",maxShared},{"modules",items},{"watts",watts},{"tiles",tiles},
            {"machine_delta_watts",deltaWatts},{"lines",move(coverageLines)}};
}
} // namespace

// FB reports whole-factory rates per window. Inventory deltas and through
// traffic on individual ports are not material consumption.
void auditRates(const J& ir,J& observation){
    if(!observation.at("passed").get<bool>())return;
    ensure(observation.at("unit")=="per_second"&&!observation.at("windows").empty(),fcc::tr("FB 缺少每秒计量窗口","FactoryBench did not provide one-second measurement windows"));
    int index=0;
    for(auto& w:observation.at("windows")){
        ++index;
        auto fail=[&](const string& key,const char* reason){
            observation["passed"]=false;
            observation["errors"].push_back(fcc::tr("窗口 ","Window ")+to_string(index)+" "+key+" "+reason);
        };
        if(ir.contains("input_limits"))for(auto& [key,cap]:ir.at("input_limits").items())
            if(!rates::atMost(w.at("supplied").at(key),cap))fail(key,fcc::tr("实测取料超过限额","Measured input exceeds the limit"));
        for(auto& [key,net]:ir.at("nets").items()){
            if(net.contains("consumption_target")&&
               !rates::atMost(net.at("consumption_target"),-w.at("net_manufactured").value(key,0.)))
                fail(key,fcc::tr("缺少达标的实测净消耗量","Measured net consumption is missing or below target"));
            if(net.at("demand")==0)continue;
            for(auto field:{"net_manufactured","delivered"})
                if(!rates::atMost(net.at("demand"),w.at(field).value(key,0.)))
                    fail(key,string_view(field)=="delivered"?fcc::tr("交付速率不足","Delivery rate is too low"):fcc::tr("净产速率不足","Net production rate is too low"));
        }
    }
}

// The imported IR already includes productivity. A complete assignment is
// a feasibility certificate: compare every port's gross rate with the issued
// shipments, including catalyst returns, direct transfers and burner fuel.
J audit(const J& ir,const J& profile,const J& layout,const J& metrics){
    auto start=Clock::now();
    int w=layout.at("width"),h=layout.at("height");
    ensure(metrics.at("verified")==true&&metrics.at("width")==w&&metrics.at("height")==h&&
           int64_t(w)*h==metrics.at("area").get<int>()&&int64_t(w)*h<=300000,fcc::tr("布局尺寸或物理复核不符","Layout dimensions or physical checks disagree"));
    using Key=tuple<int,string,bool>;
    map<Key,double> expected,actual;
    map<string,const J*> modules;
    map<string,double> work;
    set<pair<string,int>> instances;
    set<string> probabilistic;
    int machines=0;
    for(auto& m:ir.at("modules")){
        modules.emplace(str(m.at("id")),&m);
        machines+=m.at("count").get<int>();
    }
    ensure(layout.at("machines").size()==size_t(machines),fcc::tr("设备数量改变","Equipment count changed"));
    ensure(metrics.value("machine_count",machines)==machines,fcc::tr("实装机器数量与候选不符","Installed machine count differs from the candidate"));
    auto& entities=layout.at("entities");
    int index=0;
    for(auto& row:layout.at("machines")){
        string key=str(row.at(0));
        const auto& m=*modules.at(key);
        int n=number(row.at(1),0,m.at("count").get<int>()-1,key);
        ensure(instances.emplace(key,n).second,fcc::tr("设备编号重复 ","Duplicate equipment ID: ")+key);
        const auto& entity=entities.at(index++);
        ensure(entity.at("name")==m.at("machine")&&entity.at("quality")==m.value("quality","normal")&&
               (m.contains("landing")?!entity.contains("recipe"):entity.at("recipe")==m.at("recipe"))&&
               entity.value("launch_to_orbit_automatically",false)==(m.contains("silo")&&m.at("silo").contains("payload")),
               fcc::tr("机器与原工序不一致 ","Machine does not match the original step: ")+key);
        double load=row.at(2);
        ensure(load>=0&&(m.contains("beacon")||rates::atMost(load,m.at("speed").get<double>()/m.at("cycle").get<double>())),fcc::tr("单机负载超限 ","Machine load exceeds its limit: ")+key);
        work[key]+=load;
        ensure(entity.value("items",J::array())==installedModules(m),fcc::tr("安装插件与清单不符 ","Installed modules differ from the equipment list: ")+key);
        for(auto& p:m.at("ports")){
            string k=str(p.at("net"));
            expected[{index,k,p.at("side")=="out"}]+=load*p.at("amount").get<double>();
            if(p.contains("probability")||p.contains("variable_amount"))probabilistic.insert(k);
        }
        if(m.contains("fuel")){
            auto& fuel=m.at("fuel");
            expected[{index,str(fuel.at("net")),false}]+=load*fuel.at("amount").get<double>();
        }
    }
    for(auto& [key,m]:modules)ensure(nearly(work[key],m->at("crafts")),fcc::tr("工序负载不足 ","Insufficient load for step ")+key);
    for(auto& [key,net]:ir.at("nets").items()){
        expected[{0,key,true}]=net.at("supply");
        expected[{0,key,false}]=net.at("demand");
    }
    for(auto& f:layout.at("shipments")){
        string k=str(f.at(0));int from=f.at(1),to=f.at(2);double q=f.at(3);
        ensure((from||to)&&q>0&&isfinite(q)&&from>=0&&to>=0&&from<=machines&&to<=machines,fcc::tr("非法供货 ","Invalid supply: ")+k);
        actual[{from,k,true}]+=q;actual[{to,k,false}]+=q;
    }
    map<string,int> sizes;
    map<string,int> prices;
    set<string> elongated,markers;
    set<string> splitters;
    map<string,set<string>> logisticGrades;
    for(auto& m:ir.at("modules"))sizes[str(m.at("machine"))]=m.at("size").at(0);
    for(auto& [kind,group]:profile.items())if(kind!="circuit_reach")for(auto& v:group){
        int cost=v.at("weight");
        string name=v.value("prototype",str(v.at("name")));
        logisticGrades[name].insert(v.value("quality","normal"));
        prices[name]=cost;
        sizes[name]=v.at("size").at(0);
        if(v.at("size")==J{1,2})elongated.insert(name);
        if(v.at("kind")=="constant-combinator")markers.insert(name);
        if(v.contains("splitter"))splitters.insert(str(v.at("splitter")));
        if(v.contains("tunnel"))prices[str(v.at("tunnel"))]=5*cost;
        if(v.contains("splitter"))prices[str(v.at("splitter"))]=8*cost;
    }
    auto beacons=auditBeacons(layout,modules,prices,sizes,ir.value("optimize_beacons",true));
    J supplied=J::object(),delivered=J::object(),services=J::object();
    double ratio=numeric_limits<double>::infinity();
    if(ir.contains("objectives"))for(auto& [k,q]:ir.at("objectives").items()){
        double output=0,capacity=0;
        for(auto& [key,m]:modules)if(m->contains("service")&&m->at("service").at("key")==k){
            double value=m->at("service").at("amount");
            output+=work.at(key)*value;
            double installed=m->at("speed").get<double>()/m->at("cycle").get<double>()*m->at("count").get<int>();
            if(!beacons.is_null())for(auto& line:beacons.at("lines"))
                if(line.at("line")==key)installed=line.at("capacity");
            capacity+=installed*value;
        }
        auto target=q.get<double>();
        if(k=="custom-electric-power")target+=plannedPowerLoad(ir)-ir.value("grid_import",0.);
        ensure(target>0&&nearly(output,target)&&rates::atMost(output,capacity),fcc::tr("实装设备未覆盖交付目标 ","Installed machines cannot meet the delivery targets: ")+k);
        ratio=min(ratio,output/target);
        services[k]={{"planned",q},{"installed",capacity}};
        if(k=="custom-electric-power")services[k].update(J{{"gross",output},{"internal",plannedPowerLoad(ir)},{"import",ir.value("grid_import",0.)}});
    }
    for(auto& [key,net]:ir.at("nets").items()){
        if(net.at("supply")>0){
            double q=actual[{0,key,true}];
            if(net.contains("consumption_target"))ratio=min(ratio,q/net.at("consumption_target").get<double>());
            if(ir.contains("input_limits")&&ir.at("input_limits").contains(key))
                ensure(rates::atMost(q,ir.at("input_limits").at(key)),fcc::tr("实际取料超过限额 ","Actual input exceeds the limit: ")+key);
            supplied[key]=q;
        }
        if(net.at("demand")>0){
            double q=actual[{0,key,false}];
            ratio=min(ratio,q/net.at("demand").get<double>());
            delivered[key]=q;
        }
    }
    ensure(isfinite(ratio)&&nearly(ratio,1.),fcc::tr("实物流量未覆盖所有目标","Actual material flow does not cover every target"));
    double residual=0;
    for(auto& [pt,q]:actual)ensure(expected.contains(pt),fcc::tr("未声明供货 ","Undeclared supply: ")+get<1>(pt));
    for(auto& [pt,q]:expected){
        residual=max(residual,abs(q-actual[pt]));
        ensure(nearly(q,actual[pt]),fcc::tr("单机路径流量不符 ","Machine route flow mismatch: ")+get<1>(pt));
    }
    // Independently reconstruct the working rectangle from blueprint IDs,
    // prototype dimensions and the first pair in each solid inlet path.
    map<int,int> mouths;
    map<pair<int,string>,double> inletDemand;
    map<int,const J*> sharedRoutes;
    map<int,map<string,string>> lanes;
    set<int> pairedMouths;
    for(auto& port:layout.at("ports"))if(port.contains("lane"))
        pairedMouths.insert(stoi(str(port.at("entity_id"))));
    map<int,int> sharedMarkers;
    set<int> transfers;
    auto layers=ir.value("belt_stacks",J::object());
    for(auto& path:layout.at("paths")){
        auto& ids=path.at("assets");
        if(path.at("tier")>0){
            auto key=str(path.at("key"));
            int height=layers.value(key,1);
            ensure(height==path.value("stack_height",1),fcc::tr("实装带上层数不符 ","Installed belt layers differ for ")+key);
            if(height>1)for(auto& u:path.at("taps"))if(u.at(3)>0){
                auto& arm=entities.at(u.at(2).get<int>()-1);
                ensure(arm.value("override_stack_size",0)==height&&ranges::any_of(profile.at("arms"),[&](const J& a){
                    return a.value("prototype",str(a.at("name")))==str(arm.at("name"))&&
                           a.value("quality","normal")==arm.value("quality","normal")&&
                           a.at("full")==true&&a.value("belt_stack",1)>=height&&a.at("hand")>=height;
                }),fcc::tr("实际落带机械臂无法完成堆叠 ","Installed inserter cannot stack ")+key);
            }
        }
        if(path.contains("direct")){
            auto& d=path.at("direct");
            ensure(ids.size()==1&&transfers.insert(ids[0].get<int>()).second&&d.at(0)!=d.at(1)&&
                   d.at(2).get<double>()<=path.at("capacity").get<double>()+1.e-6,fcc::tr("重复直插或机械臂运力不足","Duplicate direct insertion or insufficient inserter throughput"));
        }
        if(ids.size()>=2){
            mouths.emplace(ids[0],ids[1]);
            for(auto& u:path.at("taps"))inletDemand[{ids[0].get<int>(),str(path.at("key"))}]-=u.at(3).get<double>();
            if(pairedMouths.contains(ids[0].get<int>())&&path.contains("services"))for(auto& service:path.at("services")){
                if(service.at("entity")!=ids[0]||!service.at("kind").get<string>().ends_with("_lane"))continue;
                int id=ids[0];
                auto [it,first]=sharedRoutes.emplace(id,&ids);
                ensure(first||ids==*it->second,tr("混料入口路径不一致","Mismatched mixed inlet paths"));
                ensure(lanes[id].emplace(str(service.at("kind")),str(path.at("key"))).second,
                       tr("混料入口重复使用同一侧","Duplicate inlet lane"));
            }
        }
    }
    for(int id:pairedMouths)
        ensure(lanes[id].size()==2&&lanes[id].contains("left_lane")&&lanes[id].contains("right_lane")&&
               lanes[id].at("left_lane")!=lanes[id].at("right_lane"),tr("混料入口需要两种原料","Missing inlet pair"));
    set<int> fixtures;
    // Verify the exported label itself, including fluid ports. Membership in
    // an entity family cannot certify that the correct signal was written.
    for(const auto& port:layout.at("ports"))if(port.contains("marker_id")){
        int id=number(port.at("marker_id"),1,int(entities.size()),"marker_id");
        const auto& label=entities.at(id-1);
        const auto& sections=label.at("control_behavior").at("sections").at("sections");
        const auto& filters=sections.at(0).at("filters");
        bool paired=port.contains("lane");
        int laneIndex=port.value("lane","")=="right"?1:0;
        const auto& signal=filters.at(laneIndex);
        ensure(port.at("role")=="input"&&markers.contains(str(label.at("name")))&&
               sections.size()==1&&filters.size()==(paired?2u:1u)&&signal.at("index")==laneIndex+1&&signal.at("name")==port.at("item")&&
               signal.value("type","item")==port.value("material_type","item")&&
               signal.value("quality","normal")==port.value("quality","normal")&&signal.at("count")==1,
               fcc::tr("入口标识与实际物料不符 ","Input marker does not match its material: ")+str(port.at("item")));
    }
    for(auto& port:layout.at("ports"))if(port.at("role")=="input"&&port.value("material_type","item")=="item"){
        int id=stoi(str(port.at("entity_id"))),end=mouths.at(id);
        auto& a=entities.at(id-1);auto& b=entities.at(end-1);
        auto key=port.value("net",str(port.at("item")));
        int layersIn=layers.value(key,1);
        bool paired=port.contains("lane");
        if(paired){
            string lane=str(port.at("lane"));
            ensure(ir.value("input_layout","")=="mixed"&&(lane=="left"||lane=="right")&&
                   !port.contains("continuation")&&!port.contains("loader")&&
                   lanes[id].contains(lane+"_lane")&&lanes[id].at(lane+"_lane")==key&&
                   port.at("required_rate").get<double>()<=port.at("capacity").get<double>()+1.e-7,
                   tr("混料入口供料不符","Invalid mixed inlet service"));
            lanes[id].erase(lane+"_lane");
        }
        ensure(port.value("stack_height",1)==layersIn&&ranges::any_of(profile.at("belts"),[&](const J& belt){
            return (belt.at("name")==a.at("name")||belt.value("tunnel","")==str(a.at("name")))&&
                   nearly(belt.at("speed").get<double>()*layersIn/(paired?2:1),port.at("capacity"));
        }),fcc::tr("入口层数与实装带速不符 ","Inlet layers and installed belt speed do not match for ")+str(port.at("item")));
        ensure(nearly(inletDemand.at({id,key}),port.at("required_rate")),fcc::tr("入口与实际取料点的供需不符 ","Inlet supply differs from demand at pickup points: ")+str(port.at("item")));
        if(port.value("surface_inlet",false)){
            ensure(!port.contains("marker_id")&&!a.contains("type")&&!b.contains("type")&&a.at("name")==b.at("name")&&
                   a.at("direction")==b.at("direction")&&ranges::any_of(profile.at("belts"),[&](const auto& belt){
                       return belt.at("name")==a.at("name")&&belt.value("open_inlet",false);
                   }),fcc::tr("地面传送带入口与路径不符","Surface belt inlet differs from its route"));
            continue;
        }
        int label=port.at("marker_id");
        if(paired){
            auto [it,first]=sharedMarkers.emplace(id,label);
            if(!first){
                ensure(it->second==label,tr("混料入口标识不一致","Mismatched mixed inlet markers"));
                continue;
            }
        }
        ensure(a.at("type")=="input"&&b.at("type")=="output"&&a.at("name")==b.at("name")&&
               fixtures.insert(id).second&&fixtures.insert(end).second&&fixtures.insert(label).second,
               fcc::tr("物品入口组件与路径不一致","Item inlet components do not match the routes"));
    }
    for(int id:pairedMouths)ensure(lanes.at(id).empty(),tr("混料入口缺少带道","Missing mixed inlet lane"));
    ensure(metrics.value("tower_count",0)==(beacons.is_null()?0:beacons.at("count").get<int>()),fcc::tr("导出插件塔数量与布局不符","Exported beacon count differs from the layout"));
    int64_t bill=0;
    int x0=w,y0=h,x1=0,y1=0;
    for(size_t i=0;i<entities.size();++i){
        auto& e=entities.at(i);
        double x=e.at("position").at("x").get<double>()+w/2,y=e.at("position").at("y").get<double>()+h/2;
        string name=str(e.at("name"));
        int dx=sizes.contains(name)?sizes.at(name):1,dy=dx;
        bool horizontal=e.at("direction").get<int>()%8!=0;
        if(i<size_t(machines)){
            auto& dims=modules.at(str(layout.at("machines").at(i).at(0)))->at("size");
            dx=dims.at(int(horizontal));dy=dims.at(int(!horizontal));
        }
        if(splitters.contains(name))(horizontal?dy:dx)=2;
        if(elongated.contains(name))(horizontal?dx:dy)=2;
        x-=dx*.5;y-=dy*.5;
        ensure(e.at("entity_number")==i+1&&x>=0&&y>=0&&x+dx<=w&&y+dy<=h&&
               floor(x)==x&&floor(y)==y,fcc::tr("实体编号、占格或坐标越界","Entity ID, footprint or coordinates out of bounds"));
        if(!fixtures.contains(int(i)+1)){
            x0=min(x0,int(x));y0=min(y0,int(y));x1=max(x1,int(x)+dx);y1=max(y1,int(y)+dy);
        }
        if(i>=size_t(machines)){
            if(logisticGrades.contains(name))
                ensure(logisticGrades.at(name).contains(e.value("quality","normal")),
                       fcc::tr("实装物流设备品质未获允许 ","Installed logistics quality is not allowed: ")+name);
            bill+=prices.at(name);
        }
    }
    int area=(x1-x0)*(y1-y0);
    ensure(metrics.at("body_origin")==J{x0,y0}&&metrics.at("body_span")==J{x1-x0,y1-y0}&&
           area==metrics.at("body_area"),fcc::tr("导出实体与主体面积不一致","Exported entities do not match the main footprint"));
    ensure(area<=ir.value("optimization",J::object()).value("max_area",300000),fcc::tr("主体超过面积上限","Main footprint exceeds the area limit"));
    ensure(bill==metrics.at("bill"),fcc::tr("已安装设备账单与编译结果不一致","Installed equipment cost differs from the compilation result"));
    return {{"passed",true},{"checker","FactoryCC.native.flow"},{"source","production_ir"},{"unit","per_second"},
            {"inputs",move(supplied)},{"outputs",move(delivered)},{"services",move(services)},{"ratio",ratio},
            {"beacons",move(beacons)},{"max_residual",residual},{"shipments",layout.at("shipments").size()},
            {"expected_products",probabilistic},{"elapsed_ms",elapsed(start)}};
}
} // namespace fcc
