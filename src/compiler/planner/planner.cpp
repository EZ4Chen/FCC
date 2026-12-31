#include <fcc/language.hpp>
#include <fcc/compiler.hpp>
#include <fcc/model/probability.hpp>
#include <fcc/model/rates.hpp>
#include <fcc/model/retention.hpp>
#include <format>
#include <locale>
#include <sstream>

namespace fcc {
namespace {
using Rates=map<string,double>;
using Names=set<string>;
double amount(const J& value,const string& field,bool zero=false){
    ensure(value.is_number()&&value.get<double>()>=0&&(zero||value!=0)&&isfinite(value.get<double>()),
           fcc::tr("无效的产量、设备参数或配方用量 ","Invalid output, machine parameters or recipe quantity: ")+field);
    return value.get<double>();
}
void check(const Rates& planned,const Rates& computed,const string& where){
    auto all=planned;
    for(auto& [k,q]:computed)all.try_emplace(k,0.);
    for(auto& [k,value]:all){
        double actual=computed.contains(k)?computed.at(k):0.;
        if(!nearly(value,actual,1.e-5))
            throw invalid_argument(fcc::localizedFormat("{} 供需不符 {}，Planner {:.8g}/秒，按配方和生产力计算 {:.8g}/秒。请核对科技、插件与计划设置后重新导入。","{} has a supply mismatch for {}. Planner reports {:.8g}/s, while the recipe and productivity give {:.8g}/s. Check research, modules and plan settings, then import again.",where,k,value,actual));
    }
}
probability::Draw outputDraw(const J& p,const string& key){
    probability::Draw d;
    d.ignored=amount(p.value("ignored_by_productivity",0.),key,true);
    d.extra=amount(p.value("extra_count_fraction",0.),key,true);
    ensure(d.extra<1.,fcc::tr("无效的额外产出比例 ","Invalid extra output ratio: ")+key);
    if(p.contains("amount")){
        ensure(!p.contains("amount_min")&&!p.contains("amount_max"),fcc::tr("产量同时声明了定值和范围 ","Output specifies both a fixed amount and a range: ")+key);
        d.low=d.high=amount(p.at("amount"),key,true);
        ensure(d.high+d.extra>0,fcc::tr("产量必须大于零 ","Output must be positive: ")+key);
    }else{
        ensure(p.contains("amount_min")&&p.contains("amount_max"),fcc::tr("缺少产量或完整的产量范围 ","Missing output amount or complete range: ")+key);
        d.low=amount(p.at("amount_min"),key,true);d.high=amount(p.at("amount_max"),key,true);
        ensure(d.low<=d.high&&d.high>0&&floor(d.low)==d.low&&floor(d.high)==d.high,fcc::tr("无效的整数产量范围 ","Invalid integer output range: ")+key);
    }
    return d;
}
// Factorio emits an empty Lua table as {}. Only interpret that shape as an
// empty sequence where the Planner schema explicitly declares a list.
const J& list(const J& v){
    ensure(v.is_array()||(v.is_object()&&v.empty()),fcc::tr("预期有序列表","Expected an ordered list"));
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
    ensure(got==want,key+fcc::tr(" 计划插件与机器实测不符"," has different modules than measured"));
    if(!want.empty())ensure(measured.contains("module_slots")&&measured.contains("module_inventory"),key+fcc::tr(" 缺少实测插件槽信息"," lacks measured module slot data"));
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
    map<string,set<double>> temperatures;
    J nets=J::object();
    Rates objectives;
    vector<Operation> operations;
    Names planets;
    bool restricted=false;
    explicit Reader(const J& snapshot):snap(snapshot){}
    J& material(const string& key,const string& kind){
        ensure(!key.empty()&&one(kind,{"fluid","item"})&&kinds.emplace(key,kind).first->second==kind,
               fcc::tr("物料类型不一致 ","Inconsistent material type: ")+key);
        if(!nets.contains(key))nets[key]={{"kind",kind},{"supply",0},{"demand",0}};
        return nets.at(key);
    }
    void materialQuality(const J& item,const string& key){
        if(!item.contains("quality_proto")||item.at("quality_proto").is_null())return;
        auto grade=quality(item);
        if(grade!="normal"&&(!snap.contains("item_qualities")||!snap.at("item_qualities").contains(key)||
                              !snap.at("item_qualities").at(key).contains(grade)))
            throw Issue(Outcome::Unsupported,"MATERIAL_QUALITY",
                fcc::tr("缺少指定物料品质的实测数据 ","No measured item data for ")+key+" / "+grade,
                {{"material",key},{"quality",grade}});
        auto& n=material(key,"item");
        ensure(n.value("fixed_quality",grade)==grade,
            fcc::tr("同一 FP 物料网络指定了多种品质 ","Multiple qualities specified for the same FP material network: ")+key);
        n["fixed_quality"]=grade;
    }
    // Planner qualifies a fluid with a temperature suffix, e.g. light-oil|25.
    // Match against the measured prototype, never split a literal mod item ID.
    const J* fluid(const string& k)const{
        if(!snap.contains("fluids")||!snap.at("fluids").contains(k))return nullptr;
        return &snap.at("fluids").at(k);
    }
    // FP keeps the selected temperature on the recipe for inputs, on the
    // product for outputs and on the fuel for thermal generators. Discover
    // variants before naming any boundary or intermediate network.
    void indexTemperatures(const J& floor,const string& path){
        int ordinal=0;
        for(auto& row:list(floor.at("lines"))){
            auto id=path+"/"+to_string(ordinal++);
            if(row.value("class","")=="Floor"){indexTemperatures(row,id);continue;}
            if(!row.value("active",true)||row.at("machine").value("amount",0.)==0)continue;
            auto& recipe=row.at("recipe");
            auto& data=snap.at("evaluated").at(id);
            auto& raw=data.contains("operation")?data.at("operation"):snap.at("recipes").at(str(recipe.at("proto").at("name")));
            if(recipe.contains("temperatures"))for(auto& [k,t]:recipe.at("temperatures").items())
                temperatures[k].insert(t.get<double>());
            if(raw.contains("input_temperature"))for(auto& v:list(raw.at("ingredients")))
                if(v.value("type","")=="fluid")temperatures[str(v.at("name"))].insert(raw.at("input_temperature").get<double>());
            for(auto& v:list(raw.at("products")))if(v.value("type","")=="fluid"){
                auto k=str(v.at("name"));
                if(v.contains("temperature")||fluid(k))
                    temperatures[k].insert(v.contains("temperature")?v.at("temperature").get<double>():fluid(k)->at("default_temperature").get<double>());
            }
        }
    }
    string temperature(const string& name,double t){
        const bool split=temperatures.contains(name)&&temperatures.at(name).size()>1;
        auto k=split?format("{}|{}",name,t):name;
        ensure(!split||!fluid(k),fcc::tr("流体标识与原型名称冲突 ","Fluid network ID conflicts with a prototype: ")+k);
        auto& net=material(k,"fluid");
        if(split)net["prototype"]=name;
        if(auto p=fluid(name))ensure(t>=p->at("default_temperature").get<double>()-1e-6&&
            t<=p->at("max_temperature").get<double>()+1e-6,fcc::tr("流体温度超过原型范围 ","Fluid temperature exceeds prototype range: ")+k);
        ensure(isfinite(t)&&(!net.contains("temperature")||nearly(net.at("temperature"),t)),
               fcc::tr("同一管网不能混用多个温度 ","A single fluid network cannot mix temperatures: ")+k);
        net["temperature"]=t;
        return k;
    }
    string fluidName(const string& name,const J* selected=nullptr){
        if(selected&&selected->contains(name))return temperature(name,selected->at(name));
        auto at=name.rfind('|');
        if(at==string::npos||fluid(name)||kinds.contains(name))return name;
        string key=name.substr(0,at);
        double t=0;
        // FP uses a decimal point regardless of the player's locale. Older
        // macOS targets lack floating-point from_chars. Keep its strict
        // whole-token syntax and reject nonzero values rounded to zero.
        auto suffix=name.substr(at+1);
        istringstream input(suffix);
        input.imbue(locale::classic());
        input>>noskipws>>t;
        bool underflow=t==0&&suffix.find_first_of("123456789")<suffix.find_first_of("eE");
        ensure(!key.empty()&&!suffix.starts_with('+')&&input&&input.eof()&&isfinite(t)&&!underflow&&fluid(key),
               fcc::tr("无法识别 Planner 流体或温度 ","Unknown Planner fluid or temperature: ")+name);
        return temperature(key,t);
    }
    static double utility(const J& node,const string& field,const string& key){
        double total=0;
        if(node.contains(field))for(auto& v:list(node.at(field))){
            auto& proto=v.at("proto");
            if(proto.value("category","")=="entity"&&proto.at("name")==key)total+=amount(v.at("amount"),key,true);
        }
        return total;
    }
    Rates rates(const J& node,const string& field,bool boundary=false){
        Rates r;
        if(!node.contains(field))return r;
        for(auto& v:list(node.at(field))){
            auto& proto=v.at("proto");
            string key=str(proto.at("name")),kind=proto.value("category","item");
            if(kind=="entity"&&one(key,{"custom-pollution","custom-spores"}))continue;
            if(kind=="entity"&&field=="ingredients"&&one(key,{"custom-heat-power","custom-heating-power"}))continue;
            if(kind=="entity"&&serviceKey(key)){
                if(field!="ingredients")r[key]+=amount(v.at("amount"),key,boundary);
                continue;
            }
            if(kind=="item")materialQuality(v,key);
            double value=amount(v.at("amount"),key,boundary);
            if(!value)continue;
            if(kind=="fluid")key=fluidName(key,field=="ingredients"&&node.contains("recipe")&&node.at("recipe").contains("temperatures")?
                                              &node.at("recipe").at("temperatures"):nullptr);
            material(key,kind);
            r[key]+=value;
        }
        return r;
    }
    Rates deliveries(const J& plan,const J& floor,const Rates& inputs){
        // FP stores the requested quantity in definition and the solved flow
        // in amount. Never substitute a requested rate for a missing flow.
        // Since FP 2.1.20 the factory item list specifies goals in either
        // direction. The top floor alone owns the *total* external flows.
        const bool directed=plan.contains("items");
        auto field=directed?"items":"products";
        Rates outputs=directed?rates(floor,"products",true):Rates{};
        Rates goals,intake;
        string zero,virtualGoal;
        if(plan.contains(field))for(auto& row:list(plan.at(field))){
            bool consumes=false;
            if(directed){
                auto role=str(row.at("category"));
                ensure(one(role,{"product","ingredient"}),fcc::tr("FP 工厂目标方向无效","Invalid FP factory target direction"));
                if(!row.value("active",true))continue;
                consumes=role=="ingredient";
            }
            auto& proto=row.at("proto");
            auto key=str(proto.at("name")),kind=proto.value("category","item");
            if(kind=="item")materialQuality(row,key);
            if(!one(kind,{"item","fluid"})&&!(kind=="entity"&&serviceKey(key))){virtualGoal=key;continue;}
            if(kind=="fluid")key=fluidName(key);
            if(row.contains("amount")&&row.at("amount")!=0){
                double solved=amount(row.at("amount"),key);
                // FP reports whole rockets on the launcher and target only.
                // The IR ledger checks their sum against the silo work.
                if(!consumes&&kind=="entity"&&key=="custom-silo-rocket"&&!outputs.contains(key))outputs[key]=solved;
                const auto& flow=consumes?inputs:outputs;
                if(directed&&(!flow.contains(key)||!nearly(flow.at(key),solved,1.e-5)))
                    throw Issue(Outcome::Infeasible,"FP_FLOW_MISMATCH",fcc::tr("FP 目标与顶层求解流量不一致 ","FP target differs from the top-level solution for ")+key+fcc::tr("，请重新求解。",". Solve the plan again."),
                                {{"material",key},{"item",solved},{consumes?"input":"output",flow.contains(key)?flow.at(key):0.}});
                if(consumes)intake[key]=solved;
                else goals[key]=solved;
                continue;
            }
            auto d=row.value("definition",J::object());
            if(d.value("amount",0.)>0||d.value("belt_count",0.)>0)
                throw Issue(Outcome::Infeasible,"FP_UNSOLVED_TARGET",fcc::tr("目标 ","Target ")+key+fcc::tr(" 已设置，但 FP 的求解产量为零或缺失。请检查产线是否启用并重新求解。"," is set, but the solved FP rate is zero or missing. Check that the line is enabled and solve again."),
                            {{"material",key},{"requested",d.value("amount",0.)},{"belts",d.value("belt_count",0.)},{"solved",0}});
            zero=key;
        }
        if(!virtualGoal.empty())
            throw Issue(Outcome::Unsupported,"FP_VIRTUAL_TARGET",fcc::tr("缺少目标 ","Missing equipment for target ")+virtualGoal+fcc::tr(" 对应的可实测生产设备。"," that can be measured in the game."),{{"material",virtualGoal}});
        if(directed){
            for(auto& v:list(floor.at("products"))){
                auto& proto=v.at("proto");
                string k=str(proto.at("name"));
                if(proto.value("category","")=="fluid")k=fluidName(k);
                if(!goals.contains(k)||!v.contains("target_amount"))continue;
                double q=amount(v.at("target_amount"),k,true);
                ensure(q<=outputs.at(k)+1.e-6,fcc::tr("FP 目标分配超过实际产量 ","FP target allocation exceeds actual production: ")+k);
                goals.at(k)=min(q,outputs.at(k));
            }
        }else{
            outputs=rates(plan,"products",true);
            for(auto& [k,q]:rates(floor,"byproducts",true))outputs[k]+=q;
        }
        for(auto& [k,q]:outputs){
            double target=goals.contains(k)?goals.at(k):0.;
            if(!nets.contains(k)&&serviceKey(k)){
                if(q>0)objectives[k]=q;
                continue;
            }
            if(q-target>1.e-7)nets.at(k)["surplus"]=q-target;
        }
        for(auto& [k,q]:intake)nets.at(k)["consumption_target"]=q;
        if(outputs.empty()&&intake.empty()){
            if(!zero.empty())throw Issue(Outcome::Infeasible,"FP_ZERO_TARGET",fcc::tr("目标 ","Target ")+zero+fcc::tr(" 的产量为零。请在 FP 中填写大于零的目标产量并求解。"," has zero output. Enter a positive target in FP and solve again."),{{"material",zero}});
            throw Issue(Outcome::Infeasible,"FP_NO_TARGET",fcc::tr("FP 未导出产物或消耗目标。请检查工厂目标并重新求解。","FP exported no products or consumption targets. Check the factory targets and solve again."));
        }
        for(auto& [k,_]:objectives)outputs.erase(k);
        return outputs;
    }
    Rates pins(J& ports,const J& raw,bool output,double bonus,const J& selected,const J& grades=J{}){
        Rates values,exempt,chance,eligible;vector<string> order;
        map<string,vector<probability::Draw>> draws;
        Names variable;
        for(auto& p:list(raw)){
            string key=str(p.at("name")),kind=p.value("type","item");
            if(kind=="fluid"){
                if(!output&&selected.contains(key))key=temperature(key,selected.at(key));
                else if(p.contains("temperature"))key=temperature(key,p.at("temperature"));
                else if(output&&fluid(key))key=temperature(key,fluid(key)->at("default_temperature"));
            }
            material(key,kind);
            auto draw=output?outputDraw(p,key):probability::Draw{};
            draw.independent=p.value("independent_probability",p.value("probability",1.));
            double probability=draw.independent;
            ensure(probability>0&&probability<=1&&
                   (!p.contains("probability")||p.at("probability")==probability),fcc::tr("无效的独立产出概率 ","Invalid independent output probability: ")+key);
            if(p.contains("shared_probability")&&!p.at("shared_probability").empty()){
                auto& bounds=p.at("shared_probability");
                double lo=bounds.at("min"),hi=bounds.at("max");
                ensure(lo>=0&&lo<hi&&hi<=1,fcc::tr("无效的共享概率区间 ","Invalid shared probability interval: ")+key);
                draw.begin=lo;draw.end=hi;
                probability=draw.chance();
            }
            ensure(output||probability==1.,fcc::tr("原料消耗不能声明概率 ","Ingredients cannot specify a probability: ")+key);
            if(kind=="fluid"){
                auto& net=nets.at(key);
                for(auto field:{"minimum_temperature","maximum_temperature"})if(p.contains(field)){
                    double t=p.at(field);
                    if(net.contains(field))t=string_view(field)=="minimum_temperature"
                        ?max(t,net.at(field).get<double>()):min(t,net.at(field).get<double>());
                    net[field]=t;
                }
            }
            if(!values.contains(key)){order.push_back(key);chance[key]=probability;}
            else if(probability!=1||chance.at(key)!=1){
                // Sums of correlated outcomes have a mean but generally no
                // single Bernoulli probability. Keep the variability marker.
                chance[key]=1.;variable.insert(key);
            }
            if(output){
                auto base=draw.moments(false).mean,extra=draw.moments(true).mean;
                values[key]+=base+bonus*extra;
                if(!grades.empty()&&kind=="item"&&p.value("affected_by_quality",false))
                    eligible[key]+=base+bonus*extra;
                exempt[key]+=max(0.,base-extra);
                if(draw.variable())variable.insert(key);
                draws[key].push_back(draw);
            }else values[key]+=amount(p.at("amount"),key);
        }
        for(auto& k:order){
            J pin={{"net",k},{"side",output?"out":"in"},{"amount",values[k]}};
            if(exempt[k]>0)pin["exempt"]=exempt[k];
            if(chance.at(k)<1)pin["probability"]=chance.at(k);
            if(variable.contains(k))pin["variable_amount"]=true;
            if(eligible.contains(k)){
                // Repeated product entries can have different quality flags.
                double share=eligible.at(k)/values.at(k);
                J parts=J::object();
                for(auto& [grade,p]:grades.items())if(p>0)parts[grade]=share*p.get<double>();
                if(share<1)parts["normal"]=parts.value("normal",0.)+(1-share);
                if(parts.size()>1||!parts.contains("normal"))pin["qualities"]=move(parts);
                if(share<1)pin["quality_share"]=share;
            }
            if(probability::randomPin(pin))for(auto& draw:draws.at(k))pin["draws"].push_back(draw.encode());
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
            const auto& data=snap.at("evaluated").at(key);
            const auto& proto=data.at("prototype");
            const auto& raw=data.contains("operation")?data.at("operation"):snap.at("recipes").at(recipe);
            if(!raw.value("enabled",true))throw Issue(Outcome::Infeasible,"RECIPE_LOCKED",
                fcc::tr("当前阵营尚未解锁所选配方 ","The force has not unlocked the selected recipe: ")+recipe);
            bool towers=row.contains("beacon")&&!row.at("beacon").is_null()&&row.at("beacon").value("amount",0.)!=0;
            if(towers!=data.contains("beacon"))
                throw Issue(Outcome::Failed,"BEACON_CAPTURE",recipe+fcc::tr(" 缺少与计划一致的插件塔实测数据。请用新版 Mod 重新导出快照。"," lacks beacon measurements matching the plan. Export a new snapshot with the current mod."),{{"line",key}});
            ensure(proto.at("name")==machine.at("proto").at("name")&&quality(machine)==proto.value("quality","normal"),
                   recipe+fcc::tr(" 机器或品质与采集结果不符"," has a different machine or quality from the snapshot"));
            double effect=amount(data.value("quality_probability",0.),recipe,true);
            auto grades=data.value("quality_chances",J::object());
            ensure(grades.is_object()&&grades.empty()==(effect==0),
                   recipe+fcc::tr(" 升品效果与品质分布不符，请重新采集"," has inconsistent quality measurements. Capture the plan again."));
            if(effect>0){
                double sum=0;
                for(auto& [grade,prob]:grades.items())sum+=amount(prob,grade,true);
                ensure(nearly(sum,1.,1.e-9),recipe+fcc::tr(" 各品质概率之和不为 1"," has quality probabilities that do not add up to 1"));
            }
            if(raw.contains("special_mechanics"))for(auto& s:list(raw.at("special_mechanics")))
                ensure(s=="probability",recipe+fcc::tr(" 含特殊生产机制"," uses a special production mechanic"));
            if(data.contains("planets")){
                Names allowed;
                for(auto& s:list(data.at("planets")))if(!restricted||planets.contains(str(s)))allowed.insert(str(s));
                ensure(!allowed.empty(),recipe+fcc::tr(" 与其他工序没有共同适用星球"," shares no eligible planet with the other steps"));
                planets=move(allowed);restricted=true;
            }else ensure(!raw.contains("blocked_property")||raw.at("blocked_property").empty(),recipe+fcc::tr(" 缺少适用星球数据"," lacks eligible planet data"));
            double bonus=data.value("productivity_bonus",0.);
            auto& factory=snap.at("planner");
            if(data.contains("research_bonus")&&factory.contains("productivity_boni")&&factory.at("productivity_boni").contains(recipe)){
                auto requested=factory.at("productivity_boni").at(recipe).get<double>()/10000.;
                auto measured=data.at("research_bonus").get<double>();
                if(!nearly(requested,measured,1.e-6))throw Issue(Outcome::Infeasible,"FP_PRODUCTIVITY_MISMATCH",
                    fcc::localizedFormat("{} 的 FP 手动科技生产力为 {:.4g}%，当前阵营实测为 {:.4g}%。请在 FP 恢复阵营值或完成对应研究后重新求解。",
                    "{} has an FP research override of {:.4g}%, but the current force has {:.4g}%. Restore the force value in FP or complete the research, then solve again.",recipe,requested*100,measured*100),
                    {{"recipe",recipe},{"planned",requested},{"measured",measured}});
            }
            ensure(bonus>=0,fcc::tr("产能加成无效 ","Invalid productivity bonus: ")+recipe);
            J ports=J::array();
            auto selected=row.at("recipe").value("temperatures",J::object());
            if(raw.contains("input_temperature")){
                auto& inlets=list(raw.at("ingredients"));
                ensure(inlets.size()==1&&inlets[0].value("type","")=="fluid",fcc::tr("热力设备进液口不符 ","Thermal equipment inlet mismatch: ")+recipe);
                auto k=str(inlets[0].at("name"));
                ensure(!selected.contains(k)||nearly(selected.at(k),raw.at("input_temperature")),fcc::tr("设备进液温度不符 ","Equipment inlet temperature mismatch: ")+recipe);
                selected[k]=raw.at("input_temperature");
            }
            double cycle=amount(raw.at("energy"),recipe),speed=amount(data.at("crafting_speed"),recipe);
            const auto burner=data.find("fuel");
            const bool burns=burner!=data.end()&&!burner->is_null();
            const double fuelPerCraft=burns?amount(burner->at("per_second"),recipe)*cycle/speed:0.;
            // FP counts one residue per unit of fuel. It belongs to the machine
            // row, not the shared recipe, and receives no productivity or quality roll.
            J rowProducts;
            if(burns&&burner->contains("burnt_result")){
                const auto& base=list(raw.at("products"));
                rowProducts=base.empty()?J::array():base;
                rowProducts.push_back({{"type","item"},{"name",str(burner->at("burnt_result"))},
                                       {"amount",fuelPerCraft},{"ignored_by_productivity",fuelPerCraft}});
            }
            auto grossIn=pins(ports,raw.at("ingredients"),false,0.,selected);
            auto grossOut=pins(ports,rowProducts.is_null()?raw.at("products"):rowProducts,true,bonus,selected,grades);
            const auto perishable=data.find("perishable");
            if(perishable!=data.end()){
                ensure(perishable->is_object()||(perishable->is_array()&&perishable->empty()),
                       fcc::tr("保质期采集记录无效，请重新采集 ","Invalid shelf-life data. Capture a new snapshot for ")+recipe);
                for(auto& [id,life]:perishable->items()){
                    ensure(life.is_object()&&life.contains("ticks"),fcc::tr("缺少易腐物料的过期去向，请重新采集 ","Missing expiry outcome. Capture a new snapshot for ")+id);
                    ensure(grossIn.contains(id)||grossOut.contains(id)||
                           (data.contains("fuel")&&data.at("fuel").is_object()&&data.at("fuel").at("name")==id),
                           fcc::tr("易腐物料不属于本工序 ","Perishable material does not belong to this step: ")+id);
                    auto& n=material(id,"item");
                    ensure(!n.contains("spoil")||n.at("spoil")==life,fcc::tr("同一物料的保质期定义不一致 ","Conflicting shelf lives for ")+id);
                    n["spoil"]=life;
                }
            }
            for(auto& product:list(raw.at("products"))){
                if(product.value("type","item")!="item")continue;
                const auto id=str(product.at("name"));
                // A captured row lists every item with a positive shelf life, even
                // when the recipe sets freshness flags on other products too.
                if(perishable!=data.end()&&!perishable->contains(id))continue;
                J rule=J::object();
                for(auto field:{"percent_spoiled","always_fresh","reset_freshness_on_craft"})
                    if(product.contains(field))rule[field]=product.at(field);
                if(rule.empty())continue;
                ensure(perishable!=data.end(),fcc::tr("缺少产物保质期采集记录，请重新采集 ","Missing shelf-life data. Capture a new snapshot for ")+id);
                for(auto& pin:ports)if(pin.at("side")=="out"&&pin.at("net")==id){
                    ensure(!pin.contains("freshness")||pin.at("freshness")==rule,fcc::tr("同名产物的新鲜度规则冲突 ","Conflicting freshness rules for product ")+id);
                    pin["freshness"]=rule;
                }
            }
            for(auto& [k,t]:selected.items())
                ensure(t.is_number()&&grossIn.contains(temperature(k,t)),recipe+fcc::tr(" 输入温度与配方不符 "," has an input temperature outside the recipe range for ")+k);
            Rates in,out;
            for(auto [k,q]:grossIn){
                double net=q-(grossOut.contains(k)?grossOut.at(k):0.);
                if(abs(net)<1e-8)net=0;
                if(net>0)in[k]=net;
            }
            string first;
            for(auto& pin:ports)if(pin.at("side")=="out"){
                auto k=str(pin.at("net"));
                double net=grossOut.at(k)-(grossIn.contains(k)?grossIn.at(k):0.);
                if(net>0){out[k]=net;if(first.empty())first=k;}
            }
            auto products=rates(row,"products");
            for(auto& [k,q]:rates(row,"byproducts"))products[k]+=q;
            auto ingredients=rates(row,"ingredients");
            if(proto.value("type","")=="generator"){
                auto& fuel=machine.at("fuel");
                auto k=fluidName(str(fuel.at("proto").at("name")),&selected);
                ensure(grossIn.contains(k)&&nearly(fuel.at("temperature"),raw.at("input_temperature")),
                       recipe+fcc::tr(" 发电介质或温度与实测不符"," uses a different working fluid or temperature than measured"));
                ingredients[k]+=amount(fuel.at("amount"),k);
            }
            double crafts;
            if(raw.contains("service")){
                auto& goal=raw.at("service");
                auto k=str(goal.at("key"));
                if(k=="custom-electric-power")objectives.try_emplace(k,0.);
                ensure(raw.at("products").empty()&&serviceKey(k)&&objectives.contains(k)&&products.contains(k),
                       recipe+fcc::tr(" 缺少对应的交付目标 "," lacks a matching delivery target for ")+k);
                out[k]=amount(goal.at("amount"),k)*(1+bonus);
                crafts=products.at(k)/out.at(k);
            }else if(out.empty()){
                // A disposal recipe has no product to set its throughput.
                // Use the solved intake, then check every port as usual.
                ensure(!in.empty()&&ingredients.contains(in.begin()->first),recipe+fcc::tr(" 缺少处理量"," has no throughput"));
                crafts=ingredients.at(in.begin()->first)/in.begin()->second;
            }else{
                ensure(!first.empty()&&products.contains(first),recipe+fcc::tr(" 缺少有效产物"," has no valid product"));
                crafts=products.at(first)/out.at(first);
            }
            Operation op;
            for(auto& [k,q]:in){op.needs.insert(k);q*=crafts;}
            for(auto& [k,q]:out){op.produces.insert(k);q*=crafts;}
            check(products,out,recipe);check(ingredients,in,recipe);
            double requested=amount(machine.at("amount"),key);
            ensure(requested<=4096,fcc::tr("机器数量超出物理编译器上限 ","Machine count exceeds the physical compiler limit: ")+key);
            ensure(data.contains("peak_power_watts")&&data.at("peak_power_watts").is_number(),
                   fcc::tr("缺少实测机器功率，请重新采集 ","Missing measured machine power. Capture again for ")+key);
            J m={{"id",key},{"machine",proto.at("name")},{"recipe",recipe},{"count",fcc::rates::required(requested,1.)},
                 {"crafts",crafts},{"cycle",cycle},{"speed",speed},{"bonus",bonus},
                 {"watts",data.at("peak_power_watts").get<double>()+proto.value("idle_power_watts",0.)},
                 {"size",{proto.at("width"),proto.at("height")}},{"upgrades",modules(machine,data,recipe)},
                 {"inventory",data.value("module_inventory",J(nullptr))},{"fluid_ports",proto.value("fluid_ports",J::array())},{"use_mirroring",proto.value("use_mirroring",false)},
                 {"machine_type",proto.value("type","assembling-machine")},{"electric",proto.at("electric")},{"ports",move(ports)}};
            if(raw.contains("refill"))m["refill"]=raw.at("refill");
            if(data.contains("input_inventory"))m["input_inventory"]=data.at("input_inventory");
            for(auto field:{"recipe_finished","circuit_reach"})if(proto.contains(field))m[field]=proto.at(field);
            if(quality(machine)!="normal")m["quality"]=quality(machine);
            if(data.contains("quality_modes"))m["quality_modes"]=data.at("quality_modes");
            if(quality(row.at("recipe"))!="normal")m["fixed_quality"]=quality(row.at("recipe"));
            if(data.contains("module_slots"))m["module_slots"]=data.at("module_slots");
            if(proto.contains("ejection"))m["ejection"]=proto.at("ejection");
            if(proto.contains("silo"))m["silo"]=proto.at("silo");
            if(raw.contains("heat"))m["heat"]=raw.at("heat");
            if(raw.contains("landing"))m["landing"]=raw.at("landing");
            if(proto.value("idle_power_watts",0.)>0)m["idle_watts"]=proto.at("idle_power_watts");
            if(double draw=utility(row,"ingredients","custom-electric-power");draw>0)m["fp_watts"]=draw;
            for(auto emission:{"custom-pollution","custom-spores"}){
                double q=utility(row,"products",emission)+utility(row,"byproducts",emission)-utility(row,"ingredients",emission);
                if(q!=0)m["emissions"][emission]=q;
            }
            if(raw.contains("service")){
                m["service"]=raw.at("service");
                m["service"]["amount"]=amount(raw.at("service").at("amount"),recipe)*(1+bonus);
            }
            if(towers){
                auto& plan=row.at("beacon");
                auto& measured=data.at("beacon");
                auto& tower=measured.at("prototype");
                ensure(tower.at("type")=="beacon"&&tower.at("name")==plan.at("proto").at("name")&&
                       measured.at("quality")==quality(plan)&&measured.at("amount")==plan.at("amount"),
                       recipe+fcc::tr(" 插件塔型号、品质或覆盖数量与实测不符"," has a different beacon type, quality or coverage than measured"));
                m["beacon"]={{"name",tower.at("name")},{"quality",quality(plan)},{"count",measured.at("amount")},
                    {"size",{tower.at("width"),tower.at("height")}},{"radius",measured.at("radius")},
                    {"watts",measured.at("watts")},{"inventory",measured.at("module_inventory")},
                    {"module_slots",measured.at("module_slots")},{"upgrades",modules(plan,measured,recipe+fcc::tr(" 插件塔"," beacon"))}};
                // Only equivalent yields can share a planned work budget.
                // A different burner cost would also change the material IR.
                if(measured.contains("profile")&&proto.at("electric")==true&&
                   (!data.contains("fuel")||data.at("fuel").is_null())){
                    auto& curve=m["beacon"]["profile"]=J::array();
                    const auto& readings=measured.at("profile");
                    ensure(readings.is_array()&&readings.size()<=257,fcc::tr("插件塔测量数据无效 ","Invalid beacon measurements: ")+key);
                    for(auto& v:readings)if(nearly(v.at("bonus"),bonus,1.e-9)&&v.at("quality_probability")==effect)
                        curve.push_back({{"count",v.at("count")},{"speed",v.at("speed")},{"watts",v.at("watts")}});
                }
            }
            if(data.contains("exposure")&&proto.at("electric")==true&&
               (!data.contains("fuel")||data.at("fuel").is_null())&&
               (towers||!row.contains("beacon")||row.at("beacon").is_null())){
                // Do not change the material balance for incidental effects.
                for(auto& v:data.at("exposure"))if(nearly(v.at("bonus"),bonus,1.e-9)&&v.at("quality_probability")==effect)
                    m["exposure"].push_back({{"sources",v.at("sources")},{"speed",v.at("speed")},{"watts",v.at("watts")}});
            }
            if(burns){
                string k=str(burner->at("name"));
                double q=fuelPerCraft*crafts;
                auto& cfg=machine.at("fuel");
                ensure(cfg.at("proto").at("name")==k&&nearly(q,amount(cfg.at("amount"),k),1.e-5),recipe+fcc::tr(" 燃料与实测能耗不符"," has fuel consumption inconsistent with measured power"));
                m["fuel"]={{"net",k},{"amount",fuelPerCraft}};
                if(burner->contains("burnt_result"))m["fuel"]["burnt_result"]=burner->at("burnt_result");
                material(k,"item");op.needs.insert(k);
            }
            op.module=move(m);operations.push_back(move(op));
        }
    }
    // Parts remain in the silo. They have no pickup point, external
    // supply belt or delivery chest, even when FP lists an item target.
    void silos(const Rates& inputs,Rates& outputs){
        map<string,Operation*> launches;
        map<string,vector<Operation*>> sources;
        for(auto& op:operations)if(op.module.contains("silo")){
            auto& m=op.module;
            auto& spec=m.at("silo");
            auto part=str(spec.at("part"));
            if(inputs.contains(part))throw Issue(Outcome::Infeasible,"SILO_EXTERNAL_PARTS",fcc::tr(
                "火箭组件无法送入发射井。请在 FP 中加入同一发射井的组件生产工序，消除外购组件后重新求解。",
                "Rocket parts cannot be delivered into a silo. Add its parts recipe in FP and solve without external rocket parts."),{{"material",part}});
            if(m.at("recipe")==spec.at("recipe"))sources[part].push_back(&op);
            else ensure(launches.emplace(part,&op).second,fcc::tr("同一组件的发射工序须合并","Combine launch steps that share the same rocket parts"));
        }
        for(auto& [part,rows]:sources){
            auto flight=launches.contains(part)?launches.at(part):nullptr;
            ensure(bool(flight)!=outputs.contains(part),fcc::tr("同一批组件需要明确的装配或发射目标","Choose either part assembly or launch for the same silo output"));
            double launchesPerSecond=0;
            int count=0;
            for(auto* op:rows){
                auto& m=op->module;
                auto& pins=m.at("ports");
                auto pin=ranges::find_if(pins,[&](auto& p){return p.at("side")=="out"&&p.at("net")==part;});
                ensure(pin!=pins.end()&&!probability::randomPin(*pin),fcc::tr("发射井缺少确定的组件产量","Missing deterministic rocket part yield"));
                double yield=amount(pin->at("amount"),part);
                pins.erase(pin);op->produces.erase(part);
                if(!flight){
                    m["service"]={{"key","custom-silo-part"},{"amount",yield}};
                    objectives["custom-silo-part"]=outputs.at(part);
                    continue;
                }
                auto& launcher=flight->module;
                auto& spec=m.at("silo");
                ensure(spec==launcher.at("silo")&&m.at("machine")==launcher.at("machine")&&
                       m.value("quality","normal")==launcher.value("quality","normal"),
                       fcc::tr("发射与组件生产须使用同一型号和品质的发射井","Launch and part assembly require the same silo model and quality"));
                double rockets=yield/amount(spec.at("required"),part);
                double q=rockets*m.at("crafts").get<double>();
                count+=m.at("count").get<int>();
                launchesPerSecond+=q;
                spec["launch_speed"]=launcher.at("speed");
                if(launcher.contains("fp_watts"))m["fp_watts"]=m.value("fp_watts",0.)+launcher.at("fp_watts").get<double>()*q/launcher.at("crafts").get<double>();
                if(spec.at("platforms")==true){
                    m["service"]={{"key","custom-silo-rocket"},{"amount",rockets}};
                }else{
                    auto cargo=str(launcher.at("landing").at("payload"));
                    spec["payload"]=cargo;
                    pins.push_back({{"net",cargo},{"side","in"},{"amount",rockets}});
                    op->needs.insert(cargo);
                }
            }
            nets.erase(part);
            outputs.erase(part);
            if(!flight)continue;
            auto& launcher=flight->module;
            ensure(nearly(launchesPerSecond,launcher.at("crafts")),fcc::tr("组件产率与发射计划不平衡","Rocket part rate does not match planned launches"));
            if(launcher.contains("landing")){
                // Launching overlaps crafting. The only extra building is
                // the landing pad, which receives the result in batches.
                auto pad=launcher.at("landing");
                launcher["machine"]=pad.at("name");launcher["machine_type"]=pad.at("type");launcher["size"]=pad.at("size");
                launcher["speed"]=launcher.at("speed").get<double>()*count;
                launcher["count"]=1;launcher["electric"]=false;launcher["watts"]=0;
                for(auto k:{"silo","quality","module_slots","idle_watts","fp_watts","exposure"})launcher.erase(k);
                auto& pins=launcher.at("ports");
                pins.erase(remove_if(pins.begin(),pins.end(),[](auto& p){return p.at("side")=="in";}),pins.end());
                flight->needs.clear();
            }else launcher=nullptr;
            launches.erase(part);
        }
        ensure(launches.empty(),fcc::tr("发射计划缺少对应的组件工序","A launch requires its rocket part recipe"));
        erase_if(operations,[](auto& op){return op.module.is_null();});
    }
    J read(){
        auto& plan=snap.at("planner");auto& floor=plan.at("top_floor");
        indexTemperatures(floor,"floor");
        auto inputs=rates(floor,"ingredients",true);
        auto outputs=deliveries(plan,floor,inputs);
        visit(floor,"floor");
        silos(inputs,outputs);
        Names ready;
        for(auto& [k,q]:inputs){
            if(kinds.at(k)=="fluid"&&fluid(k)&&!nets.at(k).contains("temperature"))temperature(k,fluid(k)->at("default_temperature"));
            nets.at(k)["supply"]=q;ready.insert(k);
        }
        for(auto& [k,q]:outputs)nets.at(k)["demand"]=q;
        for(auto& [k,n]:nets.items())if(n.contains("minimum_temperature")||n.contains("maximum_temperature")){
            ensure(n.contains("temperature")&&n.at("temperature").get<double>()>=n.value("minimum_temperature",-1e100)-1e-6&&
                   n.at("temperature").get<double>()<=n.value("maximum_temperature",1e100)+1e-6,fcc::tr("实际温度不符合配方 ","Actual temperature falls outside the recipe range: ")+k);
        }
        J rows=J::array();
        // Keep same-floor ordering within each topological layer. Cyclic fluid
        // supply can start at a row whose required materials are available.
        while(!operations.empty()){
            Names pending;
            for(auto& op:operations)pending.insert(op.produces.begin(),op.produces.end());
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
        if(snap.contains("ground_planets")){
            Names eligible;
            bool heated=utility(floor,"ingredients","custom-heating-power")>0;
            for(auto& value:list(snap.at("ground_planets"))){
                auto name=str(value);
                bool cold=snap.contains("hardware")&&snap.at("hardware").contains("worlds")&&
                    snap.at("hardware").at("worlds").contains(name)&&snap.at("hardware").at("worlds").at(name).value("heating",false);
                if((!restricted||planets.contains(name))&&(!heated||cold))eligible.insert(name);
            }
            ensure(!eligible.empty(),fcc::tr("所选设备和工序没有共同适用的地面","No common ground location for the chosen machines and steps"));
            planets=move(eligible);restricted=true;
        }
        bool infer=planet=="auto";
        if(infer){
            const auto home=snap.contains("hardware")?snap.at("hardware").value("home",""):string{};
            planet=restricted&&!planets.contains(home)?*planets.begin():home;
        }
        ensure(!restricted||planets.contains(planet),fcc::tr("星球不满足工序要求","Planet does not meet the step requirements"));
        J doc={{"schema","factorycc.production.v1"},{"name",plan.value("name","")},{"planet",planet},
               {"mods",snap.at("mods")},{"nets",move(nets)},{"modules",move(rows)}};
        if(infer&&restricted)doc["eligible_planets"]=planets;
        double process=utility(floor,"ingredients","custom-heat-power");
        double heating=utility(floor,"ingredients","custom-heating-power");
        bool cold=snap.contains("hardware")&&snap.at("hardware").contains("worlds")&&
            snap.at("hardware").at("worlds").contains(planet)&&snap.at("hardware").at("worlds").at(planet).value("heating",false);
        if(process>0||heating>0||cold)doc["heat"]={{"process",process},{"heating",heating}};
        if(!objectives.empty())doc["objectives"]=objectives;
        if(objectives.contains("custom-electric-power"))
            doc["grid_import"]=utility(floor,"ingredients","custom-electric-power");
        if(snap.contains("item_qualities"))for(auto& [key,grades]:snap.at("item_qualities").items())
            if(doc.at("nets").contains(key)&&doc.at("nets").at(key).at("kind")=="item")
                doc["nets"][key]["quality_options"]=grades;
        if(snap.contains("item_stack_sizes"))for(auto& [key,size]:snap.at("item_stack_sizes").items())
            if(doc.at("nets").contains(key)&&doc.at("nets").at(key).at("kind")=="item")
                doc["nets"][key]["stack_size"]=size;
        for(auto k:{"hardware","construction","allowed_devices","adjustable","input_rules","input_layout","input_speed","delivery","surplus_output","outlet_reserves","limit","fixed_machines",
                    "regulation","signals","reserves","input_limits","optimize_beacons","optimization","freshness",
                    "reliability","risk_horizon","production_horizon","space_preference","tile_work","inventory_recovery","stack_multipliers","belt_stacks","material_qualities","sort_qualities"})if(snap.contains(k))doc[k]=snap.at(k);
        return doc;
    }
};
}
// Find a starting cut in each unpowered material cycle. A gross input is
// needed even when its own process returns more of it than it consumes.
// A product of an unrelated blocked row is never a valid initial charge.
static J startingCharges(const J& ir,J& accumulation){
    struct Step {
        string id;
        int count;
        double crafts;
        Rates needs,guaranteed,outputs,rolls,units;
        Names makes,random;
    };
    vector<Step> rows;
    Names ready;
    for(auto& [k,v]:ir.at("nets").items())if(v.at("supply")>0)ready.insert(k);
    for(auto& m:ir.at("modules")){
        Step op{str(m.at("id")),m.at("count"),m.at("crafts")};
        for(auto& p:m.at("ports")){
            string k=str(p.at("net"));
            if(p.at("side")=="out"){
                op.makes.insert(k);
                op.outputs[k]=p.at("amount");
                if(p.contains("probability")||p.value("variable_amount",false)){
                    op.random.insert(k);
                    // A productivity completion rolls the recipe again. Only
                    // combine trials if both completions pay the same lot.
                    double bonus=m.value("bonus",0.);
                    if(!p.value("variable_amount",false)&&(!bonus||!p.value("exempt",0.))){
                        op.rolls[k]=p.at("probability");
                        op.units[k]=op.outputs[k]/(op.rolls[k]*(1.+bonus));
                    }
                }
                else{
                    // A productivity cycle can pay later than the first craft.
                    double base=p.value("exempt",0.);
                    op.guaranteed[k]=base+(op.outputs[k]-base)/(1.+m.value("bonus",0.));
                }
            }else op.needs[k]=p.at("amount");
        }
        if(m.contains("fuel"))op.needs[str(m.at("fuel").at("net"))]+=m.at("fuel").at("amount").get<double>();
        rows.push_back(move(op));
    }
    auto loops=retention::circulation(ir);
    if(loops.empty())return J::array();
    // Reachability starts with continuous supplies only. An enabled step
    // contributes all available products once, regardless of their net sign.
    map<string,vector<size_t>> users,makers;
    for(size_t i=0;i<rows.size();++i){
        for(auto& [key,_]:rows[i].needs)users[key].push_back(i);
        for(auto& key:rows[i].makes)makers[key].push_back(i);
    }
    auto upstream=[&](Names keys){
        vector<string> queue(keys.begin(),keys.end());
        for(size_t q=0;q<queue.size();++q)for(auto i:makers[queue[q]])
            for(auto& [k,_]:rows[i].needs)if(!ready.contains(k)&&keys.insert(k).second)queue.push_back(k);
        return keys;
    };
    using Held=vector<map<string,string>>;
    auto close=[&](Names& materials,const Held& held){
        vector<int> missing;
        vector<size_t> queue;
        for(size_t i=0;i<rows.size();++i){
            int n=0;
            for(auto& [key,_]:rows[i].needs)n+=!materials.contains(key);
            missing.push_back(n);
            if(!n)queue.push_back(i);
        }
        for(size_t q=0;q<queue.size();++q){
            auto& row=rows[queue[q]];
            for(auto& k:row.makes)if(!held[queue[q]].contains(k)&&materials.insert(k).second)
                for(size_t i:users[k])if(!--missing[i])queue.push_back(i);
        }
        return missing;
    };
    // Before a random drop, a full sibling output can halt the source,
    // either via a real stock signal or the machine output itself. A sink
    // which first needs the missing material cannot relieve this pressure.
    const auto rules=retention::derive(ir,loops);
    Names keys;
    for(auto& [key,_]:loops)if(!ready.contains(key))keys.insert(key);
    auto relevant=upstream(move(keys));
    struct Gate {size_t row;string product;Names siblings;};
    vector<Gate> gates;
    for(size_t i=0;i<rows.size();++i){
        auto& source=rows[i];
        for(auto& key:source.random)if(relevant.contains(key)&&!source.needs.contains(key)){
            Gate gate{i,key,{}};
            for(auto& stock:source.makes)if(stock!=key&&ir.at("nets").at(stock).at("demand")==0)
                gate.siblings.insert(stock);
            if(!gate.siblings.empty())gates.push_back(move(gate));
        }
    }
    // A reachable converter is not a sink if any surplus it makes
    // will fill up in turn. Work backwards from accessible exits and
    // disposal, allowing a step only once every net product can drain.
    auto drainable=[&](vector<int> waiting){
        map<string,vector<size_t>> producers;
        vector<size_t> queue;
        Names drains;
        auto balance=[](const Step& op,const string& k){
            return (op.outputs.contains(k)?op.outputs.at(k):0.)-(op.needs.contains(k)?op.needs.at(k):0.);
        };
        for(size_t i=0;i<rows.size();++i)if(!waiting[i]){
            for(auto& k:rows[i].makes)if(balance(rows[i],k)>1.e-8&&ir.at("nets").at(k).at("demand")==0){
                producers[k].push_back(i);
                ++waiting[i];
            }
            if(!waiting[i])queue.push_back(i);
        }
        for(size_t q=0;q<queue.size();++q){
            auto& op=rows[queue[q]];
            for(auto& [k,_]:op.needs)if(balance(op,k)<-1.e-8&&drains.insert(k).second)
                for(auto i:producers[k])if(!--waiting[i])queue.push_back(i);
        }
        return drains;
    };
    // A random output becomes a dependable source only after every
    // sibling can drain without that drop. Test the same condition again
    // for a proposed priming set: priming may release a precursor upstream.
    auto start=[&](Names& fed,Held& held){
        held.resize(rows.size());
        for(auto& g:gates)held[g.row][g.product]=*g.siblings.begin();
        for(;;){
            auto missing=close(fed,held);
            if(gates.empty())return missing;
            auto drains=drainable(missing);
            Names tested;
            // A full sibling is itself available to the disposal line.
            // Give it only to this probe, never to the starting inventory.
            auto blockedStock=[&](const string& k){
                if(!fed.contains(k)&&tested.insert(k).second){
                    auto probe=fed;
                    probe.insert(k);
                    if(drainable(close(probe,held)).contains(k))drains.insert(k);
                }
                return !drains.contains(k);
            };
            bool opened=false;
            for(auto& g:gates)if(held[g.row].contains(g.product)){
                auto blocked=ranges::find_if(g.siblings,blockedStock);
                if(blocked!=g.siblings.end())held[g.row][g.product]=*blocked;
                else{held[g.row].erase(g.product);opened=true;}
            }
            if(!opened)return missing;
        }
    };
    Held blocked;
    auto missing=start(ready,blocked);
    J charges=J::array();
    if(ranges::all_of(missing,[](int n){return !n;}))return charges;
    // A recipe can require several missing catalysts at once. Take a
    // sufficient set and drop each redundant seed, expensive sites first.
    auto returns=[&](const Step& op,const retention::Loop& loop){
        return ranges::any_of(op.makes,[&](auto& product){
            auto it=loops.find(product);
            return it!=loops.end()&&it->second.component==loop.component;
        });
    };
    Names seeds;
    vector<tuple<bool,int,string>> order;
    for(auto& [key,loop]:loops)if(!ready.contains(key)){
        int boxes=0;
        for(size_t i:users[key])if(returns(rows[i],loop))boxes+=rows[i].count;
        bool solid=ir.at("nets").at(key).at("kind")=="item";
        order.emplace_back(solid,solid?boxes:1,key);
        seeds.insert(key);
    }
    auto resolve=[&](){
        auto fed=ready;
        fed.insert(seeds.begin(),seeds.end());
        Held pending;
        return start(fed,pending);
    };
    auto full=resolve();
    for(size_t i=0;i<rows.size();++i)if(full[i])
        throw invalid_argument(fcc::tr("回路缺少能持续供料的上游工序 ","The loop lacks a continuous upstream supply of ")+rows[i].id);
    ranges::sort(order,greater{});
    for(auto& [_,cost,key]:order){
        seeds.erase(key);
        if(ranges::any_of(resolve(),[](int n){return n>0;}))seeds.insert(key);
    }
    for(auto& key:seeds){
        auto& loop=loops.at(key);
        auto& net=ir.at("nets").at(key);
        J reasons=J::array();
        auto related=upstream({key});
        for(auto& g:gates)if(related.contains(g.product)&&blocked[g.row].contains(g.product)){
            auto& source=rows[g.row];
            auto& stock=blocked[g.row].at(g.product);
            J reason={{"line",source.id},{"stock",stock}};
            auto r=rules.find(stock);
            if(!source.random.contains(stock)||r==rules.end()||!r->second.deficit||loops.at(stock).producers.contains(source.id)||
                !ranges::any_of(source.needs,[&](auto& e){return ir.at("nets").at(e.first).at("kind")=="item";}))
                reason["capacity"]=true;
            if(ir.at("nets").at(stock).at("kind")=="fluid")reason["fluid"]=true;
            reasons.push_back(move(reason));
        }
        // Replace an external seed only when the actual cold source can
        // run on its own and one measured inventory controls the sibling.
        // A single guaranteed positive return can propagate one first lot.
        if(reasons.size()==1&&!reasons[0].value("capacity",false)&&net.at("kind")=="item"&&
           loop.withdrawals.size()==1&&rules.contains(key)&&!rules.at(key).deficit){
            string stock=reasons[0].at("stock");
            auto& buffer=rules.at(stock);
            auto& source=*ranges::find(rows,str(reasons[0].at("line")),&Step::id);
            auto& [line,lot]=*loop.withdrawals.begin();
            auto& consumer=*ranges::find(rows,line,&Step::id);
            auto available=[&](auto& e){return e.first==key||ready.contains(e.first);};
            if(!buffer.fluid&&!buffer.exported&&source.outputs.size()==2&&source.rolls.contains(key)&&
               source.rolls.contains(stock)&&!source.needs.contains(key)&&!source.needs.contains(stock)&&
               ranges::all_of(source.needs,available)&&ranges::all_of(consumer.needs,available)&&
               consumer.guaranteed[key]>consumer.needs.at(key)+1.e-8&&
               nearly(buffer.fresh,source.outputs.at(stock)*source.crafts,1.e-8)){
                double chance=source.rolls.at(key);
                double amount=source.units.at(key);
                double perRoll=source.units.at(stock);
                ensure(amount>=1-1.e-9&&perRoll>=1-1.e-9,fcc::tr("概率启动单次产出无效 ","Invalid per-craft output for probabilistic startup: ")+key);
                auto& fill=accumulation[stock];
                fill={{"material",key},{"batch",lot},{"chance",chance},{"per_roll",ceil(perRoll-1.e-9)},
                      {"successes",max(1,int(ceil(lot/amount-1.e-9)))}};
                probability::sizeBuffer(fill,probability::reliability(ir));
                continue;
            }
        }
        auto record=[&](J charge){
            charge["material"]=key;
            if(!reasons.empty())charge["blocked_sources"]=reasons;
            charges.push_back(move(charge));
        };
        if(net.at("kind")=="fluid"){
            record({{"kind","fluid"},{"temperature",net.value("temperature",25.)},{"wave",loop.wave},
                    {"working",loop.working},{"margin",loop.lot},{"steps",loop.steps}});
            continue;
        }
        // Only cyclic consumers receive a charge. Ordinary customers wait
        // for production. Allow a complete multi-step pipeline to fill
        // even if a later recipe needs several upstream batches to start.
        for(size_t i:users[key])if(returns(rows[i],loop)){
            auto& op=rows[i];
            double batches=op.makes.contains(key)?1.:ceil(double(loop.working+loop.lot)/loop.wave);
            double units=ceil(op.needs.at(key)*batches-1.e-9);
            ensure(units>=1&&units<=65535,fcc::tr("初始投料量超出范围 ","Initial charge out of range: ")+key);
            J charge={{"kind","item"},{"line",op.id},{"count",int(units)},{"machines",op.count}};
            if(op.count>1&&op.guaranteed[key]>op.needs.at(key)+1.e-8&&
               ranges::all_of(op.needs,[&](auto& e){return e.first==key||ready.contains(e.first);}))
                charge["shared"]=true;
            record(move(charge));
        }
    }
    return charges;
}
J lower(const J& snapshot){
    ensure(snapshot.is_object()&&!snapshot.contains("stock"),fcc::tr("请选择连续生产计划或生产 IR","Choose a continuous production plan or production IR"));
    J ir;
    if(snapshot.contains("schema")){
        ensure(snapshot.at("schema")=="factorycc.production.v1",fcc::tr("需要生产 IR 或 Planner 快照","Expected production IR or a Planner snapshot"));
        ir=snapshot;
    }else{
        if(snapshot.contains("schema_version")&&snapshot.at("schema_version")!=1)
            throw Issue(Outcome::Unsupported,"SNAPSHOT_VERSION",
                fcc::tr("无法读取该版本的规划快照，请用当前 Mod 重新采集。","Unsupported planner snapshot version. Capture it again with the current mod."));
        ensure(snapshot.contains("planner")&&snapshot.contains("recipes")&&snapshot.contains("evaluated"),
               fcc::tr("请导入包含配方和实测设备的 Planner 快照，或 FactoryCC 生产 IR","Import a Planner snapshot containing recipes and measured equipment, or FactoryCC production IR"));
        ir=Reader(snapshot).read();
    }
    if(snapshot.value("logistics","auto")!="auto")throw Issue(Outcome::Unsupported,"FIXED_LOGISTICS",
        fcc::tr("不支持固定物流网络","Fixed logistics networks are unsupported"));
    if(!ir.contains("space"))ir["space"]="free";
    if(!ir.contains("search"))ir["search"]="joint";
    if(!ir.contains("logistics"))ir["logistics"]="auto";
    if(!ir.contains("optimization"))ir["optimization"]={{"mode","auto"},{"auto_workers",true},{"auto_limit",!ir.contains("limit")}};
    const J initial={{"limit",12},{"delivery","belt"},{"regulation","off"},{"signals","auto"},{"input_layout","distributed"},
                     {"input_speed",0},{"fixed_machines",true}};
    for(auto& [key,value]:initial.items())if(!ir.contains(key))ir[key]=value;
    if(!ir.contains("risk_horizon"))for(auto& m:ir.at("modules"))
        if(ranges::any_of(m.at("ports"),probability::randomPin)){ir["risk_horizon"]=3600;break;}
    J accumulation=J::object();
    auto charges=startingCharges(ir,accumulation);
    if(ir.contains("accumulation"))ensure(ir.at("accumulation")==accumulation,fcc::tr("启动缓冲与生产闭环不符","Startup buffer does not match the production loop"));
    if(!accumulation.empty()){
        ir["reliability"]=probability::reliability(ir);
        ir["accumulation"]=move(accumulation);
    }
    if(ir.contains("startup"))ensure(ir.at("startup")==charges,fcc::tr("启动投料与生产闭环不符","Initial charge does not match the production loop"));
    if(!charges.empty()){
        ir["startup"]=charges;
        ir["startup_mode"]=snapshot.value("startup_mode","manual");
    }
    return ir;
}
}
