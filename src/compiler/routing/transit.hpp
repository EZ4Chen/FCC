#pragma once
#include "search/state.hpp"
#include "routing/directed_supply.hpp"
#include "routing/flow.hpp"
#include "assessment/timing.hpp"

namespace physical {
// A saturated, priority-fed prefix is one possible regime of a common
// belt. A station can inject C items/s, of which B are promised elsewhere.
// For a draw x in [0,C], max(0,x-(C-B)) <= x*B/C. Filling the prefix in
// ascending B/C minimizes this linear surrogate by pairwise exchange.
// It does not predict the actual arbiter or rule out the shorter traversal.
struct DepositPriority {
    struct Station {int id;double capacity=0,reserved=0;};
    vector<Station> stations;
    double load=0;
    double pressure()const{
        double left=load,cost=0;
        for(auto& t:stations){
            double x=min(t.capacity,left);
            cost+=x*(t.reserved/t.capacity);
            left-=x;
        }
        return cost;
    }
    bool reorder(vector<int>& path){
        if(stations.size()<2||path.size()<stations.size())return false;
        for(size_t i=0;i<stations.size();++i)if(path[i]!=stations[i].id)return false;
        double before=pressure();
        ranges::stable_sort(stations,{},[](auto& t){return t.reserved/t.capacity;});
        if(pressure()+eps>=before)return false;
        for(size_t i=0;i<stations.size();++i)path[i]=stations[i].id;
        return true;
    }
    static DepositPriority prefix(const Problem& p,const FactoryState& s,const Circuit& c){
        DepositPriority result;
        if(c.network||c.fluid||c.input>0||c.tracks.size()<2||p.retention.contains(c.key))return {};
        set<int> seen;
        for(int id:c.tracks){
            auto& t=s.tracks[id];
            if(t.rate()<=0)break;
            if(t.ordered||t.intakeOrder||t.mate>=0||t.sortedStart())return {};
            map<int,double> deposits;
            for(auto& u:t.taps){
                if(u.machine<0||u.amount<=0||u.buffer>=0||u.relay>=0)return {};
                deposits[u.machine]+=u.amount;
            }
            Station site{id};
            for(auto [machine,amount]:deposits){
                // A split across stations would count the same capacity
                // twice. Parallel arms within one station are one source.
                if(!seen.insert(machine).second)return {};
                auto& m=p.module(machine);
                auto& installed=s.machines[machine];
                double lot=0;
                for(auto& pin:m.pins)if(pin.key==c.key&&pin.amount>0)lot+=pin.amount;
                double rated=lot*(s.paced(machine)?installed.load:installed.capacity(m));
                double other=lot*installed.load-amount;
                if(rated<=0||other<-eps||other+amount>rated+eps||m.stochastic.contains(c.key))return {};
                site.capacity+=rated;
                site.reserved+=max(0.,other);
                result.load+=amount;
            }
            result.stations.push_back(site);
        }
        return result;
    }
};

// For a fixed station sequence there are at most two directions per row.
// Adjacent endpoint distances are additive, so the best open traversal
// through i needs only its last direction. This ignores obstacles, lane
// loads and branches. It proposes a sibling, never rules out a direction.
inline set<int> shortTraversal(const vector<Track>& tracks,const vector<int>& path){
    if(path.size()<2)return {};
    struct Label {
        long long length=0;
        int changes=0,prev=0;
        auto operator<=>(const Label&)const=default;
    };
    vector<array<Label,2>> dp(path.size());
    auto track=[&](size_t i)->const Track&{return tracks.at(path[i]);};
    auto free=[&](size_t i){
        auto& t=track(i);
        return t.dir>=0&&!t.ordered&&t.mate<0&&!t.sortedStart()&&t.taps.size()>1;
    };
    dp[0][1].changes=1;
    for(size_t i=1;i<path.size();++i){
        auto& from=track(i-1).taps;
        auto& to=track(i).taps;
        for(int v=0;v<=int(free(i));++v)for(int u=0;u<=int(free(i-1));++u){
            auto prior=dp[i-1][u];
            auto gap=distance((u?from.front():from.back()).p,(v?to.back():to.front()).p);
            Label next{prior.length+gap,prior.changes+v,u};
            if(!u||next<dp[i][v])dp[i][v]=next;
        }
    }
    set<int> flipped;
    int v=free(path.size()-1)&&dp.back()[1]<dp.back()[0];
    for(size_t i=path.size();i-->0;){
        if(v)flipped.insert(path[i]);
        v=dp[i][v].prev;
    }
    return flipped;
}
inline double halfSwing(const Problem& p,const FactoryState& s,int id){
    if(id<0)return 0.;
    auto& a=s.assets.at(id);
    return .5/a.stroke.swings(p.hw.at(a.name));
}
// The distance between paired underground endpoints belongs to this belt.
// Splitter branches begin at their own origin on the measured trunk.
struct BeltSpan {
    struct Position {
        double seconds=0,slots=0;
        int tier=0;
        bool both=false;
        int tile(int layers)const{return LaneUse::stock(both?2:1,layers,true);}
    };
    map<Point,Position> positions;
    Position end;
    double speed=numeric_limits<double>::infinity();
    double slots=0;
    // A common suffix owns a single set of slots. Incoming links carry
    // their own propagation delays even if their origins are unrelated.
    DirectedSupply networkGraph(const Problem& p,const FactoryState& s,const Circuit& c)const{
        DirectedSupply net;
        using Segment=InstalledNetwork::Segment;
        auto& path=s.installed->passages.at(c.key);
        map<int,vector<const Segment*>> incoming;
        for(auto& e:path.segments)incoming[e.to].push_back(&e);
        map<int,int> node;
        int tile=LaneUse::stock(1,p.hw.layers(c.key),true);
        for(int id:c.path){
            auto& asset=s.assets.at(id);
            int grade=asset.branchSide?p.hw.splitters.at(asset.name):p.hw.grades.at(asset.name);
            double cap=p.hw.capacity(c.key,grade);
            int copies=1,ports=1;
            if(auto at=path.devices.find(id);at!=path.devices.end()&&asset.branchSide){
                auto& site=s.network->nodes.at(at->second);
                if(site.items.size()==1){
                    copies=2;
                    ports=min(site.inputs(),site.outputs());
                }
            }
            int index=int(net.stops.size());
            node.emplace(id,index);
            auto& u=net.stops.emplace_back(DirectedSupply::Stop{-1,id,cap,0});
            u.contactSeconds=tile/cap;u.slots=copies*tile;u.service=ports*cap;
            for(auto* e:incoming[id]){
                int prev=node.at(e->from);
                auto& a=s.assets.at(e->from);
                int length=a.kind==1?distance(a.p,asset.p):1;
                double delay=length*net.stops[prev].contactSeconds;
                double capacity=min(cap,double(tile)/net.stops[prev].contactSeconds);
                if(u.parent<0){
                    u.parent=prev;u.seconds=net.stops[prev].seconds+delay;u.capacity=capacity;
                }else net.join(index,prev,delay,capacity);
                u.slots+=(length-1)*tile;
            }
        }
        map<Point,int> locations;
        for(auto [id,i]:node)locations[s.assets[id].p]=i;
        for(int t:c.tracks)for(auto& tap:s.tracks[t].taps)
            (tap.amount>0?net.deposits:net.draws).push_back(
                {locations.at(tap.p),tap.machine,tap.arm,abs(tap.amount)});
        return net;
    }
    // Carry remaining mass and its first moment down each real edge.
    // Local supply affects only the downstream paths it can reach.
    template<class Receive>
    void deliveries(const Problem& p,const FactoryState& s,const Circuit& c,Receive receive)const{
        struct Moment {double rate=0,items=0;};
        map<int,Moment> arrivals;
        map<Point,vector<const Tap*>> taps;
        for(int t:c.tracks)for(auto& tap:s.tracks[t].taps)taps[tap.p].push_back(&tap);
        map<int,vector<const InstalledNetwork::Segment*>> outgoing;
        for(auto& edge:s.installed->passages.at(c.key).segments)outgoing[edge.from].push_back(&edge);
        for(int id:c.path){
            auto& a=s.assets.at(id);
            auto live=arrivals[id];
            for(auto* tap:taps[a.p]){
                double hand=halfSwing(p,s,tap->arm);
                if(tap->amount>0)live.items+=tap->amount*hand;
                else{
                    double mean=live.rate>0?live.items/live.rate:0;
                    receive(tap->machine,-tap->amount,mean+hand);
                    live.items+=tap->amount*mean;
                }
                live.rate+=tap->amount;
            }
            for(auto* step:outgoing[id]){
                auto& edge=*step;
                int tiles=a.kind==1?distance(a.p,s.assets[edge.to].p):1;
                auto& pos=positions.at(a.p);
                double delay=tiles*pos.tile(p.hw.layers(c.key))/p.hw.capacity(c.key,pos.tier);
                auto& arrival=arrivals[edge.to];
                arrival.rate+=edge.rate;
                arrival.items+=edge.rate*(delay+(live.rate>0?live.items/live.rate:0));
            }
        }
    }
    BeltSpan(const Problem& p,const FactoryState& s,const Circuit& c){
        if(c.network){
            for(auto& stop:networkGraph(p,s,c).stops){
                auto& a=s.assets[stop.asset];
                int tier=a.branchSide?p.hw.splitters.at(a.name):p.hw.grades.at(a.name);
                positions.emplace(a.p,Position{stop.seconds,0,tier,false});
                speed=min(speed,stop.service);
                slots+=stop.slots;
            }
            return;
        }
        set<Point> joins;
        for(int id:c.tracks){
            auto& t=s.tracks.at(id);
            if(t.mate>=0||t.bus>=0)joins.insert(t.inletLane>=0?c.boundary:t.feed+delta[t.entry]);
        }
        int layers=p.hw.layers(c.key);
        auto measure=[&](const vector<int>& path,Position current){
            for(size_t i=0;i<path.size();++i){
                auto& a=s.assets.at(path[i]);
                int tier=a.branchSide?p.hw.splitters.at(a.name):p.hw.grades.at(a.name);
                if(joins.contains(a.p))current.both=false;
                double rate=p.hw.capacity(c.key,tier,current.both);
                speed=min(speed,rate);
                current.tier=tier;
                positions[a.p]=current;
                int tiles=i+1==path.size()?1:max(1,distance(a.p,s.assets.at(path[i+1]).p));
                double carried=double(tiles)*current.tile(layers);
                current.seconds+=carried/rate;
                current.slots+=carried;
                slots+=carried;
            }
            return current;
        };
        Position mouth;
        mouth.both=c.input>0||c.opposedOutput||c.laneSupply;
        end=measure(c.path,mouth);
        for(auto& b:c.branches){
            // The first leaf belt follows the second tile of the
            // splitter. Both output lanes traverse one splitter tile.
            auto start=positions.at(s.assets[b.splitter].p);
            double carried=start.tile(layers);
            start.seconds+=carried/p.hw.capacity(c.key,start.tier,start.both);
            start.slots+=carried;
            slots+=carried;
            measure(b.path,start);
        }
    }
    // Integrate travel over the amount actually carried on each segment.
    // Summing source and sink times also handles many-to-many belts.
    J describe(const Problem& p,const FactoryState& s,const Circuit& c)const{
        if(c.network){
            double total=0,items=0;
            deliveries(p,s,c,[&](int,double q,double t){total+=q;items+=q*t;});
            return {{"seconds",total>0?items/total:0.},{"rate",total},{"slots",slots},{"input",0},{"output",0}};
        }
        double time=c.output*end.seconds,flow=c.output;
        for(int track:c.tracks){
            auto& t=s.tracks.at(track);
            for(auto& tap:t.taps){
                double amount=s.researchRate(p,c.key,tap.machine,tap.amount);
                time+=abs(amount)*(halfSwing(p,s,tap.arm)+halfSwing(p,s,tap.relay))-amount*positions.at(tap.p).seconds;
                if(amount<0)flow-=amount;
            }
        }
        return {{"seconds",flow>0?max(0.,time/flow):0.},{"rate",flow},{"slots",slots},
                {"input",s.inletRate(p,c)},{"output",c.output}};
    }
    DirectedSupply graph(const Problem& p,const FactoryState& s,const Circuit& c,const set<int>& readers={})const{
        if(c.network)return networkGraph(p,s,c);
        DirectedSupply net;
        map<Point,vector<pair<const Tap*,bool>>> at;
        for(int id:c.tracks){
            auto& t=s.tracks.at(id);
            for(auto& tap:t.taps)at[tap.p].emplace_back(&tap,c.input>0&&t.mate<0&&t.bus<0&&tap.amount<0);
        }
        map<int,int> splits;
        bool priority=!equalTakeoffs(p,s,c);
        auto walk=[&](const vector<int>& path,int parent){
            // Prefix differences partition the actual tiles. The trunk
            // owns the first splitter tile, its branch owns the second.
            double assigned=parent<0?0.:positions.at(s.assets.at(net.stops[parent].asset).p).slots;
            bool overflow=false;
            auto rate=[&](int id){
                auto& pos=positions.at(s.assets[id].p);
                return p.hw.capacity(c.key,pos.tier,pos.both);
            };
            for(size_t i=0;i<path.size();++i){
                int id=path[i];
                auto& a=s.assets[id];
                auto& pos=positions.at(a.p);
                auto cap=rate(id);
                auto hit=at.find(a.p);
                if(hit==at.end()&&!a.branchSide&&!readers.contains(id)&&i&&i+1<path.size()){
                    // Preserve the last minimum before reacceleration.
                    // Otherwise the minimum on this arc is attained at
                    // an endpoint. A local deposit never crosses a bottleneck
                    // behind it, and a branch queues on its own actual tiles.
                    if(cap>=net.stops[parent].service||cap>=rate(path[i+1]))continue;
                }
                double cut=parent<0?cap:min(cap,net.stops[parent].service);
                parent=net.add(parent,id,cut,pos.seconds);
                net.stops.back().service=cap;
                int tile=pos.tile(p.hw.layers(c.key));
                double through=pos.slots+tile;
                net.stops.back().slots=through-assigned;
                net.stops.back().contactSeconds=tile/cap;
                assigned=through;
                net.stops.back().overflow=overflow;
                overflow=priority&&a.branchSide;
                if(a.branchSide)splits.emplace(id,parent);
                if(hit==at.end())continue;
                for(auto [t,intake]:hit->second){
                    auto q=s.researchRate(p,c.key,t->machine,t->amount);
                    if(q==0)continue;
                    // The inlet and inventory outlets do not alias real machines.
                    int src=t->machine>=0?t->machine:-2-id;
                    (q>0?net.deposits:net.draws).push_back({parent,src,t->arm,abs(q),intake,t->relay});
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
    map<int,int> debit,relays;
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
    int inventory(const Problem& p,const FactoryState& s,const string& key,int arm,int from,int to,double rate){
        auto& a=s.assets.at(arm);
        int id=plant.add(key,-1,0,a.armRate(p.hw,key),0);
        auto& stop=plant.stops[id];
        stop.direct=true;
        stop.put.push_back({from,rate});
        auto& type=p.hw.at(a.name);
        stop.take.push_back({to,rate,halfSwing(p,s,arm),a.handSize(p.hw,key),arm});
        stop.take.back().full=type.full;
        return id;
    }
    // The inner arm identifies a single physical chest across passages.
    // Its two outer taps must compete for that inventory and that stroke.
    int staging(const Problem& p,const FactoryState& s,const string& key,const DirectedSupply::Port& u,bool deposit){
        auto [at,fresh]=relays.try_emplace(u.relay);
        if(fresh){
            int store=int(plant.stores.size());
            plant.stores.push_back({key,double(p.buffer.slots)*p.hw.slotSizes.at(key)});
            at->second=inventory(p,s,key,u.relay,deposit?u.source:-1,deposit?-1:u.source,0);
            auto& link=plant.stops.at(at->second);
            (deposit?link.take:link.put).front().store=store;
        }
        auto& link=plant.stops.at(at->second);
        require(link.key==key&&(deposit?link.put:link.take).front().machine==u.source,"inconsistent staging contact");
        link.put.front().rate+=u.rate;
        link.take.front().rate+=u.rate;
        return (deposit?link.take:link.put).front().store;
    }
    void passage(const Problem& p,const FactoryState& s,const string& key,const DirectedSupply& net){
        int first=int(plant.stops.size());
        for(auto& node:net.stops){
            double delay=node.parent<0?0:node.seconds-net.stops[node.parent].seconds;
            int id=plant.add(key,node.parent<0?-1:first+node.parent,delay,node.service,node.slots);
            for(auto& e:node.extra)plant.join(id,first+e.parent,e.seconds);
            plant.stops[id].layers=p.hw.layers(key);
            plant.stops[id].overflow=node.overflow;
            // Storage is partitioned far edge to far edge. Charge every
            // stop for the same final tile, including deposits and forks.
            // Arrival at its near edge still triggers sensors and pickups.
            plant.stops[id].access=node.contactSeconds;
            if(auto it=pulse.find({key,node.asset});it!=pulse.end())plant.stops[id].readers=it->second;
            if(auto it=levels.find({key,node.asset});it!=levels.end())plant.stops[id].stock=it->second;
        }
        auto contact=[&](const DirectedSupply::Port& port,bool input){
            if(port.source<0&&port.arm>=0){covered=false;return;} // storage is not free supply
            if(port.source>=0&&!(input?plant.tasks.at(port.source).outputs:plant.tasks.at(port.source).inputs).contains(key)){
                covered=false;return;
            }
            if(port.relay>=0&&(!p.hw.slotSizes.contains(key)||p.buffer.slots<=0)){covered=false;return;}
            int store=port.relay<0?-1:staging(p,s,key,port,input);
            auto& node=plant.stops.at(first+port.node);
            auto& link=(input?node.put:node.take).emplace_back(store<0?max(-1,port.source):-1,port.rate,halfSwing(p,s,port.arm),1,port.arm);
            link.store=store;
            int actuator=port.arm>=0?port.arm:net.stops.at(port.node).asset;
            for(auto& v:s.transferLimits)if(v.nodes.front()==actuator&&v.key==key)
                link.secondsPerUnit=v.debit/(60.*v.increment);
            if(port.arm>=0){
                auto& asset=s.assets.at(port.arm);
                auto& arm=p.hw.at(asset.name);
                auto& tile=s.assets.at(net.stops.at(port.node).asset);
                int tier=tile.branchSide?p.hw.splitters.at(tile.name):p.hw.grades.at(tile.name);
                link.hand=asset.handSize(p.hw,key);
                link.full=arm.full;
                link.contact=p.hw.contact(key,tier,port.both);
            }
            if(auto it=debit.find(port.arm);it!=debit.end())link.debit=it->second;
            if(auto it=pulse.find({key,port.arm});it!=pulse.end())link.pulse=it->second;
        };
        for(auto& u:net.deposits)contact(u,true);
        for(auto& u:net.draws)contact(u,false);
    }
    void direct(const Problem& p,const FactoryState& s,const Shipment& flow,int arm){
        if(!plant.tasks.at(flow.from).outputs.contains(flow.key)||!plant.tasks.at(flow.to).inputs.contains(flow.key)){
            covered=false;return;
        }
        inventory(p,s,flow.key,arm,flow.from,flow.to,flow.rate);
    }
};

// Little's law for the installed solid flows. For a mixed stream the
// first moment of the remaining supply changes at each injection. This
// gives the same total as integrating flow along each belt segment and
// avoids pretending that every consumer draws from the first source.
struct TransitCost {
    ProductionTiming timing;
    TransitCost(const Problem& p,const FactoryState& s):timing(p,s){}
    struct Service {double rate=0,items=0;};
    map<string,map<fcc::sharing::Claim,Service>> groups;
    map<string,double> priorityPressure;
    double moving=0;
    map<string,double> pipeline;
    map<pair<int,string>,Service> arrivals;
    double delay(int group,const string& key)const{
        auto it=arrivals.find({group,key});
        return it!=arrivals.end()&&it->second.rate>0?it->second.items/it->second.rate:0.;
    }
    map<string,DirectedSupply> supply;
    void direct(const Problem& p,const FactoryState& s,const Shipment& flow,int arm){
        double seconds=halfSwing(p,s,arm);
        timing.direct(p,s,flow,arm);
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
        pipeline[key]+=items;
        auto& received=arrivals[{machine>=0?p.owner.at(machine):-1,key}];
        received.rate+=rate;received.items+=items;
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
        if(!c.network){
            auto order=DepositPriority::prefix(p,s,c);
            if(order.stations.size()>1)priorityPressure[c.key]+=order.pressure();
        }
        BeltSpan span(p,s,c);
        if(p.competingItems){
            auto passage=span.graph(p,s,c,timing.readers);
            timing.passage(p,s,c.key,passage);
            if(p.feeds.contains(c.key)&&!p.retention.contains(c.key))supply[c.key].append(passage);
        }
        if(c.network){
            span.deliveries(p,s,c,[&](int machine,double rate,double seconds){
                receive(p,s,c.key,machine,rate,seconds);
            });
            return;
        }
        double level=s.inletRate(p,c),origin=0;
        for(int id:c.tracks)for(auto& t:s.tracks[id].taps){
            double q=s.researchRate(p,c.key,t.machine,t.amount);
            double at=span.positions.at(t.p).seconds,hand=halfSwing(p,s,t.arm)+halfSwing(p,s,t.relay);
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
        if(!priorityPressure.empty())forecast["deposit_pressure_per_second"]=priorityPressure;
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
