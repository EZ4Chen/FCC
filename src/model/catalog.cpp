#include <fcc/language.hpp>
#include <fcc/model.hpp>
#include <fcc/model/sharing.hpp>

namespace fcc {
namespace {
const map<string,string> types{{"arms","arm"},{"belts","belt"},{"poles","pole"},
    {"chests","chest"},{"buffers","startup-box"},{"pumps","startup-pump"},
    {"pipes","pipe"},{"buried_pipes","pipe-to-ground"},{"tanks","tank"}};
const J defaults={{"belts",{"transport-belt","fast-transport-belt","express-transport-belt"}},
    {"arms",{"inserter","long-handed-inserter","fast-inserter","bulk-inserter"}},
    {"poles",{"medium-electric-pole"}},{"pipes",{"pipe"}},{"buried_pipes",{"pipe-to-ground"}},
    {"chests",{"passive-provider-chest"}},{"buffers",{"wooden-chest"}},{"pumps",{"pump"}},{"tanks",{"storage-tank"}}};
J environment(J mods){
    ensure(mods.is_object()&&mods.contains("base"),fcc::tr("缺少游戏和 Mod 版本","Missing game and mod versions"));
    for(auto k:{"factoryplanner","factorio-bus","factorycc","factorybench"})mods.erase(k);
    return mods;
}
bool positive(const J& v){return v.is_number()&&v>0&&v<1.e9;}
J device(const J& items,const string& name,J v){
    const string kind=str(v.at("kind"));
    const J size=v.at("size");
    v["name"]=name;
    if(kind=="pole"){
        ensure((size==J{1,1}||size==J{2,2})&&positive(v.at("radius"))&&positive(v.at("wire")),fcc::tr("电杆尺寸或范围不支持","Unsupported pole size or coverage"));
        number(v.at("connections"),1,5,fcc::tr("最大接线数","Maximum wire connections"));
        v["weight"]=size[0]==2?4:1;
        return v;
    }
    if(kind=="tank"){
        int w=number(size.at(0),1,15,fcc::tr("储罐尺寸","Storage tank size"));
        ensure(size==J{w,w}&&w%2&&positive(v.at("wire"))&&positive(v.at("volume"))&&
               v.at("ports").is_array()&&!v.at("ports").empty(),fcc::tr("储罐需要奇数正方占地、管口、信号距离和容量","A storage tank requires an odd square footprint, ports, circuit reach and capacity"));
        int r=w/2;
        for(auto& port:v.at("ports")){
            int x=number(port.at(0),-r,r,fcc::tr("储罐管口","Storage tank port")), y=number(port.at(1),-r,r,fcc::tr("储罐管口","Storage tank port"));
            int d=number(port.at(2),0,12,fcc::tr("管口方向","Port direction"));
            ensure(port.size()==3&&d%4==0&&array{-y,x,y,-x}[d/4]==r,fcc::tr("储罐管口必须朝向外沿","Storage tank ports must face outwards"));
        }
        v["weight"]=w*w;
        return v;
    }
    if(kind=="startup-pump"){
        ensure(size==J{1,2}&&positive(v.at("per_tick"))&&positive(v.at("wire"))&&positive(v.at("watts")),
               fcc::tr("泵的尺寸、流量或接线距离无效","Invalid pump footprint, flow or circuit reach"));
        v["weight"]=3;
        return v;
    }
    if(kind=="chest"||kind=="startup-box"){
        if(kind=="startup-box")ensure(size==J{1,1},fcc::tr("中转箱需要单格占地","A transfer chest must occupy one tile"));
        int side=number(size.at(0),1,15,fcc::tr("成品箱边长","Output chest side length"));
        ensure(size==J{side,side},fcc::tr("成品箱需要正方形占地","An output chest must have a square footprint"));
        number(v.at("slots"),1,INT_MAX,fcc::tr("箱子容量","Chest capacity"));v["weight"]=2;
        return v;
    }
    ensure(size==J{1,1},fcc::tr("该物流设备需要单格占地","This transport device must occupy one tile"));
    if(kind=="belt"){
        string tunnel=str(v.at("tunnel"));
        const auto& buried=items.at(tunnel);
        double speed=v.at("speed");
        ensure(positive(v.at("speed"))&&buried.at("kind")=="tunnel"&&buried.at("size")==size&&
               abs(speed-buried.at("speed").get<double>())<=1e-6,fcc::tr("缺少同速配套地下带","Missing an underground belt with matching speed"));
        v["span"]=number(buried.at("span"),2,255,fcc::tr("地下带跨度","Underground belt span"));
        if(buried.value("locked",false))v["span"]=0;
        v["weight"]=max(1,int(ceil(speed/15.-1e-9)));
        v.erase("splitter");
        string loader;double maximum=1.e9;int fixtureLength=0;
        for(auto& [key,p]:items.items()){
            auto type=p.value("kind","");
            if(type=="splitter"&&!p.value("locked",false)&&!v.contains("splitter")&&p.at("size")==J{2,1}&&
               positive(p.at("speed"))&&abs(p.at("speed").get<double>()-speed)<=1.e-6)v["splitter"]=key;
            if(type=="loader"&&(p.at("size")==J{1,2}||p.at("size")==J{1,1})&&
               positive(p.at("speed"))&&p.at("speed")>=speed-1.e-6){
                double candidate=p.at("speed");
                int length=p.at("size").at(1);
                if(tuple{candidate,-length,key}<tuple{maximum,-fixtureLength,loader}){
                    maximum=candidate;fixtureLength=length;loader=key;
                }
            }
        }
        ensure(!loader.empty(),fcc::tr("没有满足带速的评测装卸机","No test loader matches the belt speed"));
        v["loader"]=loader;v["loader_speed"]=maximum;
    }else if(kind=="arm"){
        const auto& a=v.at("pickup");const auto& b=v.at("drop");
        ensure(a.size()==2&&b.size()==2&&a.at(0)==0&&b.at(0)==0&&(a.at(1)==-1||a.at(1)==-2)&&
            abs(b.at(1).get<double>()+a.at(1).get<double>())<.5&&v.at("full").is_boolean()&&
            positive(v.at("rotation"))&&positive(v.at("extension"))&&positive(v.at("watts"))&&
            v.at("bulk").is_boolean(),fcc::tr("仅支持电动、默认对称取放的机械臂","Only electric inserters with symmetric default pickup and drop positions are supported"));
        number(v.at("hand"),1,INT_MAX,fcc::tr("抓取量","Hand size"));
        v["reach"]=-a.at(1).get<int>();
        if(v.contains("vectors")){
            auto& m=v.at("vectors");
            for(auto k:{"short","long","extended","diagonal","free","offset"})
                ensure(m.contains(k)&&m.at(k).is_boolean(),fcc::tr("缺少机械臂研究状态","Missing inserter research data"));
            ensure(m.at(a.at(1)==-1?"short":"long")==true,fcc::tr("机械臂行程与原型不符","Inserter reach differs from the prototype"));
        }
        v["weight"]=v.at("bulk")==true?4:(a.at(1)==-2||v.at("rotation")>.015?2:1);
    }else if(kind=="pipe"&&v.at("links")==J{{"0","normal"},{"4","normal"},{"8","normal"},{"12","normal"}})v["weight"]=1;
    else if(kind=="pipe-to-ground"&&v.at("links")==J{{"0","normal"},{"8","underground"}}){
        number(v.at("span"),2,255,fcc::tr("地下管跨度","Pipe-to-ground span"));v["weight"]=5;
    }else throw invalid_argument(fcc::tr("不支持该物流接口","Unsupported transport port"));
    if(kind=="pipe"||kind=="pipe-to-ground"){
        auto categories=v.value("categories",J{"default"});
        ensure(categories.is_array()&&!categories.empty(),fcc::tr("管道各方向没有共同连接类别","Pipe directions share no common connection category"));
        for(auto& group:categories)ensure(!str(group).empty(),fcc::tr("管道连接类别无效","Invalid pipe connection category"));
    }
    return v;
}
bool wet(const J& ir){
    for(auto& net:ir.at("nets"))if(net.at("kind")=="fluid")return true;
    return false;
}
}
Catalog::Catalog():base(parse(resource(L"FCC_HARDWARE_BASE_JSON"))),
    expansion(parse(resource(L"FCC_HARDWARE_SPACE_AGE_JSON"))){}
const J& Catalog::source(const J& ir)const{
    J mods=environment(ir.at("mods"));
    auto& data=ir.contains("hardware")?ir.at("hardware"):mods.contains("space-age")?expansion:base;
    ensure(data.at("schema")=="factorycc.hardware.v1"&&data.at("items").is_object()&&!data.at("items").empty()&&
           environment(data.at("mods"))==mods,fcc::tr("设备目录与游戏或 Mod 版本不一致，请在相同环境中重新导出","Equipment catalog differs from the game or mod versions. Export again in the same environment"));
    return data;
}
J Catalog::describe(const J& ir)const{
    const auto& items=source(ir).at("items");
    J groups=J::object(),rejected=J::object();
    for(auto& [group,_]:types)groups[group]=J::array();
    for(auto& [name,v]:items.items()){
        ensure(!name.empty()&&v.is_object(),fcc::tr("无效设备原型","Invalid equipment prototype"));
        if(v.value("locked",false)){
            rejected[name]=fcc::tr("当前阵营尚未解锁","Not yet unlocked by this force");
            continue;
        }
        for(auto& [group,type]:types)if(type==v.value("kind","")){
            try{
                if(group=="buffers"&&name=="requester-chest")continue;
                auto plain=v;
                plain.erase("qualities");
                auto add=[&](J spec,const string& grade){
                    auto entry=device(items,name,move(spec));
                    if(type=="arm"&&!ir.at("mods").contains("bobinserters"))entry.erase("vectors");
                    if(type=="tank"&&needsCharge(ir,"fluid")){
                        for(int d:{0,8})ensure(ranges::any_of(entry.at("ports"),[&](auto& port){return port.at(2)==d;}),
                                               fcc::tr("启动储罐需要上、下两侧管口","The startup tank requires top and bottom ports"));
                    }
                    if(!grade.empty()){
                        auto key=name+"@"+grade;
                        ensure(grade!="normal"&&!items.contains(key),fcc::tr("设备品质标识冲突 ","Ambiguous equipment quality ID: ")+key);
                        entry["prototype"]=name;entry["name"]=key;entry["quality"]=grade;
                    }
                    groups[group].push_back(move(entry));
                };
                add(plain,{});
                if(v.contains("qualities"))for(auto& [grade,values]:v.at("qualities").items()){
                    J spec=plain;
                    spec.update(values);
                    add(move(spec),grade);
                }
            }
            catch(const exception& e){rejected[name]=string(e.what());}
        }
    }
    // Both frontends render this sequence, keeping choices keyed by name.
    auto& belts=groups.at("belts");
    sort(belts.begin(),belts.end(),[](const J& a,const J& b){
        double x=a.at("speed"),y=b.at("speed");
        return x!=y?x<y:a.at("name")<b.at("name");
    });
    J selected=defaults;
    for(auto& [category,names]:selected.items()){
        auto& options=groups.at(category);
        for(auto it=names.begin();it!=names.end();)
            if(items.contains(str(*it))&&items.at(str(*it)).value("locked",false))it=names.erase(it);
            else ++it;
        if((category=="buffers"||category=="pumps")&&!items.contains(str(defaults.at(category).front())))names.clear();
        if(names.empty()&&!options.empty()&&one(category,{"poles","buffers","pumps"}))names.push_back(options.front().at("name"));
    }
    return {{"options",move(groups)},{"rejected",move(rejected)},{"defaults",move(selected)},{"fluids",wet(ir)},
            {"belt_stack_limit",source(ir).value("belt_stack_limit",1)}};
}
J Catalog::resolve(const J& ir,const J& groups)const{
    auto allowed=ir.value("allowed_devices",J::object());
    ensure(allowed.is_object(),fcc::tr("请按类别选择允许的物流设备","Select allowed transport equipment by category"));
    for(auto& [k,_]:allowed.items())ensure(types.contains(k),fcc::tr("不支持的物流设备组 ","Unsupported transport group: ")+k);
    J result=J::object();
    const auto rules=retention::derive(ir);
    const bool fluids=wet(ir),valve=retention::uses(rules,true),buffer=retention::uses(rules,false);
    const bool manual=needsCharge(ir,"item")&&ir.value("startup_mode","manual")!="request";
    const bool eject=ranges::any_of(ir.at("modules"),[](auto& m){return m.contains("ejection");});
    for(auto& [key,_]:types){
        bool need=key=="buffers"?buffer||manual||!groups.at(key).empty():
                  key=="pumps"?needsCharge(ir,"fluid")||valve:
                  key=="chests"?ir.at("delivery")=="chest":key=="tanks"?ir.contains("reserves")||needsCharge(ir,"fluid")||valve:
                  one(key,{"pipes","buried_pipes"})?fluids:true;
        auto& dst=result[key]=J::array();
        if(!need&&!allowed.contains(key))continue;
        if(need&&groups.at(key).empty()){
            const map<string,string> devices{
                {"arms",fcc::tr("电动机械臂","electric inserters")},{"belts",fcc::tr("传送带","belts")},
                {"poles",fcc::tr("电线杆","electric poles")},{"chests",fcc::tr("交付箱","delivery chests")},
                {"buffers",fcc::tr("中转与缓冲箱","transfer and buffer chests")},{"pumps",fcc::tr("泵","pumps")},
                {"pipes",fcc::tr("管道","pipes")},{"buried_pipes",fcc::tr("地下管道","underground pipes")},
                {"tanks",fcc::tr("储液罐","storage tanks")}};
            throw Issue(Outcome::Infeasible,"TECH_REQUIRED",fcc::localizedFormat(
                "当前阵营没有已解锁且适用的{}。请检查相关科技后重新同步规划。",
                "This force has no unlocked supported {}. Check the required technologies and sync the plan again.",
                devices.at(key)));
        }
        const auto& names=allowed.contains(key)?allowed.at(key):defaults.at(key);
        ensure(names.is_array()&&!names.empty(),fcc::tr("请至少选择一种设备 ","Select at least one device for ")+key);
        if(!one(key,{"arms","poles","belts","buffers"}))ensure(names.size()==1,fcc::tr("该类别只允许一种设备 ","Select only one device for ")+key);
        set<string> seen;
        for(auto& name:names){
            ensure(seen.insert(str(name)).second,fcc::tr("重复选择了设备 ","Duplicate device: ")+str(name));
            const auto& options=groups.at(key);
            auto i=find_if(options.begin(),options.end(),[&](auto& v){return v.at("name")==name;});
            ensure(i!=options.end(),fcc::tr("不支持的设备 ","Unsupported device: ")+key+" / "+str(name));
            if(need)dst.push_back(*i);
        }
        auto rank=[](const J& v){return tuple{v.value("speed",0.),v.at("weight").get<int>(),str(v.at("name"))};};
        sort(dst.begin(),dst.end(),[&](auto& a,auto& b){return rank(a)<rank(b);});
    }
    if(ir.value("adjustable",false)){
        ensure(ir.at("mods").contains("bobinserters")&&ranges::any_of(result.at("arms"),[](const J& a){return a.contains("vectors");}),
               fcc::tr("请启用 Bob 机械臂并重新导出当前科技和可调机械臂","Enable Bob's Adjustable Inserters and export research and adjustable inserters again"));
    }else for(auto& a:result.at("arms"))a.erase("vectors");
    if(fluids){
        auto& pipe=result.at("pipes").at(0);
        auto connections=pipe.value("categories",J{"default"});
        for(auto k:{"buried_pipes","tanks"})for(auto& part:result.at(k)){
            auto other=part.value("categories",J{"default"});
            ensure(ranges::any_of(other,[&](const J& tag){return ranges::find(connections,tag)!=connections.end();}),
                   fcc::tr("管道接口类别不匹配 ","Pipe connection category mismatch: ")+str(pipe.at("name"))+" / "+str(part.at("name")));
        }
    }
    // Different deliveries can have separate belts or run at full load.
    // Advertise the measured devices here. Only a routed, oversubscribed
    // pickup actually requires a counter.
    const auto& catalog=source(ir);
    const bool sharing=ir.value("signals","auto")!="none"&&!fcc::sharing::feeds(ir).empty()&&catalog.at("items").contains("decider-combinator");
    // A single inlet that exceeds a whole belt can use several pickups
    // feeding an empty staging chest. It needs no signal equipment.
    bool staging=!result.at("buffers").empty()&&(
        ranges::any_of(ir.at("modules"),[](const J& m){return m.value("machine_type","")=="container";})||
        ranges::any_of(ir.at("nets"),[&](const J& n){
            return n.at("kind")=="item"&&n.at("supply")>result.at("belts").back().at("speed");
        }));
    if(!manual&&!buffer&&!eject&&!staging)result.at("buffers").clear();
    if(ir.contains("startup")||valve||buffer||sharing||eject||staging){
        auto& items=source(ir).at("items");
        auto put=[&](string name,const string& kind,int height,int weight){
            ensure(items.contains(name),fcc::tr("请重新导出含库存控制设备的快照，缺少 ","Export a snapshot with inventory control equipment. Missing ")+name);
            J v=items.at(name);
            v.erase("qualities");
            ensure(v.at("kind")==kind&&v.at("size")==J{1,height},fcc::tr("投料设备与测量接口不符 ","Charge equipment does not match the measured port: ")+name);
            v["name"]=name;v["weight"]=weight;
            result["startup"].push_back(move(v));
        };
        bool water=needsCharge(ir,"fluid"),box=needsCharge(ir,"item"),request=ir.value("startup_mode","manual")=="request";
        if(box&&request)put("requester-chest","startup-box",1,2);
        if(buffer||eject||staging){
            for(auto& [key,r]:rules)if(!r.fluid)
                ensure(ir.at("nets").at(key).value("stack_size",0)>0,fcc::tr("库存反馈缺少物品堆叠数，请重新导出计划 ","Missing stack size for inventory feedback. Export the plan again for ")+key);
        }
        if(box&&request){
            put("passive-provider-chest","chest",1,2);
            ensure(items.contains("roboport"),fcc::tr("请重新导出包含机器人指令平台的快照","Export a snapshot that includes a roboport"));
            J hub=items.at("roboport");
            int size=number(hub.at("size").at(0),1,15,fcc::tr("机器人指令平台边长","Roboport side length"));
            ensure(hub.at("kind")=="roboport"&&hub.at("size")==J{size,size}&&positive(hub.at("radius"))&&
                   positive(hub.at("watts"))&&positive(hub.at("robots")),fcc::tr("机器人指令平台缺少范围、功率或机器人槽","Roboport lacks coverage, power or robot slots"));
            hub["name"]="roboport";hub["weight"]=size*size;
            result["startup"].push_back(move(hub));
        }
        bool shared=ir.contains("reserves")&&ranges::any_of(ir.at("reserves"),[&](const J& r){
            return rules.contains(str(r.at("fluid")));
        });
        bool growth=ranges::any_of(rules,[](auto& q){return !q.second.grower.empty();});
        if(water||request||shared||sharing||growth)put("decider-combinator","startup-control",2,2);
        if(water||valve){
            auto& pump=result.at("pumps").at(0);
            auto& pipe=result.at("pipes").at(0);
            auto& tank=result.at("tanks").at(0);
            auto connects=[](const J& a,const J& b){
                return ranges::any_of(a,[&](auto& tag){return ranges::find(b,tag)!=b.end();});
            };
            ensure(connects(pump.at("inputs"),pipe.at("categories"))&&connects(pump.at("outputs"),pipe.at("categories"))&&
                   (!water||connects(pump.at("outputs"),tank.at("categories"))),fcc::tr("泵与管道或储罐的接口类别不符","Pump connection category differs from pipe or tank"));
            if(water){
                const auto loops=retention::circulation(ir);
                for(auto& start:ir.at("startup"))if(start.at("kind")=="fluid"){
                    auto key=str(start.at("material"));
                    retention::cutoff(key,loops.at(key),tank.at("volume"),pump.value("per_tick",0.),rules);
                }
            }
            if(valve){
                ensure(pump.contains("per_tick")&&positive(pump.at("per_tick")),fcc::tr("快照缺少泵速，请在当前游戏中重新导出计划","Missing pump speed. Export the plan again in the current game"));
                for(auto& [key,r]:rules)if(r.fluid){
                    double speed=pump.at("per_tick");
                    ensure(r.minimum+ceil(2*speed)<tank.at("volume").get<double>(),fcc::tr("外排保留量和停泵余量超过储罐容量 ","Discharge reserve and pump shutoff margin exceed tank capacity for ")+key);
                    ensure(ir.at("nets").at(key).at("demand").get<double>()<=speed*60+1.e-6,fcc::tr("外排流量超过泵速 ","Discharge rate exceeds pump speed for ")+key);
                }
            }
        }
    }
    if(catalog.contains("circuit_reach"))for(auto& m:ir.at("modules")){
        auto name=str(m.at("machine"));
        auto& reach=catalog.at("circuit_reach");
        if(reach.contains(name)&&positive(reach.at(name))&&ranges::any_of(m.at("ports"),[&](auto& pin){
            return pin.at("side")=="out"&&ir.at("nets").at(str(pin.at("net"))).contains("spoil");
        }))result["circuit_reach"][name]=reach.at(name);
    }
    if(!result.at("tanks").empty()||buffer||(sharing&&catalog.contains("circuit_reach"))){
        const auto& reach=source(ir).at("circuit_reach");
        set<string> controlled;
        for(auto& [_,r]:rules)if(!r.grower.empty())controlled.insert(r.grower);
        if(ir.contains("reserves"))for(auto& r:ir.at("reserves"))for(auto& k:r.at("consumers"))controlled.insert(str(k));
        auto add=[&](const string& name){
            ensure(reach.contains(name)&&positive(reach.at(name)),fcc::tr("缺少电路连接距离 ","Missing circuit wire reach: ")+name);
            result["circuit_reach"][name]=reach.at(name);
        };
        for(auto& m:ir.at("modules"))if(controlled.contains(str(m.at("id"))))add(str(m.at("machine")));
        for(auto& v:result.at("poles")){
            auto name=str(v.at("name"));
            if(v.contains("circuit")&&positive(v.at("circuit")))result["circuit_reach"][name]=v.at("circuit");
            else if(!result.at("tanks").empty()||buffer||reach.contains(name))add(name);
        }
    }
    set<string> tubes;
    for(auto& v:result.at("belts"))tubes.insert(str(v.at("tunnel")));
    ensure(tubes.size()==result.at("belts").size()&&tubes.size()<=32,fcc::tr("地下带层必须相互独立且不超过 32 种","Underground belt layers must be independent, with at most 32 types"));
    ensure(ranges::any_of(result.at("arms"),[](const J& a){
        return a.at("full")==false&&(a.at("reach")==1||(a.contains("vectors")&&a.at("vectors").at("short")==true));
    }),fcc::tr("请至少选择一种无需满手且能取放相邻格的机械臂","Select an inserter that can move items between adjacent tiles without waiting for a full hand"));
    int tier=ir.value("input_tier",0);
    if(ir.contains("belt_stacks"))for(auto& [key,h]:ir.at("belt_stacks").items()){
        int layers=h,unlocked=catalog.value("belt_stack_limit",1);
        if(layers>unlocked)throw Issue(Outcome::Infeasible,"BELT_STACK_LIMIT",
            fcc::localizedFormat("{} 要求传送带堆叠 {} 层，当前科技上限为 {} 层。",
                "{} requests {} layers on belts. Current research allows {}.",key,layers,unlocked),
            {{"item",key},{"requested",layers},{"limit",unlocked}});
        if(layers==1)continue;
        bool produced=ranges::any_of(ir.at("modules"),[&](const J& m){
            return ranges::any_of(m.at("ports"),[&](const J& pin){return pin.at("net")==key&&pin.at("side")=="out";});
        });
        if(!produced)continue;
        int size=ir.at("nets").at(key).value("stack_size",0);
        if(size<layers||!ranges::any_of(result.at("arms"),[&](const J& a){
            return a.at("full")==true&&a.value("belt_stack",1)>=layers&&a.at("hand")>=layers;
        }))throw Issue(Outcome::Infeasible,"BELT_STACK_INSERTER",
            fcc::localizedFormat("{} 需要能一次抓取并放下 {} 层的堆叠机械臂，请检查物品堆叠上限和允许的设备。",
                "{} needs an inserter able to pick up and drop {} layers. Check the item stack limit and enabled inserters.",key,layers),
            {{"item",key},{"requested",layers},{"stack_size",size}});
    }
    ensure(!tier||result.at("belts").at(0).at("speed")<=15*tier+1.e-6,fcc::tr("原料带速与允许设备冲突","Input belt speed conflicts with the allowed equipment"));
    return result;
}
}
