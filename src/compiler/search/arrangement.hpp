#pragma once
#include "placement/floorplan.hpp"
#include "search/schedule.hpp"
#include "emit/review.hpp"
#include "routing/service_analysis.hpp"
#include "routing/supply_tree.hpp"
#include "routing/freshness.hpp"
#include "search/transport_graph.hpp"
#include "routing/loop_wiring.hpp"
#include "search/return_domains.hpp"
#include "search/return_estimate.hpp"
#include "search/cycle_report.hpp"
#include "search/run_economics.hpp"

namespace physical {

// Multiplicative distance treats tall and wide symmetrically. Width is
// always measured along the direction from the west inlets to the east.
inline double targetAspect(const string& name){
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
    bool staticRanking=true;
    int reserveTrials=0,eventLimit=0;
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
    // Grouping constrains position and load. The installed inlets are
    // already in the construction bill, including their marker and mouths.
    using Rank=array<int,2>;
    static constexpr Rank worst{INT_MAX,INT_MAX};
    Rank preference(const J& metrics)const{
        return {metrics.value("signal_links",0),metrics.value("age_seconds",0)};
    }
    fcc::economy::Candidate candidate(const Score& v,const J& metrics)const{
        return fcc::economy::Candidate::installed(metrics,v.effort,shapeLoss(metrics));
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
    void add(const Settings& cfg,const Score& score,const J& metrics,size_t id){
        auto rank=cfg.preference(metrics);
        if(rank>preference)return;
        if(rank<preference){preference=rank;ids.clear();options.clear();}
        ids.push_back(id);
        options.push_back(cfg.candidate(score,metrics));
    }
    void add(const Settings& cfg,const Solution& s,size_t id){add(cfg,s.value,s.metrics,id);}
    size_t winner()const{return ids.at(fcc::economy::select(options).winner);}
    // Trimming changes the routes themselves. Today's transit time and
    // exposure are not bounds on a child's, and must not displace a
    // tighter or cheaper parent before its edges have been explored.
    // Project only this walk. The archive and delivery keep all axes.
    static void project(fcc::economy::Candidate& v){v.run.loss=v.holding=v.exposure=v.returnDelay=0;}
    size_t compact()const{
        auto geometry=options;
        for(auto& v:geometry)project(v);
        auto choice=fcc::economy::select(geometry);
        auto id=choice.frontier.front();
        if(options[choice.winner].body==options[id].body)return ids[choice.winner];
        return ids[id];
    }
    static constexpr size_t anchor=size_t(-1);
    void start(const Settings& cfg,const Score& score,const J& metrics){
        preference=Settings::worst;
        ids.clear();options.clear();
        add(cfg,score,metrics,anchor);
    }
};
struct Batch {
    // A partially sampled branch cannot seed a closed parent. Its
    // reviewed layouts remain eligible for delivery after search.
    vector<Solution> closed,independent,partial;
    J events=J::array();
    vector<size_t> reviewed;
    int branches=0;
    bool refining=false;
    long long expanded=0,logical=0;
    // Only independently verified trials count, never local rewrites. A
    // finite neighborhood and a regular walk have the same sample contract.
    static bool sampleStatus(J& event,const Settings& cfg,int end,int attempts,
                             size_t seen,size_t unique,bool complete){
        bool ready=seen>=size_t(cfg.samples);
        event.update(J{{"phase",ready?"closed":"incomplete"},{"version",end},{"attempts",attempts},
                        {"required",cfg.samples},{"samples_met",ready},{"feasible_seen",seen},
                        {"unique_layouts",unique},{"neighborhood_complete",complete},
                        {"budget_exhausted",end>=cfg.passes}});
        return ready;
    }
};
struct Trial {
    FactoryState s;
    shared_ptr<const TransportSearch> topology; // immutable pre-route parent
    Wires wires;
    GridReport grid;
    Routing routed;
    Score value{};
    fcc::economy::Candidate rating{};
    EquipmentChange sizing;
    map<int,string> originalGrades;
    ForkReport forks;
    optional<Point> powerEntry;
    optional<int> routeLeg;
};
inline bool installServiceGrades(const Problem& p,Trial& t,const vector<pair<int,int>>& edits,
                                 const set<string>& restore={}){
    bool upgraded=false;
    // Restore the original physical carrier or hand. Never invent a
    // prototype, re-pair a tunnel, or change a hand's contact geometry.
    for(auto& [id,name]:t.originalGrades){
        auto& a=t.s.assets.at(id);
        if(a.kind||!restore.contains(a.net)||a.name==name||p.perish.contains(a.net))continue;
        auto it=t.sizing.replacements.find({name,a.name});
        if(it==t.sizing.replacements.end())continue;
        if(p.hw.grades.contains(name)){
            if(!p.hw.grades.contains(a.name)||beltGrade(p,a)>=p.hw.grades.at(name))continue;
            --t.sizing.belts;
        }else{
            auto& orig=p.hw.at(name);
            auto& arm=p.hw.at(a.name);
            if(orig.reach!=arm.reach||orig.full!=arm.full||orig.filters<arm.filters||
               a.stack>orig.hand||!a.stroke.legal(orig,a.dir)||a.stroke.swings(orig)<=a.stroke.swings(arm)||
               p.hw.hand(orig,a.net,a.stack)<a.handSize(p.hw,a.net))continue;
            --t.sizing.arms;
        }
        if(!--it->second)t.sizing.replacements.erase(it);
        t.sizing.saving-=p.hw.prices.at(name)-p.hw.prices.at(a.name);
        a.name=name;upgraded=true;
    }
    if(!restore.empty()&&!upgraded)return false;
    // A nominally idle cut can still connect two useful reserves. Keep
    // the old speeds for that material if the outage experiment gets worse.
    set<string> affected,keep;
    for(auto [id,grade]:edits)if(p.feeds.contains(t.s.assets[id].net))affected.insert(t.s.assets[id].net);
    auto exposure=[&]{
        TransitCost cost(p,t.s);
        for(auto& c:t.s.circuits)if(!c.fluid&&affected.contains(c.key))cost.measure(p,t.s,c);
        for(auto& d:t.s.direct)if(affected.contains(d.flow.key))cost.direct(p,t.s,d.flow,d.arm);
        map<string,pair<double,double>> risk;
        for(auto& [key,g]:cost.supply)risk[key]={g.outage().fraction,g.unprimed()};
        return risk;
    };
    if(!affected.empty()){
        auto prior=exposure();
        vector<pair<int,string>> original;
        for(auto [id,grade]:edits)if(affected.contains(t.s.assets[id].net)){
            auto& tile=t.s.assets[id];
            original.emplace_back(id,tile.name);
            tile.name=p.hw.belts.at(grade).type(tile.kind);
        }
        for(auto& [key,v]:exposure()){
            auto before=prior.at(key);
            if(v.first>before.first||v.second>before.second)keep.insert(key);
        }
        for(auto& [id,name]:original)t.s.assets[id].name=move(name);
    }
    bool lowered=false;
    for(auto [id,grade]:edits){
        auto& tile=t.s.assets.at(id);
        if(keep.contains(tile.net))continue;
        auto name=p.hw.belts.at(grade).type(tile.kind);
        // Compose A -> B -> C on the same tile. The installed bill has
        // only C and cannot be debited a second time for intermediate B.
        auto src=t.originalGrades.find(id);
        if(src!=t.originalGrades.end()){
            auto it=t.sizing.replacements.find({src->second,tile.name});
            require(it!=t.sizing.replacements.end(),"missing grade change");
            if(!--it->second)t.sizing.replacements.erase(it);
            t.sizing.saving-=p.hw.prices.at(src->second)-p.hw.prices.at(tile.name);
            t.sizing.record(p.hw,src->second,name);
        }else{
            t.sizing.record(p.hw,tile.name,name);
            if(!tile.kind)++t.sizing.belts;
            else if(tile.kind==1)++t.sizing.pairs;
        }
        tile.name=name;lowered=true;
    }
    if(!upgraded&&!lowered)return false;
    // Transit time enters the live credit ceiling. Recompute it from
    // the installed route, keeping every wired endpoint and ratio fixed.
    auto shares=feedShares(p,t.s);
    if(shares.size()!=t.s.meters.size())throw Blocked("service grade changes pickup meters");
    for(size_t i=0;i<shares.size();++i){
        auto& wired=t.s.meters[i].share;
        wired.ceiling=shares[i].ceiling;
        if(wired!=shares[i])throw Blocked("service grade changes pickup wiring");
    }
    t.value=score(p,t.s);
    return true;
}

using FacilityBid=function<ChannelQuote(const Problem&,Trial&,int)>;

// An inlet strip often retains a single pole in its outer corner. Slide
// that pole inwards only if all loads and copper links it serves remain
// reachable. Replay installs the recorded coordinate and audits it anew.
inline void compactEntry(const Problem& p,Trial& t,const J* placement=nullptr){
    auto& s=t.s;
    if(placement&&!placement->contains("power_entry"))return;
    auto it=ranges::find(s.assets,s.anchor,&Asset::p);
    require(it!=s.assets.end()&&p.hw.pole(it->name),"missing electrical anchor");
    int root=int(it-s.assets.begin()),uid=int(s.machines.size())+root+1;
    auto& pole=*p.hw.pole(it->name);
    auto n=pole.size;
    auto assign=[&](Point q){
        require(q.x>=0&&q.y>=0&&q.x<=s.width-n&&q.y<=entryDepth(s.height,pole),"invalid power entry");
        require(!t.grid.excluded.contains(q),"excluded power entry");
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
        if(p.hw.poweredPort(a.name))preserve(a.p,{size,size});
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
    bool protectedSite=p.lightning&&ranges::any_of(s.assets,[&](auto& a){return p.hw.attractors.contains(a.name);});
    if(p.heat&&p.heat->loads.contains(p.hw.prototype(it->name)))return;
    auto best=tuple{t.value.bodyArea,0LL,0,s.anchor};
    for(int y=0;y<=entryDepth(s.height,pole);++y)for(int x=0;x<=s.width-n;++x){
        if(!clear[x])continue;
        Point q{x,y};
        if(t.grid.excluded.contains(q))continue;
        auto next=inside;next.include(q,n);
        if(next.area()>=t.value.bodyArea||next.area()>get<0>(best))continue;
        if(!b.freeSquare(q,n,s.width,s.height))continue;
        if(protectedSite&&!ranges::any_of(s.assets,[&](auto& a){
               auto r=p.hw.attractors.find(a.name);
               return r!=p.hw.attractors.end()&&protectedBy(q*2+Point{n,n},a.p,r->second);
           }))continue;
        bool ok=true;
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

// Counters compete for the same final cells as environmental services.
// Only optional, uncommitted transfer proposals can be withdrawn. Quotas,
// required controls and the power tree have already been installed.
inline void finishSite(const Problem& p,Trial& trial,Board& occupied){
    auto& s=trial.s;
    auto controls=[&]{
        limitTransfers(p,s,occupied,[&]{
            // Settle the power entry before spending spare cells. Replay
            // must reserve the same pole position as the original search.
            Point old=s.anchor;
            trial.value=score(p,s);
            compactEntry(p,trial);
            if(old==s.anchor)return;
            auto root=ranges::find(s.assets,s.anchor,&Asset::p);
            int side=p.hw.pole(root->name)->size;
            for(int y=0;y<side;++y)for(int x=0;x<side;++x){
                occupied.wall[occupied.index(old+Point{x,y})]=0;
                occupied.claim(s.anchor+Point{x,y},int(root-s.assets.begin()));
            }
        });
    };
    if(!p.heat&&!p.lightning){controls();return;}
    auto install=[&]{
        heating::route(p,s,occupied);
        coverSite(p,s,occupied);
        if(p.lightning&&p.heat)heating::review(p,s);
    };
    auto base=s;
    auto board=occupied;
    auto entry=trial.powerEntry;
    controls();
    try{install();}
    catch(const Blocked&){
        if(base.transferLimits.size()==s.transferLimits.size()&&base.anchor==s.anchor)throw;
        s=move(base);occupied=move(board);trial.powerEntry=entry;
        install();
    }
}

// Diagnostic only. The installed layout excludes seed, route effort, search
// history and version. Identical reviews still count towards the sample quota.
inline size_t layoutIdentity(const Problem& p,const Trial& t){
    return hash<J>{}(materialize(p,t.s,t.wires));
}
// Count a physical step once, including the buried distance between mouths.
inline J transportMetrics(const Problem& p,const FactoryState& s,int single){
    int steps=0,turns=0,tunnels=0,trunks=0,takeoffs=0,internal=0;
    vector<bool> visited(s.assets.size());
    set<pair<int,int>> splitterExits;
    auto measure=[&](const vector<int>& path){
        for(size_t i=1;i<path.size();++i){
            int id=path[i-1];
            if(visited[id])continue;
            visited[id]=true;
            auto& a=s.assets[id];auto& b=s.assets[path[i]];
            steps+=distance(a.p,b.p);
            turns+=a.dir!=b.dir;
            tunnels+=a.kind==1;
        }
    };
    for(auto& c:s.circuits)if(!c.fluid){
        internal+=!c.input&&!c.output;
        if(c.network){
            auto& part=s.installed->passages.at(c.key);
            bool trunk=false;
            for(auto [tile,id]:part.devices)if(s.network->nodes.at(id).outputs()==2&&!visited[tile]){
                ++takeoffs;trunk=true;visited[tile]=true;
            }
            trunks+=trunk;
            for(auto& e:part.segments){
                auto& a=s.assets[e.from];auto& b=s.assets[e.to];
                // A belt has one successor across both lanes. A splitter
                // has two independent faces and each must keep its step.
                if(!a.branchSide){
                    if(visited[e.from])continue;
                    visited[e.from]=true;
                }else if(!splitterExits.emplace(e.from,e.out).second)continue;
                steps+=distance(e.out?a.other():a.p,e.in&&b.branchSide?b.other():b.p);
                turns+=a.dir!=b.dir;
                tunnels+=a.kind==1;
            }
            continue;
        }
        measure(c.path);
        if(!c.branches.empty())++trunks;
        for(auto& b:c.branches){
            auto& splitter=s.assets[b.splitter];
            auto& head=s.assets[b.path.front()];
            ++takeoffs;
            steps+=distance(splitter.other(),head.p);
            turns+=splitter.dir!=head.dir;
            measure(b.path);
        }
    }
    return {{"steps",steps},{"turns",turns},{"underground_pairs",tunnels},{"trunks",trunks},
            {"takeoffs",takeoffs},{"internal_belts",internal},{"direct",s.direct.size()},{"single_beacons",single},
            {"infrastructure",int(s.assets.size())-towerCount(p,s)}};
}
inline J check(const Problem& p,const Trial& t,SearchWork* work=nullptr,TransportDemand* demand=nullptr,
               vector<double>* traffic=nullptr,fcc::assessment::timing::Observations* observe=nullptr){
    Timer elapsed(work?&work->review:nullptr);
    TransportDemand local;
    if(!demand)demand=&local;
    auto audit=review(p,t.s,t.wires,demand,traffic);
    if(!(audit.score==t.value&&audit.balance.version==t.s.version))throw logic_error("stale audit");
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
            {"power",{{"poles",poles},{"relays",t.grid.relays},{"removed",t.grid.removed},{"shifted_taps",t.grid.shifted},{"bill",powerCost}}},
            {"residual",audit.balance.residual},{"utilization",audit.balance.peak},
            {"shipments",audit.balance.shipments.size()},{"verified",true}};
    result["power"]["installed"]=installed;
    result["purchases"]=t.value.effort.purchases;
    result["sizing"]=t.sizing.report(p.hw);
    result["topology"]=transportMetrics(p,t.s,audit.singleBeacons);
    // Per-material leg lengths and item-tiles/s are diagnostic. Neither
    // the economic ranking nor a feasibility proof reads these fields.
    auto& topology=result["topology"];
    topology["shared_belt_assets"]=audit.sharedBelts;
    if(!p.cycles.empty())result["circulation"]=cycleReport(p,t.s);
    if(!t.s.growth.empty()&&!t.s.charges.empty()){
        auto estimate=returnEstimate(p,t.s);
        if(!estimate.is_null())result["return_model"]=move(estimate);
    }
    int ordered=0,detour=0;
    double workSum=0;
    for(auto& [_,q]:*demand){
        ordered+=q.ordered;
        detour+=q.steps-q.ordered;
        workSum+=q.work;
    }
    topology["ordered_steps"]=ordered;
    topology["detour_steps"]=detour;
    topology["transport_work"]=workSum;
    if(p.competingItems||p.hw.construction.captured()){
        TransitCost cost(p,t.s);
        for(auto& c:t.s.circuits)if(!c.fluid)cost.measure(p,t.s,c);
        for(auto& d:t.s.direct)cost.direct(p,t.s,d.flow,d.arm);
        if(p.hw.construction.captured())result["economics"]=runEconomics(p,t.s,g.body,cost,result);
        if(p.competingItems)cost.report(topology);
        if(p.competingItems&&observe&&cost.timing.covered){
            auto evidence=observe->inspect(move(cost.timing.plant));
            if(!evidence.is_null())result["delivery_timing"]=move(evidence);
        }
    }
    for(auto& [key,failure]:audit.hydraulic){
        topology["fluid_supply"][key]={{"scope","directed_capacity"},{"outage_shortfall_per_second",failure.lost}};
        topology["outage_fraction"]=max(topology.value("outage_fraction",0.),failure.fraction);
    }
    if(t.value.beacons)result["tower_count"]=t.value.beacons;
    if(p.optimizeBeacons)result["machine_count"]=p.owner.size();
    if(!t.s.powerPrototype.empty())result["power"]["prototype"]=t.s.powerPrototype;
    if(t.forks.probes||!t.forks.rejected.empty()){
        const auto& q=t.forks;
        result["branching"]={{"probes",q.probes},{"legal",q.legal},{"serial_bill",q.serial},
            {"saving",q.serial-t.value.bill},{"splitters",q.sites.size()},{"retained",q.retained}};
        if(!q.rejected.empty())result["branching"]["rejected_edits"]=q.rejected;
    }
    if(t.routed.exchange.probes){
        const auto& q=t.routed.exchange;
        result["exchange"]={{"probes",q.probes},{"quoted",q.quoted},{"blocked",q.blocked},
                             {"accepted",q.accepted},{"rescued",q.rescued},
                             {"rejected_cheaper",q.rejectedCheaper},{"independent",q.independent},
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
    if(!t.s.pools.empty())result["stock_signals"]={{"retries",t.s.signalRepairs},
        {"joint",t.s.routeSignals},{"swapped",t.s.greenLoops.size()},{"readers",t.s.loopReaders.size()}};
    return result;
}

// A service envelope is a second installation on the same reviewed path.
// Never feed it back into the layout search or count it as a new sample.
inline bool gradePlan(const Problem& p,Trial& t,const J& policy,const vector<pair<int,int>>& edits){
    if(policy==true)return installServiceGrades(p,t,edits);
    if(!policy.is_object()||policy.size()!=2||!policy.contains("lower")||!policy.contains("restore"))return false;
    auto lower=policy.at("lower").get<set<string>>(),restore=policy.at("restore").get<set<string>>();
    vector<pair<int,int>> subset;
    set<string> eligible;
    for(auto edit:edits){
        auto& key=t.s.assets.at(edit.first).net;
        if(lower.contains(key)){eligible.insert(key);subset.push_back(edit);}
    }
    if(eligible!=lower)return false;
    for(auto& key:restore)if(lower.contains(key)||!p.boundary.contains(key))return false;
    return installServiceGrades(p,t,subset,restore);
}
inline void quoteServiceGrades(const Problem& p,const Trial& parent,const J& origin,
                               const J& placement,vector<Solution>& out){
    auto edits=serviceGrades(p,parent.s);
    auto offer=[&](const J& policy){
        Trial next=parent;
        try{
            if(!gradePlan(p,next,policy,edits))return;
            auto row=check(p,next);
            for(auto k:{"branch","island","generation","version","groups","grouping","return_groups"})
                if(origin.contains(k))row[k]=origin.at(k);
            row["local_variant"]="service_grades";
            auto plan=placement;
            plan["service_grades"]=policy;
            out.push_back({next.value,move(row),move(plan)});
        }catch(const Blocked&){}
    };
    if(!edits.empty())offer(true);
    if(!origin.contains("economics"))return;
    auto& forecast=origin.at("economics").at("forecast");
    if(!forecast.contains("slack_seconds"))return;
    auto& slack=forecast.at("slack_seconds");
    set<string> lower,restore;
    for(auto [id,g]:edits){
        auto& key=parent.s.assets.at(id).net;
        if(slack.value(key,0.)>1e-8)lower.insert(key);
    }
    for(auto& [id,original]:parent.originalGrades){
        auto& key=parent.s.assets.at(id).net;
        if(!parent.s.assets.at(id).kind&&slack.contains(key)&&slack.at(key)<=1e-8&&!p.perish.contains(key))restore.insert(key);
    }
    // Generate bounded sibling decisions independently from the same
    // immutable witness. Re-evaluate all shared resources after each edit.
    bool mixed=ranges::any_of(edits,[&](auto v){return !lower.contains(parent.s.assets.at(v.first).net);});
    if(mixed&&!lower.empty())offer(J{{"lower",lower},{"restore",set<string>{}}});
    if(!restore.empty())offer(J{{"lower",lower},{"restore",restore}});
}

// All variants of a local rewrite belong to one trial. They can compete
// at delivery only once the parent branch has its own independent samples.
struct LocalFrontier {
    const Settings& cfg;
    int limit;
    Settings::Rank best=Settings::worst;
    vector<Trial> points;
    // Static dominance can choose the next search state. It cannot
    // establish an ordering of two different service processes. Keep
    // only the checked metrics and replay edits, never a second board.
    vector<Solution> timed,independent;
    static J edits(const Trial& t){
        auto patch=J::object();
        if(t.routeLeg)patch["route_leg"]=*t.routeLeg;
        if(!t.forks.sites.empty())patch["forks"]=t.forks.sites;
        if(t.powerEntry)patch["power_entry"]=*t.powerEntry;
        return patch;
    }
    void remember(const Trial& t,const J& metrics){
        if(t.value.bodyArea<=limit&&cfg.preference(metrics)<=best&&metrics.at("topology").contains("timing"))
            timed.push_back({t.value,metrics,edits(t)});
    }
    bool accept(Trial& t,const J& metrics,bool reference=false){
        auto rank=cfg.preference(metrics);
        if(t.value.bodyArea>limit||rank>best)return false;
        if(rank<best){points.clear();best=rank;}
        t.rating=cfg.candidate(t.value,metrics);
        // When every timed alternative already has a replay in the archive,
        // this frontier serves only to choose a parent for further edits.
        if(metrics.at("topology").contains("timing"))Finalists::project(t.rating);
        for(auto& v:points)if(v.value.bodyArea==t.value.bodyArea&&v.value.effort==t.value.effort&&
                              v.rating.shape==t.rating.shape&&v.rating.holding==t.rating.holding&&v.rating.exposure==t.rating.exposure)
            reference=t.rating.tieBreak()<v.rating.tieBreak()||(reference&&t.rating.tieBreak()==v.rating.tieBreak());
        return fcc::economy::admit(points,t,[](const Trial& v){
            return tie(v.value.bodyArea,v.value.effort);
        },reference,[](const Trial& v){return v.rating.shape;},[](const Trial& v){return v.rating.holding;},
        [](const Trial& v){return v.rating.exposure;});
    }
    void offer(Trial&& t,const J& metrics){
        remember(t,metrics);
        if(accept(t,metrics))points.push_back(move(t));
    }
    Trial take(){
        auto it=points.begin();
        if(points.size()>1){
            vector<fcc::economy::Candidate> choices;
            choices.reserve(points.size());
            for(auto& v:points)choices.push_back(v.rating);
            it+=fcc::economy::select(choices).winner;
        }
        auto v=move(*it);
        points.erase(it);
        return v;
    }
    void resolve(const Problem& p,Trial& primary){
        if(points.empty())return;
        // Keep the search trajectory on its original point whenever
        // possible. A dominated or over-limit incumbent cannot hide a
        // valid installation on the very same floorplan.
        auto metrics=check(p,primary);
        if(accept(primary,metrics,true))return;
        remember(primary,metrics);
        primary=take();
    }
    void collect(const Problem& p,const Trial& primary,const J& base,const J& origin,vector<Solution>& output)const{
        if(points.empty()&&timed.empty()&&independent.empty())return;
        set<J> seen{edits(primary)};
        auto add=[&](const Score& value,J metrics,const J& patch){
            if(cfg.preference(metrics)>best||!seen.insert(patch).second)return;
            metrics.update(origin);
            metrics["local_variant"]=patch.contains("route_leg")?"route":patch.contains("forks")?"splitter":"serial";
            auto plan=base;
            plan.update(patch);
            output.push_back({value,move(metrics),move(plan)});
        };
        for(auto& t:points)add(t.value,check(p,t),edits(t));
        for(auto& v:timed)add(v.value,v.metrics,v.placement);
        for(auto& v:independent){
            auto metrics=v.metrics;
            metrics.update(origin);
            metrics["local_variant"]="independent_route";
            auto plan=base;
            plan.update(v.placement);
            output.push_back({v.value,move(metrics),move(plan)});
        }
    }
};

// Explicit site, physical row selection and directed stop order. Neither the
// search history nor the seed is needed to reconstruct a placed and routed plan.
struct Arrangement : LayoutDecision {
    bool jointServices=false;
    int effort=0;
    bool exchange=false,alignInlet=false,batchInputs=false,pruneGrid=false,paceCompetition=false;
    optional<SharedTower> sharedTower;
    GridPolicy grid=GridPolicy::Local;
    set<Point> avoidPoles;
    SupplyBranches supplyForks;
    optional<int> routeLeg;
    // Optional search domain for free surface tiles of this traversal.
    // Reserved entry cells and installed equipment keep their own geometry.
    optional<Bounds> routeBox;

    // A branch changes traversal and port directions together. Its
    // siblings still refer to the unmodified parent, including its poses.
    template<class BranchChoices>
    Arrangement withBranch(const Mapping& m,BranchChoices& domain,mt19937& rng)const{
        Arrangement next=*this;
        set<int> flipped;
        next.supplyForks=domain.take(next.chains,rng,flipped);
        if(!flipped.empty())next.orient(m,[&](int id,set<int>& reversed,int local){
            if(flipped.contains(id)&&!reversed.erase(local))reversed.insert(local);
        });
        return next;
    }

    J decisions(const vector<ForkSite>& forks={})const{
        J poses=J::array();
        for(auto& v:floor.poses)poses.push_back({v.pos.x,v.pos.y,v.turn,v.reverse});
        J row={{"depth",depth},{"variant",variant},{"effort",effort},{"chains",chains},
                {"gap",gap},{"opposed",opposed},
                {"width",floor.width},{"height",floor.height},{"poses",move(poses)}};
        if(directionalPipes)row["directional_pipes"]=true;
        if(!outletPairs.empty())row["outlet_pairs"]=outletPairs;
        if(!collectors.empty())row["collectors"]=collectors;
        if(!mirrors.empty())row["mirrors"]=mirrors;
        if(!headers.empty())row["headers"]=headers;
        if(jointServices)row["joint_services"]=true;
        if(!localCaps.empty())row["local_caps"]=localCaps;
        if(!freshBranches.empty())row["fresh_branches"]=freshBranches;
        if(!returnStart.is_null())row["return_start"]=returnStart;
        if(!returnCut.is_null())row["return_cut"]=returnCut;
        if(grid!=GridPolicy::Local)row["grid"]=grid==GridPolicy::Cover?"cover":"reserve";
        if(!avoidPoles.empty())row["avoid_poles"]=avoidPoles;
        if(exchange)row["exchange"]=true;
        if(sharedTower)row["shared_tower"]=*sharedTower;
        if(routeLeg)row["route_leg"]=*routeLeg;
        if(routeBox)row["route_box"]={routeBox->lo.x,routeBox->lo.y,routeBox->hi.x,routeBox->hi.y};
        if(batchInputs)row["batch_inputs"]=true;
        if(!expedited.empty())row["expedited"]=expedited;
        if(pruneGrid)row["prune_grid"]=true;
        if(paceCompetition)row["pace_competition"]=true;
        if(alignInlet)row["align_inlet"]=true;
        if(!external.empty())row["external_stations"]=external;
        if(!internal.empty())row["internal_stations"]=internal;
        if(!partition.powerPrototype.empty())row["power_prototype"]=partition.powerPrototype;
        if(partition.balanced)row["balanced"]=true;
        if(partition.partial)row["partial_direct"]=true;
        if(partition.handoffs)row["direct_edges"]=*partition.handoffs;
        if(!partition.directOrder.empty())row["direct_order"]=partition.directOrder;
        if(!partition.sites.empty())row["local_sites"]=partition.sites;
        if(partition.beaconRows)row["beacon_rows"]=true;
        if(partition.fluidRows)row["fluid_rows"]=true;
        if(partition.thermalRows)row["thermal_rows"]=true;
        if(partition.headerInlet)row["header_inlet"]=true;
        if(!partition.transfers.empty())row["transfers"]=partition.transfers;
        if(!partition.offsets.empty())row["direct_offsets"]=partition.offsets;
        if(!partition.faces.empty())row["faces"]=partition.faces;
        if(!partition.sockets.empty())row["sockets"]=partition.sockets;
        if(!partition.avoid.empty())row["avoid_beacons"]=partition.avoid;
        if(partition.tailQuota)row["tail_quota"]=true;
        if(partition.supplyTails)row["supply_tails"]=true;
        if(partition.directSink>=0)row["direct_focus"]={partition.directSink,partition.directKey};
        if(!partition.inlets.empty())row["inlet_counts"]=partition.inlets;
        if(!partition.feedOrder.empty())row["inlet_order"]={partition.feedKey,partition.feedOrder};
        if(!network.empty())row["network"]=network.encode();
        if(supplyForks.size()==1)row["supply_fork"]=supplyForks.begin()->second;
        if(supplyForks.size()>1)for(auto& [_,site]:supplyForks)row["supply_bus"].push_back(site);
        if(!forks.empty())row["forks"]=forks;
        if(!partition.cuts.empty())row["cuts"]=partition.cuts;
        if(!partition.region.anchor.empty()){
            auto& r=partition.region;
            row["cycle_region"]={{"anchor",r.anchor},{"parts",r.parts},{"local",r.local}};
        }
        if(!partition.released.empty())row["released"]=partition.released;
        if(!partition.gathered.empty())row["gathered"]=partition.gathered;
        if(!partition.spaced.empty())row["spaced"]=partition.spaced;
        return row;
    }

    void reflectPorts(const Problem& p,FactoryState& s)const{
        if(mirrors.empty())return;
        for(int i:mirrors){
            if(i<0||i>=int(s.machines.size())||!canReflect(p.module(i)))
                throw Blocked("unsupported machine reflection");
            s.machines[i].mirrored=true;
        }
        for(auto& t:s.tracks)if(t.dir<0)for(auto& u:t.taps)if(mirrors.contains(u.machine)){
            if(!t.manifold.empty()||t.bypass!=Point{}||t.taps.size()!=1)throw Blocked("fixed fluid header");
            auto& m=s.machines[u.machine];
            auto& mod=p.module(u.machine);
            auto it=ranges::find_if(mod.sockets,[&](auto& port){
                return port.key==t.key&&m.origin+mod.face(port.slot,m.turn)==u.p;
            });
            if(it==mod.sockets.end())throw Blocked("unknown reflected port");
            u.p=m.origin+mod.face(it->slot,m.turn,true);
        }
    }
    static bool canReflect(const Module& mod){
        return mod.mirrorable&&!mod.ejection&&!mod.heatSocket&&!mod.sockets.empty()&&
               ranges::all_of(mod.pins,[](auto& pin){return pin.fluid;});
    }
    void bindHeaders(FactoryState& s)const{
        if(headers.empty())return;
        vector<int> owner(s.tracks.size(),-1);
        for(int i=0;i<int(s.circuits.size());++i)if(s.circuits[i].fluid)
            for(int t:s.circuits[i].tracks)owner[t]=i;
        set<Point> added;
        for(auto [i,j]:headers){
            if(min(i,j)<0||max(i,j)>=int(owner.size())||owner[i]<0||owner[i]!=owner[j])
                throw Blocked("separate fluid networks");
            auto& a=s.tracks[i];auto& b=s.tracks[j];
            if(a.taps.size()!=1||b.taps.size()!=1||a.bypass!=Point{}||b.bypass!=Point{})
                throw Blocked("invalid shared header");
            Point q=a.taps.front().p,r=b.taps.front().p;
            if(q==r||(q.x!=r.x&&q.y!=r.y))throw Blocked("unaligned header");
            Point step{(q.x<r.x)-(q.x>r.x),(q.y<r.y)-(q.y>r.y)};
            for(q=q+step;q!=r;q=q+step){
                if(!added.insert(q).second)throw Blocked("overlapping headers");
                a.manifold.push_back(q);
            }
        }
    }
    static bool collectable(const Problem& p,const FactoryState& s,const Circuit& c){
        return c.output>0&&!c.input&&!c.through&&!c.fluid&&!c.network&&!c.opposedOutput&&
               !p.perish.contains(c.key)&&plainStations(p,s,c.key,c.tracks)&&
               ranges::all_of(c.tracks,[&](int id){
                   auto& t=s.tracks[id];
                   return t.bus<0&&t.rate()>0&&ranges::all_of(t.taps,[](auto& u){return u.arm>=0;});
               });
    }
    // Bind a union of WHOLE collection circuits. No consumption, gates,
    // transit or startup reservoir may disappear at this cut.
    void bindCollectors(const Problem& p,FactoryState& s)const{
        if(collectors.empty())return;
        map<int,int> group;
        for(int i=0;i<int(collectors.size());++i){
            if(collectors[i].size()<2)throw Blocked("empty collector");
            for(int t:collectors[i])if(!group.emplace(t,i).second)throw Blocked("duplicate collector tap");
        }
        vector<int> first(collectors.size(),-1);
        vector<Circuit> merged;
        for(auto& c:s.circuits){
            auto it=ranges::find_if(c.tracks,[&](int t){return group.contains(t);});
            if(it==c.tracks.end()){merged.push_back(move(c));continue;}
            int index=group.at(*it);
            if(!collectable(p,s,c))throw Blocked("protected outlet");
            for(int t:c.tracks){
                auto g=group.find(t);
                if(g==group.end()||g->second!=index)throw Blocked("partial collector");
                group.erase(g);
            }
            int& root=first[index];
            if(root<0){
                root=int(merged.size());
                c.laneSupply=true;
                merged.push_back(move(c));
            }else{
                auto& a=merged[root];
                if(a.key!=c.key)throw Blocked("different outlet products");
                a.output+=c.output;
                a.tracks.insert(a.tracks.end(),c.tracks.begin(),c.tracks.end());
            }
        }
        if(!group.empty())throw Blocked("missing collector station");
        s.circuits=move(merged);
    }

    // Bind the physical contacts before allocating any serial circuit. A
    // failed single-lane order must not prevent another topology from opening.
    FactoryState stations(const Mapping& map)const{
        FactoryState s;
        s.powerPrototype=partition.powerPrototype;
        s.region=partition.region;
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
        s.directionalPipes=directionalPipes;
        reflectPorts(map.p,s);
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
        map.feeds.sizeHands(map.p,s);
        return s;
    }
    FactoryState bind(const Mapping& map,SupplyChoices* choices=nullptr,InternalStations* resolved=nullptr) const{
        auto s=stations(map);
        allocate(map.p,s,variant,map.feeds.counts,external,choices,chains,internal,resolved,network);
        bindCollectors(map.p,s);
        if(!outletPairs.empty()){
            std::map<int,int> owner;
            for(int i=0;i<int(s.circuits.size());++i)
                for(int id:s.circuits[i].tracks)owner.emplace(id,i);
            for(auto [a,b]:outletPairs){
                if(!owner.contains(a)||!owner.contains(b))throw Blocked("missing output contact");
                int i=owner.at(a),j=owner.at(b);
                if(i>j)swap(i,j);
                auto& u=s.circuits[i];auto& v=s.circuits[j];
                if(i==j||u.key!=v.key||u.outletPeer>=0||v.outletPeer>=0||
                   !collectable(map.p,s,u)||!collectable(map.p,s,v)||
                   max(u.output,v.output)>map.p.hw.lane(u.key)+eps)
                    throw Blocked("invalid outlet join");
                u.outletPeer=j;v.outletPeer=i;v.secondOutlet=true;
                u.laneSupply=v.laneSupply=true;
            }
        }
        bindHeaders(s);
        return s;
    }

    void clearTraversal(){
        directionalPipes=false;outletPairs.clear();collectors.clear();mirrors.clear();headers.clear();
        returnCut=nullptr;returnStart=nullptr;
        localCaps.clear();freshBranches.clear();
        supplyForks.clear();
        routeLeg.reset();
        routeBox.reset();
        for(auto& v:floor.poses)v.reverse.clear();
        chains.clear();
    }
    // Keep boundary allocation and the per-circuit sequence as independent
    // choices. Reversing a row must not move its demand to a different inlet.
    FactoryState plan(const Mapping& map,mt19937& rng,int noise,SupplyChoices* choices=nullptr,
              const Arrangement* sameSite=nullptr){
        clearTraversal();
        InternalStations resolved;
        auto s=bind(map,choices,&resolved);
        internal.merge(resolved);
        ParentOrders parent;
        if(sameSite){
            for(auto& path:sameSite->chains)parent.byFirst.emplace(ranges::min(path),&path);
            for(int i=0,id=0;i<int(map.banks.size());++i){
                for(int j:sameSite->floor.poses[i].reverse)parent.reversed.insert(id+j);
                id+=int(map.banks[i].tracks.size());
            }
        }
        schedule(map.p,s,rng,noise,choices,parent);
        if(choices)proposeGroups(map.p,s,internal,*choices);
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
        // Retain the complete traversal even when its preferred sockets
        // fail. Sibling traversals still need their own port assignments.
        if(choices&&!choices->pendingOrders.empty()){
            // The first structural order is a candidate too. Rebind it
            // jointly before accepting it or continuing with its siblings.
            s=bind(map);
        }
        assignPorts(map.p,s,expedited);
        return s;
    }

    void prepare(const Mapping& map,Trial& trial,int version,const fcc::logistics::Transport* pinned=nullptr)const{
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
        s.localCaps=localCaps;
        for(auto& key:localCaps)
            require(map.p.retention.contains(key)&&returns::competing(map.p.retention.at(key)),
                    "invalid local pickup policy");
        if(returnCut.is_null()&&freshBranches.empty())bindOrder(map.p,s,pinned);
        else{
            // The parent order indexes the unsplit mapping. A signed replay
            // must also bind every visit in the expanded physical graph.
            bindOrder(map.p,s,nullptr);
            for(auto& key:freshBranches)returns::branchFresh(map.p,s,key);
            if(!returnCut.is_null())returns::apply(map,s,returnCut);
            if(pinned){
                LayoutDecision expanded;
                for(auto& c:s.circuits)expanded.chains.push_back(c.tracks);
                expanded.bindOrder(map.p,s,pinned);
            }
        }
        if(!returnStart.is_null()){
            string key=returnStart.at("material");
            int seed=returnStart.at("seed");
            auto order=returnStart.at("priority").get<vector<int>>();
            auto group=returns::isolate(map.p,s,key);
            require(returnCut.is_null()&&group&&ranges::find(order,seed)!=order.end()&&
                    seed>=0&&seed<int(s.machines.size()),"invalid return launch");
            s.seedDestinations.emplace(key,seed);
            s.pickupPriority.emplace(key,move(order));
        }
        set<string> editable;
        for(auto& [key,margin]:TransportSearch::margins(map.p,map.banks))
            if(margin.open())editable.insert(key);
        trial.topology=TransportSearch::capture(map.p,s,move(editable),nullptr,supplyForks);
        bindDestinations(map.p,s,&trial.topology->graph);
        // The supply order is final here, before collisions, pathfinding
        // and power. Only the head of a productive return segment is primed.
        if(auto heads=chargeHeads(map.p,s);!heads.empty()){
            for(int i=0;i<int(map.banks.size());++i){
                auto& b=map.banks[i];
                for(auto& site:b.charges)if(heads.erase({site.machine,site.key})){
                    int first=int(s.assets.size());
                    for(auto& a:site.equipment){
                        s.assets.push_back(b.placed(map.p,a,floor.poses[i]));
                        s.assets.back().bank=i;
                    }
                    s.charges.push_back({site.machine,first,first+1,first+2,site.count,site.key});
                }
            }
            require(heads.empty(),"missing startup site");
        }
        assignPorts(map.p,s,expedited);
        s.shipments=solve_static({map.p,s}).shipments;
    }

    void finish(const Problem& p,Trial& trial,SearchWork* work=nullptr)const{
        if(trial.s.pools.empty()||grid==GridPolicy::Reserve)return installServices(p,trial,work);
        Trial original=trial;
        try{
            installServices(p,trial,work);
        }catch(const Blocked& failure){
            if(failure.controlSites.empty()&&string_view(failure.what())!="reserve signal reach")throw;
            // A pole touching every pin is sufficient for local access,
            // not necessary. Retry from the same unrated physical state.
            trial=move(original);
            trial.s.routeSignals=true;
            installServices(p,trial,work);
        }
    }
    void installServices(const Problem& p,Trial& trial,SearchWork* work)const{
        auto& s=trial.s;
        s.pacedConsumers.clear();
        if(paceCompetition){
            if(!p.quota||(p.signalMode!="auto"&&p.signalMode!="strong"))
                throw Blocked(Conflict::Controls,"competition pacing not permitted");
            s.pacedConsumers=ServicePressure::inspect(p,s).consumers;
        }
        s.controls=machineControls(p,s);
        // Access clearances are needed while routing. A terminal's empty
        // continuation is available for poles once all belt paths are fixed.
        Timer sizing(work?&work->equipment:nullptr);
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
        if(grid==GridPolicy::Cover){
            trial.grid.shifted=openPowerSites(p,s,occupied);
            if(trial.grid.shifted)reindexNetwork(s);
        }
        int original=installedBill(p,s);
        trial.originalGrades.clear();
        trial.sizing=sizeEquipment(p,s,batchInputs,expedited,partition.sites,&trial.originalGrades);
        evaluateFreshness(p,s);
        require(original-installedBill(p,s)==trial.sizing.saving,"equipment bill mismatch");
        sizing.stop();
        Timer wiring(work?&work->power:nullptr);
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
        // A second construction order: give the grid the actual
        // protection loads. finishSite still covers late poles and logic.
        if(s.jointServices&&p.lightning&&grid!=GridPolicy::Reserve)
            coverSite(p,s,occupied,true);
        bool joint=grid==GridPolicy::Cover&&(!p.feeds.empty()||p.quota||!p.reserves.empty()||!s.controls.empty());
        if(joint){
            Board sites=occupied;
            int side=p.hw.supply(s.powerPrototype).front().size;
            for(int y=0;y<side;++y)for(int x=0;x<side;++x)
                sites.wall.at(sites.index(s.anchor+Point{x,y}))=1;
            auto first=s.assets.size();
            placeMachineControls(p,s,sites,true);
            placeFeedMeters(p,s,sites,true);
            for(size_t i=first;i<s.assets.size();++i){
                auto& a=s.assets[i];
                occupied.claim(a.p,int(i));
                if(p.hw.twoTiles(a.name))occupied.claim(secondCell(a.p,a.dir),int(i));
            }
            trial.wires=power(p,s,occupied,trial.grid,grid,pruneGrid,meterRelays(p,s));
        }else{
            if(grid!=GridPolicy::Reserve)trial.wires=power(p,s,occupied,trial.grid,grid,pruneGrid);
            placeMachineControls(p,s,occupied,false);
            placeFeedMeters(p,s,occupied,false);
        }
        routeStockLoops({p,s,occupied,{},trial.grid},trial.wires);
        s.meterWires=feedWires({p,s,occupied,{},trial.grid},trial.wires);
        finishSite(p,trial,occupied);
        PowerGrid{p,s,occupied,{},trial.grid}.sizePoles(trial.wires,trial.sizing);
        trial.value=score(p,s);
    }
    // Try a bounded set of prioritized leaves on the unchanged physical
    // design. A rejected proposal never mutates the baseline. Replay uses
    // only the recorded sites and does not repeat the candidate search.
    void branch(const Problem& p,Trial raw,Trial& selected,LocalFrontier* local,LocalFrontier* alternative,
                ChannelWork* work,ForkReport* inherited=nullptr)const{
        auto fixed=move(selected.forks.sites);
        ForkReport report;
        report.serial=selected.value.bill;
        const bool replay=!fixed.empty();
        // Inherited sites are fixed for this probe, but remain optional
        // for its serial parent. Only an explicit replay is mandatory.
        auto auditEdit=[&](const Trial& t,const vector<ForkSite>& edit){
            if(inherited)return inherited->validate(false,fixed,[&]{return check(p,t);});
            return report.validate(replay,edit,[&]{return check(p,t);});
        };
        require(replay||local,"splitter search needs a local frontier");
        require(fixed.size()<=raw.s.tracks.size(),"too many splitter decisions");
        if(local)compactEntry(p,selected);
        auto serial=check(p,selected);
        if(local&&!replay)local->remember(selected,serial);
        auto parentRating=[&](const Trial& t,const J& metrics){
            auto v=local->cfg.candidate(t.value,metrics);
            if(metrics.at("topology").contains("timing"))Finalists::project(v);
            return v;
        };
        auto parent=local?parentRating(selected,serial):fcc::economy::Candidate{};
        auto keep=[&](LocalFrontier& choices,Trial& t,const J& metrics,const vector<ForkSite>& sites,int retained){
            t.forks=report;t.forks.retained=retained;
            t.forks.sites.insert(t.forks.sites.end(),sites.begin(),sites.end());
            choices.offer(move(t),metrics);
        };
        auto improves=[&](const Trial& t,const J& metrics){
            if(t.value.bodyArea>local->limit)return false;
            auto v=parentRating(t,metrics);
            if(!v.serviceAtMost(parent))return false;
            if(fcc::economy::dominates(v.body,v.effort,parent.body,parent.effort))return true;
            return v.body==parent.body&&v.effort==parent.effort&&
                   (!parent.serviceAtMost(v)||(metrics.at("topology").contains("timing")&&v.tieBreak()<parent.tieBreak()));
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
            ForkQueue::visit(p,raw.s,raw.routed,cuts,singles-report.probes,request,
                             [&](const BranchWindow& window,const ForkSite& site){
                ++report.probes;
                Trial routed=raw;
                window.apply(site,routed.s,routed.routed,work);
                Trial evaluated=routed;
                finish(p,evaluated);
                if(local)compactEntry(p,evaluated);
                auto audit=auditEdit(evaluated,{site});
                if(!audit)return;
                auto& metrics=*audit;
                ++report.legal;
                int retained=int(count(window.removed.begin(),window.removed.end(),false));
                if(!replay&&!improves(evaluated,metrics)){
                    keep(*local,evaluated,metrics,{site},retained);
                    return;
                }
                if(local&&!replay){
                    // A later improvement can replace this
                    // prefix before the local walk terminates.
                    evaluated.forks.sites=report.sites;
                    evaluated.forks.sites.push_back(site);
                    local->remember(evaluated,metrics);
                }
                if(local)parent=parentRating(evaluated,metrics);
                best=site;
                report.retained=retained;
                next=move(routed);
                selected=move(evaluated);
            });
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
                        window.apply(sites,candidate.s,candidate.routed,work);
                        // Only paired rows own an optional output column.
                        // Free placements must keep their recorded outline.
                        if((alternative&&!replay)||sites.front().closeEdge){
                            bool closed=closeTurnColumn(p,candidate.s,candidate.routed);
                            if(replay&&!closed)throw Blocked("invalid closed edge");
                            sites.front().closeEdge=closed;
                        }
                        finish(p,candidate);
                        if(local)compactEntry(p,candidate);
                        auto audit=auditEdit(candidate,sites);
                        if(!audit)return;
                        auto& metrics=*audit;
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

    void reserve(const Problem& p,FactoryState& s,Board& b,ExitConflicts& exits)const{
        if(sharedTower)shareTowerSite(p,s,*sharedTower);
        if(alignInlet){
            auto first=ranges::min_element(s.circuits,{},[](auto& c){return c.input?laneAt(c.boundary,c.inward):INT_MAX;});
            require(first!=s.circuits.end()&&first->input,"missing inlet");
            first->boundary=s.edge(first->inward,1);
        }
        try{
            if(!supplyForks.empty())reserveBranches(p,s,b,supplyForks,exits);
            else b.reserve(p,s,&exits);
            if(s.network&&!exits.pendingOutlets())reserveNetwork(s,b);
        }catch(const OccupiedTile& e){
            exits.tile=e.clash;
            throw;
        }
    }

    // A reservation can expose a different exterior. The search may
    // retain it without routing it in this visit. Replay always finishes.
    bool realize(const Problem& p,Trial& trial,RouteFeedback& feedback,SearchWork* work=nullptr,
                 bool explore=false,LocalFrontier* local=nullptr,LocalFrontier* alternative=nullptr,
                 const vector<ForkSite>* inherited=nullptr,bool deferOutlets=false,
                 const FacilityBid& bid={},ChannelWork* replayWork=nullptr)const{
        auto& s=trial.s;
        s.jointServices=jointServices;
        trial.grid.excluded=avoidPoles;
        Board b(p,s);
        feedback.exits.deferOutlets=deferOutlets;
        reserve(p,s,b,feedback.exits);
        if(feedback.exits.pendingOutlets())return false;
        // Give heat and material routes both construction orders. A dry
        // logistics ring can otherwise isolate an interior machine.
        if(p.heat&&p.heat->cold&&grid!=GridPolicy::Cover)
            heating::route(p,s,b,true);
        if(grid==GridPolicy::Reserve){
            Timer wiring(work?&work->power:nullptr);
            trial.wires=power(p,s,b,trial.grid,grid,pruneGrid);
        }
        if(routeBox){
            auto [lo,hi]=*routeBox;
            for(int y=0;y<s.height;++y)for(int x=0;x<s.width;++x)
                if(x<lo.x||x>=hi.x||y<lo.y||y>=hi.y)b.wall[b.index({x,y})]=1;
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
                    if(leg<originalRoute){
                        if(proposal.value.bodyArea<=local->limit)
                            local->independent.push_back({proposal.value,move(metrics),LocalFrontier::edits(proposal)});
                    }else local->offer(move(proposal),metrics);
                }
            }catch(const Blocked&){return ChannelQuote{};}
            return quote;
        };
        PriceInstallation facilities;
        if(bid)facilities=[&](FactoryState&& staged,Routing&& routes,int leg){
            Trial next;
            next.s=move(staged);next.grid=trial.grid;next.wires=trial.wires;
            next.routed=move(routes);
            finish(p,next);
            if(!next.powerEntry)compactEntry(p,next);
            return bid(p,next,leg);
        };
        trial.routed=route(p,s,b,feedback,52,effort,work,price,supplyForks,facilities,replayWork);
        if(routeLeg){
            if(!exact)throw Blocked("unavailable route decision");
            trial=move(*exact);
            return true;
        }
        optional<Trial> raw;
        if(inherited||!trial.forks.sites.empty()||(network.empty()&&supplyForks.empty()&&explore&&!p.hw.splitters.empty()&&
           ranges::any_of(s.circuits,[&](auto& c){
               return !c.fluid&&c.tracks.size()+int(c.continues())>(c.input?1u:2u)&&
                   (!c.output||ranges::any_of(c.tracks,[&](int id){return s.tracks[id].rate()<0;}));
           })))
            raw=trial;
        finish(p,trial,work);
        const auto& q=trial.routed.exchange;
        require(q.after<0||q.after==trial.value.bill,"quoted route bill mismatch");
        if(raw){
            Timer branchTime(work?&work->detail:nullptr);
            auto* counter=work?&work->channels.work:nullptr;
            if(inherited){
                // A site trim translates the installed takeoffs. Test that
                // one measured topology against the same serial route.
                // A blocked takeoff cannot invalidate the serial candidate.
                auto inheritedTrial=trial;
                inheritedTrial.forks.sites=*inherited;
                try{
                    ++trial.forks.probes;
                    trial.forks.serial=trial.value.bill;
                    branch(p,move(*raw),inheritedTrial,nullptr,nullptr,counter,&trial.forks);
                    compactEntry(p,inheritedTrial);
                    if(auto metrics=trial.forks.validate(false,*inherited,[&]{return check(p,inheritedTrial);})){
                        ++trial.forks.legal;
                        local->offer(move(inheritedTrial),*metrics);
                    }
                }catch(const Blocked&){}
            }else branch(p,move(*raw),trial,local,alternative,counter);
        }
        return true;
    }
};

template<class Emit>
J replayFit(const Problem& p,const J& placement,const fcc::logistics::Transport* pinned,Emit emit,
            const FacilityBid& bid={},ChannelWork* replayWork=nullptr){
    Arrangement d;
    d.depth=placement.at("depth");d.variant=placement.at("variant");d.effort=placement.at("effort");
    d.gap=placement.at("gap");d.opposed=placement.at("opposed");
    if(placement.contains("grid"))
        d.grid=placement.at("grid")=="cover"?GridPolicy::Cover:GridPolicy::Reserve;
    d.directionalPipes=placement.value("directional_pipes",false);
    d.outletPairs=placement.value("outlet_pairs",vector<pair<int,int>>{});
    d.collectors=placement.value("collectors",vector<vector<int>>{});
    d.mirrors=placement.value("mirrors",set<int>{});
    d.headers=placement.value("headers",vector<pair<int,int>>{});
    d.jointServices=placement.value("joint_services",false);
    d.localCaps=placement.value("local_caps",set<string>{});
    d.freshBranches=placement.value("fresh_branches",set<string>{});
    if(placement.contains("return_start"))d.returnStart=placement.at("return_start");
    if(placement.contains("return_cut"))d.returnCut=placement.at("return_cut");
    d.exchange=placement.value("exchange",false);
    if(placement.contains("shared_tower")){
        auto& site=placement.at("shared_tower");
        require(p.optimizeBeacons&&site.is_array()&&site.size()==4&&
                ranges::all_of(site,[](const J& v){return v.is_number_integer();}),"invalid shared tower");
        d.sharedTower=site.get<SharedTower>();
    }
    if(placement.contains("route_leg")){
        require(placement.at("route_leg").is_number_integer(),"invalid route leg");
        d.routeLeg=placement.at("route_leg").get<int>();
    }
    d.batchInputs=placement.value("batch_inputs",false);
    d.expedited=placement.value("expedited",set<string>{});
    for(auto& key:d.expedited)require(p.perish.contains(key)||
        (p.retention.contains(key)&&returns::divisible(p,key,p.retention.at(key)))||
        (p.stochastic&&p.boundary.contains(key)&&
        ranges::any_of(p.modules,[&](auto& mod){return ranges::any_of(mod.pins,[&](auto& pin){
            return !pin.fluid&&pin.key==key;
        });})),"invalid timed material");
    d.pruneGrid=placement.value("prune_grid",false);
    d.paceCompetition=placement.value("pace_competition",false);
    d.alignInlet=placement.value("align_inlet",false);
    d.chains=placement.at("chains").get<vector<vector<int>>>();
    d.external=placement.value("external_stations",ExternalStations{});
    d.internal=placement.value("internal_stations",InternalStations{});
    auto addSite=[&](const J& raw){
        auto v=raw.get<ForkSite>();
        require(!v.reverse&&v.release<0&&v.together==1&&!placement.contains("forks")&&
                v.count>0&&d.supplyForks.emplace(v.index(),v).second,"invalid initial fork");
    };
    if(placement.contains("supply_fork"))addSite(placement.at("supply_fork"));
    if(placement.contains("supply_bus")){
        auto& bus=placement.at("supply_bus");
        require(bus.is_array()&&bus.size()>1&&d.supplyForks.empty(),"invalid supply bus");
        for(auto& site:bus)addSite(site);
    }
    d.partition.balanced=placement.value("balanced",false);
    d.partition.beaconRows=placement.value("beacon_rows",false);
    d.partition.fluidRows=placement.value("fluid_rows",false);
    d.partition.thermalRows=placement.value("thermal_rows",false);
    require(!d.partition.thermalRows||(p.heat&&p.heat->cold),"thermal aisles require a cold surface");
    d.partition.headerInlet=placement.value("header_inlet",false);
    d.partition.transfers=placement.value("transfers",map<int,string>{});
    d.partition.offsets=placement.value("direct_offsets",map<int,DirectOffset>{});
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
    d.partition.supplyTails=placement.value("supply_tails",false);
    d.partition.partial=placement.value("partial_direct",false);
    if(placement.contains("direct_edges"))
        d.partition.handoffs=placement.at("direct_edges").get<set<Handoff>>();
    d.partition.directOrder=placement.value("direct_order",SiteChoices{});
    d.partition.sites=placement.value("local_sites",SiteChoices{});
    if(placement.contains("direct_focus")){
        auto& v=placement.at("direct_focus");
        d.partition.directSink=v.at(0);d.partition.directKey=v.at(1);
        require(v.at(0).is_number_integer()&&d.partition.directSink>=0&&
                d.partition.directSink<int(p.owner.size())&&!d.partition.directKey.empty(),"invalid direct receiver");
    }
    if(placement.contains("inlet_counts")){
        auto& v=placement.at("inlet_counts");
        require(v.is_object()&&v.size()<=p.boundary.size(),"invalid inlet counts");
        for(auto& [key,n]:v.items()){
            require(n.is_number_integer()&&n>1&&n<=gridLimit,"invalid inlet count");
            d.partition.inlets[key]=n;
        }
    }
    if(placement.contains("inlet_order")){
        auto& v=placement.at("inlet_order");
        d.partition.feedKey=v.at(0);
        require(v.at(1).is_array()&&v.at(1).size()<=p.owner.size()&&
                ranges::all_of(v.at(1),[](const J& i){return i.is_number_integer();}),"invalid inlet order");
        d.partition.feedOrder=v.at(1).get<vector<int>>();
    }
    d.partition.cuts=placement.value("cuts",set<int>{});
    if(placement.contains("cycle_region")){
        auto& r=placement.at("cycle_region");
        auto& v=d.partition.region;
        v={r.at("anchor").get<string>(),r.at("parts").get<int>(),r.at("local").get<set<string>>()};
        require(p.loops.contains(v.anchor)&&p.domain(v).admits(v),"invalid circulation partition");
    }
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
            d.gap>=0&&d.gap<=2&&
            f.width>=3&&f.height>=3&&1LL*f.width*f.height<=300000,"invalid bounded site");
    if(placement.contains("route_box")){
        auto& box=placement.at("route_box");
        require(box.is_array()&&box.size()==4&&ranges::all_of(box,[](const J& v){return v.is_number_integer();}),
                "invalid routing box");
        Bounds b{{box.at(0),box.at(1)},{box.at(2),box.at(3)}};
        require(b.lo.x>=0&&b.lo.x<b.hi.x&&b.hi.x<=f.width&&
                b.lo.y>=0&&b.lo.y<b.hi.y&&b.hi.y<=f.height,"invalid routing box");
        d.routeBox=b;
    }
    if(placement.contains("avoid_poles")){
        auto& sites=placement.at("avoid_poles");
        require(sites.is_array()&&sites.size()<=size_t(f.area()),"invalid pole exclusions");
        for(auto& site:sites){
            require(site.is_array()&&site.size()==2&&site.at(0).is_number_integer()&&site.at(1).is_number_integer(),
                    "invalid pole exclusion");
            Point q{site.at(0),site.at(1)};
            require(q.x>=0&&q.y>=0&&q.x<f.width&&q.y<f.height&&d.avoidPoles.insert(q).second,
                    "invalid pole exclusion");
        }
    }
    for(auto& v:placement.at("poses"))
        f.poses.push_back({{v.at(0),v.at(1)},v.at(2),v.at(3).get<set<int>>()});
    Trial t;
    if(placement.contains("forks"))t.forks.sites=placement.at("forks").get<vector<ForkSite>>();
    if(placement.contains("network"))d.network=PortPlan::read(placement.at("network"),f.area());
    require(d.network.empty()||t.forks.sites.empty(),"inconsistent post-route edits");
    auto exact=d.decisions(t.forks.sites);
    if(placement.contains("power_entry"))exact["power_entry"]=placement.at("power_entry");
    if(placement.contains("service_grades"))exact["service_grades"]=placement.at("service_grades");
    if(placement.value("meter_refill",false))exact["meter_refill"]=true;
    map<string,bool> expansion;
    if(placement.contains("expansion")){
        expansion=placement.at("expansion").get<map<string,bool>>();
        require(!expansion.empty(),"empty expansion decision");
        for(auto& [key,_]:expansion)
            require(d.localCaps.contains(key)&&d.freshBranches.contains(key),"missing independent supply");
        exact["expansion"]=expansion;
    }
    require(exact==placement,"unknown physical decisions");
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    require(m.transfers==d.partition.transfers,"inconsistent transfer decisions");
    require(m.offsets==d.partition.offsets,"inconsistent direct contacts");
    require(m.faces==d.partition.faces,"inconsistent machine face decisions");
    require(m.siteDomain.used==d.partition.sites,"inconsistent site decisions");
    RouteFeedback feedback;
    d.prepare(m,t,0,pinned);
    d.realize(m.p,t,feedback,nullptr,false,nullptr,nullptr,nullptr,false,bid,replayWork);
    compactEntry(m.p,t,&placement);
    if(placement.contains("service_grades")){
        auto edits=serviceGrades(m.p,t.s);
        require(gradePlan(m.p,t,placement.at("service_grades"),edits),"missing service grade decision");
    }
    t.s.expansion=move(expansion);
    t.s.meterRefill=placement.value("meter_refill",false);
    return emit(m.p,t);
}

}
