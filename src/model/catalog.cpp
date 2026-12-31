#include <fcc/language.hpp>
#include <fcc/model.hpp>
#include <fcc/model/geometry.hpp>
#include <fcc/model/pipeline.hpp>

namespace fcc {
namespace {
const map<string,string> types{{"arms","arm"},{"belts","belt"},{"poles","pole"},
    {"chests","chest"},{"buffers","startup-box"},{"pumps","startup-pump"},
    {"pipes","pipe"},{"buried_pipes","pipe-to-ground"},{"tanks","tank"}};
// Options have already been checked against the transport geometry. Only
// unlocked, measured entries may become defaults. User choices bypass this.
bool pipeCompatible(const J& a,const J& b){
    auto ca=a.value("categories",J{"default"}),cb=b.value("categories",J{"default"});
    return ranges::any_of(ca,[&](const J& tag){return ranges::find(cb,tag)!=cb.end();});
}
J selection(const J& groups,const J& allowed){
    J result=J::object();
    for(auto& [category,kind]:types){
        auto& names=result[category]=J::array();
        if(one(category,{"pipes","buried_pipes"}))continue;
        const J* best=nullptr;
        map<string,const J*> layers;
        auto rank=[&](const J& v){
            int side=v.at("size").at(0);
            return tuple{side,-v.value("radius",0.),-v.value("span",0),-v.value("per_tick",0.),
                         v.value("slots",0),-v.value("wire",0.),str(v.at("name"))};
        };
        for(auto& v:groups.at(category))if(!v.contains("quality")){
            // A shared underground prototype is one physical layer. Keep
            // every surface variant in the UI but default to one per layer.
            if(category=="belts"&&v.contains("tunnel")){
                auto& belt=layers[str(v.at("tunnel"))];
                if(!belt||tuple{v.contains("worlds"),rank(v)}<tuple{belt->contains("worlds"),rank(*belt)})belt=&v;
            }else if(category=="arms"||category=="belts")names.push_back(v.at("name"));
            else if(!best||rank(v)<rank(*best))best=&v;
        }
        for(const auto& [_,belt]:layers)names.push_back(belt->at("name"));
        if(best)names.push_back(best->at("name"));
    }
    // Rank complete connections. Equal reach does not imply compatible
    // sockets. A player-specified endpoint constrains the other endpoint.
    auto eligible=[&](const char* group,const J& item){
        if(!allowed.contains(group))return !item.contains("quality");
        auto& names=allowed.at(group);
        return names.is_array()&&ranges::find(names,item.at("name"))!=names.end();
    };
    const J *surface=nullptr,*tunnel=nullptr;
    auto order=[](const J& a,const J& b){
        return tuple{-b.at("span").get<int>(),str(a.at("name")),str(b.at("name"))};
    };
    for(auto& pipe:groups.at("pipes"))if(eligible("pipes",pipe))
        for(auto& buried:groups.at("buried_pipes"))if(eligible("buried_pipes",buried)&&pipeCompatible(pipe,buried)){
            if(!surface||order(pipe,buried)<order(*surface,*tunnel)){
                surface=&pipe;tunnel=&buried;
            }
        }
    if(surface){
        result["pipes"].push_back(surface->at("name"));
        result["buried_pipes"].push_back(tunnel->at("name"));
    }
    return result;
}
J environment(J mods){
    ensure(mods.is_object()&&mods.contains("base"),fcc::tr("缺少游戏和 Mod 版本","Missing game and mod versions"));
    for(auto k:{"factoryplanner","factorio-bus","factorycc","factorybench"})mods.erase(k);
    return mods;
}
bool positive(const J& v){return v.is_number()&&v>0&&v<1.e9;}
// A machine can be imported. Its build item must have a source somewhere,
// whereas the entity itself must be placeable on the selected planet.
// FactoryBench loaders are external fixtures, never blueprint components.
struct Equipment {
    J items=J::object(),rejected=J::object();
    void check(const string& name,const string& world)const{
        if(rejected.contains(name))
            throw Issue(Outcome::Infeasible,"DEVICE_UNAVAILABLE",name+" · "+str(rejected.at(name)),
                        {{"device",name},{"planet",world}});
    }
    explicit Equipment(const J& ir,const string& world){
        const auto& catalog=ir.at("hardware");
        const auto construction=ir.find("construction");
        set<string> products;
        if(construction!=ir.end()){
            for(const auto& p:construction->at("processes")){
                if(p.contains("worlds")&&!ranges::any_of(p.at("worlds"),[](const J& v){return v==true;}))continue;
                const auto& in=p.at("inputs");
                for(auto& [k,q]:p.at("outputs").items())
                    if(k.starts_with("item/")&&q.is_number()&&q>0&&(!in.contains(k)||q>in.at(k)))products.insert(k);
            }
            if(construction->contains("unpriced_sources"))
                for(auto& [key,enabled]:construction->at("unpriced_sources").items())if(enabled==true)products.insert(key);
        }
        auto supplied=[&](const string& name){
            if(construction==ir.end())return true; // Standalone measured equipment lists do not model crafting.
            const auto& placing=construction->at("placing");
            auto it=placing.find(name);
            return it!=placing.end()&&products.contains("item/"+str(it->at("name")));
        };
        for(auto& [name,v]:catalog.at("items").items()){
            ensure(!name.empty()&&v.is_object(),fcc::tr("无效设备原型","Invalid equipment prototype"));
            const auto kind=str(v.at("kind"));
            if(v.contains("worlds")&&(!v.at("worlds").contains(world)||v.at("worlds").at(world)!=true))
                rejected[name]=fcc::tr("该设备无法放置在所选星球","Cannot be placed on the selected planet");
            else if(kind!="loader"&&(v.value("locked",false)||(catalog.contains("locked")&&catalog.at("locked").contains(name))))
                rejected[name]=fcc::tr("当前阵营尚未解锁","Not yet unlocked by this force");
            else if(kind!="loader"&&!supplied(name))
                rejected[name]=fcc::tr("未找到放置物品的可用配方或采集途径","No known recipe or gathering source for the build item");
            // Scripted sensors may overwrite sections. The standard
            // prototype defines the role. Other providers must declare it.
            else if(kind=="constant-combinator"&&!v.value("constant_signals",name==kind))
                rejected[name]=fcc::tr("无法确认该设备能保持自定义常量信号","Custom constant signals are not guaranteed for this device");
            else items[name]=v;
        }
    }
};
J device(const J& items,const string& name,J v){
    const string kind=str(v.at("kind"));
    const J size=v.at("size");
    v["name"]=name;
    if(kind=="pole"){
        int w=number(size.at(0),1,geometry::axisLimit,fcc::tr("电杆尺寸","Pole footprint"));
        ensure(size==J{w,w}&&geometry::fits(w,w)&&positive(v.at("radius"))&&positive(v.at("wire")),fcc::tr("电杆尺寸或范围不支持","Unsupported pole size or coverage"));
        number(v.at("connections"),1,INT_MAX,fcc::tr("最大接线数","Maximum wire connections"));
        v["weight"]=w*w;
        return v;
    }
    if(kind=="tank"){
        int w=number(size.at(0),1,geometry::axisLimit,fcc::tr("储罐尺寸","Storage tank size"));
        ensure(size==J{w,w}&&geometry::fits(w,w)&&w%2&&positive(v.at("wire"))&&positive(v.at("volume"))&&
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
        int side=number(size.at(0),1,geometry::axisLimit,fcc::tr("成品箱边长","Output chest side length"));
        ensure(size==J{side,side}&&geometry::fits(side,side),fcc::tr("成品箱需要正方形占地","An output chest must have a square footprint"));
        number(v.at("slots"),1,INT_MAX,fcc::tr("箱子容量","Chest capacity"));v["weight"]=2;
        return v;
    }
    ensure(size==J{1,1},fcc::tr("该物流设备需要单格占地","This transport device must occupy one tile"));
    if(kind=="belt"){
        ensure(positive(v.at("speed")),fcc::tr("缺少有效带速","Invalid belt speed"));
        double speed=v.at("speed");
        string tunnel=v.value("tunnel","");
        v.erase("tunnel");
        v["span"]=0;
        if(auto i=items.find(tunnel);i!=items.end()){
            const J& buried=*i;
            if(buried.value("kind","")=="tunnel"&&
               buried.at("size")==size&&abs(speed-buried.at("speed").get<double>())<=1e-6&&
               buried.at("span")>=2&&buried.at("span")<=255){
                v["span"]=number(buried.at("span"),2,255,fcc::tr("地下带跨度","Underground belt span"));
                v["tunnel"]=tunnel;
            }
        }
        if(v.at("span")==0)v["open_inlet"]=true;
        v["weight"]=1;
        v.erase("loader");v.erase("loader_speed");
        v.erase("splitter");
        v.erase("splitters");
        string loader;double maximum=1.e9;int fixtureLength=0;
        for(auto& [key,p]:items.items()){
            auto type=p.value("kind","");
            // Keep every permitted prototype that fits this belt interface.
            // Current tree routing still uses the same first installation.
            if(type=="splitter"&&p.at("size")==J{2,1}&&
               positive(p.at("speed"))&&abs(p.at("speed").get<double>()-speed)<=1.e-6)
                v["splitters"].push_back(key);
            if(type=="loader"&&(p.at("size")==J{1,2}||p.at("size")==J{1,1})&&
               positive(p.at("speed"))&&p.at("speed")>=speed-1.e-6){
                double candidate=p.at("speed");
                int length=p.at("size").at(1);
                if(tuple{candidate,-length,key}<tuple{maximum,-fixtureLength,loader}){
                    maximum=candidate;fixtureLength=length;loader=key;
                }
            }
        }
        if(v.contains("splitters"))v["splitter"]=v.at("splitters").front();
        if(!loader.empty()){v["loader"]=loader;v["loader_speed"]=maximum;}
    }else if(kind=="arm"){
        const auto& a=v.at("pickup");const auto& b=v.at("drop");
        ensure(a.size()==2&&b.size()==2&&a.at(0)==0&&b.at(0)==0&&a.at(1).is_number()&&
            a.at(1)<=-1&&a.at(1)>=-geometry::axisLimit/2&&a.at(1).get<double>()==floor(a.at(1).get<double>())&&
            abs(b.at(1).get<double>()+a.at(1).get<double>())<.5&&v.at("full").is_boolean()&&
            positive(v.at("rotation"))&&positive(v.at("extension"))&&positive(v.at("watts"))&&
            v.at("bulk").is_boolean(),fcc::tr("仅支持电动、默认对称取放的机械臂","Only electric inserters with symmetric default pickup and drop positions are supported"));
        number(v.at("hand"),1,INT_MAX,fcc::tr("抓取量","Hand size"));
        v["reach"]=-a.at(1).get<int>();
        if(v.contains("vectors")){
            auto& m=v.at("vectors");
            ensure(m.contains("rings")&&m.at("rings").is_array(),
                   fcc::tr("缺少可调机械臂距离，请重新采集","Missing adjustable distances. Refresh the hardware snapshot."));
            for(auto k:{"diagonal","free","offset"})
                ensure(m.contains(k)&&m.at(k).is_boolean(),fcc::tr("缺少机械臂取放权限","Missing inserter position permissions"));
            set<int> rings;
            for(auto& r:m.at("rings"))rings.insert(number(r,1,geometry::axisLimit/2,
                fcc::tr("机械臂可调距离","Adjustable inserter distance")));
            if(rings.empty())v.erase("vectors");
            else m["rings"]=move(rings);
        }
        v["weight"]=v.at("reach");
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
bool boundaryFluid(const J& ir){
    return ranges::any_of(ir.at("nets"),[](const J& net){
        return net.at("kind")=="fluid"&&(net.at("supply")>0||net.at("demand")>0);
    });
}
bool wet(const J& ir){
    for(auto& net:ir.at("nets"))if(net.at("kind")=="fluid")return true;
    return false;
}
}
Catalog::Catalog():base(parse(resource("FCC_HARDWARE_BASE_JSON"))),
    expansion(parse(resource("FCC_HARDWARE_SPACE_AGE_JSON"))){}
const J& Catalog::source(const J& ir)const{
    J mods=environment(ir.at("mods"));
    ensure(ir.contains("hardware"),fcc::tr("缺少实测设备目录，请在游戏中重新导出","Missing measured equipment catalog. Export again in the game"));
    const auto& data=ir.at("hardware");
    ensure(data.at("schema")=="factorycc.hardware.v1"&&data.at("items").is_object()&&!data.at("items").empty()&&
           environment(data.at("mods"))==mods,fcc::tr("设备目录与游戏或 Mod 版本不一致，请在相同环境中重新导出","Equipment catalog differs from the game or mod versions. Export again in the same environment"));
    return data;
}
J Catalog::describe(const J& ir,string world)const{
    const auto& catalog=source(ir);
    if(world.empty())world=str(ir.at("planet"));
    Equipment pool(ir,world);
    const auto& items=pool.items;
    J groups=J::object(),rejected=move(pool.rejected);
    for(auto& [group,_]:types)groups[group]=J::array();
    for(auto& [name,v]:items.items()){
        for(auto& [group,type]:types)if(type==v.value("kind","")){
            auto plain=v;
            plain.erase("qualities");
            auto add=[&](J spec,const string& grade){
                try{
                    auto entry=device(items,name,move(spec));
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
                }catch(const exception& e){rejected[grade.empty()?name:name+"@"+grade]=string(e.what());}
            };
            add(plain,{});
            if(v.contains("qualities"))for(auto& [grade,values]:v.at("qualities").items()){
                J spec=plain;
                spec.update(values);
                add(move(spec),grade);
            }
        }
    }
    // Both frontends render this sequence, keeping choices keyed by name.
    auto& belts=groups.at("belts");
    sort(belts.begin(),belts.end(),[](const J& a,const J& b){
        double x=a.at("speed"),y=b.at("speed");
        return x!=y?x<y:a.at("name")<b.at("name");
    });
    double last=0;
    int tier=0;
    for(auto& v:belts){
        double speed=v.at("speed");
        if(speed>last+1.e-6){++tier;last=speed;}
        v["weight"]=tier;
    }
    J selected=selection(groups,ir.value("allowed_devices",J::object()));
    return {{"boundary_fluids",boundaryFluid(ir)},{"options",move(groups)},{"rejected",move(rejected)},{"defaults",move(selected)},{"fluids",wet(ir)},
            {"belt_stack_limit",catalog.value("belt_stack_limit",1)}};
}
J Catalog::resolve(const J& ir,const J& groups)const{
    const auto& catalog=source(ir);
    auto world=str(ir.at("planet"));
    const Equipment pool(ir,world);
    const auto& items=pool.items;
    auto allowed=ir.value("allowed_devices",J::object());
    const auto defaults=selection(groups,allowed);
    ensure(allowed.is_object(),fcc::tr("请按类别选择允许的物流设备","Select allowed transport equipment by category"));
    for(auto& [k,_]:allowed.items())ensure(types.contains(k),fcc::tr("不支持的物流设备组 ","Unsupported transport group: ")+k);
    J result=J::object();
    const auto rules=retention::derive(ir);
    const bool fluids=wet(ir),valve=retention::uses(rules,true),buffer=retention::uses(rules,false);
    const bool manual=needsCharge(ir,"item")&&ir.value("startup_mode","manual")!="request";
    for(auto& [key,_]:types){
        if(allowed.contains(key))for(auto& entry:allowed.at(key)){
            auto name=str(entry);
            if(!catalog.at("items").contains(name))name=name.substr(0,name.rfind('@'));
            pool.check(name,world);
        }
        bool need=key=="buffers"?buffer||manual||!groups.at(key).empty():
                  key=="pumps"?needsCharge(ir,"fluid")||valve||(boundaryFluid(ir)&&!groups.at(key).empty()):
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
            if(need){
                if(one(key,{"pipes","buried_pipes","tanks"}))PipelineBox::read(*i,str(name));
                dst.push_back(*i);
            }
        }
        auto rank=[](const J& v){return tuple{v.value("speed",0.),v.at("weight").get<int>(),str(v.at("name"))};};
        sort(dst.begin(),dst.end(),[&](auto& a,auto& b){return rank(a)<rank(b);});
    }
    if(ir.value("adjustable",false)){
        ensure(ranges::any_of(result.at("arms"),[](const J& a){return a.contains("vectors");}),
               fcc::tr("所选机械臂缺少可调取放能力或科技数据","No selected inserter has measured adjustable vectors"));
    }else for(auto& a:result.at("arms"))a.erase("vectors");
    if(fluids){
        auto& pipe=result.at("pipes").at(0);
        for(auto k:{"buried_pipes","tanks"})for(auto& part:result.at(k)){
            ensure(pipeCompatible(pipe,part),
                   fcc::tr("管道接口类别不匹配 ","Pipe connection category mismatch: ")+str(pipe.at("name"))+" / "+str(part.at("name")));
        }
    }
    // Different deliveries can have separate belts or run at full load.
    // Advertise the measured devices here. Only a routed, oversubscribed
    // pickup actually requires a counter.
    // Resolve physical roles from the same eligible set as the logistics UI.
    auto auxiliary=[&](const string& kind,int width,int height,bool required){
        J choice;
        auto rank=[](const J& v){
            return tuple{-v.value("radius",0.),-v.value("wire",0.),-v.value("slots",0),v.value("watts",0.)};
        };
        for(auto& [name,item]:items.items()){
            if(item.value("kind","")!=kind)continue;
            auto& dims=item.at("size");
            if(width?dims!=J{width,height}:dims.at(0)!=dims.at(1))continue;
            if(kind=="roboport"&&(!positive(item.at("radius"))||!positive(item.at("robots"))||!positive(item.at("watts"))))continue;
            if(!choice.is_null()&&rank(choice)<=rank(item))continue;
            choice=item;
            choice["name"]=name;
        }
        if(choice.is_null()){
            if(required)throw Issue(Outcome::Unsupported,"MISSING_DEVICE",
                fcc::tr("缺少已解锁且符合接口要求的设备 ","Missing unlocked device with the required ports: ")+kind);
            return false;
        }
        choice.erase("qualities");
        choice["weight"]=choice.at("size")[0].get<int>()*choice.at("size")[1].get<int>();
        result["startup"].push_back(move(choice));
        return true;
    };
    bool marker=auxiliary("constant-combinator",1,1,ir.contains("startup"));
    if(!marker)for(auto& belt:result.at("belts"))belt["open_inlet"]=true;
    auxiliary("arithmetic-combinator",1,2,false);
    bool growth=ranges::any_of(rules,[](auto& q){return !q.second.grower.empty();});
    bool water=needsCharge(ir,"fluid"),box=needsCharge(ir,"item"),request=ir.value("startup_mode","manual")=="request";
    auxiliary("decider-combinator",1,2,water||(box&&request)||growth);
    // Environment equipment competes on installed cost and geometry, not
    // a single maximum range or name chosen before routing.
    const auto surface=catalog.value("worlds",J::object()).value(world,J::object());
    auto environmental=[&](const string& kind){
        size_t before=result["startup"].size();
        for(auto& [name,item]:items.items())if(item.value("kind","")==kind){
            int side=item.at("size").at(0);
            if(!geometry::fits(side,side)||item.at("size")!=J{side,side})continue;
            auto add=[&](J device,const string& grade){
                device.erase("qualities");
                device["name"]=name;
                if(!grade.empty()){
                    auto key=name+"@"+grade;
                    if(grade=="normal"||items.contains(key))return;
                    device.update(item.at("qualities").at(grade));
                    device["quality"]=grade;device["prototype"]=name;device["name"]=key;
                }
                auto valid=[&](const char* key,bool zero=false){
                    return device.contains(key)&&device.at(key).is_number()&&isfinite(device.at(key).get<double>())&&
                           (zero?device.at(key)>=0:device.at(key)>0);
                };
                if(kind=="lightning-attractor"){
                    if(!valid("radius"))return;
                }else{
                    if(side!=1||!valid("capacity")||!valid("maximum")||!valid("gradient",true)||!valid("specific_heat"))return;
                    if(surface.value("heating",false)&&(!valid("radius")||device.at("radius")<1||
                       device.at("radius")>geometry::axisLimit))return;
                }
                device["weight"]=side*side;
                result["startup"].push_back(move(device));
            };
            add(item,{});
            if(item.contains("qualities"))for(auto& [grade,_]:item.at("qualities").items())add(item,grade);
        }
        if(result["startup"].size()==before)throw Issue(Outcome::Unsupported,"MISSING_DEVICE",
            fcc::tr("缺少可用设备或物理参数，请重新采集 ","Missing available device or physical data. Recapture the plan: ")+kind);
    };
    if(surface.value("lightning",false))environmental("lightning-attractor");
    if(ir.contains("heat"))environmental("heat-pipe");
    // Preserve the eligible buffers until the physical planner knows the
    // actual entry speed, stacks and withdrawals on each selected belt.
    if((box&&request)||water||valve||buffer){
        if(box&&request){
            auxiliary("requester",1,1,true);
            auxiliary("chest",1,1,true);
            auxiliary("roboport",0,0,true);
            auto robot=ranges::find_if(items,[](const J& v){return v.value("kind","")=="logistic-robot";});
            if(robot==items.end())throw Issue(Outcome::Unsupported,"MISSING_DEVICE",
                fcc::tr("缺少已解锁的物流机器人","Missing unlocked logistic robot"));
            result["startup"].back()["robot"]=robot.key();
        }
        if(buffer){
            for(auto& [key,r]:rules)if(!r.fluid)
                ensure(ir.at("nets").at(key).value("stack_size",0)>0,fcc::tr("库存反馈缺少物品堆叠数，请重新导出计划 ","Missing stack size for inventory feedback. Export the plan again for ")+key);
        }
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
    auto collectReach=[&](const J& m){
        auto name=str(m.at("machine"));
        const auto& reach=catalog.at("circuit_reach");
        if(reach.contains(name)&&positive(reach.at(name)))result["circuit_reach"][name]=reach.at(name);
    };
    if(catalog.contains("circuit_reach"))for(auto& m:ir.at("modules")){
        collectReach(m);
        if(m.contains("equipment"))for(auto& alt:m.at("equipment"))collectReach(alt);
    }
    for(auto& v:result.at("poles")){
        auto name=str(v.at("name"));
        if(v.contains("circuit")){
            ensure(positive(v.at("circuit"))||v.at("circuit")==0,fcc::tr("电杆信号距离无效","Invalid pole circuit reach"));
            if(v.at("circuit")>0)result["circuit_reach"][name]=v.at("circuit");
        }else if(!v.contains("quality")&&catalog.contains("circuit_reach")&&catalog.at("circuit_reach").contains(name)){
            const auto& wire=catalog.at("circuit_reach").at(name);
            if(positive(wire))result["circuit_reach"][name]=wire;
        }
    }
    set<string> tubes;
    for(auto& v:result.at("belts"))if(v.contains("tunnel")&&!tubes.insert(str(v.at("tunnel"))).second)
        throw Issue(Outcome::Unsupported,"SHARED_UNDERGROUND_LAYER",
            fcc::tr("请只选择一款配套以下地下带的传送带 ","Select just one belt for the shared underground layer ")+str(v.at("tunnel")));
    ensure(ranges::any_of(result.at("arms"),[](const J& a){
        return a.at("full")==false;
    }),fcc::tr("请至少选择一种无需等满手的机械臂","Select an inserter that need not wait for a full hand"));
    double ceiling=ir.value("input_speed",0.);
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
    ensure(!ceiling||result.at("belts").at(0).at("speed")<=ceiling+1.e-6,fcc::tr("原料带速与允许设备冲突","Input belt speed conflicts with the allowed equipment"));
    return result;
}
void Catalog::checkEquipment(const J& ir,const J& layout){
    const auto& catalog=ir.at("hardware");
    const auto world=str(ir.at("planet"));
    const Equipment pool(ir,world);
    const auto& entities=layout.at("entities");
    // audit() matches the leading entities to the player's supplied machines.
    // The eligibility rules apply to the infrastructure chosen by the compiler.
    for(size_t i=layout.at("machines").size();i<entities.size();++i){
        const auto name=str(entities.at(i).at("name"));
        if(catalog.contains("locked")&&catalog.at("locked").contains(name))
            throw Issue(Outcome::Infeasible,"TECH_REQUIRED",fcc::tr("当前阵营尚未解锁蓝图所需设备 ","A required blueprint entity is locked for this force: ")+name);
        pool.check(name,world);
    }
}
}
