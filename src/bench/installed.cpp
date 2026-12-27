#include "installed.hpp"
#include <deque>
#include <limits>

namespace fcc::service {
Count countOf(const J& n){
    // Lua counters are numeric. Never silently truncate a fractional amount.
    ensure(n.is_number(),"not_numeric");
    const auto v=n.get<double>();
    ensure(v>=0&&v<=numeric_limits<uint32_t>::max()&&v==floor(v),"count_range");
    return static_cast<Count>(v);
}
Count amount(const J& row,const string& field,const string& material){
    const auto& values=row.at(field);
    ensure(values.is_object(),"missing_inventory");
    return values.contains(material)?countOf(values.at(material)):0;
}
const J& sample(const J& state,const string& table,Id id){
    return state.at(table).at(to_string(id));
}
namespace {
Id entity(const J& n){
    const auto v=countOf(n);
    ensure(v>0&&v<=numeric_limits<Id>::max(),"entity");
    return static_cast<Id>(v);
}
bool fixed(const J& p){
    if(!p.contains("amount")||p.contains("amount_min")||p.contains("amount_max")||
       p.value("extra_count_fraction",0.)!=0||p.value("probability",1.)!=1||
       p.value("independent_probability",1.)!=1)return false;
    if(p.contains("shared_probability")){
        const auto& interval=p.at("shared_probability");
        if(interval.at("min")!=0||interval.at("max")!=1)return false;
    }
    const auto v=p.at("amount").get<double>();
    return v>0&&v<=numeric_limits<int>::max()&&floor(v)==v;
}
using Materials=map<string,const J*>;
Count quantum(const J& live,const J& material,bool output){
    if(material.at("quality")!=live.at("quality"))return 0;
    if(output&&(live.at("productivity")!=0||live.at("quality_effect")!=0))return 0;
    Count sum=0;
    for(const auto& p:live.at(output?"products":"ingredients")){
        if(p.at("type")!="item"||p.at("name")!=material.at("prototype"))continue;
        if(!fixed(p)||(p.contains("quality")&&p.at("quality")!=material.at("quality")))return 0;
        sum+=countOf(p.at("amount"));
        if(sum>numeric_limits<int>::max())return 0;
    }
    return sum;
}

// Superset reachability for ruling OUT an alternative feed. Merge belt sides
// and ignore filters here only. Do not infer actual flow or capacity from it.
struct Origins {
    set<Id> belts;
    map<Id,vector<Id>> next;
    map<Id,set<string>> items;
    deque<Port> queue;
    void add(Id id,const string& key){
        if(items[id].insert(key).second)queue.emplace_back(id,key);
    }
    Origins(const J& contract,const J& trace,const Installed& g){
        for(const auto& e:trace.at("belts")){
            auto i=entity(e.at("id"));
            belts.insert(i);
            for(const auto& a:e.at("edges"))next[i].push_back(entity(a.at(1)));
            for(const auto& j:e.at("outputs"))next[i].push_back(entity(j));
            if(e.contains("tunnel"))next[i].push_back(entity(e.at("tunnel")));
        }
        for(const auto& p:contract.at("boundary").at("ports"))
            if(p.at("role")=="input")add(entity(p.at("entity")),str(p.at("material")));
        for(auto& [id,m]:g.machines)
            for(auto& [key,n]:m.output)add(id,key);
        for(auto& [id,a]:g.arms){
            if(!g.machines.contains(a.from)&&!belts.contains(a.from))add(a.from,"");
            if(!g.machines.contains(a.to))next[a.from].push_back(a.to);
        }
        while(!queue.empty()){
            auto [id,k]=move(queue.front());queue.pop_front();
            for(auto j:next[id])add(j,k);
        }
    }
    bool possible(Id i,const string& k)const{
        auto it=items.find(i);
        return it==items.end()||it->second.contains("")||it->second.contains(k);
    }
};
} // namespace

Installed::Installed(const J& contract,const J& trace){
    ensure(trace.at("schema")=="factorybench.service.v1","service_schema");
    Materials materials;
    for(auto& m:contract.at("materials"))materials.emplace(str(m.at("id")),&m);
    map<Id,const J*> live;
    for(auto& m:trace.at("machines"))ensure(live.emplace(entity(m.at("id")),&m).second,"duplicate_machine");
    for(auto& op:contract.at("production").at("operations")){
        for(auto& unit:op.at("machines")){
            auto id=entity(unit.at("entity"));
            auto& raw=*live.at(id);
            ensure(raw.at("recipe")==op.at("recipe")&&raw.at("quality")==op.value("recipe_quality","normal"),
                   "recipe_identity");
            ensure(machines.try_emplace(id).second,"duplicate_machine");
            auto& m=machines.at(id);
            m.load=unit.at("load");
            for(auto& p:op.at("ports")){
                const auto key=str(p.at("net"));
                const auto& mat=*materials.at(key);
                if(mat.at("kind")!="item")continue;
                const bool out=p.at("side")=="out";
                const bool fuel=op.contains("fuel")&&op.at("fuel").at("net")==key;
                const auto batch=trace.at("perishable").contains(key)||fuel?0:quantum(raw,mat,out);
                (out?m.output:m.input)[key]=batch;
            }
        }
    }
    ensure(machines.size()==live.size(),"machine_coverage");
    for(auto& e:trace.at("arms")){
        auto id=entity(e.at("id"));
        Arm a{e.contains("pick")?entity(e.at("pick")):0,e.contains("drop")?entity(e.at("drop")):0,
              e.at("variable")==false?countOf(e.at("hand")):0};
        ensure(arms.emplace(id,a).second,"duplicate_arm");
        if(machines.contains(a.from))machines.at(a.from).outgoing.push_back(id);
        if(machines.contains(a.to))machines.at(a.to).incoming.push_back(id);
    }
    for(auto& e:contract.at("equipment").at("installed"))
        if(e.value("group","")=="arms")ensure(arms.contains(entity(e.at("entity"))),"arm_coverage");
    const Origins domain(contract,trace,*this);
    for(auto& [v,m]:machines){
        for(auto& [key,batch]:m.input){
            Cut cut{v,key,{},{},{}};
            string why;
            if(!batch)why="unverified_batch";
            for(auto h:m.incoming){
                auto& arm=arms.at(h);
                if(!domain.possible(arm.from,key))continue;
                if(!arm.from)why="missing_pickup";
                if(machines.contains(arm.from)){
                    auto& outputs=machines.at(arm.from).output;
                    if(!outputs.contains(key))continue;
                    if(arm.from==v)why="self_return";
                    if(!outputs.at(key))why="unverified_batch";
                    cut.sources.insert(arm.from);
                    cut.monitored.push_back(h);
                }else cut.other.push_back(h);
            }
            // With no direct source the independently measured upstream
            // boundary is the set of pickup events on all incoming hands.
            if(cut.sources.empty())cut.monitored.swap(cut.other);
            if(cut.monitored.empty()&&why.empty())why="missing_path";
            for(auto h:cut.monitored)if(!arms.at(h).hand)why="variable_hand_limit";
            if(!why.empty())unknown.push_back({{"receiver",v},{"material",key},{"reason",why}});
            else cuts.push_back(move(cut));
        }
    }
}
} // namespace fcc::service
