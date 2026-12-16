#pragma once
#include "search/arrangement.hpp"
#include "routing/pressure.hpp"

namespace physical {

// Route owners refer to physical track ids. Changing one orientation moves
// both endpoints, so regenerate all requests and boundary choices together.
vector<int> affected(const RouteFeedback& fb){
    vector<int> tracks;
    auto add=[&](int job){
        auto [src,dst]=fb.links.at(job);
        if(src>=0)tracks.push_back(src);
        if(dst>=0)tracks.push_back(dst);
    };
    if(fb.failure.job>=0)add(fb.failure.job);
    for(int j:fb.failure.jobs)add(j);
    sort(tracks.begin(),tracks.end());
    tracks.erase(unique(tracks.begin(),tracks.end()),tracks.end());
    return tracks;
}

bool flip(Arrangement& plan,const Mapping& m,int id){
    if(id<0)return false;
    for(int i=0;i<int(m.banks.size());++i){
        auto& b=m.banks[i];
        if(id<int(b.tracks.size())){
            auto& t=b.tracks[id];
            if(t.mate>=0||t.dir<0||t.ordered||id>=32)return false;
            plan.floor.poses[i].reverse^=1u<<id;
            return true;
        }
        id-=int(b.tracks.size());
    }
    return false;
}

// Local edits start from a closed design. Reuse its order only while the
// partition itself still agrees with the new physical positions.
struct RoutePressure {
    struct Stop {int track,group,cost;};
    vector<Stop> stops;
    TransportDemand demand;
    int generation=0,version=0;
    void measure(const Problem& p,const Trial& trial,int round){
        generation=round;version=trial.s.version;
        stops.clear();
        const auto& s=trial.s;
        int total=0;
        for(auto& [key,hits]:trial.routed.contention){
            demand.at(key).conflicts=hits;
            total+=hits;
        }
        require(total==trial.routed.conflicts,"lost contention history");
        // Price only the inter-bank legs incident to this terminal. The
        // installed grade is known after equipment sizing. A shared pipe
        // tree has no directed legs and remains a single routing group.
        vector<int> incident(s.tracks.size());
        for(auto& leg:trial.routed.legs){
            int bill=0;
            for(int i=leg.begin;i<leg.end;++i)bill+=p.hw.prices.at(s.assets.at(i).name);
            if(leg.src>=0)incident[leg.src]+=bill;
            if(leg.dst>=0)incident[leg.dst]+=bill;
        }
        for(auto& c:s.circuits){
            int tree=0;
            if(c.fluid)for(int i:c.path)tree+=p.hw.prices.at(s.assets.at(i).name);
            for(int id:c.tracks)stops.push_back({id,s.tracks[id].group,tree+incident[id]});
        }
        ranges::stable_sort(stops,greater<>(),&Stop::cost);
    }
    static void rebind(Arrangement& d,const Mapping& m,mt19937& rng){
        auto state=d.bind(m);
        bool same=state.circuits.size()==d.chains.size();
        for(int j=0;same&&j<int(d.chains.size());++j)
            same=ranges::is_permutation(d.chains[j],state.circuits[j].tracks);
        if(!same)d.plan(m,rng,2);
    }
    static bool fits(const Floorplan& f,const Mapping& m,int id,Pose v){
        Point q=v.pos+m.banks[id].box(v.turn);
        if(v.pos.x<0||v.pos.y<0||q.x>f.width||q.y>f.height)return false;
        for(int j=0;j<int(f.poses.size());j++)if(j!=id){
            Point t=f.poses[j].pos,u=t+m.banks[j].box(f.poses[j].turn);
            if(v.pos.x<u.x&&v.pos.y<u.y&&q.x>t.x&&q.y>t.y)return false;
        }
        return true;
    }
    static vector<Pose> moves(const Arrangement& d,const Mapping& m,int id){
        auto& base=d.floor.poses[id];
        vector<Pose> choices;
        auto consider=[&](Pose v){if(fits(d.floor,m,id,v))choices.push_back(v);};
        for(int turn:{1,2,3})consider({base.pos,(base.turn+turn)%4,base.reverse});
        for(int step:{1,2})for(auto v:delta)consider({base.pos+v*step,base.turn,base.reverse});
        return choices;
    }
    static bool moveBank(Arrangement& d,const Mapping& m,int id,mt19937& rng){
        auto choices=moves(d,m,id);
        if(choices.empty())return false;
        d.floor.poses[id]=choices[rng()%choices.size()];
        rebind(d,m,rng);
        return true;
    }
    // Prefer a one-tile move away from a cut with repeated overuse.
    // The winning blocker need not be an endpoint of either blocked belt.
    static int openChannel(Floorplan& f,const Mapping& m,const vector<Point>& hot){
        int best=0,which=-1;
        Pose choice;
        for(int j=0;j<int(f.poses.size());j++){
            auto base=f.poses[j];
            Point box=m.banks[j].box(base.turn);
            auto penalty=[&](Point pos){
                int sum=0;
                for(auto q:hot){
                    Point near{clamp(q.x,pos.x,pos.x+box.x-1),clamp(q.y,pos.y,pos.y+box.y-1)};
                    sum+=max(0,3-distance(near,q));
                }
                return sum;
            };
            int before=penalty(base.pos);
            if(before<=best)continue;
            for(auto step:delta){
                auto v=base;v.pos=v.pos+step;
                int benefit=before-penalty(v.pos);
                if(benefit>best&&fits(f,m,j,v)){which=j;choice=v;best=benefit;}
            }
        }
        if(which>=0)f.poses[which]=choice;
        return which;
    }
    bool edit(Arrangement& d,const Mapping& m,mt19937& rng,bool move)const{
        if(stops.empty())return false;
        // Rank bias preserves a chance to change a cheap stop that obstructs
        // a costly neighbor. Re-evaluate the complete plant after the edit.
        size_t i=min(rng()%stops.size(),rng()%stops.size());
        for(size_t j=0;j<stops.size();++j){
            auto& v=stops[(i+j)%stops.size()];
            if(move?moveBank(d,m,v.group,rng):flip(d,m,v.track))return true;
        }
        return false;
    }
};

// One guided proposal competes with the ordinary placement. Save the RNG
// before scheduling so a blocked proposal never changes another start.
struct GuidedPlacement {
    Arrangement plan;
    mt19937 schedule;
    J evidence;
};
optional<GuidedPlacement> guidePlacement(const Arrangement& d,const Mapping& m,const RoutePressure& pressure,
                                         const vector<Floorplan>& alternatives,const mt19937& rng,int source){
    auto& demand=pressure.demand;
    if(demand.empty())return {};
    PlacementPressure estimate{m,demand};
    auto& pole=d.partition.powerPrototype;
    auto initial=estimate.project(d.floor,pole),best=initial;
    int tested=0;
    Floorplan chosen;
    string via;
    auto consider=[&](const Floorplan& f,const char* method){
        ++tested;
        auto rating=estimate.project(f,pole);
        if(rating.total()+eps<best.total()){
            chosen=f;best=rating;via=method;
        }
    };
    for(auto& f:alternatives)consider(f,"anneal");
    // Probe shifts and turns first at banks carrying either a historically
    // contested connection or a cut with very little transport headroom.
    vector<pair<double,int>> priority;
    for(int i=0;i<int(m.banks.size());++i){
        double rank=0;
        for(auto& t:m.banks[i].tracks)if(auto it=demand.find(t.key);it!=demand.end()){
            auto& q=it->second;
            rank=max(rank,q.peak+q.conflicts/(q.conflicts+double(q.circuits)));
        }
        priority.emplace_back(-rank,i);
    }
    ranges::sort(priority);
    auto f=d.floor;
    for(int k=0;k<min(6,int(priority.size()));++k){
        int id=priority[k].second;
        for(auto pose:RoutePressure::moves(d,m,id)){
            f.poses[id]=pose;
            consider(f,"local");
        }
        f.poses[id]=d.floor.poses[id];
    }
    if(via.empty())return {};
    int conflicts=0;
    double peak=0;
    for(auto& [_,t]:demand){conflicts+=t.conflicts;peak=max(peak,t.peak);}
    int moves=0;
    for(int i=0;i<int(chosen.poses.size());++i)if(chosen.poses[i]!=d.floor.poses[i])++moves;
    GuidedPlacement proposal{d,rng,{{"reference",source},{"source",via},{"tested",tested},
        {"measured_generation",pressure.generation},{"measured_version",pressure.version},
        {"moved",moves},{"nets",demand.size()},{"conflicts",conflicts},{"peak",peak},
        {"before",initial.trace()},{"after",best.trace()}}};
    proposal.plan.floor=move(chosen);
    return proposal;
}

// Independent of position, rotation and bank numbering. Direct transfers
// are part of the partition even when the set of colocated machines agrees.
string grouping(const Mapping& m){
    vector<int> owner(m.p.owner.size(),-1);
    vector<tuple<string,int,int,double,string,int,Point,Point,Point,Point>> edges;
    for(auto& b:m.banks){
        int first=INT_MAX;
        for(auto& [id,_]:b.devices)first=min(first,id);
        for(auto& [id,_]:b.devices)owner[id]=first;
        for(auto& link:b.direct){
            auto& f=link.flow;
            auto& arm=b.assets.at(link.arm);
            edges.emplace_back(f.key,f.from,f.to,f.rate,arm.name,arm.stack,arm.p,arm.pickup(m.p.hw),arm.drop(m.p.hw),arm.stroke.bias);
        }
    }
    string key;
    for(int i=0;i<int(owner.size());++i){
        require(owner[i]>=0,"missing machine after remapping");
        key+=to_string(owner[i]);
        key+=',';
    }
    ranges::sort(edges);
    ostringstream all;
    all<<key<<hexfloat;
    for(auto& [k,from,to,q,type,hand,base,pick,drop,bias]:edges){
        all<<'/'<<k.size()<<':'<<k<<'/'<<from<<'/'<<to<<'/'<<q<<'/'<<type.size()<<':'<<type<<'/'<<hand;
        for(auto a:{base,pick,drop,bias})all<<'/'<<a.x<<','<<a.y;
    }
    return all.str();
}

struct FitResult {
    Arrangement plan;
    J metrics;
    Score score;
    RoutePressure pressure;
    vector<ForkSite> forks;
    optional<Point> powerEntry;
};
// Rank a closed batch against the same two ideals used for delivery.
// The minima are taken only within the requested shape and inlet class.
const FitResult& recommend(const vector<FitResult>& points,const Settings& cfg){
    auto preference=[&](auto& v){return cfg.preference(v.metrics);};
    auto best=preference(*ranges::min_element(points,{},preference));
    vector<const FitResult*> pool;
    vector<fcc::economy::Candidate> options;
    for(auto& v:points)if(preference(v)==best){
        pool.push_back(&v);
        auto& s=v.score;
        options.push_back({s.bodyArea,s.effort,s.area,s.beacons});
    }
    return *pool[fcc::economy::select(options).winner];
}
// The observer is borrowed for one synchronous DLL call. Multiple islands
// may notify concurrently. A stopped host cancels all islands at a trial boundary.
struct SearchObserver {
    int (*notify)(const void*,int,int) noexcept=nullptr;
    const void* context=nullptr;
    int batches=0;
    void update(bool finishedBatch)const{
        if(notify&&!notify(context,finishedBatch,batches))throw runtime_error("search cancelled");
    }
};
// Per-island state stays inside one job. No previous blueprint is consulted.
// Bank geometry and demand are immutable for the lifetime of Problem.
struct FitWorkspace : SearchWork {
    SearchObserver observer;
    mt19937 edits;
    DirectSites::Cache sites;
    map<tuple<int,bool,int,Partition>,Mapping> banks;
    int mappings=0,preparations=0,parents=0;
    bool restart=false;
    // Update at batch boundaries only. Nondominated parents on the same
    // island are available before the deterministic whole-job merge.
    vector<FitResult> front;
    void offer(const Settings& cfg,const FitResult& r){
        auto dominates=[&](const FitResult& a,const FitResult& b){
            auto x=cfg.preference(a.metrics),y=cfg.preference(b.metrics);
            if(x!=y)return x<y;
            return a.score.effort.comparable(b.score.effort)&&a.score.bodyArea<=b.score.bodyArea&&
                   a.score.effort.us<=b.score.effort.us&&a.score<=b.score;
        };
        for(auto& v:front)if(dominates(v,r))return;
        erase_if(front,[&](auto& v){return dominates(r,v);});
        auto pos=ranges::lower_bound(front,r.score,{},&FitResult::score);
        front.insert(pos,r);
    }
    const Mapping* lastMap=nullptr;
    Arrangement previous;
    FactoryState prepared;

