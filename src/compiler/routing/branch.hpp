#pragma once
#include "routing/routing.hpp"
#include "placement/equipment.hpp"

namespace physical {

inline void to_json(J& j,const ForkSite& v){
    j={{"track",v.track},{"x",v.trunk.x},{"y",v.trunk.y},
       {"dir",v.dir},{"side",v.side},{"reverse",v.reverse}};
    if(v.release>=0)j["release"]=v.release;
    if(v.together>1)j["together"]=v.together;
    if(v.closeEdge)j["close_edge"]=true;
    if(v.count>1)j["count"]=v.count;
}
inline void from_json(const J& j,ForkSite& v){
    v={j.at("track"),{j.at("x"),j.at("y")},j.at("dir"),j.at("side"),j.at("reverse"),j.value("release",-1),
       j.value("together",1),j.value("close_edge",false),j.value("count",1)};
    require(j==J(v)&&v.together>=1&&(!v.closeEdge||v.together>1)&&v.dir>=0&&v.dir<4&&(v.side==-1||v.side==1),"invalid splitter site");
}
struct SupplyCut {
    int circuit,track,previous=-1,next=-1;
    int begin=-1,end=-1;
    Point a,b;
    int heading,exit;
    int potential=0;
};
struct ForkReport {
    vector<ForkSite> sites;
    int probes=0,legal=0,serial=0,retained=0;
    J rejected;
    // Only a speculative edit can be discarded. The parent's audit,
    // explicit replay and solver/resource errors must still fail loudly.
    template<class Inspect>
    optional<J> validate(bool replay,const vector<ForkSite>& edit,Inspect inspect){
        try{return inspect();}
        catch(const PhysicalViolation& e){
            if(replay)throw;
            rejected.push_back({{"probe",probes},{"prefix",sites},{"edit",edit},{"reason",e.what()}});
            return {};
        }
    }
};

// An inlet and a local deposit can both feed a trunk. Only real consumer
// stations can become leaves. Preserve the order of all injections, the
// next live connection and the contract of each independent belt.
inline vector<SupplyCut> supplyCuts(const Problem& p,const FactoryState& s){
    vector<SupplyCut> cuts;
    for(int ci=0;ci<int(s.circuits.size());++ci){
        auto& c=s.circuits[ci];
        // A paired bus has one physical traversal but two logical trees.
        // Only propose its cuts before installation. A local splice of just
        // one material on an already installed bus would break the peer.
        if(c.inletOwner>=0||(!c.itinerary.empty()&&
           (!c.path.empty()||c.tracks.size()<2||c.itinerary.size()<c.tracks.size()+2)))continue;
        const auto& stops=c.physicalStops();
        bool released=p.retention.contains(c.key)&&releasedTree(s,c);
        if(c.network||c.fluid||c.opposedOutput||c.laneSupply||(p.retention.contains(c.key)&&!released)||c.tracks.size()+int(c.continues())<2||
           p.hw.belts.at(c.tier).splitter.empty())continue;
        if(ranges::any_of(c.tracks,[&](int id){
            auto& t=s.tracks[id];
            return (t.bus>=0&&c.itinerary.empty())||(t.mate>=0&&id!=c.tracks.back())||t.ordered||t.sortedStart()||t.intakeOrder||
                   ((!released||id!=c.tracks.front())&&ranges::any_of(t.taps,[](auto& u){return u.machine<0;}));
        }))continue;
        map<Point,int> index;
        vector<int> cost{0};
        for(int k:c.path){
            auto& a=s.assets[k];index[a.p]=int(cost.size())-1;
            cost.push_back(cost.back()+p.hw.prices.at(a.name));
        }
        map<int,const Asset*> takeoffs;
        for(auto& b:c.branches)for(int id:c.stations(b))takeoffs[id]=&s.assets[b.splitter];
        for(int j=0;j+1<int(stops.size())+int(c.continues());++j){
            int id=stops[j];
            if(takeoffs.contains(id))continue;
            auto& t=s.tracks[id];
            if(t.mate>=0||(!c.input&&!j)||!t.enterOnTap||!ranges::all_of(t.taps,[](auto& u){return u.amount<0;}))continue;
            SupplyCut v{ci,id};
            v.a=c.inlet();v.heading=c.inward;
            if(j){
                int prev=v.previous=stops[j-1];
                if(auto it=takeoffs.find(prev);it!=takeoffs.end()){
                    v.heading=it->second->dir;v.a=it->second->p+delta[v.heading];
                }else{
                    auto& before=s.tracks[prev];v.a=before.end();v.heading=before.dir;
                }
            }
            if(j+1<int(stops.size())){
                int next=v.next=stops[j+1];
                if(auto it=takeoffs.find(next);it!=takeoffs.end()){
                    v.exit=it->second->dir;v.b=it->second->p-delta[v.exit];
                }else{
                    auto& after=s.tracks[next];v.b=after.start();v.exit=after.heading();
                }
            }else{
                v.exit=c.inward;v.b=s.outlet(c)-delta[v.exit];
            }
            if(c.path.empty()){
                // No serial routing is required to propose a fork. Favor the
                // detour eliminated by ending this consumer on a leaf.
                v.potential=distance(v.a,t.start())+distance(t.end(),v.b)-distance(v.a,v.b);
                cuts.push_back(v);
                continue;
            }
            // Reopen the routed interval only, preserving every injection,
            // inlet mouth and tunnel pair outside it. An internal trunk can
            // start on a deposit, with no two-tile boundary prefix.
            if(!index.contains(v.a)||!index.contains(v.b)||t.underArms)continue;
            v.begin=index.at(v.a);v.end=index.at(v.b)+1;
            if(v.begin<(c.input?2:0)||v.begin>=v.end||
               s.assets[c.path[v.begin]].kind==2||s.assets[c.path[v.end-1]].kind==1)continue;
            int width=distance(t.taps.front().p,t.taps.back().p)+1;
            int keep=10*distance(v.a,v.b)/max(10,p.hw.channels.reach+1);
            v.potential=cost[v.end]-cost[v.begin]-
                (width+keep)*p.hw.prices.at(p.hw.belts[1].name)-p.hw.prices.at(p.hw.belts[c.tier].splitter);
            cuts.push_back(v);
        }
    }
    // Before routing keep the material order, including adjacent withdrawals.
    // A frozen window instead ranks replacements by the cost of the old path.
    if(!cuts.empty()&&!s.circuits[cuts.front().circuit].path.empty())
        ranges::stable_sort(cuts,greater<>(),&SupplyCut::potential);
    return cuts;
}

// A second net may monopolize a cut. Rank connections by how many
// resources they use in the direct corridor. Keep every other leg fixed.
struct MovableLeg {
    int job=-1,circuit=-1,begin=0,end=0,src=-1,dst=-1;
    int pressure=0;
};
inline vector<MovableLeg> obstructing(const FactoryState& s,const Routing& routing,const SupplyCut& v){
    vector<MovableLeg> options(1); // Always try the unchanged surroundings first.
    for(int j=0;j<int(routing.legs.size());++j){
        auto& r=routing.legs[j];
        if(!r.request)continue; // collection and network edges have their own routing domains
        int pressure=0;
        for(int id=r.begin+1;id+1<r.end;++id){
            auto z=s.assets[id].p;
            int d=distance(z,v.a)+distance(z,v.b)-distance(v.a,v.b);
            pressure+=max(0,6-d);
        }
        if(!pressure)continue;
        for(int i=0;i<int(s.circuits.size());++i){
            auto& c=s.circuits[i];
            if(i==v.circuit||c.network||c.fluid||!c.branches.empty()||c.opposedOutput)continue;
            auto it=ranges::find(c.path,r.begin);
            if(it==c.path.end())continue;
            int begin=int(it-c.path.begin()),end=begin+r.end-r.begin;
            if(end>int(c.path.size())||c.path[end-1]!=r.end-1)continue;
            bool paired=(r.dst>=0&&s.tracks[r.dst].mate>=0)||(r.src>=0&&s.tracks[r.src].mate>=0);
            if(!paired)options.push_back({j,i,begin,end,r.src,r.dst,pressure});
            break;
        }
    }
    stable_sort(options.begin()+1,options.end(),[](auto& a,auto& b){return a.pressure>b.pressure;});
    if(options.size()>3)options.resize(3);
    return options;
}

inline void removeBeltAssets(FactoryState& next,Routing& routing,const vector<bool>& removed){
    // Only belt assets were replaced. All pre-route identifiers
    // (inserters, pipes, reserve grid) precede the first live belt.
    vector<int> remap(next.assets.size()+1);
    int kept=0;
    for(int i=0;i<int(next.assets.size());++i){
        remap[i]=kept;
        if(removed[i])continue;
        if(kept!=i)next.assets[kept]=move(next.assets[i]);
        ++kept;
    }
    remap.back()=kept;
    next.assets.resize(kept);
    auto reindex=[&](vector<int>& path){
        for(int& id:path){
            require(!removed.at(id),"shared cut through a branch");
            id=remap[id];
        }
    };
    for(auto& c:next.circuits){
        reindex(c.path);
        for(auto& limb:c.branches){limb.splitter=remap.at(limb.splitter);reindex(limb.path);}
    }
    erase_if(routing.legs,[&](auto& leg){
        if(remap[leg.end]-remap[leg.begin]!=leg.end-leg.begin)return true;
        leg.begin=remap[leg.begin];leg.end=remap[leg.end];return false;
    });
}

// Remove exactly the changed intervals. Reconstruct occupation on all
// remaining layers, including the unmodified limbs of earlier forks.
struct FrozenWindow {
    // Distinguish planned belts from machines and clearances on the same board.
    static constexpr int pendingBelt=-3;
    const Problem& p;
    const FactoryState& s;
    SupplyCut cut;
    MovableLeg release;
    Board fixed;
    vector<int> locks;
    vector<bool> removed;
    FrozenWindow(const Problem& problem,const FactoryState& source,const SupplyCut& window,
                 const MovableLeg& movable={})
        :p(problem),s(source),cut(window),release(movable),fixed(p,s),removed(s.assets.size()){
        auto& c=s.circuits[cut.circuit];
        for(int i=cut.begin;i<cut.end;++i)removed[c.path[i]]=true;
        if(release.job>=0){
            auto& path=s.circuits[release.circuit].path;
            for(int k=release.begin;k<release.end;++k)removed[path[k]]=true;
            fixed.claim(s.assets[path[release.begin]].p,pendingBelt);
            fixed.claim(s.assets[path[release.end-1]].p,pendingBelt);
        }
        fixed.machines(p,s);fixed.protectGaps(p,s);
        for(int id=0;id<int(s.assets.size());++id)if(!removed[id]){
            auto& a=s.assets[id];
            int side=p.hw.side(a.name);
            for(int y=0;y<side;y++)for(int x=0;x<side;x++)fixed.claim(a.p+Point{x,y},id);
            if(p.hw.twoTiles(a.name))fixed.claim(secondCell(a.p,a.dir),id);
            if(a.branchSide)fixed.claim(a.other(),id);
        }
        auto anchor=p.hw.supply(s.powerPrototype).front().size;
        for(int y=0;y<anchor;y++)for(int x=0;x<anchor;x++)fixed.wall[fixed.index(s.anchor+Point{x,y})]=1;
        auto reserve=[&](const vector<int>& ids){
            for(int i=0;i<int(ids.size());++i){
                int id=ids[i];
                auto& a=s.assets[id];
                if(a.kind!=1||removed[id])continue;
                int other=ids.at(i+1);
                require(!removed[other],"split through an underground span");
                int layer=1+a.dir%2+2*(beltGrade(p,a)-1);
                int width=distance(a.p,s.assets[other].p);
                for(int k=0;k<=width;++k)
                    locks.push_back(layer*fixed.n+fixed.index(a.p+delta[a.dir]*k));
            }
            int last=ids.back();
            if(!removed[last]){
                auto& a=s.assets[last];
                fixed.wall[fixed.index(a.p+delta[a.dir])]=1;
            }
        };
        s.collection.tunnels(s.assets,[&](int id,int,int length){
            auto& a=s.assets[id];
            int layer=1+a.dir%2+2*(beltGrade(p,a)-1);
            for(int k=0;k<=length;++k)locks.push_back(layer*fixed.n+fixed.index(a.p+delta[a.dir]*k));
        });
        for(auto& v:s.circuits)if(!v.fluid){
            reserve(v.path);
            for(auto& b:v.branches)reserve(b.path);
        }
    }
    void strip(FactoryState& next,Routing& routing)const{
        auto& circuit=next.circuits[cut.circuit];
        circuit.path.erase(circuit.path.begin()+cut.begin,circuit.path.begin()+cut.end);
        if(release.job>=0){
            auto& path=next.circuits[release.circuit].path;
            path.erase(path.begin()+release.begin,path.begin()+release.end);
        }
        removeBeltAssets(next,routing,removed);
    }
    void terminal(Point head,Point tail,int direction){
        Point clearance=tail+delta[direction];
        if(clearance==cut.a||clearance==cut.b)throw Blocked("branch terminal collision");
        int id=fixed.surface[fixed.index(clearance)];
        if(id==pendingBelt||(id>=0&&!p.hw.pole(s.assets[id].name)))
            throw Blocked("branch terminal collision");
        fixed.wall[fixed.index(clearance)]=1;
        for(Point q=head;q!=tail;q=q+delta[direction])fixed.claim(q,pendingBelt);
        fixed.claim(tail,pendingBelt);
    }
};

// Both initial tree routing and later rewrites have the same three
// directed interfaces. The occupied board differs between the two.
struct ForkGeometry {
    const Problem& p;
    const FactoryState& s;
    const Board& fixed;
    const SupplyCut& cut;
    Point head;
    int direction;
    bool backward=false;
    int release=-1;
    bool fits(const ForkSite& site)const{
        auto clear=[&](Point q){return !fixed.wall[fixed.index(q)];};
        return site.trunk.x>=0&&site.trunk.x<s.width&&site.trunk.y>=0&&site.trunk.y<s.height&&
            clear(site.trunk)&&clear(site.leaf())&&
            (site.input()==cut.a||clear(site.input()))&&
            (site.onward()==cut.b||clear(site.onward()))&&
            (site.takeoff()==head||clear(site.takeoff()));
    }
    // Orientations, row endpoints and real obstacles all affect the
    // best splitter position. Reverse labels score all sites in one pass.
    vector<pair<int,ForkSite>> proposals(bool divides=false,bool continues=false)const{
        int tier=s.circuits[cut.circuit].tier;
        array<Request,3> goals{{{-1,0,fixed.index(cut.a),(cut.heading+2)%4,tier,p.hw.count(),-1,0,0},
                                {-1,0,fixed.index(cut.b),cut.exit,tier,p.hw.count(),-1,0,0},
                                {-1,0,fixed.index(head),direction,tier,p.hw.count(),-1,0,0}}};
        vector<int> costs(12*fixed.n);
        guide::cpu({fixed.wall.data(),fixed.w,p.hw.channels.reach},fixed.n,goals.data(),3,costs.data());
        auto cost=[&](int i,Point q,int d){return costs[(i*fixed.n+fixed.index(q))*4+d];};
        vector<pair<int,ForkSite>> best;
        for(int y=0;y<s.height;y++)for(int x=0;x<s.width;x++){
            if(fixed.wall[fixed.index({x,y})])continue;
            for(int d=0;d<4;d++)for(int side:{-1,1}){
                ForkSite v{cut.track,{x,y},d,side,backward,release};
                if(!fits(v))continue;
                // The terminal can be an outlet tile only if no child
                // junction still has to be connected on that side.
                if((divides&&v.takeoff()==head)||(continues&&v.onward()==cut.b))continue;
                int u=cost(0,v.input(),(d+2)%4),a=cost(1,v.onward(),d),b=cost(2,v.takeoff(),d);
                if(max({u,a,b})>=guide::unreachable)continue;
                best.emplace_back(u+a+b,v);
            }
        }
        size_t k=min<size_t>(best.size(),5);
        partial_sort(best.begin(),best.begin()+k,best.end());best.resize(k);
        return best;
    }
};

inline SupplyCut leafCut(const vector<SupplyCut>& cuts,int id,int count){
    auto first=ranges::find(cuts,id,&SupplyCut::track);
    if(count<1||cuts.end()-first<count)throw Blocked("invalid supply leaf");
    auto result=*first;
    for(int i=1;i<count;++i){
        if(first[i].circuit!=result.circuit||first[i].track!=result.next)throw Blocked("disconnected supply leaf");
        result.b=first[i].b;result.next=first[i].next;result.exit=first[i].exit;
    }
    return result;
}
inline void reserveBranches(const Problem& p,FactoryState& s,Board& b,const SupplyBranches& sites,ExitConflicts& conflicts){
    set<int> leaves;
    auto cuts=supplyCuts(p,s);
    size_t assigned=0;
    for(auto& c:s.circuits){
        SupplyPlan::Regions spans;
        for(int id:c.physicalStops())for(auto& [_,site]:forksAt(sites,id)){
            leafCut(cuts,id,site.count);
            auto [first,count]=projectLeaf(c,id,site.count);
            auto span=c.stations({first,-1,{},count});
            int last=*(ranges::find(c.physicalStops(),id)+site.count-1);
            leaves.insert(last);
            s.tracks.at(last).leaveOnTap=false;
            spans.push_back(move(span));
        }
        if(!spans.empty()&&SupplyPlan::intervals(c.tracks,spans,c.continues()).size()!=spans.size())
            throw Blocked("crossing supply branches");
        if(c.inletOwner<0)assigned+=spans.size();
    }
    if(assigned!=sites.size())throw Blocked("unknown supply station");
    b.reserve(p,s,&conflicts,leaves);
    if(conflicts.pendingOutlets())return;
    cuts=supplyCuts(p,s);
    for(auto& [_,v]:sites){
        auto cut=leafCut(cuts,v.track,v.count);
        auto& t=s.tracks[cut.track];
        if(!ForkGeometry{p,s,b,cut,t.start(),t.heading()}.fits(v))throw Blocked("splitter footprint",t.group,t.key);
        for(auto q:{v.trunk,v.leaf(),v.input(),v.onward(),v.takeoff()})b.wall[b.index(q)]=1;
    }
}

struct BranchWindow:FrozenWindow {
    bool backward;
    Point head,tail;
    int direction;
    BranchWindow(const Problem& problem,const FactoryState& source,const SupplyCut& window,
                 const MovableLeg& movable,bool reverse)
        :FrozenWindow(problem,source,window,movable),backward(reverse){
        const auto& t=s.tracks[cut.track];
        head=t.taps.front().p;tail=t.taps.back().p;direction=t.dir;
        if(reverse){swap(head,tail);direction=(direction+2)%4;}
        terminal(head,tail,direction);
        fixed.claim(cut.a);fixed.claim(cut.b);
    }
    ForkGeometry geometry()const{return {p,s,fixed,cut,head,direction,backward,release.job};}
    vector<pair<int,ForkSite>> proposals()const{return geometry().proposals();}
    // Negotiate three new connections and at most one displaced leg.
    // Unchanged belts, pipes, labels and underground resources stay locked.
    void apply(const ForkSite& v,FactoryState& next,Routing& routing,ChannelWork* work)const{
        if(v.count!=1||!geometry().fits(v))throw Blocked("splitter footprint");
        auto wall=fixed.wall;
        for(auto q:{v.trunk,v.leaf(),v.input(),v.onward(),v.takeoff()})wall[fixed.index(q)]=1;
        int grade=s.circuits[cut.circuit].tier;
        auto request=[&](Point a,int h,Point b,int end){
            return Request{fixed.index(a),h,fixed.index(b),end,grade,p.hw.count(),-1,0,0};
        };
        vector<Request> jobs{request(cut.a,cut.heading,v.input(),v.dir),
                        request(v.onward(),v.dir,cut.b,cut.exit),
                        request(v.takeoff(),v.dir,head,direction)};
        if(release.job>=0){
            auto& c=s.circuits[release.circuit];
            const auto& original=routing.legs.at(release.job).request.value();
            const auto& a=s.assets.at(c.path.at(release.begin));
            const auto& b=s.assets.at(c.path.at(release.end-1));
            if(original.a!=fixed.index(a.p)||original.b!=fixed.index(b.p)||original.end!=b.dir)
                throw Blocked("stale displaced belt endpoints");
            jobs.push_back(original);
        }
        int ends[4]{},stats[4]{};
        Congestion feedback;
        vector<Step> steps(4*fixed.n);
        int ok=routeChannels(fixed.w,fixed.n,wall.data(),locks.data(),int(locks.size()),
                 jobs.data(),int(jobs.size()),8,5+8*7,steps.data(),int(steps.size()),ends,stats,
                 &feedback,nullptr,nullptr,nullptr,p.hw.channels,nullptr,{},nullptr,work);
        require(ok!=-3,"branch channel solver resource error");
        if(ok<0)throw Blocked("priority outlet is inaccessible");
        strip(next,routing);
        auto& circuit=next.circuits[cut.circuit];
        auto append=[&](vector<int>& path,int job,int src,int dst){
            int begin=int(next.assets.size());
            const auto& key=job==3?next.circuits[release.circuit].key:circuit.key;
            if(int hits=feedback.contention.at(job))routing.contention[key]+=hits;
            for(int i=job?ends[job-1]:0;i<ends[job];++i){
                auto& step=steps[i];
                auto& name=p.hw.belts.at(step.level).type(step.kind);
                path.push_back(next.add(fixed.point(step.cell),name,step.dir,step.kind,key));
            }
            routing.legs.push_back({src,dst,begin,int(next.assets.size()),jobs.at(job)});
        };
        auto& belt=p.hw.belts.at(grade);
        vector<int> spine;
        append(spine,0,cut.previous,cut.track);
        int splitter=next.add(v.trunk,belt.splitter,v.dir,0,circuit.key);
        next.assets[splitter].branchSide=v.side;
        spine.push_back(splitter);
        append(spine,1,cut.track,cut.next);
        circuit.path.insert(circuit.path.begin()+cut.begin,spine.begin(),spine.end());
        auto& branch=circuit.branches.emplace_back(Branch{cut.track,splitter,{}});
        append(branch.path,2,-1,cut.track);
        auto& t=next.tracks[cut.track];
        if(backward)ranges::reverse(t.taps);
        t.dir=direction;t.leaveOnTap=false;
        for(Point q=head;q!=tail;){
            q=q+delta[direction];
            branch.path.push_back(next.add(q,belt.name,direction,0,t.key));
        }
        if(release.job>=0){
            vector<int> row;
            append(row,3,release.src,release.dst);
            auto& path=next.circuits[release.circuit].path;
            path.insert(path.begin()+release.begin,row.begin(),row.end());
        }
        next.shipments=solve_static({p,next}).shipments;
        routing.record(stats,feedback);
    }
};

// A different withdrawal, released obstacle or approach direction is
// a different routing problem. Offer one site per live problem before
// a second site on any. Never retain a board per candidate.
struct ForkQueue {
    const SupplyCut& cut;
    vector<MovableLeg> legs;
    struct Bid {int estimate;size_t leg;ForkSite site;};
    vector<Bid> bids;
    int probes=0;
    // After the first round, prefer more potential saving per probe.
    // Neither the old route's cost nor the guide is a feasibility test.
    bool ahead(const ForkQueue& other)const{
        return 1LL*cut.potential*(other.probes+1)>1LL*other.cut.potential*(probes+1);
    }
    template<class Visit>
    static void visit(const Problem& p,const FactoryState& s,const Routing& routing,
                      const vector<SupplyCut>& cuts,int budget,const ForkSite* fixed,Visit attempt){
        if(fixed){
            for(auto& cut:cuts)if(cut.track==fixed->track)
                for(auto& leg:obstructing(s,routing,cut))if(leg.job==fixed->release){
                    attempt(BranchWindow(p,s,cut,leg,fixed->reverse),*fixed);
                    return;
                }
            throw Blocked("unavailable splitter decision");
        }
        vector<ForkQueue> queues;
        size_t contexts=0;
        for(auto& cut:cuts){
            if(cut.potential<=0||int(queues.size())>=budget)break;
            auto& q=queues.emplace_back(cut,obstructing(s,routing,cut));
            contexts=max(contexts,2*q.legs.size());
        }
        for(size_t row=0;row<contexts;++row)for(auto& q:queues)if(row/2<q.legs.size()){
            try{
                BranchWindow window(p,s,q.cut,q.legs[row/2],row%2!=0);
                auto sites=window.proposals();
                if(sites.empty())continue;
                for(size_t i=1;i<sites.size();++i)
                    q.bids.push_back({sites[i].first,row/2,sites[i].second});
                ++q.probes;
                --budget;
                attempt(window,sites.front().second);
            }catch(const Blocked&){}
            if(!budget)return;
        }
        for(auto& q:queues)ranges::stable_sort(q.bids,greater<>(),&Bid::estimate);
        while(budget--){
            ForkQueue* best=nullptr;
            for(auto& q:queues)if(!q.bids.empty()&&(!best||q.ahead(*best)))best=&q;
            if(!best)break;
            auto& q=*best;
            auto bid=q.bids.back();
            q.bids.pop_back();
            ++q.probes;
            try{attempt(BranchWindow(p,s,q.cut,q.legs[bid.leg],bid.site.reverse),bid.site);}
            catch(const Blocked&){}
        }
    }
};
}
