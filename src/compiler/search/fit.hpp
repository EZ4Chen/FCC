#pragma once
#include "search/arrangement.hpp"
#include "routing/pressure.hpp"
#include <functional>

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
            if(t.mate>=0||t.dir<0||t.ordered||t.sortedStart())return false;
            auto& flips=plan.floor.poses[i].reverse;
            if(!flips.erase(id))flips.insert(id);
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
    vector<pair<int,string>> transfers;
    struct Leg {Point here,there;int other;};
    vector<vector<Leg>> spans;
    vector<Point> ports;
    TransportDemand demand;
    bool controls=false;
    int generation=0,version=0;
    void measure(const Problem& p,const Trial& trial,int round){
        generation=round;version=trial.s.version;
        stops.clear();
        const auto& s=trial.s;
        controls=!s.meters.empty()||!s.quotas.empty();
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
        spans.clear();
        auto link=[&](int id,int far,Point here,Point there){
            if(id<0)return;
            int bank=s.tracks.at(id).group;
            if(bank<0||(far>=0&&bank==s.tracks.at(far).group))return;
            if(bank>=int(spans.size()))spans.resize(bank+1);
            spans[bank].push_back({here,there,far<0?-1:s.tracks.at(far).group});
        };
        for(auto& leg:trial.routed.legs){
            int bill=0;
            for(int i=leg.begin;i<leg.end;++i)bill+=p.hw.prices.at(s.assets.at(i).name);
            if(leg.src>=0)incident[leg.src]+=bill;
            if(leg.dst>=0)incident[leg.dst]+=bill;
            if(leg.begin<leg.end){
                auto a=s.assets.at(leg.begin).p,z=s.assets.at(leg.end-1).p;
                link(leg.src,leg.dst,a,z);link(leg.dst,leg.src,z,a);
            }
        }
        ports.clear();
        for(auto& c:s.circuits){
            if(c.input){
                ports.insert(ports.end(),{c.boundary,c.boundary+delta[c.inward],c.inlet()-delta[c.inward],c.inlet()});
                if(c.through)ports.insert(ports.end(),{s.outlet(c),s.outlet(c)-delta[c.inward]});
            }
            if(c.output)ports.insert(ports.end(),{c.boundary,c.boundary-delta[c.inward]});
            int tree=0;
            if(c.fluid)for(int i:c.path)tree+=p.hw.prices.at(s.assets.at(i).name);
            for(int id:c.tracks)stops.push_back({id,s.tracks[id].group,tree+incident[id]});
        }
        ranges::stable_sort(stops,greater<>(),&Stop::cost);
        transfers.clear();
        if(!s.direct.empty()){
            set<int> bound;
            for(auto& arm:s.direct){
                bound.insert(p.module(arm.flow.from).first);
                bound.insert(p.module(arm.flow.to).first);
            }
            set<string> sources;
            for(int id:bound)for(auto& pin:p.module(id).pins)if(pin.amount>0)sources.insert(pin.key);
            set<pair<int,string>> tried;
            for(auto& stop:stops){
                auto& t=s.tracks[stop.track];
                if(!stop.cost||t.dir<0||p.boundary.at(t.key)!=0||t.taps.empty())continue;
                auto& u=t.taps.front();
                if(u.machine<0||u.amount>=0)continue;
                auto& sink=p.module(u.machine);
                if(sink.single||sink.pins.size()>3||(!bound.contains(sink.first)&&!sources.contains(t.key)))continue;
                if(tried.emplace(sink.first,t.key).second)transfers.emplace_back(sink.first,t.key);
            }
        }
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

// Move one endpoint towards its actual supplier or sink. Compare all
// affected legs, including the external ports, before spending a route.
int shortenTransit(Arrangement& d,const Mapping& m,const FactoryState& s,const set<string>& keys){
    map<int,vector<pair<Point,Point>>> links;
    auto connect=[&](Point a,Point b,int from,int to){
        if(from==to)return;
        if(from>=0)links[from].emplace_back(a,b);
        if(to>=0)links[to].emplace_back(b,a);
    };
    for(auto& c:s.circuits)if(!c.fluid&&keys.contains(c.key)&&!c.tracks.empty()){
        auto& head=s.tracks[c.tracks.front()];
        if(c.input)connect(c.inlet(),head.start(),-1,head.group);
        for(size_t j=1;j<c.tracks.size();++j){
            auto& a=s.tracks[c.tracks[j-1]];
            auto& b=s.tracks[c.tracks[j]];
            connect(a.end(),b.start(),a.group,b.group);
        }
        auto& tail=s.tracks[c.tracks.back()];
        if(c.output)connect(tail.end(),s.outlet(c),tail.group,-1);
    }
    int gain=0,chosen=-1;
    Pose target;
    for(auto& [i,legs]:links){
        auto& bank=m.banks[i];
        auto& base=d.floor.poses[i];
        for(auto& pose:RoutePressure::moves(d,m,i)){
            int saved=0;
            for(auto [here,there]:legs){
                auto local=rotateBy(here-base.pos+corner(bank.size,base.turn),(4-base.turn)%4);
                saved+=distance(here,there)-distance(bank.position(pose,local),there);
            }
            if(saved>gain){gain=saved;chosen=i;target=pose;}
        }
    }
    if(chosen>=0)d.floor.poses[chosen]=target;
    return chosen;
}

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
string grouping(const Mapping& m,const BeaconExclusions& avoid){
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
    for(auto& [id,mode]:m.transfers)all<<'!'<<id<<'/'<<mode;
    for(auto& [id,mode]:m.faces)all<<'%'<<id<<'/'<<mode;
    for(auto& [id,sites]:avoid)for(auto [x,y]:sites)all<<'^'<<id<<'/'<<x<<'/'<<y;
    for(auto& mod:m.p.modules)for(auto& pin:mod.pins)if(pin.fluid)all<<'~'<<mod.first<<'/'<<pin.slot;
    for(int id=0;id<int(m.feeds.shares.size());++id)
        for(auto& [material,parts]:m.feeds.shares[id])for(auto& part:parts)
            all<<'@'<<id<<'/'<<material.size()<<':'<<material<<'/'<<part.inlet<<'/'<<part.rate;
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
// Rank a closed batch with the same area, cost and shape comparison used for delivery.
const FitResult& recommend(const vector<FitResult>& points,const Settings& cfg,const FitResult* anchor=nullptr){
    auto preference=[&](auto& v){return cfg.preference(v.metrics);};
    auto best=preference(*ranges::min_element(points,{},preference));
    if(anchor)best=min(best,preference(*anchor));
    vector<const FitResult*> pool;
    vector<fcc::economy::Candidate> options;
    auto add=[&](const FitResult& v){
        if(preference(v)!=best)return;
        pool.push_back(&v);
        auto& s=v.score;
        options.push_back({s.bodyArea,s.effort,s.area,s.beacons,v.metrics.value("machine_count",0),cfg.shapeLoss(v.metrics)});
    };
    if(anchor)add(*anchor);
    for(auto& v:points)add(v);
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
    function<J(const J&)> simulate;
    mt19937 edits;
    DirectSites::Cache sites;
    using RowKey=tuple<int,bool,int,Partition>;
    map<RowKey,Mapping> banks;
    struct Rejection {int release;vector<Alternative> moves;};
    map<RowKey,Rejection> rejected;
    int skipped=0;
    int mappings=0,preparations=0,parents=0;
    bool restart=false;
    // A checked point from an unfinished branch may seed exploration.
    // Only closed branches enter the frontier or the delivery archive.
    optional<FitResult> unfinished;
    vector<FitResult> front,explorers;
    void offer(const Settings& cfg,const FitResult& r){
        // Keep the preceding generation's starts separate from delivery
        // dominance. At most one extra start receives a budget per island.
        explorers.push_back(r);
        auto dominates=[&](const FitResult& a,const FitResult& b){
            auto x=cfg.preference(a.metrics),y=cfg.preference(b.metrics);
            if(x!=y)return x<y;
            if(cfg.shapeLoss(a.metrics)>cfg.shapeLoss(b.metrics))return false;
            // An extra tower may buy a smaller or less expensive installation.
            if(a.metrics.contains("machine_count")&&a.score.beacons>b.score.beacons)return false;
            return a.score.effort.comparable(b.score.effort)&&a.score.bodyArea<=b.score.bodyArea&&
                   a.score.effort.us<=b.score.effort.us&&a.score<=b.score;
        };
        for(auto& v:front)if(dominates(v,r))return;
        erase_if(front,[&](auto& v){return dominates(r,v);});
        auto pos=ranges::lower_bound(front,r.score,{},&FitResult::score);
        front.insert(pos,r);
    }
    optional<FitResult> alternative(const Settings& cfg,const FitResult* endpoint){
        if(endpoint){
            // A different grouping may have a better starting compromise
            // than its remaining global endpoint. Compare it on its own.
            erase_if(explorers,[&](const FitResult& v){
                return v.metrics.at("grouping")!=endpoint->metrics.at("grouping");
            });
            explorers.push_back(*endpoint);
        }else erase_if(explorers,[&](const FitResult& v){
            return ranges::any_of(front,[&](const FitResult& f){
                auto& a=v.plan;auto& b=f.plan;
                return v.metrics.at("grouping")==f.metrics.at("grouping")&&a.chains==b.chains&&
                       a.floor.width==b.floor.width&&a.floor.height==b.floor.height&&a.floor.poses==b.floor.poses;
            });
        });
        if(explorers.empty())return {};
        return recommend(explorers,cfg);
    }
    const Mapping* lastMap=nullptr;
    Arrangement previous;
    FactoryState prepared;

    static RowKey rowKey(int depth,bool opposed,int gap,const Partition& choice){
        auto key=choice;
        // Reserving a different pole does not change the row geometry
        // until a row acquires service strips for that pole's reach.
        if(key.spaced.empty()&&!key.fluidRows)key.powerPrototype.clear();
        return {depth,opposed,gap,move(key)};
    }
    const Mapping& rows(const Problem& p,int depth,bool opposed,int gap=2,const Partition& choice={}){
        ++mappings;
        auto key=rowKey(depth,opposed,gap,choice);
        try{
            return banks.try_emplace(key,p,depth,opposed,gap,get<3>(key),&sites).first->second;
        }catch(const Blocked& e){
            // Only mapping is deterministic before a pose exists. A failed
            // placement, schedule or route must not eliminate this partition.
            rejected.try_emplace(move(key),e.release,e.alternatives);
            throw;
        }
    }
    void prepare(const Arrangement& d,const Mapping& m,Trial& trial,int version){
        // Effort changes the router only. Any geometry, assignment or port
        // change invalidates the pre-route resource and shipment accounting.
        if(lastMap==&m&&previous.variant==d.variant&&previous.expedited==d.expedited&&previous.floor.width==d.floor.width&&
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
                {"rejected_mappings",rejected.size()},{"skipped_mappings",skipped},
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

// This window includes the I/O strips and routing whitespace. The user's
// area bound applies to the installed body, after routing and power.
constexpr int gridLimit=300000;
int siteBudget(const Mapping& m,int cells,int starts,double ratio){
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
    return min(gridLimit,width*height);
}

// Price the spread of withdrawals on the last closed placement. The same
// splitter computes the new shares, so neither port counts nor rates change.
bool regroupFeeds(Arrangement& d,const Mapping& m){
    if(!m.p.centralized||m.feeds.counts.empty()||m.banks.size()!=d.floor.poses.size())return false;
    vector<Point> centers(m.p.owner.size());
    for(int i=0;i<int(m.banks.size());++i){
        auto& b=m.banks[i];
        for(auto& [id,device]:b.devices){
            auto placed=b.placed(m.p,id,device,d.floor.poses[i]);
            centers[id]=placed.origin*2+m.p.module(id).extent(placed.turn)-Point{1,1};
        }
    }
    auto order=m.graph.stationOrder();
    int best=0;
    for(auto& [key,count]:m.feeds.counts){
        int dir=m.p.entry(key).dir;
        vector<int> ids;
        for(int id:order)if(!m.feeds.get(id,key).empty())ids.push_back(id);
        auto lane=[&](int id){return laneAt(centers[id],dir);};
        if(ranges::is_sorted(ids,{},lane))continue;
        ranges::stable_sort(ids,{},lane);
        InletPlan next(m.p,m.graph.load,order,key,ids);
        auto extent=[&](const InletPlan& plan){
            vector<int> lo(count,INT_MAX),hi(count,INT_MIN);
            int divided=0,span=0;
            for(int id:ids){
                auto& shares=plan.get(id,key);
                divided+=int(shares.size())-1;
                for(auto v:shares)if(v.inlet>=0){
                    lo[v.inlet]=min(lo[v.inlet],lane(id));
                    hi[v.inlet]=max(hi[v.inlet],lane(id));
                }
            }
            for(int i=0;i<count;++i)span+=hi[i]-lo[i];
            return pair{divided,span};
        };
        auto [before,oldSpan]=extent(m.feeds);
        auto [after,newSpan]=extent(next);
        if(after<=before&&oldSpan-newSpan>best){
            best=oldSpan-newSpan;
            d.partition.feedKey=key;d.partition.feedOrder=move(ids);
        }
    }
    return best>0;
}
// A direct transfer may displace a different direct consumer of its
// source, or a previous supplier on its own intake face. Rebind both.
bool exchangeDirect(Arrangement& d,const Mapping& m,const RoutePressure& pressure){
    for(auto& [id,key]:pressure.transfers){
        if(d.partition.directSink==id&&d.partition.directKey==key)continue;
        auto edit=d.partition;
        edit.directSink=id;edit.directKey=key;edit.released.erase(id);
        try{
            Netlist next(m.p,edit);
            d.partition=move(edit);
            return true;
        }catch(const Blocked&){}
    }
    return false;
}
// Rebuild from stable machine identities, including direct-arm loads,
// shared tracks and flow cuts incident to a changed group.
string changeGrouping(Arrangement& d,const Mapping& m,const RoutePressure& pressure,int phase){
    if(pressure.version>0){
        if(phase%2==0&&regroupFeeds(d,m))return "regroup inlets";
        if(exchangeDirect(d,m,pressure))return "exchange direct";
        if(phase%2&&regroupFeeds(d,m))return "regroup inlets";
    }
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
                int sink=m.p.module(consumer).first;
                if(sink==d.partition.directSink){
                    d.partition.directSink=-1;d.partition.directKey.clear();
                }
                d.partition.released.insert(sink);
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
                const Problem& p,double ratio,int clearance){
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
    int lower=int(ceil(target/1.15-eps)),upper=min(gridLimit/cross,int(floor(target*1.15+eps)));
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

struct Remap {Arrangement plan;string action;const Mapping* base;};

// Project a changed partition onto the closed factory it came from.
// Match stable machines, never row numbers. An unchanged row keeps its
// old location. Changed rows can realign to any of their former devices.
int regroupLocal(Floorplan& floor,const Mapping& before,const Mapping& after){
    const auto& p=before.p;
    if(floor.poses.size()!=before.banks.size())return 0;
    vector<int> previous(p.owner.size(),-1);
    vector<Point> origin(p.owner.size());
    for(int i=0;i<int(before.banks.size());++i){
        auto& b=before.banks[i];
        for(auto& [id,v]:b.devices){
            previous[id]=i;
            origin[id]=b.placed(p,id,v,floor.poses[i]).origin;
        }
    }
    auto candidate=floor;
    candidate.poses.resize(after.banks.size());
    vector<int> fixed,changed;
    for(int i=0;i<int(after.banks.size());++i){
        auto& b=after.banks[i];
        if(b.devices.empty())return 0;
        int old=previous.at(b.devices.front().first);
        auto& source=before.banks.at(old);
        auto pose=floor.poses.at(old);
        if(b.size==source.size&&b.devices.size()==source.devices.size()&&
           ranges::all_of(b.devices,[&](auto& dev){
               auto& [id,v]=dev;
               return previous[id]==old&&b.placed(p,id,v,pose).origin==origin[id];
           })){
            candidate.poses[i]=pose;
            fixed.push_back(i);
        }else changed.push_back(i);
    }
    int retained=int(fixed.size());
    if(!retained||changed.empty())return 0;
    ranges::stable_sort(changed,greater<>(),[&](int i){
        auto z=after.banks[i].size;return z.x*z.y;
    });
    for(int i:changed){
        auto& b=after.banks[i];
        int best=INT_MAX;
        for(int turn=0;turn<4;++turn){
            auto size=b.box(turn);
            if(size.x>floor.width||size.y>floor.height)continue;
            vector<Point> targets;
            for(auto& [id,v]:b.devices)targets.push_back(origin[id]-b.placed(p,id,v,{{},turn}).origin);
            for(auto pos:targets){
                pos.x=clamp(pos.x,0,floor.width-size.x);pos.y=clamp(pos.y,0,floor.height-size.y);
                int motion=0;
                for(auto q:targets)motion+=distance(pos,q);
                if(motion>=best)continue;
                if(ranges::any_of(fixed,[&](int j){
                    auto& v=candidate.poses[j];
                    Point end=v.pos+after.banks[j].box(v.turn);
                    return pos.x<end.x&&pos.y<end.y&&pos.x+size.x>v.pos.x&&pos.y+size.y>v.pos.y;
                }))continue;
                best=motion;candidate.poses[i]={pos,turn};
            }
        }
        if(best==INT_MAX)return 0;
        fixed.push_back(i);
    }
    floor=move(candidate);
    return retained;
}

// Score all translations and rotations from the actual routed endpoints.
// Rectangles can interlock. Only the boundary and a fixed tile conflict
// can eliminate a move before the complete factory is rebuilt.
struct Neighborhood {
    struct Move {
        int bank;Pose pose;bool displaces;int distanceChange;
        int neighbor=-1;
        Pose adjacent{};
        bool swapSlots=false;
    };
    optional<FitResult> center;
    vector<Move> moves;
    size_t next=0;
    int tested=0,collisions=0;
    bool complete=false;
    void reset(const FitResult& origin){
        center=origin;next=0;complete=false;moves.clear();
    }
    void rank(const Mapping& m){
        auto& f=center->plan.floor;
        auto& legs=center->pressure.spans;
        // Only cells that move rigidly with the bank can rule out a pose.
        // Terminal clearances, power and paths are rebuilt after the move.
        vector<vector<Point>> cells(m.banks.size());
        vector<int> owners(f.area(),-1);
        for(int i=0;i<int(m.banks.size());++i){
            auto& b=m.banks[i];
            auto add=[&](Point q,Point extent){
                for(int y=0;y<extent.y;++y)for(int x=0;x<extent.x;++x)
                    cells[i].push_back(q+Point{x,y});
            };
            for(auto& [id,v]:b.devices)add(v.origin,m.p.module(id).extent(v.turn));
            for(auto& v:b.assets){
                add(v.p,Point{1,1}*m.p.hw.side(v.name));
                if(m.p.hw.twoTiles(v.name))cells[i].push_back(secondCell(v.p,v.dir));
            }
            for(auto& t:b.tracks)for(auto& v:t.taps)add(v.p,{1,1});
            for(auto local:cells[i]){
                auto q=b.position(f.poses[i],local);
                owners.at(q.y*f.width+q.x)=i;
            }
        }
        // The two cells of a recorded splitter stay fixed. Ports can
        // move, so use their current positions only to order proposals.
        auto reserve=[&](const ForkSite& site){
            for(auto q:{site.trunk,site.leaf()})owners.at(q.y*f.width+q.x)=int(m.banks.size());
        };
        for(auto& site:center->forks)reserve(site);
        if(center->plan.supplyFork)reserve(*center->plan.supplyFork);
        vector<bool> port(f.area());
        for(auto q:center->pressure.ports)port.at(q.y*f.width+q.x)=true;
        for(int step:{1,2,3,0,5,4,6})for(int i=0;i<int(m.banks.size());++i){
            auto& b=m.banks[i];
            auto old=f.poses[i],v=old;
            if(step<4)v.pos=v.pos+delta[step];
            else v.turn=(v.turn+step-3)%4;
            auto hi=v.pos+b.box(v.turn);
            if(v.pos.x<0||v.pos.y<0||hi.x>f.width||hi.y>f.height)continue;
            bool displaces=false;
            // Moving two touching groups together can free a channel that
            // neither group can reach alone. Only rigid cells travel. Check
            // both footprints against the unchanged neighborhood, then let
            // the normal planner reassign ports, paths, power and controls.
            int neighbor=-1;
            Pose adjacent{};
            auto blocked=[&](int id,Pose pose,bool push){
                return ranges::any_of(cells[id],[&](Point local){
                    auto q=m.banks[id].position(pose,local);
                    if(q.x<0||q.y<0||q.x>=f.width||q.y>=f.height)return true;
                    int index=q.y*f.width+q.x,owner=owners.at(index);
                    if(owner!=id&&port.at(index))displaces=true;
                    if(owner<0||owner==i||owner==neighbor)return false;
                    if(!push||neighbor>=0||owner>=int(m.banks.size()))return true;
                    neighbor=owner;
                    return false;
                });
            };
            if(blocked(i,v,step<4)){++collisions;continue;}
            if(neighbor>=0){
                adjacent=f.poses[neighbor];
                adjacent.pos=adjacent.pos+delta[step];
                auto edge=adjacent.pos+m.banks[neighbor].box(adjacent.turn);
                if(adjacent.pos.x<0||adjacent.pos.y<0||edge.x>f.width||edge.y>f.height||
                   blocked(neighbor,adjacent,false)){++collisions;continue;}
            }
            // Rotating the terminal changes both its position and the
            // required belt heading at the end of each incident leg.
            int turn=abs(v.turn-old.turn);
            int change=0;
            if(i<int(legs.size()))for(auto [here,there,other]:legs[i]){
                if(neighbor>=0&&other==neighbor)continue;
                auto local=rotateBy(here-old.pos+corner(b.size,old.turn),4-old.turn);
                change+=distance(b.position(v,local),there)-distance(here,there)+min(turn,4-turn);
            }
            if(neighbor>=0&&neighbor<int(legs.size()))
                for(auto [here,there,other]:legs[neighbor])if(other!=i)
                    change+=distance(here+delta[step],there)-distance(here,there);
            moves.push_back({i,v,displaces,change,neighbor,adjacent});
        }
        // Swap consecutive groups along their common axis. Use their
        // outside edges, so different widths preserve the aisle between
        // them. Neither group has to fit in the other's old footprint.
        for(int axis:{0,1})for(int i=0;i<int(m.banks.size());++i){
            auto at=[&](Point q){return axis?q.y:q.x;};
            auto across=[&](Point q){return axis?q.x:q.y;};
            auto last=[&](int k){auto& v=f.poses[k];return v.pos+m.banks[k].box(v.turn);};
            auto a=f.poses[i];
            Point end=last(i);
            int j=-1;
            for(int k=0;k<int(m.banks.size());++k){
                auto q=f.poses[k].pos;
                if(at(q)<at(end)||across(q)>=across(end)||across(last(k))<=across(a.pos))continue;
                if(j<0||at(q)<at(f.poses[j].pos))j=k;
            }
            if(j<0)continue;
            auto b=f.poses[j];
            Point step=axis?Point{0,1}:Point{1,0};
            Point forward=step*(at(last(j))-at(end)),back=step*(at(a.pos)-at(b.pos));
            auto savings=[&](int id,Point shift,int mate,Point otherShift){
                int value=0;
                if(id<int(legs.size()))for(auto [here,there,other]:legs[id]){
                    if(other==mate&&id==j)continue;
                    value+=distance(here,there)-distance(here+shift,other==mate?there+otherShift:there);
                }
                return value;
            };
            int benefit=savings(i,forward,j,back)+savings(j,back,i,forward);
            if(benefit<=0)continue;
            a.pos=a.pos+forward;b.pos=b.pos+back;
            bool displaces=false;
            auto clear=[&](int id,Pose pose){
                for(auto u:cells[id]){
                    auto q=m.banks[id].position(pose,u);
                    int cell=q.y*f.width+q.x,owner=owners[cell];
                    if(owner>=0&&owner!=i&&owner!=j)return false;
                    displaces|=port[cell];
                }
                return true;
            };
            if(clear(i,a)&&clear(j,b))moves.push_back({i,a,displaces,-benefit,j,b,true});
        }
        ranges::stable_sort(moves,{},[](const Move& v){
            return tuple{v.displaces,v.distanceChange,v.neighbor>=0};
        });
    }
    bool propose(const Mapping& m,Arrangement& d,const set<string>& seen,int& bank,string& action,bool& rebuild){
        if(moves.empty())rank(m);
        // Sample the best one-group move at each new center before
        // committing to a change of both scheduling and geometry.
        if(!next)for(size_t j=0;j<moves.size();++j)if(moves[j].neighbor<0){
            auto& v=moves[j];
            auto plan=center->plan;
            plan.floor.poses[v.bank]=v.pose;
            if(seen.contains(plan.decisions(center->forks).dump()))continue;
            rotate(moves.begin()+next,moves.begin()+j,moves.begin()+j+1);
            break;
        }
        while(next<moves.size()){
            auto& v=moves[next++];
            bank=v.bank;d=center->plan;
            auto& pose=d.floor.poses[bank];
            action=pose.turn==v.pose.turn?"shift bank":"rotate bank";
            pose=v.pose;
            rebuild=v.neighbor>=0;
            if(rebuild){
                d.floor.poses[v.neighbor]=v.adjacent;
                action=v.swapSlots?"swap adjacent banks":"shift adjacent banks";
            }else if(seen.contains(d.decisions(center->forks).dump()))continue;
            ++tested;
            complete=next==moves.size();
            return true;
        }
        complete=true;
        return false;
    }
    // Area and effort can trade places on the frontier. Follow the
    // actual recommendation, even when neither point dominates the other.
    void consider(const FitResult& nextResult){
        if(center->metrics.at("generation")!=nextResult.metrics.at("generation")||
           center->metrics.at("version")!=nextResult.metrics.at("version"))reset(nextResult);
    }
};

// Reopen the cover of a blocked bank, keeping its required effects. Each
// proposal withdraws one real tower site, closest to the conflict first.
optional<Remap> changeCover(const Arrangement& d,const Mapping& m,const Trial& trial,
                            const RouteFeedback& fb,int group){
    set<int> groups;
    if(group>=0)groups.insert(group);
    auto add=[&](int track){
        if(track>=0&&track<int(trial.s.tracks.size())&&trial.s.tracks[track].group>=0)
            groups.insert(trial.s.tracks[track].group);
    };
    if(!fb.links.empty())for(int id:affected(fb))add(id);
    for(int id:fb.exits.ids)add(id);
    optional<tuple<bool,int,int,int,int>> site;
    for(int i=0;i<int(m.banks.size());++i){
        auto& b=m.banks[i];
        for(auto& a:b.assets)if(a.beacon>=0){
            auto& tower=m.p.beacons[a.beacon];
            int cost=0;
            if(!fb.hot.empty()||trial.grid.gap){
                auto pos=b.placed(m.p,a,d.floor.poses.at(i)).p+Point{tower.side/2,tower.side/2};
                int dist=trial.grid.gap?distance(pos,*trial.grid.gap):INT_MAX;
                for(auto q:fb.hot)dist=min(dist,distance(pos,q));
                cost+=dist;
            }
            for(auto& [id,machine]:b.devices){
                auto& mod=m.p.module(id);
                if(mod.beacon!=a.beacon||!illuminates(a.p,tower,machine.origin,mod.size))continue;
                auto offset=a.p-machine.origin;
                auto candidate=tuple{!groups.empty()&&!groups.contains(i),cost,id,offset.x,offset.y};
                if(!site||candidate<*site)site=candidate;
                break;
            }
        }
    }
    if(!site)return {};
    auto [remote,cost,id,x,y]=*site;
    auto next=d;
    next.partition.avoid[id].insert({x,y});
    next.pruneGrid=false;
    return Remap{move(next),"change beacon cover",&m};
}

// Branch on the decisions actually offered by the mapping. A child keeps
// its parent's other choices, so two independent changes can coexist.
struct RemapQueue {
    deque<Remap> pending;
    // One ticket per combination. Repacking with another aisle width
    // must not consume the tickets for the next independent decision.
    set<Topology> queued;
    int limit,offset;
    // A beacon conflict refines the existing cover branch. It must
    // never evict an untried face, transfer or socket decision.
    optional<Remap> cover;
    bool empty()const{return pending.empty();}
    Remap take(){
        auto request=move(pending.front());
        pending.pop_front();
        return request;
    }
    void expand(const Arrangement& d,const vector<Alternative>& moves,bool blocked){
        if(moves.empty())return;
        queued.insert(d.partition);
        size_t inserted=0;
        for(size_t i=0;i<moves.size()&&inserted<size_t(limit);++i){
            if(!blocked&&pending.size()>=size_t(limit))break;
            auto& [id,mode,kind,slots]=moves[(i+(blocked?0:offset))%moves.size()];
            Arrangement next;
            next.depth=d.depth;next.opposed=d.opposed;next.gap=d.gap;next.batchInputs=d.batchInputs;
            next.expedited=d.expedited;
            next.partition=d.partition;
            if(kind==Alternative::Sockets){
                if(slots.empty())next.partition.sockets.erase(id);
                else next.partition.sockets[id]=slots;
            }else{
                auto& field=kind==Alternative::Transfer?next.partition.transfers:next.partition.faces;
                if(mode.empty())field.erase(id);
                else field[id]=mode;
            }
            if(!queued.insert(next.partition).second)continue;
            if(pending.size()>=size_t(limit)){
                queued.erase(pending.back().plan.partition);
                pending.pop_back();
            }
            auto action=kind==Alternative::Sockets?"change fluid sockets":kind==Alternative::Faces?"change machine faces":"change transfer";
            pending.insert(blocked?pending.begin()+inserted:pending.end(),Remap{move(next),action,nullptr});
            ++inserted;
        }
    }
};

// A remap and each parent start their own refinement. Visits share one
// per-generation trial counter and decision set, never another row's samples.
void refine(const Problem& p,const Settings& cfg,int limit,int island,int generation,FitWorkspace& cache,
            const FitResult* parent,int& version,set<string>& seen,Batch& result,int waiting,
            const Remap* request=nullptr,bool explore=false,bool varyCover=false,RemapQueue* choices=nullptr){
    const int first=version;
    int startVersion=first,branch=result.branches++;
    bool repriced=false,repacked=request!=nullptr;
    string structure;
    Neighborhood neighborhood;
    bool scanning=false;
    int stop=cfg.passes;
    // A different transfer topology needs its own sample set. Reserve a
    // share of this batch even if the original mapping never routes.
    bool reserved=false;
    auto reserveChoices=[&]{
        if(reserved||request||!choices||choices->empty()||cfg.passes<2*cfg.samples||version+cfg.samples>stop)return;
        reserved=true;
        ++waiting;
        stop=min(stop,cfg.passes-max(cfg.samples,cfg.passes/(waiting+2)));
    };
    auto branchTransfer=[&](const Arrangement& current,const vector<Alternative>& moves,bool blocked){
        if(!choices||moves.empty())return;
        choices->expand(current,moves,blocked);
        // Give a working interface its usual repairs before reserving
        // separate samples for the optional face and socket permutations.
        if(blocked||ranges::any_of(moves,[](auto& v){return v.kind==Alternative::Transfer;}))reserveChoices();
    };
    int clearance=0;
    vector<FitResult> feasible;
    vector<Solution> variants;
    set<size_t> layouts;
    enum class Reason { Congestion, Power, Controls, Freshness, Runtime, Fluid, Exit, Footprint };
    struct Repair {Arrangement plan;int moved=-1;Reason reason=Reason::Congestion;int origin=-1;};
    vector<Repair> repairs;
    optional<Repair> powerRepair;
    optional<Arrangement> regroup,mappingSeed;
    optional<Arrangement> supply;
    int supplyOrigin=0;
    optional<Arrangement> leader;
    int starts=0,nextEdge=0,extra=0,compression=0,skipped=0;
    // The base seed is also the first layout. Separate subsequent streams:
    // offsetting the base by one must not repeat the previous run's other starts.
    constexpr unsigned stride=0x9e3779b9u;
    unsigned seed=unsigned(cfg.seed)+stride*unsigned(island+64*generation);
    auto& edits=cache.edits;
    edits.seed(seed+7117u);
    string pending;
    if(request){regroup=request->plan;pending=request->action;}
    set<pair<string,int>> splitAttempts;
    auto log=[&](string phase){
        return J{{"generation",generation},{"island",island},{"version",version},
                 {"phase",phase},{"sample",feasible.size()},{"branch",branch}};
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
    // Local repairs cannot change which machines share a row. Once those
    // moves run out, let a blocked mapping spend its own remaining trials
    // on a structural change, even if it never produced a legal parent.
    bool reopened=false;
    auto reopen=[&](const Arrangement& from,const Mapping& m,const RoutePressure& conflict){
        if(reopened||!cfg.feedback||version+cfg.samples>stop)return false;
        auto next=from;
        auto action=changeGrouping(next,m,conflict,generation+island);
        if(action.empty())return false;
        next.pruneGrid=false;
        regroup=move(next);
        pending=move(action);
        reopened=repacked=true;
        return true;
    };
    auto close=[&](int end,string reason){
        bool ready=feasible.size()>=size_t(cfg.samples);
        auto summary=log(ready?"closed":"incomplete");
        summary.update(J{{"version",end},{"attempts",end-startVersion},{"required",cfg.samples},
                          {"samples_met",ready},{"feasible_seen",feasible.size()},{"unique_layouts",layouts.size()},
                          {"neighborhood_complete",neighborhood.complete},{"neighbors_tested",neighborhood.tested},
                          {"budget_exhausted",end>=cfg.passes},{"reason",reason}});
        if(neighborhood.center){
            // The last trial can itself change the recommendation. Count
            // geometric moves at that new center without routing any of them.
            if(neighborhood.moves.empty()&&!neighborhood.complete){
                auto& d=neighborhood.center->plan;
                neighborhood.rank(cache.rows(p,d.depth,d.opposed,d.gap,d.partition));
            }
            auto& from=neighborhood.center->metrics;
            summary["center"]={from.at("generation"),from.at("version")};
            summary["neighbor_collisions"]=neighborhood.collisions;
            summary["moves_remaining"]=neighborhood.moves.size()-neighborhood.next;
        }
        if(!ready)summary["pending"]=pending;
        result.events.push_back(move(summary));
        if(!ready){
            if(cfg.feedback&&!feasible.empty()){
                auto* prior=cache.unfinished?&*cache.unfinished:nullptr;
                auto& seedPoint=recommend(feasible,cfg,prior);
                if(&seedPoint!=prior)cache.unfinished=seedPoint;
            }
            return;
        }
        for(auto& v:variants){
            v.metrics["grouping"]=structure;
            result.closed.push_back(move(v));
        }
        for(auto& r:feasible){
            J event=log("validated");event["samples"]=feasible.size();
            event["unique_layouts"]=layouts.size();
            event.update(r.metrics);event["reviewed_version"]=r.metrics.at("version");
            event["version"]=end;
            auto& plan=r.plan;
            r.metrics["grouping"]=structure;
            cache.offer(cfg,r);
            auto physical=plan.decisions(r.forks);
            if(r.powerEntry)physical["power_entry"]=*r.powerEntry;
            result.closed.push_back({r.score,move(r.metrics),move(physical)});
            result.events.push_back(move(event));
        }
    };
    auto beginScan=[&](){
        scanning=true;
        if(cfg.feedback){
            neighborhood.reset(recommend(feasible,cfg,parent));
            // Give the recommendation twice the share of an auxiliary
            // start only if independent sample requests still fit.
            int left=cfg.passes-version;
            int share=left/(waiting+1);
            int reserve=waiting*(cfg.samples+1);
            stop=version+max(share,min(2*left/(waiting+2),left-reserve));
        }else stop=version;
    };
    enum class Start { None, Fresh, Remap, Dense };
    while(version<stop){
        Timer placing(&cache.placement);
        int repairOrigin=-1;
        Arrangement d;
        Start start=Start::None;
        bool shrinking=false,anchor=false,local=false,relocate=false,packed=false,price=false;
        bool probing=false,fromPressure=false,rebuild=false,controlProbe=false;
        int previousBill=0,goal=0;
        int reorder=0,opened=-1;
        unsigned source=seed;
        int moved=-1;
        bool tree=supply&&(scanning||(!leader&&!regroup&&repairs.empty()));
        if(tree){
            d=move(*supply);supply.reset();
            pending="route supply tree";
            probing=scanning;
        }else if(scanning){
            auto& origin=neighborhood.center->plan;
            auto& m=cache.rows(p,origin.depth,origin.opposed,origin.gap,origin.partition);
            if(!neighborhood.propose(m,d,seen,moved,pending,rebuild))break;
            probing=true;
        }else if(regroup){
            d=move(*regroup);regroup.reset();
            mappingSeed=d;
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
            repairOrigin=repair.origin;
            if(repair.reason==Reason::Exit)pending="reverse blocked exits";
            else if(repair.reason==Reason::Runtime)pending="reroute from simulation";
            else if(repair.reason==Reason::Footprint)pending="schedule without jitter";
            else if(repair.reason==Reason::Fluid)pending="rotate fluid row";
            else if(repair.reason==Reason::Freshness){
                pending=opened<0?"expedite perishable":"shorten perishable route";
            }
            else if(repair.reason==Reason::Controls){
                pending="place controls and power";
                controlProbe=repair.origin<0&&parent;
                if(controlProbe)previousBill=parent->score.bill;
            }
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
                // Reprice a checked layout with identical poses and
                // topology. Record the whole bill after sizing and power.
                auto& candidate=recommend(feasible,cfg);
                const Arrangement* focus=&candidate.plan;
                previousBill=candidate.score.bill;
                if(cfg.feedback&&!repriced&&!focus->exchange){
                    repriced=price=true;
                    d=*focus;d.exchange=true;
                    pending="joint reroute";
                }else if(cfg.feedback&&missed&&
                         ranges::none_of(cache.front,[&](auto& v){return !cfg.band(v.metrics);})&&
                         spreadRows(d,feasible,cache,p,cfg.aspect,clearance)){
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
                }else if(powerRepair){
                    // Coverage repairs get the first free trial after the
                    // required material neighborhood closes. A cheaper pole
                    // alone must not displace a geometric sample.
                    auto& fix=*powerRepair;
                    if(fix.plan.floor.area()<=focus->floor.area())
                        repairs.push_back(move(fix));
                    powerRepair.reset();
                    continue;
                }else if(parent&&cfg.feedback&&
                         leaderArea>=parent->score.bodyArea&&compression<12){
                    // A different powered route changes which local move
                    // succeeds. Do not abandon all remaining edge pushes
                    // merely because two equal-area moves were feasible.
                    pushEdge();
                    if(!packed)continue;
                }else if(cfg.feedback){
                    // Try cover and reservation after the terminal routing
                    // proposals. A leaner grid can also become a parent for
                    // the next round after both primary branches have closed.
                    auto best=&recommend(feasible,cfg);
                    d=best->plan;
                    previousBill=best->score.bill;
                    // The current generation may not depend on the number
                    // of future generations requested by the caller.
                    int remaining=3+int(prototypes.size());
                    if(!guidedTried&&version+remaining<cfg.passes){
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
                    }else if(best->metrics.at("power").at("poles")==1){beginScan();continue;}
                    else if(gridProbes<2){
                        d.grid=gridProbes++?GridPolicy::Reserve:GridPolicy::Cover;
                        pending=d.grid==GridPolicy::Cover?"cover loads":"reserve grid";
                    }else if(nextPrototype<prototypes.size()&&version+1<cfg.passes){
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
                    }else if(!pruned&&!d.pruneGrid){
                        pruned=true;
                        d.pruneGrid=true;
                        pending="prune grid";
                    }else{
                        beginScan();continue;
                    }
                    if(seen.contains(d.decisions().dump()))continue;
                }else{
                    beginScan();continue;
                }
            }else if(!shrinking&&cfg.feedback&&!repacked&&leaderArea>limit){
                // A first packing that cannot be trimmed any further can
                // still change its row spacing before its first sample.
                repacked=true;d=Arrangement{};starts=1;
                start=Start::Dense;pending="dense packing";
            }else if(!shrinking&&leaderArea>limit&&reopen(*leader,m,pressure)){
                continue;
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
            pending=explore?"measure exploration parent":first?"measure alternate parent":
                    cache.restart?"resume incomplete":"measure closed parent";
            anchor=true;
        }else if(mappingSeed){
            d=*mappingSeed;
            start=Start::Remap;
            source+=stride*unsigned(starts++)*(64*33);
            pending="retry mapping";
        }else{
            start=Start::Fresh;pending=varyCover?"alternate beacon cover":"map and place";
            source+=stride*unsigned(starts++)*(64*33);
        }
        bool init=start!=Start::None;
        ++version;
        cache.observer.update(false);
        J event=log("screened");
        event["request"]=pending;
        if(repairOrigin>=0)event["repair_of"]=repairOrigin;
        if(tree){
            event["topology_of"]=supplyOrigin;
        }else if(scanning||anchor){
            const auto& from=(scanning?*neighborhood.center:*parent).metrics;
            event["origin"]={from.at("generation"),from.at("version")};
            if(scanning)event["moved"]=moved;
        }
        if(!d.partition.powerPrototype.empty())event["power_prototype"]=d.partition.powerPrototype;
        if(fromPressure)event["placement_pressure"]=move(guided->evidence);
        RouteFeedback fb;
        Trial trial;
        bool mapped=false;
        try{
            mt19937 rng(source);
            if(init)event["seed"]=source;
            if(start==Start::Fresh||start==Start::Dense){
                d.batchInputs=!p.limitedInputs.empty();
                unsigned draw=rng();
                int span=p.limit/4+1;
                d.depth=p.centralized&&starts==1?p.limit:p.limit-int(draw%span);
                if(cfg.aspect||(!leader&&starts>cfg.samples)){
                    // The selected limit is inclusive at BOTH ends. After
                    // repeated misses also explore the whole interval on
                    // unshaped sites, instead of only the longest quarter.
                    int cut=(island+starts-1)%4;
                    d.depth=1+((p.limit-1)*(3-cut)+1)/3;
                }
                d.opposed=starts%4!=0;
                d.partition.beaconRows=!p.beacons.empty()&&d.opposed&&(cfg.shareBeacons!=varyCover);
                d.partition.fluidRows=(island+starts)%2==1&&ranges::any_of(p.modules,[](auto& m){
                    return ranges::any_of(m.pins,[](auto& pin){return pin.fluid&&pin.amount>0;});
                });
                if(d.partition.fluidRows&&starts==1)d.depth=p.limit;
                d.partition.headerInlet=d.partition.fluidRows&&(island+starts)%4==1;
                d.partition.balanced=p.hw.adjustable?(start==Start::Dense||island%2==1||starts>1):(start==Start::Dense&&island%2==1);
                if(p.hw.adjustable&&(start==Start::Dense||island%2==1||starts%3==2)){
                    for(auto& row:p.modules)if(row.pins.size()>=2&&row.pins.size()<=min(size_t(3),size_t(row.size))&&
                        row.draw.empty()&&ranges::none_of(row.pins,[](auto& pin){return pin.fluid;}))
                        d.partition.gathered.insert(row.first);
                }
                d.partition.tailQuota=p.quota&&p.pace==1&&starts%2==1;
                d.gap=p.inventory&&starts%2==1?1:2;
                if(p.inventory&&starts%3==1)d.gap=0;
                if(start==Start::Dense)d.gap=p.inventory?0:1;
            }
            if(init&&!cache.rejected.empty()){
                auto prior=cache.rejected.find(FitWorkspace::rowKey(d.depth,d.opposed,d.gap,d.partition));
                if(prior!=cache.rejected.end()){
                    --version;
                    ++cache.skipped;
                    mappingSeed.reset();
                    if(++skipped>=cfg.passes)break;
                    // A later generation can still have room for a child
                    // that was not explored by the previous generation.
                    auto& [release,moves]=prior->second;
                    if(!leader&&release>=0&&d.partition.released.insert(release).second){
                        pending="repartition direct component";
                        regroup=move(d);
                    }else if(!leader&&choices&&version+cfg.samples<=stop){
                        choices->expand(d,moves,true);
                        if(!choices->empty()){
                            auto next=choices->take();
                            pending=move(next.action);regroup=move(next.plan);
                        }
                    }
                    continue;
                }
            }
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            mapped=true;
            d.partition.transfers=m.transfers;
            d.partition.faces=m.faces;
            branchTransfer(d,m.alternatives,false);
            if(init||structure.empty()){
                auto key=grouping(m,d.partition.avoid);
                if(!structure.empty()&&structure!=key){
                    // An independent start (including dense packing or a
                    // capacity split) can change the actual direct edges.
                    close(version-1,"new mapping");
                    startVersion=version-1;
                    branch=result.branches++;
                    feasible.clear();layouts.clear();variants.clear();
                    leader.reset();pressure={};leaderArea=bestConflict=INT_MAX;
                    repairs.clear();powerRepair.reset();powerOrigin.reset();supply.reset();
                    guided.reset();guidedTried=pruned=repriced=false;
                    gridProbes=nextEdge=extra=compression=clearance=0;
                    nextPrototype=0;prototypes=p.hw.powerOptions();
                    parent=nullptr;
                    event["sample"]=0;event["branch"]=branch;
                }
                structure=move(key);
            }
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
                if(cells>gridLimit)throw Blocked("routing grid size");
                double ratio=cfg.aspect?cfg.aspect:.7+(rng()%120)*.01;
                int budget=siteBudget(m,cells,starts,ratio);
                if(start==Start::Dense){
                    // Retain the best observed shaped outline as the target
                    // for the next packing. Free outlines need no extra slack.
                    budget=max(cells,goal);
                }else if(cfg.aspect){
                    // Small integral packings may need one extra bank row.
                    double across=sqrt(double(m.banks.size()));
                    budget=min(gridLimit,budget+int(ceil(cells/max(2.,across))));
                }
                event["reserved"]=cells;
                event["site_budget"]=budget;
                vector<Floorplan> alternatives;
                bool guide=!probing&&!guidedTried&&!guided&&cfg.feedback&&
                           !pressure.demand.empty()&&version+1<cfg.passes;
                int held=request&&request->base&&start==Start::Remap&&version==first+1?
                    regroupLocal(d.floor,*request->base,m):0;
                if(held)event["retained_groups"]=held;
                else d.floor=place.generate(rng,budget,ratio,cfg.aspect>0,guide?&alternatives:nullptr,
                                            start==Start::Dense||(!m.streams.empty()&&starts==1));
                d.variant=int(rng()%2);
                d.effort=d.variant?5:2;
                if(guide&&d.floor.area()<=gridLimit)
                    guided=guidePlacement(d,m,pressure,alternatives,rng,version);
            }
            event["area"]=d.floor.area();
            if(d.floor.area()>gridLimit)throw Blocked("routing grid size");
            if(rebuild)d.plan(m,rng,0);
            else if(init)d.plan(m,rng,6);
            if(fromPressure)d.plan(m,guided->schedule,6);
            if(reorder)d.plan(m,edits,reorder);
            // Moving a bank tests the original supply topology. A serial
            // layout at the same coordinates is a different decision.
            if(!tree&&!rebuild&&(scanning||anchor||controlProbe))
                trial.forks.sites=(scanning?*neighborhood.center:*parent).forks;
            if(!tree&&!seen.insert(d.decisions(trial.forks.sites).dump()).second)
                throw Blocked("duplicate arrangement");
            if(anchor){
                // A predecessor supplies a pose, never a new sample.
                event.update(parent->metrics);
                event.erase("grouping");event["branch"]=branch;
                event["generation"]=generation;event["version"]=version;
                // Compare changes to the same unpruned installation before
                // independently simplifying the winner's new copper tree.
                d.pruneGrid=false;
                seen.insert(d.decisions(parent->forks).dump());
                leader=d;
                leaderCost=parent->score.effort;leaderArea=parent->score.bodyArea;
                if(cfg.feedback)pressure=parent->pressure;
                if(explore){neighborhood.reset(*parent);scanning=true;}
                else if(pressure.controls&&d.grid!=GridPolicy::Cover&&version+cfg.samples<stop){
                    // A metered incumbent can run out of passes before the
                    // generic grid sweep. Revisit its controls with the
                    // same equipment, fork topology and material placement.
                    auto next=d;
                    next.grid=GridPolicy::Cover;next.routeLeg.reset();
                    if(!seen.contains(next.decisions(parent->forks).dump()))
                        repairs.push_back({move(next),-1,Reason::Controls});
                }
                ++cache.parents;
                result.events.push_back(move(event));
                continue;
            }
            cache.prepare(d,m,trial,version);
            // Choose the topology before the serial attempt. Even if that
            // attempt cannot route or power the site, the leaf has its own
            // trial under the same counter and the same occupancy audit.
            if(tree){
                d.supplyFork=proposeFork(m.p,trial.s,generation+island+starts);
                if(!d.supplyFork)throw Blocked("no supply fork site");
                event["supply_fork"]=*d.supplyFork;
                if(!seen.insert(d.decisions().dump()).second)throw Blocked("duplicate arrangement");
            }else if(cfg.feedback&&(init||shrinking)&&!d.supplyFork&&!m.p.hw.splitters.empty()&&version<stop&&
                     (!supply||d.floor.area()<supply->floor.area())&&!supplyCuts(m.p,trial.s).empty()){
                // Keep the tightest eligible site. Resolve the actual fork
                // only when its own attempt is scheduled.
                supply=d;supplyOrigin=version;
                event["proposed_tree"]=true;
            }
            placing.stop();
            LocalFrontier localChoices{cfg,limit};
            d.realize(m.p,trial,fb,&cache,price,cfg.feedback?&localChoices:nullptr);
            if(!trial.forks.sites.empty())seen.insert(d.decisions(trial.forks.sites).dump());
            if(pending=="prune grid"&&!trial.grid.removed){
                event["phase"]="unchanged";
                result.events.push_back(move(event));
                continue;
            }
            if(cfg.feedback){
                if(!trial.powerEntry)compactEntry(m.p,trial);
                localChoices.resolve(m.p,trial);
                d.routeLeg=trial.routeLeg;
            }
            RoutePressure measured;
            auto metrics=check(m.p,trial,&cache,cfg.feedback?&measured.demand:nullptr);
            metrics["branch"]=branch;
            if(pending=="reroute from simulation")metrics["runtime_of"]=repairOrigin;
            metrics["island"]=island;metrics["generation"]=generation;metrics["version"]=version;
            metrics["direct"]=trial.s.direct.size();metrics["groups"]=m.banks.size();
            if(d.supplyFork)metrics["supply_fork"]=*d.supplyFork;
            if(d.grid!=GridPolicy::Local)
                metrics["power"]["policy"]=d.grid==GridPolicy::Reserve?"reserve":"cover";
            if(previousBill&&(controlProbe||probing||pending=="cover loads"||pending=="reserve grid"||pending=="prune grid"))
                metrics["power"]["total_saving"]=previousBill-trial.value.bill;
            if(d.exchange&&price)metrics["reroute_saving"]=previousBill-trial.value.bill;
            auto& eq=trial.sizing;
            metrics["sizing"]={{"belts",eq.belts},{"underground_pairs",eq.pairs},
                               {"arms",eq.arms},{"stacks",eq.stacks},{"saving",eq.saving}};
            metrics["routing_rounds"]=trial.routed.rounds;
            metrics["conflicts"]=trial.routed.conflicts;
            metrics["congestion_history"]={{"path_hits",trial.routed.conflicts},{"excess",trial.routed.excess},
                {"overloaded_resources",trial.routed.overloaded},{"peak_excess",trial.routed.peakExcess}};
            metrics["dual_stops"]=count_if(trial.s.tracks.begin(),trial.s.tracks.end(),
                [](auto& t){return t.mate>=0;})/2;
            event.update(metrics);
            if(cfg.feedback)measured.measure(m.p,trial,generation);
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
                // A randomized order can extend the body beyond its limit.
                // Test the unperturbed order on this initial packing
                // before a trim changes its exit clearances.
                if(init&&cfg.feedback&&leaderArea>limit){
                    auto v=d;
                    v.plan(m,rng,0);
                    if(!seen.contains(v.decisions().dump()))repairs.push_back({move(v),-1,Reason::Footprint});
                }
            }
            // An over-limit installation can guide a trim above, but must
            // never count towards the samples needed to close this branch.
            if(trial.value.bodyArea<=limit){
                // A complete sample set can already close. Spend a remaining
                // pass on a measured bottleneck without enlarging the batch.
                if(cache.simulate&&!probing&&version<stop&&feasible.size()+1>=size_t(cfg.samples)){
                    auto simulate=exchange(cache.simulate,{});
                    auto report=simulate(materialize(m.p,trial.s,trial.wires));
                    if(!report.is_null()){
                        set<string> affectedKeys;
                        if(!report.at("truncated").get<bool>()){
                            for(auto& [key,row]:report.at("materials").items())
                                if(row.at("blocked")>0||row.at("shortage")>0||row.at("expired_mean")>0)
                                    affectedKeys.insert(key);
                        }
                        auto& feedback=event["runtime_feedback"];
                        for(auto key:{"trials","steady","truncated","blocked","shortage","spoiled","pending"})
                            feedback[key]=report.at(key);
                        auto next=d;
                        set<string> belts;
                        for(auto& c:trial.s.circuits)if(!c.fluid&&affectedKeys.contains(c.key)&&
                                                       (p.stochastic||p.perish.contains(c.key))){
                            belts.insert(c.key);
                            next.expedited.insert(c.key);
                        }
                        feedback["materials"]=belts;
                        if(!belts.empty()){
                            next.routeLeg.reset();
                            int changed=shortenTransit(next,m,trial.s,belts);
                            if(!seen.contains(next.decisions().dump()))
                                repairs.push_back({move(next),changed,Reason::Runtime,version});
                        }
                    }
                }
                if(!localChoices.points.empty()){
                    auto base=d.decisions();
                    base.erase("route_leg");
                    localChoices.collect(m.p,base,{{"branch",branch},{"island",island},{"generation",generation},
                                                {"version",version},{"groups",m.banks.size()}},variants);
                    event["local_variants"]=localChoices.points.size();
                }
                auto key=layoutIdentity(m.p,trial);
                result.reviewed.push_back(key);
                layouts.insert(key);
                feasible.push_back({move(d),move(metrics),trial.value,move(measured),move(trial.forks.sites),trial.powerEntry});
                if(scanning)neighborhood.consider(recommend(feasible,cfg,parent));
            }
        }catch(const Blocked& e){
            if(init)branchTransfer(d,e.alternatives,true);
            if(cfg.feedback&&mapped&&choices&&!p.beacons.empty()&&(init||shrinking)&&
               (e.conflict==Conflict::Beacon||!fb.exits.ids.empty()||fb.failure.job>=0||
                fb.failure.excess>0||trial.grid.gap)){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                if(!choices->cover||d.floor.area()<choices->cover->plan.floor.area()){
                    if(auto moveCover=changeCover(d,m,trial,fb,e.group)){
                        event["cover_change"]=moveCover->plan.partition.avoid;
                        choices->cover=move(moveCover);
                        if(!request&&choices->empty()&&version+cfg.samples<=stop)
                            stop=min(stop,cfg.passes-cfg.samples);
                    }
                }
            }
            if(mapped&&init&&!leader&&version-startVersion>=cfg.samples)reserveChoices();
            event["phase"]="blocked";event["error"]=e.what();event["net"]=e.net;
            if(!mapped){
                mappingSeed.reset();
                event["stage"]="mapping";
                if(e.first>=0){
                    auto& mod=p.module(e.first);
                    auto& row=event["row"];
                    row={{"module",mod.key},{"first",e.first},{"count",e.count},{"depth",d.depth},{"opposed",d.opposed}};
                    for(auto& [id,mode]:d.partition.faces)if(p.module(id).first==mod.first)row["faces"]=mode;
                    for(auto& [id,mode]:d.partition.transfers)if(p.module(id).first==mod.first)row["transfer"]=mode;
                    if(auto it=d.partition.sockets.find(mod.first);it!=d.partition.sockets.end())row["sockets"]=it->second;
                }
            }
            if(!leader&&!request&&start==Start::Remap&&
               (!d.partition.faces.empty()||!d.partition.sockets.empty()||!d.partition.avoid.empty())){
                // A local change is one proposal, not a permanent override
                // of subsequent independent starts.
                mappingSeed.reset();
            }
            if(e.conflict!=Conflict::Other)event["constraint"]=constraintName(e.conflict);
            if(!fb.links.empty())event["routed"]=true;
            auto& fail=fb.failure;
            if(fail.excess>=0){
                event["excess"]=fail.excess;event["peak_excess"]=fail.peak;
                event["overloaded_resources"]=fail.resources.size();
                event["conflicting_paths"]=fail.jobs.size();
            }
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
            if(!mapped&&init&&!leader&&choices&&!choices->empty()&&version+cfg.samples<=stop){
                auto next=choices->take();
                pending=move(next.action);
                regroup=move(next.plan);
                result.events.push_back(move(event));
                continue;
            }
            if(probing){
                if(trial.grid.gap)event["power_gap"]=*trial.grid.gap;
                result.events.push_back(move(event));
                continue;
            }
            if(cfg.feedback&&mapped&&e.conflict==Conflict::Freshness&&opened<0){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                auto keys=ageSources(m.p,e.net);
                auto next=d;
                next.routeLeg.reset();
                next.expedited.insert(keys.begin(),keys.end());
                int changed=-1;
                if(next.expedited==d.expedited||seen.contains(next.decisions().dump()))
                    changed=shortenTransit(next,m,trial.s,keys);
                if(!seen.contains(next.decisions().dump()))
                    repairs.push_back({move(next),changed,Reason::Freshness,version});
            }
            if(cfg.feedback&&mapped&&e.conflict==Conflict::Controls&&d.grid!=GridPolicy::Cover){
                auto next=d;
                next.grid=GridPolicy::Cover;
                next.pruneGrid=false;
                next.routeLeg.reset();
                if(!seen.contains(next.decisions().dump()))
                    repairs.push_back({move(next),-1,Reason::Controls,version});
            }
            if(cfg.feedback&&mapped&&e.group>=0&&e.conflict==Conflict::FluidContact&&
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
            if(cfg.feedback&&mapped&&init&&e.group>=0&&e.conflict==Conflict::Capacity){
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
            if(cfg.feedback&&!fb.links.empty()){
                // A pair fighting over one cell contributes one excess,
                // not two hits. Keep the original radius of two disputed
                // pairs on a trim and ten before the first legal routing.
                bool access=fail.job>=0;
                bool nearEdge=shrinking&&!access&&fail.excess>0&&fail.excess<=2;
                bool startup=!leader&&(access||(fail.excess>0&&fail.excess<=10))&&
                             ((!access&&fail.excess<bestConflict)||(repairs.empty()&&init));
                if(nearEdge||startup){
                    if(!access)bestConflict=fail.excess;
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
                if(!leader&&!regroup&&repairs.empty()&&!powerRepair&&(access||fail.excess>0)){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    RoutePressure conflict;
                    for(int id:affected(fb)){
                        int group=trial.s.tracks.at(id).group;
                        if(group>=0)conflict.stops.push_back({id,group,0});
                    }
                    if(reopen(d,m,conflict))event["regroup"]=pending;
                }
            }
        }
        result.events.push_back(move(event));
        if(!cfg.feedback&&!leader)break;
    }
    close(version,neighborhood.complete?"neighborhood scanned":!cfg.feedback?"feedback off":
          version>=cfg.passes?"budget":version>=stop?"other branches":"no more proposals");
}

Batch fitBatch(const Problem& p,Settings cfg,int limit,int island,int generation,FitWorkspace& cache){
    Batch result;
    int version=0;
    set<string> seen;
    optional<FitResult> parent,other,explorer;
    optional<Remap> change;
    bool scanOther=true;
    if(!cache.restart&&!cache.front.empty()){
        parent=recommend(cache.front,cfg);
        cfg.shareBeacons=parent->plan.partition.beaconRows;
        if(cfg.feedback&&cache.front.size()>1){
            auto* a=&cache.front.front();auto* b=&cache.front.back();
            if((island+generation)%2)swap(a,b);
            other=parent->plan.decisions(parent->forks)==a->plan.decisions(a->forks)?*b:*a;
        }
        if(cfg.feedback){
            if(other&&other->metrics.at("grouping")!=parent->metrics.at("grouping")){
                other=cache.alternative(cfg,&*other);
                // An alternate frontier point is already competitive. Check
                // its immediate moves. A dominated representative of that
                // grouping still needs independent packing and routing.
                scanOther=other&&ranges::any_of(cache.front,[&](const FitResult& point){
                    return point.metrics.at("generation")==other->metrics.at("generation")&&
                           point.metrics.at("version")==other->metrics.at("version");
                });
            }else explorer=cache.alternative(cfg,nullptr);
        }
    }
    if(cache.restart&&cache.unfinished&&cfg.passes>cfg.samples){
        parent=move(cache.unfinished);
        cfg.shareBeacons=parent->plan.partition.beaconRows;
    }
    cache.unfinished.reset();
    cache.explorers.clear();
    auto propose=[&](const FitResult& origin,int phase){
        auto d=origin.plan;
        d.pruneGrid=false;
        auto& base=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
        auto action=changeGrouping(d,base,origin.pressure,phase);
        if(!action.empty())change=Remap{move(d),move(action),&base};
    };
    if(parent&&cfg.feedback){
        int phase=generation-1+island;
        propose(cache.restart?*parent:cache.front[phase%cache.front.size()],phase);
    }
    bool cover=!p.beacons.empty()&&cfg.feedback;
    int waiting=int(bool(change))+int(bool(explorer))+int(bool(other))+int(cover);
    RemapQueue transfer{{},{},cfg.passes,island+generation*cfg.islands};
    refine(p,cfg,limit,island,generation,cache,parent?&*parent:nullptr,version,seen,result,waiting,
           nullptr,false,false,&transfer);
    if(!transfer.empty())++waiting;
    if(!parent&&cfg.feedback&&cfg.aspect&&!cache.front.empty()&&
       ranges::none_of(cache.front,[&](const auto& point){return !cfg.band(point.metrics,true);})){
        propose(recommend(cache.front,cfg),0);
        if(change)++waiting;
    }
    // A finite share for each remaining branch. Return unused attempts
    // immediately. A failed child cannot erase a closed parent or sibling.
    auto visit=[&](const FitResult* from,const Remap* remap,bool scan,bool vary){
        int minimum=cfg.samples+int(from!=nullptr);
        int left=cfg.passes-version;
        // Keep an independent sample set for the new mapping. Spend
        // remaining moves on the other competitive grouping if present.
        int share=!vary&&remap&&other&&scanOther&&!explorer?minimum:max(minimum,left/waiting);
        --waiting;
        if(left<minimum||(from&&seen.contains(from->plan.decisions(from->forks).dump())))return;
        Settings budget=cfg;
        budget.passes=version+min(left,share);
        refine(p,budget,limit,island,generation,cache,from,version,seen,result,0,remap,scan,vary);
    };
    // A concrete cover conflict has priority over an unguided regroup
    // once this mapping has supplied its required layout samples.
    if(cover&&transfer.cover&&!result.closed.empty()&&cfg.passes-version<cfg.samples*waiting){
        visit(nullptr,&*transfer.cover,false,true);
        cover=false;
    }
    if(!transfer.empty()){
        int end=version+max(cfg.samples,(cfg.passes-version)/waiting);
        end=min(end,cfg.passes);
        --waiting;
        while(!transfer.empty()&&version+cfg.samples<=end){
            auto next=transfer.take();
            Settings budget=cfg;
            int left=end-version;
            // The starts rotate their first decision. Share breadth across
            // them before shortening the local refinement of every sibling.
            int perStart=1+int(transfer.pending.size())/cfg.islands;
            int branches=min(perStart,max(1,left/(cfg.samples+1)));
            budget.passes=version+left/branches;
            refine(p,budget,limit,island,generation,cache,nullptr,version,seen,result,0,&next,false,false,&transfer);
        }
    }
    if(change)visit(nullptr,&*change,false,false);
    if(explorer)visit(&*explorer,nullptr,true,false);
    if(other)visit(&*other,nullptr,scanOther,false);
    if(cover)visit(nullptr,transfer.cover?&*transfer.cover:nullptr,false,true);
    cache.restart=result.closed.empty();
    return result;
}

}
