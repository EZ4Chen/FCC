#pragma once
#include "search/arrangement.hpp"
#include "search/port_moves.hpp"
#include "search/combinations.hpp"
#include "search/displacements.hpp"
#include "assessment/wires.hpp"
#include <memory>

namespace physical {
inline vector<Point> installedPorts(const FactoryState& s){
    vector<Point> ports;
    for(auto& c:s.circuits){
        auto mark=[&](Point q){
            if(c.input)ports.insert(ports.end(),{q,q+delta[c.inward],q+delta[c.inward]*c.span,q+delta[c.inward]*(c.span+1)});
            if(c.output)ports.insert(ports.end(),{q,q-delta[c.inward]});
        };
        mark(c.boundary);
        for(auto q:c.parallel)mark(q);
        if(c.through)ports.insert(ports.end(),{s.outlet(c),s.outlet(c)-delta[c.inward]});
    }
    return ports;
}
// A bank's box includes routing margins. Only installed footprints and
// pickup/drop cells move rigidly. Power, approaches and paths are rebuilt.
struct BankCells {
    vector<vector<Point>> cells;
    vector<int> owners;
    BankCells(const Mapping& m,const Floorplan& f):cells(m.banks.size()),owners(f.area(),-1){
        for(int i=0;i<int(m.banks.size());++i){
            auto& b=m.banks[i];
            auto add=[&](Point q,Point extent){
                for(int y=0;y<extent.y;++y)for(int x=0;x<extent.x;++x)
                    cells[i].push_back(q+Point{x,y});
            };
            for(auto& [id,v]:b.devices)add(v.origin,m.p.module(id).extent(v.turn));
            for(auto& v:b.assets){
                // Coverage is resolved after placing all banks. A tower
                // which may be removed is not a mandatory occupancy.
                if(m.p.optimizeBeacons&&v.beacon>=0)continue;
                add(v.p,Point{1,1}*m.p.hw.side(v.name));
                if(m.p.hw.twoTiles(v.name))cells[i].push_back(secondCell(v.p,v.dir));
            }
            for(auto& t:b.tracks)for(auto& v:t.taps)add(v.p,{1,1});
            for(auto local:cells[i]){
                auto q=b.position(f.poses[i],local);
                owners.at(q.y*f.width+q.x)=i;
            }
        }
    }
    // Vacate every moving owner's old footprint before claiming any new
    // footprint. A collision with an old pose is not a conflict between
    // two new poses. Static owners and the board boundary remain hard.
    bool compatible(const Mapping& m,const Floorplan& f,const map<int,Pose>& targets)const{
        map<int,int> occupied;
        for(auto& [i,v]:targets){
            auto end=v.pos+m.banks[i].box(v.turn);
            if(v.pos.x<0||v.pos.y<0||end.x>f.width||end.y>f.height)return false;
            for(auto p:cells[i]){
                auto q=m.banks[i].position(v,p);
                if(q.x<0||q.y<0||q.x>=f.width||q.y>=f.height)return false;
                int index=q.y*f.width+q.x,old=owners[index];
                if(old>=0&&!targets.contains(old))return false;
                auto [it,fresh]=occupied.try_emplace(index,i);
                if(!fresh&&it->second!=i)return false;
            }
        }
        return true;
    }
    // For a translation all members keep their relative geometry. Add every
    // touched rigid owner, including branching contact chains. A rotation
    // of one member cannot be propagated as a translation.
    bool expand(const Mapping& m,const Floorplan& f,set<int>& region,Point step,
                int turn=-1,bool* displaces=nullptr,const vector<bool>& ports={})const{
        return Dependencies::close(region,[&](int i,auto include){
            auto pose=f.poses[i];
            pose.pos=pose.pos+step;
            if(turn>=0)pose.turn=turn;
            auto edge=pose.pos+m.banks[i].box(pose.turn);
            if(pose.pos.x<0||pose.pos.y<0||edge.x>f.width||edge.y>f.height)return false;
            for(auto local:cells[i]){
                auto q=m.banks[i].position(pose,local);
                if(q.x<0||q.y<0||q.x>=f.width||q.y>=f.height)return false;
                int index=q.y*f.width+q.x,j=owners[index];
                if(j==i)continue;
                if(displaces&&ports.at(index))*displaces=true;
                if(j<0)continue;
                if(turn>=0||j>=int(cells.size()))return false;
                include(j);
            }
            return true;
        });
    }
};

// Resolve a concrete conflict back to its decisions. A track and an
// adjacent machine need not own the same material. The implicated groups
// order repairs; membership in this set is never an exclusion certificate.
struct TileScope {
    set<int> banks,tracks;
    bool external=false;
    TileScope(const FactoryState& s,const TileConflict& hit){
        auto add=[&](int i){if(i>=0)banks.insert(i);};
        auto track=[&](int id){tracks.insert(id);add(s.tracks.at(id).group);};
        for(auto r:{hit.held,hit.requested})switch(r.kind){
            case Reservation::Machine:add(s.machines.at(r.id).bank);break;
            case Reservation::Device:add(s.assets.at(r.id).bank);break;
            case Reservation::Track:track(r.id);break;
            case Reservation::Collection:{
                auto& link=s.collection.links.at(r.id);
                add(s.assets.at(link.from).bank);add(s.assets.at(link.to).bank);
                break;
            }
            case Reservation::Inlet:case Reservation::Outlet:case Reservation::Approach:
                for(int id:s.circuits.at(r.id).tracks)track(id);
                external=true;
                break;
            default:external=true;break;
        }
        for(int id=0;id<int(s.tracks.size());++id)
            if(banks.contains(s.tracks[id].group))tracks.insert(id);
    }
};

// The same pole may relay unrelated colours. Keep these factor scopes
// separate and refer to the machine behind a gate even off its bank.
inline void installedSignalFactors(Dependencies& graph,const FactoryState& s){
    if(s.signals.empty()&&s.meterWires.empty()&&s.transferLimits.empty())return;
    fcc::signals::Conductors wires;
    int first=int(s.machines.size())+1;
    for(auto [a,b,k]:s.signals)wires.join(a,k,b,k);
    for(auto [a,i,b,j]:s.meterWires)wires.join(first+a,i,first+b,j);
    for(auto& v:s.transferLimits)for(auto [a,i,b,j]:v.links)
        wires.join(first+v.nodes.at(a),i,first+v.nodes.at(b),j);
    wires.resolve();
    using Role=Dependencies::Role;
    map<int,int> gates;
    for(auto& [id,v]:s.controls)if(v.gate>=0)gates[first+v.gate]=id;
    set<int> readers,pickups;
    for(int t:s.tanks)readers.insert(first+t);
    for(auto& m:s.meters){
        readers.insert(first+m.share.arrivals);
        for(int id:m.share.deposits)readers.insert(first+id);
        readers.insert(first+m.share.stock);
        for(int i:m.share.pickups)pickups.insert(first+i);
    }
    for(auto& component:wires.components){
        vector<Dependencies::Pin> pins;
        for(auto [entity,k]:component){
            int id=entity<first?entity-1:gates.contains(entity)?gates.at(entity):-1;
            int bank=id>=0?s.machines.at(id).bank:s.assets.at(entity-first).bank;
            auto role=readers.contains(entity)?Role::Reader:
                      id>=0||pickups.contains(entity)?Role::Actuator:Role::Relay;
            pins.push_back({bank,-1,0,-1,role,entity,k});
        }
        graph.add(Dependencies::Kind::Wire,to_string(component.front().first),move(pins));
    }
}

// These pins refer to the same immutable installation as the route and
// control factors. They carry service obligations, not separate purchases.
inline void sharedFactors(Dependencies& graph,const FactoryState& s){
    using Kind=Dependencies::Kind;
    using Pin=Dependencies::Pin;
    using Role=Dependencies::Role;
    map<tuple<string,int,bool>,vector<Pin>> inventories;
    map<int,vector<Pin>> arms;
    auto inventory=[&](const string& key,int id,int bank,int track,int tap,double q){
        if(id>=0)inventories[{key,id,q>0}].push_back({bank,track,q,tap,Role::Material,id+1});
    };
    for(int id=0;id<int(s.tracks.size());++id){
        auto& t=s.tracks[id];
        for(int j=0;j<int(t.taps.size());++j){
            auto& tap=t.taps[j];
            inventory(t.key,tap.machine,t.group,id,j,tap.amount);
            if(tap.arm>=0)arms[tap.arm].push_back({t.group,id,tap.amount,j,Role::Actuator,tap.arm+1});
        }
        if(t.mate>id){
            auto& z=s.tracks.at(t.mate);
            graph.add(Kind::Lane,to_string(id),{{t.group,id,t.rate(),-1,Role::Material,0,t.entry},
                      {z.group,t.mate,z.rate(),-1,Role::Material,0,z.entry}});
        }
    }
    for(auto& direct:s.direct){
        auto& f=direct.flow;
        inventory(f.key,f.from,s.machines.at(f.from).bank,-1,direct.arm,f.rate);
        inventory(f.key,f.to,s.machines.at(f.to).bank,-1,direct.arm,-f.rate);
    }
    for(auto& [owner,pins]:inventories)if(pins.size()>1)
        graph.add(Kind::Inventory,get<0>(owner),move(pins));
    for(auto& [id,pins]:arms)if(pins.size()>1)graph.add(Kind::Arm,to_string(id),move(pins));
}

// Build only for a concrete failed installation. Each overloaded resource
// contributes a separate factor. Include the installed cover where it exists,
// without requiring the next installation to keep that tower or pole.
inline Dependencies installedDependencies(const Mapping& m,const FactoryState& s,const RouteFeedback& fb){
    using Kind=Dependencies::Kind;
    using Pin=Dependencies::Pin;
    auto graph=m.dependencies(&s);
    installedSignalFactors(graph,s);
    sharedFactors(graph,s);
    if(auto& hit=fb.exits.tile){
        TileScope scope(s,*hit);
        vector<Pin> pins;
        for(int bank:scope.banks)pins.push_back({bank});
        graph.add(Kind::Conflict,to_string(hit->cell.y*s.width+hit->cell.x),move(pins),scope.external);
    }
    // A material may already have several independent circuits. Preserve
    // their actual end points and order in addition to the material balance.
    for(auto& c:s.circuits){
        vector<Pin> pins;
        for(int id:c.tracks){
            auto& t=s.tracks.at(id);
            if(t.group<0)continue;
            for(int j=0;j<int(t.taps.size());++j)pins.push_back({t.group,id,t.taps[j].amount,j});
        }
        graph.add(Kind::Circuit,c.key,move(pins),c.input||c.output||c.through);
    }
    auto terminals=[&](int job,vector<Pin>& pins){
        return fb.owners(job,[&](int id){
            auto& t=s.tracks.at(id);
            if(t.group>=0)pins.push_back({t.group,id,t.rate()});
        });
    };
    set<int> indexed;
    for(int j=0;j<int(fb.links.size());++j){
        size_t k=size_t(j)-fb.portStart;
        if(k<fb.component.size()&&fb.component[k]>=0&&!indexed.insert(fb.component[k]).second)continue;
        vector<Pin> pins;
        bool external=terminals(j,pins);
        graph.add(Kind::Route,to_string(j),move(pins),external);
    }
    if(auto& cut=fb.failure.cut;cut.violated()){
        vector<Pin> pins;
        bool external=false;
        for(int job:cut.jobs)external|=terminals(job,pins);
        graph.add(Kind::Conflict,"seam:"+to_string(cut.axis)+":"+to_string(cut.seam),move(pins),external);
    }
    for(size_t i=0;i<fb.failure.claims.size();++i){
        vector<Pin> pins;
        bool external=fb.failure.claims[i].size()<2;
        for(int job:fb.failure.claims[i])external|=terminals(job,pins);
        graph.add(Kind::Conflict,to_string(fb.failure.resources[i]),move(pins),external);
    }
    for(auto& a:s.assets){
        auto pole=m.p.hw.pole(a.name);
        if(!pole&&a.beacon<0)continue;
        vector<Pin> receivers;
        for(int i=0;i<int(m.banks.size());++i)for(auto& [id,_]:m.banks[i].devices){
            auto& mod=m.p.module(id);
            auto& machine=s.machines.at(id);
            auto extent=mod.extent(machine.turn);
            if(pole?mod.electric&&covers(machine.origin,a.p,*pole,extent):
                    mod.beacon==a.beacon&&illuminates(a.p,m.p.beacons[a.beacon],machine.origin,extent)){
                receivers.push_back({i});
                break;
            }
        }
        graph.add(pole?Kind::Power:Kind::Beacon,a.name,move(receivers));
    }
    return graph;
}

inline int channelPressure(Point pos,Point box,const vector<Point>& hot){
    int value=0;
    for(auto q:hot){
        Point near{clamp(q.x,pos.x,pos.x+box.x-1),clamp(q.y,pos.y,pos.y+box.y-1)};
        value+=max(0,3-distance(near,q));
    }
    return value;
}

// Local proposals refer to a frozen parent, including the full mapping
// decisions, poses, orientations, chains and ports from which to rebuild.
// Two equal cuts in different parents have no equivalence implied between
// them. No installation or route is spliced into a different parent.
struct BoundaryContext {
    Arrangement parent;
    Dependencies graph;
    int origin,generation;
};
struct BoundaryState {
    shared_ptr<const BoundaryContext> context;
    Dependencies::Section section;
    BoundaryState(shared_ptr<const BoundaryContext> base,set<int> banks):
        context(move(base)),section(context->graph.separate(move(banks))){}
};
// Track numbers are assigned by the mapping, before any traversal. Replacing
// an order changes neither the set of stops nor the other circuits. A new
// cut changes membership, so it must go through allocation again.
struct StationEdit {
    string key;
    int circuit;
    SupplyOrder order;
};
struct StationMove {
    BoundaryState state;
    vector<StationEdit> edits;
    bool reallocates()const{return edits.front().circuit<0;}
    bool regrouped()const{
        return ranges::any_of(edits,[](auto& e){return !e.order.groups.empty();});
    }
    bool changesConnection()const{
        // Reversing one endpoint of a multi-stop connection moves that
        // connection even when the ordered station IDs stay the same.
        return reallocates()||ranges::any_of(edits,[](auto& e){return e.order.tracks.size()>1;});
    }
    Arrangement apply(const Mapping& m)const{
        auto next=state.context->parent;
        next.routeLeg.reset();
        next.supplyForks.clear();
        if(reallocates()){
            for(auto& e:edits){
                require(e.circuit<0,"station order belongs to an earlier allocation");
                if(e.order.groups.empty()){
                    next.internal.erase(e.key);
                    next.external[e.key]=e.order.tracks;
                }else{
                    next.external.erase(e.key);
                    next.internal[e.key]=e.order.groups;
                }
            }
            return next;
        }
        // Disjoint circuits in the same allocation share one immutable
        // numbering. Apply all orientations before reconstructing any port.
        map<int,bool> reverse;
        for(auto& e:edits){
            next.chains.at(e.circuit)=e.order.tracks;
            for(int id:e.order.tracks)reverse.emplace(id,e.order.reversed.contains(id));
        }
        next.orient(m,[&](int id,set<int>& reversed,int j){
            auto it=reverse.find(id);
            if(it==reverse.end())return;
            if(it->second)reversed.insert(j);
            else reversed.erase(j);
        });
        return next;
    }
};

// One product for material allocations and another for the orders of
// the installed circuits. A joint allocation must be reachable even if
// neither one-material prefix can be installed. Only the new binding
// knows the circuit numbers on which to open the next order product.
struct StationSearch {
    struct Axis {
        string key;
        int circuit;
        set<int> banks;
        vector<SupplyOrder> values;
        set<pair<vector<int>,set<int>>> known;
        optional<OrderCursor> orders;
        optional<CutCursor> cuts;
        optional<StationPartitions> partitions;
        bool groupTurn=false;
        bool open()const{return (orders&&!orders->done)||(cuts&&!cuts->done)||(partitions&&!partitions->done);}
        void add(SupplyOrder order){
            if(known.emplace(order.tracks,order.reversed).second)values.push_back(move(order));
        }
        bool load(size_t index,size_t& work){
            while(values.size()<index&&open()&&work){
                if(orders){
                    if(auto v=orders->next(work))add(move(*v));
                }else if(cuts&&!cuts->done&&(!partitions||partitions->done||!groupTurn)){
                    groupTurn=true;
                    if(auto v=cuts->next(work))add({0,move(*v)});
                }else{
                    groupTurn=false;
                    if(auto v=partitions->next(work))values.push_back({0,{},{},move(*v)});
                }
            }
            return values.size()>=index;
        }
    };
    shared_ptr<const BoundaryContext> base;
    vector<Axis> axes;
    size_t cutCount=0;
    set<string> allocations;
    Combinations search;
    Combinations::Values last;
    optional<size_t> resume;
    bool directed=false;
    // Only within the parent that produced these station choices. Rebuild
    // current claims before applying a clause; a cell alone proves nothing.
    set<TileConflict> conflicts;
    optional<StationMove> ready;
    size_t proposals=0;
    StationSearch(const Mapping& m,shared_ptr<const BoundaryContext> context,SupplyChoices choices,
                  const set<int>& affected,const string& failed,const set<string>& covered={}):
        base(move(context)),allocations(covered){
        auto& parent=base->parent;
        vector<int> bank,chain;
        vector<const string*> keys;
        set<int> reversed;
        map<string,set<int>> owners;
        for(int i=0;i<int(m.banks.size());++i){
            int j=0;
            for(auto& track:m.banks[i].tracks){
                if(parent.floor.poses[i].reverse.contains(j++))reversed.insert(int(bank.size()));
                bank.push_back(i);keys.push_back(&track.key);
                owners[track.key].insert(i);
            }
        }
        // Only a live parent product can own these alternatives. A support
        // selected by placement is still open. An early bind failure may
        // expose additional material axes when another choice is tried.
        for(auto& [key,cuts]:choices.external){
            if(cuts.empty()&&!choices.cuts.contains(key))continue;
            if(!allocations.insert(key).second)continue;
            auto& a=axes.emplace_back(key,-1,owners.at(key));
            if(auto pos=parent.external.find(key);pos!=parent.external.end())a.known.emplace(pos->second,set<int>{});
            for(auto& cut:cuts)a.add({0,move(cut)});
            if(auto it=choices.cuts.find(key);it!=choices.cuts.end())a.cuts=move(it->second);
        }
        for(auto& [key,values]:choices.internal){
            auto it=choices.partitions.find(key);
            if(values.empty()&&it==choices.partitions.end())continue;
            if(covered.contains(key))continue;
            // A whole external cut and a residual partition are alternatives
            // on the same material, never two simultaneous assignments.
            auto& a=allocations.insert(key).second?axes.emplace_back(key,-1,owners.at(key)):
                *ranges::find(axes,key,&Axis::key);
            for(auto& v:values)a.values.push_back(move(v));
            if(it!=choices.partitions.end()){
                a.partitions=move(it->second);
                for(auto& known:a.values)if(!known.groups.empty())a.partitions->skip.insert(known.groups);
            }
        }
        cutCount=axes.size();
        chain.resize(bank.size(),-1);
        for(int i=0;i<int(parent.chains.size());++i)for(int id:parent.chains[i])chain.at(id)=i;
        map<int,size_t> byCircuit;
        auto axis=[&](int c)->Axis&{
            auto [it,fresh]=byCircuit.try_emplace(c,axes.size());
            if(fresh){
                auto& ids=parent.chains.at(c);
                auto& a=axes.emplace_back(*keys.at(ids.front()),c);
                set<int> flipped;
                for(int id:ids){
                    a.banks.insert(bank.at(id));
                    if(reversed.contains(id))flipped.insert(id);
                }
                a.known.emplace(ids,move(flipped));
            }
            return axes[it->second];
        };
        for(auto& order:choices.orders){
            int c=chain.at(order.tracks.front());
            if(c>=0&&ranges::is_permutation(parent.chains[c],order.tracks))axis(c).add(move(order));
        }
        for(auto& cursor:choices.cursors){
            int c=chain.at(cursor.stops.front().id);
            if(c>=0)axis(c).orders=move(cursor);
        }
        for(auto& a:axes){
            proposals+=a.values.size();
            ranges::stable_sort(a.values,{},&SupplyOrder::cost);
        }
        auto rank=[&](const Axis& a){
            bool related=failed==a.key||(a.circuit>=0&&ranges::any_of(parent.chains[a.circuit],
                [&](int id){return affected.contains(id);}));
            return tuple{!related,a.values.empty()?INT_MAX:a.values.front().cost};
        };
        stable_sort(axes.begin(),axes.begin()+cutCount,[&](auto& a,auto& b){return rank(a)<rank(b);});
        stable_sort(axes.begin()+cutCount,axes.end(),[&](auto& a,auto& b){return rank(a)<rank(b);});
        for(size_t i=0;i<axes.size();++i)search.addAxis();
    }
    bool advance(size_t& work){
        if(ready)return true;
        set<size_t> paused;
        // A prefix which has not produced a witness is still open. Rotate
        // unfinished cursors even across one-credit pages. Loaded values
        // and a proof that a cursor ended never require another credit.
        auto known=[&](const Combinations::Step& step){
            auto [i,k]=step.values.back();
            return k<=axes[i].values.size()||!axes[i].open();
        };
        while(!search.pending.empty()){
            auto pos=search.next();
            if((resume||!work)&&!known(*pos)){
                pos=search.pending.end();
                size_t distance=axes.size();
                for(auto it=search.pending.begin();it!=search.pending.end();++it){
                    if(known(*it)){pos=it;break;}
                    size_t j=it->values.back().first;
                    if(!work||paused.contains(j))continue;
                    size_t offset=(j+axes.size()-*resume)%axes.size();
                    if(offset<distance){distance=offset;pos=it;}
                }
                if(pos==search.pending.end())return false;
            }
            auto [i,index]=pos->values.back();
            auto& a=axes[i];
            size_t before=a.values.size();
            size_t allowance=work&&(a.partitions||axes.size()>1)?max<size_t>(1,work/(axes.size()+1)):work;
            auto left=allowance;
            bool loaded=a.load(index,left);
            work-=allowance-left;
            if(!loaded&&a.open()){
                paused.insert(i);
                resume=(i+1)%axes.size();
                continue;
            }
            if(allowance!=left)resume.reset();
            bool preferred=search.preferred&&pos==search.next();
            auto suspended=preferred?nullopt:move(search.preferred);
            if(!loaded){
                search.expand(pos,false,false,false);
                if(suspended)search.preferred=move(suspended);
                continue;
            }
            proposals+=a.values.size()-before;
            set<int> banks;
            vector<StationEdit> edits;
            for(auto [j,k]:pos->values){
                auto& dim=axes[j];
                banks.insert(dim.banks.begin(),dim.banks.end());
                edits.push_back({dim.key,dim.circuit,dim.values.at(k-1)});
            }
            ready.emplace(BoundaryState{base,move(banks)},move(edits));
            last=pos->values;
            directed=preferred;
            search.expand(pos,true,index<a.values.size()||a.open(),true,i<cutCount?cutCount:axes.size());
            if(suspended)search.preferred=move(suspended);
            return true;
        }
        return false;
    }
    bool redirect(const vector<int>& tracks){
        set<size_t> conflict;
        for(size_t i=0;i<axes.size();++i)if(axes[i].circuit>=0){
            auto& ids=base->parent.chains.at(axes[i].circuit);
            if(ranges::any_of(ids,[&](int id){return ranges::find(tracks,id)!=tracks.end();}))
                conflict.insert(i);
        }
        return search.redirect(last,conflict);
    }
};

// Intent on one moved installation. There are no rates, fixed paths or
// splitter coordinates here. Planning at the new poses supplies those.
struct Reconnection {
    set<string> keys;
    InternalStations groups;
    set<string> branches;
    map<string,double> transportLower;
    bool revisit=false;
};
struct RegionMove {
    BoundaryState state;
    Point step;
    int relief=0;
    bool displaces=false;
    map<int,Pose> targets;
    optional<Reconnection> reconnect;
    auto rank()const{return tuple{relief<=0,displaces,-relief,state.section.crossing.size(),state.section.banks.size()};}
    Pose at(int i)const{
        auto pose=state.context->parent.floor.poses.at(i);
        if(!state.section.banks.contains(i))return pose;
        if(!targets.empty())return targets.at(i);
        pose.pos=pose.pos+step;
        return pose;
    }
    Arrangement apply()const{
        auto next=state.context->parent;
        for(int i:state.section.banks)next.floor.poses.at(i)=at(i);
        if(reconnect){
            for(auto& key:reconnect->keys){
                next.internal.erase(key);
                next.external.erase(key);
            }
            next.internal.insert(reconnect->groups.begin(),reconnect->groups.end());
            next.clearTraversal();
        }
        return next;
    }
};

// Pressure ranks the roots. Only overlap of actual rigid footprints
// forces another bank to move. A port can be reassigned after the move.
struct MotionDomain {
    struct Edit {Point shift;int turn,gain;};
    struct Axis {
        int id,pressure;
        vector<Edit> edits;
        int radius=0;
        vector<int> ends;
    };
    vector<Point> contested;
    shared_ptr<const BoundaryContext> base;
    vector<Axis> axes;
    set<Point> ports;
    int localRelief=0;
    bool localized=false;
    Displacements walk;
    optional<BankCells> fixed;
    MotionDomain(const Mapping& m,shared_ptr<const BoundaryContext> context,const vector<Point>& hot,
                 const vector<Point>& endpoints={},int radius=INT_MAX,const set<int>& focus={}):
        contested(hot),base(move(context)),localized(!focus.empty()){
        auto& f=base->parent.floor;
        ports.insert(endpoints.begin(),endpoints.end());
        for(int i=0;i<int(m.banks.size());++i){
            auto& b=m.banks[i];
            auto& from=f.poses.at(i);
            int current=channelPressure(from.pos,b.box(from.turn),hot);
            Axis axis{i,current};
            auto add=[&](Point shift,int turn){
                auto q=from.pos+shift,box=b.box(turn),end=q+box;
                if(q.x<0||q.y<0||end.x>f.width||end.y>f.height)return;
                axis.edits.push_back({shift,turn,current-channelPressure(q,box,hot)});
            };
            for(auto step:delta)add(step,from.turn);
            for(int k:{1,3,2})add({},(from.turn+k)%4);
            ranges::stable_sort(axis.edits,greater{},&Edit::gain);
            // One shell contains exactly the legal final translations
            // with |dx|+|dy|+(orientation changed) equal to its radius.
            for(int turn=0;turn<4;++turn){
                auto room=Point{f.width,f.height}-b.box(turn);
                if(min(room.x,room.y)<0)continue;
                int far=max(from.pos.x,room.x-from.pos.x)+max(from.pos.y,room.y-from.pos.y);
                axis.radius=max(axis.radius,min(radius,far+(turn!=from.turn)));
            }
            if(!axis.edits.empty()||axis.radius>1){
                // Compare one-step repairs on the same scale. A possible
                // remote placement must not inflate this local estimate.
                if(!axis.edits.empty())localRelief+=max(0,axis.edits.front().gain);
                axis.ends={0,int(axis.edits.size())};
                axes.push_back(move(axis));
            }
        }
        // Keep the incident flow and route factors near the pressure
        // seed. This changes the order, never the available axes.
        vector<int> seed(m.banks.size()),pressure(seed.size());
        iota(seed.begin(),seed.end(),0);
        for(auto& axis:axes)pressure[axis.id]=axis.pressure;
        ranges::stable_sort(seed,greater{},[&](int i){return pressure[i];});
        vector<int> order(seed.size());
        int rank=0;
        for(int id:base->graph.order(seed))order[id]=rank++;
        ranges::stable_sort(axes,{},[&](const Axis& a){
            return tuple{!focus.contains(a.id),-a.pressure,order[a.id]};
        });
        for(auto& axis:axes)walk.axis(int(axis.edits.size()),axis.radius);
    }
    bool done()const{return walk.done();}
    optional<RegionMove> take(const Mapping& m,size_t& work,bool includeRigid=false){
        if(!work||done())return {};
        auto& f=base->parent.floor;
        if(!fixed){
            fixed.emplace(m,f);
            vector<int> rank(m.banks.size(),int(axes.size()));
            for(int i=0;i<int(axes.size());++i)rank[axes[i].id]=i;
            for(int& id:fixed->owners)if(id>=0)id=rank[id];
        }
        auto ring=[&](int i,int radius)->pair<int,int>{
            auto& a=axes[i];
            if(radius>a.radius)return {};
            auto& bank=m.banks[a.id];
            auto& from=f.poses[a.id];
            while(int(a.ends.size())<=radius){
                int r=int(a.ends.size());
                for(int turn=0;turn<4;++turn){
                    auto box=bank.box(turn);
                    int span=r-(turn!=from.turn);
                    int lo=max(-span,-from.pos.x),hi=min(span,f.width-box.x-from.pos.x);
                    for(int dx=lo;dx<=hi;++dx){
                        int y=span-abs(dx);
                        for(int dy:{-y,y}){
                            Point shift{dx,dy};
                            auto q=from.pos+shift;
                            if(q.y>=0&&q.y+box.y<=f.height)
                                a.edits.push_back({shift,turn,a.pressure-channelPressure(q,box,contested)});
                            if(!y)break;
                        }
                    }
                }
                stable_sort(a.edits.begin()+a.ends.back(),a.edits.end(),[](auto& x,auto& y){return x.gain>y.gain;});
                a.ends.push_back(int(a.edits.size()));
            }
            return {a.ends[radius-1],a.ends[radius]};
        };
        auto target=[&](int i,int k){
            auto& axis=axes[i];auto& edit=axis.edits[k];
            auto v=f.poses[axis.id];
            v.pos=v.pos+edit.shift;v.turn=edit.turn;
            return v;
        };
        auto visit=[&](int i,int k,auto check){
            int id=axes[i].id;
            auto& edit=axes[i].edits[k];
            Pose pose{f.poses[id].pos+edit.shift,edit.turn};
            for(auto p:fixed->cells[id]){
                auto q=m.banks[id].position(pose,p);
                if(q.x<0||q.y<0||q.x>=f.width||q.y>=f.height||!check(q.y*f.width+q.x))return false;
            }
            return true;
        };
        while(walk.next(fixed->owners,visit,work,ring)){
            bool extended=ranges::any_of(walk.path,[&](auto v){return v.second>=walk.sizes[v.first];});
            bool local=includeRigid||localized||m.banks.size()==1;
            if(!extended&&!local&&walk.path.size()<2)continue;
            map<int,Pose> moved;
            set<int> ids;
            int gain=0;
            bool relative=false,displaces=false;
            Point first{};
            for(auto [i,k]:walk.path){
                auto& axis=axes[i];auto& edit=axis.edits[k];
                auto v=target(i,k);
                if(ids.empty())first=edit.shift;
                relative|=edit.shift!=first||edit.turn!=f.poses[axis.id].turn;
                gain+=edit.gain;
                ids.insert(axis.id);
                if(!ports.empty())for(auto p:fixed->cells[axis.id])
                    displaces|=ports.contains(m.banks[axis.id].position(v,p));
                moved.emplace(axis.id,move(v));
            }
            if(relative||extended||local)return RegionMove{{base,move(ids)},{},gain,displaces,move(moved)};
        }
        return {};
    }
};

// A candidate may need to change two service sites simultaneously. Keep
// the old installation as the root even if either single change fails.
struct PoleDomain {
    Arrangement root;
    vector<ForkSite> forks;
    vector<Point> placed;
    int origin;
    DecisionProduct product;
    bool lastDraw=false;
    PoleDomain(const Arrangement& plan,const Trial& t,int version):
        root(plan),forks(t.forks.sites),placed(t.grid.placed),origin(version){
        for(size_t i=0;i<placed.size();++i)product.axis(1);
    }
    Arrangement next(mt19937* rng=nullptr){
        auto plan=root;
        lastDraw=rng&&placed.size()>1&&!lastDraw&&(*rng)()%2;
        vector<size_t> sample;
        if(lastDraw)sample=product.draw(*rng);
        else require(product.next(),"exhausted pole domain");
        const auto& mask=lastDraw?sample:product.value;
        for(size_t i=0;i<placed.size();++i)if(mask[i])plan.avoidPoles.insert(placed[i]);
        return plan;
    }
};
// One axis per requested material, all relative to the same prepared
// parent. Cache only visited choices. A collision is decided on the whole
// installation by reserveBranches, never by routing a single axis first.
struct BranchProduct {
    struct Edit {
        SupplyBranches sites;
        map<int,vector<int>> traversal;
        set<int> flips;
    };
    struct Axis {
        BranchDomain domain;
        vector<Edit> visited;
        bool read(size_t rank,const vector<vector<int>>& parent,mt19937& rng){
            if(rank<visited.size())return true;
            require(rank==visited.size(),"skipped branch choice");
            if(domain.empty())return false;
            auto chains=parent;
            Edit next;
            next.sites=domain.take(chains,rng,next.flips);
            if(next.sites.empty())return false;
            for(int i=0;i<int(chains.size());++i)
                if(chains[i]!=parent[i])next.traversal.emplace(i,move(chains[i]));
            visited.push_back(move(next));
            return true;
        }
    };
    vector<Axis> axes;
    Combinations pending;
    bool first=true;
    static BranchProduct propose(const Problem& p,const FactoryState& s,int offset,bool bus,
                                 const set<string>& keys){
        BranchProduct out;
        if(keys.size()<2){
            out.axes.push_back({proposeBranches(p,s,offset,bus,keys.empty()?string{}:*keys.begin())});
            return out;
        }
        auto cuts=supplyCuts(p,s);
        for(auto& key:keys){
            // A second tree can free a serial outlet. Its old exit cannot
            // be a mandatory reservation in this tree's proposal board.
            set<int> reopened;
            for(auto& cut:cuts){
                auto& other=s.circuits[cut.circuit].key;
                if(other!=key&&keys.contains(other))reopened.insert(cut.track);
            }
            auto domain=proposeBranches(p,s,offset,bus,key,reopened);
            if(domain.empty())return {};
            out.axes.push_back({move(domain)});
            out.pending.addAxis();
        }
        return out;
    }
    bool empty()const{
        if(axes.empty())return true;
        if(axes.size()==1)return axes.front().domain.empty();
        return !first&&pending.pending.empty();
    }
    SupplyBranches take(vector<vector<int>>& chains,mt19937& rng,set<int>& flipped){
        if(axes.size()==1)return axes.front().domain.take(chains,rng,flipped);
        vector<size_t> picks(axes.size());
        if(exchange(first,false)){
            for(auto& axis:axes)if(!axis.read(0,chains,rng)){
                pending.pending.clear();
                return {};
            }
        }else{
            auto step=pending.next();
            for(auto [i,k]:step->values)picks[i]=k;
            auto [i,k]=step->values.back();
            auto& axis=axes[i];
            bool present=axis.read(k,chains,rng);
            pending.expand(step,present,k+1<axis.visited.size()||!axis.domain.empty(),true);
            if(!present)return {};
        }
        SupplyBranches result;
        for(size_t i=0;i<axes.size();++i){
            auto& edit=axes[i].visited.at(picks[i]);
            for(auto& [ci,order]:edit.traversal)chains.at(ci)=order;
            flipped.insert(edit.flips.begin(),edit.flips.end());
            result.insert(edit.sites.begin(),edit.sites.end());
        }
        return result;
    }
};
struct SupplyDomain {
    Arrangement plan;
    int origin;
    bool bus,aisle=false;
    BranchProduct choices;
    size_t visits=0;
    bool descendant=false; // a pending topology of an alternative interface
    shared_ptr<PortSpace> networks;
    int generation=-1;
    long long sequence=0;
};

// Stored per grouping within a single plant and island. The context on a
// move, not the active leader, owns the geometry and the actual mapping.
struct OutletProbe {
    Arrangement plan;
    vector<ForkSite> fixed,inherited;
    int origin,generation;
    bool trim;
};
// A soft factor proposes joint motion, a real collision forces closure for
// that motion. The cut size orders equal relief only. It never stands in for
// feasibility of the outside or licenses reuse of its old routing.
inline vector<RegionMove> relieveRegion(const Mapping& m,const shared_ptr<const BoundaryContext>& base,
                                        const FactoryState& s,const vector<Point>& hot,
                                        const set<int>& prior={}){
    if(m.banks.size()<2||prior.size()>=m.banks.size()||hot.empty())return {};
    auto& graph=base->graph;
    auto& f=base->parent.floor;
    BankCells fixed(m,f);
    vector<bool> ports(f.area());
    for(auto q:installedPorts(s))if(q.x>=0&&q.x<f.width&&q.y>=0&&q.y<f.height)ports[q.y*f.width+q.x]=true;
    vector<RegionMove> moves;
    vector<int> before(m.banks.size()),gain(m.banks.size());
    auto pressure=[&](int i,Point shift){
        auto& pose=f.poses[i];
        return channelPressure(pose.pos+shift,m.banks[i].box(pose.turn),hot);
    };
    for(int i=0;i<int(f.poses.size());++i)before[i]=pressure(i,{});
    for(auto step:delta){
        set<int> nearby;
        set<set<int>> seen;
        auto consider=[&](set<int> region){
            bool displaces=false;
            if(!fixed.expand(m,f,region,step,-1,&displaces,ports)||region.size()<2||region.size()<=prior.size())return;
            // The closure and displacement together determine the result
            // within this parent. Pressure is a price, never a certificate.
            if(!seen.insert(region).second)return;
            int relief=0;
            for(int i:region)relief+=gain[i];
            moves.push_back({{base,move(region)},step,relief,displaces});
        };
        for(int i=0;i<int(f.poses.size());++i)gain[i]=before[i]-pressure(i,step);
        if(!prior.empty()){
            // Recompute the separator after the last attempt. Every child
            // must add a new blocker or cross one newly observed boundary.
            consider(prior);
            graph.grow(prior,consider);
            continue;
        }
        for(int i=0;i<int(f.poses.size());++i)if(before[i]>0){
            consider({i});
            nearby.insert(graph.incident[i].begin(),graph.incident[i].end());
        }
        for(int k:nearby){
            auto& banks=graph.factors[k].banks;
            if(banks.size()>1)consider({banks.begin(),banks.end()});
        }
    }
    ranges::stable_sort(moves,{},&RegionMove::rank);
    return moves;
}
}
