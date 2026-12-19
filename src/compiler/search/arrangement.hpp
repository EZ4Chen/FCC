#pragma once
#include "placement/floorplan.hpp"
#include "search/schedule.hpp"
#include "emit/review.hpp"
#include "routing/supply_tree.hpp"
#include "routing/freshness.hpp"

namespace physical {

// Multiplicative distance treats tall and wide symmetrically. Width is
// always measured along the direction from the west inlets to the east.
double targetAspect(const string& name){
    if(name=="auto")return 0.;
    if(name=="tall")return .5;
    if(name=="portrait")return 2./3;
    if(name=="square")return 1.;
    if(name=="landscape")return 1.5;
    if(name=="wide")return 2.;
    throw invalid_argument("unknown site shape");
}
struct Settings {
    int seed,islands,rounds,samples,workers,passes;
    bool feedback;
    double aspect=0;
    bool shareBeacons=true;
    int budget=0;
    double deviation(const J& metrics,bool siteOnly=false)const{
        if(!aspect)return 1.;
        auto distance=[&](double w,double h){return max(w/(h*aspect),h*aspect/w);};
        auto& box=metrics.at("body_span");
        double factor=distance(box[0],box[1]);
        if(!siteOnly){
            auto& core=metrics.at("material_span");
            factor=max(factor,distance(core[0],core[1]));
        }
        return factor;
    }
    double shapeLoss(const J& metrics)const{
        // Fraction of the long dimension outside the preferred band.
        // An exact shape cannot compensate for unbounded extra land.
        return max(0.,1.-1.15/deviation(metrics));
    }
    int band(const J& metrics,bool siteOnly=false)const{
        double factor=deviation(metrics,siteOnly);
        int level=0;
        // Compare the original distance with (23/20)^n. Repeatedly dividing
        // the distance by 1.15 misclassifies exact edges such as 529:400.
        double num=23.,den=20.;
        while(factor>num/den){num*=23.;den*=20.;++level;}
        return level;
    }
    using Rank=array<int,3>;
    static constexpr Rank worst{INT_MAX,INT_MAX,INT_MAX};
    Rank preference(const J& metrics)const{
        return {metrics.value("input_ports",0),metrics.value("signal_links",0),
                metrics.value("age_seconds",0)};
    }
};
struct Solution {
    Score value;
    J metrics,placement;
    size_t identity=0;
};
// Budget feedback and delivery use the same admissible class and prices.
// Keep every closed candidate until the common area and cost ideals are known.
struct Finalists {
    Settings::Rank preference=Settings::worst;
    vector<size_t> ids;
    vector<fcc::economy::Candidate> options;
    void add(const Settings& cfg,const Solution& s,size_t id){
        auto rank=cfg.preference(s.metrics);
        if(rank>preference)return;
        if(rank<preference){preference=rank;ids.clear();options.clear();}
        ids.push_back(id);
        auto& v=s.value;
        options.push_back({v.bodyArea,v.effort,v.area,v.beacons,s.metrics.value("machine_count",0),cfg.shapeLoss(s.metrics)});
    }
};
struct Batch {
    vector<Solution> closed;
    J events=J::array();
    vector<size_t> reviewed;
    int branches=0;
};
struct Trial {
    FactoryState s;
    Wires wires;
    GridReport grid;
    Routing routed;
    Score value{};
    double shapeLoss=0;
    EquipmentChange sizing;
    ForkReport forks;
    optional<Point> powerEntry;
    optional<int> routeLeg;
};

// An inlet strip often retains a single pole in its outer corner. Slide
// that pole inwards only if all loads and copper links it serves remain
// reachable. Replay installs the recorded coordinate and audits it anew.
void compactEntry(const Problem& p,Trial& t,const J* placement=nullptr){
    auto& s=t.s;
    if(placement&&!placement->contains("power_entry"))return;
    auto it=ranges::find(s.assets,s.anchor,&Asset::p);
    require(it!=s.assets.end()&&p.hw.pole(it->name),"missing electrical anchor");
    int root=int(it-s.assets.begin()),uid=int(s.machines.size())+root+1;
    auto& pole=*p.hw.pole(it->name);
    auto n=pole.size;
    auto assign=[&](Point q){
        require(q.x>=0&&q.y>=0&&q.x<=s.width-n&&q.y<=min(3,s.height-n),"invalid power entry");
        t.powerEntry=q;
        s.anchor=it->p=q;
        t.value=score(p,s);
    };
    if(placement){
        auto& q=placement->at("power_entry");
        require(q.is_array()&&q.size()==2&&q.at(0).is_number_integer()&&q.at(1).is_number_integer(),"invalid power entry");
        assign({q.at(0),q.at(1)});
        return;
    }
    if(ranges::any_of(s.signals,[&](auto& e){return e[0]==uid||e[1]==uid;}))return;
    if(ranges::any_of(s.meterWires,[&](auto& e){return e[0]==root||e[2]==root;}))return;
    auto inside=Footprint(p,s,root).body;
    if(inside.area()>=t.value.bodyArea)return;
    Board b(p,s);b.machines(p,s);b.protectGaps(p,s);
    vector<pair<Point,Point>> loads;
    auto preserve=[&](Point q,Point extent){
        if(covers(q,s.anchor,pole,extent))loads.emplace_back(q,extent);
    };
    for(int i=0;i<int(s.machines.size());i++)if(p.module(i).electric)
        preserve(s.machines[i].origin,p.module(i).extent(s.machines[i].turn));
    vector<int> neighbours;
    for(auto [a,z]:t.wires)if(a==root)neighbours.push_back(z);
    for(auto& a:s.assets)if(&a!=&*it){
        int size=p.hw.side(a.name);
        for(int y=0;y<size;++y)for(int x=0;x<size;++x)b.claim(a.p+Point{x,y});
        if(a.branchSide)b.claim(a.other());
        if(p.hw.twoTiles(a.name)){
            auto end=secondCell(a.p,a.dir);b.claim(end);
            preserve(a.p,{1,1});preserve(end,{1,1});
        }
        if(p.hw.poweredPort(a.name)||a.name=="lightning-rod")preserve(a.p,{size,size});
    }
    // Leave one free tile on either side of an external top loader.
    vector<bool> clear(s.width,true);
    for(auto& c:s.circuits){
        auto avoid=[&](Point q){
            if(q.y==0)for(int i=max(0,q.x-1);i<=min(s.width-1,q.x+1);++i)clear[i]=false;
        };
        if((c.input&&c.inward==2)||(c.output&&c.inward==0))avoid(c.boundary);
        if(c.through&&c.inward==0)avoid(s.outlet(c));
    }
    auto best=tuple{t.value.bodyArea,0LL,0,s.anchor};
    for(int y=0;y<=min(3,s.height-n);++y)for(int x=0;x<=s.width-n;++x){
        if(!clear[x]||y+.5*n+2.5>pole.wire+eps)continue;
        Point q{x,y};
        auto next=inside;next.include(q,n);
        if(next.area()>=t.value.bodyArea||next.area()>get<0>(best))continue;
        bool ok=true;
        for(int j=0;j<n;++j)for(int i=0;i<n;++i)if(b.wall[b.index(q+Point{i,j})])ok=false;
        if(!ok)continue;
        long long span=0;
        for(int id:neighbours){
            auto& a=s.assets[id];
            auto& peer=*p.hw.pole(a.name);
            auto d=separation2(center2(q,pole),center2(a.p,peer));
            if(!copperLength(d,pole,peer)){ok=false;break;}
            span+=d;
        }
        if(!ok||!ranges::all_of(loads,[&](auto v){return covers(v.first,q,pole,v.second);}))continue;
        best=min(best,tuple{next.area(),span,distance(s.anchor,q),q});
    }
    if(get<0>(best)<t.value.bodyArea)assign(get<3>(best));
}

// Diagnostic only. The installed layout excludes seed, route effort, search
// history and version. Identical reviews still count towards the sample quota.
size_t layoutIdentity(const Problem& p,const Trial& t){
    return hash<J>{}(materialize(p,t.s,t.wires));
}
J check(const Problem& p,const Trial& t,SearchWork* work=nullptr,TransportDemand* demand=nullptr){
    Timer elapsed(work?&work->review:nullptr);
    auto audit=review(p,t.s,t.wires,demand);
    require(audit.score==t.value&&audit.balance.version==t.s.version,"stale audit");
    const auto& g=audit.footprint;
    int poles=0,powerCost=0;
    map<string,int> installed;
    for(auto& a:t.s.assets)if(auto pole=p.hw.pole(a.name)){
        ++poles;powerCost+=pole->weight;++installed[pole->name];
    }
    J result={{"occupied",g.occupied.size()},{"material_span",g.material.size()},
            {"body_span",g.body.size()},{"body_origin",g.body.lo},{"body_area",t.value.bodyArea},
            {"variable_us",t.value.effort.us},{"unpriced_key",t.value.effort.unknown},
            {"area",t.value.area},{"bill",t.value.bill},{"width",t.s.width},{"height",t.s.height},
            {"power",{{"poles",poles},{"relays",t.grid.relays},{"removed",t.grid.removed},{"bill",powerCost}}},
            {"residual",audit.balance.residual},{"utilization",audit.balance.peak},
            {"shipments",audit.balance.shipments.size()},{"verified",true}};
    result["power"]["installed"]=installed;
    if(t.value.beacons)result["tower_count"]=t.value.beacons;
    if(p.optimizeBeacons)result["machine_count"]=p.owner.size();
    if(!t.s.powerPrototype.empty())result["power"]["prototype"]=t.s.powerPrototype;
    if(t.forks.probes){
        const auto& q=t.forks;
        result["branching"]={{"probes",q.probes},{"legal",q.legal},{"serial_bill",q.serial},
            {"saving",q.serial-t.value.bill},{"splitters",q.sites.size()},{"retained",q.retained}};
    }
    if(t.routed.exchange.probes){
        const auto& q=t.routed.exchange;
        result["exchange"]={{"probes",q.probes},{"quoted",q.quoted},{"blocked",q.blocked},
                             {"accepted",q.accepted},{"rescued",q.rescued},
                             {"rejected_cheaper",q.rejectedCheaper},
                             {"concessions",q.concessions},{"saving",q.saving}};
        if(q.before>=0)result["exchange"]["before"]=q.before;
        if(q.after>=0)result["exchange"]["after"]=q.after;
    }
    if(p.centralized)result["input_ports"]=ranges::count_if(t.s.circuits,[](auto& c){return c.input>0;});
    if(!t.s.freshness.empty()){
        double age=0;
        for(auto& row:t.s.freshness)age=max(age,row.at("travel_seconds").get<double>()+row.at("waiting_seconds").get<double>());
        result["age_seconds"]=int(ceil(min(age,double(INT_MAX))));
    }
    if(p.signalMode=="minimal"){
        // Count the actual links, including relays, isolated control
        // networks and one-time startup controls. Copper is independent.
        auto layout=materialize(p,t.s,t.wires);
        int n=0;
        for(auto key:{"quota_wires","reserve_wires","startup_wires","feed_wires"})
            if(layout.contains(key))n+=int(layout.at(key).size());
        result["signal_links"]=n;
    }
    return result;
}

// All variants of a local rewrite belong to one trial. They can compete
// at delivery only once the parent branch has its own independent samples.
struct LocalFrontier {
    const Settings& cfg;
    int limit;
    Settings::Rank best=Settings::worst;
    vector<Trial> points;
    bool accept(Trial& t,const J& metrics,bool reference=false){
        t.shapeLoss=cfg.shapeLoss(metrics);
        auto rank=cfg.preference(metrics);
        if(t.value.bodyArea>limit||rank>best)return false;
        if(rank<best){points.clear();best=rank;}
        return fcc::economy::admit(points,t,[](const Trial& v){
            return tie(v.value.bodyArea,v.value.effort);
        },reference,[](const Trial& v){return v.shapeLoss;});
    }
    void offer(Trial&& t,const J& metrics){
        if(accept(t,metrics))points.push_back(move(t));
    }
    Trial take(){
        auto it=ranges::min_element(points,{},&Trial::value);
        auto v=move(*it);
        points.erase(it);
        return v;
    }
    void resolve(const Problem& p,Trial& primary){
        if(points.empty())return;
        // Keep the search trajectory on its original point whenever
        // possible. A dominated or over-limit incumbent cannot hide a
        // valid installation on the very same floorplan.
        if(accept(primary,check(p,primary),true))return;
        primary=take();
    }
    void collect(const Problem& p,const J& base,const J& origin,vector<Solution>& output)const{
        for(auto& t:points){
            auto metrics=check(p,t);
            metrics.update(origin);
            metrics["local_variant"]=t.routeLeg?"route":"splitter";
            auto plan=base;
            if(t.routeLeg)plan["route_leg"]=*t.routeLeg;
            if(!t.forks.sites.empty())plan["forks"]=t.forks.sites;
            if(t.powerEntry)plan["power_entry"]=*t.powerEntry;
            output.push_back({t.value,move(metrics),move(plan)});
        }
    }
};

// Explicit site, physical row selection and directed stop order. Neither the
// search history nor the seed is needed to reconstruct a placed and routed plan.
struct Arrangement {
    int depth=0,variant=0,effort=0,gap=2;
    bool opposed=true,exchange=false,alignInlet=false,batchInputs=false,pruneGrid=false;
    GridPolicy grid=GridPolicy::Local;
    Partition partition;
    set<string> expedited;
    Floorplan floor;
    vector<vector<int>> chains;
    optional<ForkSite> supplyFork;
    optional<int> routeLeg;

