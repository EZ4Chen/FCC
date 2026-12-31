#pragma once
#include "placement/services.hpp"

namespace physical::manifolds {

// A row is a set of compatible *contacts*, not a new machine partition.
// Moving to a different mouth must preserve the fluid box, flow direction,
// and circuit identity. All non-fluid geometry stays installed.
struct Port {
    int track,net,pipe,machine,slot;
};
struct Domain {
    const Problem& p;
    const FactoryState& s;
    vector<Port> ports;
    map<int,int> parity;
    set<int> pinned;
    set<int> nets;
    Domain(const Problem& problem,const FactoryState& state):p(problem),s(state){
        if(s.pipeStart<0)return;
        map<int,vector<Port>> pins;
        set<int> locked;
        for(int k=0;k<int(s.circuits.size());++k){
            auto& c=s.circuits[k];
            if(!c.fluid)continue;
            map<Point,int> taps;
            for(int i:c.path)if(i<s.pipeStart&&s.assets[i].name==p.hw.pipe)taps[s.assets[i].p]=i;
            for(int id:c.tracks){
                auto& t=s.tracks[id];
                for(auto& u:t.taps){
                    int i=u.machine;
                    if(i<0)continue;
                    if(!t.manifold.empty()||t.bypass!=Point{}||t.taps.size()!=1||!taps.contains(u.p)){
                        locked.insert(i);continue;
                    }
                    // The terminal may itself be a boundary junction. Freeze
                    // that contact, not the rest of its row or the network.
                    if(c.input&&u.p==c.inlet())pinned.insert(id);
                    auto& m=s.machines[i];auto& mod=p.module(i);
                    auto it=ranges::find_if(mod.sockets,[&](auto& v){
                        return v.pipe&&v.key==c.key&&(u.amount>0?v.emits:v.accepts)&&
                            m.origin+mod.face(v.slot,m.turn,m.mirrored)==u.p;
                    });
                    if(it==mod.sockets.end()){locked.insert(i);continue;}
                    pins[i].push_back({id,k,taps.at(u.p),i,it->slot});
                }
            }
        }
        map<tuple<int,int,int>,vector<pair<int,int>>> rows;
        for(auto& [i,v]:pins){
            auto& m=s.machines[i];auto& mod=p.module(i);
            if(locked.contains(i)||v.size()<2||v.size()!=mod.pins.size()||!mod.squareRow()||
               !ranges::all_of(mod.pins,[](auto& pin){return pin.fluid;})||
               mod.heatSocket||mod.ejection)continue;
            auto& socket=mod.socket(v.front().slot);
            int d=socket.towardMachine(mod.size,m.turn,m.mirrored);
            rows[{mod.first,d,laneAt(m.origin,(d+1)%4)}].emplace_back(laneAt(m.origin,d),i);
        }
        for(auto& [_,row]:rows)if(row.size()>1){
            ranges::sort(row);
            int n=0;
            for(auto [x,i]:row){
                parity[i]=n++%2;
                for(auto u:pins.at(i)){ports.push_back(u);nets.insert(u.net);}
            }
        }
    }
};

struct Strip {
    int net,normal;
    vector<Point> taps;
};
struct Tile { int net,face; }; // -1 exposes every side
using Tiles=map<Point,Tile>;
struct Forest {
    const Problem& p;
    FactoryState& s;
    Board b;
    map<Point,Tile> fixed;
    map<pair<Point,int>,string> sockets;
    map<int,int> displaced;
    vector<int> released;
    int start;
    J decision;

