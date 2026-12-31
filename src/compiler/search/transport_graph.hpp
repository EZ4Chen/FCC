#pragma once
#include "routing/topology.hpp"
#include "routing/routing.hpp"
#include "search/joint_choices.hpp"
#include "search/open_ports.hpp"

namespace physical {
// T for one immutable mapping. Track numbers are local to that mapping.
// The graph owns every selected connection. PortPlan is only the physical
// projection at the boundary with the belt installer. Neither a flow nor
// the order in which a sketch happened to be generated owns a connection.
struct TransportSearch {
    using Graph=fcc::logistics::Transport;
    using Medium=fcc::logistics::Medium;
    using Lane=fcc::logistics::Lane;
    using Function=fcc::logistics::Function;
    using Device=PortPlan::Device;
    using Row=vector<int>;
    Graph graph;
    Row station;                    // physical station -> vertex
    map<int,int> site;              // vertex -> physical station or ~device
    vector<Device> devices;
    Row tier;                       // arc -> optional fixed belt grade
    set<string> pooled,explicitKeys;
    set<string> editable;
    size_t reconnections=0;
    explicit TransportSearch(Graph&& g):graph(move(g)){}

    struct Margin {
        int deposits=0,draws=0;
        double rate=0;
        bool open()const{return deposits&&draws;}
    };
    template<class Banks>
    static auto margins(const Problem& p,const Banks& banks){
        map<string,Margin> result;
        for(auto& bank:banks)for(auto& t:bank.tracks){
            if(!StationDomain::accepts(p,t))continue;
            auto& a=result[t.key];
            double q=t.rate();
            if(q>0){++a.deposits;a.rate+=q;}
            if(q<0)++a.draws;
        }
        return result;
    }

