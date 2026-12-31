#pragma once
#include "search/state.hpp"
#include "placement/transport.hpp"

namespace physical {
// Every substitution preserves the occupied tile and the two hand endpoints.
// The same physical swing has different service rates for belt and direct work.
template<class Service>
inline vector<pair<double,Asset>> strokeArms(const Problem& p,const Module& m,const Asset& a,const string& key,
                                             Service service){
    auto& old=p.hw.at(a.name);
    vector<pair<double,Asset>> choices{{service(a),a}};
    // A full-hand deposit must still wait for exactly the selected layer
    // count. A faster swing is legal only with the same physical action.
    if(old.full&&(a.stack<=1||a.stack!=p.hw.layers(key)))return choices;
    for(auto& spec:p.hw.arms){
        if(spec.full!=old.full||(spec.full&&!p.hw.stacks(spec,key))||spec.name==a.name||
           spec.hand<a.stack||(m.filtered.contains(key)&&!spec.filters))continue;
        auto action=a.stroke.on(old,spec,a.dir);
        if(!action)continue;
        Asset alt=a;
        alt.stroke=*action;
        alt.name=spec.name;
        double rate=service(alt);
        if(rate>choices.front().first+eps)choices.emplace_back(rate,move(alt));
    }
    stable_sort(choices.begin()+1,choices.end(),[&](const auto& x,const auto& y){
        return p.hw.at(x.second.name).cost()<p.hw.at(y.second.name).cost();
    });
    return choices;
}
// A gross inventory is indexed by (machine, material, production/consumption).
// Two different physical arms at that inventory can exchange load even
// when there is no direct hand in the installation.
struct InventoryUse {
    set<pair<int,bool>> seen;
    bool repeated(const Track& track){
        for(auto& tap:track.taps)if(tap.machine>=0&&!seen.emplace(tap.machine,tap.amount>0).second)return true;
        return false;
    }
};
// Gross pins and service capacities are the same for a path and a
// directed port graph. The caller supplies only the transport edges.
struct ContactFlow {
    const Problem& p;
    FactoryState& s;
    const string& key;
    TransferFlow transport;
    struct Slot {int arm,machine;double scale;bool direct;};
    vector<Slot> slots;
    bool contested;
    static bool multipleReceivers(const Problem& p,const FactoryState& s,const string& key){
        if(p.boundary.at(key)<0)return true;
        // Several final goals can be downstream of the *same* input bin.
        // Count this material's receiving inventories, not reachable goals.
        int receiver=-1;
        auto different=[&](int machine){
            if(machine<0||(receiver>=0&&receiver!=machine))return true;
            receiver=machine;
            return false;
        };
        for(auto& hand:s.direct)if(hand.flow.key==key&&different(hand.flow.to))return true;
        for(auto& track:s.tracks)if(track.key==key)
            for(auto& tap:track.taps)if(tap.amount<0&&different(tap.machine))return true;
        return false;
    }
    ContactFlow(const Problem& problem,FactoryState& state,const string& material):
        p(problem),s(state),key(material),contested(p.contestedSupply(key)&&multipleReceivers(p,s,key)){}
    bool movableReceiver(int machine)const{
        // Spare speed is a risk only at a contested withdrawal. A single
        // customer's hands still share the same fixed gross consumption.
        auto& target=s.machines.at(machine);
        return !contested||fcc::rates::atMost(target.capacity(p.module(machine)),target.load);
    }
    void directHands(){
        for(auto& hand:s.direct)if(hand.flow.key==key){
            auto& f=hand.flow;
            // An unregulated competing receiver could consume another user's
            // share. Hold its hand fixed instead of allocating that capacity.
            if(!movableReceiver(f.to))continue;
            transport.hand(f.from,f.to,f.rate,s.assets.at(hand.arm).armRate(p.hw,key));
            slots.push_back({hand.arm,f.from,1.,true});
        }
    }
    bool attach(int at,Tap& u){
        auto& device=s.machines.at(u.machine);
        if(u.amount<0&&!movableReceiver(u.machine))return false;
        double scale=device.hits>=0?device.load/device.capacity(p.module(u.machine)):1.;
        double rate=s.assets.at(u.arm).movingRate(p.hw,key,p.hw.count(),false)*scale;
        transport.attach(at,u.machine,u.amount,rate);
        slots.push_back({u.arm,u.machine,scale,false});
        return true;
    }
    template<class Refine>
    bool assign(Refine&& refine){
        // Prefer the installed equipment. A cut at those rates is not a cut
        // at the maximum allowed rate on the same stroke. Expand only those
        // capacities; the number of bases and every path remain unchanged.
        if(slots.empty())return transport.assign(eps,refine);
        auto installed=transport;
        if(installed.assign(eps,refine))return true;
        struct Change {size_t load;vector<pair<double,Asset>> choices;};
        vector<Change> changes;
        for(size_t i=0;i<slots.size();++i){
            auto [id,machine,scale,direct]=slots[i];
            auto& arm=s.assets.at(id);
            // A dedicated override may be enforcing the burst bound of a
            // competing direct transfer. Keep its service rule and prototype.
            if(direct&&arm.stack)continue;
            auto choices=strokeArms(p,p.module(machine),arm,key,[&](const Asset& a){
                return scale*(direct?a.armRate(p.hw,key):a.movingRate(p.hw,key,p.hw.count(),false));
            });
            if(choices.size()==1)continue;
            for(auto& [rate,_]:choices)transport.flow.raiseCapacity(transport.loads[i].edge,rate);
            changes.push_back({i,move(choices)});
        }
        if(changes.empty()||!transport.assign(eps,refine))return false;
        for(auto& [i,choices]:changes){
            double need=abs(*transport.loads[i].value);
            if(need<=choices.front().first+eps)continue;
            auto chosen=ranges::find_if(choices,[&](auto& alt){return alt.first+eps>=need;});
            require(chosen!=choices.end(),"no actuator for projected flow");
            s.assets[slots[i].arm]=move(chosen->second);
        }
        return true;
    }
};
inline vector<pair<double,Asset>> receiverArms(const Problem& p,const Module& m,const Asset& a,const string& key,bool intake){
    int tier=intake?p.maxTier:p.hw.count();
    return strokeArms(p,m,a,key,[&](const Asset& arm){return arm.movingRate(p.hw,key,tier,intake);});
}

// A pick is selected in local bank coordinates. Only the finished bank
// is rotated, so a placement never changes the chosen lane or swing time.
struct Transfer {
    Asset arm{};
    Point tap{};
    double capacity=0;
    int price=INT_MAX;
    tuple<int,int,double> cost{INT_MAX,INT_MAX,0};
    bool better(const Hardware::Arm& a,double rate)const{
        return a.cost()<cost||(a.cost()==cost&&rate>capacity+eps);
    }
    void consider(const Problem& p,const string& key,Point base,int dir,Point belt,Point machine,
                  Point outward,double load,bool filtered){
        const auto& hw=p.hw;
        bool intake=load<0&&p.boundary.at(key)>0;
        Stroke candidate{belt-base,machine-base,{}};
        if(load>0)swap(candidate.from,candidate.to);
        int height=load>0?hw.layers(key):1;
        for(auto& a:hw.arms){
            if(a.rings.empty()||a.cost()>cost||(height>1?!hw.stacks(a,key):a.full)||(filtered&&a.filters<=0))continue;
            candidate.bias=load>0?outward:(a.offset?Point{}:delta[dir]*-1);
            if(!candidate.legal(a,dir))continue;
            double rate=hw.movingRate(a,key,intake?p.maxTier:hw.count(),intake,height>1?height:0,0.,candidate.swings(a));
            if(rate+eps<abs(load)||!better(a,rate))continue;
            capacity=rate;price=a.weight;cost=a.cost();tap=belt;
            arm={base,a.name,dir,0,{},height>1?height:0};
            arm.stroke=candidate;
        }
    }
    // A tile on the edge of a multi-tile machine is a legal transfer
    // position. An adjacent corner may swing faster than its centre.
    void face(const Problem& p,const string& key,Point base,int dir,Point belt,Point origin,Point extent,
              Point outward,double load,bool filtered){
        for(int j=0;j<(outward.x?extent.y:extent.x);++j){
            Point local=outward.x?Point{outward.x<0?0:extent.x-1,j}:Point{j,outward.y<0?0:extent.y-1};
            consider(p,key,base,dir,belt,origin+local,outward,load,filtered);
        }
    }
};
}