    Forest(const Problem& p,FactoryState& s,const Domain& domain,int mode):
        p(p),s(s),b(p,s),start(int(s.assets.size())){
        decision["mode"]=mode;
        b.machines(p,s);b.protectGaps(p,s);
        // Only release generated branches of the competing circuits.
        // Inlets, seed tanks, taps, independent networks and all other
        // infrastructure retain their locations and IDs.
        for(int k:domain.nets){
            auto& path=s.circuits[k].path;
            erase_if(path,[&](int id){
                if(id<s.pipeStart)return false;
                released.push_back(id);return true;
            });
        }
        ranges::sort(released);
        set<int> fixedPose;
        for(auto u:domain.ports)if(domain.pinned.contains(u.track))fixedPose.insert(u.machine);
        for(auto [i,side]:domain.parity)if((mode/2==side+1)&&!fixedPose.contains(i)&&Arrangement::canReflect(p.module(i)))
            s.machines[i].mirrored=!s.machines[i].mirrored;
        map<tuple<int,int,int>,Strip> groups;
        for(auto u:domain.ports){
            auto& m=s.machines[u.machine];auto& mod=p.module(u.machine);
            auto& t=s.tracks[u.track].taps.front();
            auto& old=mod.socket(u.slot);
            int d=(old.towardMachine(mod.size,m.turn,m.mirrored)+2)%4;
            auto face=[&](const Socket& a){return m.origin+mod.face(a.slot,m.turn,m.mirrored);};
            // Try pointing equivalent sockets towards the row interior.
            // The original assignment competes separately.
            auto* chosen=&old;
            if(mode>=2&&!domain.pinned.contains(u.track))for(auto& a:mod.sockets){
                if(!a.pipe||a.box!=old.box||a.key!=old.key||a.emits!=old.emits||a.accepts!=old.accepts||
                   a.towardMachine(mod.size,m.turn,m.mirrored)!=(d+2)%4)continue;
                int sign=domain.parity.at(u.machine)?-1:1;
                if(sign*laneAt(face(a),d)>sign*laneAt(face(*chosen),d))chosen=&a;
            }
            Point q=face(*chosen);
            if(chosen->slot!=u.slot)s.boundMouths[{u.machine,u.slot}]=chosen->slot;
            s.assets[u.pipe].p=t.p=q;
            auto& g=groups[{u.net,d,laneAt(q,(d+1)%4)}];
            g.net=u.net;g.normal=d;g.taps.push_back(q);
            decision["contacts"].push_back({u.track,u.machine,m.mirrored,chosen->slot});
        }
        for(int i=0;i<int(s.machines.size());++i){
            auto& m=s.machines[i];auto& mod=p.module(i);
            for(auto& v:mod.sockets)if(v.pipe)
                sockets[{m.origin+mod.face(v.slot,m.turn,m.mirrored),
                         v.towardMachine(mod.size,m.turn,m.mirrored)}]=v.key;
        }
        for(int i=0;i<start;++i){
            if(binary_search(released.begin(),released.end(),i))continue;
            auto& a=s.assets[i];
            int n=p.hw.side(a.name);
            for(int y=0;y<n;++y)for(int x=0;x<n;++x)b.claim(a.p+Point{x,y},i);
            if(a.branchSide)b.claim(a.other(),i);
            if(p.hw.twoTiles(a.name))b.claim(secondCell(a.p,a.dir),i);
        }
        for(int k=0;k<int(s.circuits.size());++k)if(s.circuits[k].fluid)
            for(int i:s.circuits[k].path){
                auto& a=s.assets[i];
                fixed[a.p]={k,a.name==p.hw.pipe?-1:a.dir};
            }
        // Spatial order, independent of material names. Ask which circuits
        // lost a strip in the first allocation. A second bid releases all
        // of those branches together, giving displaced contacts priority.
        vector<Strip> rows;
        for(auto& [_,g]:groups)if(g.taps.size()>1){
            ranges::sort(g.taps);
            rows.push_back(move(g));
        }
        ranges::sort(rows,[](auto& a,auto& b){return a.taps<b.taps;});
        if(mode%2){
            auto original=fixed;
            auto wall=b.wall;
            map<int,size_t> lengths;
            for(int k:domain.nets)lengths[k]=s.circuits[k].path.size();
            strips(rows,int(domain.nets.size()));
            fixed=move(original);b.wall=move(wall);
            for(int id=start;id<int(s.assets.size());++id)b.surface[b.index(s.assets[id].p)]=-1;
            s.assets.resize(start);
            for(auto [k,n]:lengths)s.circuits[k].path.resize(n);
            decision.erase("strips");
            ranges::reverse(rows);
            for(int k:domain.nets)displaced.try_emplace(k,0);
            ranges::stable_sort(rows,greater<>{},[&](auto& g){return displaced.at(g.net);});
        }
        vector<int> order;
        set<int> seen;
        for(auto& row:rows)if(seen.insert(row.net).second)order.push_back(row.net);
        if(order.empty())throw Blocked("no common fluid row");
        for(auto u:domain.ports)if(seen.insert(u.net).second)order.push_back(u.net);
        connect(rows,order);
    }