    J decisions(const vector<ForkSite>& forks={})const{
        J poses=J::array();
        for(auto& v:floor.poses)poses.push_back({v.pos.x,v.pos.y,v.turn,v.reverse});
        J row={{"depth",depth},{"variant",variant},{"effort",effort},{"chains",chains},
                {"gap",gap},{"opposed",opposed},
                {"width",floor.width},{"height",floor.height},{"poses",move(poses)}};
        if(grid!=GridPolicy::Local)row["grid"]=grid==GridPolicy::Cover?"cover":"reserve";
        if(exchange)row["exchange"]=true;
        if(routeLeg)row["route_leg"]=*routeLeg;
        if(batchInputs)row["batch_inputs"]=true;
        if(!expedited.empty())row["expedited"]=expedited;
        if(pruneGrid)row["prune_grid"]=true;
        if(alignInlet)row["align_inlet"]=true;
        if(!partition.powerPrototype.empty())row["power_prototype"]=partition.powerPrototype;
        if(partition.balanced)row["balanced"]=true;
        if(partition.beaconRows)row["beacon_rows"]=true;
        if(partition.fluidRows)row["fluid_rows"]=true;
        if(partition.headerInlet)row["header_inlet"]=true;
        if(!partition.transfers.empty())row["transfers"]=partition.transfers;
        if(!partition.faces.empty())row["faces"]=partition.faces;
        if(!partition.sockets.empty())row["sockets"]=partition.sockets;
        if(!partition.avoid.empty())row["avoid_beacons"]=partition.avoid;
        if(partition.tailQuota)row["tail_quota"]=true;
        if(partition.directSink>=0)row["direct_focus"]={partition.directSink,partition.directKey};
        if(!partition.feedOrder.empty())row["inlet_order"]={partition.feedKey,partition.feedOrder};
        if(supplyFork)row["supply_fork"]=*supplyFork;
        if(!forks.empty())row["forks"]=forks;
        if(!partition.cuts.empty())row["cuts"]=partition.cuts;
        if(!partition.released.empty())row["released"]=partition.released;
        if(!partition.gathered.empty())row["gathered"]=partition.gathered;
        if(!partition.spaced.empty())row["spaced"]=partition.spaced;
        return row;
    }

