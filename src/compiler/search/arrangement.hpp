#pragma once
#include "placement/floorplan.hpp"
#include "search/schedule.hpp"
#include "emit/review.hpp"
#include "routing/supply_tree.hpp"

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
    int band(const J& metrics,bool siteOnly=false)const{
        if(!aspect)return 0;
        auto distance=[&](double w,double h){return max(w/(h*aspect),h*aspect/w);};
        auto& box=metrics.at("body_span");
        double factor=distance(box[0],box[1]);
        if(!siteOnly){
            auto& core=metrics.at("material_span");
            factor=max(factor,distance(core[0],core[1]));
        }
        int level=0;
        // Compare the original distance with (23/20)^n. Repeatedly dividing
        // the distance by 1.15 misclassifies exact edges such as 529:400.
        double num=23.,den=20.;
        while(factor>num/den){num*=23.;den*=20.;++level;}
        return level;
    }
    pair<int,int> preference(const J& metrics,bool siteOnly=false)const{
        return {band(metrics,siteOnly),metrics.value("input_ports",0)};
    }
};
struct Solution {
    Score value;
    J metrics,placement;
};
struct Batch {
    vector<Solution> closed;
    J events=J::array();
};
struct Trial {
    FactoryState s;
    Wires wires;
    GridReport grid;
    Routing routed;
    Score value{};
    EquipmentChange sizing;
    ForkReport forks;
    optional<Point> powerEntry;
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
    auto inside=Footprint(p,s,root).body;
    if(inside.area()>=t.value.bodyArea)return;
    Board b(p,s);b.machines(p,s);b.protectGaps(p,s);
    vector<pair<Point,int>> loads;
    auto preserve=[&](Point q,int size){
        if(covers(q,s.anchor,pole,size))loads.emplace_back(q,size);
    };
    for(int i=0;i<int(s.machines.size());i++)if(p.module(i).electric)
        preserve(s.machines[i].origin,p.module(i).size);
    vector<int> neighbours;
    for(auto [a,z]:t.wires)if(a==root)neighbours.push_back(z);
    for(auto& a:s.assets)if(&a!=&*it){
        int size=p.hw.side(a.name);
        for(int y=0;y<size;++y)for(int x=0;x<size;++x)b.claim(a.p+Point{x,y});
        if(a.branchSide)b.claim(a.other());
        if(p.hw.twoTiles(a.name)){
            auto end=secondCell(a.p,a.dir);b.claim(end);
            preserve(a.p,1);preserve(end,1);
        }
        if(p.hw.poweredPort(a.name)||a.name=="lightning-rod")preserve(a.p,size);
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
            {"shipments",t.s.shipments.size()},{"verified",true}};
    result["power"]["installed"]=installed;
    if(t.value.beacons)result["tower_count"]=t.value.beacons;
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
    return result;
}

// Explicit site, physical row selection and directed stop order. Neither the
// search history nor the seed is needed to reconstruct a placed and routed plan.
struct Arrangement {
    int depth=0,variant=0,effort=0,gap=2;
    bool opposed=true,exchange=false,alignInlet=false,batchInputs=false,pruneGrid=false;
    GridPolicy grid=GridPolicy::Local;
    Partition partition;
    Floorplan floor;
    vector<vector<int>> chains;

    J decisions()const{
        J poses=J::array();
        for(auto& v:floor.poses)poses.push_back({v.pos.x,v.pos.y,v.turn,v.reverse});
        J row={{"depth",depth},{"variant",variant},{"effort",effort},{"chains",chains},
                {"gap",gap},{"opposed",opposed},
                {"width",floor.width},{"height",floor.height},{"poses",move(poses)}};
        if(grid!=GridPolicy::Local)row["grid"]=grid==GridPolicy::Cover?"cover":"reserve";
        if(exchange)row["exchange"]=true;
        if(batchInputs)row["batch_inputs"]=true;
        if(pruneGrid)row["prune_grid"]=true;
        if(alignInlet)row["align_inlet"]=true;
        if(!partition.powerPrototype.empty())row["power_prototype"]=partition.powerPrototype;
        if(partition.balanced)row["balanced"]=true;
        if(partition.beaconRows)row["beacon_rows"]=true;
        if(partition.tailQuota)row["tail_quota"]=true;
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
        for(int i=0;i<int(floor.poses.size());++i){
            auto& b=map.banks[i];auto& pose=floor.poses[i];
            require(pose.turn>=0&&pose.turn<4&&pose.pos.x>=0&&pose.pos.y>=0,"bad row orientation");
            auto box=b.box(pose.turn);
            require(pose.pos.x<=s.width-box.x&&pose.pos.y<=s.height-box.y,"row outside site");
            b.bind(map.p,s,i,pose);
        }
        checkBeacons(map.p,s);
        allocate(map.p,s,variant);
        return s;
    }

