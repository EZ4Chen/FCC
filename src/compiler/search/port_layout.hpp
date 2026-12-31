#pragma once
#include "search/arrangement.hpp"

namespace physical::port_layout {

// Search orders backwards from the delivery edge. Dominance by total rate
// alone is unsound: keep both directed lane loads and the last contact.
// This bounded list generates proposals only; it certifies no exclusions.
struct Run {
    vector<pair<int,bool>> order;
    Point entry{};
    double left=0,right=0;
    int wire=0;
};
inline optional<Run> collect(const Problem& p,const FactoryState& s,const string& key,vector<int> ids){
    // Do not build a cubic beam for large station lists. Its current
    // traversal and its reverse are still legal proposals.
    if(ids.size()>exactStops){
        Run run;
        for(auto it=ids.rbegin();it!=ids.rend();++it){
            auto& t=s.tracks.at(*it);
            double q[2]{};
            for(auto& u:t.taps)addDeposit(q,p.hw,s,u,t.dir);
            run.left+=q[0];run.right+=q[1];
            run.wire+=run.order.empty()?edgeDistance(t.end(),(p.outDir(key)+2)%4,s.width,s.height):distance(t.end(),run.entry);
            run.entry=t.taps.front().p;
            run.order.emplace_back(*it,false);
        }
        if(max(run.left,run.right)>p.hw.lane(key)+eps)return {};
        return run;
    }
    struct End {int id;Point first,last;double a,b;bool reverse;};
    vector<End> ends;
    for(int id:ids){
        auto& t=s.tracks[id];
        for(int r=0;r<2;++r){
            double q[2]{};
            for(auto& u:t.taps)addDeposit(q,p.hw,s,u,(t.dir+2*r)%4);
            auto a=t.taps.front().p,b=t.taps.back().p;
            if(r)swap(a,b);
            ends.push_back({id,a,b,q[0],q[1],bool(r)});
        }
    }
    vector<Run> beam(1);
    auto price=[&](const Run& a){return tuple{p.hw.tier(key,max(a.left,a.right)),a.wire,abs(a.left-a.right)};};
    for(size_t i=0;i<ids.size();++i){
        vector<Run> next;
        for(auto& state:beam)for(auto& e:ends){
            if(ranges::any_of(state.order,[&](auto& visit){return visit.first==e.id;}))continue;
            if(max(state.left+e.a,state.right+e.b)>p.hw.lane(key)+eps)continue;
            int length=i?distance(state.entry,e.last):edgeDistance(e.last,(p.outDir(key)+2)%4,s.width,s.height);
            Run child=state;
            child.entry=e.first;child.left+=e.a;child.right+=e.b;child.wire+=length;
            child.order.emplace_back(e.id,e.reverse);
            next.push_back(move(child));
        }
        if(next.empty())return {};
        ranges::stable_sort(next,{},price);
        if(next.size()>2*exactStops)next.resize(2*exactStops);
        beam=move(next);
    }
    return move(beam.front());
}

// Ownership of a source circuit does not imply ownership of a delivery
// port. Pool compatible runs, retaining their original partition for replay.
inline bool outputs(const Mapping& m,const FactoryState& s,Arrangement& d){
    if(d.chains.size()!=s.circuits.size())return false;
    map<string,vector<int>> groups;
    for(int i=0;i<int(s.circuits.size());++i){
        auto& c=s.circuits[i];
        if(c.branches.empty()&&Arrangement::collectable(m.p,s,c))groups[c.key].push_back(i);
    }
    set<int> flip,removed;
    for(auto& [key,indices]:groups){
        // Direction and contact distances can change the best grouping.
        // Nearby runs compete first. No cut is mandatory on the parent.
        vector<vector<int>> bundles;
        for(int i:indices){
            auto& c=s.circuits[i];
            int best=-1,cost=INT_MAX;
            for(int j=0;j<int(bundles.size());++j){
                double q=c.output;
                for(int k:bundles[j])q+=s.circuits[k].output;
                if(q>2*m.p.hw.lane(key)+eps)continue;
                auto& t=s.tracks[s.circuits[bundles[j].back()].tracks.back()];
                auto& u=s.tracks[c.tracks.front()];
                int gap=min(distance(t.end(),u.start()),distance(t.end(),u.end()));
                if(gap<cost){best=j;cost=gap;}
            }
            if(best<0)bundles.push_back({i});else bundles[best].push_back(i);
        }
        for(auto& bundle:bundles){
            vector<int> ids;
            for(int i:bundle)for(int id:s.circuits[i].tracks)ids.push_back(id);
            if(ids.size()<2)continue;
            auto run=collect(m.p,s,key,ids);
            if(!run)continue;
            auto& order=d.chains[bundle.front()];
            order.clear();
            for(auto [id,reverse]:run->order){
                order.push_back(id);
                if(reverse)flip.insert(id);
            }
            ranges::reverse(order);
            d.collectors.push_back(move(ids));
            removed.insert(bundle.begin()+1,bundle.end());
        }
    }
    if(d.collectors.empty())return false;
    d.orient(m,[&](int id,set<int>& reversed,int j){
        if(flip.contains(id)&&!reversed.erase(j))reversed.insert(j);
    });
    for(auto it=removed.rbegin();it!=removed.rend();++it)d.chains.erase(d.chains.begin()+*it);
    return true;
}

// Keep the two runs independent until a physical T. Perpendicular
// arrivals compress each entire run to ONE lane. They must be priced at
// the maximum of the two full flows even if each run used both lanes.
inline bool join(const Mapping& m,const FactoryState& s,Arrangement& d){
    if(d.chains.size()!=s.circuits.size())return false;
    auto& p=m.p;
    map<string,vector<int>> groups;
    for(int i=0;i<int(s.circuits.size());++i)groups[s.circuits[i].key].push_back(i);
    for(auto& [key,indices]:groups){
        if(!ranges::all_of(indices,[&](int i){
            auto& c=s.circuits[i];
            return c.branches.empty()&&Arrangement::collectable(p,s,c);
        }))continue;
        vector<int> ids;
        for(int i:indices)for(int t:s.circuits[i].tracks)ids.push_back(t);
        if(ids.size()<2||p.outgoing(key)>2*p.hw.lane(key)+eps||d.external.contains(key))continue;
        // Ordered cuts and interleaving are proposals, not a feasibility test.
        int dir=p.outDir(key);
        ranges::sort(ids,{},[&](int i){
            return pair{edgeDistance(s.tracks[i].taps.front().p,(dir+2)%4,s.width,s.height),i};
        });
        auto canonical=ids;
        ranges::sort(canonical);
        SupplyGroups best;
        set<int> flips;
        auto minCost=tuple{INT_MAX,INT_MAX,INT_MAX};
        for(bool alternate:{false,true}){
            SupplyGroups split(2);
            double q[2]{};
            for(size_t i=0;i<ids.size();++i){
                int side=alternate?int(i%2):int(i>=ids.size()/2);
                split[side].push_back(ids[i]);q[side]+=s.tracks[ids[i]].rate();
            }
            if(!coupledGroups(p,s,key,canonical,split,false))continue;
            auto a=collect(p,s,key,split[0]),b=collect(p,s,key,split[1]);
            if(!a||!b)continue;
            auto end=[&](Run& r){
                auto [t,reverse]=r.order.front();
                auto& taps=s.tracks[t].taps;
                return laneAt((reverse?taps.front():taps.back()).p,dir);
            };
            // Reversing a whole run preserves the peak (the two lanes
            // exchange sides) but moves its delivery end. Price the two
            // terminals together before assigning the lanes at the T.
            auto reverseRun=[&](Run r){
                auto [id,back]=r.order.front();
                auto& taps=s.tracks[id].taps;
                auto exit=(back?taps.front():taps.back()).p;
                r.wire+=edgeDistance(r.entry,(dir+2)%4,s.width,s.height)-
                        edgeDistance(exit,(dir+2)%4,s.width,s.height);
                r.entry=exit;
                ranges::reverse(r.order);
                for(auto& visit:r.order)visit.second=!visit.second;
                return r;
            };
            auto ar=reverseRun(*a),br=reverseRun(*b);
            auto length=[&](Run& x,Run& y){return x.wire+y.wire+abs(end(x)-end(y));};
            if(length(ar,br)<length(*a,*b)){swap(*a,ar);swap(*b,br);}
            if(length(ar,*b)<length(*a,*b))swap(*a,ar);
            if(length(*a,br)<length(*a,*b))swap(*b,br);
            int pitch=end(*b)-end(*a);
            auto cost=tuple{p.hw.tier(key,max(q[0],q[1])),a->wire+b->wire+abs(pitch),
                            p.hw.tier(key,max({a->left,a->right,b->left,b->right}))};
            if(cost>=minCost)continue;
            minCost=cost;
            if(pitch*((dir==1||dir==2)?1:-1)<0)swap(a,b);
            best.clear();flips.clear();
            for(auto* run:{&*a,&*b}){
                auto& path=best.emplace_back();
                for(auto [id,reverse]:run->order){
                    path.push_back(id);
                    if(reverse)flips.insert(id);
                }
                ranges::reverse(path);
            }
        }
        if(best.empty())continue;
        for(auto it=indices.rbegin();it!=indices.rend();++it)d.chains.erase(d.chains.begin()+*it);
        d.chains.insert(d.chains.begin()+indices.front(),best.begin(),best.end());
        d.internal[key]=best;
        d.outletPairs.emplace_back(best[0].front(),best[1].front());
        d.orient(m,[&](int id,set<int>& reversed,int j){
            if(flips.contains(id)&&!reversed.erase(j))reversed.insert(j);
        });
        return true;
    }
    return false;
}

// A service row is a relation between contacts, not a rigid bank. Keep
// machine centres fixed here so changes cannot alter beacon footprints.
// Compare each of the two row axes with the independent parent.
struct Mouth {int track;Point q,normal;};
struct Face {
    int turn;
    bool mirror;
    vector<Mouth> ports;
    int cost=0,prior=-1;
};
struct Cell {
    int bank,machine;
    Point center;
    vector<Face> faces;
};
inline bool facing(const Mouth& a,const Mouth& b){
    return a.normal+b.normal==Point{}&&a.q+a.normal*distance(a.q,b.q)==b.q&&a.q!=b.q;
}
inline int link(const Face& a,const Face& b){
    int cost=0;
    for(size_t i=0;i<a.ports.size();++i){
        auto& x=a.ports[i];auto& y=b.ports[i];
        int span=distance(x.q,y.q);
        cost+=span;
        if(facing(x,y))cost-=span;
        for(size_t j=0;j<b.ports.size();++j)if(i!=j&&facing(x,b.ports[j]))cost+=span;
    }
    return cost;
}

// Release unused service margins between neighbours sharing a direction.
// Pitch is machined width plus one strip per distinct wet material facing
// the seam, or a service aisle when neither side has ports. This is a
// proposal only. Pipes, the power grid and all contacts are rebound.
inline bool pack(const Mapping& m,Arrangement& d,vector<Cell>& cells){
    if(cells.size()<2)return false;
    set<int> xs,ys;
    for(auto& cell:cells){
        auto& b=m.banks[cell.bank];
        if(!b.assets.empty()||!b.charges.empty()||!b.serviceStrip.empty())return false;
        xs.insert(cell.center.x);ys.insert(cell.center.y);
    }
    auto& ref=m.banks[cells.front().bank];
    auto& mod=m.p.module(cells.front().machine);
    // Do not move a row through an unrelated bank that lies between
    // these cells. The general pose search retains both sides of that bank.
    set<int> group;
    for(auto& c:cells)group.insert(c.bank);
    for(int i=0;i<int(m.banks.size());++i)if(!group.contains(i)){
        auto& pose=d.floor.poses.at(i);
        auto end=pose.pos+m.banks[i].box(pose.turn);
        int r=mod.size/2;
        if(pose.pos.x<=*xs.rbegin()+r&&end.x>*xs.begin()-r&&
           pose.pos.y<=*ys.rbegin()+r&&end.y>*ys.begin()-r)return false;
    }
    // The old bounding box is just a price window, not a rigid constraint
    // on other candidates. Keep the rectangle inside it on this move.
    int w=*xs.rbegin()-*xs.begin(),h=*ys.rbegin()-*ys.begin();
    int best=INT_MAX,mode=-1,columns=0,dx=0,dy=0;
    for(int k=0;k<int(cells.front().faces.size());++k){
        set<string> strips[2];
        auto& face=cells.front().faces[k];
        for(size_t j=0;j<face.ports.size();++j)
            strips[face.ports[j].normal.y!=0].insert(ref.tracks[j].key);
        int x=mod.size+max(1,int(strips[0].size()));
        int y=mod.size+max(1,int(strips[1].size()));
        int access=0;
        for(auto& c:cells)access+=c.faces.at(k).cost;
        for(int n=1;n<=int(cells.size())&&(n-1)*x<=w;++n){
            int spanX=(n-1)*x,spanY=(int(cells.size())-1)/n*y;
            if(spanY>h)continue;
            int cost=access+spanX+spanY;
            if(cost<best){best=cost;mode=k;columns=n;dx=x;dy=y;}
        }
    }
    if(mode<0)return false;
    Point first{*xs.begin()+(w-(columns-1)*dx)/2,*ys.begin()+(h-(int(cells.size())-1)/columns*dy)/2};
    ranges::sort(cells,{},[](auto& cell){return pair{cell.center.y,cell.center.x};});
    bool changed=false;
    for(int i=0;i<int(cells.size());++i){
        auto& c=cells[i];
        auto& f=c.faces.at(mode);
        auto& v=d.floor.poses[c.bank];
        Point offset=first+Point{i%columns*dx,i/columns*dy}-c.center;
        changed|=offset!=Point{}||v.turn!=f.turn||f.mirror;
        v.pos=v.pos+offset;
        v.turn=f.turn;
        if(f.mirror)d.mirrors.insert(c.machine);
    }
    if(changed)d.directionalPipes=true;
    return changed;
}
inline bool fluids(const Mapping& m,const FactoryState& s,Arrangement& d,int axis){
    map<pair<string,int>,vector<Cell>> rows;
    vector<int> circuit(s.tracks.size(),-1);
    for(int i=0;i<int(s.circuits.size());++i)if(s.circuits[i].fluid)
        for(int t:s.circuits[i].tracks)circuit[t]=i;
    for(int i=0,start=0;i<int(m.banks.size());++i){
        auto& b=m.banks[i];int index=start;start+=int(b.tracks.size());
        if(b.devices.size()!=1||b.size.x!=b.size.y||b.tracks.size()<2||!b.direct.empty())continue;
        auto [id,device]=b.devices.front();
        auto& mod=m.p.module(id);
        if(!mod.squareRow()||device.origin*2+mod.dimensions!=b.size||mod.heatSocket||mod.ejection||
           !ranges::all_of(b.tracks,[&](auto& t){
               return t.dir<0&&t.taps.size()==1&&t.taps[0].machine==id&&t.manifold.empty()&&t.bypass==Point{};
           }))continue;
        auto& pose=d.floor.poses.at(i);
        auto origin=pose.pos+device.origin;
        Cell cell{i,id,origin+Point{mod.size/2,mod.size/2},{}};
        int modes=Arrangement::canReflect(mod)?8:4;
        for(int mode=0;mode<modes;++mode){
            int turn=(device.turn+mode)%4;
            Face f{mode%4,mode>=4,{}};
            for(int k=0;k<int(b.tracks.size());++k){
                auto& t=b.tracks[k];
                auto sock=ranges::find_if(mod.sockets,[&](auto& port){
                    return port.key==t.key&&device.origin+mod.face(port.slot,device.turn)==t.taps[0].p;
                });
                int net=circuit.at(index+k);
                if(sock==mod.sockets.end()||net<0)return false;
                auto q=origin+mod.face(sock->slot,turn,f.mirror);
                auto n=delta[(sock->towardMachine(mod.size,turn,f.mirror)+2)%4];
                f.ports.push_back({index+k,q,n});
                auto& c=s.circuits[net];
                int distanceToNet=c.input||c.output?distance(q,c.boundary):INT_MAX;
                for(int track:c.tracks)for(auto& u:s.tracks[track].taps)
                    if(u.machine>=0&&m.p.module(u.machine).key!=mod.key)
                        distanceToNet=min(distanceToNet,distance(q,u.p));
                if(distanceToNet<INT_MAX)f.cost+=distanceToNet;
            }
            cell.faces.push_back(move(f));
        }
        rows[{mod.key,axis==2?0:axis?cell.center.x:cell.center.y}].push_back(move(cell));
    }
    bool changed=false;
    for(auto& [_,cells]:rows){
        if(axis==2){changed|=pack(m,d,cells);continue;}
        ranges::sort(cells,{},[&](auto& v){return axis?v.center.y:v.center.x;});
        // Conditional on a chain of neighbours this is exact min-sum
        // elimination over rotations and reflections, O(n * modes^2).
        for(size_t i=1;i<cells.size();++i){
            auto& prev=cells[i-1].faces;
            for(auto& f:cells[i].faces){
                int best=INT_MAX;
                for(int j=0;j<int(prev.size());++j){
                    if(f.ports.size()!=prev[j].ports.size())return false;
                    int value=prev[j].cost+link(prev[j],f);
                    if(value<best){best=value;f.prior=j;}
                }
                f.cost+=best;
            }
        }
        auto& last=cells.back().faces;
        int k=int(ranges::min_element(last,{},&Face::cost)-last.begin());
        const Face* next=nullptr;
        for(auto it=cells.rbegin();it!=cells.rend();++it){
            auto& f=it->faces.at(k);
            auto& pose=d.floor.poses[it->bank];
            changed|=pose.turn!=f.turn||f.mirror;
            pose.turn=f.turn;
            if(f.mirror)d.mirrors.insert(it->machine);
            if(next)for(size_t i=0;i<f.ports.size();++i){
                auto& a=f.ports[i];auto& b=next->ports[i];
                if(circuit[a.track]==circuit[b.track]&&facing(a,b)&&
                   distance(a.q,b.q)>1&&distance(a.q,b.q)<=m.banks[it->bank].size.x)
                    d.headers.emplace_back(a.track,b.track);
            }
            k=f.prior;next=&f;
        }
    }
    return changed||!d.headers.empty();
}

inline vector<Arrangement> propose(const Mapping& m,const Arrangement& parent,const FactoryState& s){
    vector<Arrangement> result;
    auto offer=[&](Arrangement v){
        v.routeLeg.reset();v.routeBox.reset();
        if(!ranges::any_of(result,[&](auto& a){return a.sameBinding(v);}))result.push_back(move(v));
    };
    Arrangement out=parent;
    bool pooled=outputs(m,s,out);
    if(pooled)offer(out);
    Arrangement pair=parent;
    bool paired=join(m,s,pair);
    if(paired)offer(pair);
    for(int axis:{0,1,2}){
        auto v=parent;
        if(!fluids(m,s,v,axis))continue;
        offer(v);
        auto combine=[&](Arrangement both){
            both.mirrors=v.mirrors;both.headers=v.headers;both.directionalPipes=v.directionalPipes;
            for(size_t i=0;i<v.floor.poses.size();++i){
                both.floor.poses[i].pos=v.floor.poses[i].pos;
                both.floor.poses[i].turn=v.floor.poses[i].turn;
            }
            offer(move(both));
        };
        if(pooled)combine(out);
        if(paired)combine(pair);
    }
    return result;
}
}
