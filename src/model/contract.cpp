#include <fcc/language.hpp>
#include <fcc/model.hpp>
#include <fcc/model/beacons.hpp>
#include <fcc/model/geometry.hpp>
#include <fcc/model/pipeline.hpp>
#include <fcc/model/probability.hpp>
#include <fcc/model/production.hpp>
#include "quality.hpp"
#include <thread>
#include <format>

namespace fcc {
namespace {
constexpr int machineLimit=4096;
constexpr initializer_list<string_view> controls={"limit","fixed_machines","optimize_beacons","delivery","surplus_output","outlet_reserves","regulation","signals",
    "input_layout","input_speed","input_rules","input_limits","allowed_devices","adjustable","startup_mode","reserves","optimization","freshness",
    "reliability","risk_horizon","production_horizon","space_preference","tile_work","inventory_recovery","planet","stack_multipliers","belt_stacks","material_qualities","sort_qualities"};
struct Range {const char* name;int initial,lo,hi;};
constexpr Range budgets[]={{"seed",0,0,INT_MAX},{"islands",2,1,64},{"rounds",1,0,32},
    {"samples",2,2,32},{"workers",2,1,16},{"passes",32,1,512}};
double positive(const J& v,const string& field,bool zero=false){
    ensure(v.is_number()&&(zero?v>=0:v>0)&&isfinite(v.get<double>()),fcc::tr("无效参数 ","Invalid option: ")+field);
    return v.get<double>();
}
void checkModules(const J& m,const string& key){
    ensure(m.at("upgrades").is_array(),fcc::tr("插件必须逐项声明 ","List each module separately: ")+key);
    set<pair<string,string>> used;
    int64_t sum=0;
    for(auto& u:m.at("upgrades")){
        string name=str(u.at("name")),quality=str(u.at("quality"));
        ensure(!name.empty()&&!quality.empty()&&used.emplace(name,quality).second,fcc::tr("插件重复或缺少名称、品质 ","Duplicate module or missing name or quality: ")+key);
        sum+=number(u.at("count"),1,65535,key);
    }
    if(sum)number(m.at("inventory"),1,INT_MAX,fcc::tr("插件库存 ","Module count: ")+key);
    ensure(sum<=65535&&(!m.contains("module_slots")||sum<=number(m.at("module_slots"),0,INT_MAX,key)),fcc::tr("插件超出槽位 ","Modules exceed available slots: ")+key);
}
void machine(const J& m,const string& key,bool burner,bool fluid){
    auto type=m.value("machine_type","assembling-machine");
    const bool pad=type=="cargo-landing-pad";
    if(m.contains("quality"))ensure(!str(m.at("quality")).empty(),fcc::tr("缺少设备品质 ","Missing machine quality: ")+key);
    ensure(!str(m.at("machine")).empty()&&one(type,{"assembling-machine","furnace","generator","boiler","lab","container","rocket-silo","cargo-landing-pad"}),
           fcc::tr("无效的机器类型 ","Invalid machine type: ")+key);
    bool heated=m.contains("heat");
    if(m.contains("electric"))ensure(m.at("electric").is_boolean()&&m.at("electric")==(!burner&&!heated&&type!="container"&&!pad),fcc::tr("能源与燃料不符 ","Energy source and fuel disagree: ")+key);
    if(m.contains("circuit_reach"))positive(m.at("circuit_reach"),key,true);
    if(m.contains("recipe_finished"))ensure(m.at("recipe_finished").is_boolean(),fcc::tr("完工信号能力无效 ","Invalid completion signal capability for ")+key);
    auto& size=m.at("size");
    ensure(size.is_array()&&size.size()==2,fcc::tr("设备尺寸无效 ","Invalid equipment dimensions: ")+key);
    for(auto& side:size)number(side,1,geometry::axisLimit,key);
    ensure(geometry::fits(size.at(0),size.at(1)),fcc::tr("设备占地超过布线网格 ","Machine footprint exceeds routing grid: ")+key);
    ensure(m.contains("silo")==bool(type=="rocket-silo")&&m.contains("landing")==pad,fcc::tr("发射井工序缺少实测参数 ","Mismatched rocket silo parameters: ")+key);
    bool thermal=one(type,{"boiler","generator"});
    if(m.contains("ejection")){
        const auto& at=m.at("ejection");
        ensure(type=="furnace"&&at.is_array()&&at.size()==2&&at[1]==-1&&at[0].is_number_integer()&&
               at[0]>=0&&at[0]<size[0]&&!burner,fcc::tr("自动出料位置与设备不符 ","Invalid automatic discharge position for ")+key);
    }
    if(heated){
        auto& h=m.at("heat");
        keys(h,{"x","y","direction","minimum","maximum","transfer","specific_heat","gradient"},key);
        int x=number(h.at("x"),0,size.at(0).get<int>()-1,key),y=number(h.at("y"),0,size.at(1).get<int>()-1,key);
        int d=number(h.at("direction"),0,12,key);
        ensure(type=="boiler"&&!burner&&m.value("electric",true)==false&&
               ((d==0&&y==0)||(d==4&&x+1==size.at(0))||(d==8&&y+1==size.at(1))||(d==12&&x==0))&&
               positive(h.at("minimum"),key,true)<positive(h.at("maximum"),key)&&
               positive(h.at("specific_heat"),key)>0&&positive(h.at("gradient"),key,true)>=0&&
               positive(h.at("transfer"),key)>=positive(m.at("watts"),key),
               fcc::tr("换热器的热力接口或热功率无效 ","Invalid heat connection or duty for ")+key);
    }
    if(thermal)ensure((type=="boiler")==bool(burner||heated)&&!m.contains("beacon")&&m.at("upgrades").empty()&&m.at("bonus")==0,
                      fcc::tr("热力设备的燃料或插件与实测不符 ","Thermal equipment fuel or modules differ from measurements: ")+key);
    positive(m.at("speed"),key);positive(m.at("watts"),key,true);positive(m.at("bonus"),key,true);
    if(fluid&&(!m.contains("fluid_ports")||!m.at("fluid_ports").is_array()||m.at("fluid_ports").empty()))
        PipelineBox::missing(m.at("machine"),"fluid_ports");
    ensure(m.at("fluid_ports").is_array()||(m.at("fluid_ports").is_object()&&m.at("fluid_ports").empty()),fcc::tr("流体接口格式不符 ","Invalid fluid port format: ")+key);
    for(auto& socket:m.at("fluid_ports")){
        if(fluid)PipelineBox::socket(socket,m.at("machine"));
        number(socket.at("direction"),0,15,key);
        for(auto k:{"x","y"})ensure(socket.at(k).is_number()&&abs(socket.at(k).get<double>())<256,fcc::tr("管口位置无效 ","Invalid port position: ")+key);
    }
    checkModules(m,key);
    if(m.contains("beacon")){
        const auto& b=m.at("beacon");
        keys(b,{"name","quality","count","size","radius","watts","inventory","module_slots","upgrades","profile"},fcc::tr("插件塔","Beacon"));
        ensure(!str(b.at("name")).empty()&&!str(b.at("quality")).empty(),fcc::tr("缺少插件塔型号或品质 ","Missing beacon type or quality: ")+key);
        number(b.at("count"),1,256,fcc::tr("每台覆盖塔数 ","Beacons per machine: ")+key);
        number(b.at("radius"),1,64,fcc::tr("插件塔范围 ","Beacon range: ")+key);
        auto& dims=b.at("size");
        number(dims.at(0),1,32,key);
        ensure(dims.size()==2&&dims.at(0)==dims.at(1),fcc::tr("需要方形插件塔 ","Expected a square beacon: ")+key);
        positive(b.at("watts"),key,true);
        checkModules(b,key+fcc::tr(" 插件塔"," beacon"));
        if(b.contains("profile")){
            auto& profile=b.at("profile");
            ensure(m.value("electric",false)&&!m.contains("fuel")&&profile.is_array()&&profile.size()<=257,
                   fcc::tr("插件塔覆盖测量与供能方式不符 ","Beacon coverage measurements disagree with the energy source: ")+key);
            bool found=false;
            int previous=-1;
            for(auto& v:profile){
                keys(v,{"count","speed","watts"},fcc::tr("插件塔测量","Beacon measurements"));
                int n=number(v.at("count"),0,256,key);
                ensure(n>previous,fcc::tr("覆盖测量需按数量严格递增 ","Coverage measurements must be in strictly increasing order: ")+key);
                previous=n;
                positive(v.at("speed"),key);positive(v.at("watts"),key,true);
                if(n==b.at("count"))found=nearly(v.at("speed"),m.at("speed"),1.e-8)&&nearly(v.at("watts"),m.at("watts"),1.e-8);
            }
            ensure(found,fcc::tr("插件塔测量缺少与计划一致的速度和功率 ","Beacon measurements lack the planned speed and power: ")+key);
        }
    }
}
void directions(const J& ir){
    if(!ir.contains("input_rules"))return;
    const J& rules=ir.at("input_rules");
    ensure(rules.is_object(),fcc::tr("请按物料指定入口","Specify inlets by material"));
    set<bool> axis;
    for(auto& [item,r]:rules.items()){
        keys(r,{"edge","through"},fcc::tr("入口 ","Inlet ")+item);
        ensure(ir.at("nets").contains(item)&&ir.at("nets").at(item).at("supply")>0,fcc::tr("非外部原料 ","Not an external input: ")+item);
        string edge=str(r.at("edge"));
        ensure(one(edge,{"left","right","top","bottom"}),fcc::tr("无效的进料方向 ","Invalid feed direction: ")+item);
        if(r.value("through",false)){
            ensure(ir.at("nets").at(item).at("kind")=="item",fcc::tr("仅物品带可以贯通 ","Only item belts support through routing: ")+item);
            axis.insert(one(edge,{"top","bottom"}));
        }
    }
    ensure(axis.size()<=1,fcc::tr("贯通带需要沿同一拼接轴","Through belts must share one tiling axis"));
    for(auto& [item,r]:rules.items())if(!r.value("through",false))
        ensure(!axis.contains(one(str(r.at("edge")),{"top","bottom"})),fcc::tr("拼接会挡住入口 ","Tiling would block inlet ")+item);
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
        ensure(minimum<=INT_MAX,fcc::tr("回路与同时取液量超出库存读数范围 ","Loop inventory and simultaneous withdrawals exceed the signal range for ")+key);
        guards.push_back({{"fluid",key},{"minimum",int(minimum)},{"consumers",move(users)}});
    }
    return guards;
}
void protectLiquids(J& ir){
    for(auto& guard:liquidGuards(ir)){
        auto& rules=ir["reserves"];
        if(rules.is_null())rules=J::array();
        ensure(rules.is_array(),fcc::tr("库存规则格式错误","Invalid inventory rule format"));
        auto it=ranges::find_if(rules,[&](const J& r){return r.at("fluid")==guard.at("fluid");});
        if(it==rules.end()){rules.push_back(guard);continue;}
        auto key=str(guard.at("fluid"));
        auto& users=guard.at("consumers");
        for(auto& id:it->at("consumers"))
            ensure(ranges::find(users,id)!=users.end(),fcc::tr("回流工序不能等待自身回流液 ","A return step cannot wait for its own fluid output: ")+key+" "+str(id));
        ensure(it->at("minimum")>=guard.at("minimum"),fcc::tr("液体回路至少保留 ","Minimum fluid reserve: ")+guard.at("minimum").dump()+" "+key);
        (*it)["consumers"]=users;
    }
}
void reserves(const J& ir,const map<string,set<string>>& consumers){
    if(!ir.contains("reserves"))return;
    ensure(ir.at("fixed_machines")==true,fcc::tr("库存调节需要固定计划中的机器清单","Inventory control requires a fixed machine list"));
    auto& rs=ir.at("reserves");
    ensure(rs.is_array()&&!rs.empty(),fcc::tr("请选择可消耗余量的工序","Choose steps that can consume the surplus"));
    set<string> used;
    for(auto& r:rs){
        keys(r,{"fluid","minimum","consumers"},fcc::tr("库存规则","Inventory rule"));
        auto k=str(r.at("fluid"));
        ensure(consumers.contains(k)&&used.insert(k).second,fcc::tr("流体重复或没有消费者 ","Duplicate fluid or no consumer: ")+k);
        number(r.at("minimum"),1,INT_MAX,fcc::tr("库存保留量","Inventory reserve"));
        ensure(r.at("consumers").is_array()&&!r.at("consumers").empty(),fcc::tr("请选择消耗余量的工序 ","Select steps to consume the surplus of ")+k);
        set<string> controlled;
        for(auto& key:r.at("consumers"))ensure(consumers.at(k).contains(str(key))&&controlled.insert(str(key)).second,
                                             fcc::tr("工序在此规则中重复或不消耗此流体 ","Duplicate step in this rule or no consumption of this fluid: ")+str(key));
    }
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
            "mode","intensity","auto_workers","auto_limit"},fcc::tr("搜索参数","Search settings"));
    c["mode"]=c.value("mode","manual");
    c["intensity"]=c.value("intensity","standard");
    ensure(one(str(c.at("mode")),{"auto","manual"})&&one(str(c.at("intensity")),{"quick","standard","fine"}),fcc::tr("无效的搜索模式或编译强度","Invalid search mode or intensity"));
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
        int budget=c.at("intensity")=="quick"?32:c.at("intensity")=="fine"?256:standardSearchTrials;
        c["budget"]=budget;
        // The normalized settings are also used for the preview. The
        // backend can cap the automatic reserve before the first trial.
        int doublings=0;
        for(auto n=g.at("machine_ports").get<int>();n>standardSearchTrials;n=(n+1)/2)++doublings;
        int depth=small?8:coupled?32:16;
        c["islands"]=starts;
        c["passes"]=min(depth,budget/(2*starts));
        c["rounds"]=budget<=2*starts*depth?1:2;
        c["samples"]=2;
        if(c.value("feedback",true)&&doublings)c["reserve_trials"]=doublings*c.at("passes").get<int>();
    }
    // Independent equipment assignments, replays and observation windows
    // can outnumber starts. Each stage caps this ceiling by its own jobs.
    if(c.at("auto_workers")==true)c["workers"]=clamp(int(thread::hardware_concurrency()),1,16);
    if(c.contains("max_area"))number(c.at("max_area"),1,geometry::gridCells,fcc::tr("面积上限","Area limit"));
    c["feedback"]=c.value("feedback",true);
    ensure(one(c.value("shape","auto"),{"auto","tall","portrait","square","landscape","wide"}),fcc::tr("无效厂区外形","Invalid factory shape"));
    ensure(one(c.value("guide","off"),{"off","cpu","cuda"}),fcc::tr("未知寻路后端","Unknown pathfinding backend"));
    return c;
}
void validate(const J& ir){
    keys(ir,{"schema","space","name","mods","planet","modules","nets","objectives","packing","limit","construction","input_speed",
             "input_layout","input_rules","input_limits","delivery","surplus_output","outlet_reserves","regulation","signals","reserves","fixed_machines","optimize_beacons",
             "search","optimization","logistics","hardware","allowed_devices","adjustable","startup","startup_mode","accumulation","freshness",
             "reliability","risk_horizon","production_horizon","space_preference","tile_work","inventory_recovery","grid_import","eligible_planets","heat","stack_multipliers","belt_stacks","material_qualities","sort_qualities"},fcc::tr("生产 IR","Production IR"));
    ensure(ir.at("schema")=="factorycc.production.v1"&&ir.at("space")=="free"&&ir.at("search")=="joint"&&
           ir.value("logistics","auto")=="auto",fcc::tr("需要联合编译的生产 IR","Expected production IR for joint compilation"));
    ensure(ir.at("name").is_string()&&ir.at("fixed_machines").is_boolean(),fcc::tr("缺少名称或机器约束","Missing name or machine constraints"));
    ensure(!ir.contains("optimize_beacons")||ir.at("optimize_beacons").is_boolean(),fcc::tr("插件塔自动优化开关无效","Invalid automatic beacon optimization switch"));
    if(ir.at("planet")=="platform")throw Issue(Outcome::Unsupported,"SPACE_PLATFORM",
        fcc::tr("当前仅支持地面工厂。","Only ground factories are supported."));
    auto world=str(ir.at("planet"));
    bool cold=ir.contains("hardware")&&ir.at("hardware").contains("worlds")&&
        ir.at("hardware").at("worlds").contains(world)&&ir.at("hardware").at("worlds").at(world).value("heating",false);
    double heat=0;
    if(ir.contains("heat")){
        auto& loads=ir.at("heat");
        keys(loads,{"process","heating"},fcc::tr("热负荷","Heat demand"));
        heat=positive(loads.at("process"),"heat",true);
        bool heating=positive(loads.at("heating"),"heating",true)>0;
        ensure((!heating||cold)&&(cold||heat>0)&&ir.contains("hardware")&&ir.at("hardware").contains("heat"),
               fcc::tr("热量与场地不符或缺少热管原型，请重新采集","Heat demand and surface disagree or pipe data is missing. Capture the plan again."));
        if(cold){
            auto& surface=ir.at("hardware").at("worlds").at(world);
            ensure(surface.contains("freezing")&&surface.at("freezing").is_number()&&isfinite(surface.at("freezing").get<double>()),
                   fcc::tr("缺少冻结温度，请重新采集","Missing freezing temperature. Capture the plan again."));
        }
        auto& heatingLoads=ir.at("hardware").at("heat").at("loads");
        ensure((heatingLoads.is_object()&&(!cold||!heatingLoads.empty()))||
               (!cold&&heatingLoads.is_array()&&heatingLoads.empty()),
               fcc::tr("无效的防冻热负荷","Invalid entity heating loads"));
        for(auto& [key,q]:heatingLoads.items())positive(q,key);
    }else ensure(!cold,fcc::tr("该地面需要防冻热量数据，请重新采集","This surface needs heating data. Capture the plan again."));
    if(ir.contains("eligible_planets")){
        const auto& eligible=ir.at("eligible_planets");
        ensure(eligible.is_array(),fcc::tr("星球列表格式无效","Invalid planet list"));
        if(ranges::find(eligible,ir.at("planet"))==eligible.end())
            throw Issue(Outcome::Infeasible,"PLANET_CONSTRAINT",
                        fcc::tr("所选星球不符合工序或设备条件","Selected planet does not meet recipe or equipment conditions"));
    }
    if(ir.contains("startup")){
        ensure(ir.at("fixed_machines")==true,fcc::tr("闭环初始投料需要固定 Planner 机数","An initial charge for a loop requires fixed Planner machine counts"));
        ensure(one(ir.value("startup_mode","manual"),{"manual","request"}),fcc::tr("启动箱类型无效","Invalid startup chest type"));
    }else ensure(!ir.contains("startup_mode"),fcc::tr("计划没有启动投料","This plan has no initial charge"));
    ensure(!ir.contains("adjustable")||ir.at("adjustable").is_boolean(),fcc::tr("可调机械臂开关无效","Invalid adjustable inserter setting"));
    ensure(one(str(ir.at("delivery")),{"belt","chest"})&&one(ir.value("regulation","off"),{"off","quota"})&&
           (ir.at("delivery")=="belt"||ir.value("regulation","off")=="off"),fcc::tr("限产仅适用于带式交付","Output limiting requires belt delivery"));
    ensure(one(ir.value("input_layout","distributed"),{"distributed","centralized","mixed"}),fcc::tr("未知入口排列","Unknown inlet arrangement"));
    number(ir.at("limit"),1,32,fcc::tr("机列上限","Machines per row"));
    if(ir.contains("input_speed"))positive(ir.at("input_speed"),fcc::tr("输入带速","Input belt speed"),true);
    auto& nets=ir.at("nets");
    ensure(nets.is_object()&&ir.at("modules").is_array()&&!ir.at("modules").empty(),fcc::tr("缺少工序或物料网络","Missing steps or material networks"));
    map<string,double> delta;
    map<string,set<string>> consumers;
    set<string> ids,used;
    bool outputs=false,hasSurplus=false;
    map<string,double> objectives;
    if(ir.contains("objectives")){
        ensure(ir.at("objectives").is_object()&&!ir.at("objectives").empty(),fcc::tr("设备交付目标无效","Invalid machine delivery target"));
        for(auto& [k,q]:ir.at("objectives").items()){
            ensure(serviceKey(k)&&!nets.contains(k),fcc::tr("未知或重复的设备交付目标 ","Unknown or duplicate machine delivery target: ")+k);
            objectives[k]=positive(q,k,k=="custom-electric-power");
            if(k=="custom-electric-power"){
                auto draw=plannedPowerLoad(ir);
                auto imported=positive(ir.value("grid_import",0.),k,true);
                ensure(!imported||(!objectives[k]&&imported<draw),fcc::tr("计划的进出电力不一致","Grid imports and exports are inconsistent"));
                objectives[k]+=draw-imported;
                ensure(objectives[k]>0,fcc::tr("缺少发电负载或净交付目标","Missing generation load or net export target"));
            }
        }
    }
    ensure(!ir.contains("grid_import")||objectives.contains("custom-electric-power"),fcc::tr("缺少厂内发电工序","Missing on-site generation"));
    const bool grouped=ir.contains("surplus_output");
    if(ir.contains("belt_stacks")){
        const auto& heights=ir.at("belt_stacks");
        ensure(heights.is_object(),fcc::tr("请按物品填写传送带堆叠层数","Specify belt stack heights by item"));
        for(auto& [key,height]:heights.items()){
            ensure(nets.contains(key)&&nets.at(key).at("kind")=="item",
                fcc::tr("传送带堆叠需要固体物品 ","Belt stacking requires a solid item: ")+key);
            number(height,1,255,fcc::tr("传送带堆叠层数","Belt stack height"));
        }
    }
    if(ir.contains("sort_qualities")){
        ensure(ir.at("sort_qualities").is_boolean(),fcc::tr("按品质分拣须为开关","Separate by quality must be a switch"));
        if(ir.at("sort_qualities")==true&&ir.at("delivery")!="belt")
            throw Issue(Outcome::Unsupported,"QUALITY_DELIVERY",
                fcc::tr("按品质分拣需要传送带交付。","Separating qualities requires belt delivery."));
    }
    if(ir.contains("stack_multipliers")){
        const auto& multipliers=ir.at("stack_multipliers");
        ensure(multipliers.is_object(),fcc::tr("请按物品填写堆叠倍数","Specify stack multipliers by item"));
        for(auto& [k,factor]:multipliers.items()){
            ensure(nets.contains(k)&&nets.at(k).contains("stack_size")&&nets.at(k).contains("stack_base"),
                fcc::tr("缺少物品的每格容量，请重新同步 ","Missing stack size. Sync the plan again: ")+k);
            const auto& item=nets.at(k);
            int measured=number(item.at("stack_size"),1,INT_MAX,fcc::tr("游戏每格容量","Game stack limit"));
            int base=number(item.at("stack_base"),1,INT_MAX,fcc::tr("堆叠基数","Base stack size"));
            double size=positive(factor,fcc::tr("堆叠倍数 ","Stack multiplier: ")+k)*base;
            if(!isfinite(size)||size>measured+1.e-8)throw Issue(Outcome::Infeasible,"STACK_LIMIT",
                localizedFormat("{} 每格 {} × {} 超过游戏实测上限 {}，请减小倍数或留空使用实测值。",
                    "{} requests {} × {} items per slot, above the game limit of {}. Reduce the multiplier or leave it blank.",
                    k,base,factor.get<double>(),measured),{{"item",k},{"base",base},{"multiplier",factor},{"measured",measured}});
            ensure(size>=1&&abs(size-round(size))<=1.e-8,
                fcc::tr("每格容量必须为正整数 ","Items per slot must be a positive integer: ")+k);
        }
    }
    if(grouped)ensure(one(str(ir.at("surplus_output")),{"top-right","bottom-right"}),fcc::tr("副产物出口位置无效","Invalid byproduct outlet position"));
    for(auto& [k,v]:nets.items()){
        bool fluid=v.at("kind")=="fluid";
        ensure(!k.empty()&&(fluid||v.at("kind")=="item"),fcc::tr("未知物料类型 ","Unknown material type: ")+k);
        if(v.contains("temperature"))ensure(fluid&&v.at("temperature").is_number(),fcc::tr("无效的流体温度 ","Invalid fluid temperature: ")+k);
        if(v.contains("prototype"))ensure(fluid&&v.contains("temperature")&&!str(v.at("prototype")).empty()&&
             k==std::format("{}|{}",str(v.at("prototype")),v.at("temperature").get<double>()),
             fcc::tr("温度管网与流体原型不符 ","Temperature network does not match the fluid prototype: ")+k);
        if(v.contains("stack_size")){
            ensure(!fluid,fcc::tr("流体不能设置物品堆叠数 ","Fluids cannot have an item stack size: ")+k);
            number(v.at("stack_size"),1,INT_MAX,fcc::tr("物品堆叠数 ","Item stack size: ")+k);
            if(v.contains("stack_base"))number(v.at("stack_base"),1,INT_MAX,fcc::tr("堆叠基数 ","Base stack size: ")+k);
        }
        if(v.contains("spoil")){
            auto& life=v.at("spoil");
            keys(life,{"ticks","result","result_stack","result_quality","trigger","hatch"},fcc::tr("易腐物料 ","Perishable material: ")+k);
            ensure(!fluid&&life.at("trigger").is_boolean(),fcc::tr("无效的过期行为 ","Invalid expiry behavior: ")+k);
            number(life.at("ticks"),1,INT_MAX,fcc::tr("保质期 ","Shelf life: ")+k);
            if(life.contains("result")){
                ensure(!str(life.at("result")).empty()&&life.at("result")!=k,fcc::tr("腐烂去向无效 ","Invalid spoil result: ")+k);
                number(life.at("result_stack"),1,1000000,fcc::tr("过期产物堆叠数 ","Spoil result stack size: ")+k);
            }
            if(life.contains("hatch")){
                auto& effect=life.at("hatch");
                keys(effect,{"entity","items_per_trigger"},k);
                ensure(life.at("trigger")==true&&!life.contains("result")&&!life.contains("result_stack")&&
                       !str(effect.at("entity")).empty(),fcc::tr("孵化与腐烂结果冲突 ","Conflicting hatch and spoil results for ")+k);
                number(effect.at("items_per_trigger"),1,INT_MAX,k);
            }else if(life.at("trigger")==true)
                throw Issue(Outcome::Unsupported,"SPOIL_TRIGGER",fcc::tr("物料 ","Material ")+k+fcc::tr(" 过期会触发事件，不能按普通腐烂物清理。"," triggers an event on expiry and cannot use normal spoilage removal."));
        }
        double supply=positive(v.at("supply"),k,true),demand=positive(v.at("demand"),k,true);
        ensure(!supply||!demand,fcc::tr("同一物料不能同时进出厂 ","A material cannot be both imported and exported: ")+k);
        if(v.contains("consumption_target")){
            ensure(supply>0&&nearly(supply,positive(v.at("consumption_target"),k),1.e-5),
                   fcc::tr("净消耗目标与进厂量不一致 ","Consumption target differs from external intake for ")+k);
            outputs=true;
        }
        if(v.contains("surplus")){
            ensure(positive(v.at("surplus"),k)<=demand,fcc::tr("副产物超过总输出 ","Byproduct exceeds total output: ")+k);
            hasSurplus=true;
        }
        double stored=demand-(grouped?v.value("surplus",0.):0.);
        ensure(!stored||!fluid||ir.at("delivery")!="chest",fcc::tr("流体产物不能入箱交付","Fluid products cannot be delivered to chests"));
        delta[k]=supply;outputs|=demand>0;
    }
    ensure(!grouped||hasSurplus,fcc::tr("计划没有需要集中外排的副产物","No byproducts to route to a common outlet"));
    if(!outputs&&objectives.empty())throw Issue(Outcome::Infeasible,"IR_NO_DEMAND",fcc::tr("生产计划中没有正的交付或消耗目标。","The plan has no positive delivery or consumption target."));
    if(ir.contains("freshness")){
        ensure(ir.at("freshness").is_object(),fcc::tr("入口新鲜度必须逐项声明","Specify inlet freshness separately for each material"));
        for(auto& [k,v]:ir.at("freshness").items())
            ensure(nets.contains(k)&&nets.at(k).contains("spoil")&&nets.at(k).at("supply")>0&&
                   positive(v,k+fcc::tr(" 入口新鲜度"," inlet freshness"))<=1,fcc::tr("仅外供易腐物料可设置入口新鲜度，范围为 (0, 1] ","Only external perishables can have inlet freshness in the range (0, 1]: ")+k);
    }
    if(!outputs)ensure(ir.at("delivery")=="belt"&&ir.value("regulation","off")=="off",fcc::tr("设备直接交付目标不适用入箱与末端限产","Direct machine delivery cannot use chests or output limits"));
    if(ir.contains("input_limits")){
        ensure(ir.at("input_limits").is_object(),fcc::tr("原料限额必须按物料声明","Specify input limits by material"));
        for(auto& [k,v]:ir.at("input_limits").items()){
            ensure(delta.contains(k)&&delta.at(k)>0,fcc::tr("只能为外部原料设置限额 ","Limits apply only to external inputs: ")+k);
            double limit=positive(v,k+fcc::tr(" 的每秒进料上限"," maximum input per second"));
            // A different measured productivity can reduce this draw. Check
            // every installed choice against the limit after rebalancing.
            if(ir.at("fixed_machines")==true&&!rates::atMost(delta.at(k),limit))
                throw Issue(Outcome::Infeasible,"INPUT_LIMIT",fcc::tr("原料限额低于固定计划用量 ","Input limit is below fixed plan consumption for ")+k,
                            {{"material",k},{"required_rate",delta.at(k)},{"available_rate",limit}});
        }
    }
    bool stochastic=false;
    set<string> graded,consumed;
    map<string,double> launches,arrivals;
    set<string> emitters;
    for(auto& line:ir.at("modules"))if(line.contains("beacon"))emitters.insert(str(line.at("id")));
    int total=0;
    for(auto& m:ir.at("modules")){
        string id=str(m.at("id"));
        ensure(!id.empty()&&ids.insert(id).second&&!str(m.at("recipe")).empty(),fcc::tr("缺失或重复的工序 ","Missing or duplicate step: ")+id);
        int count=number(m.at("count"),1,machineLimit,id);
        total+=count;
        ensure(total<=machineLimit,fcc::tr("生产清单超过 ","The production list exceeds ")+to_string(machineLimit)+fcc::tr(" 台设备"," machines"));
        double crafts=positive(m.at("crafts"),id),cycle=positive(m.at("cycle"),id);
        if(m.contains("fp_watts"))positive(m.at("fp_watts"),id);
        if(m.contains("emissions"))for(auto& [k,q]:m.at("emissions").items())
            ensure(one(k,{"custom-pollution","custom-spores"})&&q.is_number()&&isfinite(q.get<double>()),fcc::tr("排放统计无效 ","Invalid emissions: ")+id);
        auto checkMachine=[&](const J& device){
            machine(device,id,m.contains("fuel"),needsFluidSockets(ir.at("nets"),m.at("ports"),device));
        };
        checkMachine(m);
        if(m.contains("heat"))heat-=crafts*cycle/m.at("speed").get<double>()*m.at("watts").get<double>();
        auto type=m.value("machine_type","assembling-machine");
        if(type=="container"){
            auto& ports=m.at("ports");
            ensure(!m.contains("fuel")&&!m.contains("beacon")&&m.at("upgrades").empty()&&m.at("bonus")==0&&m.at("watts")==0&&
                   ports.size()==2&&ports[0].at("side")=="in"&&ports[1].at("side")=="out"&&
                   ports[0].at("amount")==1&&ports[1].at("amount")==1,fcc::tr("容器转化要求一进一出 ","Container conversion requires one input and one output: ")+id);
            auto k=str(ports[0].at("net"));auto& n=nets.at(k);
            ensure(m.at("recipe")=="impostor-spoiling-"+k&&n.contains("spoil")&&
                   n.at("spoil").value("result","")==str(ports[1].at("net"))&&
                   nearly(cycle*n.at("stack_size").get<double>()*60,n.at("spoil").at("ticks")),fcc::tr("容器转化与过期结果不符 ","Container conversion does not match the expiry result: ")+id);
        }
        if(type=="cargo-landing-pad"){
            auto& pad=m.at("landing");
            number(pad.at("grid"),1,INT_MAX,fcc::tr("着陆平台建造网格","Landing pad build grid"));
            ensure(pad.at("type")==type&&pad.at("name")==m.at("machine")&&pad.at("size")==m.at("size")&&
                   count==1&&arrivals.empty()&&!m.contains("fuel")&&m.at("upgrades").empty()&&m.at("watts")==0&&
                   !m.at("ports").empty()&&ranges::all_of(m.at("ports"),[](auto& pin){return pin.at("side")=="out";}),
                   fcc::tr("地面发射产物须由唯一的着陆平台接收","Launch products need one cargo landing pad on this surface"));
            arrivals[str(pad.at("payload"))]=crafts;
        }
        bool autoLaunch=type=="rocket-silo"&&m.at("silo").contains("payload");
        if(type=="rocket-silo"){
            auto& spec=m.at("silo");
            double parts=positive(spec.at("required"),id);
            ensure(m.at("recipe")==spec.at("recipe")&&!nets.contains(str(spec.at("part")))&&
                   positive(spec.at("capacity"),id)>=parts&&m.value("electric",false)&&
                   ranges::all_of(m.at("ports"),[](auto& pin){return pin.at("side")=="in";}),
                   fcc::tr("火箭组件不能作为外部物料搬运 ","Rocket parts cannot cross the silo boundary: ")+id);
            double q=(1.+m.at("bonus").get<double>())/parts;
            if(spec.contains("launch_speed"))
                if(!rates::atMost(q*crafts,count*positive(spec.at("launch_speed"),id)))
                    throw Issue(Outcome::Infeasible,"LAUNCH_CAPACITY",fcc::tr("计划发射频率超过井数上限","Launch rate exceeds silo capacity"));
            if(autoLaunch){
                auto key=str(spec.at("payload"));
                ensure(spec.at("platforms")==false&&spec.contains("launch_speed")&&ranges::any_of(m.at("ports"),[&](auto& pin){
                    return pin.at("net")==key&&nearly(pin.at("amount"),q);
                }),fcc::tr("发射载荷与组件配比不符","Payload does not match rocket part requirements"));
                launches[key]+=crafts*q;
            }
        }
        ensure(m.contains("service")==(!autoLaunch&&one(type,{"generator","lab","rocket-silo"})),fcc::tr("设备与交付方式不匹配 ","Equipment does not match the delivery method: ")+id);
        if(m.contains("service")){
            auto& v=m.at("service");
            auto key=str(v.at("key"));
            ensure(objectives.contains(key),fcc::tr("缺少设备交付目标 ","Missing machine delivery target: ")+key);
            if(type=="generator")ensure(key=="custom-electric-power"&&m.at("recipe")=="impostor-electricity"&&
                   m.at("ports").is_array()&&m.at("ports").size()==1&&m.at("ports")[0].at("side")=="in"&&
                   nets.at(str(m.at("ports")[0].at("net"))).at("kind")=="fluid",fcc::tr("无效的蒸汽发电工序 ","Invalid steam power step: ")+id);
            else if(type=="rocket-silo"){
                auto& spec=m.at("silo");
                bool whole=key=="custom-silo-rocket"&&spec.at("platforms")==true&&spec.contains("launch_speed");
                ensure((whole||key=="custom-silo-part")&&nearly(v.at("amount"),(1.+m.at("bonus").get<double>())/
                       (whole?spec.at("required").get<double>():1.)),fcc::tr("井内交付数量不匹配 ","Incorrect silo delivery quantity: ")+id);
            }else{
                int ticks=researchTicks(key);
                ensure(ticks&&nearly(cycle*60,ticks)&&nearly(v.at("amount"),1.+m.at("bonus").get<double>())&&
                       m.value("electric",false)&&str(m.at("recipe")).starts_with("impostor-research-")&&
                       ranges::all_of(m.at("ports"),[&](auto& pin){
                           return pin.at("side")=="in"&&nets.at(str(pin.at("net"))).at("kind")=="item";
                       }),fcc::tr("研究周期、科技包或研究生产力与目标不符 ","Research time, science packs or research productivity disagree with the target: ")+id);
            }
            objectives.at(key)-=positive(v.at("amount"),key)*crafts;
        }
        if(m.contains("exposure")){
            auto& records=m.at("exposure");
            ensure(records.is_array()&&m.value("electric",false)&&!m.contains("fuel"),fcc::tr("被动覆盖需要电力设备实测值 ","Passive coverage requires measurements for electric equipment: ")+id);
            set<string> seen;
            for(auto& v:records){
                keys(v,{"sources","speed","watts"},fcc::tr("混合覆盖","Mixed coverage"));
                auto& sources=v.at("sources");
                ensure(sources.is_object()&&!sources.empty()&&seen.insert(sources.dump()).second,fcc::tr("重复或空的插件塔组合 ","Duplicate or empty beacon combination: ")+id);
                int hits=0;
                for(auto& [source,n]:sources.items()){
                    ensure(emitters.contains(source),fcc::tr("未声明的插件塔来源 ","Undeclared beacon source: ")+source);
                    hits+=number(n,1,256,id);
                    ensure(hits<=256,fcc::tr("插件塔覆盖超出范围 ","Beacon coverage out of range: ")+id);
                }
                positive(v.at("speed"),id);positive(v.at("watts"),id,true);
            }
        }
        // A resizable request supplies a starting count. The installed IR
        // is always validated as fixed, including on independent replay.
        double capacity=count*(m.at("speed").get<double>()/cycle);
        if(ir.at("fixed_machines")==true&&!rates::atMost(crafts,capacity))
            throw Issue(Outcome::Infeasible,"MACHINE_CAPACITY",fcc::tr("设备产能低于计划 ","Machine throughput is below plan: ")+id,
                        {{"module",id},{"required_rate",crafts},{"available_rate",capacity}});
        if(m.contains("equipment")){
            ensure(m.at("equipment").is_array(),fcc::tr("备选设备格式错误 ","Invalid equipment alternative: ")+id);
            for(auto& v:m.at("equipment")){
                checkMachine(v);
                ensure(v.value("beacon",J(nullptr))==m.value("beacon",J(nullptr)),fcc::tr("备选设备改变插件塔效果 ","Alternative equipment changes beacon effects: ")+id);
            }
        }
        set<pair<string,string>> pins;
        ensure(m.at("ports").is_array()&&!m.at("ports").empty(),fcc::tr("缺少工序端口 ","Missing step ports: ")+id);
        for(auto& p:m.at("ports")){
            string k=str(p.at("net")),side=str(p.at("side"));
            ensure(nets.contains(k)&&one(side,{"in","out"})&&pins.emplace(side,k).second,fcc::tr("物料端口错误 ","Invalid material port: ")+id+" "+k);
            double q=positive(p.at("amount"),k);
            if(side=="in")consumed.insert(k);
            if(p.contains("qualities")){
                const auto& grades=p.at("qualities");
                ensure(side=="out"&&nets.at(k).at("kind")=="item"&&grades.is_object()&&!grades.empty(),
                       fcc::tr("只有物品产出可指定品质分布 ","Only item products can have a quality distribution: ")+k);
                double sum=0;
                for(auto& [grade,chance]:grades.items()){
                    ensure(!grade.empty(),fcc::tr("缺少产物品质 ","Missing output quality: ")+k);
                    sum+=positive(chance,k);
                }
                ensure(nearly(sum,1.,1.e-9),fcc::tr("品质概率之和不为 1 ","Quality probabilities do not add up to 1 for ")+k);
                graded.insert(k);
            }
            if(p.contains("freshness")){
                auto& rule=p.at("freshness");
                keys(rule,{"percent_spoiled","always_fresh","reset_freshness_on_craft"},fcc::tr("新鲜度继承 ","Freshness inheritance: ")+k);
                ensure(side=="out"&&nets.at(k).contains("spoil")&&
                       positive(rule.value("percent_spoiled",0.),k,true)<1,fcc::tr("产物初始腐烂比例无效 ","Invalid initial spoilage fraction: ")+k);
                for(auto field:{"always_fresh","reset_freshness_on_craft"})
                    if(rule.contains(field))ensure(rule.at(field).is_boolean(),fcc::tr("新鲜度重置规则无效 ","Invalid freshness reset rule: ")+k);
            }
            if(p.contains("exempt"))ensure(side=="out"&&positive(p.at("exempt"),k,true)<=q,fcc::tr("产能豁免量无效 ","Invalid amount excluded from productivity: ")+k);
            if(p.contains("variable_amount"))ensure(side=="out"&&p.at("variable_amount")==true,
                                                    fcc::tr("随机产量标记无效 ","Invalid random output flag: ")+k);
            if(p.contains("probability"))ensure(side=="out"&&positive(p.at("probability"),k)<1,fcc::tr("产出概率无效 ","Invalid output probability: ")+k);
            if(probability::randomPin(p)||p.contains("draws")){
                ensure(side=="out"&&probability::randomPin(p),fcc::tr("仅随机产物可以声明单次分布 ","Only random products can specify a per-craft distribution: ")+k);
                probability::validate(p,m.value("bonus",0.));
                stochastic=true;
            }
            if(side=="in"&&nets.at(k).at("kind")=="fluid")consumers[k].insert(id);
            delta[k]+=(side=="out"?q:-q)*crafts;used.insert(k);
        }
        if(m.contains("fuel")){
            auto& f=m.at("fuel");string k=str(f.at("net"));
            consumed.insert(k);
            ensure(nets.at(k).at("kind")=="item",fcc::tr("无效的燃料 ","Invalid fuel: ")+k);
            const double quantity=positive(f.at("amount"),k);
            if(f.contains("burnt_result")){
                auto residue=str(f.at("burnt_result"));
                ensure(nets.contains(residue)&&nets.at(residue).at("kind")=="item"&&
                       ranges::any_of(m.at("ports"),[&](auto& port){
                           return port.at("net")==residue&&port.at("side")=="out"&&
                                  port.value("exempt",0.)>=quantity;
                       }),fcc::tr("燃烧残留物与燃料用量不符 ","Burnt result does not match fuel consumption for ")+id);
            }
            delta[k]-=quantity*crafts;used.insert(k);
        }
    }
    for(auto& k:graded)if(consumed.contains(k)||nets.at(k).at("demand")<=0)
        throw Issue(Outcome::Unsupported,"QUALITY_ROUTING",
            fcc::tr("升品产物可分品质交付。厂内消耗或回流需明确各品质去向 ",
                    "Upgraded items can use separate output belts. Internal use or feedback needs routing by quality for ")+k,
            {{"material",k}});
    ensure(launches.size()==arrivals.size()&&ranges::all_of(launches,[&](auto& v){
        return arrivals.contains(v.first)&&nearly(arrivals.at(v.first),v.second);
    }),fcc::tr("卫星发射与地面接收量不一致","Launches differ from cargo pad arrivals"));
    ensure(stochastic==ir.contains("risk_horizon"),fcc::tr("仅概率配方需填写库存风险评估时长","Only probabilistic recipes need an inventory risk horizon"));
    auto spaceMode=ir.value("space_preference",string("balanced"));
    ensure(one(spaceMode,{"balanced","resources","compact","custom"}),fcc::tr("空间偏好无效","Invalid space preference"));
    if(spaceMode=="custom")ensure(ir.contains("tile_work"),fcc::tr("请填写每格工时","Specify work per tile"));
    if(ir.contains("tile_work"))positive(ir.at("tile_work"),fcc::tr("每格工时","Work per tile"),true);
    if(ir.contains("inventory_recovery"))
        ensure(positive(ir.at("inventory_recovery"),fcc::tr("在途物资回收率","Inventory recovery"),true)<=1,
               fcc::tr("在途物资回收率超出范围","Inventory recovery out of range"));
    if(ir.contains("production_horizon"))
        number(ir.at("production_horizon"),1,2147483647,fcc::tr("预计连续生产秒数","Expected production duration in seconds"));
    if(stochastic)number(ir.at("risk_horizon"),1,86400,fcc::tr("库存评估秒数","Inventory assessment duration in seconds"));
    ensure(ir.contains("reliability")==ir.contains("accumulation"),fcc::tr("冷启动概率只适用于自动积累启动原料","Cold start probability applies only to automatic startup accumulation"));
    if(ir.contains("reliability")){
        double target=probability::reliability(ir);
        for(auto& v:ir.at("accumulation")){
            J check=v;probability::sizeBuffer(check,target);
            ensure(v==check,fcc::tr("启动缓冲与设定的概率不符","Startup buffer does not match the selected probability"));
        }
    }
    ensure(abs(heat)<=1.e-5*max(1.,ir.value("heat",J::object()).value("process",0.)),
           fcc::tr("换热器所需热功率与 FP 供热量不符","Heat exchanger duty does not match the heat supplied in FP"));
    for(auto& [k,v]:nets.items())ensure(used.contains(k)&&nearly(delta.at(k),v.at("demand"),1.e-5),fcc::tr("生产 IR 物料不守恒 ","Unbalanced material in production IR: ")+k);
    for(auto& [k,q]:objectives)ensure(nearly(q,0.,1.e-5),fcc::tr("设备交付量与目标不一致 ","Machine delivery quantity differs from target: ")+k);
    if(ir.contains("outlet_reserves")){
        auto& thresholds=ir.at("outlet_reserves");
        ensure(thresholds.is_object(),fcc::tr("外排保留量必须按物料填写","Specify discharge reserves by material"));
        for(auto& [key,q]:thresholds.items())number(q,1,1000000000,fcc::tr("外排保留量 ","Discharge reserve: ")+key);
        auto rules=retention::derive(ir);
        for(auto& [key,q]:thresholds.items())
            ensure(rules.contains(key)&&rules.at(key).exported,fcc::tr("该物料没有共用的厂内消耗和对外输出 ","Material is not both consumed internally and exported: ")+key);
    }
    auto mode=ir.value("signals","auto");
    ensure(one(mode,{"none","minimal","auto","strong"}),fcc::tr("信号网络强度无效","Invalid circuit network level"));
    if(mode=="none"){
        ensure(ir.value("regulation","off")=="off",fcc::tr("无信号模式不能启用末端限产","Output limiting requires circuits"));
        ensure(!ir.contains("reserves"),fcc::tr("无信号模式不能控制库存保留量","Inventory reserves require circuits"));
        if(ir.contains("startup"))for(auto& charge:ir.at("startup")){
            ensure(charge.at("kind")!="fluid",fcc::tr("启动液需要信号控制停泵 ","The starter fluid needs a circuit to stop the pump: ")+str(charge.at("material")));
            ensure(ir.value("startup_mode","manual")!="request",fcc::tr("启动申请箱需要信号控制一次性投料","A startup requester chest needs a circuit for the one-time charge"));
        }
        auto stock=retention::derive(ir);
        if(!stock.empty())throw invalid_argument(fcc::tr("无信号模式无法保证回流与外排的库存优先级 ","Circuits are required to prioritize returns over discharge for ")+stock.begin()->first);
    }
    directions(ir);reserves(ir,consumers);searchSettings(ir);
}
// Count dependencies on the solved plan, before any optional resizing.
// A pair sharing several materials is one dependency. Self-recycling adds
// physical ports but no dependency on a different recipe row.
static J graphSize(const J& ir){
    const auto& rows=ir.at("modules");
    const production::Graph graph(ir);
    int machines=0,area=0,groupable=0,equipment=0,towers=0,fluids=0,maxInputs=0;
    vector<int> consumers(graph.materials.size()),input(graph.materials.size(),-1),seen(rows.size(),-1);
    int edges=0;
    int64_t ports=0;
    for(int i=0;i<int(rows.size());++i){
        const auto& row=rows[i];
        const auto& step=graph.steps[i];
        int n=step.count,side=row.at("size").at(0);
        machines+=n;
        area+=n*side*row.at("size").at(1).get<int>();
        ports+=int64_t(n)*int64_t(step.ports.size());
        if(n>1)++groupable;
        if(row.contains("equipment")&&!ir.at("fixed_machines").get<bool>())equipment+=int(row.at("equipment").size());
        if(row.contains("beacon")&&ir.value("optimize_beacons",true))++towers;
        int inputs=0;
        for(int id:step.ports){
            auto& pin=graph.ports[id];
            auto& net=graph.materials[pin.material];
            if(net.fluid)fluids+=n;
            // Only the size metric collapses parallel inputs and self edges.
            if(pin.source()||input[pin.material]==i)continue;
            input[pin.material]=i;
            ++inputs;
            ++consumers[pin.material];
            for(int source:net.sources){
                int src=graph.ports[source].step;
                if(src<0||src==i||seen[src]==i)continue;
                seen[src]=i;
                ++edges;
            }
        }
        maxInputs=max(maxInputs,inputs);
    }
    auto shared=ranges::count_if(consumers,[](int users){return users>1;});
    return {{"steps",rows.size()},{"nets",ir.at("nets").size()},{"edges",edges},
            {"freedom",{{"groupable_rows",groupable},{"beacons",towers},{"equipment",equipment}}},
            {"constraints",{{"fluid_ports",fluids},{"max_inputs",maxInputs},{"shared_inputs",shared},
                {"return_materials",retention::circulation(graph).size()},{"fixed_edges",ir.contains("input_rules")?ir.at("input_rules").size():0},
                {"signal_mode",ir.value("signals","auto")}}},
            {"machines",machines},{"machine_limit",machineLimit},{"machine_ports",ports},{"machine_area",area}};
}
void resolveQualities(J& ir){MaterialGrades(ir).assign(ir);}
static void describeArms(J& form){
    // Describe the actual set, including research configurations with
    // non-contiguous rings. "reach" is still the prototype default.
    for(auto& arm:form.at("options").at("arms"))if(arm.contains("vectors")){
        const auto& v=arm.at("vectors");
        auto rings=v.at("rings").get<vector<int>>();
        int points=0;
        string range;
        for(size_t i=0;i<rings.size();++i){
            int r=rings[i];
            points+=4+(v.at("diagonal")==true?4:0)+(v.at("free")==true?8*(r-1):0);
            if(i&&rings[i-1]+1==r){
                if(i+1<rings.size()&&r+1==rings[i+1])continue;
                range+="–";
            }else if(i)range+=fcc::tr("、",", ");
            range+=to_string(r);
        }
        arm["adjustment"]=range+fcc::tr(" 格 · "," tiles · ")+to_string(points)+fcc::tr(" 个格点"," grid points");
    }
}
J prepareForm(const J& ir,const Catalog& catalog){
    J form=catalog.describe(ir),settings=J::object();
    describeArms(form);
    // Share a catalogue across planets with the same placement constraints.
    // The compiler rebuilds it from the snapshot when the target changes.
    if(ir.contains("eligible_planets")&&ir.at("eligible_planets").size()>1){
        map<vector<string>,vector<string>> locations;
        for(auto& w:ir.at("eligible_planets")){
            auto world=str(w);
            vector<string> restricted;
            for(auto& [name,v]:ir.at("hardware").at("items").items())
                if(v.contains("worlds")&&(!v.at("worlds").contains(world)||v.at("worlds").at(world)!=true))
                    restricted.push_back(name);
            locations[restricted].push_back(world);
        }
        for(auto& [_,worlds]:locations)if(ranges::find(worlds,str(ir.at("planet")))==worlds.end()){
            auto profile=catalog.describe(ir,worlds.front());
            describeArms(profile);
            profile["worlds"]=worlds;
            form["device_profiles"].push_back(move(profile));
        }
    }
    MaterialGrades(ir).describe(form,ir);
    for(auto& m:ir.at("modules"))for(auto& pin:m.at("ports"))
        if(pin.contains("qualities"))form["quality_sorting"]=true;
    form["graph"]=graphSize(ir);
    if(ir.contains("eligible_planets"))form["eligible_planets"]=ir.at("eligible_planets");
    if(ir.contains("objectives"))form["objectives"]=ir.at("objectives");
    if(ir.contains("objectives")&&ir.at("objectives").contains("custom-electric-power"))
        form["power_balance"]={{"internal",plannedPowerLoad(ir)},{"import",ir.value("grid_import",0.)}};
    if(ir.contains("accumulation"))form["accumulation"]=ir.at("accumulation");
    auto rules=retention::assess(ir,retention::circulation(ir));
    bool protectFluid=ranges::any_of(rules,[](const auto& v){
        return v.second.fluid&&v.second.minimum>0;
    });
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
    if(ir.contains("construction")){
        settings["space_preference"]="balanced";
        settings["tile_work"]=0.;
        settings["inventory_recovery"]=1.;
    }
    if(ir.contains("construction")||ir.contains("startup")||ir.contains("accumulation"))settings["production_horizon"]=3600;
    for(auto name:controls)if(ir.contains(name))settings[name]=ir.at(name);
    if(beacons::available(ir))settings["optimize_beacons"]=ir.value("optimize_beacons",true);
    else settings.erase("optimize_beacons");
    if(!settings.contains("adjustable")&&ranges::any_of(form.at("options").at("arms"),[](const J& a){return a.contains("vectors");}))
        settings["adjustable"]=true;
    J cfg=searchSettings(ir);
    cfg.erase("budget");cfg.erase("reserve_trials");
    if(!cfg.contains("shape"))cfg["shape"]="auto";
    if(!cfg.contains("guide"))cfg["guide"]="off";
    settings["optimization"]=cfg;
    if(cfg.at("auto_limit")==true)settings["limit"]=rowLimit(ir);
    auto& allowed=settings["allowed_devices"];
    if(allowed.is_null())allowed=J::object();
    for(auto& [k,v]:form.at("defaults").items()){
        bool needed=k=="buffers"?!form.at("options").at(k).empty():k=="pumps"?needsCharge(ir,"fluid")||protectFluid||
                     (form.at("boundary_fluids")==true&&!form.at("options").at(k).empty()):
                    k=="chests"?ir.at("delivery")=="chest":k=="tanks"?ir.contains("reserves")||needsCharge(ir,"fluid")||protectFluid:
                    one(k,{"pipes","buried_pipes"})?form.at("fluids")==true:true;
        if(!needed){allowed.erase(k);continue;}
        if(!allowed.contains(k)){
            J names=J::array();
            for(auto& option:form.at("options").at(k))if(ranges::find(v,option.at("name"))!=v.end())names.push_back(option.at("name"));
            allowed[k]=move(names);
        }
        if(one(k,{"pipes","buried_pipes","tanks"})){
            const auto& selected=allowed.at(k);
            for(const auto& option:form.at("options").at(k))
                if(ranges::find(selected,option.at("name"))!=selected.end())
                    PipelineBox::read(option,option.at("name"));
        }
    }
    J consumers=J::object(),supplies=J::object(),targets=J::object(),steps=J::array();
    for(auto& [k,n]:ir.at("nets").items()){
        if(n.at("supply")>0)supplies[k]=n;
        if(n.contains("spoil"))form["perishable"][k]=n.at("spoil");
        if(n.contains("stack_base"))form["stacks"][k]={{"base",n.at("stack_base")},{"measured",n.at("stack_size")}};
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
    keys(settings,controls,fcc::tr("编译设置","Compilation settings"));
    for(auto required:{"fixed_machines","delivery","regulation","input_layout","input_speed","allowed_devices","optimization"})
        ensure(settings.contains(required),string(fcc::tr("未确认编译设置 ","Unconfirmed compilation setting: "))+required);
    J result=ir;
    if(settings.contains("planet")&&!ir.contains("eligible_planets"))
        ensure(ir.at("planet")==settings.at("planet"),fcc::tr("不能更改计划指定的星球","The plan specifies a fixed planet"));
    for(auto k:controls)if(k!="input_limits"&&k!="optimize_beacons"&&k!="planet")result.erase(string(k));
    result.update(settings);
    if(result.at("planet")!=ir.at("planet")){
        const auto worlds=ir.at("hardware").value("worlds",J::object());
        const auto world=str(result.at("planet"));
        if(worlds.contains(world)&&worlds.at(world).value("heating",false)){
            if(!result.contains("heat"))result["heat"]={{"process",0.},{"heating",0.}};
        }else if(result.contains("heat")&&result.at("heat").at("heating")==0&&result.at("heat").at("process")==0)
            result.erase("heat");
    }
    if(result.contains("accumulation"))
        for(auto& v:result.at("accumulation"))probability::sizeBuffer(v,probability::reliability(result));
    if(result.at("optimization").value("auto_limit",false))result["limit"]=rowLimit(result);
    else ensure(result.contains("limit"),fcc::tr("请填写每组机器上限","Specify the maximum machines per group"));
    if(result.contains("input_limits")&&result.at("input_limits")==J::object())result.erase("input_limits");
    if(!result.contains("packing"))result["packing"]=result.at("regulation")=="quota"?"standard":"topology";
    resolveQualities(result);
    protectLiquids(result);
    validate(result);
    return result;
}
}
