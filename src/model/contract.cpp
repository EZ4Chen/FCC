#include <fcc/model.hpp>

namespace fcc {
namespace {
constexpr int machineLimit=4096;
constexpr initializer_list<string_view> controls={"limit","fixed_machines","delivery","surplus_output","outlet_reserves","regulation",
    "input_layout","input_tier","input_rules","allowed_devices","adjustable","startup_mode","reserves","optimization"};
struct Range {const char* name;int initial,lo,hi;};
constexpr Range budgets[]={{"seed",0,0,INT_MAX},{"islands",2,1,64},{"rounds",1,0,32},
    {"samples",2,2,32},{"workers",2,1,16},{"passes",32,1,512}};
double positive(const J& v,const string& field,bool zero=false){
    ensure(v.is_number()&&(zero?v>=0:v>0)&&isfinite(v.get<double>()),"无效参数 "+field);
    return v.get<double>();
}
void checkModules(const J& m,const string& key){
    ensure(m.at("upgrades").is_array(),"插件必须逐项声明 "+key);
    set<pair<string,string>> used;
    int64_t sum=0;
    for(auto& u:m.at("upgrades")){
        string name=str(u.at("name")),quality=str(u.at("quality"));
        ensure(!name.empty()&&!quality.empty()&&used.emplace(name,quality).second,"插件重复或缺少名称、品质 "+key);
        sum+=number(u.at("count"),1,65535,key);
    }
    if(sum)number(m.at("inventory"),1,INT_MAX,"插件库存 "+key);
    ensure(sum<=65535&&(!m.contains("module_slots")||sum<=number(m.at("module_slots"),0,INT_MAX,key)),"插件超出槽位 "+key);
}
void machine(const J& m,const string& key,bool burner){
    ensure(!str(m.at("machine")).empty()&&one(m.value("machine_type","assembling-machine"),{"assembling-machine","furnace"}),
           "无效的机器类型 "+key);
    if(m.contains("electric"))ensure(m.at("electric").is_boolean()&&m.at("electric")!=burner,"能源与燃料不符 "+key);
    ensure(burner||!one(str(m.at("machine")),{"steel-furnace","stone-furnace"}),"燃烧炉缺少燃料 "+key);
    auto& size=m.at("size");
    number(size.at(0),2,7,key);
    ensure(size.size()==2&&size.at(0)==size.at(1),"需要 2 至 7 格正方形机器 "+key);
    positive(m.at("speed"),key);positive(m.at("watts"),key,true);positive(m.at("bonus"),key,true);
    ensure(m.at("fluid_ports").is_array()||(m.at("fluid_ports").is_object()&&m.at("fluid_ports").empty()),"流体接口格式不符 "+key);
    for(auto& socket:m.at("fluid_ports")){
        number(socket.at("direction"),0,15,key);
        for(auto k:{"x","y"})ensure(socket.at(k).is_number()&&abs(socket.at(k).get<double>())<256,"管口位置无效 "+key);
    }
    checkModules(m,key);
    if(m.contains("beacon")){
        const auto& b=m.at("beacon");
        keys(b,{"name","quality","count","size","radius","watts","inventory","module_slots","upgrades","profile"},"插件塔");
        ensure(!str(b.at("name")).empty()&&!str(b.at("quality")).empty(),"缺少插件塔型号或品质 "+key);
        number(b.at("count"),1,256,"每台覆盖塔数 "+key);
        number(b.at("radius"),1,64,"插件塔范围 "+key);
        auto& dims=b.at("size");
        number(dims.at(0),1,32,key);
        ensure(dims.size()==2&&dims.at(0)==dims.at(1),"需要方形插件塔 "+key);
        positive(b.at("watts"),key,true);
        checkModules(b,key+" 插件塔");
        if(b.contains("profile")){
            auto& profile=b.at("profile");
            ensure(m.value("electric",false)&&!m.contains("fuel")&&profile.is_array()&&profile.size()<=257,
                   "插件塔覆盖测量与供能方式不符 "+key);
            bool found=false;
            int previous=-1;
            for(auto& v:profile){
                keys(v,{"count","speed","watts"},"插件塔测量");
                int n=number(v.at("count"),0,256,key);
                ensure(n>previous,"覆盖测量需按数量严格递增 "+key);
                previous=n;
                positive(v.at("speed"),key);positive(v.at("watts"),key,true);
                if(n==b.at("count"))found=nearly(v.at("speed"),m.at("speed"),1.e-8)&&nearly(v.at("watts"),m.at("watts"),1.e-8);
            }
            ensure(found,"插件塔测量缺少与计划一致的速度和功率 "+key);
        }
    }
}
void directions(const J& ir){
    if(!ir.contains("input_rules"))return;
    const J& rules=ir.at("input_rules");
    ensure(rules.is_object(),"请按物料指定入口");
    set<bool> axis;
    for(auto& [item,r]:rules.items()){
        keys(r,{"edge","through"},"入口 "+item);
        ensure(ir.at("nets").contains(item)&&ir.at("nets").at(item).at("supply")>0,"非外部原料 "+item);
        string edge=str(r.at("edge"));
        ensure(one(edge,{"left","right","top","bottom"}),"无效的进料方向 "+item);
        if(r.value("through",false)){
            ensure(ir.at("nets").at(item).at("kind")=="item","仅物品带可以贯通 "+item);
            axis.insert(one(edge,{"top","bottom"}));
        }
    }
    ensure(axis.size()<=1,"贯通带需要沿同一拼接轴");
    for(auto& [item,r]:rules.items())if(!r.value("through",false))
        ensure(!axis.contains(one(str(r.at("edge")),{"top","bottom"})),"拼接会挡住入口 "+item);
}
// A side consumer on an unprimed liquid circuit must not run away
// with the circulating charge. Only guard customers outside the loop.
// Simultaneous withdrawals by those customers count as one extra wave.
J liquidGuards(const J& ir){
    J guards=J::array();
    if(!ir.contains("startup"))return guards;
    const auto loops=retention::circulation(ir);
    set<int> primed;
    for(auto& start:ir.at("startup"))primed.insert(loops.at(str(start.at("material"))).component);
    for(auto& [key,loop]:loops){
        auto& net=ir.at("nets").at(key);
        if(net.at("kind")!="fluid"||net.at("supply")>0||!primed.contains(loop.component))continue;
        J users=J::array();
        double draw=0;
        for(auto& m:ir.at("modules"))if(!loop.withdrawals.contains(str(m.at("id")))){
            for(auto& pin:m.at("ports"))if(pin.at("net")==key&&pin.at("side")=="in"){
                users.push_back(m.at("id"));
                draw+=m.at("count").get<int>()*pin.at("amount").get<double>();
            }
        }
        if(users.empty())continue;
        double minimum=loop.working+loop.lot+ceil(draw-1.e-9);
        ensure(minimum<=INT_MAX,"回路与同时取液量超出库存读数范围 "+key);
        guards.push_back({{"fluid",key},{"minimum",int(minimum)},{"consumers",move(users)}});
    }
    return guards;
}
void protectLiquids(J& ir){
    for(auto& guard:liquidGuards(ir)){
        auto& rules=ir["reserves"];
        if(rules.is_null())rules=J::array();
        ensure(rules.is_array(),"库存规则格式错误");
        auto it=ranges::find_if(rules,[&](const J& r){return r.at("fluid")==guard.at("fluid");});
        if(it==rules.end()){rules.push_back(guard);continue;}
        auto key=str(guard.at("fluid"));
        auto& users=guard.at("consumers");
        for(auto& id:it->at("consumers"))
            ensure(ranges::find(users,id)!=users.end(),"回流工序不能等待自身回流液 "+key+" "+str(id));
        ensure(it->at("minimum")>=guard.at("minimum"),"液体回路至少保留 "+guard.at("minimum").dump()+" "+key);
        (*it)["consumers"]=users;
    }
}
void reserves(const J& ir,const map<string,set<string>>& consumers){
    if(!ir.contains("reserves"))return;
    ensure(ir.at("fixed_machines")==true,"库存调节需要固定计划中的机器清单");
    auto& rs=ir.at("reserves");
    ensure(rs.is_array()&&!rs.empty(),"请选择可消耗余量的工序");
    set<string> controlled,used;
    for(auto& r:rs){
        keys(r,{"fluid","minimum","consumers"},"库存规则");
        auto k=str(r.at("fluid"));
        ensure(consumers.contains(k)&&used.insert(k).second,"流体重复或没有消费者 "+k);
        number(r.at("minimum"),1,INT_MAX,"库存保留量");
        ensure(r.at("consumers").is_array()&&!r.at("consumers").empty(),"请选择消耗余量的工序 "+k);
        for(auto& key:r.at("consumers"))ensure(consumers.at(k).contains(str(key))&&controlled.insert(str(key)).second,
                                             "工序重复受控或不消耗此流体 "+str(key));
    }
    if(ir.value("regulation","off")=="quota")for(auto& m:ir.at("modules"))
        if(controlled.contains(str(m.at("id")))&&m.at("crafts").get<double>()<m.at("count").get<int>()*(
            m.at("speed").get<double>()/m.at("cycle").get<double>()-1e-6))for(auto& p:m.at("ports"))
                ensure(p.at("side")!="out"||ir.at("nets").at(str(p.at("net"))).at("demand")==0,"同一台机器不能按库存和配额同时控制");
}
}
J searchSettings(const J& ir){
    J c=ir.value("optimization",J::object());
    keys(c,{"seed","islands","rounds","samples","workers","passes","max_area","feedback","shape","guide"},"搜索参数");
    for(auto r:budgets)c[r.name]=c.contains(r.name)?number(c.at(r.name),r.lo,r.hi,r.name):r.initial;
    if(c.contains("max_area"))number(c.at("max_area"),1,300000,"面积上限");
    c["feedback"]=c.value("feedback",true);
    ensure(one(c.value("shape","auto"),{"auto","tall","portrait","square","landscape","wide"}),"无效厂区外形");
    ensure(one(c.value("guide","off"),{"off","cpu","cuda"}),"未知寻路后端");
    return c;
}
void validate(const J& ir){
    keys(ir,{"schema","space","name","mods","planet","modules","nets","packing","limit","construction","input_tier",
             "input_layout","input_rules","input_limits","delivery","surplus_output","outlet_reserves","regulation","reserves","fixed_machines",
             "search","optimization","logistics","hardware","allowed_devices","adjustable","startup","startup_mode","accumulation"},"生产 IR");
    ensure(ir.at("schema")=="factorycc.production.v1"&&ir.at("space")=="free"&&ir.at("search")=="joint"&&
           ir.value("logistics","auto")=="auto","需要联合编译的生产 IR");
    ensure(ir.at("name").is_string()&&ir.at("fixed_machines").is_boolean(),"缺少名称或机器约束");
    ensure(!one(str(ir.at("planet")),{"aquilo","platform"}),"该场地尚不支持");
    if(ir.contains("startup")){
        ensure(ir.at("fixed_machines")==true,"闭环初始投料需要固定 Planner 机数");
        ensure(one(ir.value("startup_mode","manual"),{"manual","request"}),"启动箱类型无效");
    }else ensure(!ir.contains("startup_mode"),"计划没有启动投料");
    ensure(!ir.contains("adjustable")||ir.at("adjustable").is_boolean(),"可调机械臂开关无效");
    ensure(one(str(ir.at("delivery")),{"belt","chest"})&&one(ir.value("regulation","off"),{"off","quota"})&&
           (ir.at("delivery")=="belt"||ir.value("regulation","off")=="off"),"限产仅适用于带式交付");
    ensure(one(ir.value("input_layout","distributed"),{"distributed","centralized"}),"未知入口排列");
    number(ir.at("limit"),1,32,"机列上限");
    if(ir.contains("input_tier"))number(ir.at("input_tier"),0,4,"输入带速");
    auto& nets=ir.at("nets");
    ensure(nets.is_object()&&ir.at("modules").is_array()&&!ir.at("modules").empty(),"缺少工序或物料网络");
    map<string,double> delta;
    map<string,set<string>> consumers;
    set<string> ids,used;
    bool outputs=false,hasSurplus=false;
    const bool grouped=ir.contains("surplus_output");
    if(grouped)ensure(one(str(ir.at("surplus_output")),{"top-right","bottom-right"}),"副产物出口位置无效");
    for(auto& [k,v]:nets.items()){
        bool fluid=v.at("kind")=="fluid";
        ensure(!k.empty()&&(fluid||v.at("kind")=="item"),"未知物料类型 "+k);
        if(v.contains("temperature"))ensure(fluid&&v.at("temperature").is_number(),"无效的流体温度 "+k);
        if(v.contains("stack_size")){
            ensure(!fluid,"流体不能设置物品堆叠数 "+k);
            number(v.at("stack_size"),1,1000000,"物品堆叠数 "+k);
        }
        double supply=positive(v.at("supply"),k,true),demand=positive(v.at("demand"),k,true);
        ensure(!supply||!demand,"同一物料不能同时进出厂 "+k);
        if(v.contains("surplus")){
            ensure(positive(v.at("surplus"),k)<=demand,"副产物超过总输出 "+k);
            hasSurplus=true;
        }
        double stored=demand-(grouped?v.value("surplus",0.):0.);
        ensure(!stored||!fluid||ir.at("delivery")!="chest","流体产物不能入箱交付");
        delta[k]=supply;outputs|=demand>0;
    }
    ensure(!grouped||hasSurplus,"计划没有需要集中外排的副产物");
    if(!outputs)throw Issue("IR_NO_DEMAND","生产 IR 中没有对外输出。请为至少一种成品设置大于零的每秒需求量（nets 中的 demand）。");
    if(ir.contains("input_limits")){
        ensure(ir.at("input_limits").is_object(),"原料限额必须按物料声明");
        for(auto& [k,v]:ir.at("input_limits").items())
            ensure(delta.contains(k)&&delta.at(k)>0&&delta.at(k)<=positive(v,k)+1.e-6,"原料限额低于计划 "+k);
    }
    int total=0;
    for(auto& m:ir.at("modules")){
        string id=str(m.at("id"));
        ensure(!id.empty()&&ids.insert(id).second&&!str(m.at("recipe")).empty(),"缺失或重复的工序 "+id);
        int count=number(m.at("count"),1,machineLimit,id);
        total+=count;
        ensure(total<=machineLimit,"生产清单超过 "+to_string(machineLimit)+" 台设备");
        double crafts=positive(m.at("crafts"),id),cycle=positive(m.at("cycle"),id);
        machine(m,id,m.contains("fuel"));
        ensure(crafts<=count*m.at("speed").get<double>()/cycle+1e-6,"设备产能低于计划 "+id);
        if(m.contains("equipment")){
            ensure(m.at("equipment").is_array(),"备选设备格式错误 "+id);
            for(auto& v:m.at("equipment")){
                machine(v,id,m.contains("fuel"));
                ensure(v.value("beacon",J(nullptr))==m.value("beacon",J(nullptr)),"备选设备改变插件塔效果 "+id);
            }
        }
        set<pair<string,string>> pins;
        ensure(m.at("ports").is_array()&&!m.at("ports").empty(),"缺少工序端口 "+id);
        for(auto& p:m.at("ports")){
            string k=str(p.at("net")),side=str(p.at("side"));
            ensure(nets.contains(k)&&one(side,{"in","out"})&&pins.emplace(side,k).second,"物料端口错误 "+id+" "+k);
            double q=positive(p.at("amount"),k);
            if(p.contains("exempt"))ensure(side=="out"&&positive(p.at("exempt"),k,true)<=q,"产能豁免量无效 "+k);
            if(p.contains("variable_amount"))ensure(side=="out"&&p.at("variable_amount")==true,
                                                    "随机产量标记无效 "+k);
            if(p.contains("probability"))ensure(side=="out"&&positive(p.at("probability"),k)<1,"产出概率无效 "+k);
            if(side=="in"&&nets.at(k).at("kind")=="fluid")consumers[k].insert(id);
            delta[k]+=(side=="out"?q:-q)*crafts;used.insert(k);
        }
        if(m.contains("fuel")){
            auto& f=m.at("fuel");string k=str(f.at("net"));
            ensure(nets.at(k).at("kind")=="item"&&(!pins.contains({"out",k})||ir.at("delivery")=="chest"),"无效的燃料 "+k);
            delta[k]-=positive(f.at("amount"),k)*crafts;used.insert(k);
        }
    }
    for(auto& [k,v]:nets.items())ensure(used.contains(k)&&nearly(delta.at(k),v.at("demand"),1.e-5),"生产 IR 物料不守恒 "+k);
    if(ir.contains("outlet_reserves")){
        auto& thresholds=ir.at("outlet_reserves");
        ensure(thresholds.is_object(),"外排保留量必须按物料填写");
        for(auto& [key,q]:thresholds.items())number(q,1,1000000000,"外排保留量 "+key);
        auto rules=retention::derive(ir);
        for(auto& [key,q]:thresholds.items())
            ensure(rules.contains(key)&&rules.at(key).exported,"该物料没有共用的厂内消耗和对外输出 "+key);
    }
    directions(ir);reserves(ir,consumers);searchSettings(ir);
}
// Count dependencies on the solved plan, before any optional resizing.
// A pair sharing several materials is one dependency. Self-recycling adds
// physical ports but no dependency on a different recipe row.
static J graphSize(const J& ir){
    const auto& rows=ir.at("modules");
    map<string,vector<int>> producers;
    int machines=0,area=0;
    int64_t ports=0;
    for(int i=0;i<int(rows.size());++i){
        const auto& row=rows[i];
        int n=row.at("count"),side=row.at("size").at(0);
        machines+=n;
        area+=n*side*side;
        ports+=int64_t(n)*(row.at("ports").size()+row.contains("fuel"));
        for(auto& pin:row.at("ports"))if(pin.at("side")=="out")
            producers[str(pin.at("net"))].push_back(i);
    }
    int edges=0;
    vector<int> seen(rows.size(),-1);
    for(int i=0;i<int(rows.size());++i){
        auto consume=[&](const J& pin){
            for(int src:producers[str(pin.at("net"))])if(src!=i&&seen[src]!=i){
                seen[src]=i;
                ++edges;
            }
        };
        for(auto& pin:rows[i].at("ports"))if(pin.at("side")=="in")consume(pin);
        if(rows[i].contains("fuel"))consume(rows[i].at("fuel"));
    }
    return {{"steps",rows.size()},{"nets",ir.at("nets").size()},{"edges",edges},
            {"machines",machines},{"machine_limit",machineLimit},{"machine_ports",ports},{"machine_area",area}};
}
J prepareForm(const J& ir,const Catalog& catalog){
    J form=catalog.describe(ir),settings=J::object();
    // Describe the actual set, including research configurations with
    // non-contiguous rings. "reach" is still the prototype default.
    for(auto& arm:form.at("options").at("arms"))if(arm.contains("vectors")){
        const auto& v=arm.at("vectors");
        vector<int> rings;
        int r=0,points=0;
        for(auto key:{"short","long","extended"}){
            ++r;
            if(v.at(key)!=true)continue;
            rings.push_back(r);
            points+=4+(v.at("diagonal")==true?4:0)+(v.at("free")==true?8*(r-1):0);
        }
        string range=to_string(rings.front());
        if(rings.size()>1)range+=(rings==vector<int>{1,3}?"、":"–")+to_string(rings.back());
        arm["adjustment"]=range+" 格 · "+to_string(points)+" 个格点";
    }
    form["graph"]=graphSize(ir);
    if(ir.contains("accumulation"))form["accumulation"]=ir.at("accumulation");
    auto rules=retention::derive(ir);
    bool protectFluid=retention::uses(rules,true);
    for(auto& [key,r]:rules)if(r.exported)
        form["outlet_rules"][key]={{"kind",r.fluid?"fluid":"item"},{"first",r.first},{"cycle",r.cycle},
                                   {"automatic",r.automatic()},{"margin",r.margin},{"working",r.working}};
    if(ir.contains("startup")){
        form["startup"]=ir.at("startup");
        auto guards=liquidGuards(ir);
        if(!guards.empty()){
            form["liquid_guards"]=move(guards);
            protectFluid=true;
        }
    }
    for(auto name:controls)if(ir.contains(name))settings[name]=ir.at(name);
    if(!settings.contains("adjustable")&&ranges::any_of(form.at("options").at("arms"),[](const J& a){return a.contains("vectors");}))
        settings["adjustable"]=true;
    J cfg=searchSettings(ir);
    if(!cfg.contains("shape"))cfg["shape"]="auto";
    if(!cfg.contains("guide"))cfg["guide"]="off";
    settings["optimization"]=cfg;
    auto& allowed=settings["allowed_devices"];
    if(allowed.is_null())allowed=J::object();
    for(auto& [k,v]:form.at("defaults").items()){
        bool needed=k=="chests"?ir.at("delivery")=="chest":k=="tanks"?ir.contains("reserves")||needsCharge(ir,"fluid")||protectFluid:
                    one(k,{"pipes","buried_pipes"})?form.at("fluids")==true:true;
        if(!needed){allowed.erase(k);continue;}
        if(allowed.contains(k))continue;
        J names=J::array();
        for(auto& option:form.at("options").at(k))if(ranges::find(v,option.at("name"))!=v.end())names.push_back(option.at("name"));
        allowed[k]=move(names);
    }
    J consumers=J::object(),supplies=J::object(),targets=J::object(),steps=J::array();
    for(auto& [k,n]:ir.at("nets").items()){
        if(n.at("supply")>0)supplies[k]=n;
        if(n.at("demand")>0)targets[k]=n.at("demand");
        if(n.contains("surplus"))form["surplus"][k]=n.at("surplus");
    }
    for(auto& m:ir.at("modules")){
        J step={{"id",m.at("id")},{"recipe",m.at("recipe")},{"count",m.at("count")},{"ordinal",steps.size()+1}};
        for(auto& pin:m.at("ports")){
            string k=str(pin.at("net"));
            if(pin.at("side")=="in"&&ir.at("nets").at(k).at("kind")=="fluid")consumers[k].push_back(step);
        }
        step["machine"]=m.at("machine");step["crafts"]=m.at("crafts");step["upgrades"]=m.at("upgrades");
        step["ports"]=m.at("ports");
        if(m.contains("fuel"))step["fuel"]=m.at("fuel");
        if(m.contains("beacon"))step["beacon"]=m.at("beacon");
        steps.push_back(move(step));
    }
    form.update(J{{"settings",settings},{"consumers",consumers},{"supplies",supplies},{"targets",targets},
                  {"name",ir.at("name")},{"planet",ir.at("planet")},{"steps",steps},{"base",ir.at("mods").at("base")}});
    return form;
}
J apply(const J& ir,const J& settings){
    keys(settings,controls,"编译设置");
    for(auto required:{"limit","fixed_machines","delivery","regulation","input_layout","input_tier","allowed_devices","optimization"})
        ensure(settings.contains(required),string("未确认编译设置 ")+required);
    J result=ir;
    for(auto k:controls)result.erase(string(k));
    result.update(settings);
    if(!result.contains("packing"))result["packing"]=result.at("regulation")=="quota"?"standard":"topology";
    protectLiquids(result);
    validate(result);
    return result;
}
}