    // A station is an indivisible directed service interval here. Tap
    // order, machine identity and inventories are kept in the mapping.
    // All other materials stay on the same parent, including direct hands.
    static TransportSearch open(const Problem& p,const FactoryState& s,set<string> keys,
                                const SupplyBranches& branches={}){
        auto movable=StationDomain::movable(p,s,keys);
        keys.clear();
        SupplyGraph view(p,s,false);
        for(auto& h:s.direct)view.direct(h);
        for(auto& tap:s.deposits){
            auto& key=s.assets.at(tap.chest).net;
            int stock=view.stock(tap.chest,p.production.index.at(key));
            view.attach(stock,tap.machine,true,{Medium::Handling,view.device(tap.arm,Function::Hand)});
            view.outside(stock,false,{Medium::Handling},true);
        }
        Row nodes(s.tracks.size(),-1);
        for(int i=0;i<int(s.tracks.size());++i){
            auto& t=s.tracks[i];
            if(!movable[i])continue;
            if(s.network&&s.network->stations.contains(t.key)&&!s.network->nodes.contains(i)){
                movable[i]=false;
                continue;
            }
            keys.insert(t.key);
            auto& g=view.graph;
            int at=nodes[i]=g.junction(p.production.index.at(t.key));
            for(auto& tap:t.taps)view.transfer(at,tap);
        }
        // Preserve the rest of the plant, including boundary visits,
        // shared lanes, hand-offs and stock identities. Fluid boxes are
        // distinct open contacts until pipe routing proves connectivity.
        for(auto& c:s.circuits){
            auto& service=view.graph.service.emplace_back();
            auto* contracted=!c.tracks.empty()&&movable.at(c.tracks.front())?&nodes:nullptr;
            if(c.network){
                for(int id:c.tracks)service.push_back({nodes.at(id),stationAddress(p,s.tracks.at(id))});
            }else if(c.fluid){
                int mat=p.production.index.at(c.key);
                for(int id:c.tracks)for(auto& tap:s.tracks.at(id).taps)if(tap.machine>=0){
                    int v=view.graph.junction(mat);
                    view.attach(v,tap.machine,tap.amount>0,{Medium::Pipe});
                }
                if(c.input>0)view.outside(view.graph.junction(mat),true,{Medium::Pipe});
                if(c.output>0)view.outside(view.graph.junction(mat),false,{Medium::Pipe});
            }else if(branches.empty()||!c.branches.empty())view.ordinary(c,contracted);
            else{
                // Project an ordered cut before routing. An interval has
                // a real takeoff even though its site is still unverified.
                auto planned=c;
                for(size_t i=0;i<c.tracks.size();++i)for(auto& [_,b]:forksAt(branches,c.tracks[i])){
                    if(b.count<=0||size_t(b.count)>c.tracks.size()-i)
                        throw Blocked("invalid supply branch span",-1,c.key);
                    planned.branches.push_back({b.track,-1,{},b.count});
                }
                view.ordinary(planned,contracted);
            }
        }
        TransportSearch result(move(view.graph));
        result.editable=move(keys);
        result.station=move(nodes);
        for(int i=0;i<int(result.station.size());++i)if(result.station[i]>=0)
            result.site.emplace(result.station[i],i);
        for(auto& fork:view.takeoffs){
            if(result.station.at(fork.track)<0)continue;
            auto& node=result.graph.nodes.at(fork.node);
            Device d{{},0,1,{}};
            if(auto it=branches.find({fork.track,-fork.count});it!=branches.end()){
                auto& site=it->second;
                d.p=site.trunk;d.dir=site.dir;d.side=site.side;
            }else if(fork.asset>=0){
                auto& a=s.assets.at(fork.asset);
                d={a.p,a.dir,a.branchSide,a.name};
            }
            int id=~int(result.devices.size());
            result.site.emplace(fork.node,id);
            result.channels.emplace(pair{id,node.material},fork.node);
            result.resource.push_back(node.device);
            result.devices.push_back(move(d));
        }
        result.tier.resize(result.graph.arcs.size());
        return result;
    }
    const string& key(int node)const{return graph.contract.materials.at(graph.nodes.at(node).material).key;}
    int device(Device v,int in,int out){
        auto kind=v.join()?Function::Conveyor:v.filter.empty()?Function::Distributor:Function::Selector;
        int id=graph.resource({kind,in,out,v.priority,v.filter});
        devices.push_back(move(v));
        resource.push_back(id);
        return ~int(devices.size()-1);
    }
    int channel(int id,int material){
        if(id>=0){
            int v=station.at(id);
            if(v<0)throw Blocked("incompatible station");
            if(graph.nodes[v].material==material)return v;
            // A second commodity traverses this station without binding
            // any of its taps. Typing in BeltNetwork proves continuity.
            auto [it,fresh]=channels.try_emplace({id,material});
            if(fresh){
                it->second=graph.junction(material);
                site.emplace(it->second,id);
            }
            return it->second;
        }
        auto [it,fresh]=channels.try_emplace({id,material});
        if(fresh){
            it->second=graph.junction(material,resource.at(~id));
            site.emplace(it->second,id);
        }
        return it->second;
    }
    int belt(int from,int out,int to,int in,int grade=0,Lane lane=Lane::Unbound){
        int shared=lane==Lane::Unbound?-1:graph.nodes.at(from).device;
        int i=graph.connect(from,to,{Medium::Belt,shared,lane,out,in});
        tier.push_back(grade);
        return i;
    }
    void ingest(const BeltNetwork& net,const PortPlan* placed=nullptr){
        Row ids;
        for(int i=0;i<int(net.plan.devices.size());++i){
            auto& v=net.nodes.at(~i);
            ids.push_back(device(placed?placed->devices.at(i):net.device(~i),v.inputs(),v.outputs()));
        }
        for(auto& [k,_]:net.stations)explicitKeys.insert(k);
        pooled.insert(net.plan.pooled.begin(),net.plan.pooled.end());
        for(size_t i=0;i<net.plan.links.size();++i){
            auto& e=net.plan.links[i];
            // The two outputs of a shared fork are different belts.
            int segment=net.streams[i].size()>1?graph.resource({Function::Conveyor}):-1;
            for(auto& [k,load]:net.streams[i]){
                int mat=graph.contract.index.at(k);
                int u=channel(e.from<0?ids[~e.from]:e.from,mat);
                int v=channel(e.to<0?ids[~e.to]:e.to,mat);
                int arc=belt(u,e.out,v,e.in,e.tier,load.lane<0?Lane::Unbound:load.lane?Lane::B:Lane::A);
                if(segment>=0)graph.arcs[arc].channel.resource=segment;
            }
        }
    }
    static shared_ptr<TransportSearch> capture(const Problem& p,const FactoryState& s,set<string> keys,
                                              const PortPlan* placed=nullptr,const SupplyBranches& branches={}){
        if(s.network)for(auto& [k,_]:s.network->stations)keys.insert(k);
        auto result=make_shared<TransportSearch>(open(p,s,move(keys),branches));
        if(s.network)result->ingest(*s.network,placed);
        return result;
    }
    // A branch works on a copy. Releasing one member of a shared device
    // also releases its other material. Every untouched resource keeps
    // its exact socket, lane and equipment. Isolated devices disappear
    // when the state is compacted for installation.
    set<string> coupled(set<string> keys)const{
        map<int,vector<string>> owners;
        map<string,vector<int>> affected;
        for(auto& [pair,v]:channels){
            owners[pair.first].push_back(key(v));
            affected[key(v)].push_back(pair.first);
        }
        vector<string> queue(keys.begin(),keys.end());
        for(size_t i=0;i<queue.size();++i)for(int id:affected[queue[i]])
            for(auto& k:owners[id])if(keys.insert(k).second)queue.push_back(k);
        return keys;
    }
    set<string> release(set<string> keys){
        keys=coupled(move(keys));
        for(auto& k:keys){pooled.erase(k);explicitKeys.erase(k);}
        for(auto& visits:graph.service)
            if(!visits.empty()&&site.contains(visits.front().node)&&keys.contains(key(visits.front().node)))visits.clear();
        erase([&](const auto& e){return owns(e,keys);});
        return keys;
    }
    bool owns(const auto& e,const set<string>& keys)const{
        return e.channel.medium==Medium::Belt&&site.contains(e.from)&&site.contains(e.to)&&keys.contains(key(e.from));
    }
    template<class Remove>
    void erase(Remove remove){
        size_t dst=0;
        for(auto& v:graph.nodes)v.exits.clear();
        for(size_t i=0;i<graph.arcs.size();++i){
            auto& e=graph.arcs[i];
            if(remove(e))continue;
            graph.nodes[e.from].exits.push_back(int(dst));
            graph.arcs[dst]=e;tier[dst++]=tier[i];
        }
        graph.arcs.resize(dst);tier.resize(dst);
    }
    Row edges(const string& material)const{
        Row ids;
        for(int i=0;i<int(graph.arcs.size());++i){
            auto& e=graph.arcs[i];
            if(e.channel.medium==Medium::Belt&&e.channel.lane==Lane::Unbound&&
               site.contains(e.from)&&site.contains(e.to)&&key(e.from)==material)
                ids.push_back(i);
        }
        return ids;
    }
    void reconnect(const Row& cut,const Row& mate){
        for(int id:cut)graph.arcs.at(id).linked=false;
        graph.reconnect(cut,mate);
        for(size_t i=0;i<mate.size();++i)reconnections+=int(i)!=mate[i];
    }
    // Open an induced set of ordinary devices plus any selected arcs.
    // Boundary sockets are single-use stubs, not sources with prescribed
    // rates. Even the zero-device replacement is proposed this way. The
    // unchanged parent owns the inverse, including all original grades.
    template<class Add>
    void replace(const string& material,const Row& cut,const set<int>& removed,
                 OpenPorts ports,int slots,Add add){
        using Slot=OpenPorts::Socket;
        vector<Slot> heads,ends;
        for(int node:removed){
            int id=site.at(node);
            if(id>=0||devices[~id].join()||!devices[~id].filter.empty()||key(node)!=material)
                throw Blocked("shared device needs a joint release");
        }
        for(int id:cut){
            auto& arc=graph.arcs.at(id);
            if(!arc.linked||arc.channel.medium!=Medium::Belt||arc.channel.lane!=Lane::Unbound||
               key(arc.from)!=material)throw Blocked("invalid transport cut");
            arc.linked=false;
        }
        for(auto& e:graph.arcs){
            bool from=removed.contains(e.from),to=removed.contains(e.to);
            if(e.linked&&!from&&!to)continue;
            e.linked=false;
            if(!from)heads.push_back({e.from,e.channel.outlet});
            if(!to)ends.push_back({e.to,e.channel.inlet});
        }
        Row x(heads.size()),y(ends.size());
        iota(x.begin(),x.end(),0);iota(y.begin(),y.end(),0);
        int mat=graph.contract.index.at(material);
        if(!ports.build(move(x),move(y),slots,add,[&](Slot a,Slot b){
            if(a.node>=0)a=heads.at(a.node);else a.node=channel(a.node,mat);
            if(b.node>=0)b=ends.at(b.node);else b.node=channel(b.node,mat);
            belt(a.node,a.index,b.node,b.index);
        },true))throw Blocked("unclosed replacement");
        erase([](const auto& edge){return !edge.linked;});
        reconnections+=heads.size();
    }
    // Two independent channels on a single belt. Contracting this pair
    // during generation leaves two ordinary arcs. Expansion uses one
    // shared side-load and one selector, never two physical trunks.
    void share(int left,int right,Device entrance,Device exit){
        auto x=graph.arcs.at(left),y=graph.arcs.at(right);
        if(x.channel.lane!=Lane::Unbound||y.channel.lane!=Lane::Unbound||
           key(x.from)==key(y.from))throw Blocked("incompatible lane pair");
        int join=device(move(entrance),2,1),split=device(move(exit),1,2);
        for(int side:{0,1}){
            int id=side?right:left;
            auto e=graph.arcs[id];
            int mat=graph.nodes[e.from].material;
            int a=channel(join,mat),b=channel(split,mat);
            graph.arcs[id].to=a;
            graph.arcs[id].channel.inlet=side;
            belt(a,0,b,0,0,side?Lane::B:Lane::A);
            belt(b,side,e.to,e.channel.inlet);
        }
    }
    // This projection is also the closure check. No dangling socket
    // becomes a fictitious external source to make the graph feasible.
    PortPlan project()const{
        PortPlan plan;
        plan.pooled=pooled;
        vector<bool> live(devices.size());
        map<int,pair<int,int>> masks;
        for(auto& e:graph.arcs)if(owns(e,explicitKeys)){
            if(!e.linked)throw Blocked("open transport edge");
            int a=site.at(e.from),b=site.at(e.to);
            if(a<0){live[~a]=true;masks[a].second|=1<<e.channel.outlet;}
            if(b<0){live[~b]=true;masks[b].first|=1<<e.channel.inlet;}
        }
        Row ids(devices.size());
        for(int i=0;i<int(devices.size());++i)if(live[i]){
            auto& r=graph.resources.at(resource.at(i));
            if(masks[~i]!=pair{(1<<r.inputs)-1,(1<<r.outputs)-1})throw Blocked("unpaired device");
            ids[i]=~int(plan.devices.size());
            plan.devices.push_back(devices[i]);
        }
        auto lower=[&](int v){int id=site.at(v);return id<0?ids[~id]:id;};
        map<int,PortPlan::Link> shared;
        set<pair<int,Lane>> occupied;
        for(size_t i=0;i<graph.arcs.size();++i){
            auto& e=graph.arcs[i];
            if(!owns(e,explicitKeys))continue;
            PortPlan::Link link{lower(e.from),e.channel.outlet,lower(e.to),e.channel.inlet,tier.at(i)};
            if(e.channel.lane!=Lane::Unbound){
                if(e.channel.resource<0||!occupied.emplace(e.channel.resource,e.channel.lane).second)
                    throw Blocked("invalid shared lane ownership");
                auto [it,first]=shared.emplace(e.channel.resource,link);
                if(!first){
                    if(it->second!=link)throw Blocked("inconsistent shared trunk");
                    continue;
                }
            }
            plan.links.push_back(link);
        }
        if(occupied.size()!=2*shared.size())throw Blocked("missing peer lane");
        return plan;
    }
private:
    Row resource;
    map<pair<int,int>,int> channels;
};
} // namespace physical