    // Keep boundary allocation and the per-circuit sequence as independent
    // choices. Reversing a row must not move its demand to a different inlet.
    void plan(const Mapping& map,mt19937& rng,int noise){
        for(auto& v:floor.poses)v.reverse=0;
        auto s=bind(map);
        schedule(map.p,s,rng,noise);
        chains.clear();
        for(auto& c:s.circuits)chains.push_back(c.tracks);
        int id=0;
        for(int i=0;i<int(map.banks.size());i++){
            auto& pose=floor.poses[i];
            if(map.banks[i].tracks.size()>32)throw Blocked("reversal mask capacity");
            int j=0;
            for(auto& ref:map.banks[i].tracks){
                int d=s.tracks[id++].dir;
                if(d>=0&&d!=(ref.dir+pose.turn)%4)pose.reverse|=1u<<j;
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
            auto count=map.banks[i].tracks.size();
            require(count<=32&&(count==32||!(pose.reverse>>count)),"invalid reversal mask");
            int j=0;
            for(auto& ref:map.banks[i].tracks){
                auto& t=s.tracks[id++];
                if(pose.reverse&(1u<<j)){
                    require(ref.dir>=0&&ref.mate<0&&!ref.ordered,"cannot reverse fixed terminal");
                    ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
                }
                ++j;
            }
        }
        require(chains.size()==s.circuits.size(),"wrong circuit count");
        for(int i=0;i<int(chains.size());i++){
            auto& c=s.circuits[i];
            require(ranges::is_permutation(chains[i],c.tracks),"invalid track assignment");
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
        assignPorts(map.p,s);
        s.shipments=solve_static({map.p,s}).shipments;
    }

    void finish(const Problem& p,Trial& trial,SearchWork* work=nullptr)const{
        auto& s=trial.s;
        Timer sizing(work?&work->equipment:nullptr);
        int original=installedBill(p,s);
        trial.sizing=sizeEquipment(p,s,batchInputs);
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
        if(grid!=GridPolicy::Reserve)trial.wires=power(p,s,occupied,trial.grid,grid,pruneGrid);
        placeClocks(p,s,occupied);
        connectReserves(p,s);
        trial.value=score(p,s);
    }
    // Try a bounded set of prioritized leaves on the unchanged physical
    // design. A rejected proposal never mutates the baseline. Replay uses
    // only the recorded sites and does not repeat the candidate search.
    void branch(const Problem& p,Trial raw,Trial& selected,const Settings* cfg,
                optional<Trial>* alternative)const{
        auto fixed=move(selected.forks.sites);
        ForkReport report;
        report.serial=selected.value.bill;
        const bool replay=!fixed.empty();
        require(fixed.size()<=raw.s.tracks.size(),"too many splitter decisions");
        auto serial=check(p,selected);
        int band=cfg?cfg->band(serial):0;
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
                            auto metrics=check(p,evaluated);
                            ++report.legal;
                            if(!replay&&(!fcc::economy::improves(evaluated.value.bodyArea,evaluated.value.effort,
                                selected.value.bodyArea,selected.value.effort)||(cfg&&cfg->band(metrics)>band)))return;
                            best=site;
                            report.retained=int(count(window.removed.begin(),window.removed.end(),false));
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
                require(!request,"invalid or non-improving splitter decision");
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
                            if(replay)require(closed,"invalid closed edge");
                            sites.front().closeEdge=closed;
                        }
                        finish(p,candidate);
                        auto metrics=check(p,candidate);
                        ++report.legal;
                        if(cfg&&!alternative&&(!fcc::economy::improves(candidate.value.bodyArea,candidate.value.effort,
                            selected.value.bodyArea,selected.value.effort)||cfg->band(metrics)>band))
                            return;
                        if(!joint||candidate.value<joint->value){
                            chosen=move(sites);
                            retained=int(count(window.removed.begin(),window.removed.end(),false));
                            joint=move(candidate);
                        }
                    };
                    if(replay)attempt({fixed.begin()+report.sites.size(),fixed.end()});
                    else for(auto& [_,sites]:window.proposals()){
                        if(report.probes>=32)break;
                        try{attempt(move(sites));}catch(const Blocked&){}
                    }
                }catch(const Blocked&){if(replay)throw;}
                if(replay||report.probes>=32)break;
            }
            if(replay)require(joint.has_value(),"missing trunk decision");
            if(joint){
                joint->forks=report;joint->forks.retained=retained;
                auto& sites=joint->forks.sites;
                sites.insert(sites.end(),chosen.begin(),chosen.end());
                if(replay||!alternative){selected=move(*joint);return;}
                *alternative=move(joint);
            }
        }
        selected.forks=move(report);
    }

    void realize(const Problem& p,Trial& trial,RouteFeedback& feedback,SearchWork* work=nullptr,
                 const Settings* explore=nullptr,optional<Trial>* alternative=nullptr)const{
        auto& s=trial.s;
        if(alignInlet){
            auto first=ranges::min_element(s.circuits,{},[](auto& c){return c.input?laneAt(c.boundary,c.inward):INT_MAX;});
            require(first!=s.circuits.end()&&first->input,"missing inlet");
            first->boundary=s.edge(first->inward,1);
        }
        Board b(p,s);b.reserve(p,s,&feedback.exits);
        if(grid==GridPolicy::Reserve){
            Timer wiring(work?&work->power:nullptr);
            trial.wires=power(p,s,b,trial.grid,grid,pruneGrid);
        }
        PriceInstallation price;
        if(exchange)price=[&](FactoryState&& staged,Routing&& routes){
            ChannelQuote quote;
            Trial proposal;
            proposal.s=move(staged);
            proposal.wires=trial.wires;
            proposal.grid=trial.grid;
            try{
                // The enclosing channel timer already includes this work.
                auto before=proposal.s.assets.size();
                finish(p,proposal);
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
                for(auto& leg:routes.legs){
                    int charge=0;
                    for(int id=leg.begin;id<leg.end;++id)
                        charge+=p.hw.prices.at(proposal.s.assets.at(id).name);
                    quote.legs.push_back(charge);
                }
            }catch(const Blocked&){return ChannelQuote{};}
            return quote;
        };
        trial.routed=route(p,s,b,variant,&feedback,52,effort,work,price);
        optional<Trial> raw;
        if(!trial.forks.sites.empty()||(explore&&!p.hw.splitters.empty()&&
           ranges::any_of(s.circuits,[](auto& c){return c.input&&!c.fluid&&(c.through||c.tracks.size()>1);})))
            raw=trial;
        finish(p,trial,work);
        const auto& q=trial.routed.exchange;
        require(q.after<0||q.after==trial.value.bill,"quoted route bill mismatch");
        if(raw){
            Timer branchTime(work?&work->detail:nullptr);
            branch(p,move(*raw),trial,explore,alternative);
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
    d.batchInputs=placement.value("batch_inputs",false);
    d.pruneGrid=placement.value("prune_grid",false);
    d.alignInlet=placement.value("align_inlet",false);
    d.chains=placement.at("chains").get<vector<vector<int>>>();
    d.partition.balanced=placement.value("balanced",false);
    d.partition.beaconRows=placement.value("beacon_rows",false);
    d.partition.tailQuota=placement.value("tail_quota",false);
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
        f.poses.push_back({{v.at(0),v.at(1)},v.at(2),v.at(3)});
    Trial t;
    auto exact=d.decisions();
    if(placement.contains("forks")){
        t.forks.sites=placement.at("forks").get<vector<ForkSite>>();
        if(!t.forks.sites.empty())exact["forks"]=t.forks.sites;
    }
    if(placement.contains("power_entry"))exact["power_entry"]=placement.at("power_entry");
    require(exact==placement,"unknown physical decisions");
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    RouteFeedback feedback;
    d.prepare(m,t,0);d.realize(p,t,feedback);compactEntry(p,t,&placement);
    return {{"metrics",check(p,t)},{"layout",materialize(p,t.s,t.wires)}};
}

}
