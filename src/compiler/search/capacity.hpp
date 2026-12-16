#pragma once
#include "search/state.hpp"

namespace physical {

// A catalogue entry describes one recipe in the actual game environment.
// Keep nominal crafts in the IR. Among equal-sized implementations, first
// cover the running demand of downstream machines, then minimize excess.
double chooseEquipment(const Hardware& hw,J& row,const J& nets,double bonus,double running,bool matchSpeed){
    double crafts=row.at("crafts"),cycle=row.at("cycle");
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
            limit=min(hw.lane(),min(4.8,hw.limit(1,key))*(width-1));
        if(limit>0)floorCount=max(floorCount,int(ceil(rate/limit-1e-9)));
    }
    auto rank=[&](const J& device){
        double speed=device.at("speed"),watts=device.at("watts");
        require(isfinite(speed)&&speed>0&&isfinite(watts)&&watts>=0,"invalid equipment rating");
        int n=int(ceil(crafts*cycle/speed-1e-9));
        // A standalone machine may use all four sides, or all slots on the
        // open face of a large casting machine.
        bool isolated=n==1&&row.at("size").at(0).get<int>()>=3&&
            (!liquids||(liquids==1&&(rates.size()==1||(width>=4&&rates.size()>=4))));
        if(!isolated)n=max(n,floorCount);
        bool excess=matchSpeed&&speed*n>crafts*cycle+eps;
        return tuple{excess,n,max(0.,running*cycle-speed*n-eps),speed*n,watts*n};
    };
    const J* choice=!row.contains("sources")&&abs(row.at("bonus").get<double>()-bonus)<eps?&row:nullptr;
    if(row.contains("equipment"))for(auto& device:row.at("equipment")){
        if(abs(device.at("bonus").get<double>()-bonus)>eps)continue;
        if(!choice||rank(device)<rank(*choice))choice=&device;
    }
    if(!choice)throw runtime_error("no measured equipment");
    int count=get<1>(rank(*choice));
    row["count"]=count;
    if(choice!=&row){
        for(auto k:{"machine","speed","watts","size","upgrades","inventory","fluid_ports","bonus"})
            row[k]=choice->at(k);
        for(auto k:{"module_slots","electric","machine_type"}){
            if(choice->contains(k))row[k]=choice->at(k);
            else row.erase(k);
        }
    }
    row.erase("equipment");
    return count*row.at("speed").get<double>()/cycle;
}

