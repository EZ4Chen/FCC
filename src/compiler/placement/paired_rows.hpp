#pragma once
#include <fcc/language.hpp>
#include "search/arrangement.hpp"

namespace physical {

// Two parallel strings of small machines can share a straight collector.
// Local mouths mix ingredients at each edge. Assigned interfaces use
// separate belts that visit both rows. A second stage takes its intermediate
// directly and draws the common ingredient next to the collector.
struct PairedRows {
    const Problem& p;
    Netlist graph;
    string primary,shared,product;
    int pairs=0,inletTier=0,outletTier=0;
    bool direct=false,wrapPrimary=false;

    bool routed()const{return p.centralized||!p.entries.empty();}
    explicit PairedRows(const Problem& problem):p(problem),graph(p){
        if(p.hw.limit(2)==0||ranges::any_of(p.hw.belts,[](auto& b){return b.open;}))return;
        if(p.inventory||p.quota||!p.surplus.empty()||graph.rows.size()!=1||p.productDir()!=1)return;
        auto& row=graph.rows[0];
        if(row.coupled())return;
        int n=int(row.devices.size());
        if(n<2||n%2||n/2>p.limit)return;
        direct=!row.suppliers.empty();
        auto& sources=direct?row.suppliers:row.devices;
        auto& first=p.module(sources.front());
        auto& last=p.module(row.devices.front());
        if(first.size!=2||last.size!=2||first.pins.size()!=3||last.pins.size()!=3||
           first.count!=n||last.count!=n)return;
        for(auto& m:p.modules)for(auto& pin:m.pins)if(pin.fluid)return;
        for(auto& a:first.pins)if(a.amount<0){
            if((direct&&ranges::any_of(last.pins,[&](auto& x){return x.amount<0&&x.key==a.key;}))||
               (!direct&&a.slot==1))shared=a.key;
            else primary=a.key;
        }
        for(auto& a:last.pins)if(a.amount>0)product=a.key;
        if(shared.empty()||primary.empty()||product.empty())return;
        if(routed()&&!direct&&p.boundary.at(primary)/p.hw.layers(primary)<p.boundary.at(shared)/p.hw.layers(shared))
            swap(primary,shared);
        double peak=0;
        int level=1;
        for(auto& a:first.pins)if(a.amount<0){
            peak=max(peak,-a.amount*first.crafts);
            level=max(level,p.hw.tier(a.key,-a.amount*first.crafts,true));
        }
        double produced=-p.boundary.at(product);
        outletTier=p.hw.tier(product,produced,true);
        if(produced<=0||outletTier>p.hw.count())return;
        double cap=p.hw.capacity(primary,p.maxTier,true);
        if(routed()){
            double q=p.boundary.at(primary);
            if(q<=0||q>2*cap+eps||p.boundary.at(shared)<=0||p.boundary.at(shared)>p.hw.capacity(shared,p.maxTier,true)+eps)return;
            wrapPrimary=q<=cap+eps;
            inletTier=p.hw.tier(primary,wrapPrimary?q:q/2,true);
        }else{
            inletTier=level;
            if(inletTier>p.hw.count()||peak/n>1.6)return;
            if(direct&&-graph.rate(p,row.devices.front(),shared)*n>p.hw.capacity(shared,1,true)+eps)return;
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

    void build(int tier,int phase,int version,bool spaced,bool prune,Trial& trial,
               LocalFrontier* local=nullptr,LocalFrontier* alternative=nullptr)const{
        require(pairs>0&&inletTier<=tier&&tier<=p.hw.count()&&phase>=0&&phase<2,
                "invalid opposed row contract");
        // Two phases may build at the same time. DirectSites populates its
        // option table lazily, so each trial owns that table.
        DirectSites sites{p};
        auto& row=graph.rows[0];
        auto& s=trial.s;
        SupplySpacing spacing(p.hw,2,pairs,s.powerPrototype);
        auto offset=[&](int j){return spaced?spacing.offset(j):0;};
        bool assigned=routed();
        require(!assigned||tier==inletTier,"invalid inlet tier");
        require(assigned||(trial.forks.sites.empty()&&!trial.routeLeg),"invalid mixed belt decision");
        int left=assigned?6:3;
        int right=left+2*pairs+offset(pairs-1);
        int pad=assigned&&(p.entry(shared).dir%2==0||p.entry(primary).dir%2==0)?1:0;
        s.version=version;
        s.width=right+(assigned?1+int(wrapPrimary):0);
        s.height=(direct?18:11)+2*(int(assigned)+pad);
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
            int level=p.hw.tier(t.key,q,true);
            level=t.key==primary?min(p.maxTier,t.tier):min({level,p.maxTier,t.tier});
            if(level>p.maxTier)throw Blocked(Conflict::Capacity,"boundary belt capacity",-1,t.key);
            auto& c=s.circuits.emplace_back(Circuit{t.key,false,level,move(ids),q,0,start,{}});
            c.inward=dir;
            c.span=dir==1?2:3;
            if(c.span>p.hw.belts.at(level).span)throw Blocked("short inlet tunnel");
            c.marker=s.add(start+delta[dir]*(c.span-1),"constant-combinator",dir,0,t.key);
            belt(c,start,dir,1);belt(c,start+delta[dir]*c.span,dir,2);
            return c;
        };
        int collector=track(product,outletTier,1);
        int sharedTier=assigned?p.hw.tier(shared,p.boundary.at(shared),true):1;
        int fuel=direct?track(shared,sharedTier,assigned?3:1):-1;
        int center=(direct?(assigned?10:8):(assigned?6:5))+pad;
        int middle=center+(assigned?-1:1);
        array<int,2> outer{},inner{};
        for(int side=0;side<2;side++){
            int dir=side?2:0;
            auto y=[&](int a){a+=int(assigned)+pad;return side?s.height-1-a:a;};
            int a=outer[side]=track(primary,tier,assigned?(side&&wrapPrimary?3:1):dir);
            int b=inner[side]=track(shared,assigned?sharedTier:tier,assigned?(side&&!direct?3:1):dir);
            auto& main=s.tracks[a];auto& aux=s.tracks[b];
            if(!assigned){
                main.mate=b;aux.mate=a;
                main.entry=1;main.feed={0,y(4)};
                aux.entry=3;aux.feed={2,y(4)};
            }
            for(int j=0;j<pairs;j++){
                int index=j+side*pairs;
                int id=row.devices[index],src=direct?row.suppliers[index]:id;
                int x=left+2*j+offset(j),u=x+(j||assigned?phase:1),v=x+(phase^side);
                s.machines[src]={{x,y(2)-side},0,graph.load[src]};
                double q=graph.rate(p,src,primary),r=graph.rate(p,src,shared);
                if(assigned){
                    int f=2*x+1-u;
                    int take=s.addArm({u,y(1)},p.hw.pick(primary,q,2),dir,primary);
                    int other=s.addArm({f,y(1)},p.hw.pick(shared,r,1,abs(r)<=.45),dir,shared);
                    main.taps.push_back({src,{u,y(-1)},q,take});
                    aux.taps.push_back({src,{f,y(0)},r,other});
                }else{
                    int arm=s.addArm({u,y(1)},p.hw.pick(primary,-q-r,1,-q-r<=.7),dir,primary);
                    main.taps.push_back({src,{u,y(0)},q,arm});
                    aux.taps.push_back({src,{u,y(0)},r,arm});
                }
                if(direct){
                    s.machines[id]={{x,y(5)-side},0,graph.load[id]};
                    auto& edge=row.edges.at(index);
                    Point base{u,y(4)};
                    auto* arm=sites.at(edge,s.machines[src].origin,s.machines[id].origin,base);
                    if(!arm)throw Blocked(Conflict::Interface,"unreachable paired handoff",-1,row.via);
                    s.direct.push_back({edge,int(s.assets.size())});
                    auto& installed=s.assets.emplace_back(*arm);
                    installed.p=base;installed.net=row.via;
                    int f=2*x+1-v;
                    int take=s.addArm({f,y(7)},p.hw.pick(shared,graph.rate(p,id,shared),abs(y(7)-middle)),2-dir,shared);
                    s.tracks[fuel].taps.push_back({id,{f,middle},graph.rate(p,id,shared),take});
                }
                auto type=p.hw.pick(product,graph.rate(p,id,product),abs(y(direct?7:4)-center),graph.rate(p,id,product)<=.7);
                int drop=s.addArm({v,y(direct?7:4)},type,dir,product);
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
            for(int j=4;j>1;j--)common({1,y(j)},dir);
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
            RouteFeedback feedback;
            layout.realize(p,trial,feedback,nullptr,local!=nullptr,local,alternative);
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
        trial.sizing=sizeEquipment(p,s);
        Board board(p,s);
        board.machines(p,s);
        for(int i=0;i<int(s.assets.size());i++)board.claim(s.assets[i].p,i);
        trial.wires=power(p,s,board,trial.grid,spaced?GridPolicy::Cover:GridPolicy::Local,prune);
        heating::route(p,s,board);
        trial.value=score(p,s);
    }
};

J replayPaired(const Problem& p,const J& placement){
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
    rows.build(tier,phase,0,spaced,prune,t);
    compactEntry(p,t,&placement);
    return {{"metrics",check(p,t)},{"layout",materialize(p,t.s,t.wires)}};
}

// Enumerate the entire finite family, including both offsets of the arm
// pattern. An exhausted budget cannot publish a partially checked set.
void pairedCandidates(const Problem& p,const Settings& cfg,int limit,Batch& result){
    auto& trace=result.events;
    // The local mixed-belt pattern has fixed mouths on three sides.
    if(!p.perish.empty()||!p.beacons.empty()||!p.reserves.empty()||!p.retention.empty()||(cfg.aspect&&!p.centralized&&p.entries.empty())||p.modules.size()>2||p.modules.front().size!=2)return;
    PairedRows rows(p);
    if(!rows.pairs)return;
    struct Group {Solution main;vector<Solution> variants;};
    vector<Group> local,trees;
    int version=0;
    int maxTier=rows.routed()?rows.inletTier:p.hw.count();
    int batch=2*(maxTier-rows.inletTier+1);
    auto family=[&](const string& prototype,bool spaced){
        if(spaced&&!SupplySpacing(p.hw,2,rows.pairs,prototype).offset(rows.pairs-1))return;
        // Reserve both arm phases and every admissible grade together.
        // Do not begin an optional family that cannot close on this budget.
        if(version+batch>cfg.passes){
            if(local.empty())trace.push_back({{"phase","incomplete"},{"pending","paired rows"},{"feasible_seen",0}});
            return;
        }
        struct Attempt {J event;optional<Group> feasible,tree;};
        auto evaluate=[&,lang=fcc::language](int tier,int phase){
            fcc::LanguageScope locale(lang);
            int id=version+phase+1;
            J e={{"phase","screened"},{"request",spaced?"space paired rows":"paired rows"},{"version",id}};
            Trial trial;
            if(!prototype.empty()){
                trial.s.powerPrototype=prototype;
                e["power_prototype"]=prototype;
            }
            try{
                LocalFrontier splits{cfg,limit},options{cfg,limit};
                rows.build(tier,phase,id,spaced,cfg.feedback,trial,cfg.feedback?&options:nullptr,cfg.feedback?&splits:nullptr);
                if(cfg.feedback&&!trial.powerEntry)compactEntry(p,trial);
                options.resolve(p,trial);
                auto candidate=[&](const Trial& t,const LocalFrontier& choices)->optional<Group>{
                    if(t.value.bodyArea>limit)return {};
                    J metrics=check(p,t);
                    J origin={{"version",id},{"island",0},{"generation",0}};
                    metrics.update(origin);
                    metrics["sizing"]={{"saving",t.sizing.saving}};
                    if(spaced)metrics["power"]["policy"]="spaced";
                    auto plan=rows.decisions(tier,phase,spaced,cfg.feedback,{},prototype);
                    vector<Solution> variants;
                    choices.collect(p,plan,origin,variants);
                    if(t.routeLeg)plan["route_leg"]=*t.routeLeg;
                    if(!t.forks.sites.empty())plan["forks"]=t.forks.sites;
                    if(t.powerEntry)plan["power_entry"]=*t.powerEntry;
                    return Group{{t.value,move(metrics),move(plan),layoutIdentity(p,t)},move(variants)};
                };
                auto standard=candidate(trial,options),joint=splits.points.empty()?nullopt:candidate(splits.take(),splits);
                if(!standard)standard=exchange(joint,nullopt);
                if(!standard)throw Blocked("body area");
                e.update(standard->main.metrics);
                return Attempt{move(e),move(standard),move(joint)};
            }catch(const Blocked& b){
                e["phase"]="blocked";e["error"]=b.what();
                if(trial.grid.gap)e["power_gap"]=*trial.grid.gap;
            }
            return Attempt{move(e),{},{}};
        };
        auto publish=[&](Attempt r){
            if(r.feasible)local.push_back(move(*r.feasible));
            if(r.tree)trees.push_back(move(*r.tree));
            trace.push_back(move(r.event));
        };
        for(int tier=rows.inletTier;tier<=maxTier;tier++){
            // Island workers have joined. The two independently routed arm
            // offsets may now use two of the same workers. Commit in phase
            // order so ties, ids and diagnostic traces remain deterministic.
            future<Attempt> other;
            if(cfg.workers>1&&rows.routed())other=async(launch::async,evaluate,tier,1);
            publish(evaluate(tier,0));
            publish(other.valid()?other.get():evaluate(tier,1));
            version+=2;
        }
    };
    family({},false);
    if(cfg.feedback){
        if(local.empty())family({},true);
        // A mixed layout with a legal grid need not minimize the plant
        // bill. Compete on each distinct reach and footprint, including
        // the corresponding pitch when a straight row cannot be powered.
        for(auto& name:p.hw.powerOptions()){
            if(version+batch>cfg.passes)break;
            if(int(local.size())>=batch&&all_of(local.begin(),local.begin()+batch,[&](auto& solution){
                auto& supply=solution.main.metrics.at("power").at("installed");
                return supply.size()==1&&supply.contains(name)&&!solution.main.placement.contains("service_strips");
            }))continue;
            auto before=local.size();
            family(name,false);
            if(local.size()==before)family(name,true);
        }
    }
    // Price the multi-row move independently of the incumbent. Keep the
    // ordinary arrangement available when a straighter trunk costs more.
    for(auto& t:trees){
        if(version==cfg.passes)break;
        t.main.metrics["version"]=++version;
        auto e=t.main.metrics;e["phase"]="screened";e["request"]="joint takeoffs";
        trace.push_back(move(e));
        local.push_back(move(t));
    }
    for(auto& [candidate,variants]:local){
        for(auto& v:variants){
            v.metrics["version"]=candidate.metrics.at("version");
            result.closed.push_back(move(v));
        }
        auto e=candidate.metrics;
        e["phase"]="validated";e["samples"]=local.size();e["request"]="paired rows";
        trace.push_back(move(e));
        result.reviewed.push_back(candidate.identity);
        result.closed.push_back(move(candidate));
    }
}

}
