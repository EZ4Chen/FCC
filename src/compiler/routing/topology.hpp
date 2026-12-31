#pragma once
#include "search/state.hpp"
#include "routing/supply_plan.hpp"
#include "routing/lane_use.hpp"
#include "routing/network.hpp"
#include <fcc/model/logistics.hpp>

namespace physical {

inline fcc::logistics::Station stationAddress(const Problem& p,const Track& track){
    auto point=[&](const Tap& t)->fcc::logistics::Station::Contact{
        if(t.machine<0)return {"",-1,t.p.x,t.p.y};
        auto& step=p.production.steps.at(p.owner.at(t.machine));
        return {step.id,t.machine-step.first,t.p.x,t.p.y};
    };
    auto a=point(track.taps.front()),b=point(track.taps.back());
    return {min(a,b),max(a,b),int(track.port)};
}

// The search and the installed decision use the same directed construction.
// Before installation only the material labels, ordering and reachability
// matter. After installation identify each shared device by its actual site.
struct SupplyGraph {
    using Graph=fcc::logistics::Transport;
    using Function=fcc::logistics::Function;
    using Medium=fcc::logistics::Medium;
    using Lane=fcc::logistics::Lane;
    using Channel=fcc::logistics::Channel;
    const Problem& p;
    const FactoryState& s;
    Graph graph;
    bool installed;
    map<int,int> devices;
    map<pair<int,int>,int> stores;
    set<int> deliveries;
    map<int,const SortingStage*> upstream;
    map<Point,int> tiles;
    SupplyGraph(const Problem& input,const FactoryState& state,bool bound):
        p(input),s(state),graph(input.production),installed(bound){
        if(!bound)return;
        for(int i=0;i<int(s.assets.size());++i)tiles.emplace(s.assets[i].p,i);
        map<int,const SortingStage*> previous;
        for(auto& stage:s.sorters){
            upstream.emplace(stage.box,previous[stage.machine]);
            previous[stage.machine]=&stage;
        }
    }
    int device(int id,Function kind){
        if(id<0)return -1;
        auto [it,first]=devices.try_emplace(id,int(graph.resources.size()));
        if(first){
            fcc::logistics::Resource v{kind};
            if(installed){
                auto& a=s.assets.at(id);
                v.mount=fcc::logistics::Mount{p.hw.prototype(a.name),p.hw.quality(a.name),a.p.x,a.p.y,a.dir,a.branchSide};
            }
            graph.resource(move(v));
        }
        return it->second;
    }
    int stock(int id,int material){
        // A mixed chest has several material vertices and one inventory.
        auto [it,first]=stores.try_emplace(pair{id,material});
        if(first)it->second=graph.junction(material,-1,device(id,Function::Inventory));
        return it->second;
    }
    // A pickup can serve both a recipe ingredient and fuel. Preserve both
    // obligations and their common resource, without duplicating its rate.
    void attach(int at,int machine,bool source,Channel channel){
        int material=graph.nodes[at].material;
        auto& step=p.production.steps.at(p.owner.at(machine));
        for(int id:step.ports){
            auto& pin=p.production.ports[id];
            if(pin.material!=material||pin.source()!=source)continue;
            int end=graph.terminal(id,machine);
            graph.connect(source?end:at,source?at:end,channel);
        }
    }
    void outside(int at,bool input,Channel channel,bool deliveryOnly=false){
        if(deliveryOnly&&!deliveries.insert(at).second)return;
        auto& net=p.production.materials[graph.nodes.at(at).material];
        for(int id:input?net.sources:net.sinks){
            auto& pin=p.production.ports[id];
            if(!pin.external()||(deliveryOnly&&pin.role!=fcc::production::Role::Delivery))continue;
            int end=graph.terminal(id);
            graph.connect(input?end:at,input?at:end,channel);
        }
    }
    // Walk back from the actual pickup. Multiple takeoffs can share the
    // same incoming relay, including several items from a common bin.
    void withdraw(int at,int machine,int arm){
        Channel channel{Medium::Handling,device(arm,Function::Hand)};
        if(!upstream.empty()){
            auto pickup=tiles.find(s.assets.at(arm).pickup(p.hw));
            if(pickup!=tiles.end()&&upstream.contains(pickup->second)){
                int id=pickup->second,material=graph.nodes[at].material;
                for(;;){
                    bool linked=stores.contains({id,material});
                    int box=stock(id,material);
                    graph.connect(box,at,channel);
                    if(linked)return;
                    auto* prev=upstream.at(id);
                    at=box;
                    if(!prev){channel.resource=-1;break;}
                    channel.resource=device(prev->relay,Function::Hand);
                    graph.resources.at(channel.resource).excluded=prev->reserved;
                    id=prev->box;
                }
            }
        }
        attach(at,machine,true,channel);
    }
    void direct(const Direct& link){
        auto& f=link.flow;
        int material=p.production.index.at(f.key);
        int from=graph.junction(material),to=graph.junction(material);
        int hand=device(link.arm,Function::Hand);
        attach(from,f.from,true,{Medium::Handling,hand});
        graph.connect(from,to,{Medium::Direct,hand});
        attach(to,f.to,false,{Medium::Handling,hand});
    }
    void transfer(int at,const Tap& tap){
        bool source=tap.amount>0;
        auto hand=Channel{Medium::Handling,device(tap.arm,Function::Hand)};
        if(installed&&(tap.buffer>=0||tap.chest>=0||tap.relay>=0)){
            int id=tap.buffer>=0?tap.buffer:tap.chest;
            if(tap.relay>=0){
                auto& arm=s.assets.at(tap.arm);
                id=tiles.at(source?arm.pickup(p.hw):arm.drop(p.hw));
            }
            int box=stock(id,graph.nodes[at].material);
            graph.connect(source?box:at,source?at:box,hand);
            if(tap.chest>=0)outside(box,false,{Medium::Handling},true);
            if(tap.relay>=0){
                if(source)withdraw(box,tap.machine,tap.relay);
                else attach(box,tap.machine,false,{Medium::Handling,device(tap.relay,Function::Hand)});
            }
        }else if(tap.machine>=0){
            if(source&&installed)withdraw(at,tap.machine,tap.arm);
            else attach(at,tap.machine,source,hand);
        }
    }

