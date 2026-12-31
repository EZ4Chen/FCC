#pragma once
#include "search/state.hpp"
#include "routing/directed_supply.hpp"

namespace physical {
template<class F>
inline void tankPorts(const Hardware::Tank& t,Point origin,int turn,F visit){
    Point center=origin+Point{t.size/2,t.size/2};
    for(auto [x,y,d]:t.ports){
        int face=(d/4+turn)%4;
        visit(center+rotateBy({x,y},turn)+delta[face],face);
    }
}

struct PipelineExtent {
    double limit=numeric_limits<double>::infinity();
    double left=limit,top=limit,right=-limit,bottom=-limit;
    void include(const PipelineBox& box,Point origin,Point size,int turn){
        limit=min(limit,box.limit);
        auto [x,y,u,v]=box.bounds;
        for(int i=0;i<turn;++i){
            tie(x,y)=pair{-y,x};
            tie(u,v)=pair{-v,u};
        }
        double cx=origin.x+size.x*.5,cy=origin.y+size.y*.5;
        left=min(left,cx+min(x,u));right=max(right,cx+max(x,u));
        top=min(top,cy+min(y,v));bottom=max(bottom,cy+max(y,v));
    }
    double span()const{return max(right-left,bottom-top);}
};

// Pipe and box identities come from the installed geometry. Only two-way
// contacts are free passages for the router. Valves remain directed edges.
struct FluidGraph {
    struct Contact {int node;const Socket* socket;};
    struct Terminal {int node,machine;double rate;int socket=-1;bool emitting=false;};
    vector<int> parent;
    vector<pair<int,int>> valves,joins;
    vector<Terminal> terminals;
    vector<string> keys;
    map<int,int> pipes;
    int node(const string& key){
        keys.push_back(key);
        int i=int(parent.size());parent.push_back(i);return i;
    }
    int root(int i){
        while(parent[i]!=i){parent[i]=parent[parent[i]];i=parent[i];}
        return i;
    }
    void attach(int a,int b,bool forward=true,bool back=true){
        if(!forward&&!back)return;
        if(keys[a]!=keys[b])throw Blocked("mixed fluid contact",-1,keys[a]);
        if(forward&&back)parent[root(a)]=root(b);
        else valves.emplace_back(forward?a:b,forward?b:a);
    }
    FluidGraph(const Problem& p,const FactoryState& s){
        if(ranges::none_of(p.modules,[](auto& m){return !m.sockets.empty();}))return;
        map<Point,int> tiles;
        for(auto& c:s.circuits)if(c.fluid)for(int id:c.path){
            auto& a=s.assets.at(id);
            if(!tiles.emplace(a.p,id).second||a.net!=c.key)throw Blocked("duplicate fluid asset",-1,c.key);
            pipes[id]=node(c.key);
        }
        for(auto [pt,id]:tiles){
            auto& a=s.assets[id];
            for(int d=0;d<4;++d)if(a.name==p.hw.pipe||a.dir==d){
                auto it=tiles.find(pt+delta[d]);
                if(it==tiles.end()||it->second<id)continue;
                auto& b=s.assets[it->second];
                if(b.name==p.hw.pipe||b.dir==(d+2)%4)attach(pipes.at(id),pipes.at(it->second));
            }
            if(a.name==p.hw.buried){
                int peer=-1;
                for(int n=1;n<=p.hw.pipeReach;++n){
                    auto it=tiles.find(pt-delta[a.dir]*n);
                    if(it==tiles.end())continue;
                    auto& b=s.assets[it->second];
                    if(b.name==p.hw.buried&&b.dir==(a.dir+2)%4){peer=it->second;break;}
                }
                if(peer<0)throw Blocked("orphan pipe-to-ground",-1,a.net);
                attach(pipes.at(id),pipes.at(peer));
            }
        }
        map<pair<Point,Point>,Contact> faces;
        vector<tuple<int,int,const PipelineBox*>> machines;
        for(int i=0;i<int(s.machines.size());++i){
            auto& mod=p.module(i);auto& m=s.machines[i];
            map<int,int> boxes;
            for(auto& port:mod.sockets){
                if(!boxes.contains(port.box))boxes[port.box]=node(port.key);
                int box=boxes.at(port.box);
                if(port.accepts&&port.emits)machines.emplace_back(box,i,&port.pipeline.value());
                int d=port.towardMachine(mod.size,m.turn,m.mirrored);
                Point q=m.origin+mod.face(port.slot,m.turn,m.mirrored),inside=q+delta[d];
                if(auto it=tiles.find(q);it!=tiles.end()){
                    auto& a=s.assets[it->second];
                    if(port.pipe&&(a.name==p.hw.pipe||a.dir==d))
                        attach(box,pipes.at(it->second),port.emits,port.accepts);
                }
                if(auto it=faces.find({q,inside});it!=faces.end()){
                    auto [other,socket]=it->second;
                    if(!port.fits(*socket))continue;
                    bool forward=port.emits&&socket->accepts,back=port.accepts&&socket->emits;
                    if(forward||back){
                        attach(box,other,forward,back);
                        joins.emplace_back(box,other);
                    }
                }else faces.emplace(pair{inside,q},Contact{box,&port});
            }
            for(auto& pin:mod.pins)if(pin.fluid){
                int box=boxes.at(mod.socket(pin.slot).box);
                auto chosen=s.boundMouths.find({i,pin.slot});
                int slot=chosen==s.boundMouths.end()?pin.slot:chosen->second;
                terminals.push_back({box,i,pin.amount*m.load,slot,pin.amount>0});
            }
        }
        for(auto& c:s.circuits)if(c.fluid&&(c.input||c.output)){
            int tap=pipes.at(c.path.at(c.outletPump>=0?1:0));
            require(c.parallel.size()+1==size_t(c.mouths(p.hw)),"missing fluid boundary mouths");
            double rate=(c.input-c.output)/c.mouths(p.hw);
            terminals.push_back({tap,-1,rate});
            for(auto q:c.parallel){
                int other=pipes.at(tiles.at(q));
                require(root(other)==root(tap),"isolated fluid boundary mouth");
                terminals.push_back({other,-1,rate});
            }
        }
        // Measure two-way segments before the flow audit joins directed
        // edges for reporting. A pump or a one-way input separates extents.
        map<int,PipelineExtent> extents;
        for(auto [id,n]:pipes){
            auto& a=s.assets[id];
            auto& box=a.name==p.hw.pipe?p.hw.pipeBox:p.hw.buriedBox;
            extents[root(n)].include(box.value(),a.p,{1,1},a.dir);
        }
        for(auto [n,id,box]:machines){
            auto& m=s.machines[id];
            extents[root(n)].include(*box,m.origin,p.module(id).extent(m.turn),m.turn);
        }
        if(!s.tanks.empty()||!s.fills.empty()){
            auto& t=p.hw.tank;
            auto measure=[&](int id){
                auto& a=s.assets.at(id);
                tankPorts(t,a.p,a.dir,[&](Point q,int face){
                    auto it=tiles.find(q);
                    if(it==tiles.end())return;
                    auto& pipe=s.assets[it->second];
                    if(pipe.name==p.hw.pipe||pipe.dir==(face+2)%4)
                        extents[root(pipes.at(it->second))].include(p.hw.tankBox.value(),a.p,{t.size,t.size},a.dir);
                });
            };
            for(int id:s.tanks)measure(id);
            for(auto& fill:s.fills)measure(fill.tank);
        }
        for(auto& [id,extent]:extents)if(extent.span()>extent.limit)
            throw Blocked(Conflict::Pipeline,"pipeline extent exceeded",-1,keys[id]);
    }
    // Balancing the planned flows is insufficient when a faster consumer
    // can drain another product's supply. Follow each installed source,
    // including one-way sockets. Disjoint pipe systems cannot compete.
    static set<int> competing(const Problem& p,const FactoryState& s){
        set<int> result;
        if(p.feeds.empty()||ranges::none_of(p.modules,[&](const auto& m){
            return ranges::any_of(m.pins,[&](const Pin& pin){return pin.fluid&&p.feeds.contains(pin.key);});
        }))return result;
        FluidGraph graph(p,s);
        map<int,vector<int>> edges,loads;
        set<int> sources,outlets;
        for(auto [from,to]:graph.valves)edges[graph.root(from)].push_back(graph.root(to));
        for(auto& t:graph.terminals){
            int n=graph.root(t.node);
            auto it=p.feeds.find(graph.keys[n]);
            if(it==p.feeds.end())continue;
            if(t.rate>0)sources.insert(n);
            if(t.rate<0&&t.machine<0&&!p.retention.contains(graph.keys[n]))outlets.insert(n);
            if(t.rate<0&&t.machine>=0&&it->second.contains(p.owner[t.machine]))
                loads[n].push_back(t.machine);
        }
        for(int start:sources){
            auto& key=graph.keys[start];
            const auto& users=p.feeds.at(key);
            vector<int> queue{start},members;
            set<int> visited;
            set<fcc::sharing::Claim> deliveries;
            for(size_t i=0;i<queue.size();++i){
                int at=queue[i];
                if(!visited.insert(at).second)continue;
                if(outlets.contains(at))deliveries.insert(fcc::sharing::Delivery{key});
                for(int next:edges[at])queue.push_back(next);
                for(int id:loads[at]){
                    deliveries.insert(s.serving(id,users.at(p.owner[id])));
                    members.push_back(id);
                }
            }
            if(deliveries.size()<2)continue;
            for(int id:members){
                const auto& machine=s.machines[id];
                const auto& m=p.module(id);
                if(fcc::rates::atMost(machine.capacity(m),machine.load))continue;
                if(p.signalMode=="none"||m.thermal||m.laboratory)
                    throw Blocked("shared fluid draw needs separate supply or machine control",-1,key);
                result.insert(id);
            }
        }
        return result;
    }
    // Use the same installed contacts as the nominal audit, before its
    // reporting pass joins weak components. This tests capacity after a
    // loss. It does not assert proportional pressure at a real machine.
    map<string,DirectedSupply::Exposure> outages(const Problem& p){
        struct Medium {
            DirectedSupply network;
            map<int,int> boxes;
            vector<pair<int,int>> edges;
            int box(int id){
                auto [it,added]=boxes.emplace(id,int(boxes.size()));
                if(added)network.add(-1,id,0,0);
                return it->second;
            }
        };
        map<string,Medium> media;
        int inlet=-1;
        for(auto& t:terminals){
            auto& key=keys[t.node];
            if(!p.feeds.contains(key)||p.retention.contains(key))continue;
            auto& m=media[key];
            int n=m.box(root(t.node));
            if(t.rate>0)m.network.deposits.push_back({n,t.machine<0?inlet--:t.machine,-1,t.rate});
            else if(t.rate<0)m.network.draws.push_back({n,t.machine,-1,-t.rate});
        }
        for(auto [a,b]:valves)if(auto it=media.find(keys[a]);it!=media.end()){
            auto& m=it->second;
            // As in the signed transport graph, both lookups can allocate IDs.
            int receiver=m.box(root(b));
            int sender=m.box(root(a));
            m.edges.emplace_back(sender,receiver);
        }
        map<string,DirectedSupply::Exposure> result;
        for(auto& [key,m]:media)result.emplace(key,m.network.hydraulic(m.edges));
        return result;
    }
    // A one-way port may serve several loads. Match only reachable pairs
    // and reroute earlier allocations when a later sink has fewer choices.
    J audit(const FactoryState& s,vector<Shipment>& flows){
        if(terminals.empty())return J::array();
        for(auto& c:s.circuits)if(c.fluid){
            int first=c.outletPump>=0?1:0;
            int start=root(pipes.at(c.path.at(first)));
            for(int i=first;i<int(c.path.size());++i)
                if(root(pipes.at(c.path[i]))!=start)throw Blocked("disconnected pipe",-1,c.key);
            if(first&&root(pipes.at(c.path[0]))==start)throw Blocked("outlet bypass",-1,c.key);
        }
        map<int,vector<int>> arrows;
        for(auto [a,b]:valves)arrows[root(a)].push_back(root(b));
        for(auto& t:terminals)t.node=root(t.node);
        vector<pair<const Fill*,int>> entries;
        for(auto& fill:s.fills)if(s.primingCount(fill.key)>1)
            entries.emplace_back(&fill,root(pipes.at(s.circuits.at(fill.circuit).path.front())));
        // Weak components are for reporting. Reachability uses only the
        // directed graph above, even when a component balances in aggregate.
        for(auto [a,b]:valves)parent[root(a)]=root(b);
        // Independent charges must not read the same stock. Trace from
        // each injection point through directed sockets, not vice versa.
        map<int,pair<int,set<int>>> primed;
        for(auto [fill,segment]:entries){
            int group=root(segment);
            if(primed.contains(group))throw Blocked("shared priming header",-1,fill->key);
            auto& [tank,reach]=primed[group];
            tank=fill->tank+int(s.machines.size())+1;
            vector<int> pending{segment};
            while(!pending.empty()){
                int at=pending.back();pending.pop_back();
                if(reach.insert(at).second&&arrows.contains(at))
                    for(int next:arrows.at(at))pending.push_back(next);
            }
        }
        struct Network {vector<Terminal> src,dst;int direct=0;};
        map<int,Network> networks;
        for(auto t:terminals){
            auto& net=networks[root(t.node)];
            if(t.rate>0)net.src.push_back(t);
            if(t.rate<0)net.dst.push_back(t);
        }
        for(auto [a,b]:joins)++networks[root(a)].direct;
        J report=J::array();
        for(auto& [id,net]:networks){
            auto& key=keys[id];
            auto& src=net.src;auto& dst=net.dst;
            double supply=0,demand=0;
            set<int> members;
            for(auto& t:src){supply+=t.rate;if(t.machine>=0)members.insert(t.machine+1);}
            for(auto& t:dst){demand-=t.rate;if(t.machine>=0)members.insert(t.machine+1);}
            if(abs(supply-demand)>eps)throw Blocked("unbalanced fluid component",-1,key);
            if(!supply&&!demand)continue;
            report.push_back({{"key",key},{"machines",members},{"supply",supply},{"demand",demand},{"direct",net.direct}});
            if(primed.contains(id)){
                auto& [tank,known]=primed.at(id);
                if(ranges::none_of(dst,[&](auto& t){return known.contains(t.node);}))
                    throw Blocked("isolated priming header",-1,key);
                report.back()["priming_tank"]=tank;
                primed.erase(id);
            }
            map<int,set<int>> reach;
            for(auto& t:src)if(!reach.contains(t.node)){
                auto& known=reach[t.node];vector<int> queue{t.node};
                for(size_t i=0;i<queue.size();++i){
                    int at=queue[i];
                    if(known.insert(at).second&&arrows.contains(at))
                        for(int next:arrows.at(at))queue.push_back(next);
                }
            }
            vector<map<int,double>> sent(src.size());
            for(int j=0;j<int(dst.size());++j){
                while(dst[j].rate< -eps){
                    vector<int> via(dst.size(),-1),back(src.size(),-1),queue{j};
                    int free=-1;via[j]=-2;
                    for(size_t k=0;k<queue.size()&&free<0;++k){
                        int d=queue[k];
                        for(int i=0;i<int(src.size());++i){
                            if(back[i]>=0||!reach.at(src[i].node).contains(dst[d].node))continue;
                            back[i]=d;
                            if(src[i].rate>1e-10){free=i;break;}
                            for(auto [to,rate]:sent[i])if(rate>1e-10&&via[to]==-1){
                                via[to]=i;queue.push_back(to);
                            }
                        }
                    }
                    if(free<0)throw Blocked("unreachable fluid demand",-1,key);
                    double q=min(-dst[j].rate,src[free].rate);
                    for(int d=back[free];d!=j;d=back[via[d]])q=min(q,sent[via[d]][d]);
                    src[free].rate-=q;dst[j].rate+=q;
                    for(int i=free;;){
                        int d=back[i];sent[i][d]+=q;
                        if(d==j)break;
                        i=via[d];sent[i][d]-=q;
                    }
                }
            }
            for(int i=0;i<int(src.size());++i)for(auto [j,q]:sent[i])if(q>1e-10)
                flows.push_back({key,src[i].machine,dst[j].machine,q});
        }
        if(!primed.empty())throw Blocked("unloaded priming header");
        return report;
    }
};
}
