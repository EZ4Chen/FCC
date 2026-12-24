#pragma once
#include <fcc/language.hpp>
#include "search/arrangement.hpp"

namespace physical {

// Two parallel strings of machines can share a straight collector.
// Local mouths mix ingredients at each edge. Assigned interfaces use
// separate belts that visit both rows. A second stage takes its intermediate
// directly and draws the common ingredient next to the collector.
struct PairedRows {
    const Problem& p;
    Netlist graph;
    string primary,shared,product;
    int pairs=0,inletTier=0,outletTier=0,sharedTier=0;
    // Distances from the outer belt towards the shared collector. The
    // local mixer needs two underground mouths, a marker and a crossing.
    static constexpr int mixDepth=4;
    Point source{},sink{};
    int pitch=0,handoff=0,discharge=0;
    bool direct=false,wrapPrimary=false;

    bool routed()const{return p.centralized||!p.entries.empty();}
    explicit PairedRows(const Problem& problem):p(problem),graph(p){
        if(!routed()&&p.hw.marker.empty())return;
        if(p.inventory||p.quota||!p.surplus.empty()||graph.rows.size()!=1||p.productDir()!=1)return;
        auto& row=graph.rows[0];
        if(row.coupled())return;
        int n=int(row.devices.size());
        if(n<2||n%2||n/2>p.limit)return;
        direct=!row.suppliers.empty();
        auto& sources=direct?row.suppliers:row.devices;
        auto& first=p.module(sources.front());
        auto& last=p.module(row.devices.front());
        if(first.pins.size()!=3||last.pins.size()!=3||
           first.count!=n||last.count!=n)return;
        for(auto& m:p.modules)if(!Netlist::plainItemFlow(p,m))return;
        source=first.extent(0);sink=last.extent(0);
        // Independent long and short hands need two base tiles and two
        // target depths. A single mixed pickup only needs one of each.
        if(!p.hw.limit(1)||(routed()&&(source.x<2||source.y<2))||
           (direct&&(sink.x<2||sink.y<2||!p.hw.limit(2))))return;
        pitch=max({2,source.x,sink.x}); // two distinct taps on the collector
        handoff=2+source.y;
        discharge=handoff+(direct?1+sink.y:0);
        if(!routed()&&discharge<mixDepth)return; // mirrored mixers would overlap
        for(auto& a:first.pins)if(a.amount<0){
            if((direct&&ranges::any_of(last.pins,[&](auto& x){return x.amount<0&&x.key==a.key;}))||
               (!direct&&a.slot==1))shared=a.key;
            else primary=a.key;
        }
        for(auto& a:last.pins)if(a.amount>0)product=a.key;
        if(shared.empty()||primary.empty()||product.empty()||shared==primary||
           p.boundary.at(primary)<=0||p.boundary.at(shared)<=0)return;
        if(routed()&&!direct&&p.boundary.at(primary)/p.hw.layers(primary)<p.boundary.at(shared)/p.hw.layers(shared))
            swap(primary,shared);
        double produced=-p.boundary.at(product);
        outletTier=p.hw.tier(product,produced,true);
        if(produced<=0||outletTier>p.hw.count())return;
        double cap=p.hw.capacity(primary,p.maxTier,true);
        if(routed()){
            if(!p.hw.limit(2))return;
            double q=p.boundary.at(primary);
            if(q<=0||q>2*cap+eps||p.boundary.at(shared)<=0||p.boundary.at(shared)>p.hw.capacity(shared,p.maxTier,true)+eps)return;
            wrapPrimary=q<=cap+eps;
            inletTier=p.hw.tier(primary,wrapPrimary?q:q/2,true);
            sharedTier=p.hw.tier(shared,p.boundary.at(shared),true);
        }else{
            for(auto& a:first.pins)if(a.amount<0)
                inletTier=max(inletTier,p.hw.tier(a.key,-a.amount*first.crafts,true));
            if(inletTier>p.hw.count())return;
            if(direct){
                double q=0;
                for(int id:row.devices)q-=graph.rate(p,id,shared);
                sharedTier=p.hw.tier(shared,q,true);
                if(sharedTier>p.maxTier)return;
            }
        }
        pairs=n/2;
    }

