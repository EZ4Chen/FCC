#pragma once
#include "search/state.hpp"

namespace physical {

// Bound the number of occupied perimeter positions, independently of the
// layout. A short arm blocks a second base behind it. In its place allow
// even two long arms, and let mixed belts divide their swing time freely.
// Adjustable arms can approach from other angles, so this bound is invalid.
optional<J> transferDeficit(const Problem& p){
    if(p.hw.adjustable||p.hw.arms.empty())return {};
    for(auto& m:p.modules){
        auto [w,h]=m.dimensions;
        int positions=2*(w+h)*m.count;
        double inputSlots=0,outputSlots=0,input=0,output=0,binLoad=0;
        for(auto& pin:m.pins)if(!pin.fluid){
            double peak=0,shared=0;
            for(auto& a:p.hw.arms){
                double rate=p.hw.hand(a,pin.key)*a.swings;
                peak=max(peak,rate);
                shared=max(shared,a.reach==2?2*rate:p.hw.beltRate(a,pin.key));
            }
            peak=max(peak,shared);
            // With k dedicated positions the remaining load costs at least
            // (q-k*peak)/shared. Its minimum is at floor(q/peak) or ceil.
            auto slots=[&](double q){
                double whole=floor(q/peak);
                return whole+min(1.,(q-whole*peak)/shared);
            };
            double back=m.draw.contains(pin.key)?m.draw.at(pin.key):0.;
            double in=(back?back:max(0.,-pin.amount))*m.crafts;
            double out=max(0.,pin.amount+back)*m.crafts;
            input+=in;output+=out;
            inputSlots+=slots(in);
            outputSlots+=slots(out);
            binLoad+=out/peak;
        }
        // Only outgoing items may bypass the perimeter. Even a perfect
        // discharge bin cannot help the inserters feeding the machine.
        bool bin=m.ejection&&binLoad<=4*m.count+eps;
        double need=inputSlots+(bin?0.:outputSlots);
        if(need<=positions+eps)continue;
        return J{{"module",m.key},{"recipe",m.recipe},{"machine",m.name},{"count",m.count},
                 {"input_only",bin},
                 {"input_rate",input},{"output_rate",output},{"required_positions",ceil(need-eps)},
                 {"available_positions",positions},{"automatic_discharge",bool(m.ejection)}};
    }
    return {};
}

// Zero selects the requested machine. Positive entries refer to measured
// catalogue positions in the original IR, before pooling or resizing.
using Equipment=vector<int>;
const J& device(const J& row,int index){
    return index?row.at("equipment").at(index-1):row;
}
bool hasEquipment(const J& ir){
    return !ir.value("fixed_machines",true)&&ranges::any_of(ir.at("modules"),[](const J& m){
        return m.contains("equipment")&&!m.at("equipment").empty();
    });
}
// Return the speed minimum separately. The rate estimate in row["count"]
// models one way to place arms, not a lower bound on every installation.
int sizeRow(const Hardware& hw,J& row,const J& nets,int index){
    if(index){
        const auto& chosen=device(row,index);
        row.erase("exposure");
        for(auto k:{"machine","speed","watts","size","upgrades","inventory","fluid_ports","bonus"})
            row[k]=chosen.at(k);
        for(auto k:{"module_slots","electric","machine_type","quality"}){
            if(chosen.contains(k))row[k]=chosen.at(k);
            else row.erase(k);
        }
    }
    row.erase("equipment");
    double crafts=row.at("crafts");
    vector<pair<double,string>> rates;
    int liquids=0;
    for(auto& port:row.at("ports")){
        auto& net=nets.at(port.at("net").get<string>());
        if(net.at("kind")=="fluid"){++liquids;continue;}
        rates.emplace_back(crafts*port.at("amount").get<double>(),port.at("net").get<string>());
    }
    if(row.contains("fuel"))rates.emplace_back(crafts*row["fuel"]["amount"].get<double>(),row["fuel"]["net"].get<string>());
    ranges::sort(rates,greater<>());
    // A manifold leaves one clear face. The second belt on each free face
    // uses a long arm, so throughput can require more machines than speed.
    int width=row.at("size").at(0);
    int floorCount=1;
    for(int i=0;i<int(rates.size());++i){
        auto& [rate,key]=rates[i];
        double limit=i<(liquids==1?1:2)?min(4.8,hw.limit(1,key)):hw.limit(2,key);
        // Multiple independent arms fit on a large open face. Leave a
        // physical slot for the secondary feeder and for any crossed pipe.
        if(width>=4&&liquids&&i==0&&rates.size()<=2)
            limit=min(hw.lane(key),min(4.8,hw.limit(1,key))*(width-1));
        if(limit>0)floorCount=max(floorCount,int(ceil(rate/limit-1e-9)));
    }
    double speed=row.at("speed");
    require(isfinite(speed)&&speed>0,"invalid equipment rating");
    int minimum=fcc::beacons::required(row,speed);
    bool isolated=minimum==1&&width>=3&&
        (!liquids||(liquids==1&&(rates.size()==1||(width>=4&&rates.size()>=4))));
    row["count"]=max(minimum,isolated?1:floorCount);
    return minimum;
}

// Fixed-machine rows encode distinct installed machines. When that
// constraint is released, only jobs with identical normalized recipes and
// the same measured choices may pool their work before integer rounding.
bool poolable(const J& a,const J& b){
    return a.contains("equipment")&&!a.at("equipment").empty()&&b.contains("equipment")&&
           a.at("recipe")==b.at("recipe")&&a.at("cycle")==b.at("cycle")&&
           a.at("ports")==b.at("ports")&&a.at("equipment")==b.at("equipment")&&
           !a.contains("fuel")&&!b.contains("fuel")&&!a.contains("beacon")&&!b.contains("beacon")&&
           !a.contains("exposure")&&!b.contains("exposure");
}

// A producer that can cover a whole row of consumers by direct insertion
// cannot also serve a belt during the same cycle. Reserve independent
// capacity for the remaining cut before integer rounding. Do this only for
// dry pairs whose dominant transfer would otherwise exceed a blue lane.
struct DirectLoad {
    double rate=0;
    int count=0,width=0;
};
bool pairInterface(const J& row,const J& nets){
    return row.at("ports").size()+int(row.contains("fuel"))<=3&&
        ranges::none_of(row.at("ports"),[&](const J& pin){
            return nets.at(pin.at("net").get<string>()).at("kind")=="fluid";
        });
}
void reserveDirect(J& row,DirectLoad load,double maxTransfer){
    if(load.count==0||row.at("size").at(0)!=load.width)return;
    double yield=0;
    for(auto& pin:row.at("ports"))if(pin.at("side")=="out")yield=pin.at("amount");
    double single=min(maxTransfer,yield*row.at("speed").get<double>()/row.at("cycle").get<double>());
    if(load.rate>single*load.count+eps)return;
    double remainder=row.at("crafts").get<double>()*yield-load.rate;
    if(remainder<=eps)return;
    int n=load.count+int(ceil(remainder/single-1e-9));
    row["count"]=max(n,row.at("count").get<int>());
}

using Counts=vector<int>;
struct MachineCounts {
    Counts nominal,minimum;
    vector<Counts> other;
    static bool fits(const Counts& v){return accumulate(v.begin(),v.end(),0LL)<=4096;}
    bool covers(const Counts& v)const{
        if(v.size()!=nominal.size()||!fits(v))return false;
        for(size_t i=0;i<v.size();++i)if(v[i]<minimum[i])return false;
        return true;
    }
    bool listed(const Counts& v)const{
        for(size_t i=0;i<v.size();++i)if(v[i]>nominal[i])return ranges::find(other,v)!=other.end();
        return true;
    }
    void add(const Counts& v){
        if(covers(v)&&!listed(v))other.push_back(v);
    }
    // Probe both the nearest reduction and the fastest measured combination.
    // Visit the remaining integer allocations lazily under the same budget.
    template<class Visit>
    bool alternatives(Visit visit)const{
        Counts near=nominal;
        for(size_t i=0;i<near.size();++i)if(near[i]>minimum[i])--near[i];
        if(near!=nominal&&fits(near)&&!visit(near))return false;
        if(minimum!=near&&!visit(minimum))return false;
        for(auto& v:other)if(!visit(v))return false;
        if(minimum==nominal)return true;
        Counts v=minimum;
        int total=accumulate(v.begin(),v.end(),0);
        while(true){
            size_t i=0;
            while(i<v.size()&&(v[i]==nominal[i]||total==4096)){
                total-=v[i]-minimum[i];v[i]=minimum[i];++i;
            }
            if(i==v.size())return true;
            ++v[i];++total;
            if(v!=nominal&&v!=near&&!visit(v))return false;
        }
    }
};
void installCounts(J& production,const Counts& counts){
    auto& rows=production.at("modules");
    for(size_t i=0;i<rows.size();++i){
        auto& row=rows[i];
        if(counts.at(i)<row.at("count")){
            auto* sample=fcc::beacons::reading(row,counts[i]);
            require(sample&&production.value("optimize_beacons",true),"missing coverage for machine count");
            row["beacon"]["count"]=sample->at("count");
            row["speed"]=sample->at("speed");
            row["watts"]=sample->at("watts");
        }
        row["count"]=counts[i];
    }
}
// Fix the gross recipe of joint outputs and recirculation. Their material
// balances are boundary conditions for the remaining single-output DAG.
bool sizeMachines(J& production,const Hardware& hw,const Equipment& choice,MachineCounts& counts){
    auto loops=retention::circulation(production);
    double maxTransfer=DirectMoves(hw).upper;
    auto& rows=production.at("modules");
    auto& nets=production.at("nets");
    map<string,int> pending;
    map<string,double> need;
    map<string,vector<int>> makers;
    map<string,DirectLoad> direct;
    require(choice.empty()||choice.size()==rows.size(),"incomplete equipment selection");
    auto selected=[&](int i){return choice.empty()?0:choice.at(i);};
    vector<bool> absorbed(rows.size());
    Counts minimum(rows.size()),requested;
    if(ranges::all_of(choice,[](int i){return !i;}))
        for(auto& row:rows)requested.push_back(row.at("count"));
    bool replan=false;
    for(auto& [k,n]:nets.items()){
        pending[k]=0;
        need[k]=n.at("demand");
    }
    for(int i=0;i<int(rows.size());++i){
        auto& row=rows[i];
        require(!row.contains("sources"),"expected independent equipment requests");
        auto& hardware=device(row,selected(i));
        if(selected(i)&&row.contains("fuel"))return false;
        if(selected(i))require(hardware.at("upgrades").is_array()&&
            hardware.value("beacon",J(nullptr))==row.value("beacon",J(nullptr)),"equipment changes recipe contract");
        double ratio=(1.+hardware.at("bonus").get<double>())/(1.+row.at("bonus").get<double>());
        int outputs=0;
        bool cycle=false,changed=false;
        for(auto& pin:row.at("ports"))if(pin.at("side")=="out"){
            ++outputs;
            cycle|=loops.contains(pin.at("net").get<string>());
            changed|=ratio!=1.&&pin.at("amount").get<double>()!=pin.value("exempt",0.);
        }
        require(outputs>0||row.contains("service"),"production stage without output");
        if(outputs>1||cycle||row.contains("service")){
            if(changed)return false;
            for(auto& pin:row.at("ports"))
                need.at(pin.at("net").get<string>())+=(pin.at("side")=="out"?-1.:1.)*
                    pin.at("amount").get<double>()*row.at("crafts").get<double>();
            if(row.contains("fuel"))need.at(row.at("fuel").at("net").get<string>())+=
                row.at("fuel").at("amount").get<double>()*row.at("crafts").get<double>();
            minimum[i]=sizeRow(hw,row,nets,selected(i));
            continue;
        }
        replan|=changed;
        for(auto& port:row.at("ports")){
            string key=port.at("net");
            if(port.at("side")=="out")makers[key].push_back(i);
            else ++pending.at(key);
        }
        if(row.contains("fuel"))++pending.at(row.at("fuel").at("net").get<string>());
    }
    vector<string> ready;
    for(auto& [k,n]:pending)if(n==0)ready.push_back(k);
    for(size_t step=0;step<ready.size();++step){
        string key=ready[step];
        double amount=need.at(key);
        auto& net=nets.at(key);
        if(makers[key].empty()){
            double supply=net.at("supply");
            if(replan){
                if(supply==0){if(abs(amount)>1e-7)return false;}
                else{
                    if(amount<=0)return false;
                    net["supply"]=amount;
                }
            }
            continue;
        }
        // A material can be both imported and made here. Preserve the
        // requested share of every source when downstream demand changes.
        double external=net.at("supply"),gross=external;
        for(int i:makers[key])for(auto& x:rows[i].at("ports"))if(x.at("side")=="out")
            gross+=rows[i].at("crafts").get<double>()*x.at("amount").get<double>();
        if(replan&&amount<=0)return false;
        if(replan&&external>0){
            net["supply"]=external*amount/gross;
        }
        vector<int> groups;
        for(int i:makers[key]){
            auto& row=rows[i];
            double crafts=row.at("crafts");
            if(replan){
                double bonus=device(row,selected(i)).at("bonus");
                for(auto& x:row.at("ports"))if(x.at("side")=="out"){
                    double old=x.at("amount"),exempt=x.value("exempt",0.);
                    double ratio=(1+bonus)/(1+row.at("bonus").get<double>());
                    double fraction=exempt/old;
                    double factor=fraction+(1-fraction)*ratio;
                    crafts*=amount/(gross*factor);
                    x["amount"]=old*factor;
                }
                row["crafts"]=crafts;
            }
            auto prior=ranges::find_if(groups,[&](int id){
                return selected(i)>0&&selected(id)==selected(i)&&poolable(rows[id],row);
            });
            if(prior==groups.end())groups.push_back(i);
            else{
                auto& group=rows[*prior];
                if(!group.contains("sources"))group["sources"]=J::array({group.at("id")});
                group["sources"].push_back(row.at("id"));
                group["crafts"]=group.at("crafts").get<double>()+crafts;
                absorbed[i]=true;
            }
        }
        for(int i:groups){
            auto& row=rows[i];
            double crafts=row.at("crafts");
            int count=row.contains("sources")?int(row.at("sources").size()):1;
            bool terminal=net.at("demand").get<double>()>0;
            minimum[i]=sizeRow(hw,row,nets,selected(i));
            bool dry=pairInterface(row,nets);
            if(!terminal&&groups.size()==1&&dry&&direct.contains(key))
                reserveDirect(row,direct.at(key),maxTransfer);
            auto debit=[&](const J& pin){
                string input=pin.at("net");
                double q=pin.at("amount");
                if(dry&&q*crafts>hw.lane(input)+eps&&q*crafts>direct[input].rate)
                    direct[input]={q*crafts,row.at("count"),row.at("size").at(0)};
                need.at(input)+=q*crafts;
                pending.at(input)-=count;
                if(!pending.at(input))ready.push_back(input);
            };
            for(auto& x:row.at("ports"))if(x.at("side")=="in")debit(x);
            if(row.contains("fuel"))debit(row.at("fuel"));
        }
    }
    require(ready.size()==nets.size(),"cyclic equipment dependencies");
    // Keep the original loads and the estimated transfer capacity as
    // distinct count choices. They compete with the speed minimum under
    // one budget. No count estimate can reject another allocation.
    J installed=J::array();
    Counts transport;
    bool optimize=production.value("optimize_beacons",true);
    for(int i=0;i<int(rows.size());i++)if(!absorbed[i]){
        auto& row=rows[i];
        int best=minimum[i];
        if(optimize&&fcc::beacons::measured(row))for(auto& v:row.at("beacon").at("profile"))
            if(v.at("count")>0)best=min(best,fcc::beacons::required(row,v.at("speed")));
        counts.minimum.push_back(best);
        counts.nominal.push_back(minimum[i]);
        transport.push_back(row.at("count"));
        row["count"]=minimum[i];
        installed.push_back(move(row));
    }
    if(!MachineCounts::fits(counts.minimum))return false;
    counts.add(requested);
    counts.add(transport);
    rows=move(installed);
    return true;
}
// All count allocations of a rebalanced equipment choice draw the same
// external rates. Only explicit limits can give a quota clock headroom.
double inputScale(const J& ir){
    if(!ir.contains("input_limits")||ir.at("input_limits").empty())return 1.;
    double scale=numeric_limits<double>::infinity();
    for(auto& [key,value]:ir.at("input_limits").items()){
        double supply=ir.at("nets").at(key).at("supply"),ceiling=value;
        if(supply<=0||!fcc::rates::atMost(supply,ceiling))throw Blocked("input limit",-1,key);
        scale=min(scale,ceiling/supply);
    }
    return scale;
}
void restoreMachines(J& production,const Hardware& hw,const J& selection){
    auto choice=selection.value("equipment",Equipment{});
    if(hasEquipment(production)){
        require(choice.size()==production.at("modules").size()&&selection.at("equipment")==J(choice)&&
                ranges::all_of(selection.at("equipment"),[](const J& v){return v.is_number_integer()&&v>=0;}),
                "invalid equipment selection");
    }
    MachineCounts counts;
    require(sizeMachines(production,hw,choice,counts),"infeasible equipment selection");
    if(!selection.contains("line_counts")){
        require(MachineCounts::fits(counts.nominal),"machine budget exceeded");
        return;
    }
    const auto& supplied=selection.at("line_counts");
    require(supplied.is_array()&&supplied.size()==counts.nominal.size()&&
            ranges::all_of(supplied,[](const J& v){return v.is_number_integer()&&v>0&&v<=4096;}),
            "invalid machine counts");
    auto chosen=supplied.get<Counts>();
    require(chosen!=counts.nominal&&counts.covers(chosen)&&counts.listed(chosen),"unavailable machine counts");
    installCounts(production,chosen);
}

// Visit the original assignment, the catalogue extremes, then mixed choices.
// Bound enumeration by the trial budget without building a Cartesian product.
template<class Visit>
bool equipmentChoices(const J& ir,Visit visit){
    if(!hasEquipment(ir))return visit(Equipment{});
    const auto& rows=ir.at("modules");
    Equipment original(rows.size()),fast=original,productive=original,last=original;
    for(int i=0;i<int(rows.size());++i){
        const auto& row=rows.at(i);
        if(!row.contains("equipment")||row.contains("fuel"))continue;
        last[i]=int(row.at("equipment").size());
        for(int j=1;j<=last[i];++j){
            auto& d=device(row,j);
            if(d.at("speed")>device(row,fast[i]).at("speed"))fast[i]=j;
            auto rating=[](const J& v){return pair{v.at("bonus").get<double>(),v.at("speed").get<double>()};};
            if(rating(d)>rating(device(row,productive[i])))productive[i]=j;
        }
    }
    set<Equipment> seeds={original,productive,fast,last};
    for(auto* c:{&original,&productive,&fast,&last})if(seeds.erase(*c)&&!visit(*c))return false;
    auto choice=original;
    while(true){
        size_t i=0;
        while(i<choice.size()&&choice[i]==last[i])choice[i++]=0;
        if(i==choice.size())return true;
        ++choice[i];
        if(choice!=productive&&choice!=fast&&choice!=last&&!visit(choice))return false;
    }
}

}