// Fixed-machine rows encode distinct installed machines. When that
// constraint is released, only jobs with identical normalized recipes and
// the same measured choices may pool their work before integer rounding.
bool poolable(const J& a,const J& b){
    return a.contains("equipment")&&!a.at("equipment").empty()&&b.contains("equipment")&&
           a.at("recipe")==b.at("recipe")&&a.at("cycle")==b.at("cycle")&&
           a.at("ports")==b.at("ports")&&a.at("equipment")==b.at("equipment")&&
           !a.contains("fuel")&&!b.contains("fuel");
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

// Backpropagate two rates through the single-product DAG. Nominal demand
// preserves each source's share of an intermediate. Running demand accounts
// for continuous extraction at the final machines' actual combined speed.
// Propagating nameplate speed at *every* step would compound spare capacity.
void sizeMachines(J& production,const Hardware& hw){
    double maxTransfer=DirectMoves(hw).upper;
    auto& rows=production.at("modules");
    auto& nets=production.at("nets");
    map<string,int> pending;
    map<string,double> need,running;
    map<string,vector<int>> makers;
    map<string,DirectLoad> direct;
    vector<double> yields;
    vector<bool> absorbed(rows.size());
    bool replan=false,coupled=false;
    for(auto& [k,n]:nets.items()){
        pending[k]=0;
        need[k]=n.at("demand");
    }
    for(int i=0;i<int(rows.size());++i){
        auto& row=rows[i];
        require(!row.contains("sources"),"expected independent equipment requests");
        double bonus=row.at("bonus");
        if(row.contains("equipment")){
            require(row.at("equipment").is_array(),"invalid equipment catalogue");
            for(auto& device:row.at("equipment")){
                require(device.at("size")==row.at("size")&&device.at("upgrades").is_array()&&
                        !row.contains("fuel"),"equipment changes recipe contract");
                bonus=max(bonus,device.at("bonus").get<double>());
            }
        }
        replan|=bonus>row.at("bonus").get<double>()+eps;
        yields.push_back(bonus);
        int outputs=0;
        for(auto& port:row.at("ports")){
            string key=port.at("net");
            if(port.at("side")=="out"){makers[key].push_back(i);++outputs;}
            else ++pending.at(key);
        }
        require(outputs>0,"production stage without output");
        coupled|=outputs>1;
        for(auto& port:row.at("ports"))if(port.at("side")=="in"){
            auto& suppliers=makers[port.at("net").get<string>()];
            coupled|=!suppliers.empty()&&suppliers.back()==i;
        }
        if(row.contains("fuel"))++pending.at(row.at("fuel").at("net").get<string>());
    }
    // Co-products and recirculation couple multiple material balances. One
    // row has exactly one load, even if it has several outgoing nets. Keep
    // its gross recipe and planned crafts, and size only the hardware.
    if(coupled){
        require(!replan,"yield changes need a new coupled production plan");
        for(int i=0;i<int(rows.size());++i){
            auto& row=rows[i];
            chooseEquipment(hw,row,nets,yields[i],row.at("crafts"),false);
        }
        return;
    }
    vector<string> ready;
    for(auto& [k,n]:pending)if(n==0)ready.push_back(k);
    for(size_t step=0;step<ready.size();++step){
        string key=ready[step];
        double amount=need.at(key);
        auto& net=nets.at(key);
        if(makers[key].empty()){
            require(amount>0&&net.at("supply").get<double>()+eps>=amount,
                    "production exceeds original input "+key);
            if(replan)net["supply"]=amount;
            continue;
        }
        double gross=0;
        for(int i:makers[key])for(auto& x:rows[i].at("ports"))if(x.at("side")=="out")
            gross+=rows[i].at("crafts").get<double>()*x.at("amount").get<double>();
        require(gross>0&&amount>0,"unconsumed production "+key);
        vector<int> groups;
        for(int i:makers[key]){
            auto& row=rows[i];
            double crafts=row.at("crafts");
            if(replan){
                for(auto& x:row.at("ports"))if(x.at("side")=="out"){
                    double old=x.at("amount"),exempt=x.value("exempt",0.);
                    double ratio=(1+yields[i])/(1+row.at("bonus").get<double>());
                    double fraction=exempt/old;
                    double factor=fraction+(1-fraction)*ratio;
                    crafts*=amount/(gross*factor);
                    x["amount"]=old*factor;
                }
                row["crafts"]=crafts;
            }
            auto prior=ranges::find_if(groups,[&](int id){
                return abs(yields[id]-yields[i])<eps&&poolable(rows[id],row);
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
            double load=terminal?crafts:crafts*running[key]/amount;
            bool strict=terminal&&!replan&&production.at("delivery")=="belt"&&
                        (rows.size()==1||production.contains("input_limits"));
            double capacity=chooseEquipment(hw,row,nets,yields[i],load,strict);
            bool dry=pairInterface(row,nets);
            if(!terminal&&groups.size()==1&&dry&&direct.contains(key))
                reserveDirect(row,direct.at(key),maxTransfer);
            load=terminal?capacity:min(capacity,load);
            auto debit=[&](const J& pin){
                string input=pin.at("net");
                double q=pin.at("amount");
                if(dry&&q*crafts>hw.lane()+eps&&q*crafts>direct[input].rate)
                    direct[input]={q*crafts,row.at("count"),row.at("size").at(0)};
                need.at(input)+=q*crafts;
                running[input]+=q*load;
                pending.at(input)-=count;
                if(!pending.at(input))ready.push_back(input);
            };
            for(auto& x:row.at("ports"))if(x.at("side")=="in")debit(x);
            if(row.contains("fuel"))debit(row.at("fuel"));
        }
    }
    require(ready.size()==nets.size(),"cyclic equipment dependencies");
    J selected=J::array();
    for(int i=0;i<int(rows.size());i++)if(!absorbed[i])selected.push_back(move(rows[i]));
    rows=move(selected);
}

}