    J decisions(int tier,int phase,bool spaced,bool prune,const vector<ForkSite>& forks,
                const string& prototype)const{
        J d={{"paired_rows",true},{"tier",tier},{"phase",phase},{"poses",J::array({{pairs,phase}})}};
        if(!prototype.empty())d["power_prototype"]=prototype;
        if(!forks.empty())d["forks"]=forks;
        if(spaced)d["service_strips"]=true;
        if(prune)d["prune_grid"]=true;
        return d;
    }

    void build(int tier,int phase,int version,bool spaced,bool prune,Trial& trial,RouteFeedback& feedback,SearchWork* work=nullptr,
               LocalFrontier* local=nullptr,LocalFrontier* alternative=nullptr)const{
        Timer placing(work?&work->placement:nullptr);
        require(pairs>0&&inletTier<=tier&&tier<=p.hw.count()&&phase>=0&&phase<2,
                "invalid opposed row contract");
        // Two phases may build at the same time. DirectSites populates its
        // option table lazily, so each trial owns that table.
        DirectSites sites{p};
        auto& row=graph.rows[0];
        auto& s=trial.s;
        SupplySpacing spacing(p.hw,pitch,pairs,s.powerPrototype);
        auto offset=[&](int j){return spaced?spacing.offset(j):0;};
        bool assigned=routed();
        require(!assigned||tier==inletTier,"invalid inlet tier");
        require(assigned||(trial.forks.sites.empty()&&!trial.routeLeg),"invalid mixed belt decision");
        // The inlet turn occupies the first pickup square of a local row.
        int left=assigned?6:3+int(source.x==1);
        int right=left+pitch*pairs+offset(pairs-1);
        int pad=assigned&&(p.entry(shared).dir%2==0||p.entry(primary).dir%2==0)?1:0;
        int inset=int(assigned)+pad;
        int firstLane=inset+discharge+1;
        s.version=version;
        s.width=right+(assigned?1+int(wrapPrimary):0);
        s.height=2*firstLane+1+int(direct);
        if(!fcc::geometry::fits(s.width,s.height))throw Blocked("body area");
        s.anchor=assigned?Point{}:Point{1,0};
        s.machines.resize(p.owner.size());
        auto track=[&](const string& key,int level,int d){
            int i=int(s.tracks.size());
            s.tracks.push_back({key,0,d,level,{}});
            return i;
        };
        auto belt=[&](Circuit& c,Point q,int dir,int kind=0){
            auto name=p.hw.belts.at(c.tier).type(kind);
            c.path.push_back(s.add(q,name,dir,kind,c.key));
        };
        auto inlet=[&](vector<int> ids,Point start,int dir)->Circuit&{
            auto& t=s.tracks[ids.front()];
            double q=0;
            for(int id:ids)q-=s.tracks[id].rate();
            int span=dir==1?2:mixDepth-1;
            int level=p.hw.tier(t.key,q,true);
            int ceiling=min(p.maxTier,t.tier);
            if(level>ceiling)throw Blocked(Conflict::Capacity,"boundary belt capacity",-1,t.key);
            // Only this mouth needs a tunnel. An open surface grade
            // elsewhere in the player's catalog cannot veto the layout.
            while(level<=ceiling&&p.hw.belts[level].span<span)++level;
            if(level>ceiling)throw Blocked("short inlet tunnel");
            auto& c=s.circuits.emplace_back(Circuit{t.key,false,level,move(ids),q,0,start,{}});
            c.inward=dir;
            c.span=span;
            c.marker=s.add(start+delta[dir]*(c.span-1),p.hw.marker,dir,0,t.key);
            belt(c,start,dir,1);belt(c,start+delta[dir]*c.span,dir,2);
            return c;
        };
        int collector=track(product,outletTier,1);
        int fuel=direct?track(shared,sharedTier,assigned?3:1):-1;
        int center=firstLane+int(direct&&assigned);
        int middle=center+(assigned?-1:1);
        array<int,2> outer{},inner{};
        for(int side=0;side<2;side++){
            int dir=side?2:0;
            auto y=[&](int a){a+=inset;return side?s.height-1-a:a;};
            auto origin=[&](int depth,Point extent){return y(depth)-side*(extent.y-1);};
            int a=outer[side]=track(primary,tier,assigned?(side&&wrapPrimary?3:1):dir);
            int b=inner[side]=track(shared,assigned?sharedTier:tier,assigned?(side&&!direct?3:1):dir);
            auto& main=s.tracks[a];auto& aux=s.tracks[b];
            if(!assigned){
                main.mate=b;aux.mate=a;
                main.entry=1;main.feed={0,y(mixDepth)};
                aux.entry=3;aux.feed={2,y(mixDepth)};
            }
            for(int j=0;j<pairs;j++){
                int index=j+side*pairs;
                int id=row.devices[index],src=direct?row.suppliers[index]:id;
                int x=left+pitch*j+offset(j);
                if(sink.x==1)x+=phase^side; // stagger single-tile faces
                int u=x+(j||assigned?phase:1)*(source.x-1);
                int v=x+(phase^side)*(sink.x-1);
                s.machines[src]={{x,origin(2,source)},0,graph.load[src]};
                double q=graph.rate(p,src,primary),r=graph.rate(p,src,shared);
                if(assigned){
                    int f=2*x+source.x-1-u;
                    int take=s.addArm({u,y(1)},p.hw.pick(primary,q,2),dir,primary);
                    int other=s.addArm({f,y(1)},p.hw.pick(shared,r,1),dir,shared);
                    main.taps.push_back({src,{u,y(-1)},q,take});
                    aux.taps.push_back({src,{f,y(0)},r,other});
                }else{
                    auto pick=Asset::sharedPickup(p.hw,1,primary,q,shared,r,tier);
                    if(!pick.arm)throw Blocked(Conflict::Capacity,"shared inserter capacity",-1,primary);
                    int arm=s.addArm({u,y(1)},pick,dir,primary);
                    main.taps.push_back({src,{u,y(0)},q,arm});
                    aux.taps.push_back({src,{u,y(0)},r,arm});
                }
                if(direct){
                    s.machines[id]={{x,origin(handoff+1,sink)},0,graph.load[id]};
                    auto& edge=row.edges.at(index);
                    Point base{u,y(handoff)};
                    auto* arm=sites.at(edge,s.machines[src].origin,s.machines[id].origin,base);
                    if(!arm)throw Blocked(Conflict::Interface,"unreachable paired handoff",-1,row.via);
                    s.direct.push_back({edge,int(s.assets.size())});
                    auto& installed=s.assets.emplace_back(*arm);
                    installed.p=base;installed.net=row.via;
                    int f=2*x+sink.x-1-v;
                    int take=s.addArm({f,y(discharge)},p.hw.pick(shared,graph.rate(p,id,shared),abs(y(discharge)-middle)),2-dir,shared);
                    s.tracks[fuel].taps.push_back({id,{f,middle},graph.rate(p,id,shared),take});
                }
                auto type=p.hw.pick(product,graph.rate(p,id,product),abs(y(discharge)-center));
                int drop=s.addArm({v,y(discharge)},type,dir,product);
                s.tracks[collector].taps.push_back({id,{v,center},graph.rate(p,id,product),drop});
            }
            if(assigned)continue;
            // The assembled belt crosses *over* the second entrance,
            // using the other surface square above that tunnel for its label.
            inlet({a},{0,y(0)},2-dir);int first=int(s.circuits.size())-1;
            auto& c=s.circuits[first];
            belt(c,main.feed,1);
            auto common=[&](Point q,int d){
                c.path.push_back(s.add(q,p.hw.belts.at(tier).name,d,0,c.key));
            };
            for(int j=mixDepth;j>1;j--)common({1,y(j)},dir);
            common({1,y(1)},1);common({2,y(1)},1);common({3,y(1)},dir);
            for(int x=3;x<s.width;x++)common({x,y(0)},1);
            inlet({b},{2,y(0)},2-dir);
            auto& second=s.circuits.back();
            belt(second,aux.feed,3);
            auto& path=s.circuits[first].path;
            second.path.insert(second.path.end(),path.begin()+3,path.end());
        }
        stackDeposits(p,s);
        auto laneOrder=[](const Tap& a){return a.p.x;};
        if(direct)ranges::sort(s.tracks[fuel].taps,{},laneOrder);
        if(assigned){
            // Rows supply taps only. Use the same boundary assignment, global
            // router, and power closure as every other free placement.
            auto feed=[&](vector<int> ids){
                auto& t=s.tracks[ids.front()];
                double q=0;
                for(int id:ids)q-=s.tracks[id].rate();
                int level=p.hw.tier(t.key,q,true);
                if(level>p.maxTier)throw Blocked(Conflict::Capacity,"boundary belt capacity",-1,t.key);
                s.circuits.push_back({t.key,false,level,move(ids),q,0,{},{}});
            };
            for(auto& t:s.tracks)if(t.dir==3)ranges::reverse(t.taps);
            if(wrapPrimary)feed({outer[0],outer[1]});
            else for(int id:outer)feed({id});
            if(p.entry(shared).dir==0&&direct)swap(inner[0],inner[1]);
            if(direct)feed({inner[0],fuel,inner[1]});
            else feed({inner[0],inner[1]});
            auto& output=s.tracks[collector];
            ranges::sort(output.taps,{},laneOrder);
            auto& c=s.circuits.emplace_back(Circuit{product,false,output.tier,{collector},0,output.rate(),{},{}});
            c.opposedOutput=true;
            boundaryTargets(p,s,false);
            assignPorts(p,s);
            s.shipments=solve_static({p,s}).shipments;
            Arrangement layout;
            layout.grid=spaced?GridPolicy::Cover:GridPolicy::Local;
            layout.pruneGrid=prune;
            layout.exchange=true;
            layout.routeLeg=trial.routeLeg;
            placing.stop();
            layout.realize(p,trial,feedback,work,local!=nullptr,local,alternative);
            for(int i:s.circuits.back().path)if(s.assets[i].dir!=1||s.assets[i].kind!=0)
                throw Blocked("bent opposed output");
            return;
        }else if(direct){
            auto& c=inlet({fuel},{0,middle},1);
            for(int x=left;x<s.width;x++)belt(c,{x,middle},1);
        }
        auto& t=s.tracks[collector];
        ranges::sort(t.taps,{},laneOrder);
        auto& output=s.circuits.emplace_back(Circuit{product,false,t.tier,{collector},0,
                                            t.rate(),{s.width-1,center},{}});
        output.opposedOutput=true;
        for(int x=left;x<s.width;x++)belt(output,{x,center},1);
        s.shipments=solve_static({p,s}).shipments;
        placing.stop();
        Timer sizing(work?&work->equipment:nullptr);
        trial.sizing=sizeEquipment(p,s);
        sizing.stop();
        Board board(p,s);
        board.machines(p,s);
        for(int i=0;i<int(s.assets.size());i++)board.claim(s.assets[i].p,i);
        Timer wiring(work?&work->power:nullptr);
        trial.wires=power(p,s,board,trial.grid,spaced?GridPolicy::Cover:GridPolicy::Local,prune);
        heating::route(p,s,board);
        PowerGrid{p,s,board,{},trial.grid}.sizePoles(trial.wires,trial.sizing);
        trial.value=score(p,s);
    }
};

J replayPaired(const Problem& p,const J& placement,optional<fcc::assessment::timing::Observation> observe={}){
    PairedRows rows(p);
    int tier=placement.at("tier"),phase=placement.at("phase");
    bool spaced=placement.value("service_strips",false);
    bool prune=placement.value("prune_grid",false);
    Trial t;
    t.forks.sites=placement.value("forks",vector<ForkSite>{});
    t.s.powerPrototype=placement.value("power_prototype",string{});
    auto exact=rows.decisions(tier,phase,spaced,prune,t.forks.sites,t.s.powerPrototype);
    if(placement.contains("route_leg")){
        require(placement.at("route_leg").is_number_integer(),"invalid route leg");
        t.routeLeg=placement.at("route_leg").get<int>();
        exact["route_leg"]=*t.routeLeg;
    }
    if(placement.contains("power_entry"))exact["power_entry"]=placement.at("power_entry");
    require(exact==placement,"incomplete paired rows");
    RouteFeedback feedback;
    rows.build(tier,phase,0,spaced,prune,t,feedback);
    compactEntry(p,t,&placement);
    return {{"metrics",check(p,t,nullptr,nullptr,nullptr,observe)},{"layout",materialize(p,t.s,t.wires)}};
}

// A belt grade and arm phase are independent trials. Visit the smallest
// sufficient grades first, even when there is only one trial left.
void pairedCandidates(const Problem& p,const Settings& cfg,int limit,Batch& result,J& totals,std::stop_token stop,const SearchObserver& observer){
    auto& trace=result.events;
    // The local mixed-belt pattern has fixed mouths on three sides.
    if(!p.perish.empty()||!p.beacons.empty()||!p.reserves.empty()||!p.retention.empty()||p.modules.size()>2)return;
    PairedRows rows(p);
    if(!rows.pairs)return;
    // Simultaneous arm offsets must never mutate the same route cache.
    array<SearchWork,2> phaseWork;
    for(auto& work:phaseWork)work.channels.work.stop=stop;
    struct Group {
        Solution main;
        vector<Solution> variants;
        shared_ptr<const fcc::SearchPreview> preview;
    };
    // A joint branch only consumes a trial once admitted within this budget.
    auto publishTrial=[&](const Group* group){
        observer.update(false);
        if(group&&group->preview)
            observer.progress->reviewed(group->main.value.bodyArea,[&]{return group->preview;});
    };
    vector<Group> local,trees;
    int version=0;
    int maxTier=rows.routed()?rows.inletTier:p.hw.count();
    bool complete=true;
    auto family=[&](const string& prototype,bool spaced){
        if(spaced&&!SupplySpacing(p.hw,rows.pitch,rows.pairs,prototype).offset(rows.pairs-1))return;
        struct Attempt {J event;optional<Group> feasible,tree;};
        auto evaluate=[&,lang=fcc::language](int tier,int phase){
            fcc::LanguageScope locale(lang);
            auto& work=phaseWork[phase];
            fcc::checkStop(stop);
            Timer worker(&work.worker);
            RouteFeedback feedback;
            int id=version+phase+1;
            J e={{"phase","screened"},{"request",spaced?"space paired rows":"paired rows"},{"version",id},
                 {"generation",0},{"island",0},{"branch",-1},{"tier",tier},{"arm_phase",phase}};
            Trial trial;
            if(!prototype.empty()){
                trial.s.powerPrototype=prototype;
                e["power_prototype"]=prototype;
            }
            try{
                LocalFrontier splits{cfg,limit},options{cfg,limit};
                rows.build(tier,phase,id,spaced,cfg.feedback,trial,feedback,&work,
                           cfg.feedback?&options:nullptr,cfg.feedback?&splits:nullptr);
                Timer review(&work.review);
                if(cfg.feedback&&!trial.powerEntry)compactEntry(p,trial);
                options.resolve(p,trial);
                auto candidate=[&](const Trial& t,const LocalFrontier& choices)->optional<Group>{
                    if(t.value.bodyArea>limit)return {};
                    J metrics=check(p,t);
                    J origin={{"version",id},{"island",0},{"generation",0},{"branch",-1}};
                    metrics.update(origin);
                    if(spaced)metrics["power"]["policy"]="spaced";
                    auto plan=rows.decisions(tier,phase,spaced,cfg.feedback,{},prototype);
                    vector<Solution> variants;
                    choices.collect(p,plan,origin,variants);
                    if(t.routeLeg)plan["route_leg"]=*t.routeLeg;
                    if(!t.forks.sites.empty())plan["forks"]=t.forks.sites;
                    if(t.powerEntry)plan["power_entry"]=*t.powerEntry;
                    auto view=observer.watching()?SearchObserver::snapshot(p,t,metrics):nullptr;
                    return Group{{t.value,move(metrics),move(plan),layoutIdentity(p,t)},move(variants),move(view)};
                };
                auto standard=candidate(trial,options),joint=splits.points.empty()?nullopt:candidate(splits.take(),splits);
                if(!standard)standard=exchange(joint,nullopt);
                if(!standard)throw Blocked("body area");
                e.update(standard->main.metrics);
                feedback.describe(e);
                return Attempt{move(e),move(standard),move(joint)};
            }catch(const Blocked& b){
                feedback.describe(e);
                e["phase"]="blocked";e["error"]=b.what();
                if(trial.grid.gap)e["power_gap"]=*trial.grid.gap;
            }
            return Attempt{move(e),{},{}};
        };
        auto publish=[&](Attempt r){
            publishTrial(r.feasible?&*r.feasible:nullptr);
            if(r.feasible)local.push_back(move(*r.feasible));
            if(r.tree)trees.push_back(move(*r.tree));
            trace.push_back(move(r.event));
        };
        for(int tier=rows.inletTier;tier<=maxTier;tier++){
            // Island workers have joined. The two independently routed arm
            // offsets may now use two of the same workers. Commit in phase
            // order so ties, ids and diagnostic traces remain deterministic.
            int phases=min(2,cfg.passes-version);
            if(phases<2)complete=false;
            if(!phases)break;
            future<Attempt> other;
            if(phases==2&&cfg.workers>1&&rows.routed())other=async(launch::async,evaluate,tier,1);
            publish(evaluate(tier,0));
            if(phases==2)publish(other.valid()?other.get():evaluate(tier,1));
            version+=phases;
        }
    };
    family({},false);
    const int firstTrials=version;
    if(cfg.feedback){
        if(local.empty())family({},true);
        // A mixed layout with a legal grid need not minimize the plant
        // bill. Compete on each distinct reach and footprint, including
        // the corresponding pitch when a straight row cannot be powered.
        for(auto& name:p.hw.powerOptions()){
            if(int(local.size())>=firstTrials&&all_of(local.begin(),local.begin()+firstTrials,[&](auto& solution){
                auto& supply=solution.main.metrics.at("power").at("installed");
                return supply.size()==1&&supply.contains(name)&&!solution.main.placement.contains("service_strips");
            }))continue;
            if(version==cfg.passes){complete=false;break;}
            auto before=local.size();
            family(name,false);
            if(local.size()==before)family(name,true);
        }
    }
    // Price the multi-row move independently of the incumbent. Keep the
    // ordinary arrangement available when a straighter trunk costs more.
    for(auto& t:trees){
        if(version==cfg.passes){complete=false;break;}
        publishTrial(&t);
        t.main.metrics["version"]=++version;
        auto e=t.main.metrics;e["phase"]="screened";e["request"]="joint takeoffs";
        trace.push_back(move(e));
        local.push_back(move(t));
    }
    for(auto& w:phaseWork){
        w.accumulateInto(totals);
        result.expanded+=w.channels.work.expanded;
    }
    set<size_t> identities;
    for(auto& g:local){
        identities.insert(g.main.identity);
        result.reviewed.push_back(g.main.identity);
    }
    J summary={{"generation",0},{"island",0},{"branch",-1},{"family","paired rows"},
               {"reason",complete?"neighborhood complete":"budget"}};
    bool ready=Batch::sampleStatus(summary,cfg,version,version,local.size(),identities.size(),complete);
    if(!ready)summary["pending"]="paired rows";
    trace.push_back(move(summary));
    if(!ready)return;
    for(auto& group:local){
        auto& candidate=group.main;
        auto& variants=group.variants;
        for(auto& v:variants){
            v.metrics["version"]=candidate.metrics.at("version");
            result.closed.push_back(move(v));
        }
        auto e=candidate.metrics;
        e["phase"]="validated";e["samples"]=local.size();e["request"]="paired rows";
        trace.push_back(move(e));
        result.closed.push_back(move(candidate));
    }
}

}
