#pragma once
#include "search/state.hpp"
#include "routing/directed_supply.hpp"
#include "routing/flow.hpp"
#include "assessment/timing.hpp"

namespace physical {
inline double halfSwing(const Problem& p,const FactoryState& s,int id){
    if(id<0)return 0.;
    auto& a=s.assets.at(id);
    return .5/a.stroke.swings(p.hw.at(a.name));
}
// The distance between paired underground endpoints belongs to this belt.
// Splitter branches begin at their own origin on the measured trunk.
struct BeltSpan {
    struct Position {double seconds=0,slots=0;int tier=0;};
    map<Point,Position> positions;
    Position end;
    double speed=numeric_limits<double>::infinity();
    double slots=0;
    BeltSpan(const Problem& p,const FactoryState& s,const Circuit& c){
        auto measure=[&](const vector<int>& path,Position current){
            for(size_t i=0;i<path.size();++i){
                auto& a=s.assets.at(path[i]);
                int tier=a.branchSide?p.hw.splitters.at(a.name):p.hw.grades.at(a.name);
                double rate=p.hw.capacity(c.key,tier,true);
                speed=min(speed,rate);
                current.tier=tier;
                positions[a.p]=current;
                int tiles=i+1==path.size()?1:max(1,distance(a.p,s.assets.at(path[i+1]).p));
                double carried=tiles*2.*LaneUse::positions*p.hw.layers(c.key);
                current.seconds+=carried/rate;
                current.slots+=carried;
                slots+=carried;
            }
            return current;
        };
        end=measure(c.path,{});
        for(auto& b:c.branches){
            // The first leaf belt follows the second tile of the
            // splitter. Both output lanes traverse one splitter tile.
            auto start=positions.at(s.assets[b.splitter].p);
            double carried=2.*LaneUse::positions*p.hw.layers(c.key);
            start.seconds+=carried/p.hw.capacity(c.key,start.tier,true);
            start.slots+=carried;
            slots+=carried;
            measure(b.path,start);
        }
    }
    // Integrate travel over the amount actually carried on each segment.
    // Summing source and sink times also handles many-to-many belts.
    J describe(const Problem& p,const FactoryState& s,const Circuit& c)const{
        double time=c.output*end.seconds,flow=c.output;
        bool shared=false;
        for(int track:c.tracks){
            auto& t=s.tracks.at(track);
            shared|=t.mate>=0;
            for(auto& tap:t.taps){
                double amount=s.researchRate(p,c.key,tap.machine,tap.amount);
                time+=abs(amount)*halfSwing(p,s,tap.arm)-amount*positions.at(tap.p).seconds;
                if(amount<0)flow-=amount;
            }
        }
        return {{"seconds",flow>0?max(0.,time/flow):0.},{"rate",flow},{"slots",slots/(shared?2:1)},
                {"input",s.inletRate(p,c)},{"output",c.output}};
    }
    DirectedSupply graph(const Problem& p,const FactoryState& s,const Circuit& c,const set<int>& readers={})const{
        DirectedSupply net;
        map<Point,vector<const Tap*>> at;
        set<Point> joins;
        for(int id:c.tracks){
            auto& t=s.tracks.at(id);
            if(t.mate>=0)joins.insert(t.feed+delta[t.entry]);
            for(auto& tap:t.taps)at[tap.p].push_back(&tap);
        }
        map<int,int> splits;
        bool priority=!equalTakeoffs(p,s,c);
        auto walk=[&](const vector<int>& path,int parent){
            bool both=c.input>0||c.opposedOutput||c.laneSupply;
            bool overflow=false;
            double limit=numeric_limits<double>::infinity();
            for(int id:path){
                auto& a=s.assets[id];
                if(joins.contains(a.p))both=false;
                auto& pos=positions.at(a.p);
                auto cap=p.hw.capacity(c.key,pos.tier,both);
                limit=min(limit,cap);
                auto hit=at.find(a.p);
                if(hit==at.end()&&!a.branchSide&&!readers.contains(id)&&id!=path.front()&&id!=path.back())continue;
                parent=net.add(parent,id,limit,pos.seconds);
                net.stops.back().overflow=overflow;
                overflow=priority&&a.branchSide;
                limit=cap;
                if(a.branchSide)splits.emplace(id,parent);
                if(hit==at.end())continue;
                for(auto* t:hit->second){
                    auto q=s.researchRate(p,c.key,t->machine,t->amount);
                    if(q==0)continue;
                    // The inlet and inventory outlets do not alias real machines.
                    int src=t->machine>=0?t->machine:-2-id;
                    (q>0?net.deposits:net.draws).push_back({parent,src,t->arm,abs(q)});
                }
            }
            return parent;
        };
        int endNode=walk(c.path,-1);
        if(c.input>0)net.deposits.push_back({0,-2-c.path.front(),-1,s.inletRate(p,c)});
        if(c.output>0)net.draws.push_back({endNode,-1,-1,c.output});
        for(auto& b:c.branches)walk(b.path,splits.at(b.splitter));
        return net;
    }
};

// Preserve the actual directed passages, not one particular assignment of
// steady shipments. A shared producer can feed several different batches.
struct ProductionTiming {
    fcc::assessment::timing::Plant plant;
    bool covered=true;
    map<pair<string,int>,vector<int>> pulse,levels;
    map<int,int> debit;
    set<int> readers;
    ProductionTiming(const Problem& p,const FactoryState& s){
        for(int i=0;i<int(s.machines.size());++i){
            auto& m=p.module(i);
            auto& a=s.machines[i];
            auto& task=plant.tasks.emplace_back();
            task.cycle=1/a.capacity(m);
            task.rate=a.load;
            task.clocked=s.paced(i);
            if(task.cycle<=0||task.rate<=0)covered=false;
            for(auto& pin:m.pins){
                if(pin.fluid)covered=false;
                if(pin.amount<0)task.inputs[pin.key]-=pin.amount;
                if(pin.amount>0)task.outputs[pin.key]+=pin.amount;
            }
        }
        covered&=s.deposits.empty()&&s.sorters.empty()&&p.retention.empty()&&!p.stochastic&&p.perish.empty();
        for(auto& meter:s.meters){
            auto& q=meter.share;
            int group=int(plant.meters.size());
            plant.meters.push_back({q.part,q.total,q.ceiling,q.watermark});
            levels[{q.key,q.stock}].push_back(group);
            readers.insert(q.stock);
            set<int> sources(q.deposits.begin(),q.deposits.end());
            sources.insert(q.arrivals);
            for(int id:sources){readers.insert(id);pulse[{q.key,id}].push_back(group);}
            for(int arm:q.pickups)debit[arm]=group;
        }
    }
    void passage(const Problem& p,const FactoryState& s,const string& key,const DirectedSupply& net){
        int first=int(plant.stops.size());
        for(auto& node:net.stops){
            double delay=node.parent<0?0:node.seconds-net.stops[node.parent].seconds;
            int id=plant.add(key,node.parent<0?-1:first+node.parent,delay,node.capacity);
            plant.stops[id].overflow=node.overflow;
            if(auto it=pulse.find({key,node.asset});it!=pulse.end())plant.stops[id].readers=it->second;
            if(auto it=levels.find({key,node.asset});it!=levels.end())plant.stops[id].stock=it->second;
        }
        auto contact=[&](const DirectedSupply::Port& port,bool input){
            if(port.source<0&&port.arm>=0){covered=false;return;} // storage is not free supply
            auto& node=plant.stops.at(first+port.node);
            if(port.source>=0&&!(input?plant.tasks.at(port.source).outputs:plant.tasks.at(port.source).inputs).contains(key)){
                covered=false;return;
            }
            int hand=port.arm<0?1:p.hw.hand(p.hw.at(s.assets.at(port.arm).name),key);
            auto& link=(input?node.put:node.take).emplace_back(max(-1,port.source),port.rate,halfSwing(p,s,port.arm),hand,port.arm);
            if(auto it=debit.find(port.arm);it!=debit.end())link.debit=it->second;
            if(auto it=pulse.find({key,port.arm});it!=pulse.end())link.pulse=it->second;
        };
        for(auto& u:net.deposits)contact(u,true);
        for(auto& u:net.draws)contact(u,false);
    }
    void direct(const Problem& p,const FactoryState& s,const Shipment& flow,int arm,double swing){
        if(!plant.tasks.at(flow.from).outputs.contains(flow.key)||!plant.tasks.at(flow.to).inputs.contains(flow.key)){
            covered=false;return;
        }
        auto& a=s.assets.at(arm);
        int id=plant.add(flow.key,-1,0,a.armRate(p.hw));
        auto& stop=plant.stops[id];
        stop.direct=true;
        stop.put.push_back({flow.from,flow.rate});
        stop.take.push_back({flow.to,flow.rate,swing,p.hw.hand(p.hw.at(a.name),flow.key),arm});
    }
    J observe(stop_token cancel)const{
        if(!covered)return {};
        return plant.evaluate({},cancel);
    }
};
inline J observeDelivery(const Problem& p,const FactoryState& s,stop_token cancel){
    if(!p.competingItems)return {};
    ProductionTiming t(p,s);
    if(!t.covered)return {};
    for(auto& c:s.circuits)if(!c.fluid)
        t.passage(p,s,c.key,BeltSpan(p,s,c).graph(p,s,c,t.readers));
    for(auto& d:s.direct)t.direct(p,s,d.flow,d.arm,halfSwing(p,s,d.arm));
    return t.observe(cancel);
}

// Little's law for the installed solid flows. For a mixed stream the
// first moment of the remaining supply changes at each injection. This
// gives the same total as integrating flow along each belt segment and
// avoids pretending that every consumer draws from the first source.
struct TransitCost {
    ProductionTiming timing;
    TransitCost(const Problem& p,const FactoryState& s):timing(p,s){}
    struct Service {double rate=0,items=0;};
    map<string,map<fcc::sharing::Claim,Service>> groups;
    double moving=0;
    map<string,DirectedSupply> supply;
    void direct(const Problem& p,const FactoryState& s,const Shipment& flow,int arm){
        double seconds=halfSwing(p,s,arm);
        timing.direct(p,s,flow,arm,seconds);
        receive(p,s,flow.key,flow.to,flow.rate,seconds);
        if(!p.feeds.contains(flow.key)||p.retention.contains(flow.key))return;
        auto& net=supply[flow.key];
        int stop=net.add(-1,arm,flow.rate,seconds);
        net.deposits.push_back({stop,flow.from,arm,flow.rate});
        net.draws.push_back({stop,flow.to,arm,flow.rate});
    }
    void receive(const Problem& p,const FactoryState& s,const string& key,int machine,double rate,double seconds){
        double items=rate*max(0.,seconds);
        moving+=items;
        auto feed=p.feeds.find(key);
        if(feed==p.feeds.end()||p.retention.contains(key))return;
        fcc::sharing::Claim goal{key};
        if(machine>=0){
            auto it=feed->second.find(p.owner.at(machine));
            if(it==feed->second.end())return;
            goal=s.serving(machine,it->second);
        }
        auto& g=groups[key][goal];
        g.rate+=rate;g.items+=items;
    }
    void measure(const Problem& p,const FactoryState& s,const Circuit& c){
        BeltSpan span(p,s,c);
        auto passage=span.graph(p,s,c,timing.readers);
        timing.passage(p,s,c.key,passage);
        if(p.feeds.contains(c.key)&&!p.retention.contains(c.key))supply[c.key].append(passage);
        double level=s.inletRate(p,c),origin=0;
        for(int id:c.tracks)for(auto& t:s.tracks[id].taps){
            double q=s.researchRate(p,c.key,t.machine,t.amount);
            double at=span.positions.at(t.p).seconds,hand=halfSwing(p,s,t.arm);
            if(q>0){
                origin=(level*origin+q*(at-hand))/(level+q);
                level+=q;
            }else if(q<0){
                receive(p,s,c.key,t.machine,-q,at+hand-origin);
                level=max(0.,level+q);
            }
        }
        if(c.output>0)receive(p,s,c.key,-1,c.output,span.end.seconds-origin);
    }
    void report(J& metrics)const{
        auto forecast=timing.plant.forecast();
        if(!timing.covered)forecast["complete"]=false;
        if(forecast.contains("first_seconds"))metrics["timing"]=move(forecast);
        // Express differences in branch arrival time in equivalent items.
        // Independent receivers do not wait for each other. An actual
        // join is a requirement of a consuming task, covered by timing.
        double wait=0,gap=0;
        for(auto& [_,users]:groups)if(users.size()>1){
            double latest=0;
            for(auto& [key,s]:users)latest=max(latest,s.items/s.rate);
            for(auto& [key,s]:users){
                double seconds=max(0.,latest-s.items/s.rate);
                wait+=s.rate*seconds;
                gap=max(gap,seconds);
            }
        }
        metrics["moving_items"]=moving;
        metrics["alignment_items"]=wait;
        metrics["max_mean_gap_seconds"]=gap;
        metrics["holding_items"]=moving;
        double worst=0,unprimed=0;
        for(auto& [key,network]:supply){
            unprimed=max(unprimed,network.unprimed());
            auto failure=network.outage();
            if(failure.lost<=0)continue;
            metrics["outage_shortfall_per_second"][key]=failure.lost;
            worst=max(worst,failure.fraction);
        }
        if(!supply.empty())metrics["outage_fraction"]=worst;
        if(unprimed>eps)metrics["unprimed_fraction"]=unprimed;
    }
};
}
