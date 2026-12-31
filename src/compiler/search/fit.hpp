#pragma once
#include "search/permutation.hpp"
#include "search/arrangement.hpp"
#include "search/joint.hpp"
#include "search/partition_domain.hpp"
#include "search/packing.hpp"
#include "search/port_layout.hpp"
#include "routing/pressure.hpp"
#include <functional>
#include <fcc/model.hpp>
#include <fcc/cancellation.hpp>

namespace physical {

// Route owners refer to physical track ids. Changing one orientation moves
// both endpoints, so regenerate all requests and boundary choices together.
vector<int> affected(const RouteFeedback& fb){
    vector<int> tracks;
    auto add=[&](int job){
        fb.owners(job,[&](int id){tracks.push_back(id);});
    };
    if(fb.failure.job>=0)add(fb.failure.job);
    if(fb.failure.cut.violated())for(int j:fb.failure.cut.jobs)add(j);
    else for(int j:fb.failure.witness.size()==2?fb.failure.witness:fb.failure.jobs)add(j);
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
    set<string> blockedNets;
    vector<pair<int,string>> transfers;
    struct Leg {Point here,there;int other;double flow;};
    vector<vector<Leg>> spans;
    vector<Point> ports;
    struct Post {Point pos;int kind;bool leaf;};
    vector<Post> posts;
    TransportDemand demand;
    bool controls=false,hasBeltRoutes=false;
    int generation=0,version=0;
    void measure(const Problem& p,const Trial& trial,int round,const vector<double>& traffic){
        generation=round;version=trial.s.version;
        stops.clear();
        const auto& s=trial.s;
        controls=!s.meters.empty()||!s.controls.empty()||!s.transferLimits.empty();
        posts.clear();
        if(!trial.wires.empty()){
            vector<bool> pinned(s.assets.size());
            for(auto [a,b]:trial.wires)pinned[a]=true;
            for(auto [a,b,color]:s.signals)for(int id:{a,b})
                if(id>int(s.machines.size()))pinned.at(id-s.machines.size()-1)=true;
            for(auto [a,i,b,j]:s.meterWires)pinned.at(a)=pinned.at(b)=true;
            auto remember=[&](int id){
                auto& v=s.assets[id];
                auto* pole=p.hw.pole(v.name);
                require(pole!=nullptr,"unknown installed pole");
                posts.push_back({v.p,int(pole-p.hw.poles.data()),!pinned.at(id)});
            };
            remember(trial.wires.front()[0]);
            for(auto edge:trial.wires)remember(edge[1]);
        }
        hasBeltRoutes=!trial.routed.legs.empty();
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
        auto link=[&](int id,int far,Point here,Point there,double flow){
            if(id<0)return;
            int bank=s.tracks.at(id).group;
            if(bank<0||(far>=0&&bank==s.tracks.at(far).group))return;
            if(bank>=int(spans.size()))spans.resize(bank+1);
            spans[bank].push_back({here,there,far<0?-1:s.tracks.at(far).group,flow});
        };
        for(auto& leg:trial.routed.legs){
            int bill=0;
            for(int i=leg.begin;i<leg.end;++i)bill+=p.hw.prices.at(s.assets.at(i).name);
            if(leg.src>=0)incident[leg.src]+=bill;
            if(leg.dst>=0)incident[leg.dst]+=bill;
            if(leg.begin<leg.end){
                auto a=s.assets.at(leg.begin).p,z=s.assets.at(leg.end-1).p;
                // The first routed tile may itself be the depositing tap.
                // Its outgoing flow belongs to this link in both directions
                // of the geometric estimate, not to the whole material net.
                double rate=traffic.at(leg.begin);
                link(leg.src,leg.dst,a,z,rate);link(leg.dst,leg.src,z,a,rate);
            }
        }
        ports=installedPorts(s);
        for(auto& c:s.circuits){
            int tree=0;
            if(c.fluid)for(int i:c.path)tree+=p.hw.prices.at(s.assets.at(i).name);
            for(int id:c.tracks)stops.push_back({id,s.tracks[id].group,tree+incident[id]});
        }
        ranges::stable_sort(stops,greater<>(),&Stop::cost);
        transfers.clear();
        {
            set<pair<int,string>> tried;
            for(auto& stop:stops){
                auto& t=s.tracks[stop.track];
                if(!stop.cost||t.dir<0||!p.directMaterial(t.key)||t.taps.empty())continue;
                auto& u=t.taps.front();
                if(u.machine<0||u.amount>=0)continue;
                auto& sink=p.module(u.machine);
                if(!Netlist::transferable(p,sink))continue;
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
            auto penalty=[&](Point pos){return channelPressure(pos,box,hot);};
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
        if(c.network){
            for(int i=0;i<int(s.network->plan.links.size());++i)if(s.network->streams[i].contains(c.key)){
                auto& e=s.network->plan.links[i];
                if(e.from<0&&e.to<0)continue;
                connect(linkEnd(s,e.from,e.out,true).first,linkEnd(s,e.to,e.in,false).first,
                        e.from<0?-1:s.tracks[e.from].group,e.to<0?-1:s.tracks[e.to].group);
            }
            continue;
        }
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
    for(auto& [id,v]:m.offsets)all<<'+'<<id<<'/'<<v[0]<<'/'<<v[1]<<'/'<<v[2];
    for(auto& [id,mode]:m.faces)all<<'%'<<id<<'/'<<mode;
    for(auto& [site,rank]:m.siteDomain.used){
        auto& [kind,id,index]=site;
        all<<'?'<<kind.size()<<':'<<kind<<'/'<<id<<'/'<<index<<'/'<<rank;
    }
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
    bool fixedJunctions()const{return !forks.empty()||!plan.supplyForks.empty()||!plan.network.devices.empty();}
};
// Rank a closed batch with the same area, cost and shape comparison used for delivery.
const FitResult& recommend(const vector<FitResult>& points,const Settings& cfg,const FitResult* anchor=nullptr){
    Finalists choices;
    if(anchor)choices.start(cfg,anchor->score,anchor->metrics);
    for(size_t i=0;i<points.size();++i)choices.add(cfg,points[i].score,points[i].metrics,i);
    auto id=choices.winner();
    return id==Finalists::anchor?*anchor:points.at(id);
}
// The observer is borrowed for one synchronous search. Multiple islands
// may notify concurrently. No stop request is derived from layout quality.
struct SearchObserver {
    const fcc::Progress* progress=nullptr;
    int batches=0;
    void update(bool finishedBatch)const{
        if(!progress)return;
        fcc::checkStop(progress->stop);
        if(progress->search)progress->search(finishedBatch,batches);
    }
    bool watching()const{return progress&&bool(progress->reviewed);}
    static shared_ptr<const fcc::SearchPreview> snapshot(const Problem& p,const Trial& t,const J& metrics){
        using View=fcc::SearchPreview;
        auto view=make_shared<View>();
        auto& origin=metrics.at("body_origin");
        auto& span=metrics.at("body_span");
        const Point offset{origin.at(0),origin.at(1)};
        view->width=span.at(0);view->height=span.at(1);
        auto& s=t.s;
        view->machines=int(s.machines.size());
        view->rects.reserve(s.machines.size()+s.assets.size());
        auto add=[&](Point q,Point extent,View::Kind kind){
            q=q-offset;
            if(q.x>=0&&q.y>=0&&q.x+extent.x<=view->width&&q.y+extent.y<=view->height)
                view->rects.push_back({q.x,q.y,extent.x,extent.y,kind});
        };
        for(int i=0;i<view->machines;++i){
            auto& m=s.machines[i];
            add(m.origin,p.module(i).extent(m.turn),View::Machine);
        }
        set<string> outputs;
        for(auto& c:s.circuits)if(c.output&&!c.through)outputs.insert(c.key);
        // Outline transport channels, not each inserter, control and utility
        // on either side of them. The full entity view lives in the archive.
        for(auto& a:s.assets){
            if(a.beacon<0&&!p.hw.grades.contains(a.name)&&!p.hw.splitters.contains(a.name)&&
               a.name!=p.hw.pipe&&a.name!=p.hw.buried&&a.name!=p.hw.pump)continue;
            int n=p.hw.side(a.name);
            auto kind=a.beacon>=0?View::Beacon:outputs.contains(a.net)?View::Output:View::Logistics;
            add(a.p,{n,n},kind);
            if(a.branchSide)add(a.other(),{1,1},kind);
        }
        return view;
    }
    void accept(const Problem& p,const Trial& trial,const J& metrics)const{
        if(watching())progress->reviewed(trial.value.bodyArea,[&]{return snapshot(p,trial,metrics);});
    }
};
// Per-island state stays inside one job. No previous blueprint is consulted.
// Bank geometry and demand are immutable for the lifetime of Problem.
struct RemapQueue;
struct FitWorkspace : SearchWork {
    SearchObserver observer;
    function<J(const Problem&,const Trial&,const J&)> simulate;
    mt19937 edits;
    DirectSites::Cache sites;
    using RowKey=tuple<int,bool,int,Partition>;
    map<RowKey,Mapping> banks;
    struct Rejection {Blocked cause;bool pending;};
    map<RowKey,Rejection> rejected;
    shared_ptr<RemapQueue> remaps;
    map<string,BoundaryQueue> boundaries;
    CapacitySearch capacities;
    int skipped=0,skippedChoices=0,provenSkips=0;
    int plant=0,start=0;
    int mappings=0,preparations=0,parents=0;
    bool restart=false,deepen=false;
    // A parent retains its generation and version when carried over. Avoid
    // retesting the same rigid movement after a partial local scan.
    // Generation/version identify the immutable center in this island.
    // Include the whole set of target poses, even across a contact chain.
    using Motion=tuple<int,int,vector<array<int,4>>>;
    set<Motion> motions;
    int reusedMoves=0,tileSkips=0;
    size_t displacementWork=0;
    JointNeighborhood::Work jointWork;
    PortSpace::Work ports;
    // Keep separate continuations for different partial installations.
    // Progress orders the queue, it never counts as an independent trial
    // for a different branch or generation.
    struct Opening {
        FitResult seed;
        int missing;
        BoundaryQueue remaining;
    };
    deque<Opening> unfinished;
    // Only the frozen proposal changes queues. Its mapping, pose, allocation
    // and prefix move together. No accepted sample is transferred with it.
    long long issued=0,resumedTrees=0;
    // Each exposed product of decisions needs a turn (port, port plus
    // tree, or tree alone). A large tree frontier must not hide a newly
    // exposed combination. Within a family use FIFO.
    static size_t family(const SupplyDomain& cut){
        if(cut.networks)return 0;
        return cut.plan.network.empty()?2:1;
    }
    array<int,3> topologyVisits{};
    optional<SupplyDomain> takeTopology(){
        vector<SupplyDomain>* source=nullptr;
        size_t index=0;
        tuple<int,size_t,long long> priority{};
        auto inspect=[&](BoundaryQueue& q){
            for(size_t i=0;i<q.cuts.size();++i){
                auto& cut=q.cuts[i];
                // Within a fresh batch the ordinary tree wins ties. Give
                // its sibling the first tie on resumption.
                auto kind=family(cut);
                auto rank=tuple{topologyVisits[kind],kind,cut.sequence};
                if(!source||rank<priority){source=&q.cuts;index=i;priority=rank;}
            }
        };
        for(auto& [_,q]:boundaries)inspect(q);
        for(auto& opening:unfinished)inspect(opening.remaining);
        if(!source)return {};
        auto cut=move((*source)[index]);
        ++topologyVisits[family(cut)];
        source->erase(source->begin()+index);
        return cut;
    }
    Opening resumeOpening(){
        auto next=ranges::min_element(unfinished,{},&Opening::missing);
        auto parent=move(*next);
        unfinished.erase(next);
        return parent;
    }
    // A fully installed, over-area point is useful for moving the boundary.
    // It must not compete for the quota of partially sampled legal parents.
    deque<FitResult> areaRepairs;
    vector<FitResult> front,explorers;
    void offer(const Settings& cfg,const FitResult& r){
        // Keep the preceding generation's starts separate from delivery
        // dominance. At most one extra start receives a budget per island.
        explorers.push_back(r);
        auto dominates=[&](const FitResult& a,const FitResult& b){
            auto x=cfg.preference(a.metrics),y=cfg.preference(b.metrics);
            if(x!=y)return x<y;
            auto sa=cfg.shapeLoss(a.metrics),sb=cfg.shapeLoss(b.metrics);
            auto da=fcc::economy::holding(a.metrics),db=fcc::economy::holding(b.metrics);
            auto ra=fcc::economy::exposure(a.metrics),rb=fcc::economy::exposure(b.metrics);
            auto ta=fcc::economy::returnDelay(a.metrics),tb=fcc::economy::returnDelay(b.metrics);
            if(sa>sb||da>db||ra>rb||ta!=tb)return false;
            // An extra tower may buy a smaller or less expensive installation.
            if(a.metrics.contains("machine_count")&&a.score.beacons>b.score.beacons)return false;
            if(a.score.bodyArea==b.score.bodyArea&&a.score.effort==b.score.effort)
                return sa<sb||da<db||ra<rb||cfg.candidate(a.score,a.metrics).tieBreak()<=cfg.candidate(b.score,b.metrics).tieBreak();
            return fcc::economy::dominates(a.score.bodyArea,a.score.effort,b.score.bodyArea,b.score.effort);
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
                       a.floor.width==b.floor.width&&a.floor.height==b.floor.height&&a.floor.poses==b.floor.poses&&
                       v.powerEntry==f.powerEntry&&a.decisions(v.forks)==b.decisions(f.forks);
            });
        });
        if(explorers.empty())return {};
        const auto& best=recommend(explorers,cfg);
        if(endpoint)return best;
        // Delivery already has the shortest installed route. For the second
        // start, an equally priced body on a tighter routing grid exposes
        // different edge moves. Keep the economic and shape tradeoffs intact.
        auto compact=[](const FitResult& v){
            return pair{v.score.area,v.metrics.at("topology").at("infrastructure").get<int>()};
        };
        const FitResult* seed=&best;
        for(auto& v:explorers)if(v.score.bodyArea==best.score.bodyArea&&v.score.effort==best.score.effort&&
           cfg.preference(v.metrics)==cfg.preference(best.metrics)&&cfg.shapeLoss(v.metrics)==cfg.shapeLoss(best.metrics)&&
           compact(v)<compact(*seed))seed=&v;
        return *seed;
    }
    const Mapping* lastMap=nullptr;
    LayoutDecision previous;
    FactoryState prepared;
    shared_ptr<const TransportSearch> preparedTopology;
    SupplyBranches preparedForks;

    static RowKey rowKey(int depth,bool opposed,int gap,const Partition& choice){
        auto key=choice;
        // Reserving a different pole does not change the row geometry
        // until a row acquires service strips for that pole's reach.
        if(!key.poleGeometry())key.powerPrototype.clear();
        return {depth,opposed,gap,move(key)};
    }
    const Mapping& rows(const Problem& p,int depth,bool opposed,int gap=2,const Partition& choice={},bool preview=false){
        Timer timer(&mappingTime);
        ++mappings;
        auto key=rowKey(depth,opposed,gap,choice);
        try{
            return banks.try_emplace(key,p,depth,opposed,gap,get<3>(key),&sites).first->second;
        }catch(const Blocked& e){
            // Only mapping is deterministic before a pose exists. A failed
            // placement, schedule or route must not eliminate this partition.
            rejected.try_emplace(move(key),e,preview);
            throw;
        }
    }
    void prepare(const Arrangement& d,const Mapping& m,Trial& trial,int version){
        Timer timer(&preparing);
        // Effort changes the router only. Any geometry, assignment or port
        // change invalidates the pre-route resource and shipment accounting.
        if(lastMap==&m&&previous.sameBinding(d)&&preparedForks==d.supplyForks){
            trial.s=prepared;
            trial.topology=preparedTopology;
            trial.s.powerPrototype=d.partition.powerPrototype;
            trial.s.version=version;
            ++preparations;
        }else{
            d.prepare(m,trial,version);
            lastMap=&m;
            previous=d;
            prepared=trial.s;
            preparedTopology=trial.topology;
            preparedForks=d.supplyForks;
        }
    }
    void accumulateInto(J& total)const{
        SearchWork::accumulateInto(total);
        J mapping={{"bank_lookups",mappings},{"bank_builds",banks.size()},
                {"rejected_mappings",rejected.size()},{"skipped_mappings",skipped},{"skipped_choices",skippedChoices},
                {"prepared_hits",preparations},{"parent_hits",parents},{"proven_skips",provenSkips},
                {"reused_moves",reusedMoves},{"tile_conflict_skips",tileSkips},{"pose_checks",displacementWork},
                {"joint_translation_work",jointWork.spent[0]},{"joint_rotation_work",jointWork.spent[1]},
                {"joint_exchange_work",jointWork.spent[2]},{"joint_relocation_work",jointWork.spent[3]},
                {"joint_factor_queries",jointWork.queries},{"joint_factor_hits",jointWork.hits},
                {"joint_shell_work",jointWork.shellWork},{"joint_shell_poses",jointWork.shellPoses},
                {"joint_pages_used_up",jointWork.limited},
                {"port_parents",ports.parents},{"port_structures",ports.options},
                {"port_proposed",ports.proposed},{"port_attempted",ports.started},{"port_resumed",ports.resumed},
                {"tree_resumed",resumedTrees},
                {"port_pending",ports.proposed-ports.started},{"port_unexpanded_ranges",ports.prefixes},
                {"port_installed",ports.installed},{"port_reviewed",ports.reviewed},
                {"graph_constructed",ports.open},{"graph_revisions",ports.revised},
                {"graph_feedback",ports.guided},
                {"graph_explorations",ports.explored},{"graph_closed",ports.closed},
                {"graph_unresolved",ports.unsolved},{"graph_reconnections",ports.matched},
                {"graph_limited",ports.limited},{"graph_fixed_conflicts",ports.proven},
                {"flow_cycles",ports.cycles},{"flow_coupled_blocks",ports.blocks},{"flow_pivots",ports.pivots},
                {"port_multi_material",ports.combined},{"port_pose_changes",ports.moved},
                {"port_generation_work",ports.generation},{"port_route_expansions",ports.routing}};
        for(auto& [k,n]:mapping.items())total[k]=total.value(k,0LL)+n.get<long long>();
    }
};

// Only a proven lower bound on a *finished* body may preempt routing.
// Review requires each stationary tap and solid outlet on its path. An
// inlet can move, an opposed outlet can retract, and Cover can slide taps.
bool boundedLeaf(const Settings& cfg,int limit,const Arrangement& d,const Mapping& m,
                 const FactoryState& s,const vector<FitResult>& feasible,J& event){
    auto& p=m.p;
    // A larger layout can still win a simulation or pass external acceptance
    // when the smaller one fails. Only the hard area limit survives then.
    bool areaOnly=cfg.staticRanking&&!p.competingItems&&p.perish.empty()&&!p.stochastic&&!p.sortQualities&&
                  !p.hw.construction.captured()&&p.hw.variants.empty()&&!p.optimizeBeacons;
    if(!areaOnly&&s.width*s.height<=limit)return false;
    int lower=0;
    if(overArea(limit,d,m,s,lower,event))return true;
    // Without a price catalog, premium choices or machine filtering,
    // the rank of a zero-shape witness strictly improves with smaller
    // area for ANY shared area ideal. A partial bill cannot prove this.
    if(areaOnly)for(auto& r:feasible)
        if(r.score.bodyArea<lower&&cfg.preference(r.metrics)==Settings::Rank{0,0}&&cfg.shapeLoss(r.metrics)==0){
            event["witness"]={r.metrics.at("generation"),r.metrics.at("version")};
            event["witness_area"]=r.score.bodyArea;
            return true;
        }
    return false;
}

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
    for(auto& [_,v]:d.supplyForks)v.trunk=v.trunk-Point{edge==3,edge==0};
    for(auto& v:d.network.devices)v.p=v.p-Point{edge==3,edge==0};
    f.width=w;f.height=h;
    return true;
}

// Remove one site row or column even when an end bank touches it. Push
// the affected banks inward by one tile and propagate contact until the
// first free gap. Routing and power are rebuilt from the new positions.
bool packEdge(Arrangement& d,const Mapping& m,int edge,int reserve){
    auto& f=d.floor;
    int n=int(m.banks.size());
    set<int> wave;
    Point inward=delta[(edge+2)%4];
    for(int i=0;i<n;++i){
        auto& r=f.poses[i];
        Point lo=r.pos,hi=lo+m.banks[i].box(r.turn);
        int gap=array{lo.y,f.width-hi.x,f.height-hi.y,lo.x}[edge];
        if(gap<=reserve)wave.insert(i);
    }
    if(wave.empty()||int(wave.size())==n)return false;
    BankCells fixed(m,f);
    if(!fixed.expand(m,f,wave,inward))return false;
    for(int i:wave)f.poses[i].pos=f.poses[i].pos+inward;
    return int(wave.size())<n&&trim(d,m,edge);
}

// This window includes the I/O strips and routing whitespace. The user's
// area bound applies to the installed body, after routing and power.
Point siteEnvelope(const Mapping& m,int cells,int starts,double ratio){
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
    return {width,height};
}
int siteBudget(const Mapping& m,int cells,int starts,double ratio){
    auto size=siteEnvelope(m,cells,starts,ratio);
    return int(min<int64_t>(gridLimit,int64_t(size.x)*size.y));
}