    FactoryState bind(const Mapping& map) const{
        FactoryState s;
        s.powerPrototype=partition.powerPrototype;
        s.width=floor.width;
        s.height=floor.height;
        s.machines.resize(map.p.owner.size());
        require(map.banks.size()==floor.poses.size(),"incorrect row count");
        vector<pair<int,int>> offsets;
        if(!map.streams.empty())offsets.reserve(map.banks.size());
        for(int i=0;i<int(floor.poses.size());++i){
            auto& b=map.banks[i];auto& pose=floor.poses[i];
            require(pose.turn>=0&&pose.turn<4&&pose.pos.x>=0&&pose.pos.y>=0,"bad row orientation");
            auto box=b.box(pose.turn);
            require(pose.pos.x<=s.width-box.x&&pose.pos.y<=s.height-box.y,"row outside site");
            if(!map.streams.empty())offsets.emplace_back(int(s.assets.size()),int(s.tracks.size()));
            b.bind(map.p,s,i,pose);
        }
        for(auto link:map.streams){
            link.from+=offsets[link.src].first;
            link.to+=offsets[link.dst].first;
            link.src=offsets[link.src].second;
            link.dst=offsets[link.dst].second;
            // A filtered splitter treats both inputs equally. Match the
            // two approaches to the actual floor, after all rotations.
            if(link.second){
                auto& left=s.collection.links.back();
                require(!left.second&&left.to==link.to,"unpaired mixed inputs");
                auto a=link.start(s.assets[link.from]),b=left.start(s.assets[left.from]);
                auto x=link.end(s.assets[link.to]),y=left.end(s.assets[left.to]);
                if(distance(a,y)+distance(b,x)<distance(a,x)+distance(b,y))swap(left.second,link.second);
            }
            s.collection.links.push_back(link);
        }
        bindBeacons(map.p,s);
        allocate(map.p,s,variant);
        return s;
    }