    // A strip proposal owns only NEW cells. Closed faces do not block a
    // neighbour. The complete buried pairing is checked again by pipes().
    bool put(Tiles& patch,Point q,int net,int face)const{
        if(auto it=fixed.find(q);it!=fixed.end())
            return face<0&&it->second.face<0&&it->second.net==net;
        if(!b.freeSquare(q,1,s.width,s.height))return false;
        auto [it,fresh]=patch.emplace(q,Tile{net,face});
        if(!fresh)return face<0&&it->second.face<0&&it->second.net==net;
        for(int d=0;d<4;++d)if(face<0||face==d){
            auto socket=sockets.find({q,d});
            if(socket!=sockets.end()&&socket->second!=s.circuits[net].key)return false;
            auto other=fixed.find(q+delta[d]);
            if(other!=fixed.end()&&other->second.net!=net&&
               (other->second.face<0||other->second.face==(d+2)%4))return false;
        }
        return true;
    }
    bool segment(Tiles& patch,Point a,Point z,int net,bool tunnel)const{
        int n=distance(a,z),d=a.y==z.y?1:2;
        if(a+delta[d]*n!=z)return false;
        if(tunnel)return n>=4&&n-2<=p.hw.pipeReach&&
            put(patch,a+delta[d],net,(d+2)%4)&&put(patch,z-delta[d],net,d);
        for(int k=1;k<n;++k)if(!put(patch,a+delta[d]*k,net,-1))return false;
        return true;
    }
    long long cost(const Tiles& patch)const{
        long long total=0;
        for(auto [q,t]:patch){
            // Construction plus a unit of surface occupancy. Account for
            // lateral contact exclusions only on open, still-free cells.
            total+=p.hw.prices.at(t.face<0?p.hw.pipe:p.hw.buried)+1;
            for(int d=0;d<4;++d)if(t.face<0||t.face==d){
                Point r=q+delta[d];
                if(!patch.contains(r)&&b.freeSquare(r,1,s.width,s.height))++total;
            }
        }
        return total;
    }
    void commit(const Tiles& patch){
        for(auto [q,t]:patch){
            int i=s.add(q,t.face<0?p.hw.pipe:p.hw.buried,max(0,t.face),0,s.circuits[t.net].key);
            s.circuits[t.net].path.push_back(i);
            b.claim(q,i);fixed[q]=t;
        }
    }
    using Roots=map<tuple<int,int,int>,vector<Point>>;
    Roots strips(const vector<Strip>& rows,int depth){
        // A bounded best response over offsets and span types. Release the
        // whole competing set on each order change, never reject its parent.
        Roots roots;
        for(auto& row:rows){
            int d=row.normal;
            auto& taps=row.taps;
            long long best=LLONG_MAX;
            Tiles winner;
            int offset=-1;
            for(int k=0;k<depth;++k){
                Point shift=delta[d]*k;
                Tiles patch;
                bool valid=true;
                for(auto q:taps)if(!put(patch,q+shift,row.net,-1)){valid=false;break;}
                if(!valid)break;
                for(auto q:taps)for(int j=1;j<k;++j)
                    if(!put(patch,q+delta[d]*j,row.net,-1))valid=false;
                if(!valid)break;
                for(int i=1;i<int(taps.size());++i){
                    auto a=taps[i-1]+shift,z=taps[i]+shift;
                    if(distance(a,z)>p.hw.pipeReach+2){valid=false;break;}
                    Tiles surface,buried;
                    bool plain=segment(surface,a,z,row.net,false);
                    bool jump=segment(buried,a,z,row.net,true);
                    if(!plain&&!jump){valid=false;break;}
                    auto& leg=jump&&(!plain||cost(buried)<cost(surface))?buried:surface;
                    patch.merge(leg);
                }
                if(valid&&cost(patch)<best){
                    best=cost(patch);winner=move(patch);offset=k;
                }
            }
            displaced[row.net]+=offset<0?depth:offset;
            if(offset<0)continue;
            commit(winner);
            auto lo=taps.front()+delta[d]*offset,hi=taps.back()+delta[d]*offset;
            decision["strips"].push_back({row.net,d,offset,lo.x,lo.y,hi.x,hi.y});
            // A single transverse trunk can serve repeated strips. Compare
            // common exposed junctions, without treating a mouth as a tee.
            for(Point q=lo;;q=q+delta[d%2?2:1]){
                auto it=fixed.find(q);
                if(it!=fixed.end()&&it->second.net==row.net&&it->second.face<0)
                    roots[{row.net,d,laneAt(q,d)}].push_back(q);
                if(q==hi)break;
            }
        }
        return roots;
    }
    void connect(const vector<Strip>& rows,const vector<int>& order){
        auto roots=strips(rows,int(order.size()));
        if(!decision.contains("strips"))throw Blocked("no manifold strips");
        set<pair<int,int>> served;
        for(auto& [key,sites]:roots){
            auto [net,d,x]=key;
            if(sites.size()<2||served.contains({net,d}))continue;
            ranges::sort(sites);
            Tiles trunk;
            bool possible=true;
            for(int i=1;i<int(sites.size());++i){
                auto a=sites[i-1],z=sites[i];
                if(distance(a,z)>p.hw.pipeReach+2){possible=false;break;}
                Tiles plain,under;
                bool u=segment(under,a,z,net,true),v=segment(plain,a,z,net,false);
                if(!u&&!v){possible=false;break;}
                trunk.merge(u&&(!v||cost(under)<cost(plain))?under:plain);
            }
            if(possible&&!trunk.empty()){
                commit(trunk);served.insert({net,d});
                decision["trunks"].push_back({net,d,x});
            }
        }
        s.directionalPipes=true;
        pipes(p,s,b,nullptr,&order);
        decision["order"]=order;
        vector<Shipment> flows;
        FluidGraph(p,s).audit(s,flows);
    }
    // Never move an arm, material reference or wire-bearing relay. Reuse
    // retired pipe slots, then close holes only with unpinned tail poles.
    void compact(Trial& trial){
        map<int,int> moved;
        int tail=int(s.assets.size());
        for(int slot:released){
            --tail;
            if(tail<start){
                if(!p.hw.pole(s.assets[tail].name))throw Blocked("fixed asset suffix");
                int uid=int(s.machines.size())+tail+1;
                for(auto& w:s.signals)if(w[0]==uid||w[1]==uid)throw Blocked("wired pipe slot");
                for(auto& w:s.meterWires)if(w[0]==tail||w[2]==tail)throw Blocked("metered pipe slot");
            }
            if(slot>=tail)throw Blocked("overlapping pipe slots");
            s.assets[slot]=move(s.assets[tail]);moved[tail]=slot;
        }
        s.assets.resize(tail);
        for(auto& c:s.circuits)if(c.fluid)for(auto& id:c.path)
            if(auto it=moved.find(id);it!=moved.end())id=it->second;
        for(auto& w:trial.wires)for(int& id:w)
            if(auto it=moved.find(id);it!=moved.end())id=it->second;
        trial.value=score(p,s);
    }
};

inline void replay(const Problem& p,Trial& t,const J& edit){
    int mode=edit.at("mode");
    require(mode>=0&&mode<6,"unknown pipe negotiation");
    Domain domain(p,t.s);
    Forest f(p,t.s,domain,mode);
    f.compact(t);
    require(f.decision==edit,"inconsistent pipe forest");
}

template<class Offer>
void negotiate(const Problem& p,const Trial& parent,Offer offer){
    Domain domain(p,parent.s);
    if(domain.nets.empty())return;
    bool reflect=ranges::any_of(domain.parity,[&](auto& pair){return Arrangement::canReflect(p.module(pair.first));});
    for(int mode=0;mode<(reflect?6:4);++mode){
        try{
            Trial child=parent;
            Forest f(p,child.s,domain,mode);
            f.compact(child);
            offer(child,f.decision);
        }catch(const Blocked&){ /* No exclusion outside this proposed forest. */ }
    }
}
} // namespace physical::manifolds