// Price the spread of withdrawals on the last closed placement. The same
// splitter computes the new shares, so neither port counts nor rates change.
bool regroupFeeds(Arrangement& d,const Mapping& m,const set<string>& focus){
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
        if(!focus.empty()&&!focus.contains(key))continue;
        int dir=m.p.entry(key).dir;
        vector<int> ids;
        for(int id:order)if(!m.feeds.get(id,key).empty())ids.push_back(id);
        auto lane=[&](int id){return laneAt(centers[id],dir);};
        if(ranges::is_sorted(ids,{},lane))continue;
        ranges::stable_sort(ids,{},lane);
        InletPlan next(m.p,m.graph.load,order,d.partition.inlets,key,ids);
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
        edit.handoffs.reset();
        edit.directOrder.clear();
        edit.partial=true;
        edit.directSink=id;edit.directKey=key;edit.released.erase(id);
        try{
            Netlist next(m.p,edit);
            d.partition=move(edit);
            return true;
        }catch(const Blocked&){}
    }
    return false;
}
// A direct hand may force otherwise identical stations into several
// isolated banks. Compare an unbound row before trimming empty margins.
int splitReceiver(const Mapping& m){
    map<int,pair<int,int>> costs;
    for(auto& b:m.banks)if(!b.direct.empty()){
        int id=m.p.module(b.direct.front().flow.to).first;
        auto& [count,waste]=costs[id];
        ++count;
        waste+=b.size.x*b.size.y;
        for(auto& [device,_]:b.devices){
            auto [w,h]=m.p.module(device).dimensions;
            waste-=w*h;
        }
    }
    int best=-1,area=0;
    for(auto& [id,v]:costs)if(v.first>1&&v.second>area){best=id;area=v.second;}
    return best;
}
bool releaseRow(Arrangement& d,int id){
    if(d.partition.handoffs)return erase_if(*d.partition.handoffs,[&](auto& edge){return get<2>(edge)==id;})>0;
    if(id<0||!d.partition.released.insert(id).second)return false;
    if(id==d.partition.directSink){d.partition.directSink=-1;d.partition.directKey.clear();}
    return true;
}
// Rebuild from stable machine identities, including direct-arm loads,
// shared tracks and flow cuts incident to a changed group.
string changeGrouping(Arrangement& d,const Mapping& m,const RoutePressure& pressure,int phase){
    if(pressure.version>0){
        if(phase%2==0&&regroupFeeds(d,m,pressure.blockedNets))return "regroup inlets";
        if(exchangeDirect(d,m,pressure))return "exchange direct";
        if(phase%2&&regroupFeeds(d,m,pressure.blockedNets))return "regroup inlets";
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
                if(releaseRow(d,sink))return "release direct";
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

struct Remap {
    Arrangement plan;
    string action;
    const Mapping* base;
    bool transfer=false,repeat=false;
    DeliveryTargets dedicated;
    bool optionalInterface=false;
};

optional<Remap> divideSupply(const Mapping& m,const Arrangement& root,size_t width,const set<string>& focus={}){
    Remap next{root,"partition by delivery",nullptr};
    next.dedicated=DeliverySpace::expose(m,next.plan.partition,width,focus);
    if(next.dedicated.empty())return {};
    return next;
}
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
    // Changing flow alone leaves every anchor intact. That is the exact
    // identity projection, not a reason to replace the board. Only the first
    // proposal gets it; further starts still generate new packings.
    if(!retained)return 0;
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
        vector<pair<int,Pose>> others;
        bool swapSlots=false,sharePower=false;
        double workChange=0;
    };
    optional<FitResult> center;
    vector<Move> moves;
    size_t next=0;
    int tested=0,collisions=0;
    bool complete=false;
    void reset(const FitResult& origin){
        center=origin;next=0;complete=false;moves.clear();
    }
    // An installed junction changes the occupied cells and the admissible
    // connections. The cheaper center does not subsume that motion domain.
    // Compare representatives within each class, without changing the
    // global recommendation or using the class as an equivalence key.
    void selectAlternate(const FitResult& focus,const vector<FitResult>& points,const Settings& cfg){
        Finalists other;
        for(size_t i=0;i<points.size();++i)if(points[i].fixedJunctions()!=focus.fixedJunctions())
            other.add(cfg,points[i].score,points[i].metrics,i);
        if(!other.ids.empty())reset(points[other.winner()]);
    }
    // Count only leaf poles whose last dependent machine or arm can move
    // into other installed supply squares. This orders proposals, it never
    // deletes a pole or rejects a pose. The new grid and wires are solved
    // and priced again after actual routing.
    void rankSupply(const Mapping& m,const vector<vector<Point>>& cells){
        auto& posts=center->pressure.posts;
        if(posts.size()<2||moves.empty())return;
        auto& f=center->plan.floor;
        auto& hw=m.p.hw;
        auto pole=[&](int i)->const Hardware::Pole&{return hw.poles.at(posts[i].kind);};
        vector<int> at(f.area(),-1);
        for(int i=0;i<int(posts.size());++i){
            auto pos=posts[i].pos;
            for(int y=0;y<pole(i).size;++y)for(int x=0;x<pole(i).size;++x)
                at.at((pos.y+y)*f.width+pos.x+x)=i;
        }
        // A single consumer served by two poles does not pin either one.
        auto exclusive=[&](int id,const Pose& pose,auto visit){
            auto& b=m.banks[id];
            auto load=[&](Point q,Point size){
                int only=-1;
                for(int i=0;i<int(posts.size());++i)if(covers(q,posts[i].pos,pole(i),size)){
                    if(only>=0)return;
                    only=i;
                }
                visit(only);
            };
            for(auto& [device,ref]:b.devices)if(m.p.module(device).electric){
                auto machine=b.placed(m.p,device,ref,pose);
                load(machine.origin,m.p.module(device).extent(machine.turn));
            }
            for(auto& ref:b.assets)if(hw.poweredPort(ref.name)){
                auto v=b.placed(m.p,ref,pose);
                Point extent=Point{1,1}*hw.side(v.name);
                if(hw.twoTiles(v.name))extent=extent+secondCell(v.p,v.dir)-v.p;
                load(v.p,extent);
            }
        };
        vector<vector<int>> own(m.banks.size());
        vector<int> count(posts.size());
        for(int i=0;i<int(m.banks.size());++i)exclusive(i,f.poses[i],[&](int j){
            if(j>=0&&posts[j].leaf){own[i].push_back(j);++count[j];}
        });
        vector<int> change(posts.size());
        for(auto& v:moves){
            if(own[v.bank].empty()&&ranges::none_of(v.others,[&](auto& o){return !own[o.first].empty();}))continue;
            bool clear=true;
            vector<int> touched;
            auto shift=[&](int i,const Pose& pose){
                for(auto local:cells[i]){
                    auto q=m.banks[i].position(pose,local);
                    if(at.at(q.y*f.width+q.x)>=0){clear=false;return;}
                }
                for(int j:own[i]){--change[j];touched.push_back(j);}
                exclusive(i,pose,[&](int j){
                    if(j<0)clear=false;
                    else {++change[j];touched.push_back(j);}
                });
            };
            shift(v.bank,v.pose);
            for(auto& [other,pose]:v.others)if(clear)shift(other,pose);
            for(int j:touched){
                if(clear&&count[j]&&count[j]+change[j]==0)v.sharePower=true;
                change[j]=0;
            }
        }
    }
    void rank(const Mapping& m){
        auto& f=center->plan.floor;
        auto& legs=center->pressure.spans;
        BankCells fixed(m,f);
        auto& [cells,owners]=fixed;
        // The two cells of a recorded splitter stay fixed. Ports can
        // move, so use their current positions only to order proposals.
        auto reserve=[&](const ForkSite& site){
            for(auto q:{site.trunk,site.leaf()})owners.at(q.y*f.width+q.x)=int(m.banks.size());
        };
        for(auto& site:center->forks)reserve(site);
        for(auto& [_,site]:center->plan.supplyForks)reserve(site);
        for(auto& device:center->plan.network.devices)for(int face:{0,1}){
            Point q=device.cell(face);
            owners.at(q.y*f.width+q.x)=int(m.banks.size());
        }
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
            set<int> region{i};
            auto shift=v.pos-old.pos;
            if(!fixed.expand(m,f,region,shift,step<4?-1:v.turn,&displaces,port)){++collisions;continue;}
            // Only legs crossing the moving boundary change their length.
            // The actual circuits, power and routing are rebuilt for the move.
            Move proposal{i,v,displaces,0};
            for(int id:region){
                auto origin=f.poses[id],placed=origin;
                if(id==i)placed=v;
                else{
                    placed.pos=placed.pos+shift;
                    proposal.others.emplace_back(id,placed);
                }
                if(id>=int(legs.size()))continue;
                int turn=abs(placed.turn-origin.turn);
                auto& group=m.banks[id];
                for(auto [here,there,other,flow]:legs[id])if(!region.contains(other)){
                    auto local=rotateBy(here-origin.pos+corner(group.size,origin.turn),4-origin.turn);
                    int change=distance(group.position(placed,local),there)-distance(here,there);
                    proposal.distanceChange+=change+min(turn,4-turn);
                    proposal.workChange+=change*flow;
                }
            }
            moves.push_back(move(proposal));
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
            double workChange=0;
            auto savings=[&](int id,Point shift,int mate,Point otherShift){
                int value=0;
                if(id<int(legs.size()))for(auto [here,there,other,flow]:legs[id]){
                    if(other==mate&&id==j)continue;
                    int saved=distance(here,there)-distance(here+shift,other==mate?there+otherShift:there);
                    value+=saved;
                    workChange-=flow*saved;
                }
                return value;
            };
            int benefit=savings(i,forward,j,back);
            benefit+=savings(j,back,i,forward);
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
            if(clear(i,a)&&clear(j,b))moves.push_back({i,a,displaces,-benefit,{{j,b}},true,false,workChange});
        }
        rankSupply(m,cells);
        ranges::stable_sort(moves,{},[](const Move& v){
            return tuple{v.swapSlots&&v.distanceChange>=0&&!v.sharePower,
                         v.displaces,!v.sharePower,v.distanceChange,v.workChange,v.others.size()};
        });
    }
    bool propose(const Mapping& m,Arrangement& d,const set<string>& seen,int& bank,string& action,bool& rebuild,
                 FitWorkspace& cache){
        if(moves.empty())rank(m);
        // Sample the best one-group move at each new center before
        // committing to a change of both scheduling and geometry.
        if(!next)for(size_t j=0;j<moves.size();++j)if(moves[j].others.empty()){
            auto& v=moves[j];
            auto plan=center->plan;
            plan.floor.poses[v.bank]=v.pose;
            if(seen.contains(plan.decisions(center->forks).dump()))continue;
            rotate(moves.begin()+next,moves.begin()+j,moves.begin()+j+1);
            break;
        }
        while(next<moves.size()){
            auto& v=moves[next++];
            auto plan=center->plan;
            auto& pose=plan.floor.poses[v.bank];
            bool rotateBank=pose.turn!=v.pose.turn;
            pose=v.pose;
            vector<array<int,4>> poses{{v.bank,pose.pos.x,pose.pos.y,pose.turn}};
            if(!v.others.empty()){
                for(auto& [id,target]:v.others){
                    plan.floor.poses[id]=target;
                    poses.push_back({id,target.pos.x,target.pos.y,target.turn});
                }
                ranges::sort(poses);
            }else if(seen.contains(plan.decisions(center->forks).dump()))continue;
            FitWorkspace::Motion motion{center->metrics.at("generation"),center->metrics.at("version"),move(poses)};
            if(!cache.motions.insert(motion).second){++cache.reusedMoves;continue;}
            // A duplicate must not leave the next boundary visit with
            // a stale bank or a request to rebuild the station order.
            d=move(plan);
            bank=v.bank;
            rebuild=!v.others.empty();
            action=rebuild?(v.swapSlots?"swap adjacent banks":"shift adjacent banks"):
                           (rotateBank?"rotate bank":"shift bank");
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

// A collision can precede the construction of any route request. Only a
// live tower occupying the contested cell is evidence for reopening cover.
const Asset* blockingBeacon(const Trial& trial,const RouteFeedback& fb){
    if(auto& tile=fb.exits.tile)for(auto r:{tile->held,tile->requested}){
        if(r.kind!=Reservation::Device||r.id<0||r.id>=int(trial.s.assets.size()))continue;
        auto& asset=trial.s.assets[r.id];
        if(asset.beacon>=0)return &asset;
    }
    return nullptr;
}

// Reopen the cover of a blocked bank, keeping its required effects. Each
// proposal withdraws one real tower site, closest to the conflict first.
optional<Remap> changeCover(const Arrangement& d,const Mapping& m,const Trial& trial,
                            const RouteFeedback& fb,int group,const Asset* hit){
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
            if(hit&&(hit->beacon!=a.beacon||hit->p!=b.placed(m.p,a,d.floor.poses.at(i)).p))continue;
            int cost=0;
            if(!fb.hot.empty()||trial.grid.gap){
                auto pos=b.placed(m.p,a,d.floor.poses.at(i)).p+Point{tower.side/2,tower.side/2};
                int dist=trial.grid.gap?distance(pos,*trial.grid.gap):INT_MAX;
                for(auto q:fb.hot)dist=min(dist,distance(pos,q));
                cost+=dist;
            }
            for(auto& [id,machine]:b.devices){
                auto& mod=m.p.module(id);
                if(mod.beacon!=a.beacon||!illuminates(a.p,tower,machine.origin,mod.extent(machine.turn)))continue;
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
    optional<Remap> packing;
    // A packing proposal does not advance the exhaustive partition cursor.
    // Remapping discards the pose but keeps every decision copied below.
    // Topology is only a scheduling preference. Equal families can have
    // different successors, even when the installed hands are identical.
    using Key=tuple<int,bool,int,Partition,bool,set<string>>;
    static Key key(const Arrangement& d){
        return {d.depth,d.opposed,d.gap,d.partition,d.batchInputs,d.expedited};
    }
    set<Key> queued;
    // A single proposal combines the independent per-operation minima.
    // The local product still exposes each decision separately, even if
    // the combined proposal later fails an inlet or geometry check.
    bool offerResidual(const Mapping& m,const Arrangement& d){
        bool first=false;
        for(auto choice:{&m.graph.dedicated,&m.graph.compact}){
            if(choice->empty())continue;
            auto next=d;
            next.partition.sites.insert(choice->begin(),choice->end());
            if(!queued.insert(key(next)).second)continue;
            next.supplyForks.clear();next.routeLeg.reset();next.exchange=false;next.pruneGrid=false;
            auto at=ranges::find_if(pending,[](const Remap& r){return r.repeat||r.optionalInterface;});
            first|=at==pending.begin();
            auto label=choice==&m.graph.dedicated?"dedicate direct sources":"redistribute shared production";
            pending.insert(at,Remap{move(next),label,&m});
        }
        return first;
    }
    // Prioritize a local co-routing move using the observed pickup spans.
    // Each material keeps its rate and its own route to the join. Metered
    // ingredients cannot share an actuator. Other ranks and combinations
    // remain in the ordinary site domain, along with the unpaired parent.
    int laneVisit=-1;
    bool offerLanes(const Mapping& m,const Arrangement& d,const FactoryState& s){
        if(laneVisit==offset||m.laneOffers.empty())return false;
        set<int> gated;
        for(auto& meter:s.meters)for(int arm:meter.share.pickups)gated.insert(arm);
        struct Span {int length=0;bool measured=false;};
        map<pair<int,string>,Span> rows;
        for(auto& t:s.tracks)if(t.dir>=0&&t.mate<0&&t.rate()<0){
            int length=1+distance(t.taps.front().p,t.taps.back().p);
            bool measured=ranges::any_of(t.taps,[&](auto& u){return gated.contains(u.arm);});
            for(auto& u:t.taps)rows[{u.machine,t.key}]={length,measured};
        }
        struct Move {int common,id,rank;bool shared;};
        vector<Move> moves;
        for(auto& [id,pairs]:m.laneOffers)for(int i=0;i<int(pairs.size());++i){
            auto& pair=pairs[i];
            auto a=rows.find({id,pair.a}),b=rows.find({id,pair.b});
            if(a==rows.end()||b==rows.end()||(pair.one&&(a->second.measured||b->second.measured)))continue;
            moves.push_back({min(a->second.length,b->second.length),id,i+1,pair.one});
        }
        ranges::sort(moves,{},[](auto& v){return tuple{-v.common,!v.shared,v.id,v.rank};});
        for(size_t j=0;j<moves.size();++j){
            auto& v=moves[(offset+j)%moves.size()];
            auto next=d;
            next.partition.sites[{"lanes",v.id,0}]=v.rank;
            if(!queued.insert(key(next)).second)continue;
            next.supplyForks.clear();next.routeLeg.reset();next.exchange=false;next.pruneGrid=false;
            // Rotate the first discretionary family across starts. A lane
            // move can share the existing interface window but must not
            // bring other, unrelated work forward or preempt repairs.
            bool first=pending.empty()||pending.front().repeat;
            auto at=ranges::find_if(pending,[&](const Remap& r){
                return r.repeat||(offset%2&&r.optionalInterface);
            });
            pending.insert(at,Remap{move(next),"share input lanes",&m});
            laneVisit=offset;
            return first;
        }
        return false;
    }
    // A burst may fit by changing the number of independent contact
    // groups, without changing the aggregate rate or any supplied item.
    bool offerCapacity(const Mapping& m,const Arrangement& d,const set<string>& pressure){
        if(pressure.empty())return false;
        auto ranges=InletPlan::candidates(m.p);
        bool added=false;
        for(auto& material:pressure){
            auto it=ranges.find(material);
            if(it==ranges.end())continue;
            int n=InletPlan::count(m.p,material,d.partition.inlets);
            if(n>=it->second.slots)continue;
            auto next=d;
            next.partition.inlets[material]=n+1;
            if(!queued.insert(key(next)).second)continue;
            next.supplyForks.clear();next.routeLeg.reset();next.exchange=false;next.pruneGrid=false;
            pending.push_back({move(next),"spread simultaneous withdrawals",nullptr,false,false,{},true});
            added=true;
        }
        return added;
    }
    // Substitute a complete supply path for a mixed receiver. Rebuild
    // its machine grouping, residual flow, ports and packing together.
    // This is a sibling of the closed trial, never a mapping restriction.
    bool offerJointInput(const Mapping& m,const Arrangement& root,const FactoryState& s,const string& material){
        // Only a contested passage creates this particular opportunity.
        // Two separate belts of the same item are not a common budget.
        set<int> belted;
        for(auto& line:s.circuits)if(!line.fluid&&line.key==material){
            set<int> sinks;
            for(int id:line.tracks)for(auto& u:s.tracks[id].taps)
                if(u.machine>=0&&u.amount<0)sinks.insert(u.machine);
            if(sinks.size()>1||line.output>0)belted.insert(sinks.begin(),sinks.end());
        }
        set<int> targets;
        for(auto& h:s.direct)if(h.flow.key==material&&belted.contains(h.flow.to))
            targets.insert(m.p.module(h.flow.to).first);
        if(targets.empty())return false;
        Arrangement alt;
        alt.depth=root.depth;alt.opposed=root.opposed;alt.gap=root.gap;
        alt.partition=root.partition;alt.batchInputs=root.batchInputs;
        alt.expedited=root.expedited;
        if(alt.partition.handoffs){
            erase_if(*alt.partition.handoffs,[&](auto& edge){
                return get<0>(edge)==material&&targets.contains(m.p.module(get<2>(edge)).first);
            });
        }else{
            // A released machine can be paired again as the *source* of
            // the next operation. Recompute complete rows in this sibling
            // so a partial tie cannot simply migrate one step downstream.
            alt.partition.partial=false;
            alt.partition.sites.clear();
            alt.partition.offsets.clear();
            for(auto id:targets)releaseRow(alt,id);
        }
        if(!queued.insert(key(alt)).second)return false;
        // A complete handoff is also a way to eliminate competition.
        // Do not displace its first independent visit in a short batch.
        auto at=ranges::find_if(pending,[](const Remap& visit){
            auto& edges=visit.plan.partition.handoffs;
            return !edges||edges->empty();
        });
        pending.insert(at,Remap{move(alt),"separate mixed receipts",nullptr});
        return true;
    }
    set<pair<Key,DeliveryTargets>> divided;
    bool reopenSupply(const Mapping& m,const Arrangement& d,const set<string>& affected,size_t width){
        if(affected.empty())return false;
        auto next=divideSupply(m,d,width,affected);
        if(!next||!divided.emplace(key(next->plan),next->dedicated).second)return false;
        next->plan.supplyForks.clear();
        next->plan.routeLeg.reset();
        next->plan.exchange=false;
        next->plan.pruneGrid=false;
        pending.push_front(move(*next));
        return true;
    }
    set<pair<Key,GridPolicy>> packed;
    optional<Remap> footprint(const Mapping& m,const Arrangement& base,double aspect,int openingSpan=0){
        auto next=splitLongBanks(m,base,aspect,openingSpan);
        if(!next||!packed.emplace(key(*next),next->grid).second)return {};
        return Remap{move(*next),"split by footprint",nullptr};
    }
    int offset=0;
    set<Key> expanded;
    set<tuple<Key,vector<int>,SiteChoices,vector<Mapping::CoverSite>>> opened;
    set<SiteChoices> directDomains;
    void permutations(const Problem& p,const Arrangement& d,const SiteChoices& axes){
        if(!axes.empty()&&directDomains.insert(axes).second)
            domains.push_back(PartitionDomain::permutations(p,d,axes));
    }
    // Rebuild from the same grouping. A single displacement can expose
    // another conditional domain even if the intermediate mapping fails.
    // Keep the global cursor and its original parent alive independently.
    bool reopen(const Problem& p,const Arrangement& d,const Blocked& failure,const SiteChoices& sites){
        auto slice=failure.dependencies(sites);
        if(slice.empty())return false;
        PartitionDomain child(p,d,{},{},slice,{});
        if(!opened.emplace(key(child.root),child.gaps,slice,child.towers).second)return false;
        domains.push_front(move(child));
        return true;
    }
    optional<vector<Handoff>> handoffs;
    bool parallelHandoff=false,wholeFits=true;
    // Do not multiply the primary cursor by the new contact axes:
    // that changes both its random draws and its first sampling window.
    deque<PartitionDomain> domains,contacts;
    void exposeContacts(){
        while(!contacts.empty()){
            domains.push_back(move(contacts.front()));
            contacts.pop_front();
        }
    }
    size_t proposed=0,taken=0;
    bool lastDraw=false;
    mt19937 rng;
    void open(const Problem& p,const Arrangement& d,const InletPlan::Ranges& ranges,
              const vector<int>& boundaries,const SiteChoices& sites,const vector<Mapping::CoverSite>& towers={}){
        if(!handoffs){
            handoffs.emplace();
            SiteDomain order;
            HandGroups groups(p.owner.size());
            if(p.limit>1)for(auto& [edge,q]:Netlist::contacts(p,order)){
                handoffs->push_back(edge);
                groups.join(edge);
                auto& [key,id,_]=edge;
                parallelHandoff|=q>p.moves.peak(p.hw.stackCap(key),p.module(id).filtered.contains(key))+eps;
            }
            wholeFits=groups.largest<=p.limit;
            permutations(p,d,order.last);
        }
        auto add=[&](const SiteChoices& local,const vector<Mapping::CoverSite>& covers){
            const bool freeInputs=!p.centralized&&d.partition.inlets.empty()&&!ranges.empty()&&
                                  local.empty()&&covers.empty();
            auto primary=local;
            if(d.partition.sites.empty())erase_if(primary,[](auto& entry){
                auto& name=get<0>(entry.first);
                return name=="columns"||name.starts_with("parallel:")||name.starts_with("stops:")||name.starts_with("share:");
            });
            PartitionDomain domain(p,d,ranges,boundaries,local,*handoffs,covers);
            if(domain.done()||!opened.emplace(key(domain.root),domain.gaps,local,covers).second)return;
            if(freeInputs||primary.size()!=local.size()){
                contacts.push_back(move(domain));
                if(!local.empty()&&primary.empty()&&covers.empty())return;
                domain=PartitionDomain(p,d,{},boundaries,primary,*handoffs,covers);
                if(domain.done())return;
            }
            if(wholeFits&&(domain.preferGraph||(!domain.edges.empty()&&(parallelHandoff||p.hw.limit(1)<=0)))){
                auto graph=domain.root;
                PartitionDomain::bind(graph,set<Handoff>(domain.edges.begin(),domain.edges.end()));
                if(queued.insert(key(graph)).second)pending.push_front({move(graph),"join direct graph",nullptr});
            }
            // A belt-only graph has its own set of row boundaries. Open it
            // once instead of doubling every nonempty edge assignment.
            if(!domain.edges.empty()){
                auto belts=domain.root;
                PartitionDomain::bind(belts,{});
                if(queued.insert(key(belts)).second)pending.push_back({move(belts),"independent belts",nullptr,false,true});
            }
            domains.push_back(move(domain));
        };
        if(d.partition.feedOrder.empty()&&d.partition.sites.empty())add({},{});
        if(!sites.empty()||!towers.empty())add(sites,towers);
    }
    // Rotate complete domains, keeping continuation separate from greedy
    // proposals. Even a blocked root and an already tried first edit leave
    // all joint assignments reachable. Draws do not consume ordered values.
    void advance(const Problem& p){
        while(!domains.empty()){
            auto domain=move(domains.front());domains.pop_front();
            auto& cursor=domain.product;
            bool random=!lastDraw&&rng()%2;
            lastDraw=random;
            Arrangement next;
            bool fresh=false;
            do{
                if(random)next=domain.at(cursor.draw(rng));
                else if(!domain.next(next))break;
                random=false;
                if(domain.reorder){
                    SiteChoices revealed;
                    auto subsets=PartitionDomain::reorderEdges(p,next,&revealed);
                    permutations(p,next,revealed);
                    fresh=queued.insert(key(next)).second;
                    if(fresh&&!subsets.done())domains.push_back(move(subsets));
                }else fresh=queued.insert(key(next)).second;
            }while(!fresh);
            if(!domain.done())domains.push_back(move(domain));
            if(!fresh)continue;
            ++proposed;
            auto action=!next.partition.avoid.empty()?"change beacon sites":
                        !next.partition.sites.empty()?"change local site":
                        next.partition.handoffs?"enumerate direct graph":next.partition.cuts.empty()?"enumerate inlets":
                        next.partition.inlets.empty()?"enumerate row cuts":"joint row cuts and inlets";
            pending.push_front({move(next),action,nullptr});
            return;
        }
    }
    set<Topology> families;
    // A beacon conflict refines the existing cover branch. It must
    // never evict an untried face, transfer or socket decision.
    optional<Remap> cover;
    // Use actual failed endpoints. Promote the smallest change to the
    // failing material while retaining the direct connections of this plan.
    void focus(const Partition& from,const set<string>& nets){
        if(nets.empty())return;
        auto rank=[&](const Remap& option){
            auto& next=option.plan.partition;
            if(next.partial!=from.partial||next.released!=from.released||
               next.directSink!=from.directSink||next.directKey!=from.directKey)return INT_MAX;
            int changes=0,hits=0;
            for(auto& [key,n]:next.inlets){
                auto old=from.inlets.find(key);
                if(old!=from.inlets.end()&&old->second==n)continue;
                ++changes;
                hits+=nets.contains(key);
            }
            return hits?changes-hits:INT_MAX;
        };
        auto best=ranges::min_element(pending,{},rank);
        if(best!=pending.end()&&rank(*best)<INT_MAX)rotate(pending.begin(),best,best+1);
    }
    bool empty(const Problem& p){
        if(pending.empty())advance(p);
        return pending.empty();
    }
    map<int,string> initialTransfers;
    map<int,set<string>> visitedTransfers;
    bool changed(const pair<const int,string>& item)const{
        auto it=initialTransfers.find(item.first);
        return it==initialTransfers.end()||it->second!=item.second;
    }
    Remap take(const Problem& p){
        // Complete the first visit of each queued interface family before
        // alternating repeated contexts with the implicit domain.
        if(pending.front().repeat&&taken++%2&&!domains.empty())advance(p);
        auto request=move(pending.front());
        for(auto& item:request.plan.partition.transfers)if(changed(item))visitedTransfers[item.first].insert(item.second);
        pending.pop_front();
        return request;
    }
    void expand(const Arrangement& d,const vector<Alternative>& moves,bool blocked){
        if(moves.empty()||!expanded.insert(key(d)).second)return;
        if(queued.empty())initialTransfers=d.partition.transfers;
        queued.insert(key(d));
        families.insert(d.partition);
        size_t inserted=0;
        for(size_t i=0;i<moves.size();++i){
            auto& [id,mode,kind,slots,inlets,contact]=moves[(i+(blocked?0:offset))%moves.size()];
            Arrangement next;
            next.depth=d.depth;next.opposed=d.opposed;next.gap=d.gap;next.batchInputs=d.batchInputs;
            next.expedited=d.expedited;
            next.partition=d.partition;
            if(kind==Alternative::ReleaseLanes){
                next.partition.faces[id]=mode;
                for(int machine:slots){
                    next.partition.sites.erase({"lanes",machine,0});
                    next.partition.sites[{"inlet-pair",machine,0}]=1;
                }
            }else if(kind==Alternative::Offset){
                if(contact)next.partition.offsets[id]=*contact;
                else next.partition.offsets.erase(id);
            }else if(kind==Alternative::Inlets){
                next.partition.inlets=inlets;
            }else if(kind==Alternative::Sockets){
                if(slots.empty())next.partition.sockets.erase(id);
                else next.partition.sockets[id]=slots;
            }else{
                auto& field=kind==Alternative::Transfer?next.partition.transfers:next.partition.faces;
                if(mode.empty())field.erase(id);
                else field[id]=mode;
            }
            auto context=key(next);
            if(queued.contains(context))continue;
            bool novel=!families.contains(next.partition);
            queued.insert(move(context));
            families.insert(next.partition);
            auto action=kind==Alternative::ReleaseLanes?"release terminal lanes":
                kind==Alternative::Offset?"change direct contact":kind==Alternative::Inlets?"regroup inlets":
                kind==Alternative::Sockets?"change fluid sockets":kind==Alternative::Faces?"change machine faces":"change transfer";
            auto at=blocked?pending.begin()+inserted:novel?
                ranges::find_if(pending,[](auto& r){return r.repeat;}):pending.end();
            pending.insert(at,Remap{move(next),action,nullptr,kind==Alternative::Transfer,!blocked&&!novel,{},!blocked});
            ++inserted;
        }
        if(blocked||pending.empty()||visitedTransfers.empty())return;
        // Keep failure-directed edits first. Within a run of discretionary
        // transfers, visit independent devices before more modes on one device.
        // Combine their observed alternatives while there is still a sample.
        auto end=ranges::find_if(pending,[](const Remap& r){return !r.transfer;});
        auto rank=[&](const Remap& request){
            int known=0;
            for(auto& item:request.plan.partition.transfers)if(changed(item)){
                auto it=visitedTransfers.find(item.first);
                if(it==visitedTransfers.end())return 1;
                if(!it->second.contains(item.second))return 2;
                ++known;
            }
            return known>1?0:2;
        };
        auto next=ranges::min_element(pending.begin(),end,{},rank);
        if(next!=end)rotate(pending.begin(),next,next+1);
    }
};

constexpr unsigned startStride=0x9e3779b9u;
unsigned startSeed(const Settings& cfg,int island,int generation){
    return unsigned(cfg.seed)+startStride*unsigned(island+64*generation);
}

// Derive row decisions independently of floor placement. Looking at the
// first set of envelopes must not advance the original random stream.
void seedRows(Arrangement& d,const Problem& p,const Settings& cfg,int island,mt19937& rng,
              int starts=1,bool dense=false,bool varyCover=false,bool hasLeader=false){
    d.batchInputs=!p.limitedInputs.empty();
    unsigned draw=rng();
    int span=p.limit/4+1;
    d.depth=p.centralized&&starts==1?p.limit:p.limit-int(draw%span);
    if(cfg.aspect||(!hasLeader&&starts>cfg.samples)){
        // The selected limit is inclusive at BOTH ends. After
        // repeated misses also explore the whole interval on
        // unshaped sites, instead of only the longest quarter.
        int cut=(island+starts-1)%4;
        d.depth=1+((p.limit-1)*(3-cut)+1)/3;
    }
    d.opposed=starts%4!=0;
    d.partition.partial=p.modules.size()>1&&(island+starts)%2==1&&
        ranges::any_of(p.modules,[&](auto& receiver){
            return Netlist::transferable(p,receiver)&&ranges::any_of(receiver.pins,[&](auto& pin){
                return pin.amount<0&&!pin.fluid&&p.directMaterial(pin.key);
            });
        });
    d.partition.beaconRows=!p.beacons.empty()&&d.opposed&&(cfg.shareBeacons!=varyCover);
    d.partition.fluidRows=(island+starts)%2==1&&ranges::any_of(p.modules,[&](auto& m){
        return Mapping::fluidReceiver(p,m);
    });
    if(d.partition.fluidRows&&starts==1)d.depth=p.limit;
    // Keep the dense seed alongside an independent thermal-aisle seed.
    if(p.heat&&p.heat->cold)d.partition.thermalRows=(island+starts)%2==1&&
        ranges::any_of(p.modules,[](const auto& m){return m.count>1;});
    d.partition.headerInlet=d.partition.fluidRows&&(island+starts)%4==1;
    d.partition.balanced=p.hw.adjustable?(dense||island%2==1||starts>1):(dense&&island%2==1);
    if(p.hw.adjustable&&(dense||island%2==1||starts%3==2)){
        for(auto& row:p.modules)if(row.pins.size()>=2&&row.pins.size()<=min(size_t(3),size_t(row.size))&&
            row.draw.empty()&&ranges::none_of(row.pins,[](auto& pin){return pin.fluid;}))
            d.partition.gathered.insert(row.first);
    }
    d.partition.tailQuota=p.quota&&starts%2==1;
    d.gap=p.inventory&&starts%2==1?1:2;
    if(p.inventory&&starts%3==1)d.gap=0;
    if(dense)d.gap=p.inventory?0:1;
}
// Seed row boundaries near lane-load quantiles. Unlike an independent
// partition these cuts need neither divisibility nor exact local balance.
// Keep every cross-region station available to the ordinary flow solver.
inline void corridorCuts(const Problem& p,Partition& partition){
    struct Traffic {double from=0,to=0;int producers=0,consumers=0;};
    map<string,Traffic> traffic;
    for(auto& m:p.modules)for(auto& pin:m.pins){
        if(pin.fluid||p.retention.contains(pin.key))continue;
        auto& t=traffic[pin.key];
        if(pin.amount>0){t.from+=m.crafts*pin.amount;t.producers+=m.count;}
        if(pin.amount<0){t.to-=m.crafts*pin.amount;t.consumers+=m.count;}
    }
    for(auto& m:p.modules){
        int parts=1;
        for(auto& pin:m.pins)if(auto it=traffic.find(pin.key);it!=traffic.end()){
            auto& t=it->second;
            int rows=pin.amount>0?t.producers:t.consumers;
            if(!rows||min(t.producers,t.consumers)<2)continue;
            double lanes=min(t.from,t.to)/p.hw.lane(pin.key);
            if(lanes<=1.+eps)continue;
            parts=max(parts,int(ceil(min(double(m.count),lanes*m.count/rows)-eps)));
        }
        for(int j=1;j<parts;++j)
            partition.cuts.insert(m.first+int((1LL*j*m.count+parts/2)/parts));
    }
}
bool preferWholeRows(Arrangement& d,const Problem& p,const Settings& cfg){
    // Keep the reason for exploring a machine count alive through the
    // first grouping. An independently routed sibling still gets the
    // uniform proposal, including all partial contacts.
    if(cfg.feedback&&cfg.passes>=2*cfg.samples&&Netlist::preferWhole(p,d.partition)){
        d.partition.partial=false;
        return true;
    }
    return false;
}

// A remap and each parent start their own refinement. Visits share one
// per-generation trial counter and decision set, never another row's samples.
void refine(const Problem& p,const Settings& cfg,int limit,int island,int generation,FitWorkspace& cache,
            const FitResult* parent,int& version,set<string>& seen,Batch& result,int waiting,
            const Remap* request=nullptr,bool explore=false,bool varyCover=false,RemapQueue* choices=nullptr,
            bool anotherAreaParent=false,const string& resume={},FitWorkspace::Opening* continuation=nullptr,
            SupplyDomain* carried=nullptr){
    const int first=version;
    int startVersion=first,branch=result.branches++;
    bool repriced=false,repacked=request!=nullptr;
    string structure=resume;
    Neighborhood neighborhood,contrast;
    bool contrastTried=false;
    bool scanning=false;
    int stop=cfg.passes;
    int scanLimit=cfg.passes;
    int trimStop=cfg.passes;
    bool fixedExcess=false;
    // A different transfer topology needs its own sample set. Reserve a
    // share of this batch even if the original mapping never routes.
    bool reserved=false;
    auto reserveChoices=[&]{
        int available=cfg.passes-first;
        if(reserved||request||!choices||available<2*cfg.samples||version+cfg.samples>stop||
           (!choices->packing&&choices->empty(p)))return;
        reserved=true;
        ++waiting;
        stop=min(stop,cfg.passes-max(cfg.samples,available/(waiting+2)));
        if(choices->packing)scanLimit=min(scanLimit,stop);
    };
    auto proposeSplit=[&](const Mapping& m,const Arrangement& plan){
        if(!choices||!cfg.feedback||request||choices->packing)return;
        choices->packing=choices->footprint(m,plan,cfg.aspect);
        if(choices->packing)reserveChoices();
    };
    auto branchTransfer=[&](const Arrangement& current,const vector<Alternative>& moves,bool blocked){
        if(!choices||moves.empty())return;
        choices->expand(current,moves,blocked);
        // Give a working interface its usual repairs before reserving
        // separate samples for the optional face and socket permutations.
        if(blocked||ranges::any_of(moves,[](auto& v){
            return v.kind==Alternative::Transfer||v.kind==Alternative::Inlets||v.kind==Alternative::Offset;
        }))reserveChoices();
    };
    int clearance=0;
    vector<FitResult> feasible;
    vector<Solution> variants;
    set<size_t> layouts;
    enum class Reason { Congestion, Power, Controls, Freshness, Runtime, Fluid, Exit, Footprint, Deposits };
    struct Repair {
        Arrangement plan;
        int moved=-1;
        Reason reason=Reason::Congestion;
        int origin=-1;
        optional<RegionMove> region;
        vector<ForkSite> forks;
    };
    vector<Repair> repairs,stockSiblings;
    // A return proposal owns a complete parent, not a mutable reference
    // to the current leadership. Grouping is independent of stock ownership.
    enum class ReturnStep { Order, Pack, Partition, Launch, Gather, Transit, Refine };
    struct ReturnTrial {
        Arrangement parent; J cut; ReturnStep step; int origin;
        bool reoriented=false;
        int groups=0;
    };
    deque<ReturnTrial> returnTrials;
    bool packedReturn=false;
    // Reopen the neighborhood on a better routed parent, even if that
    // parent already owns a bus. Visits consume the ordinary fit budget.
    double returnAnchor=numeric_limits<double>::infinity();
    bool revisitedReturn=false;
    bool retryFacilities=false,aimedStock=false;
    BoundaryQueue localQueue;
    auto* queue=structure.empty()?&localQueue:&cache.boundaries.at(structure);
    bool consideredService=false,offeredReturn=false,offeredEnvironment=false;
    set<string> offeredArbitration;
    bool offeredPorts=false,offeredTrunk=false;
    set<pair<string,bool>> exploredSchedules;
    set<tuple<int,int,string>> redirected;
    set<pair<int,int>> jointCenters;
    bool triedBoundary=false,jointOrder=false;
    int boundaryVisits=0;
    size_t orderWork=1u<<exactStops;
    auto moveFrom=[&](MotionDomain& domain,const Mapping& m){
        size_t before=orderWork;
        auto next=domain.take(m,orderWork);
        cache.displacementWork+=before-orderWork;
        return next;
    };
    auto pendingBoundaries=[&]{return !queue->empty();};
    auto retireRepairs=[&]{
        // Another improvement changes the active walk, not the validity of
        // a joint displacement attached to an earlier frozen installation.
        for(auto& r:repairs)if(r.region)queue->regions.push_back(move(*r.region));
        repairs.clear();
    };
    optional<Repair> powerRepair;
    optional<Arrangement> regroup,mappingSeed;
    bool independentStart=false;
    optional<Repair> probeControl;
    optional<Arrangement> shared;
    // Area orders proposals, it cannot prove that a different set of
    // endpoints can route. Each pending cut owns its original geometry.
    auto cuts=move(queue->cuts);
    if(carried)cuts.push_back(move(*carried));
    auto enqueue=[&](SupplyDomain cut){
        if(cut.generation<0)cut.generation=generation;
        cut.sequence=++cache.issued;
        cuts.push_back(move(cut));
    };
    // Draining the materialized proposals is not an exhaustive scan if
    // generation itself used up its share of the page.
    size_t previousLimit=cache.jointWork.limited;
    auto scanned=[&]{
        return neighborhood.complete&&cuts.empty()&&!pendingBoundaries()&&orderWork&&
               cache.jointWork.limited==previousLimit;
    };
    bool poleTried=false,lastTree=false,gapTried=false;
    bool junctionTried=false,sharedTried=false,alternateMove=false;
    optional<Arrangement> leader;
    vector<ForkSite> leaderForks;
    int starts=0,nextEdge=0,extra=0,compression=0,skipped=0;
    // The base seed is also the first layout. Separate subsequent streams:
    // offsetting the base by one must not repeat the previous run's other starts.
    constexpr unsigned stride=startStride;
    unsigned seed=startSeed(cfg,island,generation);
    mt19937 proposals(seed);
    auto& edits=cache.edits;
    edits.seed(seed+7117u);
    string pending;
    if(request){regroup=request->plan;pending=request->action;}
    set<pair<string,int>> splitAttempts;
    set<int> contactAttempts;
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
    const auto inletOptions=InletPlan::candidates(p);
    int leaderArea=INT_MAX;
    bool shiftedOutlets=false;
    fcc::economy::Effort leaderCost;
    RoutePressure pressure;
    // Reprice the whole trim sequence together. A new minimum can move
    // the compromise back to an earlier point. All reviewed samples remain
    // available for closing the branch and for other starts.
    Finalists trims;
    size_t focusId=Finalists::anchor;
    // Local repairs cannot change which machines share a row. Once those
    // moves run out, let a blocked mapping spend its own remaining trials
    // on a structural change, even if it never produced a legal parent.
    bool reopened=false;
    auto reopen=[&](const Arrangement& from,const Mapping& m,const RoutePressure& conflict){
        if(reopened||!cfg.feedback||version+cfg.samples>stop)return false;
        auto next=from;
        auto action=leaderArea!=INT_MAX&&leaderArea>limit&&releaseRow(next,splitReceiver(m))?string("release direct"):
                    changeGrouping(next,m,conflict,generation+island);
        if(action.empty())return false;
        if(leaderArea>limit&&leaderArea!=INT_MAX)next.gap=p.inventory?0:1;
        next.pruneGrid=false;
        regroup=move(next);
        pending=move(action);
        reopened=repacked=true;
        return true;
    };
    auto close=[&](int end,string reason){
        retireRepairs();
        auto summary=log("sampling");
        bool ready=Batch::sampleStatus(summary,cfg,end,end-startVersion,feasible.size(),layouts.size(),scanned());
        if(cache.jointWork.limited!=previousLimit){
            summary["joint_page_limited"]=true;
            previousLimit=cache.jointWork.limited;
        }
        if(!queue->regions.empty())summary["pending_boundary_repairs"]=queue->regions.size();
        if(!queue->outlets.empty())summary["pending_outlets"]=queue->outlets.size();
        if(!queue->motions.empty())summary["pending_motion_domains"]=queue->motions.size();
        if(!queue->domains.empty())summary["pending_pose_domains"]=queue->domains.size();
        if(queue->pendingJoint())summary["pending_joint_poses"]=queue->pendingJoint();
        if(!queue->orders.empty())summary["pending_schedules"]=queue->orders.size();
        if(!orderWork&&(!queue->orders.empty()||!queue->motions.empty()||!queue->domains.empty()||!queue->revisits.empty()))
            summary["order_page_limited"]=true;
        if(!cuts.empty())summary["pending_supply_plans"]=cuts.size();
        if(!queue->grids.empty())summary["pending_power_plans"]=queue->grids.size();
        summary["neighbors_tested"]=neighborhood.tested+contrast.tested;
        if(contrast.tested)summary["conditional_moves"]=contrast.tested;
        summary["reason"]=move(reason);
        if(neighborhood.center){
            // The last trial can itself change the recommendation. Count
            // geometric moves at that new center without routing any of them.
            if(neighborhood.moves.empty()&&!neighborhood.complete){
                auto& d=neighborhood.center->plan;
                neighborhood.rank(cache.rows(p,d.depth,d.opposed,d.gap,d.partition));
            }
            auto& from=neighborhood.center->metrics;
            summary["center"]={from.at("generation"),from.at("version")};
            summary["neighbor_collisions"]=neighborhood.collisions+contrast.collisions;
            summary["moves_remaining"]=neighborhood.moves.size()-neighborhood.next+
                size_t(contrast.center&&!contrastTried);
        }
        // A cut through a successful shrink or an unfinished neighborhood
        // is not a local optimum. The next batch can resume the installed
        // parent, but a restart would discard this direction entirely.
        bool conditionalPending=contrast.center&&!contrastTried;
        if(ready&&cfg.feedback&&end>=stop&&(!neighborhood.complete||conditionalPending||!cuts.empty()||pendingBoundaries())){
            bool advancing=pressure.generation==generation&&pressure.version==end;
            bool pendingMove=neighborhood.next<neighborhood.moves.size()||conditionalPending||!cuts.empty()||pendingBoundaries();
            result.refining|=advancing||pendingMove;
        }
        if(!ready)summary["pending"]=pending;
        result.events.push_back(move(summary));
        // A fresh parent must not spend its first sampling trials on an
        // older installation. Suspend that walk and resume it under its own
        // window. Equal groupings alone do not identify equal exteriors.
        queue->cuts=move(cuts);
        if(!ready&&cfg.feedback&&!feasible.empty()){
            // The continuation owns the cursors of this sampling window.
            // Do not place them in the general queue of equal groupings.
            cache.unfinished.push_back({recommend(feasible,cfg),cfg.samples-int(feasible.size()),
                                        exchange(*queue,{})});
        }
        if(!structure.empty()&&queue==&localQueue&&!queue->empty()){
            auto& prior=cache.boundaries[structure];
            for(size_t i=0;i<prior.turns.waiting.size();++i)
                prior.turns.waiting[i]=max(prior.turns.waiting[i],queue->turns.waiting[i]);
            for(auto& v:queue->orders)prior.orders.push_back(move(v));
            for(auto& v:queue->regions)prior.regions.push_back(move(v));
            for(auto& v:queue->outlets)prior.outlets.push_back(move(v));
            for(auto& v:queue->motions)prior.motions.push_back(move(v));
            for(auto& v:queue->domains)prior.domains.push_back(move(v));
            prior.widen|=queue->widen;
            for(auto& v:queue->joint)prior.joint.push_back(move(v));
            for(auto& v:queue->revisits)prior.revisits.push_back(move(v));
            for(auto& v:queue->cuts)prior.cuts.push_back(move(v));
            for(auto& v:queue->grids)prior.grids.push_back(move(v));
            localQueue={};
        }
        queue=&localQueue;
        auto& archive=ready?result.closed:result.partial;
        for(auto& v:variants){
            v.metrics["grouping"]=structure;
            auto kind=v.metrics.value("local_variant","");
            if(ready&&(kind=="independent_route"||kind=="service_grades"))result.independent.push_back(move(v));
            else archive.push_back(move(v));
        }
        for(auto& r:feasible){
            J event=log("validated");event["samples"]=feasible.size();
            event["unique_layouts"]=layouts.size();
            event.update(r.metrics);event["reviewed_version"]=r.metrics.at("version");
            event["version"]=end;
            auto& plan=r.plan;
            r.metrics["grouping"]=structure;
            if(ready)cache.offer(cfg,r);
            auto physical=plan.decisions(r.forks);
            if(r.powerEntry)physical["power_entry"]=*r.powerEntry;
            archive.push_back({r.score,move(r.metrics),move(physical)});
            result.events.push_back(move(event));
        }
    };
    auto beginScan=[&](){
        scanning=true;
        // An earlier topology trial already had its turn. Start with a
        // geometry move in that case, then interleave the two queues.
        alternateMove=junctionTried;
        if(cfg.feedback){
            auto& focus=recommend(feasible,cfg,parent&&parent->score.bodyArea<=limit?parent:nullptr);
            neighborhood.reset(focus);
            contrast.selectAlternate(focus,feasible,cfg);
            // Keep complete sample windows for the other branches. Use the
            // remaining depth for a proven improvement or pending moves.
            bool advancing=parent&&(&focus!=parent||cache.deepen);
            int left=cfg.passes-version;
            int share=left/(waiting+1);
            int reserve=waiting*(cfg.samples+1);
            int depth=advancing?left:2*left/(waiting+2);
            stop=min(scanLimit,version+max(share,min(depth,left-reserve)));
        }else stop=version;
    };
    enum class Start { None, Fresh, Remap, Dense };
    shared_ptr<PortSpace> ports;
    uint64_t routeStart=0;
    // Settle on every exit from a trial, including a failed bind or a
    // duplicate. Only the visited prefix is consumed. No extra fit pass.
    auto settlePorts=[&]{
        if(!ports)return;
        ports->complete(cache.ports,cache.channels.work.logical()-routeStart);
        if(!ports->ready)erase_if(cuts,[&](auto& c){return c.networks==ports;});
        else for(auto& c:cuts)if(c.networks==ports)c.sequence=++cache.issued;
        ports.reset();
    };
    while(version<stop){
        settlePorts();
        Timer placing(&cache.placement);
        int repairOrigin=-1;
        optional<RegionMove> region;
        optional<StationMove> station;
        optional<OutletProbe> outlet;
        StationSearch* walkOrigin=nullptr;
        Arrangement d;
        Start start=Start::None;
        bool shrinking=false,anchor=false,local=false,relocate=false,packed=false,price=false;
        bool probing=false,fromPressure=false,rebuild=false,controlProbe=false,depositProbe=false;
        optional<ReturnTrial> loop;
        bool geometryMove=false;
        auto* motionSource=&neighborhood;
        int previousBill=0,goal=0;
        int reorder=0,opened=-1,trimEdge=-1;
        unsigned source=seed;
        int moved=-1;
        bool poleMove=false;
        vector<ForkSite> fixedForks;
        auto takePole=[&]{
            auto domain=move(queue->grids.front());queue->grids.pop_front();
            d=domain.next(&proposals);
            fixedForks=domain.forks;
            repairOrigin=domain.origin;
            if(!domain.product.done())queue->grids.push_back(move(domain));
            poleMove=poleTried=true;
            probing=leader.has_value();
            previousBill=0;
            pending="reassign pole sites";
        };
        auto& schedules=queue->orders;
        auto& externalRepairs=queue->regions;
        size_t pick=SIZE_MAX;
        // A sample belongs to one mapping. When it already has a legal
        // footprint, try the orders of that exact footprint before spending
        // its remaining window on a different placement. Reversing a track
        // does not move the bank. The other parent cursors stay queued.
        bool filling=leader&&leaderArea<=limit&&feasible.size()<size_t(cfg.samples);
        auto sameSite=[&](const StationSearch& walk){
            auto& f=walk.base->parent.floor;
            return filling&&f.width==leader->floor.width&&f.height==leader->floor.height&&
                   ranges::equal(f.poses,leader->floor.poses,[](auto& a,auto& b){
                       return a.pos==b.pos&&a.turn==b.turn;
                   });
        };
        bool novel=false,atSite=false;
        for(size_t i=0;i<schedules.size();){
            auto& walk=schedules[i];
            if(!walk.advance(orderWork)){
                if(!walk.search.pending.empty()){++i;continue;}
                schedules.erase(schedules.begin()+i);
                continue;
            }
            auto& candidate=*walk.ready;
            bool fresh=walk.directed||(candidate.edits.size()>1?!jointOrder:
                       !exploredSchedules.contains({candidate.edits.front().key,candidate.reallocates()}));
            bool here=sameSite(walk);
            if(pick==SIZE_MAX||pair{here,fresh}>pair{atSite,novel}){
                pick=i;novel=fresh;atSite=here;
            }
            if(atSite||(novel&&!filling))break;
            ++i;
        }
        // Share the same finite prefix budget as station orders. Keep one
        // ready move at a time, rotating even the unsuccessful parents.
        if(scanning&&orderWork&&neighborhood.moves.empty()&&!neighborhood.complete){
            // Generate from the immutable center independently of the
            // fixed-tree motion scan. A position occupied by an old fork
            // may be available when the junction is being replanned.
            auto& center=*neighborhood.center;
            int gen=center.metrics.at("generation"),origin=center.metrics.at("version");
            if(jointCenters.emplace(gen,origin).second){
                auto& plan=center.plan;
                auto& m=cache.rows(p,plan.depth,plan.opposed,plan.gap,plan.partition);
                auto base=make_shared<const BoundaryContext>(plan,m.dependencies(),origin,gen);
                JointNeighborhood domain(m,move(base),nullptr,{},cfg.samples);
                queue->generate(domain,orderWork,max(0,stop-version),cache.jointWork,true);
            }
        }
        if(!novel&&!atSite&&(externalRepairs.empty()||(!externalRepairs.back().reconnect&&boundaryVisits%2==0))){
            queue->expandPose([&](const Arrangement& from)->const Mapping&{
                return cache.rows(p,from.depth,from.opposed,from.gap,from.partition);
            },orderWork,cfg.samples,cache.jointWork);
            if(queue->readyJoint(orderWork))externalRepairs.push_back(queue->takeJoint(orderWork));
        }
        bool moving=!externalRepairs.empty()&&
            (externalRepairs.back().reconnect||!externalRepairs.back().targets.empty());
        if(!moving&&!novel&&!atSite&&orderWork&&!queue->motions.empty()&&
           ((pick>=schedules.size()&&externalRepairs.empty())||boundaryVisits%2)){
            size_t available=queue->motions.size();
            while(available--&&orderWork){
                auto domain=move(queue->motions.front());queue->motions.pop_front();
                auto& from=domain.base->parent;
                auto& m=cache.rows(p,from.depth,from.opposed,from.gap,from.partition);
                auto next=moveFrom(domain,m);
                if(!domain.done())queue->motions.push_back(move(domain));
                if(!next)continue;
                externalRepairs.push_back(move(*next));
                moving=true;
                break;
            }
        }
        bool queued=pick<schedules.size()||!externalRepairs.empty()||!queue->outlets.empty();
        // A mere port reversal does not open another connection topology.
        // Keep it accessible, but give outstanding branch layouts first use
        // of the topology slot while the geometry scan is still active.
        bool exploreOrder=novel&&(cuts.empty()||schedules[pick].ready->changesConnection())&&
            (scanning?!alternateMove:!regroup&&repairs.empty()&&
                ((schedules[pick].directed&&!triedBoundary)||
                 (leader&&leaderArea<=limit&&schedules[pick].ready->reallocates())));
        auto takeBoundary=[&]{
            ++boundaryVisits;
            bool stationReady=pick<schedules.size(),regionReady=!externalRepairs.empty();
            // During opening samples preserve the current footprint. Once
            // sampled, rank fresh connection choices only as a tie-break.
            bool outletReady=!queue->outlets.empty()&&(!filling||(!stationReady&&!regionReady));
            auto family=queue->turns.next(stationReady,regionReady,outletReady,atSite||novel||!moving);
            if(family==BoundaryTurns::Outlet){
                auto next=ranges::min_element(queue->outlets,{},[](auto& x){return x.plan.floor.area();});
                outlet.emplace(move(*next));
                queue->outlets.erase(next);
                d=move(outlet->plan);
                repairOrigin=outlet->origin;
                pending="reassign blocked outlets";
                probing=leader.has_value();
            }else if(family==BoundaryTurns::Stations){
                auto& walk=schedules[pick];
                walkOrigin=&walk;
                station.emplace(move(*walk.ready));walk.ready.reset();
                auto& context=*station->state.context;
                auto& from=context.parent;
                auto& rows=cache.rows(p,from.depth,from.opposed,from.gap,from.partition);
                d=station->apply(rows);
                repairOrigin=context.origin;
                rebuild=station->reallocates();
                pending=rebuild?(station->edits.size()>1?"joint station allocations":!station->regrouped()?
                        "reassign external stations":"reassign internal stations"):station->edits.size()>1?
                        "joint station orders":"reorder stations";
            }else{
                region.emplace(move(externalRepairs.back()));externalRepairs.pop_back();
                d=region->apply();
                repairOrigin=region->state.context->origin;
                pending=region->targets.empty()?"reopen coupled banks":"relative bank moves";
                rebuild=true;
            }
            triedBoundary=true;
        };
        BranchProduct junctions;
        int supplyOrigin=0,supplyGeneration=generation;
        long long ticketId=0;
        size_t visits=0;
        auto nextCut=cuts.end();
        // A failed parent can have a large implicit splitter domain. Resume
        // frozen station choices first, then alternate topology with other
        // proposals. A longer domain must not starve an independent repair.
        bool resumed=(!resume.empty()||carried)&&!leader;
        bool yieldTree=!leader&&((resumed&&queued&&!triedBoundary)||
            (lastTree&&(!resumed||queued||!queue->grids.empty())));
        if(scanning&&neighborhood.complete&&lastTree&&(queued||(!poleTried&&!queue->grids.empty())))
            yieldTree=true;
        if(!independentStart&&!probeControl&&!yieldTree&&!cuts.empty()&&!(exploreOrder&&junctionTried)&&
           (scanning?(!alternateMove||neighborhood.complete):!regroup&&repairs.empty())){
            nextCut=ranges::min_element(cuts,{},[&](const SupplyDomain& c){
                // Give every parent a first turn. Within a round compare
                // work per structural option, not raw installation count.
                double load=c.networks?double(c.networks->spent)/c.networks->count:0.;
                return tuple{c.visits,!junctionTried&&(!c.bus||c.descendant),bool(c.networks),
                             load,c.plan.floor.area(),-c.origin};
            });
            // A new assignment has had a turn. Its descendants compete
            // in the geometry scan, not in the initial bus slot ahead of
            // every unvisited sibling. A blocked root can use them now.
            // An untried port topology can provide an opening sample. Do
            // not borrow the last slots needed to close a measured parent.
            bool spare=nextCut->networks&&!nextCut->visits&&
                       stop-version>cfg.samples-int(feasible.size());
            // At an over-limit site repair a proven rigid excess before
            // spending a trial on another wiring of the same footprint.
            // Keep the full graph cursor: it can move banks on later pages.
            bool repairFirst=leader&&!scanning&&fixedExcess&&!repacked&&nextCut->networks;
            if(repairFirst||(nextCut->descendant&&exploreOrder)||
               (!scanning&&leader&&(junctionTried||nextCut->descendant||!nextCut->bus||
                                    (!spare&&feasible.size()<size_t(cfg.samples)))))nextCut=cuts.end();
        }
        bool visitReturn=!returnTrials.empty()&&!independentStart&&!probeControl&&!regroup&&
                         (repairs.empty()||(repairs.back().reason!=Reason::Deposits&&repairs.back().reason!=Reason::Exit));
        bool tree=!visitReturn&&nextCut!=cuts.end();
        bool exploreBus=tree&&!junctionTried&&nextCut->bus;
        bool resuming=resumed&&!regroup&&!tree&&repairs.empty();
        if(resuming&&!queued&&queue->grids.empty()&&!visitReturn)break;
        if(exchange(independentStart,false)){
            start=Start::Fresh;
            pending="remap shared supply";
            source+=stride*unsigned(starts++)*(64*33);
        }else if(visitReturn){
            loop.emplace(move(returnTrials.front()));returnTrials.pop_front();
            d=move(loop->parent);repairOrigin=loop->origin;
            pending="joint return layout";probing=depositProbe=true;
        }else if(probeControl){
            // A routing probe can reach its first control conflict after
            // the geometry scan has started. Bind the repair to that
            // exact pose and traversal before advancing the scan.
            d=move(probeControl->plan);repairOrigin=probeControl->origin;
            fixedForks=move(probeControl->forks);
            probeControl.reset();
            pending="place controls and power";
            probing=true;
        }else if(!tree&&!regroup&&!queue->grids.empty()&&((resuming&&!queued)||
           (!resumed&&!leader&&!poleTried&&powerRepair&&repairs.empty()))){
            takePole();
            starts=max(starts,cfg.samples);
        }else if(resuming){
            takeBoundary();
            starts=cfg.samples;
        }else if(tree){
            supplyOrigin=nextCut->origin;
            supplyGeneration=nextCut->generation;
            ticketId=nextCut->sequence;
            rebuild=nextCut->aisle;
            visits=nextCut->visits;
            if(!nextCut->networks){
                d=move(nextCut->plan);
                junctions=move(nextCut->choices);
                cuts.erase(nextCut);
            }else{
                ports=nextCut->networks;
                routeStart=cache.channels.work.logical();
                ++cache.ports.started;
                if(supplyGeneration<generation)++cache.ports.resumed;
                auto& selected=ports->ready->moves;
                cache.ports.combined+=selected.size()>1||!selected.front().other.empty();
                d=ports->ready->placement?*ports->ready->placement:nextCut->plan;
                ++nextCut->visits;
            }
            pending=ports?"route port network":"route supply tree";
            probing=scanning;
        }else if(exploreOrder||(scanning&&!alternateMove&&moving&&externalRepairs.back().reconnect)){
            // Give a new supply decision a turn during a long geometric
            // scan. Further witnesses remain available after that scan.
            takeBoundary();
            alternateMove=probing=scanning;
        }else if(scanning){
            alternateMove=false;
            auto propose=[&](Neighborhood& scan){
                auto& origin=scan.center->plan;
                auto& m=cache.rows(p,origin.depth,origin.opposed,origin.gap,origin.partition);
                if(!scan.propose(m,d,seen,moved,pending,rebuild,cache))return false;
                motionSource=&scan;
                return true;
            };
            // One conditional probe, charged like any other move. Rotate
            // the first slot across starts when only one trial remains.
            auto probe=[&]{
                return contrast.center&&!exchange(contrastTried,true)&&propose(contrast);
            };
            bool otherFirst=neighborhood.tested||(island+generation*cfg.islands)%2;
            bool proposed=otherFirst?(probe()||propose(neighborhood)):(propose(neighborhood)||probe());
            if(!proposed){
                if(!cuts.empty()&&!yieldTree)continue;
                if(queued)takeBoundary();
                // Once the walk is complete, return its remaining work to
                // peer groupings. A chain of valid pole substitutions must
                // not monopolize all leftover trials on the same geometry.
                else if(!poleTried&&!queue->grids.empty())takePole();
                else break;
            }else geometryMove=true;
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
            if(repair.region){
                region=move(repair.region);
                pending=region->targets.empty()?"reopen coupled banks":"relative bank moves";
                rebuild=true;
            }else if(repair.reason==Reason::Exit)pending="reverse blocked exits";
            else if(repair.reason==Reason::Runtime)pending="reroute from simulation";
            else if(repair.reason==Reason::Deposits){
                pending=d.jointServices?"joint facility placement":d.returnCut.is_null()?"reorder deposits":"partition return inventory";
                fixedForks=move(repair.forks);
                depositProbe=probing=true;
            }
            else if(repair.reason==Reason::Footprint)pending="schedule without jitter";
            else if(repair.reason==Reason::Fluid)pending="rotate fluid row";
            else if(repair.reason==Reason::Freshness){
                pending=opened<0?"expedite perishable":"shorten perishable route";
            }
            else if(repair.reason==Reason::Controls){
                pending="place controls and power";
                fixedForks=move(repair.forks);
                controlProbe=repair.origin<0&&parent;
                if(controlProbe)previousBill=parent->score.bill;
            }
            else if(repair.reason==Reason::Power)pending=opened>=0?"relieve power gap":
                d.grid==GridPolicy::Cover?"cover loads":"reserve grid";
            else pending=opened<0?"reverse congested port":"open channel";
        }else if(!leader&&starts>=cfg.samples&&!triedBoundary&&queued){
            // Alternate unresolved local choices with independent placements.
            // Exhaustion is a search limit, never a proof about this mapping.
            takeBoundary();
        }else if(shared&&feasible.size()>=size_t(cfg.samples)){
            sharedTried=true;
            d=move(*shared);shared.reset();
            pending="share beacon sites";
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
                        packed=shrinking=true;trimEdge=edge;
                        pending="push edge "+to_string(edge);
                        break;
                    }
                }
            };
            if(cfg.feedback&&!gapTried&&!leader->sharedTower&&feasible.size()>=size_t(cfg.samples)){
                gapTried=true;
                d=*leader;
                if(closeInteriorGap(d.floor,m)){
                    d.avoidPoles.clear();
                    // Moving whole banks does not change the flow cut or
                    // station order. Rebind checks membership below. A bus
                    // with absolute splitter sites needs a fresh placement.
                    packed=shrinking=true;
                    rebuild=!d.supplyForks.empty();
                    pending="close interior gap";
                }
            }
            while(!shrinking&&nextEdge<4){
                d=*leader;
                int edge=nextEdge++;
                if(cfg.aspect){
                    bool wide=d.floor.width>d.floor.height*cfg.aspect;
                    edge=(wide?array{1,3,0,2}:array{0,2,1,3})[edge];
                }
                pending="trim "+to_string(edge);
                if(trim(d,m,edge)){shrinking=true;trimEdge=edge;break;}
            }
            // The area proof belongs to this translation sequence only.
            // A displacement or a new mapping has its own bounds and can
            // continue to use the whole remaining window.
            if(shrinking&&version>=trimStop&&version+cfg.samples<=stop&&choices&&!choices->empty(p)){
                stop=version;
                break;
            }
            if(!shrinking&&cfg.feedback&&leaderArea>limit&&(parent||reopened))pushEdge();
            // A measured parent already has local port edits. While
            // collecting samples, offer those before a different exterior.
            bool localFirst=parent&&filling&&extra<cfg.samples&&pick==SIZE_MAX&&externalRepairs.empty();
            if(!shrinking&&queued&&!triedBoundary&&!localFirst&&feasible.size()<size_t(cfg.samples)&&
               (leaderArea<=limit||(!leader->gap&&repacked))){
                // Prefer reducing the rigid footprint while over area.
                // Reordering an older parent leaves those poses unchanged.
                takeBoundary();
            }else if(!shrinking&&anotherAreaParent&&feasible.empty()&&leaderArea>limit&&version+cfg.samples<stop){
                // This parent's edge moves ran out. A different installed
                // boundary can admit displacement even at a larger area.
                close(version,"another area parent");
                return;
            }else if(!shrinking&&feasible.size()>=size_t(cfg.samples)){
                bool missed=cfg.aspect&&ranges::none_of(feasible,[&](auto& v){return !cfg.band(v.metrics);});
                // A suitable outline can be repacked even if the material
                // network in it still needs to reach the requested span.
                bool reshape=missed&&ranges::none_of(feasible,[&](auto& v){return !cfg.band(v.metrics,true);});
                // Reprice a checked layout with identical poses and
                // topology. Record the whole bill after sizing and power.
                auto& candidate=recommend(feasible,cfg);
                const Arrangement* focus=&candidate.plan;
                previousBill=candidate.score.bill;
                if(cfg.feedback&&!repriced&&!focus->exchange&&candidate.pressure.hasBeltRoutes){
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
                        if(releaseRow(d,splitReceiver(m)))pending="release direct";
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
                }else if(parent&&cfg.feedback&&compression<12&&
                         (leaderArea>=parent->score.bodyArea||
                          (leaderCost.cheaper(parent->score.effort)&&
                           cfg.passes-version>waiting*(cfg.samples+1)+cfg.samples))){
                    // A newly cheaper, tighter grid may still have a movable
                    // edge. Preserve independent samples before revisiting it.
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
                        if(d.partition.poleGeometry()){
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
            }else if(!shrinking&&leaderArea>limit&&splitReceiver(m)>=0&&reopen(*leader,m,pressure)){
                continue;
            }else if(!shrinking&&cfg.feedback&&!repacked&&leaderArea>limit){
                // A first packing that cannot be trimmed any further can
                // still change its row spacing before its first sample.
                // When the rigid bound already excludes all translations,
                // dense packing and changing topology are sibling branches.
                // Reserve their shares here, after trying any direct release.
                if(fixedExcess&&!reserved&&!request&&choices&&stop-version>=2*cfg.samples&&!choices->empty(p)){
                    int left=stop-version;
                    stop-=max(cfg.samples,(left+waiting+1)/(waiting+2));
                    scanLimit=min(scanLimit,stop);
                    reserved=true;
                }
                repacked=true;d=Arrangement{};starts=1;
                start=Start::Dense;pending="dense packing";
            }else if(!shrinking&&leaderArea>limit&&reopen(*leader,m,pressure)){
                continue;
            }else if(!shrinking&&leaderArea>limit&&cfg.feedback&&feasible.empty()){
                // An alternative belt order cannot shrink fixed bodies.
                // Use the remaining trials for a different packing of the
                // measured interfaces, keeping any release already made.
                start=Start::Remap;
                d=Arrangement{};
                d.depth=leader->depth;d.opposed=leader->opposed;
                d.partition=leader->partition;d.batchInputs=leader->batchInputs;
                // A row end without a physical port may share its routing margin.
                // Rebuild all tracks, power and controls before accepting it.
                d.gap=0;
                source+=stride*unsigned(++starts)*(64*33);
                pending="repack footprint";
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
                    // The effort parameter changes only the belt maze. Without
                    // a leg, the next distinct move is a scheduling change.
                    if(cfg.feedback&&!pressure.hasBeltRoutes&&extra<8){
                        ++extra;
                        continue;
                    }
                    pending="alternative routing";
                    if(!cfg.feedback||pressure.hasBeltRoutes)d.effort=5+extra%8;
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
        const auto* joint=region&&region->reconnect?&*region->reconnect:nullptr;
        if(joint){
            pending="joint logistics";
            if(!joint->branches.empty()){
                tree=exploreBus=true;
                supplyOrigin=region->state.context->origin;
                supplyGeneration=region->state.context->generation;
            }
        }
        bool init=start!=Start::None;
        // With exactly as many trials as missing samples we cannot afford
        // a failed installation. Prefer a measured exterior over a trim
        // that would need a new port assignment. A changed assignment
        // affects priority only; it is not an infeasibility proof.
        const FitResult* sample=nullptr;
        if(cfg.feedback&&shrinking&&!packed&&!d.sharedTower&&!feasible.empty()&&
           stop-version==cfg.samples-int(feasible.size())){
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            ExitConflicts exits;
            bool blocked=false;
            try{
                Trial preview;
                cache.prepare(d,m,preview,version+1);
                Board fixed(m.p,preview.s);
                d.reserve(m.p,preview.s,fixed,exits);
            }catch(const Blocked&){blocked=true;}
            if(blocked||exits.reassigned){
                auto& point=recommend(feasible,cfg);
                auto v=point.plan;
                auto& rows=cache.rows(p,v.depth,v.opposed,v.gap,v.partition);
                v.routeLeg.reset();
                int count=0;
                for(auto& b:rows.banks)count+=int(b.tracks.size());
                for(int id=0;id<count;++id)if(flip(v,rows,id)){
                    if(!seen.contains(v.decisions(point.forks).dump())){
                        d=move(v);sample=&point;
                        probing=true;shrinking=false;trimEdge=-1;
                        pending="reschedule measured ports";
                        repairOrigin=point.metrics.at("version");
                        if(blocked)++cache.provenSkips;
                        break;
                    }
                    flip(v,rows,id);
                }
            }
        }
        // Absolute exclusions belong to one frozen placement only.
        if(!anchor&&!poleMove&&!sample)d.avoidPoles.clear();
        if(station&&!rebuild&&seen.contains(d.decisions().dump())){
            ++cache.skippedChoices;
            triedBoundary=false;
            continue;
        }
        if(station&&!rebuild&&orderWork&&!walkOrigin->conflicts.empty()){
            // A station edit can move even an unrelated outlet (ordered
            // edge allocation). Re-evaluate the AND of the two claims on
            // the new installation before excluding the edited leaf.
            --orderWork;
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            Trial preview;
            ExitConflicts exits;
            try{
                cache.prepare(d,m,preview,version+1);
                Board board(m.p,preview.s);
                d.reserve(m.p,preview.s,board,exits);
            }catch(const Blocked&){
                if(exits.tile&&walkOrigin->conflicts.contains(*exits.tile)){
                    ++cache.provenSkips;++cache.tileSkips;
                    triedBoundary=false;
                    continue;
                }
            }
        }
        if(station){
            if(station->edits.size()>1)jointOrder=true;
            else exploredSchedules.emplace(station->edits.front().key,station->reallocates());
        }
        if(!station&&!region&&!outlet)triedBoundary=false;
        // The old footprint belongs to one routing proposal only. Do
        // not carry its exterior into a remap, a trim or a new walk.
        if(!depositProbe)d.routeBox.reset();
        Trial trial;
        trial.forks.sites=move(fixedForks);
        if(sample)trial.forks.sites=sample->forks;
        if(outlet)trial.forks.sites=move(outlet->fixed);
        // A cut is only an opportunity. Establish the actual junction on
        // the current board before assigning it a trial and sample number.
        // Opening an aisle changes the schedule, so test that geometry here.
        if(tree&&!ports){
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            try{
                if(rebuild){
                    mt19937 rng(source);
                    d.plan(m,rng,0);
                }
                cache.prepare(d,m,trial,version+1);
                if(junctions.empty())junctions=BranchProduct::propose(m.p,trial.s,generation+island+starts,
                                                                       exploreBus,joint?joint->branches:set<string>{});
                if(!junctions.empty()){
                    auto child=d.withBranch(m,junctions,proposals);
                    if(!junctions.empty())enqueue({move(d),supplyOrigin,false,false,move(junctions),visits+1,
                                                  false,{},supplyGeneration});
                    d=move(child);
                }
            }catch(const Blocked&){
                ++cache.skippedChoices;
                continue;
            }
            if(d.supplyForks.empty()||seen.contains(d.decisions().dump())){
                ++cache.skippedChoices;
                continue;
            }
        }
        if(tree){
            // One early probe; later proposals share the neighborhood
            // with rigid moves. A trial is not an infeasibility proof.
            if(!joint)junctionTried=true;
            alternateMove=scanning;
        }
        lastTree=tree;
        ++version;
        cache.observer.update(false);
        J event=log("screened");
        event["request"]=pending;
        if(joint)event["joint_layout"]={{"materials",joint->keys},{"groups",joint->groups},{"branches",joint->branches}};
        if(joint&&joint->revisit)event["joint_layout"]["revisit"]=true;
        if(joint&&!joint->transportLower.empty())event["joint_layout"]["transport_lower"]=joint->transportLower;
        if(repairOrigin>=0)event["repair_of"]=repairOrigin;
        if(station){
            auto& choice=event["station_choice"];
            auto edit=[](const StationEdit& e){
                J row={{"key",e.key},{"circuit",e.circuit},{"tracks",e.order.tracks},{"reversed",e.order.reversed}};
                if(!e.order.groups.empty())row["groups"]=e.order.groups;
                return row;
            };
            choice=edit(station->edits.front());
            choice["banks"]=station->state.section.banks;
            choice["factors"]=station->state.section.crossing;
            if(station->edits.size()>1)for(auto& e:station->edits)choice["joint"].push_back(edit(e));
            event["repair_generation"]=station->state.context->generation;
        }
        if(region){
            event["repair_generation"]=region->state.context->generation;
            auto& section=region->state.section;
            if(region->targets.empty()){
                event["region"]={{"banks",section.banks},{"shift",region->step},{"changes_ports",region->displaces},
                                 {"boundary",section.crossing.size()},{"factors",section.crossing},{"relief",region->relief}};
            }else{
                auto& motion=event["relative_motion"];
                motion={{"banks",section.banks},{"factors",section.crossing},{"relief",region->relief}};
                for(auto& [id,v]:region->targets)motion["poses"].push_back({id,v.pos.x,v.pos.y,v.turn});
            }
        }
        if(tree){
            event["topology_of"]=supplyOrigin;
            event["topology_generation"]=supplyGeneration;
            if(ticketId)event["topology_ticket"]=ticketId;
            if(!ports&&supplyGeneration<generation)++cache.resumedTrees;
            if(!ports&&!d.network.empty())event["combined_tree"]=true;
            event["takeoffs"]=d.supplyForks.size();
            if(ports){
                auto& ticket=*ports->ready;
                event["junction_key"]=ticket.moves.front().key;
                for(auto& move:ticket.moves)event["junction_choices"].push_back({move.key,move.other,int(move.mode)});
                event["junction_prefix"]=ticket.visit.path;
            }
            if(d.supplyForks.size()>1)for(auto& [_,site]:d.supplyForks)event["supply_bus"].push_back(site);
        }else if(poleMove){
            event["excluded_poles"]=d.avoidPoles;
        }else if(outlet){
            event["repair_generation"]=outlet->generation;
        }else if(geometryMove||anchor){
            const auto& from=(geometryMove?*motionSource->center:*parent).metrics;
            event["origin"]={from.at("generation"),from.at("version")};
            if(geometryMove){
                event["moved"]=moved;
                if(motionSource==&contrast)event["conditional_move"]=true;
                auto& proposal=motionSource->moves.at(motionSource->next-1);
                for(auto& [id,_]:proposal.others)event["moved_with"].push_back(id);
                if(proposal.sharePower)event["power_sharing_move"]=true;
            }
        }
        if(!d.partition.powerPrototype.empty())event["power_prototype"]=d.partition.powerPrototype;
        if(fromPressure)event["placement_pressure"]=move(guided->evidence);
        RouteFeedback fb;
        const Mapping* mapped=nullptr;
        SupplyChoices options{size_t(stop-version)};
        // Independent starts share one budget. Keep the first packing
        // stream intact, including its original traversal and row choices.
        const bool useCorridors=cfg.feedback&&init&&(cfg.islands>1?island%2!=0:starts%2==0&&starts>0);
        options.spatial=useCorridors;
        auto capacityProofs=cache.capacities.learned;
        options.capacity=&cache.capacities;
        options.work=&orderWork;
        shared_ptr<const BoundaryContext> frozen;
        auto context=[&](const Mapping& m){
            if(!frozen)frozen=make_shared<const BoundaryContext>(d,installedDependencies(m,trial.s,fb),version,generation);
            return frozen;
        };
        auto keepOrders=[&](const string& failed,bool reviewed){
            if(options.orders.empty()&&options.external.empty()&&options.internal.empty()&&options.cursors.empty())return;
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            auto ids=affected(fb);
            if(fb.exits.tile){
                TileScope impact(trial.s,*fb.exits.tile);
                ids.insert(ids.end(),impact.tracks.begin(),impact.tracks.end());
            }
            auto collected=exchange(options,SupplyChoices{0});
            StationSearch walk(m,context(m),move(collected),{ids.begin(),ids.end()},failed,
                               station&&station->reallocates()?walkOrigin->allocations:set<string>{});
            if(fb.exits.tile)walk.conflicts.insert(*fb.exits.tile);
            event["station_proposals"]=walk.proposals;
            if(!walk.axes.empty()){
                // An installed parent has a measured exterior. Open it
                // before older alternatives, without losing their cursors.
                if(reviewed)queue->orders.push_front(move(walk));
                else queue->orders.push_back(move(walk));
            }
        };
        try{
            mt19937 rng(source);
            if(init)event["seed"]=source;
            if(start==Start::Fresh||start==Start::Dense){
                seedRows(d,p,cfg,island,rng,starts,start==Start::Dense,varyCover,bool(leader));
                if(useCorridors&&(cfg.islands==1?starts/2:starts)%2==1){
                    corridorCuts(p,d.partition);
                    event["corridor_cuts"]=d.partition.cuts.size();
                }
                if(choices&&starts==1&&start==Start::Fresh&&!leader&&preferWholeRows(d,p,cfg)){
                    auto uniform=d;
                    uniform.partition.partial=true;
                    if(choices->queued.insert(RemapQueue::key(uniform)).second)
                        choices->pending.push_front({move(uniform),"uniform direct loads",nullptr});
                    reserveChoices();
                }
                if(start==Start::Dense&&!d.partition.released.empty())mappingSeed=d;
            }
            for(auto& [key,range]:inletOptions){
                if(!p.centralized&&!d.partition.inlets.contains(key))continue;
                int n=InletPlan::count(p,key,d.partition.inlets);
                double rate=p.boundary.at(key)/n;
                int grade=min(p.maxTier,p.hw.tier(key,rate,true));
                event["inlet_plan"].push_back({{"material",key},{"count",n},{"per_port",rate},
                    {"minimum_belt",p.hw.belts.at(grade).name}});
            }
            if(init&&!cache.rejected.empty()){
                auto prior=cache.rejected.find(FitWorkspace::rowKey(d.depth,d.opposed,d.gap,d.partition));
                if(prior!=cache.rejected.end()){
                    // A preview has no trial or diagnostic of its own. Report
                    // its failure once through the normal mapping path.
                    auto& failure=prior->second.cause;
                    if(exchange(prior->second.pending,false))throw failure;
                    --version;
                    ++cache.skipped;
                    mappingSeed.reset();
                    // A later generation can still have room for a child
                    // that was not explored by the previous generation. A
                    // cached failure must expose the same edits as a fresh one.
                    branchTransfer(d,failure.alternatives,true);
                    if(choices&&cfg.feedback){
                        choices->reopen(p,d,failure,failure.sites);
                        choices->open(p,d,inletOptions,failure.boundaries,failure.sites);
                    }
                    if(++skipped>=cfg.passes)break;
                    if(!leader&&releaseRow(d,failure.release)){
                        pending="repartition direct component";
                        regroup=move(d);
                    }else if(!leader&&choices&&!choices->empty(p)&&version+cfg.samples<=stop){
                        auto next=choices->take(p);
                        pending=move(next.action);regroup=move(next.plan);
                    }
                    continue;
                }
            }
            auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
            mapped=&m;
            d.partition.transfers=m.transfers;
            d.partition.offsets=m.offsets;
            d.partition.faces=m.faces;
            d.partition.sites=m.siteDomain.used;
            branchTransfer(d,m.alternatives,false);
            if(choices&&init&&cfg.feedback){
                choices->open(p,d,inletOptions,m.graph.boundaries(),m.siteDomain.last,m.towerChoices());
            }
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
                    trimStop=cfg.passes;fixedExcess=false;
                    trims={};focusId=Finalists::anchor;
                    exploredSchedules.clear();jointOrder=false;
                    powerRepair.reset();powerOrigin.reset();cuts.clear();shared.reset();
                    junctionTried=sharedTried=alternateMove=poleTried=gapTried=false;
                    guided.reset();guidedTried=pruned=repriced=false;
                    gridProbes=nextEdge=extra=compression=clearance=0;
                    nextPrototype=0;prototypes=p.hw.powerOptions();
                    parent=nullptr;
                    event["sample"]=0;event["branch"]=branch;
                }
                structure=move(key);
            }
            event["groups"]=m.banks.size();
            if(!d.partition.region.anchor.empty())event["cycle_region"]={
                {"anchor",d.partition.region.anchor},{"parts",d.partition.region.parts},{"local",d.partition.region.local}};
            if(!d.partition.cuts.empty())event["row_cuts"]=d.partition.cuts;
            if(d.partition.handoffs)event["direct_edges"]=*d.partition.handoffs;
            if(!d.partition.directOrder.empty())event["direct_order"]=d.partition.directOrder;
            if(!d.partition.sites.empty())event["local_sites"]=d.partition.sites;
            if(d.partition.beaconRows)event["beacon_rows"]=true;
            if(!d.partition.gathered.empty())event["gathered"]=d.partition.gathered.size();
            if(opened>=0)event["moved"]=opened;
            if(packed||opened>=0)RoutePressure::rebind(d,m,edits);
            if(local&&!pressure.edit(d,m,edits,relocate))throw Blocked("no local move");
            if(loop){
                auto key=loop->cut.at("material").get<string>();
                bool split=loop->step==ReturnStep::Partition;
                event["return_move"]=split?"partition":loop->step==ReturnStep::Pack?"group":"order";
                if(loop->step==ReturnStep::Launch){
                    d.returnStart=loop->cut;
                    event["return_move"]="launch";
                    event["return_start"]=loop->cut;
                }else if(loop->reoriented){
                    event["return_reoriented"]=true;
                    if(loop->groups)event["return_groups"]=loop->groups;
                    if(split)event["return_cut"]=d.returnCut;
                }else{
                    d.routeBox.reset();d.routeLeg.reset();
                    bool gather=loop->step==ReturnStep::Gather;
                    bool transit=loop->step==ReturnStep::Transit;
                    bool refine=loop->step==ReturnStep::Refine;
                    if(gather||transit||refine){
                        // Freeze unrelated site assignments and branch geometry.
                        // Rebind all dependent arms, controls, pipes and wires.
                        if(gather){
                            loop->groups=returns::gather(m,d.floor,key,true);
                            event["return_groups"]=loop->groups;
                        }
                        if(transit||gather)d.expedited.insert(key);
                        event["return_move"]=gather?"gather":transit?"transit":"refine";
                        if(!d.returnCut.is_null()){
                            d.returnCut["cycle_order"]=true;
                            event["return_cut"]=d.returnCut;
                        }
                    }else if(loop->step!=ReturnStep::Order){
                        // Reopen geometry, allocation and directions together.
                        // The actual circuit still owns each charge, gate and
                        // fluid port. No artificial transfer or new seed.
                        DeliverySpace none;
                        // Inter-bank routing space is independent of the gap
                        // within a bank. Price an exit cell on each facing side.
                        Floorplanner place(m,max(2,Floorplanner::routingGap(m)),none,false,false);
                        auto members=split?loop->cut.at("upstream").get<set<int>>():set<int>{};
                        loop->groups=place.groupReturns(key,members,0);
                        event["return_groups"]=loop->groups;
                        mt19937 draw(source+unsigned(version));
                        double ratio=cfg.aspect?cfg.aspect:double(d.floor.width)/max(1,d.floor.height);
                        d.floor=place.generate(draw,d.floor.area(),ratio,cfg.aspect>0,nullptr,true);
                        if(d.floor.area()>gridLimit)throw Blocked("routing grid size");
                        d.external.clear();d.internal.clear();d.network={};d.sharedTower.reset();
                        d.avoidPoles.clear();d.clearTraversal();
                        d.plan(m,draw,0);
                    }
                    if(split){
                        d.returnCut=loop->cut;
                        d.returnCut["cycle_order"]=true;
                        event["return_cut"]=d.returnCut;
                    }else if(d.returnCut.is_null()&&!transit){
                        auto s=d.bind(m);
                        d.bindOrder(m.p,s,nullptr);
                        if(!returns::reorder(m.p,s,key,gather||refine))throw Blocked("unavailable return order",-1,key);
                        d.chains.clear();
                        for(auto& c:s.circuits)d.chains.push_back(c.tracks);
                    }
                }
            }
            if(init){
                d.external.clear();
                d.internal.clear();
                d.network={};
                int cells=0;
                for(auto& b:m.banks)cells+=b.size.x*b.size.y;
                if(cells>gridLimit)throw Blocked("routing grid size");
                double ratio=cfg.aspect?cfg.aspect:.7+(rng()%120)*.01;
                int budget=siteBudget(m,cells,starts,ratio);
                int gap=Floorplanner::routingGap(m);
                bool compact=start==Start::Dense||(start==Start::Remap&&!cfg.aspect&&limit<gridLimit);
                if(compact&&gap)--gap;
                auto footprint=[&](int width){
                    long long total=0;
                    for(auto& b:m.banks)total+=1LL*(b.size.x+width)*(b.size.y+width);
                    return total;
                };
                while(gap&&footprint(gap)>min(limit,gridLimit))--gap;
                // Conditional gates are an additional placement proposal.
                // A fresh, topology-neutral start counts the shared
                // material edge once until its policy is bound.
                bool service=p.competingItems&&start==Start::Remap;
                // Explore the bank envelope first. A retry of this mapping
                // prices actual taps, including turns of square banks.
                bool separate=request&&start==Start::Remap&&!request->dedicated.empty();
                bool priceTaps=cfg.feedback&&starts>1&&separate;
                DeliverySpace deliveries;
                if(separate){
                    deliveries=DeliverySpace::build(m,request->dedicated,cfg.samples,priceTaps);
                    event["delivery_cuts"]=deliveries.supports.size();
                    for(auto& [key,domain]:deliveries.supports)event["delivery_width"][key]=domain.allocation.width;
                }
                Floorplanner place(m,gap,deliveries,service,priceTaps);
                if(useCorridors)event["corridor_links"]=place.priceCorridors();
                place.attractCycle(m,d.partition.region);
                if(priceTaps)event["delivery_pins"]=true;
                if(gap){
                    budget=min(gridLimit,budget+int(footprint(gap))-cells);
                    event["routing_gap"]=gap;
                }
                if(compact){
                    // Retain the best observed shaped outline as the target
                    // for the next packing. Free outlines need no extra slack.
                    budget=max(int(footprint(gap)),goal);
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
                else{
                    optional<Dependencies> dependencies;
                    if(cfg.feedback&&starts>1&&!leader&&m.banks.size()>1){
                        dependencies=m.dependencies(nullptr,service);
                        event["dependency_factors"]=dependencies->factors.size();
                    }
                    d.floor=place.generate(rng,budget,ratio,cfg.aspect>0,guide?&alternatives:nullptr,
                                          compact||(!m.streams.empty()&&starts==1),
                                          dependencies?&*dependencies:nullptr);
                }
                // Slack, retained rows and routed-pressure moves can all
                // change the best support after sequence-pair scoring.
                d.internal=deliveries.resolve(d.floor);
                d.variant=int(rng()%2);
                // The traversal changes station order. The router earns an
                // extension from the conflicts on that installed traversal.
                d.effort=5;
                if(guide&&d.floor.area()<=gridLimit){
                    guided=guidePlacement(d,m,pressure,alternatives,rng,version);
                    if(guided)guided->plan.internal=deliveries.resolve(guided->plan.floor);
                }
            }
            event["area"]=d.floor.area();
            if(d.floor.area()>gridLimit)throw Blocked("routing grid size");
            // Keep the station-level decision even if allocation of the
            // original serial circuits fails below. The candidate spends
            // a normal trial and shares the existing topology cursor.
            // A physical takeoff changes the editable graph as well as
            // the placement. Give its cut a separate immutable parent.
            bool exposed=init||(station&&station->changesConnection())||region.has_value()||tree;
            shared_ptr<PortSpace> openedPorts;
            if(cfg.feedback&&exposed&&!ports){
                auto space=make_shared<PortSpace>(m,unsigned(generation+island+max(0,starts-1)),cfg.samples);
                space->seedPaths(source,unsigned(version));
                if(!tree||ranges::any_of(d.supplyForks,[&](const auto& item){
                    return ranges::find(space->keys,trial.s.tracks.at(item.second.track).key)!=space->keys.end();
                }))space->prepare(cache.ports);
                if(space->ready){
                    openedPorts=space;
                    event["junction_proposals"]=space->count;
                    enqueue({d,version,space->distribution(),false,{},0,!init,move(space)});
                }
            }
            // Even at zero remaining trials the station cursor describes
            // pending work. Extending the run must not change this prefix.
            auto* collect=cfg.feedback?&options:nullptr;
            // Port proposals can require a complete capacity solve and
            // a placement pass. Charge that work even when admission fails.
            if(ports){
                auto& ticket=*ports->ready;
                if(ticket.visit.draw){
                    ++cache.ports.explored;
                    event["graph_exploration"]=true;
                }
                if(ticket.directed)event["graph_feedback"]=true;
                if(JointNeighborhood::position(d,m,ticket,ports->width)){
                    ++cache.ports.moved;
                    event["junction_repositioned"]=true;
                }
                // A resumed path belongs to this mapping and seed, not
                // to the iteration which happened to serve its prefix.
                mt19937 portRandom(ports->seed);
                ticket.placement=make_shared<const Arrangement>(d);
                PortSketch::apply(d,m,ticket.moves,portRandom,&ticket.visit,&ticket);
                if(ticket.constructed)event["graph_construction"]=true;
                if(ticket.revised)event["graph_revision"]=true;
                ticket.placement=make_shared<const Arrangement>(d);
                event["graph_reconnections"]=ticket.child->reconnections;
                ++cache.ports.installed;
                event["junction_devices"]=d.network.devices.size();
                event["junction_links"]=d.network.links.size();
                event["takeoffs"]=ranges::count_if(d.network.links,[](auto& e){return e.out==1;});
            }else if(rebuild&&!tree)d.plan(m,rng,0,collect,station&&station->regrouped()?
                                    &station->state.context->parent:nullptr);
            else if(init){
                try{d.plan(m,rng,6,collect);}
                catch(const Blocked& e){
                    // bindBeacons failed before any allocation, search draw
                    // or routing. Only an unbound initial packing can move.
                    if(e.fieldReceiver<0||!cfg.feedback||!separateFields(d.floor,m,gridLimit))throw;
                    event["field_receiver"]=e.fieldReceiver;
                    event["area"]=d.floor.area();
                    d.plan(m,rng,6,collect);
                }
            }
            if(fromPressure)d.plan(m,guided->schedule,6,collect);
            if(reorder)d.plan(m,edits,reorder,collect);
            if(options.walks||options.exchanges){
                event["trunk_walks"]=options.walks;
                event["station_exchanges"]=options.exchanges;
            }
            // Moving a bank tests the original supply topology. A serial
            // layout at the same coordinates is a different decision.
            if(!rebuild&&(geometryMove||anchor||controlProbe)){
                trial.forks.sites=(geometryMove?*motionSource->center:*parent).forks;
                if(geometryMove&&!trial.forks.sites.empty())event["inherited_forks"]=trial.forks.sites;
            }
            // The reservation registered this exact plan. Only its own
            // continuation may reuse that entry in the same generation.
            if(!seen.insert(d.decisions(trial.forks.sites).dump()).second&&
               !(outlet&&outlet->generation==generation))throw Blocked("duplicate arrangement");
            if(anchor){
                // A predecessor supplies a pose, never a new sample.
                event.update(parent->metrics);
                event.erase("grouping");event["branch"]=branch;
                event["generation"]=generation;event["version"]=version;
                if(continuation){
                    event["previous_sample_shortfall"]=continuation->missing;
                    localQueue=move(continuation->remaining);
                    cuts=move(localQueue.cuts);
                    continuation=nullptr;
                }
                // Compare changes to the same unpruned installation before
                // independently simplifying the winner's new copper tree.
                d.pruneGrid=false;
                seen.insert(d.decisions(parent->forks).dump());
                leader=d;leaderForks=parent->forks;
                leaderCost=parent->score.effort;leaderArea=parent->score.bodyArea;
                shiftedOutlets=parent->metrics.contains("relocated_outlets");
                if(leaderArea<=limit)trims.start(cfg,parent->score,parent->metrics);
                else event["repair_excess_area"]=leaderArea-limit;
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
            // A multi-takeoff bus may have reordered its chain.
            cache.prepare(d,m,trial,version);
            // A bound station graph already identifies compatible sockets.
            // Give an aligned header a normal sibling trial even if this
            // unconstrained pipe routing never yields a complete parent.
            if(useCorridors&&version<stop&&!event.contains("cycle_region")&&
               d.network.empty()&&d.headers.empty()&&d.mirrors.empty()&&d.supplyForks.empty()&&
               d.returnCut.is_null()&&!d.directionalPipes&&trial.forks.sites.empty()){
                for(int axis:{0,1,2}){
                    auto next=d;
                    if(!port_layout::fluids(m,trial.s,next,axis))continue;
                    next.routeLeg.reset();next.routeBox.reset();
                    if(seen.contains(next.decisions().dump()))continue;
                    event["early_pipe_layout"]=axis;
                    repairs.push_back({move(next),-1,Reason::Deposits,version});
                    break;
                }
            }
            if(event.contains("cycle_region"))for(auto& [key,_]:p.domain(d.partition.region).materials)
                event["cycle_region"]["bound_circuits"][key]=ranges::count(trial.s.circuits,key,&Circuit::key);
            if(openedPorts){
                openedPorts->root=trial.topology;
                openedPorts->ready->parent=openedPorts->root;
                // Inherit the original order and exterior decisions too.
                // This is a snapshot, not the mutable incumbent.
                openedPorts->rootSite=make_shared<const Arrangement>(d);
                openedPorts->ready->placement=openedPorts->rootSite;
            }
            if(ports&&trial.s.network){
                auto& work=trial.s.network->projection;
                cache.ports.cycles+=work.cycles;
                cache.ports.blocks+=work.blocks;
                cache.ports.pivots+=work.pivots;
            }
            // The reservation and its continuation have separate trace
            // records. Recompute against the actual footprint for audit,
            // without applying leaf pruning to a continuation.
            if(outlet)event["area_lower_bound"]=areaLowerBound(d,m,trial.s);
            // Choose the topology before the serial attempt. Even if that
            // attempt cannot route or power the site, the leaf has its own
            // trial under the same counter and the same occupancy audit.
            // A new allocation or traversal has new takeoffs. Joint pose
            // products already own their branch switches independently.
            bool descendant=!tree&&((station&&station->changesConnection())||(region&&!region->reconnect));
            if(cfg.feedback&&(init||ports||descendant||shrinking||(outlet&&outlet->trim))&&
               d.supplyForks.empty()&&!m.p.hw.splitters.empty()){
                auto sites=supplyCuts(m.p,trial.s);
                if(!sites.empty()){
                    bool competing=ranges::any_of(sites,[&](auto& site){
                        auto& c=trial.s.circuits[site.circuit];
                        return m.p.feeds.contains(c.key)&&withdrawalPlan(m.p,trial.s,c).demands.size()>1;
                    });
                    enqueue({d,version,sites.size()>1||competing});
                    cuts.back().descendant=descendant;
                    event["proposed_tree"]=true;
                }
            }
            // A neighborhood leaf cannot seed a new walk unless it wins.
            // Never prune a sample, a topology, a repair or a future start.
            if(cfg.feedback&&scanning&&probing&&moved>=0&&generation==cfg.rounds&&
               feasible.size()>=size_t(cfg.samples)&&boundedLeaf(cfg,limit,d,m,trial.s,feasible,event)){
                event["phase"]="bounded";
                event["proof_scope"]="leaf";
                ++cache.provenSkips;
                result.events.push_back(move(event));
                continue;
            }
            placing.stop();
            LocalFrontier localChoices{cfg,limit};
            vector<ForkSite> translated;
            if(cfg.feedback&&trimEdge>=0&&!leaderForks.empty()&&d.supplyForks.empty()&&
               !d.routeLeg&&trial.forks.sites.empty()&&d.chains==leader->chains){
                translated=leaderForks;
                for(auto& site:translated)site.trunk=site.trunk-Point{trimEdge==3,trimEdge==0};
                event["inherited_forks"]=translated.size();
            }
            // Moving an outlet opens a second interface. Keep the current
            // trim first while its rigid lower bound still fits. If it
            // cannot reach the cap or we need every remaining sample, try
            // the changed interface immediately. Neither case prunes it.
            if(outlet)translated=move(outlet->inherited);
            // While over the cap allow one further trim plus the missing
            // samples, within this branch's own window.
            int remaining=min(stop,trimStop)-version;
            int missing=max(0,cfg.samples-int(feasible.size()));
            // When the complete remaining neighborhood fits, a second
            // reservation visit would buy no opportunity for another move.
            bool fits=moved>=0&&schedules.empty()&&externalRepairs.empty()&&queue->motions.empty()&&queue->domains.empty()&&!queue->pendingJoint()&&cuts.empty()&&
                remaining>=int(neighborhood.moves.size()-neighborhood.next+queue->outlets.size());
            // A different station traversal can move the very outlet
            // that makes it possible. Evaluate that coupled decision in
            // its own pass rather than charging another pass to see it.
            bool edit=!station&&(shrinking||moved>=0||fromPressure);
            bool defer=cfg.feedback&&edit&&!fits&&leader&&!shiftedOutlets&&remaining>=missing&&
                (leaderArea<=limit||(shrinking&&remaining>missing&&
                 trimLowerBound(rigidBounds(d,m,trial.s),d,trial.s)<=limit));
            if(!d.realize(m.p,trial,fb,&cache,price,cfg.feedback?&localChoices:nullptr,nullptr,
                          translated.empty()?nullptr:&translated,defer)){
                // A splitter layout also depends on the new assignment.
                // Offer its cuts when the corresponding boundary is visited.
                if(event.erase("proposed_tree"))cuts.pop_back();
                event["phase"]="deferred";
                event["relocated_outlets"]=fb.exits.reassigned;
                keepOrders({},false);
                queue->outlets.push_back({move(d),move(trial.forks.sites),move(translated),version,generation,shrinking});
                result.events.push_back(move(event));
                continue;
            }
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
            vector<double> traffic;
            auto metrics=check(m.p,trial,&cache,cfg.feedback?&measured.demand:nullptr,cfg.feedback?&traffic:nullptr);
            if(ports){
                ++cache.ports.reviewed;
                event["graph_result"]="reviewed";
            }
            if(cfg.feedback&&!trial.grid.placed.empty()&&(init||poleMove||pending=="cover loads"))
                queue->grids.emplace_back(d,trial,version);
            if(d.directionalPipes)metrics["directional_pipes"]=true;
            if(!d.outletPairs.empty())metrics["outlet_joins"]=d.outletPairs.size();
            if(!d.collectors.empty())metrics["lane_collectors"]=d.collectors.size();
            if(!d.headers.empty())metrics["shared_headers"]=d.headers.size();
            if(!d.mirrors.empty())metrics["mirrored_machines"]=d.mirrors.size();
            metrics["branch"]=branch;
            if(pending=="reroute from simulation")metrics["runtime_of"]=repairOrigin;
            metrics["island"]=island;metrics["generation"]=generation;metrics["version"]=version;
            metrics["direct"]=trial.s.direct.size();metrics["groups"]=m.banks.size();
            if(!d.supplyForks.empty()||!d.network.empty())
                metrics["takeoffs"]=d.supplyForks.size()+ranges::count_if(d.network.links,[](auto& e){return e.out==1;});
            if(d.grid!=GridPolicy::Local)
                metrics["power"]["policy"]=d.grid==GridPolicy::Reserve?"reserve":"cover";
            if(previousBill&&(controlProbe||probing||pending=="cover loads"||pending=="reserve grid"||pending=="prune grid"))
                metrics["power"]["total_saving"]=previousBill-trial.value.bill;
            if(d.exchange&&price)metrics["reroute_saving"]=previousBill-trial.value.bill;
            metrics["routing_rounds"]=trial.routed.rounds;
            metrics["conflicts"]=trial.routed.conflicts;
            metrics["congestion_history"]={{"path_hits",trial.routed.conflicts},{"excess",trial.routed.excess},
                {"overloaded_resources",trial.routed.overloaded},{"peak_excess",trial.routed.peakExcess}};
            metrics["dual_stops"]=count_if(trial.s.tracks.begin(),trial.s.tracks.end(),
                [](auto& t){return t.mate>=0;})/2;
            if(loop||!d.returnCut.is_null()||d.jointServices){
                if(trial.value.bodyArea<=limit){
                    auto row=d.decisions(trial.forks.sites);
                    if(trial.powerEntry)row["power_entry"]=*trial.powerEntry;
                    metrics.update(J{{"branch",branch},{"island",island},{"generation",generation},
                                     {"version",version},{"groups",m.banks.size()},{"local_variant",d.jointServices?"facility_order":"return_cut"}});
                    if(loop){
                        metrics["local_variant"]=event.at("return_move");
                        if(event.contains("return_groups"))metrics["return_groups"]=event.at("return_groups");
                        // Follow the new installation rather than projecting
                        // all stock cuts from the original, scattered pose.
                        // Reuse a pending visit, never extend the trial limit.
                        if(loop->step==ReturnStep::Pack&&!returnTrials.empty()&&
                           returnTrials.front().step==ReturnStep::Partition&&
                           returnTrials.front().origin==loop->origin){
                            auto refined=returns::propose(p,trial.s,island+generation*cfg.islands);
                            if(!refined.is_null()&&refined.at("material")==loop->cut.at("material")){
                                auto& child=returnTrials.front();
                                child.parent=d;child.cut=move(refined);child.origin=version;
                            }
                        }
                    }
                    // The full local Pareto archive (including cheaper route
                    // edits) belongs to this exact pose, not its predecessor.
                    if(loop||!d.returnCut.is_null()){
                        auto base=d.decisions();base.erase("route_leg");
                        localChoices.collect(m.p,trial,base,{{"branch",branch},{"island",island},
                            {"generation",generation},{"version",version},{"grouping",structure}},result.closed);
                        if(metrics.contains("return_model")&&version<stop&&cfg.feedback){
                            auto key=loop?loop->cut.at("material").get<string>():
                                d.returnCut.at("material").get<string>();
                            if(p.retention.contains(key)&&returns::divisible(p,key,p.retention.at(key))){
                                // A routed child may seed an additional change.
                                // Never edit a signed ancestor in the archive.
                                J domain={{"material",key}};
                                if(!d.expedited.contains(key)&&(!loop||loop->step==ReturnStep::Order))
                                    returnTrials.push_back({d,domain,ReturnStep::Transit,version});
                                if(!d.returnCut.is_null()&&(!loop||loop->step==ReturnStep::Refine)){
                                    if(auto child=returns::refinePool(m.p,trial.s,d.returnCut)){
                                        auto next=d;next.returnCut=*child;
                                        returnTrials.push_back({move(next),*child,ReturnStep::Refine,version});
                                    }
                                }
                                if(loop&&loop->step==ReturnStep::Gather&&d.returnCut.is_null()){
                                    auto child=returns::propose(m.p,trial.s,island+generation*cfg.islands);
                                    if(!child.is_null()){
                                        auto next=d;next.returnCut=child;
                                        returnTrials.push_back({move(next),child,ReturnStep::Refine,version});
                                    }
                                }
                            }
                        }
                    }
                    result.reviewed.push_back(layoutIdentity(m.p,trial));
                    metrics["grouping"]=structure;
                    if(cfg.feedback)quoteServiceGrades(m.p,trial,metrics,row,result.independent);
                    result.closed.push_back({trial.value,metrics,move(row)});
                    event.update(metrics);event["reviewed"]=true;
                }else event["phase"]="blocked";
                result.events.push_back(move(event));
                continue;
            }
            if(choices&&cfg.feedback&&feasible.empty()){
                if(choices->offerResidual(m,d))reserveChoices();
                if(choices->offerLanes(m,d,trial.s))reserveChoices();
            }
            if(choices&&cfg.feedback&&!trial.sizing.siteOptions.empty())
                choices->open(p,d,inletOptions,{},trial.sizing.siteOptions);
            if(fb.exits.reassigned)metrics["relocated_outlets"]=fb.exits.reassigned;
            event.update(metrics);
            fb.describe(event);
            keepOrders({},true);
            if(cfg.feedback)measured.measure(m.p,trial,generation,traffic);
            if(trial.value.bodyArea>limit){
                event["phase"]="blocked";event["error"]="body area";event["limit"]=limit;
                event["proof_scope"]="installation";
                // Keep distinct installed contexts until their own visit.
                // No over-limit point enters the sample or delivery archive.
                if(cfg.feedback&&generation<cfg.rounds&&feasible.empty()){
                    cache.areaRepairs.push_back({d,metrics,trial.value,measured,trial.forks.sites,trial.powerEntry});
                    event["repair_excess_area"]=trial.value.bodyArea-limit;
                }
            }
            bool advance=false;
            if(!probing&&!d.pruneGrid){
                // A new packing gets its own walk. Before any legal area
                // exists, a tighter envelope is still useful for finding it.
                // A new supply topology on a tighter board has its own
                // edge moves. Walk it without displacing the other topology
                // in feasible, which still drives all cross-topology choices.
                bool newTopology=leader&&tree&&d.floor.area()<leader->floor.area()&&
                                 trial.value.bodyArea<=leaderArea;
                // With no parent and an incomplete opening sample, retain
                // the new geometry for exploration. It still competes with
                // every earlier sample when choosing a recommendation.
                bool opening=!parent&&shrinking&&feasible.size()<size_t(cfg.samples)&&
                             trial.value.bodyArea<=leaderArea;
                bool fresh=!leader||(init&&repacked)||newTopology||opening;
                if(newTopology)event["trim_start"]="topology";
                if(fresh){trims={};focusId=Finalists::anchor;}
                if(trial.value.bodyArea>limit){
                    advance=fresh||trial.value.bodyArea<leaderArea||
                            (trial.value.bodyArea==leaderArea&&(d.floor.area()<leader->floor.area()||
                             (d.floor.area()==leader->floor.area()&&trial.value.effort.cheaper(leaderCost))));
                }else{
                    trims.add(cfg,trial.value,metrics,feasible.size());
                    auto winner=trims.compact();
                    advance=winner==feasible.size();
                    if(!advance&&winner!=focusId){
                        auto& prior=winner==Finalists::anchor?*parent:feasible.at(winner);
                        leader=prior.plan;leader->pruneGrid=false;leaderForks=prior.forks;
                        leaderArea=prior.score.bodyArea;leaderCost=prior.score.effort;
                        shiftedOutlets=prior.metrics.contains("relocated_outlets");
                        if(cfg.feedback)pressure=prior.pressure;
                        nextEdge=compression=0;
                    }
                    focusId=winner;
                    auto& origin=winner==Finalists::anchor?parent->metrics:advance?metrics:feasible.at(winner).metrics;
                    event["trim_parent"]={origin.at("generation"),origin.at("version")};
                }
            }
            if(advance){
                if(!leader||trial.value.bodyArea<leaderArea)compression=0;
                if(init&&repacked)repriced=false;
                leader=d;leaderForks=trial.forks.sites;
                leaderCost=trial.value.effort;leaderArea=trial.value.bodyArea;
                shiftedOutlets=fb.exits.reassigned!=0;
                if(cfg.feedback)pressure=measured;
                if(cfg.feedback&&p.optimizeBeacons&&trial.value.beacons>1&&!sharedTried&&!d.sharedTower&&
                   version<stop&&feasible.size()+1>=size_t(cfg.samples)&&trial.value.bodyArea<=limit){
                    auto preview=cache.prepared;
                    Board fixed(m.p,preview);
                    ExitConflicts exits;
                    d.reserve(m.p,preview,fixed,exits);
                    if(auto site=proposeSharedTower(m.p,preview,fixed,trial.s,d.partition.avoid)){
                        shared=d;
                        shared->sharedTower=site;
                        shared->routeLeg.reset();
                    }
                }
                nextEdge=0;
                retireRepairs();
                // Trimming a board translates whole banks. It cannot
                // narrow the rectangle enclosing fixed machines and hands.
                if(!shrinking||packed||leaderArea<=limit)trimStop=cfg.passes;
                fixedExcess=false;
                if(leaderArea>limit){
                    auto fixed=rigidBounds(d,m,trial.s);
                    if(fixed.area()>limit){
                        event["fixed_area"]=fixed.area();
                        event["area_bound_scope"]="rigid translations";
                        fixedExcess=true;
                        nextEdge=4;
                    }else if(cfg.feedback&&choices&&!request&&!reserved&&feasible.empty()&&
                             trimStop==cfg.passes&&stop-version>=2*cfg.samples){
                        int lower=trimLowerBound(fixed,d,trial.s);
                        event["trim_lower_bound"]=lower;
                        event["area_bound_scope"]="current trim sequence";
                        if(lower>limit&&!choices->empty(p)){
                            int left=stop-version;
                            int share=max(cfg.samples,(left+waiting+1)/(waiting+2));
                            trimStop=stop-share;
                            event["remap_reserve"]=share;
                        }
                    }
                }
                // A randomized order can extend the body beyond its limit.
                // Test the unperturbed order on this initial packing
                // before a trim changes its exit clearances.
                if(init&&cfg.feedback&&leaderArea>limit&&nextEdge<4){
                    auto v=d;
                    v.plan(m,rng,0);
                    if(!seen.contains(v.decisions().dump()))repairs.push_back({move(v),-1,Reason::Footprint});
                }
            }
            // An over-limit installation can guide a trim above, but must
            // never count towards the samples needed to close this branch.
            if(trial.value.bodyArea<=limit){
                // Only spend discretionary passes AFTER a successful baseline.
                // No service envelope is a condition of admission or a bound
                // on another assignment. Existing alternatives remain queued.
                // Do not require the exploratory packing itself to route.
                // A different start may own the only measured footprint.
                if(cfg.feedback&&!offeredTrunk&&version<stop&&!probing&&
                   feasible.size()+1>=size_t(cfg.samples)&&d.network.empty()){
                    auto next=d;
                    SupplyChoices editsOnTrunk{1};
                    bool changed=false;
                    for(size_t i=0;i<min(next.chains.size(),trial.s.circuits.size());++i){
                        auto& c=trial.s.circuits[i];
                        if(c.fluid||c.network||c.laneSupply||c.input||c.output||c.tracks!=next.chains[i])continue;
                        auto uses=[&](const ForkSite& site){return ranges::find(c.tracks,site.track)!=c.tracks.end();};
                        if(ranges::any_of(trial.forks.sites,uses)||
                           ranges::any_of(d.supplyForks,[&](auto& pair){return uses(pair.second);}))continue;
                        auto path=shorterTrunk(m.p,trial.s,c.key,c.tracks,editsOnTrunk);
                        if(path.empty())continue;
                        next.chains[i]=move(path);
                        changed=true;
                    }
                    next.routeLeg.reset();
                    if(changed&&!seen.contains(next.decisions(trial.forks.sites).dump())){
                        event["trunk_walks"]=event.value("trunk_walks",0)+editsOnTrunk.walks;
                        event["station_exchanges"]=event.value("station_exchanges",0)+editsOnTrunk.exchanges;
                        repairs.push_back({move(next),-1,Reason::Deposits,version,{},trial.forks.sites});
                        offeredTrunk=true;
                    }
                }
                if(!consideredService&&cfg.feedback&&version<stop&&!probing&&
                   feasible.size()+1>=size_t(cfg.samples)&&(p.mixedInputs||p.competingItems)){
                    consideredService=true;
                    auto risk=ServicePressure::inspect(m.p,trial.s);
                    if(choices&&choices->offerCapacity(m,d,risk.burst)){
                        event["capacity_proposals"]=risk.burst;
                        reserveChoices();
                    }
                    if(!risk.competition.empty()){
                        event["shared_supply_exposure"]=risk.competition;
                        if(choices&&choices->reopenSupply(m,d,risk.competition,cfg.samples)){
                            event["reopen_service"]=risk.competition;
                            reserveChoices();
                        }
                        if(p.quota&&!d.paceCompetition&&(p.signalMode=="auto"||p.signalMode=="strong")&&
                           ranges::any_of(risk.consumers,[&](int i){return !trial.s.paced(i);})){
                            auto next=d;
                            next.paceCompetition=true;
                            next.routeLeg.reset();
                            if(!seen.contains(next.decisions(trial.forks.sites).dump()))
                                repairs.push_back({move(next),-1,Reason::Controls,version,{},trial.forks.sites});
                        }
                    }
                }
                // A hub can change the routable region. Rods alone can be
                // moved on the installed board by services::improve, without
                // displacing any original routing passes.
                if(cfg.feedback&&version<stop&&feasible.size()+1>=size_t(cfg.samples)&&!offeredEnvironment&&!trial.s.roboports.empty()){
                    auto next=d;
                    next.jointServices=true;next.grid=GridPolicy::Cover;next.routeLeg.reset();
                    repairs.push_back({move(next),-1,Reason::Deposits,version,{},trial.forks.sites});
                    offeredEnvironment=true;
                }
                // Hold the reviewed placement fixed for the first comparison.
                // Keep both independent edits and their product in the same budget.
                if(cfg.feedback&&version<stop&&d.returnCut.is_null()&&!d.routeLeg&&d.supplyForks.empty()){
                    for(auto& [key,r]:m.p.retention)if(returns::competing(r)&&!m.p.perish.contains(key)&&
                       offeredArbitration.insert(key).second){
                        for(int mode:{1,2,3}){
                            auto next=d;
                            if(mode&1)next.localCaps.insert(key);
                            if(mode&2)next.freshBranches.insert(key);
                            next.routeBox.reset();
                            repairs.push_back({move(next),-1,Reason::Deposits,version,{},trial.forks.sites});
                        }
                    }
                }
                // A return partition competes only after retaining a
                // physically reviewed parent. Charge its normal pass.
                if(cfg.feedback&&!offeredReturn&&version<stop&&feasible.size()+1>=size_t(cfg.samples)&&!m.p.retention.empty()&&
                   d.returnCut.is_null()&&d.supplyForks.empty()&&!d.routeLeg){
                    auto cut=returns::propose(m.p,trial.s,island+generation*cfg.islands);
                    if(!cut.is_null()){
                        auto next=d;
                        next.returnCut=cut;
                        next.routeBox.reset();
                        auto sibling=[&](Arrangement choice){
                            stockSiblings.push_back({move(choice),-1,Reason::Deposits,version,{},trial.forks.sites});
                        };
                        for(auto& assignment:returns::neighbours(m.p,trial.s,cut)){
                            auto choice=next;
                            choice.returnCut=assignment;
                            sibling(move(choice));
                        }
                        auto relocated=next;
                        if(returns::moveHome(m,trial.s,cut,relocated.floor))sibling(move(relocated));
                        ranges::reverse(stockSiblings);
                        repairs.push_back({move(next),-1,Reason::Deposits,version,{},trial.forks.sites});
                        offeredReturn=true;
                        // Distinct discretionary visits within the same fit
                        // budget. A successful cut does not close its joint
                        // neighborhood or suppress the unsplit alternatives.
                        returnAnchor=metrics.contains("return_model")?metrics.at("return_model").at("mean_cycle_seconds").get<double>():returnAnchor;
                        returnTrials.push_back({d,cut,ReturnStep::Gather,version});
                        returnTrials.push_back({d,cut,ReturnStep::Order,version});
                        returnTrials.push_back({d,cut,ReturnStep::Pack,version});
                        returnTrials.push_back({d,cut,ReturnStep::Partition,version});
                        auto launch=returns::launch(m.p,trial.s,cut.at("material").get<string>());
                        if(!launch.is_null())returnTrials.push_back({d,move(launch),ReturnStep::Launch,version});
                        packedReturn=true;
                    }
                }
                if(cfg.feedback&&!revisitedReturn&&version<stop&&feasible.size()+1>=size_t(cfg.samples)&&
                   metrics.contains("return_model")&&d.returnCut.is_null()&&
                   (!d.supplyForks.empty()||d.routeLeg)&&
                   metrics.at("return_model").at("mean_cycle_seconds").get<double>()<returnAnchor){
                    auto cut=returns::propose(m.p,trial.s,island+generation*cfg.islands);
                    if(!cut.is_null()){
                        revisitedReturn=true;
                        returnTrials.push_front({d,cut,ReturnStep::Gather,version});
                        returnTrials.push_back({d,cut,ReturnStep::Refine,version});
                        returnTrials.push_back({d,cut,ReturnStep::Transit,version});
                    }
                }
                // The economical route remains in the archive. Compare a
                // different injection order at the same sites, paying an
                // ordinary pass for routing, capacity and placement checks.
                if(price&&version<stop){
                    auto next=d;
                    bool changed=false;
                    set<int> flips;
                    for(size_t i=0;i<min(trial.s.circuits.size(),next.chains.size());++i){
                        auto order=DepositPriority::prefix(m.p,trial.s,trial.s.circuits[i]);
                        if(!order.reorder(next.chains.at(i)))continue;
                        changed=true;
                        flips.merge(shortTraversal(trial.s.tracks,next.chains[i]));
                    }
                    if(changed){
                        next.routeLeg.reset();
                        auto offer=[&]{
                            if(!seen.contains(next.decisions(trial.forks.sites).dump()))
                                repairs.push_back({next,-1,Reason::Deposits,version,{},trial.forks.sites});
                        };
                        // LIFO. Try preserving the installed footprint with
                        // freshly oriented stations. Retain the unrestricted
                        // order edit even if that smaller domain is blocked.
                        offer();
                        auto body=Footprint(m.p,trial.s).body;
                        if(body.area()<d.floor.area())next.routeBox=body;
                        if(!flips.empty())next.orient(m,[&](int id,set<int>& reversed,int localId){
                            if(flips.contains(id)&&!reversed.erase(localId))reversed.insert(localId);
                        });
                        if(next.routeBox||!flips.empty())offer();
                    }
                }
                // Compare a physical terminal edit only against a retained,
                // reviewed parent. It spends a regular pass, not a new root.
                if(cfg.feedback&&!offeredPorts&&version<stop&&trial.forks.sites.empty()&&
                   d.outletPairs.empty()&&d.collectors.empty()&&d.headers.empty()&&d.mirrors.empty()&&
                   d.returnCut.is_null()&&d.network.empty()&&d.supplyForks.empty()){
                    auto alternatives=port_layout::propose(m,d,trial.s);
                    offeredPorts=!alternatives.empty();
                    if(offeredPorts)event["port_layout_proposals"]=alternatives.size();
                    // Rotate the starting proposal. Do not let optional
                    // terminal variants consume the entire remaining walk.
                    size_t n=alternatives.size(),startAt=(unsigned(cfg.seed)+generation)%max<size_t>(1,n);
                    if(n>1&&stop-version>1&&alternatives.back().directionalPipes){
                        // A failed dense row and its belt-only sibling share
                        // the same pipe geometry. Diversify spatially first.
                        auto it=find_if(alternatives.rbegin(),alternatives.rend(),[](auto& a){
                            return !a.directionalPipes&&!a.outletPairs.empty();
                        });
                        if(it!=alternatives.rend())iter_swap(it,alternatives.rbegin()+1);
                    }
                    for(size_t j=min(n,size_t(cfg.samples));j>0;--j){
                        auto& v=alternatives[(2*n-startAt-j)%n];
                        repairs.push_back({move(v),-1,Reason::Deposits,version});
                    }
                }
                // A complete sample set can already close. Spend a remaining
                // pass on a measured bottleneck without enlarging the batch.
                if(cache.simulate&&!probing&&version<stop&&feasible.size()+1>=size_t(cfg.samples)){
                    auto simulate=exchange(cache.simulate,{});
                    auto report=simulate(m.p,trial,metrics);
                    if(!report.is_null()){
                        set<string> affectedKeys;
                        bool delivery=report.value("scope","")=="first_wave";
                        auto& feedback=event["runtime_feedback"];
                        if(delivery){
                            feedback={{"scope","first_wave"},{"events",0},{"complete",report.at("complete")}};
                            if(report.at("complete")==true&&report.contains("critical_material")){
                                affectedKeys.insert(report.at("critical_material").get<string>());
                                if(choices&&choices->reopenSupply(m,d,affectedKeys,cfg.samples)){
                                    event["reopen_supply"]=affectedKeys;
                                    reserveChoices();
                                }
                            }
                        }else if(!report.at("truncated").get<bool>()){
                            for(auto& [key,row]:report.at("materials").items())
                                if(row.at("blocked")>0||row.at("shortage")>0||row.at("expired_mean")>0)
                                    affectedKeys.insert(key);
                        }
                        if(!delivery)for(auto key:{"trials","steady","truncated","blocked","shortage","spoiled","pending"})
                            feedback[key]=report.at(key);
                        if(delivery&&choices&&report.value("complete",false)&&report.contains("joint_input_per_second")){
                            auto& loads=report.at("joint_input_per_second");
                            auto it=std::max_element(loads.begin(),loads.end());
                            if(choices->offerJointInput(m,d,trial.s,it.key())){
                                feedback["joint_input_proposal"]=it.key();
                                affectedKeys.insert(it.key());
                                reserveChoices();
                            }
                        }
                        auto next=d;
                        set<string> belts;
                        for(auto& c:trial.s.circuits)if(!c.fluid&&affectedKeys.contains(c.key)&&
                                                       (delivery||p.stochastic||p.perish.contains(c.key))){
                            belts.insert(c.key);
                            // Geometric timing feedback must not force the
                            // maximum belt tier on deterministic material.
                            if(!delivery)next.expedited.insert(c.key);
                        }
                        feedback["materials"]=belts;
                        if(report.contains("model_key"))event["runtime_sample"]=move(report);
                        if(!belts.empty()){
                            next.routeLeg.reset();
                            int changed=shortenTransit(next,m,trial.s,belts);
                            if(!seen.contains(next.decisions().dump()))
                                repairs.push_back({move(next),changed,Reason::Runtime,version});
                            if(delivery&&cfg.feedback&&orderWork){
                                JointNeighborhood domain(m,context(m),&trial.s,belts,cfg.samples);
                                if(auto added=queue->generate(domain,orderWork,max(0,stop-version),cache.jointWork)){
                                    feedback["joint_poses"]=added;
                                    auto step=queue->takeFresh();
                                    auto plan=step.apply();
                                    repairs.push_back({move(plan),-1,Reason::Runtime,version,move(step)});
                                }
                            }
                        }
                    }
                }
                if(!localChoices.points.empty()||!localChoices.timed.empty()||!localChoices.independent.empty()){
                    auto base=d.decisions();
                    base.erase("route_leg");
                    auto before=variants.size();
                    localChoices.collect(m.p,trial,base,{{"branch",branch},{"island",island},{"generation",generation},
                                                {"version",version},{"groups",m.banks.size()}},variants);
                    if(variants.size()>before)event["local_variants"]=variants.size()-before;
                }
                if(cfg.feedback){
                    auto row=d.decisions(trial.forks.sites);
                    if(trial.powerEntry)row["power_entry"]=*trial.powerEntry;
                    quoteServiceGrades(m.p,trial,metrics,row,variants);
                }
                auto key=layoutIdentity(m.p,trial);
                event["reviewed"]=true;
                result.reviewed.push_back(key);
                cache.observer.accept(m.p,trial,metrics);
                layouts.insert(key);
                feasible.push_back({move(d),move(metrics),trial.value,move(measured),move(trial.forks.sites),trial.powerEntry});
                // A routable layout can still be obstructed by long rigid
                // rectangles. Keep its full sample set and give a distinct
                // partition an independent window within the same budget.
                if(feasible.size()==size_t(cfg.samples)&&choices&&cfg.feedback&&!request&&!choices->packing){
                    auto& from=recommend(feasible,cfg);
                    int cells=0;
                    for(auto& b:m.banks)cells+=b.size.x*b.size.y;
                    if(from.score.bodyArea>siteBudget(m,cells,1,cfg.aspect?cfg.aspect:1.))
                        proposeSplit(m,from.plan);
                }
                // When trimming can still meet the bound, preserve its
                // sample window before opening a discretionary remap.
                if(feasible.size()==size_t(cfg.samples)&&choices&&cfg.feedback&&!request&&!reserved){
                    // One remapping family competes with relative bank moves.
                    // Rotate its opportunity across independent starts. Only
                    // reserve a minimum sample window, not a fixed fraction
                    // of every island's ongoing geometry improvement.
                    size_t movable=max<size_t>(1,m.banks.size());
                    size_t stream=unsigned(cfg.seed)+size_t(island)+size_t(generation)*cfg.islands;
                    if(stream%movable==0&&version+cfg.samples<=stop&&!choices->empty(p)){
                        reserved=true;
                        scanLimit=cfg.passes-cfg.samples;
                        stop=min(stop,scanLimit);
                    }
                }
                if(scanning)neighborhood.consider(recommend(feasible,cfg,parent&&parent->score.bodyArea<=limit?parent:nullptr));
            }
        }catch(const Blocked& e){
            if(e.requiredRate>0&&!e.stations.empty()){
                event["capacity_cut"]={{"material",e.net},{"stations",e.stations},
                    {"group",e.group},{"required",e.requiredRate},{"available",e.availableRate},
                    {"excess",e.requiredRate-e.availableRate}};
            }
            if(loop){
                // Matching is a proposal for this precise pose and station
                // sequence. Charge its full replay to the next normal pass.
                if(!fb.exits.ids.empty()){
                    event["exit_conflict"]=fb.exits.example;
                    event["exit_conflict"]["queued"]=false;
                    if(!loop->reoriented&&mapped&&cfg.feedback&&version<stop&&fb.exits.reversible&&
                       !fb.exits.flips.empty()&&ranges::all_of(fb.exits.flips,[&](int id){return flip(d,*mapped,id);})&&
                       !seen.contains(d.decisions().dump())){
                        loop->parent=move(d);loop->reoriented=true;
                        returnTrials.push_front(move(*loop));
                        event["exit_conflict"]["queued"]=true;
                        event["exit_conflict"]["reversed"]=fb.exits.flips;
                    }
                }
                event["phase"]="blocked";event["error"]=e.what();
                result.events.push_back(move(event));continue;
            }
            // No feasible serial layout is required to open a spatial
            // alternative. Preserve the first ordinary start and its repairs.
            if(!packedReturn&&init&&mapped&&cfg.feedback&&feasible.empty()&&
               version+cfg.samples<stop&&!d.floor.poses.empty()&&!p.retention.empty()){
                for(auto& [key,rule]:p.retention)if(returns::divisible(p,key,rule)){
                    J seedCut={{"material",key}};
                    returnTrials.push_back({d,move(seedCut),ReturnStep::Pack,version});
                    packedReturn=true;break;
                }
            }
            if(!d.returnCut.is_null()||d.jointServices){
                if(!d.returnCut.is_null())event["return_cut"]=d.returnCut;
                event["phase"]="blocked";event["error"]=e.what();
                auto points=e.controlSites;
                if(points.empty()&&trial.grid.gap)points.emplace_back(trial.grid.gap->x,trial.grid.gap->y);
                event["stock_signals"]={{"material",e.net},{"missing",e.first},{"sites",points},
                    {"joint",trial.s.routeSignals},{"retries",trial.s.signalRepairs}};
                // A failed local witness owns neither the entire partition
                // nor any other facility order. Re-enter the normal work
                // queue only; never extend stop or alter the parent archive.
                if(cfg.feedback&&version<stop){
                    if(!d.returnCut.is_null()&&!stockSiblings.empty()){
                        auto item=move(stockSiblings.back());
                        stockSiblings.pop_back();
                        if(!points.empty()&&!aimedStock){
                            auto [x,y]=points.back();
                            if(x>=0&&x<d.floor.width&&y>=0&&y<d.floor.height){
                                aimedStock=true;
                                auto aimed=item;
                                aimed.plan=d;
                                aimed.plan.returnCut["aim"]=vector<int>{x,y};
                                stockSiblings.insert(stockSiblings.begin(),move(aimed));
                            }
                        }
                        repairs.push_back(move(item));
                    }else if(d.jointServices&&!retryFacilities){
                        auto alternate=d;
                        alternate.grid=d.grid==GridPolicy::Cover?GridPolicy::Reserve:GridPolicy::Cover;
                        alternate.pruneGrid=false;
                        repairs.push_back({move(alternate),-1,Reason::Deposits,version,{},trial.forks.sites});
                        retryFacilities=true;
                    }
                }
                result.events.push_back(move(event));continue;
            }
            if(cfg.feedback&&mapped&&!offeredEnvironment&&version<stop&&!d.chains.empty()&&
               (p.requester||string_view(e.what())=="lightning coverage")&&(!p.requester||trial.s.provider>=0)){
                auto next=d;
                next.jointServices=true;next.grid=GridPolicy::Cover;next.routeLeg.reset();
                repairs.push_back({move(next),-1,Reason::Deposits,version,{},trial.forks.sites});
                offeredEnvironment=true;
            }
            if(ports){
                auto& ticket=*ports->ready;
                if(ticket.constructed)event["graph_construction"]=true;
                if(ticket.revised)event["graph_revision"]=true;
                ticket.feedback=e.conflict;
                if(!e.net.empty())ticket.conflicts.emplace(e.net,-1);
                if(!fb.links.empty())for(int id:affected(fb))
                    if(id>=0&&id<int(trial.s.tracks.size()))
                        ticket.conflicts[trial.s.tracks[id].key]=id;
                if(e.flow==Blocked::Flow::Unresolved){
                    ++cache.ports.unsolved;
                    event["graph_result"]="flow_unresolved";
                }else if(e.flow==Blocked::Flow::FixedConflict||fb.fixedConflict()||fb.exits.tile||
                         e.orders==Blocked::Orders::FixedStations||e.orders==Blocked::Orders::KnownConflict){
                    ++cache.ports.proven;
                    event["graph_result"]="fixed_conflict";
                }else if(fb.failure.workLimited||fb.failure.roundLimited||e.orders==Blocked::Orders::Limited){
                    ++cache.ports.limited;
                    event["graph_result"]="limited";
                }else event["graph_result"]="blocked";
            }
            // Excessive extent rules out this installed segment only. Offer
            // shorter rows without imposing a width limit on the factory.
            if(mapped&&e.conflict==Conflict::Pipeline)
                proposeSplit(cache.rows(p,d.depth,d.opposed,d.gap,d.partition),d);
            if(cfg.feedback&&mapped&&trial.grid.gap&&!trial.grid.placed.empty())
                queue->grids.emplace_front(d,trial,version);
            if(station&&!rebuild&&fb.fixedConflict()&&walkOrigin->redirect(affected(fb)))
                event["conflict_backtrack"]=true;
            if(mapped)keepOrders(e.net,false);
            if(init)branchTransfer(d,e.alternatives,true);
            if(choices&&cfg.feedback){
                auto& sites=mapped?mapped->siteDomain.last:e.sites;
                if(choices->reopen(p,d,e,sites))event["interface_reopened"]=true;
            }
            if(choices&&cfg.feedback&&init&&!mapped)choices->open(p,d,inletOptions,e.boundaries,e.sites);
            if(cfg.feedback&&mapped&&choices&&!p.feeds.empty()&&
               (e.conflict==Conflict::Controls||e.conflict==Conflict::Capacity||
                fb.failure.job>=0||fb.failure.excess>0)){
                set<string> affectedNets;
                if(p.feeds.contains(e.net))affectedNets.insert(e.net);
                if(!fb.links.empty())for(int id:affected(fb)){
                    auto& net=trial.s.tracks.at(id).key;
                    if(p.feeds.contains(net))affectedNets.insert(net);
                }
                for(auto& [key,_]:d.internal)affectedNets.erase(key);
                if(!affectedNets.empty()){
                    auto& mapping=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    if(choices->reopenSupply(mapping,d,affectedNets,cfg.samples)){
                        event["reopen_supply"]=affectedNets;
                        reserveChoices();
                    }
                }
            }
            if(choices&&cfg.feedback&&p.centralized&&init){
                set<string> nets;
                if(p.boundary.contains(e.net)&&p.boundary.at(e.net)>0)nets.insert(e.net);
                if(!fb.links.empty())for(int id:affected(fb)){
                    auto& t=trial.s.tracks.at(id);
                    if(p.boundary.contains(t.key)&&p.boundary.at(t.key)>0)nets.insert(t.key);
                }
                choices->focus(d.partition,nets);
            }
            const auto* hitTower=blockingBeacon(trial,fb);
            if(cfg.feedback&&mapped&&choices&&!p.beacons.empty()&&(init||shrinking||hitTower)&&
               (hitTower||e.conflict==Conflict::Beacon||(e.conflict==Conflict::Capacity&&e.requiredRate>0&&e.group>=0)||
                !fb.exits.ids.empty()||fb.failure.job>=0||
                fb.failure.excess>0||trial.grid.gap)){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                if(!choices->cover||d.floor.area()<choices->cover->plan.floor.area()){
                    if(auto moveCover=changeCover(d,m,trial,fb,e.group,hitTower)){
                        if(hitTower)event["blocked_beacon"]=hitTower->p;
                        event["cover_change"]=moveCover->plan.partition.avoid;
                        choices->cover=move(moveCover);
                        if(!request&&choices->empty(p)&&version+cfg.samples<=stop)
                            stop=min(stop,cfg.passes-cfg.samples);
                    }
                }
            }
            if(mapped&&init&&!leader&&version-startVersion>=cfg.samples)reserveChoices();
            event["phase"]="blocked";event["error"]=e.what();event["net"]=e.net;
            if(e.fieldReceiver>=0){
                event["field_receiver"]=e.fieldReceiver;
                event["field_module"]=p.module(e.fieldReceiver).key;
            }
            event["proof_scope"]=fb.fixedConflict()?"fixed_requests":"none";
            if(e.flow==Blocked::Flow::FixedConflict)event["proof_scope"]="fixed_junctions";
            if(e.orders==Blocked::Orders::FixedStations||e.orders==Blocked::Orders::KnownConflict){
                event["proof_scope"]="fixed_stations";
                if(e.orders==Blocked::Orders::KnownConflict)event["reused_conflict"]=true;
                else if(cache.capacities.learned>capacityProofs)event["learned_conflict"]=true;
            }
            if(e.orders==Blocked::Orders::Limited)event["order_search_limited"]=true;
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
               (!d.partition.faces.empty()||!d.partition.sockets.empty()||!d.partition.avoid.empty()||
                !d.partition.offsets.empty()||d.partition.handoffs||!d.partition.sites.empty())){
                // A local change is one proposal, not a permanent override
                // of subsequent independent starts.
                mappingSeed.reset();
            }
            if(e.conflict!=Conflict::Other)event["constraint"]=constraintName(e.conflict);
            if(!fb.links.empty())event["routed"]=true;
            auto& fail=fb.failure;
            // Widen a site only on measured congestion. A pending serial
            // attempt is not evidence that its banks need to be moved.
            if(!cuts.empty()&&cuts.back().generation==generation&&cuts.back().origin==version&&
               cuts.back().bus&&!leader&&fail.excess>0){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                auto wider=cuts.back();
                if(openAisle(wider.plan.floor,m,cache.prepared,min(limit,gridLimit))){
                    wider.aisle=true;
                    if(wider.networks){
                        wider.networks=make_shared<PortSpace>(*wider.networks);
                        wider.networks->restart(cache.ports);
                    }
                    enqueue(move(wider));
                }
            }
            fb.describe(event);
            if(auto& hit=fb.exits.tile){
                TileScope scope(trial.s,*hit);
                event["proof_scope"]="fixed_claims";
                event["tile_conflict"]={{"cell",hit->cell},{"held",Board::describe(p,trial.s,hit->held)},
                    {"requested",Board::describe(p,trial.s,hit->requested)},{"banks",scope.banks},{"tracks",scope.tracks}};
                if(walkOrigin&&!rebuild){
                    bool fresh=walkOrigin->conflicts.insert(*hit).second;
                    event[fresh?"learned_conflict":"reused_conflict"]=true;
                    if(walkOrigin->redirect({scope.tracks.begin(),scope.tracks.end()}))event["conflict_backtrack"]=true;
                }
                // Follow a new owner across the current region boundary.
                // A second copy of the same domain would only replay its
                // prefix; the parent retains its untried displacements.
                bool outside=!region||ranges::any_of(scope.banks,[&](int i){
                    return !region->state.section.banks.contains(i);
                });
                if(cfg.feedback&&mapped&&!scope.banks.empty()&&outside&&
                   (version<stop||generation<cfg.rounds)){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    // A changed pose will be scheduled and routed again.
                    // Keep the original partition and all its other choices.
                    queue->motions.emplace_back(m,context(m),vector<Point>{hit->cell},
                                                installedPorts(trial.s),INT_MAX,scope.banks);
                    RoutePressure conflict;
                    conflict.version=version;
                    for(int id:scope.tracks)conflict.blockedNets.insert(trial.s.tracks.at(id).key);
                    for(int i:scope.banks)conflict.stops.push_back({-1,i,0});
                    if(choices)choices->focus(d.partition,conflict.blockedNets);
                    if(!leader&&!regroup&&repairs.empty()&&!powerRepair&&reopen(d,m,conflict)){
                        event["regroup"]=pending;
                        event["conflict_backtrack"]=true;
                    }
                }
            }
            if(fail.excess>=0){
                event["initial_excess"]=fail.initialExcess;
                event["excess"]=fail.excess;event["peak_excess"]=fail.peak;
                event["overloaded_resources"]=fail.resources.size();
                event["conflicting_paths"]=fail.jobs.size();
            }
            if(e.requiredRate>0){
                event["required_rate"]=e.requiredRate;
                event["available_rate"]=e.availableRate;
            }
            auto detach=[&]{
                if(e.release<0)return false;
                if(e.directSource>=0){
                    if(d.partition.handoffs)
                        return d.partition.handoffs->erase({e.net,e.directSource,e.release})>0;
                    if(mapped&&d.partition.partial){
                        auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                        if(choices&&cfg.feedback)choices->offerResidual(m,d);
                        SiteKey site{"unpair:"+e.net,e.directSource,e.release};
                        if(m.siteDomain.last.contains(site))
                            return d.partition.sites.emplace(move(site),1).second;
                    }
                }
                // Row decisions use the module's first id even when a
                // later receiver was the one to expose the conflict.
                return releaseRow(d,d.partition.handoffs?e.release:p.module(e.release).first);
            };
            if(init&&detach()){
                event["release"]=e.release;
                if(e.conflict==Conflict::Controls&&!leader&&choices&&!request&&cfg.feedback&&
                   start==Start::Fresh&&stop-version>=2*cfg.samples){
                    // Removing one direct hand and resampling the entire
                    // supply support are independent search directions.
                    // Retain the local edit in the remap queue, not as a
                    // permanent restriction on the next independent start.
                    if(choices->queued.insert(RemapQueue::key(d)).second)
                        choices->pending.push_front({move(d),"repartition direct component",nullptr});
                    reserveChoices();
                    independentStart=true;
                }else{
                    pending="repartition direct component";
                    regroup=move(d);
                }
                result.events.push_back(move(event));
                continue;
            }
            if(!mapped&&init&&!leader&&choices&&!choices->empty(p)&&version+cfg.samples<=stop){
                auto next=choices->take(p);
                pending=move(next.action);
                regroup=move(next.plan);
                result.events.push_back(move(event));
                continue;
            }
            auto jointRepair=[&](const Mapping& m,const vector<Point>& hot){
                if(m.banks.empty()||hot.empty()||(version>=stop&&generation==cfg.rounds))return;
                vector<RegionMove> moves;
                if(version<stop)moves=region?relieveRegion(m,context(m),trial.s,hot,region->state.section.banks):
                                            relieveRegion(m,context(m),trial.s,hot);
                for(auto& v:moves)event["joint_proposals"].push_back({{"banks",v.state.section.banks},{"shift",v.step}});
                if(!region){
                    MotionDomain domain(m,context(m),hot,installedPorts(trial.s));
                    // Compare relief on the same one-step neighborhood.
                    // A rigid translation of the entire plant cannot alter
                    // distances between banks. Also price a relative move
                    // before spending the next trial on that translation.
                    if(version<stop&&(moves.empty()||moves.front().state.section.banks.size()==m.banks.size()||
                                      domain.localRelief>moves.front().relief)){
                        if(auto relative=moveFrom(domain,m)){
                            event["relative_proposal"]=relative->state.section.banks;
                            if(moves.empty()||relative->rank()<moves.front().rank())
                                moves.insert(moves.begin(),move(*relative));
                            else queue->regions.push_back(move(*relative));
                        }
                    }
                    if(!domain.done())queue->motions.push_back(move(domain));
                }
                if(moves.empty())return;
                // Cross the measured cut before testing the displacement
                // alone. Its old supply assignment need not work at P'.
                if(orderWork){
                    set<string> keys;
                    if(!e.net.empty())keys.insert(e.net);
                    if(!fb.links.empty())for(int id:affected(fb))keys.insert(trial.s.tracks.at(id).key);
                    JointNeighborhood domain(m,context(m),&trial.s,move(keys),cfg.samples);
                    event["joint_poses"]=queue->openJoint(domain,moves);
                }
                // Prefer a pressure-reducing repair. Other displacements
                // remain in the same branch, anchored to the original board.
                auto& firstMove=moves.front();
                bool immediate=firstMove.relief>0&&(feasible.empty()||
                    (!firstMove.displaces&&firstMove.state.section.crossing.empty()));
                if(immediate){
                    auto next=firstMove.apply();
                    repairs.insert(repairs.begin(),Repair{move(next),-1,Reason::Congestion,version,move(firstMove)});
                }else event["deferred_boundary"]=true;
                for(size_t i=moves.size();i>size_t(immediate);--i)queue->regions.push_back(move(moves[i-1]));
            };
            if(cfg.feedback&&mapped&&e.controlSite==Blocked::ControlSite::Path&&region&&orderWork){
                // The reader depends on the common path before the first
                // withdrawal. Promote a sibling on that material once per
                // parent. Further siblings stay in the regular rotation.
                auto& base=*region->state.context;
                if(redirected.emplace(base.generation,base.origin,e.net).second)
                    if(auto retry=queue->redirect(region->state,e.net)){
                        --orderWork;
                        auto next=retry->apply();
                        repairs.push_back({move(next),-1,Reason::Controls,base.origin,move(*retry)});
                        event["redirected_material"]=e.net;
                    }
            }
            if(cfg.feedback&&mapped&&!e.controlSites.empty()&&e.controlSite==Blocked::ControlSite::Equipment&&
               d.grid!=GridPolicy::Cover){
                auto next=d;
                next.grid=GridPolicy::Cover;
                next.pruneGrid=false;
                next.routeLeg.reset();
                if(!seen.contains(next.decisions(trial.forks.sites).dump())){
                    Repair repair{move(next),-1,Reason::Controls,version};
                    repair.forks=trial.forks.sites;
                    if(probing)probeControl=move(repair);
                    else repairs.push_back(move(repair));
                }
            }
            if(probing){
                if(trial.grid.gap)event["power_gap"]=*trial.grid.gap;
                if(region&&mapped&&!fb.hot.empty())
                    jointRepair(cache.rows(p,d.depth,d.opposed,d.gap,d.partition),fb.hot);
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
            if(cfg.feedback&&mapped&&!e.controlSites.empty()){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                vector<Point> sites;
                for(auto [x,y]:e.controlSites)sites.push_back({x,y});
                event["control_sites"]=sites;
                jointRepair(m,sites);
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
            // Reopen the interface only in this proposal. Never infer
            // global infeasibility from an uncovered footprint.
            auto reopenContacts=[&](const Mapping& m,int id){
                SiteKey columns{"columns",id,0};
                if(!m.siteDomain.last.contains(columns)||d.partition.sites.contains(columns)||
                   !contactAttempts.insert(id).second)return;
                auto next=d;
                next.partition.inlets=InletPlan::parallel(p,p.module(id),d.partition.inlets);
                next.partition.sites[columns]=1;
                event["coverage_contacts"]=id;
                pending="reopen service contacts";
                regroup=move(next);
            };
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
                    if(changed<0)jointRepair(m,{gap});
                    // A gap inside a long row can survive every translation.
                    // Repack it with service positions and rebuild every net.
                    if(changed<0&&!leader){
                        for(int i=0;i<int(m.banks.size());++i){
                            auto& bank=m.banks[i];auto& pose=d.floor.poses[i];
                            Point z=bank.box(pose.turn),v=gap-pose.pos;
                            if(v.x<0||v.x>=z.x||v.y<0||v.y>=z.y||bank.devices.empty())continue;
                            if(bank.devices.size()==1){
                                reopenContacts(m,bank.devices.front().first);
                                if(regroup)break;
                                continue;
                            }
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
            // An aisle trapped between two continuous tracks cannot be
            // opened by translating that row. Reuse the normal station cut
            // to propose two independently routable banks on this branch.
            if(cfg.feedback&&mapped&&!leader&&!regroup&&e.thermalMachine>=0){
                auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                for(int i=0;i<int(m.banks.size());++i){
                    if(!ranges::any_of(m.banks[i].devices,[&](auto& v){return v.first==e.thermalMachine;}))continue;
                    int cut=m.splitDevice(i);
                    auto next=d;
                    if(cut>=0&&next.partition.cuts.insert(cut).second&&splitAttempts.emplace(e.net,cut).second){
                        event["heat_split"]=cut;
                        pending="open thermal service path";
                        regroup=move(next);
                    }else reopenContacts(m,e.thermalMachine);
                    break;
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
            // The fixed stations have no feasible order. A different cut
            // or mapping can change those very stations. Keep the other
            // cuts and prioritize the banks involved in this circuit.
            if(cfg.feedback&&mapped&&!leader&&!e.stations.empty()){
                if(!regroup&&repairs.empty()&&!powerRepair){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    RoutePressure conflict;
                    conflict.version=version;
                    conflict.blockedNets.insert(e.net);
                    set<int> ids(e.stations.begin(),e.stations.end());
                    int id=0;
                    for(int i=0;i<int(m.banks.size());++i)
                        for(size_t j=0;j<m.banks[i].tracks.size();++j,++id)
                            if(ids.contains(id))conflict.stops.push_back({id,i,0});
                    if(reopen(d,m,conflict))event["regroup"]=pending;
                }
                if(regroup)event["conflict_backtrack"]=true;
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
                    if(ranges::all_of(fb.exits.flips,[&](int id){return flip(d,m,id);})&&
                       !seen.contains(d.decisions().dump())){
                        event["exit_conflict"]["queued"]=true;
                        event["exit_conflict"]["reversed"]=fb.exits.flips;
                        repairs.push_back({move(d),-1,Reason::Exit,version});
                    }
                }
            }
            if(cfg.feedback&&!fb.links.empty()){
                // A proof rules out the current requests. It says nothing
                // about how close the rest of this trim is to routing.
                // Only measured residual congestion can prioritize a small
                // local repair over the other geometric proposals.
                bool access=fail.job>=0;
                auto forced=fail.forcedResource>=0||fail.cut.violated();
                bool nearEdge=(shrinking||tree||pending=="share beacon sites")&&!access&&
                    fail.excess>0&&fail.excess<=2;
                bool startup=!leader&&(access||forced||(fail.excess>0&&(fail.excess<=Congestion::repairable||fail.stalled)))&&
                             ((!access&&fail.excess>0&&fail.excess<bestConflict)||(repairs.empty()&&init));
                if(nearEdge||startup){
                    if(fail.excess>0)bestConflict=fail.excess;
                    auto ids=affected(fb);
                    permute(ids,edits);
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    retireRepairs();
                    if(!fb.hot.empty()){
                        auto v=d;
                        int j=RoutePressure::openChannel(v.floor,m,fb.hot);
                        if(j>=0&&!seen.contains(v.decisions().dump())){
                            repairs.push_back({move(v),j});
                            event["hot"]=fb.hot.front();
                        }
                    }
                    auto spatial=repairs.size();
                    // Widespread persistent congestion needs a free aisle
                    // or a changed partition, not a sequence of port flips.
                    if(access||fail.excess<=Congestion::repairable)for(int id:ids){
                        auto v=d;
                        if(flip(v,m,id)&&!seen.contains(v.decisions().dump()))repairs.push_back({move(v)});
                        if(repairs.size()==spatial+4)break;
                    }
                    event["affected"]=ids;
                }
                // A large conflict can block every individual move. Its
                // coupled repair has its own contact and cut calculation.
                if(!fb.hot.empty()&&(init||shrinking||tree||nearEdge||startup||region)){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    jointRepair(m,fb.hot);
                }
                if(!leader&&!regroup&&repairs.empty()&&!powerRepair&&(access||forced||fail.excess>0)){
                    auto& m=cache.rows(p,d.depth,d.opposed,d.gap,d.partition);
                    RoutePressure conflict;
                    conflict.version=version;
                    for(int id:affected(fb)){
                        auto& track=trial.s.tracks.at(id);
                        conflict.blockedNets.insert(track.key);
                        int group=track.group;
                        if(group>=0)conflict.stops.push_back({id,group,0});
                    }
                    if(reopen(d,m,conflict)){
                        event["regroup"]=pending;
                        if(fb.fixedConflict())event["conflict_backtrack"]=true;
                    }
                }
            }
        }
        result.events.push_back(move(event));
        if(!cfg.feedback&&!leader)break;
    }
    settlePorts();
    close(version,scanned()?"neighborhood scanned":!cfg.feedback?"feedback off":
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
    auto& repairs=cache.areaRepairs;
    // Only consume an over-area parent when it gets a real visit. A round
    // spent sampling another branch cannot invalidate a possible shrink.
    size_t awaitingRepair=0;
    optional<FitWorkspace::Opening> opening;
    if(cache.restart&&(!cache.unfinished.empty()||!repairs.empty())&&cfg.passes>cfg.samples){
        if(!cache.unfinished.empty()){
            opening=cache.resumeOpening();
            parent=move(opening->seed);
        }
        else{
            ranges::stable_sort(repairs,{},[](const FitResult& r){return r.score.bodyArea;});
            parent=move(repairs.front());
            repairs.pop_front();
            awaitingRepair=repairs.size();
        }
        cfg.shareBeacons=parent->plan.partition.beaconRows;
    }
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
    if(!cache.remaps){
        cache.remaps=make_shared<RemapQueue>();
        cache.remaps->rng.seed(unsigned(cfg.seed)+unsigned(island)*0x9e3779b9u);
    }
    auto& transfer=*cache.remaps;
    transfer.offset=island+generation*cfg.islands;
    transfer.cover.reset();
    // Give a different partition its own opening, before any full route.
    // One complete window stays available for the unchanged first start.
    vector<retention::CycleRegion> options;
    if(cfg.feedback&&!parent&&!cache.restart&&cfg.passes>=2*cfg.samples&&!p.cycles.empty()){
        set<string> seeds;
        for(auto& [key,_]:p.primingFluids)seeds.insert(key);
        options=retention::regions(p.cycles,seeds);
    }
    if(!generation&&!parent&&cfg.feedback&&cfg.passes>=2*cfg.samples){
        optional<Remap> split,independent;
        {
            Timer placing(&cache.placement);
            mt19937 rng(startSeed(cfg,island,generation));
            Arrangement root;
            seedRows(root,p,cfg,island,rng);
            preferWholeRows(root,p,cfg);
            // Repack supply sites with the newly exposed row boundaries.
            // Local placement keeps its own turn, including on later splits.
            root.grid=GridPolicy::Cover;
            try{
                auto& rows=cache.rows(p,root.depth,root.opposed,root.gap,root.partition,true);
                int cells=0;
                for(auto& b:rows.banks)cells+=b.size.x*b.size.y;
                auto site=siteEnvelope(rows,cells,1,cfg.aspect?cfg.aspect:1.);
                split=transfer.footprint(rows,root,cfg.aspect,max(site.x,site.y));
                independent=divideSupply(rows,root,cfg.samples);
                // Without pickup meters a shared serial trunk may have
                // no legal controller. Try a second supply partition in
                // the same search window. Preserve the uniform alternative.
                if(p.competingItems&&(p.signalMode=="none"||p.hw.controlWire<=0||p.hw.arithmeticWire<=0)){
                    root.partition.supplyTails=true;
                    auto& variant=cache.rows(p,root.depth,root.opposed,root.gap,root.partition,true);
                    auto divided=divideSupply(variant,root,cfg.samples);
                    if(divided&&(!independent||divided->dedicated!=independent->dedicated||
                                 RemapQueue::key(divided->plan)!=RemapQueue::key(independent->plan))){
                        if(!independent||divided->dedicated.size()>independent->dedicated.size())
                            swap(divided,independent);
                        if(divided&&transfer.divided.emplace(RemapQueue::key(divided->plan),divided->dedicated).second)
                            transfer.pending.push_back(move(*divided));
                    }
                }
            }catch(const Blocked&){
                // The first ordinary trial owns this diagnostic and its edits.
            }
        }
        if(split){
            Settings part=cfg;
            part.passes=cfg.samples;
            refine(p,part,limit,island,generation,cache,nullptr,version,seen,result,0,&*split);
        }
        if(independent&&version+2*cfg.samples<=cfg.passes){
            transfer.divided.emplace(RemapQueue::key(independent->plan),independent->dedicated);
            auto part=cfg;
            // Share a second optional supply window with cycle placement,
            // never the last opening of either the baseline or supply plan.
            int keep=cfg.samples;
            if(!options.empty()&&cfg.passes-version>=3*cfg.samples)keep+=cfg.samples;
            part.passes=version+min(cfg.passes-version-keep,2*cfg.samples);
            refine(p,part,limit,island,generation,cache,nullptr,version,seen,result,0,&*independent);
        }
    }
    if(cfg.feedback&&cache.restart&&!parent&&cfg.passes>=2*cfg.samples){
        // Resume the oldest unresolved partition alongside a fresh start.
        // This uses the current batch's trials and cannot borrow a sample
        // from a different branch or generation.
        auto it=cache.boundaries.end();
        for(auto i=cache.boundaries.begin();i!=cache.boundaries.end();++i)if(!i->second.empty()){
            if(it==cache.boundaries.end()||i->second.lastVisit<it->second.lastVisit)it=i;
        }
        if(it!=cache.boundaries.end()){
            auto part=cfg;
            part.passes=max(cfg.samples,cfg.passes/(waiting+2));
            it->second.lastVisit=generation;
            refine(p,part,limit,island,generation,cache,nullptr,version,seen,result,0,
                   nullptr,false,false,nullptr,false,it->first);
        }
    }
    // A successful batch should not starve unfinished structures. Keep
    // room for the incumbent and its samples. Charge one distinct window
    // to this batch and return unused trials to the remaining branches.
    optional<SupplyDomain> carried;
    auto primary=cfg;
    optional<Remap> regional;
    if(!options.empty()&&cfg.passes-version>=2*cfg.samples){
        // One bounded sibling window. Never replace the ordinary opening
        // or make regional failure a bound on a different grouping.
        size_t firstOption=(island+generation*cfg.islands+unsigned(cfg.seed))%options.size();
        for(size_t j=0;j<options.size();++j){
            mt19937 rng(startSeed(cfg,island,generation));
            Arrangement root;
            seedRows(root,p,cfg,island,rng);
            auto& r=root.partition.region;
            r=options[(firstOption+j)%options.size()];
            for(int i:p.domain(r).rows){
                auto& m=p.production.steps[i];
                for(int part=1;part<r.parts;++part)root.partition.cuts.insert(m.first+part*(m.count/r.parts));
            }
            if(!j){
                regional=Remap{move(root),"circulation region",nullptr};
                primary.passes-=cfg.samples;
            }else if(transfer.queued.insert(RemapQueue::key(root)).second)
                transfer.pending.push_back({move(root),"circulation region",nullptr});
        }
    }
    if(cfg.feedback&&parent&&!cache.restart&&cfg.passes-version>=2*cfg.samples+1){
        carried=cache.takeTopology();
        if(carried)primary.passes-=cfg.samples;
    }
    refine(p,primary,limit,island,generation,cache,parent?&*parent:nullptr,version,seen,result,waiting,
           nullptr,false,false,&transfer,awaitingRepair>0,{},opening?&*opening:nullptr);
    if(regional){
        auto slice=cfg;
        slice.passes=min(cfg.passes,version+cfg.samples);
        refine(p,slice,limit,island,generation,cache,nullptr,version,seen,result,0,&*regional);
    }
    if(carried){
        auto slice=cfg;
        slice.passes=version+cfg.samples;
        slice.shareBeacons=carried->plan.partition.beaconRows;
        refine(p,slice,limit,island,generation,cache,nullptr,version,seen,result,0,
               nullptr,false,false,nullptr,false,{},nullptr,&*carried);
    }
    // New parents discovered in this round are at the back of the queue.
    while(awaitingRepair&&result.reviewed.empty()&&version+cfg.samples<cfg.passes){
        auto seed=move(repairs.front());
        repairs.pop_front();--awaitingRepair;
        if(seen.contains(seed.plan.decisions(seed.forks).dump()))continue;
        refine(p,cfg,limit,island,generation,cache,&seed,version,seen,result,waiting,
               nullptr,false,false,&transfer,awaitingRepair>0);
    }
    if(result.reviewed.empty())transfer.exposeContacts();
    if(!transfer.empty(p))++waiting;
    if(transfer.packing)++waiting;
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
    if(transfer.packing&&version+cfg.samples<=cfg.passes){
        auto proposal=move(*transfer.packing);
        transfer.packing.reset();
        visit(nullptr,&proposal,false,false);
    }
    if(!transfer.empty(p)){
        int end=version+max(cfg.samples,(cfg.passes-version)/waiting);
        end=min(end,cfg.passes);
        --waiting;
        while(!transfer.empty(p)&&version+cfg.samples<=end){
            auto next=transfer.take(p);
            Settings budget=cfg;
            int left=end-version;
            // The starts rotate their first decision. Share breadth across
            // them before shortening the local refinement of every sibling.
            // One topology can have many valid contexts. Count its first
            // visit once when dividing breadth. Its sibling contexts stay
            // queued for unused depth and for a failed first installation.
            int peers=int(ranges::count(transfer.pending,next.repeat,&Remap::repeat));
            int perStart=1+peers/cfg.islands;
            int branches=min(perStart,max(1,left/(cfg.samples+1)));
            budget.passes=version+left/branches;
            refine(p,budget,limit,island,generation,cache,nullptr,version,seen,result,0,&next,false,false,&transfer);
        }
    }
    if(change)visit(nullptr,&*change,false,false);
    if(explorer){
        bool tighter=explorer->score.area<parent->score.area&&explorer->score.bodyArea<=parent->score.bodyArea;
        visit(&*explorer,nullptr,!tighter,false);
    }
    if(other)visit(&*other,nullptr,scanOther,false);
    if(cover)visit(nullptr,transfer.cover?&*transfer.cover:nullptr,false,true);
    // A remap ends a sampling window, not the associated search. Resume
    // pending products in their own windows when other starts return work.
    if(cfg.feedback&&result.closed.empty()&&version+cfg.samples<=cfg.passes){
        for(auto& [key,q]:cache.boundaries){
            if(version+cfg.samples>cfg.passes)break;
            if(!q.empty())refine(p,cfg,limit,island,generation,cache,nullptr,version,seen,
                                 result,0,nullptr,false,false,nullptr,false,key);
        }
    }
    // Spare work may explore new contact configurations even on a
    // working parent. Preserve unvisited ranks across sampling windows.
    if(cfg.feedback&&version+cfg.samples<=cfg.passes&&!transfer.contacts.empty()){
        transfer.exposeContacts();
        if(!transfer.empty(p)){
            auto next=transfer.take(p);
            refine(p,cfg,limit,island,generation,cache,nullptr,version,seen,result,0,&next,false,false,&transfer);
        }
    }
    cache.restart=result.closed.empty();
    return result;
}

}