    // Keep boundary allocation and the per-circuit sequence as independent
    // choices. Reversing a row must not move its demand to a different inlet.
    void plan(const Mapping& map,mt19937& rng,int noise){
        supplyFork.reset();
        routeLeg.reset();
        for(auto& v:floor.poses)v.reverse.clear();
        auto s=bind(map);
        schedule(map.p,s,rng,noise);
        chains.clear();
        for(auto& c:s.circuits)chains.push_back(c.tracks);
        int id=0;
        for(int i=0;i<int(map.banks.size());i++){
            auto& pose=floor.poses[i];
            int j=0;
            for(auto& ref:map.banks[i].tracks){
                int d=s.tracks[id++].dir;
                if(d>=0&&d!=(ref.dir+pose.turn)%4)pose.reverse.insert(j);
                ++j;
            }
        }
    }

    void prepare(const Mapping& map,Trial& trial,int version)const{
        auto& s=trial.s;
        // Allocation uses the canonical geometry, as it did at planning time.
        s=bind(map);
        s.version=version;
        int id=0;
        for(int i=0;i<int(map.banks.size());++i){
            auto& pose=floor.poses[i];
            int count=int(map.banks[i].tracks.size());
            require(pose.reverse.empty()||(*pose.reverse.begin()>=0&&*pose.reverse.rbegin()<count),"invalid reversed track");
            int j=0;
            for(auto& ref:map.banks[i].tracks){
                auto& t=s.tracks[id++];
                if(pose.reverse.contains(j)){
                    require(ref.dir>=0&&ref.mate<0&&!ref.ordered&&!ref.sortedStart(),"cannot reverse fixed terminal");
                    ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
                }
                ++j;
            }
        }
        if(chains.size()!=s.circuits.size())throw Blocked("wrong circuit count");
        for(int i=0;i<int(chains.size());i++){
            auto& c=s.circuits[i];
            if(!ranges::is_permutation(chains[i],c.tracks))throw Blocked("invalid track assignment");
            c.tracks=chains[i];
        }
        // The supply order is final here, before collisions, pathfinding
        // and power. Only the head of a productive return segment is primed.
        if(auto heads=chargeHeads(map.p,s);!heads.empty()){
            for(int i=0;i<int(map.banks.size());++i){
                auto& b=map.banks[i];
                for(auto& site:b.charges)if(heads.erase({site.machine,site.key})){
                    int first=int(s.assets.size());
                    for(auto& a:site.equipment)s.assets.push_back(b.placed(map.p,a,floor.poses[i]));
                    s.charges.push_back({site.machine,first,first+1,first+2,site.count,site.key});
                }
            }
            require(heads.empty(),"missing startup site");
        }
        assignPorts(map.p,s,expedited);
        s.shipments=solve_static({map.p,s}).shipments;
    }

