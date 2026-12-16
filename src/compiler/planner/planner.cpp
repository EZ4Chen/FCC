#include <fcc/compiler.hpp>
#include <charconv>
#include <format>

namespace fcc {
namespace {
using Rates=map<string,double>;
using Names=set<string>;
double amount(const J& value,const string& field,bool zero=false){
    ensure(value.is_number()&&value.get<double>()>=0&&(zero||value!=0)&&isfinite(value.get<double>()),
           "无效的产量、设备参数或配方用量 "+field);
    return value.get<double>();
}
void check(const Rates& planned,const Rates& computed,const string& where){
    auto all=planned;
    for(auto& [k,q]:computed)all.try_emplace(k,0.);
    for(auto& [k,value]:all){
        double actual=computed.contains(k)?computed.at(k):0.;
        if(!nearly(value,actual,1.e-5))
            throw invalid_argument(format("{} 供需不符 {}，Planner {:.8g}/秒，按配方和生产力计算 {:.8g}/秒。请核对科技、插件与计划设置后重新导入。",where,k,value,actual));
    }
}
struct Yield {
    double mean,exempt;
    bool variable;
};
Yield outputYield(const J& p,const string& key){
    double ignored=amount(p.value("ignored_by_productivity",0.),key,true);
    double extra=amount(p.value("extra_count_fraction",0.),key,true);
    ensure(extra<1.,"无效的额外产出比例 "+key);
    if(p.contains("amount")){
        ensure(!p.contains("amount_min")&&!p.contains("amount_max"),"产量同时声明了定值和范围 "+key);
        double mean=amount(p.at("amount"),key,true)+extra;
        ensure(mean>0,"产量必须大于零 "+key);
        return {mean,min(mean,ignored),extra>0};
    }
    ensure(p.contains("amount_min")&&p.contains("amount_max"),"缺少产量或完整的产量范围 "+key);
    double lo=amount(p.at("amount_min"),key,true),hi=amount(p.at("amount_max"),key,true);
    ensure(lo<=hi&&hi>0&&floor(lo)==lo&&floor(hi)==hi,"无效的整数产量范围 "+key);
    // Uniform integer roll. Only the part above the catalyst allowance
    // receives productivity. Average that part over all possible rolls.
    double mean=(lo+hi)/2+extra;
    double eligible=(max(0.,lo-ignored)+max(0.,hi-ignored))/2;
    if(ignored>lo&&ignored<hi)eligible*=(hi-ignored+1)/(hi-lo+1);
    return {mean,mean-eligible,lo!=hi||extra>0};
}
// Factorio emits an empty Lua table as {}. Only interpret that shape as an
// empty sequence where the Planner schema explicitly declares a list.
const J& list(const J& v){
    ensure(v.is_array()||(v.is_object()&&v.empty()),"预期有序列表");
    return v;
}
string quality(const J& v){
    return v.contains("quality_proto")&&!v.at("quality_proto").is_null()?v.at("quality_proto").value("name","normal"):"normal";
}
J modules(const J& machine,const J& measured,const string& key){
    using Key=pair<string,string>;
    map<Key,int64_t> want,got;
    J result=J::array();
    if(machine.contains("module_set"))for(auto& part:list(machine.at("module_set").at("modules"))){
        Key k{str(part.at("proto").at("name")),quality(part)};
        if(!want.contains(k))result.push_back({{"name",k.first},{"quality",k.second}});
        want[k]+=number(part.at("amount"),1,65535,k.first);
    }
    const auto& prototype=measured.at("prototype");
    if(prototype.contains("blueprint_modules"))for(auto& part:list(prototype.at("blueprint_modules")))
        got[{str(part.at("name")),part.value("quality","normal")}]+=number(part.at("count"),1,65535,key);
    ensure(got==want,key+" 计划插件与机器实测不符");
    if(!want.empty())ensure(measured.contains("module_slots")&&measured.contains("module_inventory"),key+" 缺少实测插件槽信息");
    for(auto& p:result)p["count"]=want.at({str(p.at("name")),str(p.at("quality"))});
    return result;
}
struct Operation {
    J module;
    Names needs,produces;
};
struct Reader {
    const J& snap;
    map<string,string> kinds;
    J nets=J::object();
    vector<Operation> operations;
    Names planets;
    bool restricted=false;
    explicit Reader(const J& snapshot):snap(snapshot){}
    J& material(const string& key,const string& kind){
        ensure(!key.empty()&&one(kind,{"fluid","item"})&&kinds.emplace(key,kind).first->second==kind,
               "物料类型不一致 "+key);
        if(!nets.contains(key))nets[key]={{"kind",kind},{"supply",0},{"demand",0}};
        return nets.at(key);
    }
    // Planner qualifies a fluid with a temperature suffix, e.g. light-oil|25.
    // Match against the measured prototype, never split a literal mod item ID.
    const J* fluid(const string& k)const{
        if(!snap.contains("fluids")||!snap.at("fluids").contains(k))return nullptr;
        return &snap.at("fluids").at(k);
    }
    void temperature(const string& k,double t){
        auto& net=material(k,"fluid");
        if(auto p=fluid(k))ensure(t>=p->at("default_temperature").get<double>()-1e-6&&
            t<=p->at("max_temperature").get<double>()+1e-6,"流体温度超过原型范围 "+k);
        ensure(isfinite(t)&&(!net.contains("temperature")||nearly(net.at("temperature"),t)),
               "同一管网不能混用多个温度 "+k);
        net["temperature"]=t;
    }
    string fluidName(const string& name){
        auto at=name.rfind('|');
        if(at==string::npos||fluid(name)||kinds.contains(name))return name;
        string key=name.substr(0,at);
        double t=0;
        auto end=name.data()+name.size();
        auto [ptr,ec]=from_chars(name.data()+at+1,end,t);
        ensure(!key.empty()&&ptr==end&&ec==errc()&&fluid(key),"无法识别 Planner 流体或温度 "+name);
        temperature(key,t);
        return key;
    }
    Rates rates(const J& node,const string& field,bool boundary=false){
        Rates r;
        if(!node.contains(field))return r;
        for(auto& v:list(node.at(field))){
            auto& proto=v.at("proto");
            string key=str(proto.at("name")),kind=proto.value("category","item");
            if(key=="custom-electric-power"&&kind=="entity")continue;
            ensure(quality(v)=="normal","物料品质不支持 "+key);
            double value=amount(v.at("amount"),key,boundary);
            if(!value)continue;
            if(kind=="fluid")key=fluidName(key);
            material(key,kind);
            r[key]+=value;
        }
        return r;
    }
    Rates deliveries(const J& plan,const J& floor){
        // FP stores the requested quantity in definition and the solved flow
        // in amount. Never substitute a requested rate for a missing flow.
        // Since FP 2.1.20 the factory item list specifies goals in either
        // direction. The top floor alone owns the *total* external flows.
        const bool directed=plan.contains("items");
        auto field=directed?"items":"products";
        Rates outputs=directed?rates(floor,"products",true):Rates{};
        Rates goals;
        string zero,virtualGoal;
        if(plan.contains(field))for(auto& row:list(plan.at(field))){
            if(directed){
                auto role=str(row.at("category"));
                ensure(one(role,{"product","ingredient"}),"FP 工厂目标方向无效");
                if(role=="ingredient"||!row.value("active",true))continue;
            }
            auto& proto=row.at("proto");
            auto key=str(proto.at("name")),kind=proto.value("category","item");
            if(!one(kind,{"item","fluid"})){virtualGoal=key;continue;}
            if(kind=="fluid")key=fluidName(key);
            if(row.contains("amount")&&row.at("amount")!=0){
                double solved=amount(row.at("amount"),key);
                if(directed&&(!outputs.contains(key)||!nearly(outputs.at(key),solved,1.e-5)))
                    throw Issue("FP_FLOW_MISMATCH","FP 目标与顶层求解产量不一致 "+key+"，请重新求解。",
                                {{"material",key},{"item",solved},{"output",outputs.contains(key)?outputs.at(key):0.}});
                goals[key]=solved;
                continue;
            }
            auto d=row.value("definition",J::object());
            if(d.value("amount",0.)>0||d.value("belt_count",0.)>0)
                throw Issue("FP_UNSOLVED_TARGET","目标 "+key+" 已设置，但 FP 的求解产量为零或缺失。请检查产线是否启用并重新求解。",
                            {{"material",key},{"requested",d.value("amount",0.)},{"belts",d.value("belt_count",0.)},{"solved",0}});
            zero=key;
        }
        if(!virtualGoal.empty())
            throw Issue("FP_VIRTUAL_TARGET","目标 "+virtualGoal+" 不能通过传送带或管道交付。请在 FP 中选择物品或流体作为成品。",{{"material",virtualGoal}});
        if(directed){
            for(auto& v:list(floor.at("products"))){
                auto& proto=v.at("proto");
                string k=str(proto.at("name"));
                if(proto.value("category","")=="fluid")k=fluidName(k);
                if(!goals.contains(k)||!v.contains("target_amount"))continue;
                double q=amount(v.at("target_amount"),k,true);
                ensure(q<=outputs.at(k)+1.e-6,"FP 目标分配超过实际产量 "+k);
                goals.at(k)=min(q,outputs.at(k));
            }
        }else{
            outputs=rates(plan,"products",true);
            for(auto& [k,q]:rates(floor,"byproducts",true))outputs[k]+=q;
        }
        for(auto& [k,q]:outputs){
            double target=goals.contains(k)?goals.at(k):0.;
            if(q-target>1.e-7)nets.at(k)["surplus"]=q-target;
        }
        if(outputs.empty()){
            if(!zero.empty())throw Issue("FP_ZERO_TARGET","目标 "+zero+" 的产量为零。请在 FP 中填写大于零的目标产量并求解。",{{"material",zero}});
            throw Issue("FP_NO_TARGET","FP 未导出成品或可交付的副产物。请检查当前工厂顶部的产品列表并重新求解。");
        }
        return outputs;
    }
    Rates pins(J& ports,const J& raw,bool output,double bonus){
        Rates values,exempt,chance;vector<string> order;
        Names variable;
        for(auto& p:list(raw)){
            string key=str(p.at("name")),kind=p.value("type","item");
            material(key,kind);
            double probability=p.value("independent_probability",p.value("probability",1.));
            ensure(probability>0&&probability<=1&&
                   (!p.contains("probability")||p.at("probability")==probability),"无效的独立产出概率 "+key);
            if(p.contains("shared_probability")&&!p.at("shared_probability").empty()){
                auto& bounds=p.at("shared_probability");
                double lo=bounds.at("min"),hi=bounds.at("max");
                ensure(lo>=0&&lo<hi&&hi<=1,"无效的共享概率区间 "+key);
                probability*=hi-lo;
            }
            ensure(output||probability==1.,"原料消耗不能声明概率 "+key);
            if(kind=="fluid"){
                ensure(!p.contains("minimum_temperature")&&!p.contains("maximum_temperature")&&
                       (output||!p.contains("temperature")),"暂不支持温控流体网络 "+key);
                if(p.contains("temperature"))temperature(key,p.at("temperature"));
                else if(output&&fluid(key))temperature(key,fluid(key)->at("default_temperature"));
            }
            if(!values.contains(key)){order.push_back(key);chance[key]=probability;}
            else if(probability!=1||chance.at(key)!=1){
                // Sums of correlated outcomes have a mean but generally no
                // single Bernoulli probability. Keep the variability marker.
                chance[key]=1.;variable.insert(key);
            }
            auto y=output?outputYield(p,key):Yield{amount(p.at("amount"),key),0.,false};
            values[key]+=probability*(y.mean+bonus*(y.mean-y.exempt));
            exempt[key]+=probability*y.exempt;
            if(y.variable)variable.insert(key);
        }
        for(auto& k:order){
            J pin={{"net",k},{"side",output?"out":"in"},{"amount",values[k]}};
            if(exempt[k]>0)pin["exempt"]=exempt[k];
            if(chance.at(k)<1)pin["probability"]=chance.at(k);
            if(variable.contains(k))pin["variable_amount"]=true;
            ports.push_back(move(pin));
        }
        return values;
    }
    void visit(const J& floor,const string& path){
        int ordinal=0;
        for(auto& row:list(floor.at("lines"))){
            string key=path+"/"+to_string(ordinal++);
            if(row.value("class","")=="Floor"){visit(row,key);continue;}
            if(!row.value("active",true))continue;
            auto& machine=row.at("machine");
            if(machine.value("amount",0.)==0)continue;
            string recipe=str(row.at("recipe").at("proto").at("name"));
            const auto& raw=snap.at("recipes").at(recipe);
            const auto& data=snap.at("evaluated").at(key);
            const auto& proto=data.at("prototype");
            bool towers=row.contains("beacon")&&!row.at("beacon").is_null()&&row.at("beacon").value("amount",0.)!=0;
            if(towers!=data.contains("beacon"))
                throw Issue("BEACON_CAPTURE",recipe+" 缺少与计划一致的插件塔实测数据。请用新版 Mod 重新导出快照。",{{"line",key}});
            ensure(proto.at("name")==machine.at("proto").at("name")&&quality(machine)=="normal"&&
                   !data.value("quality_probability",0.)&&proto.at("name")!="recycler",
                   recipe+" 机器或品质与采集结果不符");
            if(raw.contains("special_mechanics"))for(auto& s:list(raw.at("special_mechanics")))
                ensure(s=="probability",recipe+" 含特殊生产机制");
            ensure(!data.contains("perishable")||data.at("perishable").empty(),recipe+" 暂不支持易腐物料");
            if(data.contains("planets")){
                Names allowed;
                for(auto& s:list(data.at("planets")))if(!restricted||planets.contains(str(s)))allowed.insert(str(s));
                ensure(!allowed.empty(),recipe+" 与其他工序没有共同适用星球");
                planets=move(allowed);restricted=true;
            }else ensure(!raw.contains("blocked_property")||raw.at("blocked_property").empty(),recipe+" 缺少适用星球数据");
            double bonus=data.value("productivity_bonus",0.);
            ensure(bonus>=0,"产能加成无效 "+recipe);
            J ports=J::array();
            auto grossIn=pins(ports,raw.at("ingredients"),false,0.);
            auto grossOut=pins(ports,raw.at("products"),true,bonus);
            if(row.at("recipe").contains("temperatures")){
                for(auto& [k,t]:row.at("recipe").at("temperatures").items()){
                    ensure(grossIn.contains(k)&&kinds.at(k)=="fluid"&&t.is_number(),recipe+" 输入温度与配方不符 "+k);
                    temperature(k,t.get<double>());
                }
            }
            Rates in,out;
            for(auto [k,q]:grossIn){
                double net=q-(grossOut.contains(k)?grossOut.at(k):0.);
                if(abs(net)<1e-8)net=0;
                if(net>0)in[k]=net;
            }
            string first;
            for(auto& v:raw.at("products")){
                string k=str(v.at("name"));
                double net=grossOut.at(k)-(grossIn.contains(k)?grossIn.at(k):0.);
                if(net>0){out[k]=net;if(first.empty())first=k;}
            }
            auto products=rates(row,"products");
            for(auto& [k,q]:rates(row,"byproducts"))products[k]+=q;
            auto ingredients=rates(row,"ingredients");
            double crafts;
            if(grossOut.empty()){
                // A disposal recipe has no product to set its throughput.
                // Use the solved intake, then check every port as usual.
                ensure(!in.empty()&&ingredients.contains(in.begin()->first),recipe+" 缺少处理量");
                crafts=ingredients.at(in.begin()->first)/in.begin()->second;
            }else{
                ensure(!first.empty()&&products.contains(first),recipe+" 缺少有效产物");
                crafts=products.at(first)/out.at(first);
            }
            Operation op;
            for(auto& [k,q]:in){op.needs.insert(k);q*=crafts;}
            for(auto& [k,q]:out){op.produces.insert(k);q*=crafts;}
            check(products,out,recipe);check(ingredients,in,recipe);
            double cycle=amount(raw.at("energy"),recipe),speed=amount(data.at("crafting_speed"),recipe);
            double requested=amount(machine.at("amount"),key);
            ensure(requested<=4096,"机器数量超出物理编译器上限 "+key);
            J m={{"id",key},{"machine",proto.at("name")},{"recipe",recipe},{"count",int(ceil(requested-1.e-9))},
                 {"crafts",crafts},{"cycle",cycle},{"speed",speed},{"bonus",bonus},
                 {"watts",data.value("peak_power_watts",300000.)+proto.value("idle_power_watts",0.)},
                 {"size",{proto.at("width"),proto.at("height")}},{"upgrades",modules(machine,data,recipe)},
                 {"inventory",data.value("module_inventory",J(nullptr))},{"fluid_ports",proto.value("fluid_ports",J::array())},
                 {"machine_type",proto.value("type","assembling-machine")},{"electric",proto.at("electric")},{"ports",move(ports)}};
            if(data.contains("module_slots"))m["module_slots"]=data.at("module_slots");
            if(towers){
                auto& plan=row.at("beacon");
                auto& measured=data.at("beacon");
                auto& tower=measured.at("prototype");
                ensure(tower.at("type")=="beacon"&&tower.at("name")==plan.at("proto").at("name")&&
                       measured.at("quality")==quality(plan)&&measured.at("amount")==plan.at("amount"),
                       recipe+" 插件塔型号、品质或覆盖数量与实测不符");
                m["beacon"]={{"name",tower.at("name")},{"quality",quality(plan)},{"count",measured.at("amount")},
                    {"size",{tower.at("width"),tower.at("height")}},{"radius",measured.at("radius")},
                    {"watts",measured.at("watts")},{"inventory",measured.at("module_inventory")},
                    {"module_slots",measured.at("module_slots")},{"upgrades",modules(plan,measured,recipe+" 插件塔")}};
            }
            if(data.contains("fuel")&&!data.at("fuel").is_null()){
                const auto& fuel=data.at("fuel");
                string k=str(fuel.at("name"));
                double q=amount(fuel.at("per_second"),recipe)*crafts*cycle/speed;
                auto& cfg=machine.at("fuel");
                ensure(cfg.at("proto").at("name")==k&&nearly(q,amount(cfg.at("amount"),k),1.e-5),recipe+" 燃料与实测能耗不符");
                m["fuel"]={{"net",k},{"amount",q/crafts}};
                material(k,"item");op.needs.insert(k);
            }
            op.module=move(m);operations.push_back(move(op));
        }
    }
    J read(){
        auto& plan=snap.at("planner");auto& floor=plan.at("top_floor");
        auto outputs=deliveries(plan,floor);
        visit(floor,"floor");
        auto inputs=rates(floor,"ingredients",true);
        Names ready;
        for(auto& [k,q]:inputs){
            if(kinds.at(k)=="fluid"&&fluid(k)&&!nets.at(k).contains("temperature"))temperature(k,fluid(k)->at("default_temperature"));
            nets.at(k)["supply"]=q;ready.insert(k);
        }
        for(auto& [k,q]:outputs)nets.at(k)["demand"]=q;
        J rows=J::array();
        // Keep same-floor ordering within each topological layer. Cyclic fluid
        // supply can start at a row whose required materials are available.
        while(!operations.empty()){
            Names pending;
            for(auto& op:operations)for(auto& k:op.produces){
                ensure(!inputs.contains(k),"暂不支持同一中间品与外部输入混供 "+k);
                pending.insert(k);
            }
            vector<Operation> blocked;
            auto before=operations.size();
            for(auto& op:operations){
                if(ranges::any_of(op.needs,[&](const string& k){return pending.contains(k);}))
                    blocked.push_back(move(op));
                else{ready.insert(op.produces.begin(),op.produces.end());rows.push_back(move(op.module));}
            }
            if(blocked.size()==before){
                auto first=find_if(blocked.begin(),blocked.end(),[&](auto& op){
                    return ranges::all_of(op.needs,[&](const string& k){
                        return ready.contains(k)&&(!pending.contains(k)||kinds.at(k)=="fluid");
                    });
                });
                // A closed component has no purely topological first row.
                // Keep its original machine ids. Priming is computed from
                // the gross material graph after every row has been issued.
                if(first==blocked.end())first=blocked.begin();
                ready.insert(first->produces.begin(),first->produces.end());
                rows.push_back(move(first->module));blocked.erase(first);
            }
            operations=move(blocked);
        }
        auto planet=snap.value("planet","auto");
        if(planet=="auto")planet=restricted&&!planets.contains("nauvis")?*planets.begin():"nauvis";
        ensure((!restricted||planets.contains(planet))&&(planet=="nauvis"||snap.at("mods").contains("space-age")),"星球不满足工序要求");
        J doc={{"schema","factorycc.production.v1"},{"name",plan.value("name","")},{"planet",planet},
               {"mods",snap.at("mods")},{"nets",move(nets)},{"modules",move(rows)}};
        if(snap.contains("item_stack_sizes"))for(auto& [key,size]:snap.at("item_stack_sizes").items())
            if(doc.at("nets").contains(key)&&doc.at("nets").at(key).at("kind")=="item")
                doc["nets"][key]["stack_size"]=size;
        for(auto k:{"hardware","allowed_devices","adjustable","input_rules","input_layout","input_tier","delivery","surplus_output","outlet_reserves","limit","fixed_machines",
                    "regulation","reserves","objective","input_limits","optimization"})if(snap.contains(k))doc[k]=snap.at(k);
        return doc;
    }
};
}
// Find a starting cut in each unpowered material cycle. A gross input is
// needed even when its own process returns more of it than it consumes.
// A product of an unrelated blocked row is never a valid initial charge.
static J startingCharges(const J& ir){
    struct Step {string id; int count; Rates needs,guaranteed; Names makes;};
    vector<Step> rows;
    Names ready;
    for(auto& [k,v]:ir.at("nets").items())if(v.at("supply")>0)ready.insert(k);
    for(auto& m:ir.at("modules")){
        Step op{str(m.at("id")),m.at("count")};
        for(auto& p:m.at("ports")){
            string k=str(p.at("net"));
            if(p.at("side")=="out"){
                op.makes.insert(k);
                if(!p.contains("probability")&&!p.value("variable_amount",false))op.guaranteed[k]=p.at("amount");
            }else op.needs[k]=p.at("amount");
        }
        if(m.contains("fuel"))op.needs[str(m.at("fuel").at("net"))]=m.at("fuel").at("amount");
        rows.push_back(move(op));
    }
    auto close=[&](Names& materials,vector<bool>& done){
        bool changed=true;
        while(changed){
            changed=false;
            for(size_t i=0;i<rows.size();++i)if(!done[i]&&ranges::all_of(rows[i].needs,[&](auto& entry){return materials.contains(entry.first);})){
                done[i]=true;changed=true;
                materials.insert(rows[i].makes.begin(),rows[i].makes.end());
            }
        }
    };
    vector<bool> done(rows.size());
    J charges=J::array();
    for(;;){
        close(ready,done);
        if(ranges::find(done,false)==done.end())break;
        Names pending;
        for(size_t i=0;i<rows.size();++i)if(!done[i])for(auto& [k,_]:rows[i].needs)if(!ready.contains(k))pending.insert(k);
        string best;
        tuple<int,int,string> score{INT_MAX,INT_MAX,""};
        for(auto& k:pending){
            auto fed=ready;fed.insert(k);
            auto trial=done;close(fed,trial);
            bool returns=false;
            int released=0,boxes=0;
            for(size_t i=0;i<rows.size();++i)if(!done[i]&&trial[i]){
                returns|=rows[i].makes.contains(k);
                released+=rows[i].count;
                if(rows[i].needs.contains(k))boxes+=rows[i].count;
            }
            if(!returns)continue;
            auto rank=tuple{-released,ir.at("nets").at(k).at("kind")=="fluid"?1:boxes,k};
            if(rank<score){score=rank;best=k;}
        }
        ensure(!best.empty(),"闭环无法由单一回流物料启动，请检查互相依赖的初始原料");
        auto& net=ir.at("nets").at(best);
        if(net.at("kind")=="fluid"){
            charges.push_back({{"material",best},{"kind","fluid"},{"temperature",net.value("temperature",25.)}});
        }else{
            auto fed=ready;fed.insert(best);
            auto trial=done;close(fed,trial);
            // Downstream customers can wait for ordinary production.
            // Prime only withdrawals that can feed the return path.
            Names ancestors{best};
            for(size_t before=0;before!=ancestors.size();){
                before=ancestors.size();
                for(size_t i=0;i<rows.size();++i)if(!done[i]&&trial[i]&&
                     ranges::any_of(rows[i].makes,[&](auto& k){return ancestors.contains(k);}))
                    for(auto& [k,_]:rows[i].needs)ancestors.insert(k);
            }
            for(size_t i=0;i<rows.size();++i)if(!done[i]&&trial[i]&&rows[i].needs.contains(best)&&
                  ranges::any_of(rows[i].makes,[&](auto& k){return ancestors.contains(k);})){
                auto& op=rows[i];
                int lot=int(ceil(op.needs.at(best)-1.e-9));
                ensure(lot>=1&&lot<=65535,"初始投料量超出范围 "+best);
                J charge={{"material",best},{"kind","item"},{"line",op.id},{"count",lot},{"machines",op.count}};
                // A deterministic positive return can feed the next machine
                // on the same belt. The actual heads depend on routing order.
                if(op.count>1&&op.guaranteed[best]>op.needs.at(best)+1.e-8)charge["shared"]=true;
                charges.push_back(move(charge));
            }
        }
        ready.insert(best);
    }
    return charges;
}
J lower(const J& snapshot){
    ensure(snapshot.is_object()&&!snapshot.contains("stock"),"请选择连续生产计划或生产 IR");
    J ir;
    if(snapshot.contains("schema")){
        ensure(snapshot.at("schema")=="factorycc.production.v1","需要生产 IR 或 Planner 快照");
        ir=snapshot;
    }else{
        ensure(snapshot.contains("planner")&&snapshot.contains("recipes")&&snapshot.contains("evaluated"),
               "请导入包含配方和实测设备的 Planner 快照，或 FactoryCC 生产 IR");
        ir=Reader(snapshot).read();
    }
    ensure(snapshot.value("logistics","auto")=="auto","不支持固定物流网络");
    if(!ir.contains("space"))ir["space"]="free";
    if(!ir.contains("search"))ir["search"]="joint";
    if(!ir.contains("logistics"))ir["logistics"]="auto";
    const J initial={{"limit",12},{"delivery","belt"},{"regulation","off"},{"input_layout","distributed"},
                     {"input_tier",0},{"fixed_machines",true}};
    for(auto& [key,value]:initial.items())if(!ir.contains(key))ir[key]=value;
    if(!ir.contains("input_limits"))ir["input_limits"]=J::object();
    for(auto& [k,v]:ir.at("nets").items())if(v.at("supply")>0&&!ir.at("input_limits").contains(k))
        ir.at("input_limits")[k]=v.at("supply");
    auto charges=startingCharges(ir);
    if(ir.contains("startup"))ensure(ir.at("startup")==charges,"启动投料与生产闭环不符");
    if(!charges.empty()){
        ir["startup"]=charges;
        ir["startup_mode"]=snapshot.value("startup_mode","manual");
    }
    return ir;
}
}
