#pragma once
#include "search/state.hpp"

namespace physical {
// Every substitution preserves the occupied tile and the two hand endpoints.
// The same physical swing has different service rates for belt and direct work.
template<class Service>
inline vector<pair<double,Asset>> strokeArms(const Problem& p,const Module& m,const Asset& a,const string& key,
                                             Service service){
    auto& old=p.hw.at(a.name);
    vector<pair<double,Asset>> choices{{service(a),a}};
    if(old.full)return choices;
    for(auto& spec:p.hw.arms){
        if(spec.full||spec.name==a.name||spec.hand<a.stack||(m.filtered.contains(key)&&!spec.filters))continue;
        Asset alt=a;
        // Compare physical actions before encoding the replacement. A
        // measured adjustable reach can be another prototype's native one.
        auto native=[&](int reach){
            Point axis=delta[a.dir];
            return Stroke{axis*reach,axis*(-reach),axis*-1};
        };
        Stroke action=a.stroke.active()?a.stroke:native(old.reach);
        alt.stroke=action==native(spec.reach)?Stroke{}:action;
        if(!alt.stroke.legal(spec,a.dir))continue;
        alt.name=spec.name;
        double rate=service(alt);
        if(rate>choices.front().first+eps)choices.emplace_back(rate,move(alt));
    }
    stable_sort(choices.begin()+1,choices.end(),[&](const auto& x,const auto& y){
        return p.hw.at(x.second.name).cost()<p.hw.at(y.second.name).cost();
    });
    return choices;
}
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