    void finish(const Problem& p,Trial& trial,SearchWork* work=nullptr)const{
        auto& s=trial.s;
        s.fluidPaced=FluidGraph::competing(p,s);
        Timer sizing(work?&work->equipment:nullptr);
        int original=installedBill(p,s);
        trial.sizing=sizeEquipment(p,s,batchInputs,expedited);
        evaluateFreshness(p,s);
        require(original-installedBill(p,s)==trial.sizing.saving,"equipment bill mismatch");
        // Access clearances are needed while routing. A terminal's empty
        // continuation is available for poles once all belt paths are fixed.
        sizing.stop();
        Timer wiring(work?&work->power:nullptr);
        Board occupied(p,s);
        occupied.machines(p,s);
        occupied.protectGaps(p,s);
        for(int i=0;i<int(s.assets.size());i++){
            auto& a=s.assets[i];
            int size=p.hw.side(a.name);
            for(int y=0;y<size;++y)for(int x=0;x<size;++x)occupied.claim(a.p+Point{x,y},i);
            if(p.hw.twoTiles(a.name))occupied.claim(secondCell(a.p,a.dir),i);
            if(a.branchSide)occupied.claim(a.other(),i);
        }
        routeCleanup(p,s,occupied,grid==GridPolicy::Reserve);
        if(ranges::any_of(p.retention,[](auto& q){return !q.second.grower.empty();})){
            Board sites=occupied;
            auto powered=controlSpace(p,s,sites);
            placeGrowth(p,s,sites,powered);
            for(auto& [_,slots]:s.growth)for(int id:slots){
                auto& a=s.assets[id];
                occupied.claim(a.p,id);occupied.claim(secondCell(a.p,a.dir),id);
            }
        }
        // The cover proposal allocates the control footprints and their
        // signal endpoints in the same solve as the production loads.
        bool joint=grid==GridPolicy::Cover&&(!p.feeds.empty()||p.quota||!p.reserves.empty()||!s.fluidPaced.empty());
        if(joint){
            Board sites=occupied;
            int side=p.hw.supply(s.powerPrototype).front().size;
            for(int y=0;y<side;++y)for(int x=0;x<side;++x)
                sites.wall.at(sites.index(s.anchor+Point{x,y}))=1;
            auto first=s.assets.size();
            placeClocks(p,s,sites,true);
            placeFeedMeters(p,s,sites,true);
            for(size_t i=first;i<s.assets.size();++i){
                auto& a=s.assets[i];
                occupied.claim(a.p,int(i));
                if(p.hw.twoTiles(a.name))occupied.claim(secondCell(a.p,a.dir),int(i));
            }
            trial.wires=power(p,s,occupied,trial.grid,grid,pruneGrid,meterRelays(p,s));
        }else{
            if(grid!=GridPolicy::Reserve)trial.wires=power(p,s,occupied,trial.grid,grid,pruneGrid);
            placeClocks(p,s,occupied,false);
            placeFeedMeters(p,s,occupied,false);
        }
        connectReserves(p,s);
        s.meterWires=feedWires(p,s);
        heating::route(p,s,occupied);
        trial.value=score(p,s);
    }
    // Try a bounded set of prioritized leaves on the unchanged physical
    // design. A rejected proposal never mutates the baseline. Replay uses
    // only the recorded sites and does not repeat the candidate search.
    void branch(const Problem& p,Trial raw,Trial& selected,LocalFrontier* local,LocalFrontier* alternative)const{
        auto fixed=move(selected.forks.sites);
        ForkReport report;
        report.serial=selected.value.bill;
        const bool replay=!fixed.empty();
        require(replay||local,"splitter search needs a local frontier");
        require(fixed.size()<=raw.s.tracks.size(),"too many splitter decisions");
        if(local)compactEntry(p,selected);
        auto serial=check(p,selected);
        double shape=local?local->cfg.shapeLoss(serial):0;
        auto keep=[&](LocalFrontier& choices,Trial& t,const J& metrics,const vector<ForkSite>& sites,int retained){
            t.forks=report;t.forks.retained=retained;
            t.forks.sites.insert(t.forks.sites.end(),sites.begin(),sites.end());
            choices.offer(move(t),metrics);
        };
        auto improves=[&](const Trial& t,const J& metrics){
            if(t.value.bodyArea>local->limit)return false;
            auto next=local->cfg.shapeLoss(metrics);
            return next<=shape&&(fcc::economy::dominates(t.value.bodyArea,t.value.effort,
                    selected.value.bodyArea,selected.value.effort)||
                    (next<shape&&t.value.bodyArea==selected.value.bodyArea&&t.value.effort==selected.value.effort));
        };
        // Keep part of the same 32-attempt budget for a joint move. An
        // isolated takeoff may have no saving until its neighbor moves.
        bool multi=ranges::any_of(raw.s.circuits,[](auto& c){return c.through&&c.tracks.size()>1;});
        int singles=multi?24:32;
        while(replay?report.sites.size()<fixed.size():report.probes<singles){
            optional<Trial> next;
            ForkSite best{};
            auto cuts=supplyCuts(p,raw.s);
            const ForkSite* request=replay?&fixed[report.sites.size()]:nullptr;
            if(request&&request->together>1)break;
            int tested=0;
            for(auto& cut:cuts){
                if(request&&request->track!=cut.track)continue;
                if(!request&&(cut.potential<=0||tested++==4))break;
                for(auto& leg:obstructing(raw.s,raw.routed,cut))for(bool reverse:{false,true}){
                    if(request&&(request->reverse!=reverse||request->release!=leg.job))continue;
                    if(!request&&report.probes>=singles)continue;
                    try{
                        BranchWindow window(p,raw.s,cut,leg,reverse);
                        auto trySite=[&](const ForkSite& site){
                            ++report.probes;
                            Trial routed=raw;
                            window.apply(site,routed.s,routed.routed);
                            Trial evaluated=routed;
                            finish(p,evaluated);
                            if(local)compactEntry(p,evaluated);
                            auto metrics=check(p,evaluated);
                            ++report.legal;
                            int retained=int(count(window.removed.begin(),window.removed.end(),false));
                            if(!replay&&!improves(evaluated,metrics)){
                                keep(*local,evaluated,metrics,{site},retained);
                                return;
                            }
                            if(local)shape=local->cfg.shapeLoss(metrics);
                            best=site;
                            report.retained=retained;
                            next=move(routed);
                            selected=move(evaluated);
                        };
                        if(request)trySite(*request);
                        else for(auto& [_,site]:window.proposals()){
                            if(report.probes>=singles)break;
                            try{trySite(site);}catch(const Blocked&){}
                        }
                    }catch(const Blocked&){if(request)throw;}
                }
                if(next||(!replay&&report.probes>=singles))break;
            }
            if(!next){
                if(request)throw Blocked("unavailable splitter decision");
                break;
            }
            report.sites.push_back(best);
            raw=move(*next);
        }
        if((replay&&report.sites.size()<fixed.size())||
           (!replay&&report.probes<32&&ranges::any_of(raw.s.circuits,[](auto& c){
               return c.through&&c.tracks.size()>=c.branches.size()+2;
           }))){
            optional<Trial> joint;
            vector<ForkSite> chosen;
            int retained=0;
            for(auto& run:throughRuns(p,raw.s)){
                if(replay&&fixed[report.sites.size()].track!=run.tracks.front())continue;
                try{
                    TrunkWindow window(p,raw.s,run);
                    auto attempt=[&](vector<ForkSite> sites){
                        ++report.probes;
                        Trial candidate=raw;
                        window.apply(sites,candidate.s,candidate.routed);
                        // Only paired rows own an optional output column.
                        // Free placements must keep their recorded outline.
                        if((alternative&&!replay)||sites.front().closeEdge){
                            bool closed=closeTurnColumn(p,candidate.s,candidate.routed);
                            if(replay&&!closed)throw Blocked("invalid closed edge");
                            sites.front().closeEdge=closed;
                        }
                        finish(p,candidate);
                        if(local)compactEntry(p,candidate);
                        auto metrics=check(p,candidate);
                        ++report.legal;
                        int untouched=int(count(window.removed.begin(),window.removed.end(),false));
                        if(!replay&&(alternative||!improves(candidate,metrics))){
                            keep(alternative?*alternative:*local,candidate,metrics,sites,untouched);
                            return;
                        }
                        if(!joint||candidate.value<joint->value){
                            if(joint)keep(*local,*joint,check(p,*joint),chosen,retained);
                            chosen=move(sites);
                            retained=untouched;
                            joint=move(candidate);
                        }else keep(*local,candidate,metrics,sites,untouched);
                    };
                    if(replay)attempt({fixed.begin()+report.sites.size(),fixed.end()});
                    else for(auto& [_,sites]:window.proposals()){
                        if(report.probes>=32)break;
                        try{attempt(move(sites));}catch(const Blocked&){}
                    }
                }catch(const Blocked&){if(replay)throw;}
                if(replay||report.probes>=32)break;
            }
            if(replay&&!joint)throw Blocked("missing trunk decision");
            if(joint){
                joint->forks=report;joint->forks.retained=retained;
                auto& sites=joint->forks.sites;
                sites.insert(sites.end(),chosen.begin(),chosen.end());
                selected=move(*joint);return;
            }
        }
        selected.forks=move(report);
    }

