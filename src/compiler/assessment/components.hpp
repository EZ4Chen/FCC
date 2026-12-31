#pragma once
#include "../reuse.hpp"
#include "assessment/timing.hpp"
#include <fcc/language.hpp>

namespace fcc::assessment::timing {
// Components of the event transition system, not of the recipe graph.
// Two identical item names do not connect inventories. One actuator,
// inventory, belt edge or signal account does connect them.
struct Component {
    Plant plant;
    vector<int> machines,meters;

    // Insert raw counts into the original task order. Ratios, limiting
    // inputs and window tests are all evaluated after this reduction.
    void append(const Frame& src,Frame& dst)const{
        auto add=[](auto& into,const auto& values){for(auto& [k,v]:values)into[k]+=v;};
        add(dst.supplied,src.supplied);
        add(dst.delivered,src.delivered);
        add(dst.in_hand,src.in_hand);
        add(dst.on_belt,src.on_belt);
        add(dst.in_machine,src.in_machine);
        add(dst.stored,src.stored);
        for(auto& [key,at]:src.first){
            auto [it,_]=dst.first.try_emplace(key,at);
            it->second=min(it->second,at);
        }
        for(size_t i=0;i<machines.size();++i){
            int id=machines[i];
            dst.started[id]=src.started[i];
            dst.finished[id]=src.finished[i];
            dst.taken[id]=src.taken[i];
            dst.direct[id]=src.direct[i];
            dst.starved[id]=src.starved[i];
            dst.withdrawn[id]=src.withdrawn[i];
        }
        for(size_t i=0;i<meters.size();++i){
            dst.credits[meters[i]]=src.credits[i];
            dst.arrivals[meters[i]]=src.arrivals[i];
            dst.pickups[meters[i]]=src.pickups[i];
        }
    }
};

// The empty result means that the monolithic run already is a single
// component. Preserve relative ids inside each part for same-time ties.
inline vector<Component> separate(const Plant& p){
    int machine=int(p.stops.size()),store=machine+int(p.tasks.size());
    int meter=store+int(p.stores.size()),count=meter+int(p.meters.size());
    vector<int> roots(count,-1);
    auto root=[&](int i){
        int r=i;
        while(roots[r]>=0)r=roots[r];
        while(i!=r){int next=roots[i];roots[i]=r;i=next;}
        return r;
    };
    int pieces=count;
    auto join=[&](int i,int j){
        i=root(i);j=root(j);
        if(i==j)return;
        if(roots[i]>roots[j])swap(i,j);
        roots[i]+=roots[j];roots[j]=i;--pieces;
    };
    map<int,int> arms;
    for(int i=0;i<machine;++i){
        auto& s=p.stops[i];
        if(s.parent>=0)join(i,s.parent);
        for(int id:s.next)join(i,id);
        for(auto* readers:{&s.readers,&s.stock})for(int id:*readers)join(i,meter+id);
        for(auto* ports:{&s.put,&s.take})for(auto& q:*ports){
            if(q.machine>=0)join(i,machine+q.machine);
            if(q.store>=0)join(i,store+q.store);
            if(q.arm>=0)join(i,arms.try_emplace(q.arm,i).first->second);
            if(q.debit>=0)join(i,meter+q.debit);
            for(int id:q.pulse)join(i,meter+id);
        }
    }
    if(pieces<2)return {};
    vector<Component> parts(pieces);
    vector<int> group(count,-1),index(count);
    int id=0;
    for(int i=0;i<count;++i){
        int& g=group[root(i)];
        if(g<0)g=id++;
        auto& part=parts[g];
        auto add=[&](auto& into,const auto& obj){index[i]=int(into.size());into.push_back(obj);};
        if(i<machine)add(part.plant.stops,p.stops[i]);
        else if(i<store){
            add(part.plant.tasks,p.tasks[i-machine]);
            part.machines.push_back(i-machine);
        }else if(i<meter)add(part.plant.stores,p.stores[i-store]);
        else{
            add(part.plant.meters,p.meters[i-meter]);
            part.meters.push_back(i-meter);
        }
    }
    for(auto& part:parts){
        arms.clear();
        for(auto& s:part.plant.stops){
            if(s.parent>=0)s.parent=index[s.parent];
            for(auto& e:s.extra)e.parent=index[e.parent];
            for(int& j:s.next)j=index[j];
            for(auto* readers:{&s.readers,&s.stock})for(int& j:*readers)j=index[meter+j];
            for(auto* ports:{&s.put,&s.take})for(auto& q:*ports){
                if(q.machine>=0)q.machine=index[machine+q.machine];
                if(q.store>=0)q.store=index[store+q.store];
                if(q.arm>=0)q.arm=arms.try_emplace(q.arm,int(arms.size())).first->second;
                if(q.debit>=0)q.debit=index[meter+q.debit];
                for(int& j:q.pulse)j=index[meter+j];
            }
        }
    }
    return parts;
}

inline Trace compose(const Plant& plant,const vector<Component>& parts,const ComponentCache::Phases& phases,
                     size_t budget,stop_token cancel,ComponentCache& memo){
    Trace out;
    for(auto [end,_]:phases){
        auto& f=out.samples.emplace_back();
        f.at=end;
        f.started.resize(plant.tasks.size());f.finished.resize(plant.tasks.size());
        f.taken.resize(plant.tasks.size());f.starved.resize(plant.tasks.size());
        f.withdrawn.resize(plant.tasks.size());
        f.credits.resize(plant.meters.size());
        f.arrivals.resize(plant.meters.size());f.pickups.resize(plant.meters.size());
        f.direct.resize(plant.tasks.size());
    }
    for(auto& part:parts){
        if(cancel.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
        auto& p=part.plant;
        // The bucket is an index only. Full contents and the entire
        // schedule must match, even if both histories have the same mean.
        auto& entries=memo.entries[{p.stops.empty()?string{}:p.stops.front().key,p.stops.size()}];
        ++memo.lookups;
        auto hit=fcc::reuseEnabled()?ranges::find_if(entries,[&](auto& e){return e.phases==phases&&e.plant==p;}):entries.end();
        auto left=budget-out.events;
        if(hit!=entries.end()){
            // Preserve the one-installation limit on an independent replay.
            auto count=min(left,hit->trace.events);
            ++memo.hits;memo.saved+=count;
            out.events+=count;
            if(count<hit->trace.events){out.truncated=true;break;}
        }else{
            auto log=p.run(phases,left,cancel,{},nullptr,&memo.stats);
            out.events+=log.events;
            if(log.truncated){out.truncated=true;break;}
            entries.push_back({p,phases,move(log)});
            hit=prev(entries.end());
        }
        for(size_t i=0;i<phases.size();++i)part.append(hit->trace.samples[i],out.samples[i]);
    }
    if(out.truncated)out.samples.clear();
    return out;
}
}