    const Mapping& rows(const Problem& p,int depth,bool opposed,int gap=2,const Partition& choice={}){
        ++mappings;
        auto key=choice;
        // Reserving a different pole does not change the row geometry
        // until a row acquires service strips for that pole's reach.
        if(key.spaced.empty())key.powerPrototype.clear();
        return banks.try_emplace(tuple{depth,opposed,gap,key},p,depth,opposed,gap,key,&sites).first->second;
    }
    void prepare(const Arrangement& d,const Mapping& m,Trial& trial,int version){
        // Effort changes the router only. Any geometry, assignment or port
        // change invalidates the pre-route resource and shipment accounting.
        if(lastMap==&m&&previous.variant==d.variant&&previous.floor.width==d.floor.width&&
           previous.floor.height==d.floor.height&&previous.floor.poses==d.floor.poses&&previous.chains==d.chains){
            trial.s=prepared;
            trial.s.powerPrototype=d.partition.powerPrototype;
            trial.s.version=version;
            ++preparations;
        }else{
            d.prepare(m,trial,version);
            lastMap=&m;
            previous=d;
            prepared=trial.s;
        }
    }
    J statistics()const{
        return {{"bank_lookups",mappings},{"bank_builds",banks.size()},
                {"prepared_hits",preparations},{"parent_hits",parents},
                {"routes",channels.routed},{"route_hits",channels.reused},
                {"guide_jobs",guideJobs},{"guide_prunes",guidePrunes},
                {"worker_us",micros(worker)},{"placement_us",micros(placement)},{"pipes_us",micros(pipe)},
                {"guide_us",micros(guide)},{"detail_us",micros(detail)},{"equipment_us",micros(equipment)},
                {"power_us",micros(power)},{"review_us",micros(review)},
                {"epochs",channels.epochs},{"polished",channels.polished},{"bounded",channels.skipped}};
    }
};

bool trim(Arrangement& d,const Mapping& m,int edge){
    auto& f=d.floor;
    int w=f.width-(edge%2),h=f.height-(1-edge%2);
    for(int i=0;i<int(m.banks.size());++i){
        auto& pose=f.poses[i];
        auto b=m.banks[i].box(pose.turn);
        pose.pos=pose.pos-Point{edge==3,edge==0};
        // Only the occupied port rows need edge space. reserve() checks the
        // actual inlets, outlets and power anchor on the shrunken site.
        if(pose.pos.x<0||pose.pos.y<0||pose.pos.x+b.x>w||pose.pos.y+b.y>h)return false;
    }
    f.width=w;f.height=h;
    return true;
}

// Remove one site row or column even when an end bank touches it. Push
// the affected banks inward by one tile and propagate contact until the
// first free gap. Routing and power are rebuilt from the new positions.
bool packEdge(Arrangement& d,const Mapping& m,int edge,int reserve){
    auto& f=d.floor;
    int n=int(m.banks.size());
    vector<Point> ext(n);
    vector<int> wave;
    vector<bool> pushed(n);
    Point inward=delta[(edge+2)%4];
    auto advance=[&](int i){
        pushed[i]=true;
        wave.push_back(i);
        f.poses[i].pos=f.poses[i].pos+inward;
    };
    for(int i=0;i<n;++i){
        auto& r=f.poses[i];
        ext[i]=m.banks[i].box(r.turn);
        Point lo=r.pos,hi=lo+ext[i];
        int gap=array{lo.y,f.width-hi.x,f.height-hi.y,lo.x}[edge];
        if(gap<=reserve)advance(i);
    }
    for(size_t k=0;k<wave.size();++k){
        int i=wave[k];
        Point a=f.poses[i].pos,b=a+ext[i];
        for(int j=0;j<n;++j)if(!pushed[j]){
            Point u=f.poses[j].pos,v=u+ext[j];
            if(a.x<v.x&&a.y<v.y&&b.x>u.x&&b.y>u.y)advance(j);
        }
    }
    return !wave.empty()&&int(wave.size())<n&&trim(d,m,edge);
}

// Size the search window from mapped footprints, the I/O strips, and
// routing whitespace. The contract only clips the proposed site.
int siteBudget(const Mapping& m,int cells,int starts,double ratio,int limit){
    int rows=0,outputs=0;
    for(auto& [key,q]:m.p.boundary){
        rows+=q>eps;
        outputs+=m.p.outgoing(key)>eps;
    }
    int terminals=0;
    for(auto& b:m.banks)terminals+=int(b.tracks.size());
    // Explore denser and roomier packings on independent placement attempts.
    double slack=array{.18,.30,.10,.42}[(starts-1)%4];
    // Product chests occupy the original output aisles. Budget an approach,
    // a corner and an exit for each remaining supply terminal.
    double aisle=m.p.inventory?3.*terminals:0.;
    int tankPitch=m.p.hw.tank.size+2;
    double body=cells+max(cells*slack,aisle)+m.p.reserves.size()*tankPitch*tankPitch;
    int width=int(ceil(sqrt(body*ratio)))+(m.p.inventory?4:6);
    int height=max(int(ceil(sqrt(body/ratio))),max(rows,outputs))+2;
    return min(limit,width*height);
}

// Reopen one physical choice at a time. Rebuilding the mapping from machine
// identities also recomputes direct-arm loads, shared tracks and flow cuts.
string changeGrouping(Arrangement& d,const Mapping& m,const RoutePressure& pressure,int phase){
    vector<int> order;
    vector<bool> seen(m.banks.size());
    for(auto& stop:pressure.stops)if(!seen[stop.group]){
        seen[stop.group]=true;
        order.push_back(stop.group);
    }
    for(int i=0;i<int(m.banks.size());i++)if(!seen[i])order.push_back(i);
    if(m.p.hw.adjustable&&phase%2==1){
        for(int id:order)if(!m.banks[id].devices.empty()){
            auto& row=m.p.module(m.banks[id].devices.front().first);
            if(row.pins.size()<2||row.pins.size()>3||!row.sockets.empty()||!row.draw.empty())continue;
            if(d.partition.gathered.erase(row.first))return "separate arm faces";
            d.partition.gathered.insert(row.first);return "gather arm faces";
        }
    }
    for(int k=0;k<4;k++)switch((phase+k)%4){
        case 0:
            for(int id:order){
                int cut=m.splitDevice(id);
                if(cut>=0&&d.partition.cuts.insert(cut).second)return "split row";
            }
            break;
        case 1:
            if(!d.partition.cuts.empty()){
                d.partition.cuts.erase(d.partition.cuts.begin());
                return "merge row";
            }
            if(m.p.inventory){
                d.gap=d.gap?0:1;
                return d.gap?"separate supplies":"share supplies";
            }
            break;
        case 2:
            if(!d.partition.released.empty()){
                d.partition.released.clear();
                return "bind direct";
            }
            for(int id:order)if(!m.banks[id].direct.empty()){
                int consumer=m.banks[id].direct.front().flow.to;
                d.partition.released.insert(m.p.module(consumer).first);
                return "release direct";
            }
            break;
        case 3:
            if(ranges::any_of(m.graph.rows,[](auto& r){return r.devices.size()>1;})){
                d.opposed=!d.opposed;
                d.depth=d.depth==m.p.limit?max(1,d.depth/2):m.p.limit;
                return "repack rows";
            }
            break;
    }
    return {};
}

// A compact placement can fit the outline and still leave the factory
// concentrated against one edge. Use the measured non-production margin
// to set the nearest useful span. Spread rows without reversing any pair.
bool spreadRows(Arrangement& next,const vector<FitResult>& feasible,FitWorkspace& cache,
                const Problem& p,double ratio,int limit,int clearance){
    // Reuse the measured margin when a new inlet or route fell short.
    auto& source=feasible.back().plan.alignInlet?feasible.back():
                 *ranges::min_element(feasible,{},&FitResult::score);
    auto& box=source.metrics.at("material_span");
    int w=box.at(0),h=box.at(1);
    auto& plan=source.plan;
    auto f=plan.floor;
    bool vertical=w>ratio*h;
    int cross=vertical?f.width:f.height;
    double target=vertical?cross/ratio:cross*ratio;
    int& length=vertical?f.height:f.width;
    int used=vertical?h:w;
    int lower=int(ceil(target/1.15-eps)),upper=min(limit/cross,int(floor(target*1.15+eps)));
    if(lower>upper||length>upper||used>=lower)return false;
    length=min(upper,lower+length-used);
    auto& m=cache.rows(p,plan.depth,plan.opposed,plan.gap,plan.partition);
    int lo=length,hi=0,last=0;
    auto axis=[vertical](Point q){return vertical?q.y:q.x;};
    for(int i=0;i<int(m.banks.size());++i){
        auto& a=f.poses[i];
        int k=axis(a.pos);
        lo=min(lo,k);last=max(last,k);
        hi=max(hi,k+axis(m.banks[i].box(a.turn)));
    }
    bool align=vertical&&lo==last&&ranges::any_of(p.boundary,[](auto& pair){return pair.second>0;});
    // One aligned bank may also need space on its far side for
    // take-off pipes, or for powered circuits after routing.
    if(clearance&&(!align||clearance>2))return false;
    if(align)length=min(upper,max(length,lower+p.hw.supply(plan.partition.powerPrototype).front().size)+clearance);
    int space=length-(hi-lo)-clearance;
    if(space<0)return false;
    for(auto& a:f.poses){
        int& pos=vertical?a.pos.y:a.pos.x;
        int offset=last==lo?space:int(round(double(pos-lo)*space/(last-lo)));
        pos+=offset-lo;
    }
    if(align==plan.alignInlet&&f.width==plan.floor.width&&f.height==plan.floor.height&&
       f.poses==plan.floor.poses)return false;
    next=plan;
    next.alignInlet=align;
    next.floor=move(f);
    return true;
}

// Each neighborhood closes separately. Visits, including a second
// frontier endpoint, share the same per-generation budget and deduplication.
void refine(const Problem& p,const Settings& cfg,int limit,int island,int generation,FitWorkspace& cache,
            const FitResult* parent,int& version,set<string>& seen,Batch& result,bool lastBranch,bool varyCover=false){
    const int first=version;
    bool explored=first!=0,repriced=false,repacked=false;
    int clearance=0;
    vector<FitResult> feasible;
    enum class Reason { Congestion, Power, Fluid, Exit };
    struct Repair {Arrangement plan;int moved=-1;Reason reason=Reason::Congestion;int origin=-1;};
    vector<Repair> repairs;
    optional<Repair> powerRepair;
    optional<Arrangement> regroup;
    optional<Arrangement> leader;
    int starts=0,nextEdge=0,extra=0,compression=0;
    // The base seed is also the first layout. Separate subsequent streams:
    // offsetting the base by one must not repeat the previous run's other starts.
    constexpr unsigned stride=0x9e3779b9u;
    unsigned seed=unsigned(cfg.seed)+stride*unsigned(island+64*generation);
    auto& edits=cache.edits;
    edits.seed(seed+7117u);
    string pending;
    set<pair<string,int>> splitAttempts;
    auto log=[&](string phase){
        return J{{"generation",generation},{"island",island},{"version",version},
                 {"phase",phase},{"sample",feasible.size()},{"branch",int(first!=0)}};
    };
    optional<GuidedPlacement> guided;
    bool guidedTried=false;
    int gridProbes=0;
    auto prototypes=p.hw.powerOptions();
    size_t nextPrototype=0;
    optional<Arrangement> powerOrigin;
    int originBill=0;
    bool pruned=false;
    int bestConflict=INT_MAX;
    int leaderArea=INT_MAX;
    fcc::economy::Effort leaderCost;
    RoutePressure pressure;
    auto complete=[&](){
        for(auto& r:feasible){
            cache.offer(cfg,r);
            J event=log("validated");event["samples"]=feasible.size();
            event.update(r.metrics);event["reviewed_version"]=r.metrics.at("version");
            event["version"]=version;
            auto& plan=r.plan;
            r.metrics["grouping"]=grouping(cache.rows(p,plan.depth,plan.opposed,plan.gap,plan.partition));
            auto physical=plan.decisions();
            if(!r.forks.empty())physical["forks"]=r.forks;
            if(r.powerEntry)physical["power_entry"]=*r.powerEntry;
            result.closed.push_back({r.score,move(r.metrics),move(physical)});
            result.events.push_back(move(event));
        }
    };
    enum class Start { None, Fresh, Remap, Dense };
    while(version<cfg.passes){
        Timer placing(&cache.placement);
        int exitOrigin=-1;
        Arrangement d;
        Start start=Start::None;
        bool shrinking=false,anchor=false,local=false,relocate=false,packed=false,price=false;
        bool probing=false,fromPressure=false;
        int previousBill=0,goal=0;
        int reorder=0,opened=-1;
        unsigned source=seed;
        if(regroup){
            d=move(*regroup);regroup.reset();
            start=Start::Remap;
            // A repair belongs to this input proposal. It must neither
            // skip an independent start nor change its mapping parameters.
            starts=max(1,starts);
            source+=stride*unsigned(starts-1)*(64*33);
        }else if(!repairs.empty()||(!leader&&starts>=cfg.samples&&powerRepair)){
            if(repairs.empty()){
                repairs.push_back(move(*powerRepair));powerRepair.reset();
            }
            auto repair=move(repairs.back());repairs.pop_back();
            opened=repair.moved;
            d=move(repair.plan);
            if(repair.reason==Reason::Exit){pending="reverse blocked exits";exitOrigin=repair.origin;}
            else if(repair.reason==Reason::Fluid)pending="rotate fluid row";
            else if(repair.reason==Reason::Power)pending=opened>=0?"relieve power gap":
                d.grid==GridPolicy::Cover?"cover loads":"reserve grid";
            else pending=opened<0?"reverse congested port":"open channel";
        }else if(leader){
            // Close a finite neighborhood: shrink each of the four sides until
            // no single edge can move in. Every accepted shrink restarts it.
            auto& m=cache.rows(p,leader->depth,leader->opposed,leader->gap,leader->partition);
            auto pushEdge=[&](){
                // Probe each edge at three depths through the inlet
                // margin. Rotate the first edge across outer rounds.
                while(compression<12){
                    int i=compression++;
                    int edge=(generation+i)%4;
                    d=*leader;
                    if(packEdge(d,m,edge,i/4)&&!seen.contains(d.decisions().dump())){
                        packed=shrinking=true;
                        pending="push edge "+to_string(edge);
                        break;
                    }
                }
            };
            while(nextEdge<4){
                d=*leader;
                int edge=nextEdge++;
                if(cfg.aspect){
                    bool wide=d.floor.width>d.floor.height*cfg.aspect;
                    edge=(wide?array{1,3,0,2}:array{0,2,1,3})[edge];
                }
                pending="trim "+to_string(edge);
                if(trim(d,m,edge)){shrinking=true;break;}
            }
            if(!shrinking&&feasible.size()>=size_t(cfg.samples)){
                bool missed=cfg.aspect&&ranges::none_of(feasible,[&](auto& v){return !cfg.band(v.metrics);});
                // A suitable outline can be repacked even if the material
                // network in it still needs to reach the requested span.
                bool reshape=missed&&ranges::none_of(feasible,[&](auto& v){return !cfg.band(v.metrics,true);});
                if(!explored&&cfg.feedback&&(parent||reshape)){
                    explored=true;
                    // A different frontier point may have room to open a
                    // tightly packed row. Never accept the old point again.
                    const FitResult* origin=parent?&cache.front[(generation-1+island)%cache.front.size()]:nullptr;
                    d=origin?origin->plan:*leader;
                    d.pruneGrid=false;
                    auto& base=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    auto& focus=origin?origin->pressure:pressure;
                    string action=changeGrouping(d,base,focus,reshape?0:generation-1+island);
                    if(!action.empty()){
                        pending=action;
                        regroup=move(d);
                        continue;
                    }
                }
                // Reprice a checked layout with identical poses and
                // topology. Record the whole bill after sizing and power.
                auto& candidate=recommend(feasible,cfg);
                const Arrangement* focus=&candidate.plan;
                previousBill=candidate.score.bill;
                if(cfg.feedback&&!repriced&&!focus->exchange){
                    repriced=price=true;
                    d=*focus;d.exchange=true;
                    pending="joint reroute";
                }else if(cfg.feedback&&missed&&generation==cfg.rounds&&
                         ranges::none_of(cache.front,[&](auto& v){return !cfg.band(v.metrics);})&&
                         spreadRows(d,feasible,cache,p,cfg.aspect,limit,clearance)){
                    ++clearance;
                    pending="spread material";
                }else if(cfg.feedback&&!repacked&&(reshape||!generation)){
                    // Reopen the floorplan after closure. Both the first
                    // layout and any successful tighter pack survive.
                    repacked=true;
                    d=Arrangement{};
                    if(reshape){
                        start=Start::Fresh;
                        starts=max(starts,1);
                        source+=stride*unsigned(starts++)*(64*33);
                        pending="reshape";
                    }else{
                        start=Start::Dense;
                        if(cfg.aspect)goal=focus->floor.area();
                        starts=1;
                        pending="dense packing";
                    }
                }else if(generation==cfg.rounds&&powerRepair){
                    // Coverage repairs get the first free trial after the
                    // required material neighborhood closes. A cheaper pole
                    // alone must not displace a geometric sample.
                    auto& fix=*powerRepair;
                    if(fix.plan.floor.area()<=focus->floor.area())
                        repairs.push_back(move(fix));
                    powerRepair.reset();
                    continue;
                }else if(lastBranch&&parent&&cfg.feedback&&generation==cfg.rounds&&
                         leaderArea>=parent->score.bodyArea&&compression<12){
                    // A different powered route changes which local move
                    // succeeds. Do not abandon all remaining edge pushes
                    // merely because two equal-area moves were feasible.
                    pushEdge();
                    if(!packed)continue;
                }else if(cfg.feedback&&(lastBranch||generation==cfg.rounds)){
                    // Try cover and reservation after the terminal routing
                    // proposals. A leaner grid can also become a parent for
                    // the next round after both primary branches have closed.
                    auto best=&recommend(feasible,cfg);
                    d=best->plan;
                    previousBill=best->score.bill;
                    // Keep room for the original terminal grid probes.
                    int remaining=1+int(prototypes.size())+(generation==cfg.rounds?2:0);
                    if(lastBranch&&!guidedTried&&version+remaining<cfg.passes){
                        guidedTried=true;
                        if(!guided){
                            auto& rows=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                            guided=guidePlacement(d,rows,best->pressure,{},edits,best->metrics.at("version"));
                        }
                        if(!guided)continue;
                        d=move(guided->plan);
                        d.pruneGrid=false;
                        pending="place from pressure";
                        previousBill=0;
                        fromPressure=probing=true;
                    }else if(best->metrics.at("power").at("poles")==1){complete();return;}
                    else if(generation==cfg.rounds&&gridProbes<2){
                        d.grid=gridProbes++?GridPolicy::Reserve:GridPolicy::Cover;
                        pending=d.grid==GridPolicy::Cover?"cover loads":"reserve grid";
                    }else if(lastBranch&&nextPrototype<prototypes.size()&&version+1<cfg.passes){
                        // Keep the mixed installation in the archive. Use the
                        // same geometry for all alternative power reservations.
                        // Only rows that already require a service strip need
                        // to move when the spacing or footprint changes.
                        if(!powerOrigin){
                            powerOrigin=d;originBill=previousBill;
                            // Reopen the full catalog on a parent that chose
                            // one type. Do not lock its children to this grid.
                            if(!d.partition.powerPrototype.empty())prototypes.emplace_back();
                        }
                        d=*powerOrigin;
                        d.partition.powerPrototype=prototypes[nextPrototype++];
                        d.grid=GridPolicy::Reserve;
                        d.pruneGrid=false;
                        previousBill=originBill;
                        probing=true;
                        pending="reserve prototype";
                        if(!d.partition.spaced.empty()){
                            start=Start::Remap;
                            starts=max(1,starts);
                            pending="repack power strips";
                        }
                    }else if(lastBranch&&!pruned&&!d.pruneGrid){
                        pruned=true;
                        d.pruneGrid=true;
                        pending="prune grid";
                    }else{
                        complete();return;
                    }
                    if(seen.contains(d.decisions().dump()))continue;
                }else{
                    complete();return;
                }
            }else if(!shrinking){
                d=*leader;
                if(parent&&cfg.feedback&&extra%3==0){
                    pushEdge();
                    if(!packed)d=*leader;
                }
                if(!packed&&parent&&cfg.feedback&&extra%5!=4){
                    local=true;relocate=extra%2==0;
                    pending=relocate?"relocate costly stop":"reverse costly port";
                }else if(!packed){
                    pending="alternative routing";
                    d.effort=5+extra%8;
                    if(extra>=8){
                        d.variant=int(edits()%2);
                        reorder=2+int(edits()%17);
                    }
                }
                ++extra;
                if(!local&&!reorder&&seen.contains(d.decisions().dump())){
                    if(extra>cfg.passes+8)break;
                    continue;
                }
            }
        }else if(parent&&version==first){
            d=parent->plan;
            pending=first?"measure alternate parent":"measure closed parent";
            anchor=true;
        }else{
            start=Start::Fresh;pending=varyCover?"alternate beacon cover":"map and place";
            source+=stride*unsigned(starts++)*(64*33);
        }
        bool init=start!=Start::None;
        ++version;
        cache.observer.update(false);
        J event=log("screened");
        event["request"]=pending;
        if(exitOrigin>=0)event["repair_of"]=exitOrigin;
        if(!d.partition.powerPrototype.empty())event["power_prototype"]=d.partition.powerPrototype;
        if(fromPressure)event["placement_pressure"]=move(guided->evidence);
        RouteFeedback fb;
        Trial trial;
        try{
            mt19937 rng(source);
            if(init)event["seed"]=source;
            if(start==Start::Fresh||start==Start::Dense){
                d.batchInputs=!p.bounded.empty();
                unsigned draw=rng();
                int span=p.limit/4+1;
                d.depth=p.centralized&&starts==1?p.limit:p.limit-int(draw%span);
                if(cfg.aspect){
                    // Row length changes the available shapes before any
                    // rotation. Spread independent starts across the full range.
                    int cut=(island+starts-1)%4;
                    d.depth=max(1,(p.limit*(4-cut)+3)/4);
                }
                d.opposed=starts%4!=0;
                d.partition.beaconRows=!p.beacons.empty()&&d.opposed&&(((island+generation)%2==0)!=varyCover);
                d.partition.balanced=p.hw.adjustable?(start==Start::Dense||island%2==1||starts>1):(start==Start::Dense&&island%2==1);
                if(p.hw.adjustable&&(start==Start::Dense||island%2==1||starts%3==2)){
                    for(auto& row:p.modules)if(row.pins.size()>=2&&row.pins.size()<=min(size_t(3),size_t(row.size))&&
                        row.draw.empty()&&ranges::none_of(row.pins,[](auto& pin){return pin.fluid;}))
                        d.partition.gathered.insert(row.first);
                }
                d.partition.tailQuota=p.quota&&p.pace==1&&starts%2==1;
                auto& rows=cache.rows(p,d.depth,d.opposed,2,d.partition);
                int reserved=0;
                for(auto& b:rows.banks)reserved+=b.size.x*b.size.y;
                // Preserve both end clearances while at least one sixth of
                // the site remains for interconnect. Release one under pressure.
                d.gap=(6*reserved>5*limit|| (p.inventory&&starts%2==1))?1:2;
                if(p.inventory&&starts%3==1)d.gap=0;
                if(start==Start::Dense)d.gap=p.inventory?0:1;
            }
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            event["groups"]=m.banks.size();
            if(d.partition.beaconRows)event["beacon_rows"]=true;
            if(!d.partition.gathered.empty())event["gathered"]=d.partition.gathered.size();
            if(opened>=0)event["moved"]=opened;
            if(packed||opened>=0)RoutePressure::rebind(d,m,edits);
            if(local&&!pressure.edit(d,m,edits,relocate))throw Blocked("no local move");
            if(init){
                Floorplanner place(m);
                int cells=0;
                for(auto& b:m.banks)cells+=b.size.x*b.size.y;
                if(cells>300000)throw Blocked("routing grid size");
                double ratio=cfg.aspect?cfg.aspect:.7+(rng()%120)*.01;
                int budget=siteBudget(m,cells,starts,ratio,limit);
                if(start==Start::Dense){
                    // Retain the best observed shaped outline as the target
                    // for the next packing. Free outlines need no extra slack.
                    budget=max(cells,goal);
                }else if(cfg.aspect){
                    // Small integral packings may need one extra bank row.
                    double across=sqrt(double(m.banks.size()));
                    budget=min(limit,budget+int(ceil(cells/max(2.,across))));
                }
                event["reserved"]=cells;
                event["site_budget"]=budget;
                vector<Floorplan> alternatives;
                bool guide=lastBranch&&!probing&&!guidedTried&&!guided&&cfg.feedback&&
                           !pressure.demand.empty()&&version+1<cfg.passes;
                d.floor=place.generate(rng,budget,ratio,cfg.aspect>0,guide?&alternatives:nullptr);
                d.variant=int(rng()%2);
                d.effort=d.variant?5:2;
                if(guide&&d.floor.area()<=300000)
                    guided=guidePlacement(d,m,pressure,alternatives,rng,version);
            }
            event["area"]=d.floor.area();
            if(d.floor.area()>300000)throw Blocked("routing grid size");
            if(init)d.plan(m,rng,6);
            if(fromPressure)d.plan(m,guided->schedule,6);
            if(reorder)d.plan(m,edits,reorder);
            if(!seen.insert(d.decisions().dump()).second)throw Blocked("duplicate arrangement");
            if(anchor){
                // The predecessor is a closed, independently checked sample
                // from this same island. Never count it as a new candidate.
                event.update(parent->metrics);
                event["generation"]=generation;event["version"]=version;
                // Compare changes to the same unpruned installation before
                // independently simplifying the winner's new copper tree.
                d.pruneGrid=false;
                seen.insert(d.decisions().dump());
                leader=d;
                leaderCost=parent->score.effort;leaderArea=parent->score.bodyArea;
                if(cfg.feedback)pressure=parent->pressure;
                ++cache.parents;
                result.events.push_back(move(event));
                continue;
            }
            cache.prepare(d,m,trial,version);
            placing.stop();
            d.realize(p,trial,fb,&cache,price?&cfg:nullptr);
            if(pending=="prune grid"&&!trial.grid.removed){
                event["phase"]="unchanged";
                result.events.push_back(move(event));
                continue;
            }
            if(cfg.feedback)compactEntry(p,trial);
            RoutePressure measured;
            auto metrics=check(p,trial,&cache,cfg.feedback?&measured.demand:nullptr);
            metrics["island"]=island;metrics["generation"]=generation;metrics["version"]=version;
            metrics["direct"]=trial.s.direct.size();metrics["groups"]=m.banks.size();
            if(d.grid!=GridPolicy::Local)
                metrics["power"]["policy"]=d.grid==GridPolicy::Reserve?"reserve":"cover";
            if(previousBill&&(probing||pending=="cover loads"||pending=="reserve grid"||pending=="prune grid"))
                metrics["power"]["total_saving"]=previousBill-trial.value.bill;
            if(d.exchange&&price)metrics["reroute_saving"]=previousBill-trial.value.bill;
            auto& eq=trial.sizing;
            metrics["sizing"]={{"belts",eq.belts},{"underground_pairs",eq.pairs},
                               {"arms",eq.arms},{"stacks",eq.stacks},{"saving",eq.saving}};
            metrics["routing_rounds"]=trial.routed.rounds;
            metrics["conflicts"]=trial.routed.conflicts;
            metrics["dual_stops"]=count_if(trial.s.tracks.begin(),trial.s.tracks.end(),
                [](auto& t){return t.mate>=0;})/2;
            event.update(metrics);
            if(cfg.feedback)measured.measure(p,trial,generation);
            if(trial.value.bodyArea>limit){
                event["phase"]="blocked";event["error"]="body area";event["limit"]=limit;
            }
            if(!probing&&!d.pruneGrid&&(!leader||(init&&repacked)||trial.value.bodyArea<leaderArea||
               (trial.value.bodyArea==leaderArea&&(d.floor.area()<leader->floor.area()||
                  (d.floor.area()==leader->floor.area()&&trial.value.effort.cheaper(leaderCost)))))){
                if(!leader||(init&&repacked)||trial.value.bodyArea<leaderArea)compression=0;
                if(init&&repacked)repriced=false;
                leader=d;
                leaderCost=trial.value.effort;leaderArea=trial.value.bodyArea;
                if(cfg.feedback)pressure=measured;
                nextEdge=0;
                repairs.clear();
            }
            // An over-limit installation can guide a trim above, but must
            // never count towards the samples needed to close this branch.
            if(trial.value.bodyArea<=limit)
                feasible.push_back({move(d),move(metrics),trial.value,move(measured),move(trial.forks.sites),trial.powerEntry});
        }catch(const Blocked& e){
            event["phase"]="blocked";event["error"]=e.what();event["net"]=e.net;
            if(!fb.links.empty())event["routed"]=true;
            if(e.requiredRate>0){
                event["required_rate"]=e.requiredRate;
                event["available_rate"]=e.availableRate;
            }
            if(init&&e.release>=0&&d.partition.released.insert(e.release).second){
                // A failed component has no floorplan to perturb. Reopen
                // its entire demand in the next mapping, including every
                // contributor. Keep all other direct allocations intact.
                event["release"]=e.release;
                pending="repartition direct component";
                regroup=move(d);
                result.events.push_back(move(event));
                continue;
            }
            if(probing){
                if(trial.grid.gap)event["power_gap"]=*trial.grid.gap;
                result.events.push_back(move(event));
                continue;
            }
            if(cfg.feedback&&e.group>=0&&string_view(e.what())=="fluid outlet contact"&&
               (init||shrinking)&&opened<0){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                event["outlet_group"]=e.group;
                for(int shift:{2,3,1}){
                    auto next=d;
                    auto& pose=next.floor.poses.at(e.group);
                    pose.turn=(pose.turn+shift)%4;
                    if(RoutePressure::fits(next.floor,m,e.group,pose)&&!seen.contains(next.decisions().dump()))
                        repairs.push_back({move(next),e.group,Reason::Fluid});
                }
            }
            if(cfg.feedback&&trial.grid.gap){
                Point gap=*trial.grid.gap;
                event["power_gap"]=gap;
                // A blocked cover can use a different reach or move the
                // pipe/belt that occupies its only site. If fixed devices
                // already block the site, spread the adjacent rows instead.
                auto next=d;
                int changed=-1;
                if(d.grid==GridPolicy::Local)next.grid=GridPolicy::Cover;
                else if(d.grid==GridPolicy::Cover)next.grid=GridPolicy::Reserve;
                else if(opened<0){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    changed=RoutePressure::openChannel(next.floor,m,{gap});
                    // A gap inside a long row can survive every translation.
                    // Repack it with service positions and rebuild every net.
                    if(changed<0&&!leader){
                        for(int i=0;i<int(m.banks.size());++i){
                            auto& bank=m.banks[i];auto& pose=d.floor.poses[i];
                            Point z=bank.box(pose.turn),v=gap-pose.pos;
                            if(v.x<0||v.x>=z.x||v.y<0||v.y>=z.y||bank.devices.size()<2)continue;
                            int row=p.module(bank.devices.back().first).first;
                            if(!next.partition.spaced.insert(row).second)continue;
                            pending="space power row";event["spaced"]=row;
                            regroup=next;
                            break;
                        }
                    }
                }
                if(!regroup&&!seen.contains(next.decisions().dump())){
                    if(d.grid!=GridPolicy::Local)repairs.push_back({move(next),changed,Reason::Power});
                    else if(!powerRepair||next.floor.area()<powerRepair->plan.floor.area())
                        powerRepair=Repair{move(next),changed,Reason::Power};
                }
            }
            if(cfg.feedback&&init&&e.group>=0&&string_view(e.what()).find("capacity")!=string_view::npos){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                int cut=m.splitDevice(e.group);
                if(cut>=0&&splitAttempts.emplace(e.net,cut).second&&d.partition.cuts.insert(cut).second){
                    event["split"]=cut;
                    pending="split capacity row";
                    regroup=d;
                }
            }
            if(!fb.exits.ids.empty()){
                event["exits"]=fb.exits.ids;
                event["exit_conflict"]=move(fb.exits.example);
                event["exit_conflict"]["queued"]=false;
                // A blocked first mapping has no leader. Schedule its repair
                // immediately, against this mapping only, within the same
                // trial budget. Rebinding recomputes ports and startup sites.
                if(cfg.feedback&&fb.exits.reversible&&(init||shrinking)&&version<cfg.passes){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    if(ranges::all_of(fb.exits.ids,[&](int id){return flip(d,m,id);})&&
                       !seen.contains(d.decisions().dump())){
                        event["exit_conflict"]["queued"]=true;
                        repairs.push_back({move(d),-1,Reason::Exit,version});
                    }
                }
            }
            auto& fail=fb.failure;
            if(fail.excess>=0)event["excess"]=fail.excess;
            if(cfg.feedback&&!fb.links.empty()){
                int difficulty=fail.job>=0?16:fail.excess;
                // At the current boundary, also test a one-port change on
                // either side of a final contested resource. No recursive
                // repair here: this is a finite closure for a single trim.
                bool nearEdge=shrinking&&fail.job<0&&difficulty>0&&difficulty<=4;
                bool startup=!leader&&difficulty>0&&difficulty<=20&&
                             (difficulty<bestConflict||(repairs.empty()&&init));
                if(nearEdge||startup){
                    bestConflict=difficulty;
                    auto ids=affected(fb);
                    shuffle(ids.begin(),ids.end(),edits);
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    repairs.clear();
                    if(!fb.hot.empty()){
                        auto v=d;
                        int j=RoutePressure::openChannel(v.floor,m,fb.hot);
                        if(j>=0&&!seen.contains(v.decisions().dump())){
                            repairs.push_back({move(v),j});
                            event["hot"]=fb.hot.front();
                        }
                    }
                    auto spatial=repairs.size();
                    for(int id:ids){
                        auto v=d;
                        if(flip(v,m,id)&&!seen.contains(v.decisions().dump()))repairs.push_back({move(v)});
                        if(repairs.size()==spatial+4)break;
                    }
                    event["affected"]=ids;
                }
            }
        }
        result.events.push_back(move(event));
        if(!cfg.feedback&&!leader)break;
    }
    // Tightening the next edge is optional. Only complete, independently
    // reviewed layouts count towards closure, never a pending repair.
    if(feasible.size()>=size_t(cfg.samples)){
        complete();
        return;
    }
    auto event=log("incomplete");
    event["pending"]=pending;event["feasible_seen"]=feasible.size();
    result.events.push_back(move(event));
}

Batch fitBatch(const Problem& p,const Settings& cfg,int limit,int island,int generation,FitWorkspace& cache){
    Batch result;
    int version=0;
    set<string> seen;
    auto parent=cache.restart||cache.front.empty()?nullptr:&recommend(cache.front,cfg);
    // The first closure may change the frontier. Diversify with a distinct
    // endpoint from the preceding generation if the batch still has room.
    optional<FitResult> other;
    if(parent&&cfg.feedback&&cache.front.size()>1){
        auto* a=&cache.front.front();
        auto* b=&cache.front.back();
        if((island+generation)%2)swap(a,b);
        other=parent==a?*b:*a;
    }
    refine(p,cfg,limit,island,generation,cache,parent,version,seen,result,!other);
    // A saturated parent should not monopolize all subsequent generations.
    cache.restart=result.closed.empty();
    if(other&&!cache.restart&&version+1+cfg.samples<=cfg.passes&&
       !seen.contains(other->plan.decisions().dump())&&
       ranges::any_of(cache.front,[&](auto& v){return v.score==other->score;}))
        refine(p,cfg,limit,island,generation,cache,&*other,version,seen,result,true);
    // Keep coverage independent of the island's arm and input choices.
    // Use only unspent attempts, with a separate closure and the same
    // deduplication set as the other starting points.
    if(!p.beacons.empty()&&cfg.feedback&&!cache.restart&&version+cfg.samples<=cfg.passes)
        refine(p,cfg,limit,island,generation,cache,nullptr,version,seen,result,true,true);
    return result;
}

}