    void realize(const Problem& p,Trial& trial,RouteFeedback& feedback,SearchWork* work=nullptr,
                 bool explore=false,LocalFrontier* local=nullptr,LocalFrontier* alternative=nullptr)const{
        auto& s=trial.s;
        if(alignInlet){
            auto first=ranges::min_element(s.circuits,{},[](auto& c){return c.input?laneAt(c.boundary,c.inward):INT_MAX;});
            require(first!=s.circuits.end()&&first->input,"missing inlet");
            first->boundary=s.edge(first->inward,1);
        }
        Board b(p,s);
        if(supplyFork){
            const auto& v=*supplyFork;
            auto cut=reserveLeaf(p,s,b,v.track,feedback.exits);
            const auto& t=s.tracks.at(v.track);
            if(!ForkGeometry{p,s,b,cut,t.start(),t.heading()}.fits(v))throw Blocked("splitter footprint",t.group,t.key);
            for(auto q:{v.trunk,v.leaf(),v.input(),v.onward(),v.takeoff()})b.wall[b.index(q)]=1;
        }else b.reserve(p,s,&feedback.exits);
        // Give heat and material routes both construction orders. A dry
        // logistics ring can otherwise isolate an interior machine.
        if(p.heat&&p.heat->heating>0&&grid!=GridPolicy::Cover)
            heating::route(p,s,b,true);
        if(grid==GridPolicy::Reserve){
            Timer wiring(work?&work->power:nullptr);
            trial.wires=power(p,s,b,trial.grid,grid,pruneGrid);
        }
        PriceInstallation price;
        optional<Trial> exact;
        if(routeLeg)require(exchange&&trial.forks.sites.empty(),"invalid route decision");
        if(exchange)price=[&](FactoryState&& staged,Routing&& routes,int leg){
            ChannelQuote quote;
            Trial proposal;
            proposal.s=move(staged);
            proposal.wires=trial.wires;
            proposal.grid=trial.grid;
            try{
                // The enclosing channel timer already includes this work.
                auto before=proposal.s.assets.size();
                finish(p,proposal);
                proposal.routed=move(routes);
                proposal.routeLeg=leg;
                auto audit=review(p,proposal.s,proposal.wires);
                for(size_t i=before;i<proposal.s.assets.size();++i){
                    auto& a=proposal.s.assets[i];
                    int side=p.hw.side(a.name);
                    for(int y=0;y<side;++y)for(int x=0;x<side;++x)
                        quote.sites.push_back(b.index(a.p+Point{x,y}));
                    if(p.hw.twoTiles(a.name))quote.sites.push_back(b.index(secondCell(a.p,a.dir)));
                }
                quote.bill=audit.score.bill;
                quote.bodyArea=audit.score.bodyArea;
                quote.work=audit.score.effort.us;
                quote.unknown=audit.score.effort.unknown;
                for(auto& path:proposal.routed.legs){
                    int charge=0;
                    for(int id=path.begin;id<path.end;++id)
                        charge+=p.hw.prices.at(proposal.s.assets.at(id).name);
                    quote.legs.push_back(charge);
                }
                if(routeLeg==leg)exact=move(proposal);
                else if(local&&!routeLeg&&trial.forks.sites.empty()){
                    compactEntry(p,proposal);
                    auto metrics=check(p,proposal);
                    local->offer(move(proposal),metrics);
                }
            }catch(const Blocked&){return ChannelQuote{};}
            return quote;
        };
        trial.routed=route(p,s,b,variant,feedback,52,effort,work,price,supplyFork?&*supplyFork:nullptr);
        if(routeLeg){
            if(!exact)throw Blocked("unavailable route decision");
            trial=move(*exact);
            return;
        }
        optional<Trial> raw;
        if(!trial.forks.sites.empty()||(!supplyFork&&explore&&!p.hw.splitters.empty()&&
           ranges::any_of(s.circuits,[](auto& c){return c.input&&!c.fluid&&(c.through||c.tracks.size()>1);})))
            raw=trial;
        finish(p,trial,work);
        const auto& q=trial.routed.exchange;
        require(q.after<0||q.after==trial.value.bill,"quoted route bill mismatch");
        if(raw){
            Timer branchTime(work?&work->detail:nullptr);
            branch(p,move(*raw),trial,local,alternative);
        }
    }
};

J replayFit(const Problem& p,const J& placement){
    Arrangement d;
    d.depth=placement.at("depth");d.variant=placement.at("variant");d.effort=placement.at("effort");
    d.gap=placement.at("gap");d.opposed=placement.at("opposed");
    if(placement.contains("grid"))
        d.grid=placement.at("grid")=="cover"?GridPolicy::Cover:GridPolicy::Reserve;
    d.exchange=placement.value("exchange",false);
    if(placement.contains("route_leg")){
        require(placement.at("route_leg").is_number_integer(),"invalid route leg");
        d.routeLeg=placement.at("route_leg").get<int>();
    }
    d.batchInputs=placement.value("batch_inputs",false);
    d.expedited=placement.value("expedited",set<string>{});
    for(auto& key:d.expedited)require(p.perish.contains(key)||(p.stochastic&&p.boundary.contains(key)&&
        ranges::any_of(p.modules,[&](auto& mod){return ranges::any_of(mod.pins,[&](auto& pin){
            return !pin.fluid&&pin.key==key;
        });})),"invalid timed material");
    d.pruneGrid=placement.value("prune_grid",false);
    d.alignInlet=placement.value("align_inlet",false);
    d.chains=placement.at("chains").get<vector<vector<int>>>();
    if(placement.contains("supply_fork")){
        auto v=placement.at("supply_fork").get<ForkSite>();
        require(!v.reverse&&v.release<0&&v.together==1&&!placement.contains("forks"),"invalid initial fork");
        d.supplyFork=v;
    }
    d.partition.balanced=placement.value("balanced",false);
    d.partition.beaconRows=placement.value("beacon_rows",false);
    d.partition.fluidRows=placement.value("fluid_rows",false);
    d.partition.headerInlet=placement.value("header_inlet",false);
    d.partition.transfers=placement.value("transfers",map<int,string>{});
    d.partition.faces=placement.value("faces",map<int,string>{});
    d.partition.sockets=placement.value("sockets",map<int,vector<int>>{});
    d.partition.avoid=placement.value("avoid_beacons",BeaconExclusions{});
    for(auto& [id,sites]:d.partition.avoid){
        require(id>=0&&id<int(p.owner.size())&&p.module(id).beacon>=0&&!sites.empty(),"invalid beacon receiver");
        auto& m=p.module(id);
        auto& tower=p.beacons[m.beacon];
        for(auto [x,y]:sites)
            require(x> -tower.side-tower.radius&&y> -tower.side-tower.radius&&
                    x<m.size+tower.radius&&y<m.size+tower.radius,"invalid excluded beacon position");
    }
    for(auto& [id,mode]:d.partition.transfers)
        require(id>=0&&id<int(p.owner.size())&&!mode.empty(),"invalid transfer selection");
    require(!d.partition.headerInlet||d.partition.fluidRows,"header inlet requires a fluid row");
    d.partition.tailQuota=placement.value("tail_quota",false);
    if(placement.contains("direct_focus")){
        auto& v=placement.at("direct_focus");
        d.partition.directSink=v.at(0);d.partition.directKey=v.at(1);
        require(v.at(0).is_number_integer()&&d.partition.directSink>=0&&
                d.partition.directSink<int(p.owner.size())&&!d.partition.directKey.empty(),"invalid direct receiver");
    }
    if(placement.contains("inlet_order")){
        auto& v=placement.at("inlet_order");
        d.partition.feedKey=v.at(0);
        require(v.at(1).is_array()&&v.at(1).size()<=p.owner.size()&&
                ranges::all_of(v.at(1),[](const J& i){return i.is_number_integer();}),"invalid inlet order");
        d.partition.feedOrder=v.at(1).get<vector<int>>();
    }
    d.partition.cuts=placement.value("cuts",set<int>{});
    d.partition.released=placement.value("released",set<int>{});
    d.partition.gathered=placement.value("gathered",set<int>{});
    require(d.partition.gathered.empty()||p.hw.adjustable,"adjustable arm layout unavailable");
    d.partition.spaced=placement.value("spaced",set<int>{});
    d.partition.powerPrototype=placement.value("power_prototype",string{});
    for(auto& selection:{d.partition.cuts,d.partition.released,d.partition.spaced,d.partition.gathered})
        for(int id:selection)require(id>=0&&id<int(p.owner.size()),"invalid machine partition");
    auto& f=d.floor;
    f.width=placement.at("width");f.height=placement.at("height");
    require(d.depth>=1&&d.depth<=p.limit&&d.variant>=0&&d.variant<=1&&d.effort>=1&&d.effort<=12&&
            d.gap>=int(!p.inventory)&&d.gap<=2&&
            f.width>=3&&f.height>=3&&1LL*f.width*f.height<=300000,"invalid bounded site");
    for(auto& v:placement.at("poses"))
        f.poses.push_back({{v.at(0),v.at(1)},v.at(2),v.at(3).get<set<int>>()});
    Trial t;
    if(placement.contains("forks"))t.forks.sites=placement.at("forks").get<vector<ForkSite>>();
    auto exact=d.decisions(t.forks.sites);
    if(placement.contains("power_entry"))exact["power_entry"]=placement.at("power_entry");
    require(exact==placement,"unknown physical decisions");
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    require(m.transfers==d.partition.transfers,"inconsistent transfer decisions");
    require(m.faces==d.partition.faces,"inconsistent machine face decisions");
    RouteFeedback feedback;
    d.prepare(m,t,0);d.realize(m.p,t,feedback);compactEntry(m.p,t,&placement);
    return {{"metrics",check(m.p,t)},{"layout",materialize(m.p,t.s,t.wires)}};
}

}
