#pragma once
#include "search/state.hpp"
#include <bit>

namespace physical {
struct BeaconSite {
    Point q;
    int type,side,area,phase;
    uint64_t hit;
    bool intersects(const BeaconSite& b)const{
        return q.x<b.q.x+b.side&&b.q.x<q.x+side&&q.y<b.q.y+b.side&&b.q.y<q.y+side;
    }
};

// Every substitution preserves the occupied tile and the two hand endpoints.
vector<pair<double,Asset>> receiverArms(const Problem& p,const Module& m,const Asset& a,const string& key){
    auto& old=p.hw.at(a.name);
    vector<pair<double,Asset>> choices{{a.armRate(p.hw,false,key),a}};
    for(auto& spec:p.hw.arms){
        if(spec.full||spec.name==a.name||spec.hand<a.stack||(m.filtered.contains(key)&&!spec.filters))continue;
        Asset alt=a;
        if(a.stroke.active()){
            if(!a.stroke.legal(spec,a.dir))continue;
            alt.name=spec.name;
        }else{
            if(!spec.covers(old.reach))continue;
            alt=Asset::straight(a.p,{&spec,old.reach},a.dir,key,a.stack);
        }
        double rate=alt.armRate(p.hw,false,key);
        if(rate>choices.front().first+eps)choices.emplace_back(rate,move(alt));
    }
    stable_sort(choices.begin()+1,choices.end(),[&](const auto& x,const auto& y){
        return p.hw.at(x.second.name).weight<p.hw.at(y.second.name).weight;
    });
    return choices;
}

// A bank can redistribute work only between receivers belonging to the
// SAME Planner line. Its aggregate input and output contracts stay fixed.
// Dedicated transfers and partitioned inlets have their own flow contracts.
template<class Bank>
void mixCoverage(const Problem& p,Bank& bank,const vector<BeaconSite>& sites,int stripX,vector<int>& best){
    const int n=int(bank.devices.size());
    if(!bank.direct.empty()||!bank.deposits.empty())return;
    struct GroupBudget {double work=0,capacity=0;};
    map<int,int> local,groups;
    vector<int> group;
    vector<GroupBudget> budget;
    vector<const Module*> line;
    for(auto& [id,d]:bank.devices){
        const auto& m=p.module(id);
        if(m.measured.size()<2||d.load<=0)return;
        local[id]=int(line.size());
        line.push_back(&m);
        auto [it,fresh]=groups.emplace(m.first,int(groups.size()));
        if(fresh)budget.emplace_back();
        group.push_back(it->second);
        budget[it->second].work+=d.load;
    }
    // Compute feasible substitutions once. A faster tower arrangement
    // must also fit the existing arm bases, filters, reach and hand size.
    struct Pickup {int arm;double units;vector<pair<double,Asset>> choices;};
    vector<vector<Pickup>> pickups(n);
    for(auto& t:bank.tracks){
        if(t.mate>=0||t.inletGroup>=0)return;
        if(t.dir<0)continue;
        for(auto& u:t.taps){
            if(u.machine<0)return;
            if(u.arm<0)continue; // The strip matcher will place this arm.
            int i=local.at(u.machine);
            auto& a=bank.assets.at(u.arm);
            auto& hand=pickups[i].emplace_back();
            hand.arm=u.arm;hand.units=abs(u.amount)/bank.devices[i].second.load;
            hand.choices=receiverArms(p,*line[i],a,t.key);
        }
    }
    vector<double> limit(n,numeric_limits<double>::infinity());
    for(int i=0;i<n;++i)for(auto& h:pickups[i])if(h.units>0)
        limit[i]=min(limit[i],(ranges::max_element(h.choices,{},&pair<double,Asset>::first)->first+eps)/h.units);
    vector<int> hits(n),chosen,winning;
    auto visit=[](uint64_t mask,auto fn){
        while(mask){fn(countr_zero(mask));mask&=mask-1;}
    };
    auto cover=[&](int site,int change){visit(sites[site].hit,[&](int i){hits[i]+=change;});};
    auto feasible=[&](){
        for(auto& g:budget)g.capacity=0;
        for(int i=0;i<n;++i){
            auto it=line[i]->measured.find(hits[i]);
            if(!hits[i]||it==line[i]->measured.end()||it->second.cap>limit[i])return false;
            budget[group[i]].capacity+=it->second.cap;
        }
        return ranges::all_of(budget,[](auto& g){return fcc::rates::atMost(g.work,g.capacity);});
    };
    auto rank=[&](const vector<int>& plan){
        Point lo{},hi=bank.size;
        for(int j:plan){
            auto& a=sites[j];
            lo={min(lo.x,a.q.x),min(lo.y,a.q.y)};
            hi={max(hi.x,a.q.x+a.side),max(hi.y,a.q.y+a.side)};
        }
        auto extent=hi-lo;
        return pair{plan.size(),extent.x*extent.y};
    };
    auto consider=[&](){
        if(!feasible())return;
        // Sites are ordered by sharing. Remove the least shared first.
        // Every deletion re-evaluates the measured nonlinear response.
        for(int i=int(chosen.size())-1;i>=0;--i){
            cover(chosen[i],-1);
            if(feasible())chosen.erase(chosen.begin()+i);
            else cover(chosen[i],1);
        }
        if(best.empty()||rank(chosen)<rank(best)){best=chosen;winning=hits;}
    };
    if(stripX>=0){
        // Try all phases of a densely packed shared strip, including
        // overhangs at both ends. This permits e.g. 2/3/4 end effects.
        int pitch=sites.front().side;
        for(int phase=0;phase<pitch;++phase){
            ranges::fill(hits,0);chosen.clear();
            for(int j=0;j<int(sites.size());++j)if((sites[j].q.y%pitch+pitch)%pitch==phase){
                chosen.push_back(j);cover(j,1);
            }
            consider();
        }
    }else{
        // A layer is a target for the next uncovered receiver, not an
        // upper bound on its neighbours. A shared corner may accelerate
        // one of them again. The complete measured cover decides feasibility.
        int layers=0;
        for(auto* m:line)layers=max(layers,m->measured.rbegin()->first);
        for(int k=1;k<=layers;++k){
            for(int j=0;j<int(sites.size());++j){
                auto& site=sites[j];
                bool valid=true,useful=false;
                visit(site.hit,[&](int i){
                    useful|=hits[i]<k;
                    if(hits[i]>=line[i]->measured.rbegin()->first)valid=false;
                });
                if(!valid||!useful||ranges::any_of(chosen,[&](int z){return site.intersects(sites[z]);}))continue;
                chosen.push_back(j);cover(j,1);
                if(feasible())break;
            }
            if(feasible()){consider();break;}
        }
    }
    if(winning.empty())return;
    hits=move(winning);
    require(feasible(),"invalid measured beacon assignment");
    vector<double> factor(n);
    for(int i=0;i<n;++i){
        auto& d=bank.devices[i].second;
        auto& g=budget[group[i]];
        d.hits=hits[i];
        double cap=d.capacity(*line[i]),work=cap*g.work/g.capacity;
        factor[i]=work/d.load;
        d.load=work;
        for(auto& h:pickups[i]){
            auto v=ranges::find_if(h.choices,[&](auto& a){return a.first+eps>=cap*h.units;});
            require(v!=h.choices.end(),"missing measured arm");
            bank.assets[h.arm]=v->second;
        }
    }
    for(auto& t:bank.tracks)for(auto& u:t.taps)u.amount*=factor[local.at(u.machine)];
}
} // namespace physical