    // All active sockets on a material channel are connected through
    // its own junction. Other materials share the entity, not the flow.
    map<int,int> proposed,segments;
    int sharedSegment(int index){
        auto [it,fresh]=segments.try_emplace(index);
        if(fresh)it->second=graph.resource({Function::Conveyor});
        return it->second;
    }
    void portGraph(const Circuit& c){
        auto& net=*s.network;
        int material=p.production.index.at(c.key);
        map<int,pair<int,int>> ends;
        for(int id:net.order){
            auto& v=net.nodes.at(id);
            if(!v.items.contains(c.key))continue;
            int first=-1,last=-1;
            if(id>=0){
                auto& track=s.tracks.at(id);
                int lane=v.items.at(c.key).lane;
                for(auto& tap:track.taps){
                    int site=installed?device(tiles.at(tap.p),Function::Conveyor):-1;
                    int at=graph.junction(material,site);
                    if(first<0){
                        first=at;
                        if(installed&&track.key==c.key)graph.service.back().push_back({at,stationAddress(p,track)});
                    }else if(lane<0)graph.connect(last,at,{Medium::Belt});
                    else graph.connect(last,at,{Medium::Belt,installed?graph.nodes.at(last).device:sharedSegment(~id),
                                                lane?Lane::B:Lane::A});
                    last=at;
                    if(track.key==c.key)transfer(at,tap);
                }
            }else{
                auto& d=net.device(id);
                auto kind=d.join()?Function::Conveyor:d.filter.empty()?Function::Distributor:Function::Selector;
                int resource;
                if(installed)resource=device(s.installed->nodes.at(id).front(),kind);
                else{
                    auto [i,inserted]=proposed.try_emplace(id,int(graph.resources.size()));
                    if(inserted)graph.resource({kind});
                    resource=i->second;
                }
                auto& mode=graph.resources.at(resource);
                if(kind==Function::Distributor){mode.inputs=v.inputs();mode.outputs=v.outputs();}
                mode.priority=d.priority;
                mode.filter=d.filter;
                if(!d.filter.empty())mode.quality=p.itemQuality(d.filter);
                first=last=graph.junction(material,resource);
            }
            ends[id]={first,last};
        }
        for(int i=0;i<int(net.plan.links.size());++i)if(net.streams[i].contains(c.key)){
            auto& e=net.plan.links[i];
            auto socket=[&](int id,int slot){return id>=0||net.device(id).join()?-1:slot;};
            int last=ends.at(e.from).second;
            int out=socket(e.from,e.out),in=socket(e.to,e.in);
            int lane=net.streams[i].at(c.key).lane;
            Channel edge{Medium::Belt,-1,Lane::Unbound,out,-1};
            if(lane>=0){
                edge.lane=lane?Lane::B:Lane::A;
                auto asset=graph.nodes.at(last).device;
                edge.resource=asset>=0&&graph.resources.at(asset).function==Function::Conveyor?asset:sharedSegment(i);
            }
            if(installed)for(int tile:s.installed->links.at(i)){
                int asset=device(tile,Function::Conveyor);
                int next=graph.junction(material,asset);
                graph.connect(last,next,edge);
                edge.outlet=-1;edge.resource=asset;
                last=next;
            }
            edge.inlet=in;
            graph.connect(last,ends.at(e.to).first,edge);
        }
    }
    // A branch owns [begin,end). Its first exit is the continuing trunk,
    // its second exit the takeoff. An interval may end on the last station
    // when a real outlet or an onward conveyor follows it.
    struct Takeoff {int node,track,count,asset;};
    vector<Takeoff> takeoffs;
    template<class Sorted>
    void belt(const Circuit& c,bool balanced,Sorted sorted,const vector<int>* stations=nullptr){
        if(c.network){portGraph(c);return;}
        int material=p.production.index.at(c.key);
        struct Exit {int node,socket=-1;};
        // An editable internal station has one direction of transfer.
        // Its taps have already been attached to a single graph vertex.
        Exit head{stations?-1:graph.junction(material)};
        if(c.input>0){
            Channel inlet{Medium::Belt,installed?device(c.path.front(),Function::Conveyor):-1};
            int lane=s.tracks.at(c.tracks.front()).inletLane;
            if(installed&&lane>=0)inlet.lane=lane?Lane::B:Lane::A;
            outside(head.node,true,inlet);
        }
        vector<const Branch*> branches;
        for(auto& b:c.branches)branches.push_back(&b);
        if(branches.size()>1){
            // Local edits can install siblings in either order.
            map<int,int> pos;
            for(int id:c.tracks)pos.emplace(id,int(pos.size()));
            ranges::sort(branches,{},[&](auto b){return pair{pos.at(b->track),-b->count};});
        }
        vector<SupplyPlan::Interval> forks;
        if(!branches.empty()){
            SupplyPlan::Regions spans;
            for(auto b:branches)spans.push_back(c.stations(*b));
            forks=SupplyPlan::intervals(c.tracks,spans,c.continues());
            if(forks.size()!=spans.size())throw Blocked("invalid supply topology",-1,c.key);
        }
        auto advance=[&](int target,Channel channel){
            channel.outlet=head.socket;
            if(head.node>=0)graph.connect(head.node,target,channel);
            head={target,stations?0:-1};
        };
        vector<pair<size_t,Exit>> resume;
        size_t next=0;
        for(size_t i=0;i<c.tracks.size();++i){
            while(!resume.empty()&&resume.back().first==i){
                head=resume.back().second;
                resume.pop_back();
            }
            while(next<forks.size()&&forks[next].begin==i){
                int id=installed?device(branches[next]->splitter,Function::Distributor)
                                :graph.resource({Function::Distributor});
                auto& mode=graph.resources.at(id);
                mode.inputs=1;mode.outputs=2;
                mode.priority=installed?(balanced?-1:1):fcc::logistics::Resource::undecided;
                int split=graph.junction(material,id);
                if(stations){
                    auto& b=*branches[next];
                    takeoffs.push_back({split,b.track,b.count,b.splitter});
                }
                advance(split,{Medium::Belt,-1,Lane::Unbound,-1,0});
                resume.emplace_back(forks[next++].end,Exit{split,0});
                head={split,1};
            }
            int id=c.tracks[i];
            auto& track=s.tracks.at(id);
            if(stations){
                int at=stations->at(id);
                advance(at,{Medium::Belt,-1,Lane::Unbound,-1,0});
                graph.service.back().push_back({at,stationAddress(p,track)});
                continue;
            }
            Channel channel{Medium::Belt};
            if(track.bus>=0){
                channel.lane=track.inletLane?Lane::B:Lane::A;
                if(installed)channel.resource=device(c.path.front(),Function::Conveyor);
                else{
                    auto [it,fresh]=lanes.try_emplace(~track.bus,int(graph.resources.size()));
                    if(fresh)graph.resource({Function::Conveyor});
                    channel.resource=it->second;
                }
            }else if(track.mate>=0){
                auto side=track.laneUse(id).side;
                if(installed)require(side>=0,"unbound installed belt side");
                // At the abstract stage there may be no assets yet.
                int asset=installed?(track.inletLane>=0?c.path.front():tiles.at(track.feed+delta[track.entry])):min(id,track.mate);
                if(installed)channel.resource=device(asset,Function::Conveyor);
                else{
                    auto [it,fresh]=lanes.try_emplace(asset,int(graph.resources.size()));
                    if(fresh)graph.resource({Function::Conveyor});
                    channel.resource=it->second;
                }
                channel.lane=side<0?Lane::Unbound:side?Lane::B:Lane::A;
            }
            bool first=true;
            for(auto& tap:track.taps){
                int site=installed?device(tiles.at(tap.p),Function::Conveyor):-1;
                int at=graph.junction(material,site);
                advance(at,channel);
                if(first&&!graph.service.empty())graph.service.back().push_back({at,stationAddress(p,track)});
                first=false;
                if(tap.sorted>=0)sorted(at,tap);
                else transfer(at,tap);
            }
        }
        if(!resume.empty())head=resume.back().second;
        if(c.output>0||c.through){
            int end=graph.junction(material,c.through?graph.resource({Function::Continuation}):-1);
            Channel delivery{Medium::Belt,installed?device(c.path.back(),Function::Conveyor):-1};
            if(installed&&c.outletPeer>=0)delivery.lane=c.secondOutlet?Lane::B:Lane::A;
            advance(end,delivery);
            if(c.output>0)outside(end,false,{Medium::Belt});
        }
    }
    map<int,int> lanes;
    void ordinary(const Circuit& c,const vector<int>* stations=nullptr){
        belt(c,false,[&](int at,const Tap& tap){
            for(auto& [producer,_]:s.collection.outlets.at(tap.sorted).producers)
                attach(at,producer,true,{Medium::Handling});
        },stations);
    }
};

inline fcc::logistics::Transport supplyTopology(const Problem& p,const FactoryState& s,
                                               const set<string>& keys){
    SupplyGraph view(p,s,false);
    for(auto& hand:s.direct)if(keys.contains(hand.flow.key))view.direct(hand);
    for(auto& c:s.circuits){
        if(!keys.contains(c.key)||c.fluid||p.retention.contains(c.key))continue;
        view.ordinary(c);
    }
    return move(view.graph);
}
} // namespace physical
