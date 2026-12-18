#include <fcc/model.hpp>
#include <fcc/model/beacons.hpp>
#include <fcc/model/probability.hpp>
#include <thread>

namespace fcc {
namespace {
constexpr int machineLimit=4096;
constexpr initializer_list<string_view> controls={"limit","fixed_machines","optimize_beacons","delivery","surplus_output","outlet_reserves","regulation","signals",
    "input_layout","input_tier","input_rules","input_limits","allowed_devices","adjustable","startup_mode","reserves","optimization","freshness",
    "reliability","risk_horizon"};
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
    auto type=m.value("machine_type","assembling-machine");
    ensure(!str(m.at("machine")).empty()&&one(type,{"assembling-machine","furnace","generator","boiler","lab","container"}),
           "无效的机器类型 "+key);
    if(m.contains("electric"))ensure(m.at("electric").is_boolean()&&m.at("electric")==(!burner&&type!="container"),"能源与燃料不符 "+key);
    ensure(burner||!one(str(m.at("machine")),{"steel-furnace","stone-furnace"}),"燃烧炉缺少燃料 "+key);
    auto& size=m.at("size");
    ensure(size.is_array()&&size.size()==2,"设备尺寸无效 "+key);
    number(size.at(0),type=="container"?1:2,7,key);
    number(size.at(1),type=="container"?1:2,7,key);
    bool thermal=one(type,{"boiler","generator"});
    ensure(thermal||size.at(0)==size.at(1),"设备尺寸无效 "+key);
    if(thermal)ensure((type=="boiler")==burner&&!m.contains("beacon")&&m.at("upgrades").empty()&&m.at("bonus")==0,
                      "热力设备的燃料或插件与实测不符 "+key);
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
static J graphSize(const J& ir);
static int rowLimit(const J& ir){
    map<pair<string,string>,int> groups;
    int longest=1;
    for(auto& m:ir.at("modules")){
        auto& n=groups[{str(m.at("machine")),str(m.at("recipe"))}];
        n+=m.at("count").get<int>();
        longest=max(longest,n);
    }
    return min(32,longest);
}
J searchSettings(const J& ir){
    J c=ir.value("optimization",J::object());
    keys(c,{"seed","islands","rounds","samples","workers","passes","max_area","feedback","shape","guide",
            "mode","intensity","auto_workers","auto_limit"},"搜索参数");
    c["mode"]=c.value("mode","manual");
    c["intensity"]=c.value("intensity","standard");
    ensure(one(str(c.at("mode")),{"auto","manual"})&&one(str(c.at("intensity")),{"quick","standard","fine"}),"无效的搜索模式或编译强度");
    for(auto field:{"auto_workers","auto_limit"})c[field]=c.value(field,false);
    for(auto r:budgets)c[r.name]=c.contains(r.name)?number(c.at(r.name),r.lo,r.hi,r.name):r.initial;
    if(c.at("mode")=="auto"){
        auto g=graphSize(ir);
        auto& freedom=g.at("freedom");auto& constraints=g.at("constraints");
        bool small=g.at("machines")==1&&g.at("machine_ports")<=2&&freedom.at("equipment")==0&&freedom.at("beacons")==0;
        bool coupled=constraints.at("return_materials")>0||constraints.at("shared_inputs")>0||
                     constraints.at("max_inputs")>2||constraints.at("fixed_edges")>0;
        bool wide=freedom.at("equipment")>0||freedom.at("beacons")>0||freedom.at("groupable_rows")>2;
        int starts=small?1:wide&&!coupled?4:2;
        int budget=c.at("intensity")=="quick"?32:c.at("intensity")=="fine"?256:128;
        c["budget"]=budget;
        int depth=small?8:coupled?32:16;
        c["islands"]=starts;
        c["passes"]=min(depth,budget/(2*starts));
        c["rounds"]=budget<=2*starts*depth?1:2;
        c["samples"]=2;
    }
    if(c.at("auto_workers")==true)c["workers"]=clamp(int(thread::hardware_concurrency()),1,min(16,c.at("islands").get<int>()));
    if(c.contains("max_area"))number(c.at("max_area"),1,300000,"面积上限");
    c["feedback"]=c.value("feedback",true);
    ensure(one(c.value("shape","auto"),{"auto","tall","portrait","square","landscape","wide"}),"无效厂区外形");
    ensure(one(c.value("guide","off"),{"off","cpu","cuda"}),"未知寻路后端");
    return c;
}
void validate(const J& ir){
    keys(ir,{"schema","space","name","mods","planet","modules","nets","objectives","packing","limit","construction","input_tier",
             "input_layout","input_rules","input_limits","delivery","surplus_output","outlet_reserves","regulation","signals","reserves","fixed_machines","optimize_beacons",
             "search","optimization","logistics","hardware","allowed_devices","adjustable","startup","startup_mode","accumulation","freshness",
             "reliability","risk_horizon"},"生产 IR");
    ensure(ir.at("schema")=="factorycc.production.v1"&&ir.at("space")=="free"&&ir.at("search")=="joint"&&
           ir.value("logistics","auto")=="auto","需要联合编译的生产 IR");
    ensure(ir.at("name").is_string()&&ir.at("fixed_machines").is_boolean(),"缺少名称或机器约束");
    ensure(!ir.contains("optimize_beacons")||ir.at("optimize_beacons").is_boolean(),"插件塔自动优化开关无效");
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
    map<string,double> objectives;
    if(ir.contains("objectives")){
        ensure(ir.at("objectives").is_object()&&!ir.at("objectives").empty(),"设备交付目标无效");
        for(auto& [k,q]:ir.at("objectives").items()){
            ensure(serviceKey(k)&&!nets.contains(k),"未知或重复的设备交付目标 "+k);
            objectives[k]=positive(q,k);
        }
    }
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
        if(v.contains("spoil")){
            auto& life=v.at("spoil");
            keys(life,{"ticks","result","result_stack","trigger"},"易腐物料 "+k);
            ensure(!fluid&&life.at("trigger").is_boolean(),"无效的过期行为 "+k);
            number(life.at("ticks"),1,INT_MAX,"保质期 "+k);
            if(life.contains("result")){
                ensure(!str(life.at("result")).empty()&&life.at("result")!=k,"腐烂去向无效 "+k);
                number(life.at("result_stack"),1,1000000,"过期产物堆叠数 "+k);
            }
            if(life.at("trigger")==true)
                throw Issue("SPOIL_TRIGGER","物料 "+k+" 过期会触发事件，不能按普通腐烂物清理。");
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
    if(!outputs&&objectives.empty())throw Issue("IR_NO_DEMAND","生产 IR 中没有对外输出。请为至少一种成品设置大于零的每秒需求量（nets 中的 demand）。");
    if(ir.contains("freshness")){
        ensure(ir.at("freshness").is_object(),"入口新鲜度必须逐项声明");
        for(auto& [k,v]:ir.at("freshness").items())
            ensure(nets.contains(k)&&nets.at(k).contains("spoil")&&nets.at(k).at("supply")>0&&
                   positive(v,k+" 入口新鲜度")<=1,"仅外供易腐物料可设置入口新鲜度，范围为 (0, 1] "+k);
    }
    if(!outputs)ensure(ir.at("delivery")=="belt"&&ir.value("regulation","off")=="off","设备直接交付目标不适用入箱与末端限产");
    if(ir.contains("input_limits")){
        ensure(ir.at("input_limits").is_object(),"原料限额必须按物料声明");
        for(auto& [k,v]:ir.at("input_limits").items()){
            ensure(delta.contains(k)&&delta.at(k)>0,"只能为外部原料设置限额 "+k);
            double limit=positive(v,k+" 的每秒进料上限");
            // A different measured productivity can reduce this draw. Check
            // every installed choice against the limit after rebalancing.
            ensure(ir.at("fixed_machines")==false||rates::atMost(delta.at(k),limit),"原料限额低于固定计划用量 "+k);
        }
    }
    bool stochastic=false;
    set<string> emitters;
    for(auto& line:ir.at("modules"))if(line.contains("beacon"))emitters.insert(str(line.at("id")));
    int total=0;
    for(auto& m:ir.at("modules")){
        string id=str(m.at("id"));
        ensure(!id.empty()&&ids.insert(id).second&&!str(m.at("recipe")).empty(),"缺失或重复的工序 "+id);
        int count=number(m.at("count"),1,machineLimit,id);
        total+=count;
        ensure(total<=machineLimit,"生产清单超过 "+to_string(machineLimit)+" 台设备");
        double crafts=positive(m.at("crafts"),id),cycle=positive(m.at("cycle"),id);
        machine(m,id,m.contains("fuel"));
        auto type=m.value("machine_type","assembling-machine");
        if(type=="container"){
            auto& ports=m.at("ports");
            ensure(!m.contains("fuel")&&!m.contains("beacon")&&m.at("upgrades").empty()&&m.at("bonus")==0&&m.at("watts")==0&&
                   ports.size()==2&&ports[0].at("side")=="in"&&ports[1].at("side")=="out"&&
                   ports[0].at("amount")==1&&ports[1].at("amount")==1,"容器转化要求一进一出 "+id);
            auto k=str(ports[0].at("net"));auto& n=nets.at(k);
            ensure(m.at("recipe")=="impostor-spoiling-"+k&&n.contains("spoil")&&
                   n.at("spoil").value("result","")==str(ports[1].at("net"))&&
                   nearly(cycle*n.at("stack_size").get<double>()*60,n.at("spoil").at("ticks")),"容器转化与过期结果不符 "+id);
        }
        ensure(m.contains("service")==one(type,{"generator","lab"}),"设备与交付方式不匹配 "+id);
        if(m.contains("service")){
            auto& v=m.at("service");
            auto key=str(v.at("key"));
            ensure(objectives.contains(key),"缺少设备交付目标 "+key);
            if(type=="generator")ensure(key=="custom-electric-power"&&m.at("recipe")=="impostor-electricity"&&
                   m.at("ports").is_array()&&m.at("ports").size()==1&&m.at("ports")[0].at("side")=="in"&&
                   nets.at(str(m.at("ports")[0].at("net"))).at("kind")=="fluid","无效的蒸汽发电工序 "+id);
            else{
                int ticks=researchTicks(key);
                ensure(ticks&&nearly(cycle*60,ticks)&&nearly(v.at("amount"),1.+m.at("bonus").get<double>())&&
                       m.value("electric",false)&&str(m.at("recipe")).starts_with("impostor-research-")&&
                       ranges::all_of(m.at("ports"),[&](auto& pin){
                           return pin.at("side")=="in"&&nets.at(str(pin.at("net"))).at("kind")=="item";
                       }),"研究周期、科技包或研究生产力与目标不符 "+id);
            }
            objectives.at(key)-=positive(v.at("amount"),key)*crafts;
        }
        if(m.contains("exposure")){
            auto& records=m.at("exposure");
            ensure(records.is_array()&&m.value("electric",false)&&!m.contains("fuel"),"被动覆盖需要电力设备实测值 "+id);
            set<string> seen;
            for(auto& v:records){
                keys(v,{"sources","speed","watts"},"混合覆盖");
                auto& sources=v.at("sources");
                ensure(sources.is_object()&&!sources.empty()&&seen.insert(sources.dump()).second,"重复或空的插件塔组合 "+id);
                int hits=0;
                for(auto& [source,n]:sources.items()){
                    ensure(emitters.contains(source),"未声明的插件塔来源 "+source);
                    hits+=number(n,1,256,id);
                    ensure(hits<=256,"插件塔覆盖超出范围 "+id);
                }
                positive(v.at("speed"),id);positive(v.at("watts"),id,true);
            }
        }
        // A resizable request supplies a starting count. The installed IR
        // is always validated as fixed, including on independent replay.
        ensure(ir.at("fixed_machines")==false||rates::atMost(crafts,count*(m.at("speed").get<double>()/cycle)),
               "设备产能低于计划 "+id);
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
            if(p.contains("freshness")){
                auto& rule=p.at("freshness");
                keys(rule,{"percent_spoiled","always_fresh","reset_freshness_on_craft"},"新鲜度继承 "+k);
                ensure(side=="out"&&nets.at(k).contains("spoil")&&
                       positive(rule.value("percent_spoiled",0.),k,true)<1,"产物初始腐烂比例无效 "+k);
                for(auto field:{"always_fresh","reset_freshness_on_craft"})
                    if(rule.contains(field))ensure(rule.at(field).is_boolean(),"新鲜度重置规则无效 "+k);
            }
            if(p.contains("exempt"))ensure(side=="out"&&positive(p.at("exempt"),k,true)<=q,"产能豁免量无效 "+k);
            if(p.contains("variable_amount"))ensure(side=="out"&&p.at("variable_amount")==true,
                                                    "随机产量标记无效 "+k);
            if(p.contains("probability"))ensure(side=="out"&&positive(p.at("probability"),k)<1,"产出概率无效 "+k);
            if(probability::randomPin(p)||p.contains("draws")){
                ensure(side=="out"&&probability::randomPin(p),"仅随机产物可以声明单次分布 "+k);
                probability::validate(p,m.value("bonus",0.));
                stochastic=true;
            }
            if(side=="in"&&nets.at(k).at("kind")=="fluid")consumers[k].insert(id);
            delta[k]+=(side=="out"?q:-q)*crafts;used.insert(k);
        }
        if(m.contains("fuel")){
            auto& f=m.at("fuel");string k=str(f.at("net"));
            ensure(nets.at(k).at("kind")=="item"&&(!pins.contains({"out",k})||ir.at("delivery")=="chest"),"无效的燃料 "+k);
            delta[k]-=positive(f.at("amount"),k)*crafts;used.insert(k);
        }
    }
    ensure(stochastic==ir.contains("risk_horizon"),"仅概率配方需填写库存风险评估时长");
    if(stochastic)number(ir.at("risk_horizon"),1,86400,"库存评估秒数");
    ensure(ir.contains("reliability")==ir.contains("accumulation"),"冷启动概率只适用于自动积累启动原料");
    if(ir.contains("reliability")){
        double target=probability::reliability(ir);
        for(auto& v:ir.at("accumulation")){
            J check=v;probability::sizeBuffer(check,target);
            ensure(v==check,"启动缓冲与设定的概率不符");
        }
    }
    for(auto& [k,v]:nets.items())ensure(used.contains(k)&&nearly(delta.at(k),v.at("demand"),1.e-5),"生产 IR 物料不守恒 "+k);
    for(auto& [k,q]:objectives)ensure(nearly(q,0.,1.e-5),"设备交付量与目标不一致 "+k);
    if(ir.contains("outlet_reserves")){
        auto& thresholds=ir.at("outlet_reserves");
        ensure(thresholds.is_object(),"外排保留量必须按物料填写");
        for(auto& [key,q]:thresholds.items())number(q,1,1000000000,"外排保留量 "+key);
        auto rules=retention::derive(ir);
        for(auto& [key,q]:thresholds.items())
            ensure(rules.contains(key)&&rules.at(key).exported,"该物料没有共用的厂内消耗和对外输出 "+key);
    }
    auto mode=ir.value("signals","auto");
    ensure(one(mode,{"none","minimal","auto","strong"}),"信号网络强度无效");
    if(mode=="none"){
        ensure(ir.value("regulation","off")=="off","无信号模式不能启用末端限产");
        ensure(!ir.contains("reserves"),"无信号模式不能控制库存保留量");
        if(ir.contains("startup"))for(auto& charge:ir.at("startup")){
            ensure(charge.at("kind")!="fluid","启动液需要信号控制停泵 "+str(charge.at("material")));
            ensure(ir.value("startup_mode","manual")!="request","启动申请箱需要信号控制一次性投料");
        }
        auto stock=retention::derive(ir);
        if(!stock.empty())throw invalid_argument("无信号模式无法保证回流与外排的库存优先级 "+stock.begin()->first);
    }
    directions(ir);reserves(ir,consumers);searchSettings(ir);
}
// Count dependencies on the solved plan, before any optional resizing.
// A pair sharing several materials is one dependency. Self-recycling adds
// physical ports but no dependency on a different recipe row.
static J graphSize(const J& ir){
    const auto& rows=ir.at("modules");
    map<string,vector<int>> producers;
    int machines=0,area=0,groupable=0,equipment=0,towers=0,fluids=0,maxInputs=0;
    map<string,int> consumers;
    int64_t ports=0;
    for(int i=0;i<int(rows.size());++i){
        const auto& row=rows[i];
        int n=row.at("count"),side=row.at("size").at(0);
        machines+=n;
        area+=n*side*row.at("size").at(1).get<int>();
        ports+=int64_t(n)*(row.at("ports").size()+row.contains("fuel"));
        if(n>1)++groupable;
        if(row.contains("equipment")&&!ir.at("fixed_machines").get<bool>())equipment+=int(row.at("equipment").size());
        if(row.contains("beacon")&&ir.value("optimize_beacons",true))++towers;
        set<string> inputs;
        if(row.contains("fuel"))inputs.insert(str(row.at("fuel").at("net")));
        for(auto& pin:row.at("ports")){
            auto k=str(pin.at("net"));
            if(ir.at("nets").at(k).at("kind")=="fluid")fluids+=n;
            if(pin.at("side")=="out")producers[k].push_back(i);
            else inputs.insert(k);
        }
        for(auto& k:inputs)++consumers[k];
        maxInputs=max(maxInputs,int(inputs.size()));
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
    auto shared=ranges::count_if(consumers,[](auto& entry){return entry.second>1;});
    return {{"steps",rows.size()},{"nets",ir.at("nets").size()},{"edges",edges},
            {"freedom",{{"groupable_rows",groupable},{"beacons",towers},{"equipment",equipment}}},
            {"constraints",{{"fluid_ports",fluids},{"max_inputs",maxInputs},{"shared_inputs",shared},
                {"return_materials",retention::circulation(ir).size()},{"fixed_edges",ir.contains("input_rules")?ir.at("input_rules").size():0},
                {"signal_mode",ir.value("signals","auto")}}},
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
    if(ir.contains("objectives"))form["objectives"]=ir.at("objectives");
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
    if(beacons::available(ir))settings["optimize_beacons"]=ir.value("optimize_beacons",true);
    else settings.erase("optimize_beacons");
    if(!settings.contains("adjustable")&&ranges::any_of(form.at("options").at("arms"),[](const J& a){return a.contains("vectors");}))
        settings["adjustable"]=true;
    J cfg=searchSettings(ir);
    cfg.erase("budget");
    if(!cfg.contains("shape"))cfg["shape"]="auto";
    if(!cfg.contains("guide"))cfg["guide"]="off";
    settings["optimization"]=cfg;
    if(cfg.at("auto_limit")==true)settings["limit"]=rowLimit(ir);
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
        if(n.contains("spoil"))form["perishable"][k]=n.at("spoil");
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
        if(m.contains("service"))step["service"]=m.at("service");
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
    for(auto required:{"fixed_machines","delivery","regulation","input_layout","input_tier","allowed_devices","optimization"})
        ensure(settings.contains(required),string("未确认编译设置 ")+required);
    J result=ir;
    for(auto k:controls)if(k!="input_limits"&&k!="optimize_beacons")result.erase(string(k));
    result.update(settings);
    if(result.contains("accumulation"))
        for(auto& v:result.at("accumulation"))probability::sizeBuffer(v,probability::reliability(result));
    if(result.at("optimization").value("auto_limit",false))result["limit"]=rowLimit(result);
    else ensure(result.contains("limit"),"请填写每组机器上限");
    if(result.contains("input_limits")&&result.at("input_limits")==J::object())result.erase("input_limits");
    if(!result.contains("packing"))result["packing"]=result.at("regulation")=="quota"?"standard":"topology";
    protectLiquids(result);
    validate(result);
    return result;
}
}
