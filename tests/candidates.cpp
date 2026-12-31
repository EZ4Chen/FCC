#include <fcc/language.hpp>
#include <deque>
#include <memory>
#include <iostream>
#include "small_plant.hpp"
#include "search/partition_domain.hpp"
#include "search/packing.hpp"
#include "search/regions.hpp"
#include "search/transport_graph.hpp"
#include "assessment/signals.hpp"
#include "placement/manifolds.hpp"

namespace {
using namespace fcc;
using test::Physical;
using namespace test::small;
void contactGroups(){
    // Compare every subset of a five-machine contact graph with the
    // transitive closure. Different materials can share one component.
    for(int subset=0;subset<(1<<10);++subset){
        bool edge[5][5]{};
        physical::HandGroups groups(5);
        int arc=0,largest=0;
        for(int i=0;i<5;++i)for(int j=i+1;j<5;++j)if(subset&(1<<arc++)){
            edge[i][j]=edge[j][i]=true;
            groups.join({i%2?"a":"b",j,i});
        }
        for(int k=0;k<5;++k)for(int i=0;i<5;++i)for(int j=0;j<5;++j)
            edge[i][j]|=edge[i][k]&&edge[k][j];
        for(int i=0;i<5;++i){
            largest=max(largest,int(ranges::count(edge[i],true)));
            for(int j=i+1;j<5;++j)
                ensure(edge[i][j]==(groups.root(i)==groups.root(j)),"invalid direct component");
        }
        ensure(largest==groups.largest,"incorrect minimum size of a connected bank");
    }
}
void movingContacts(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["modules"]=J::array({smallRow("assembly","feed","out")});
    ir["nets"]={{"feed",item(1)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    auto weak=kit.arms.front();
    weak.reach=1;weak.rotation=.01;weak.extension=.03;weak.swings=.6;
    auto strong=weak;
    strong.name="alternate";strong.extension=.2;strong.rotation=.05;strong.swings=3.;
    kit.arms={weak,strong};
    Asset belt{{0,-1},kit.belts.at(1).name,1,0,"feed"},arm{{0,0},weak.name,0,0,"feed"};
    auto pick=[&](double speed,EquipmentChange& changes,const SiteChoices& choices={}){
        kit.belts.at(1).speed=speed;
        return trackingChoice(kit,arm,belt,"feed",changes,0,choices);
    };
    EquipmentChange low,high,cheap,sole;
    ensure(!pick(9.,low)&&low.limited==0&&low.siteOptions.empty(),"promoted a capable pickup");
    auto a=pick(50.,high);
    ensure(a&&a->name==strong.name&&high.tracking==1&&high.siteOptions.size()==1,
           "ignored pickup velocity on final grade");
    ensure(!pick(50.,cheap,high.siteOptions)&&cheap.limited==1,"lost the capacity-only alternative");
    kit.arms.pop_back();
    ensure(!pick(50.,sole)&&sole.limited==1&&sole.siteOptions.empty(),"ruled out the only available hand");
    Partition alt;
    alt.sites=high.siteOptions;
    alt.sites[{"pickup:feed",0,1}]=1;
    alt.sites[{"merge:out",0,0}]=1;
    Problem p(fixture.ir,kit);
    Mapping m(p,1,false,2,alt);
    ensure(m.siteDomain.used==alt.sites,"local arm choice did not survive regrouping");
    kit.belts.resize(4);
    kit.belts[1].speed=kit.belts[2].speed=21.;
    kit.belts[3].speed=33.;
    auto q=kit.capacity("out",1);
    ensure(mergeGrade(kit,"out",q,q/3,1,3)==3&&mergeGrade(kit,"out",q,q/3,1,2)==1&&
           mergeGrade(kit,"out",q,q,1,3)==1&&mergeGrade(kit,"out",.8*q,q/3,1,3)==1,
           "ignored a saturated merge, promoted a single source or invented a faster grade");
}
void tunnelContacts(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["modules"]=J::array({smallRow("assembly","feed","out")});
    ir["nets"]={{"feed",item(1)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    kit.belts.resize(3);
    kit.belts[1].span=kit.belts[2].span=6;
    kit.belts[2].tunnel="outer";
    kit.prices["outer"]=2*kit.prices.at(kit.belts[1].tunnel);
    for(int axis:{0,1})for(int side:{-1,1}){
        auto run=[&](int from,int to,int grade,int line=0){
            auto at=[&](int k){return delta[axis]*(side*k)+delta[axis+1]*line;};
            int dir=axis+((to-from)*side<0?2:0);
            return TunnelRun({at(from),"",dir,1,""}, {at(to),"",dir,2,""},grade,1,grade==1);
        };
        // One transit interval intersects two opposite-flow pickups.
        // A locked interval on the neighboring line must stay independent.
        vector<TunnelRun> original{run(0,5,1),run(1,-2,2),run(8,4,2),run(0,5,1,1)};
        original[1].contact=7;original[1].follows=1;
        original[3].transit=false;
        auto accept=original;
        ensure(exchangeLayers(accept,kit)==vector<int>{7}&&accept[0].grade==2&&
               accept[1].grade==1&&accept[2].grade==1&&accept[3].grade==1,
               "did not exchange the whole alternating component");
        auto reject=[&](vector<TunnelRun> trial){
            ensure(exchangeLayers(trial,kit).empty()&&trial[0].grade==1&&trial[1].grade==2&&trial[2].grade==2,
                   "partially exchanged an infeasible component");
        };
        auto bound=original;
        bound[2].minimum=2;reject(bound);
        auto locked=original;
        locked[0].transit=false;reject(locked);
        kit.belts[1].span=3;reject(original);kit.belts[1].span=6;
        kit.belts[2].span=4;reject(original);kit.belts[2].span=6;
    }
}
void depositOrders(){
    using physical::DepositPriority;
    // The continuous relaxation is fractional allocation. Check the
    // optimal value against all orders, including partial final stations.
    for(int load=1;load<=12;++load){
        DepositPriority base{{{0,4,3},{1,3,1},{2,2,0},{3,3,2}},double(load)};
        auto trial=base;
        double best=base.pressure();
        do{
            best=min(best,trial.pressure());
        }while(ranges::next_permutation(trial.stations,{},&DepositPriority::Station::id).found);
        vector<int> order{0,1,2,3,8,9};
        bool changed=base.reorder(order);
        ensure(abs(base.pressure()-best)<physical::eps&&order[4]==8&&order[5]==9,
               "deposit exchange missed the fractional optimum or reordered recipients");
        ensure(changed==(load<12)&&!base.reorder(order),"replayed a non-improving priority order");
    }
    // Compare the two-state recurrence to all endpoints, including fixed
    // stations and tied optima. A direction edit must preserve the order.
    using namespace physical;
    vector<Track> rows(4);
    for(int i=0;i<4;++i){
        rows[i].dir=i;
        rows[i].taps={{0,{i*2,2+i},1,0},{1,{i*2+3*delta[i].x,2+i+3*delta[i].y},1,1}};
    }
    vector<int> path{0,1,2,3};
    do{
        for(int locked=0;locked<16;++locked){
            for(int i=0;i<4;++i)rows[i].ordered=(locked>>i)&1;
            auto cost=[&](const set<int>& flips){
                int total=0;
                for(int i=1;i<4;++i){
                    int u=path[i-1],v=path[i];
                    total+=distance(rows[u].taps[!flips.contains(u)].p,rows[v].taps[flips.contains(v)].p);
                }
                return pair{total,flips.size()};
            };
            auto best=cost({});
            for(int mask=1;mask<16;++mask)if(!(locked&mask)){
                set<int> flips;
                for(int i=0;i<4;++i)if(mask&(1<<i))flips.insert(i);
                best=min(best,cost(flips));
            }
            auto actual=shortTraversal(rows,path);
            ensure(cost(actual)==best&&ranges::none_of(actual,[&](int i){return rows[i].ordered;}),
                   "orientation walk missed a shorter traversal or reversed a fixed row");
        }
    }while(ranges::next_permutation(path).found);
}
void groupedLoads(const J& hw){
    using namespace physical;
    Partition partial;
    partial.partial=true;
    for(int n:{3,4,5})for(int spare:{0,1}){
        auto ir=smallPlant(hw);
        auto a=smallRow("s","in","mid"),b=smallRow("r","mid","x",4);
        double rate=(4*n+1)/5.;
        a.update(J{{"count",n+spare},{"crafts",rate}});
        a["ports"][1]["amount"]=5;
        b.update(J{{"count",n},{"crafts",double(n)}});
        ir["modules"]={a,b,smallRow("t","mid","y")};
        ir["nets"]={{"in",item(rate)},{"mid",item()},{"x",item(0,n)},{"y",item(0,1)}};
        Physical fixture(ir);
        Hardware kit(fixture.hardware,fixture.ir);
        Problem p(fixture.ir,kit);
        Netlist whole(p),uniform(p,partial);
        ensure(Netlist::preferWhole(p,partial)==bool(spare),"lost the allocation behind a count choice");
        if(spare){
            ensure(abs(whole.carried.at("mid")-1.)<eps&&uniform.carried.at("mid")>1.,
                   "whole-row and uniform loads collapsed");
            for(int i=0;i<n;++i)
                ensure(abs(whole.load[i]-.8)<eps&&abs(uniform.load[i]-rate/(n+1))<eps,
                       "a grouping changed the other proposal's loads");
        }
    }
}
void contactSupports(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto a=smallRow("s","feed","mid"),b=smallRow("t","mid","out");
    ir["limit"]=3;
    for(auto row:{&a,&b})row->update(J{{"count",3},{"crafts",3.}});
    ir["modules"]={a,b};ir["nets"]={{"feed",item(3)},{"mid",item()},{"out",item(0,3)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    // Independent closure of all 3 x 3 adjacency matrices. An isolated
    // station is not required to belong to a direct component.
    int count=0;
    for(int limit=2;limit<=6;++limit){
        p.limit=limit;
        set<int> expected,found{0};
        for(int mask=0;mask<512;++mask){
            int reach[6]{};
            for(int i=0;i<3;++i)for(int j=0;j<3;++j)if(mask&(1<<(3*i+j))){
                reach[i]|=1<<(3+j);reach[3+j]|=1<<i;
            }
            for(int k=0;k<6;++k)for(auto& row:reach)if(row&(1<<k))row|=reach[k];
            if(ranges::all_of(reach,[&](int row){return popcount(unsigned(row))<=limit;}))expected.insert(mask);
        }
        SiteDomain scope;
        handoffFlows(p,Netlist::transferable,scope);
        // Check the new proposal in isolation, without help from the
        // ordinary prefix, constant-width and maximum flow generators.
        erase_if(scope.last,[](auto& axis){
            auto& k=get<0>(axis.first);
            return k=="transport:mid"||k=="window:mid";
        });
        auto orders=PartitionDomain::permutations(p,{},scope.last);
        Arrangement order;
        while(orders.next(order)){
            if(!ranges::any_of(order.partition.directOrder,[](auto& x){
                return get<0>(x.first).starts_with("window-");
            }))continue;
            auto subsets=PartitionDomain::reorderEdges(p,order);
            Arrangement d;
            while(subsets.next(d)){
                int mask=0;
                for(auto& [k,i,j]:*d.partition.handoffs)mask|=1<<(3*i+j-3);
                if(!found.insert(mask).second)continue;
                Netlist graph(p,d.partition);
                double shipped=0;
                for(auto& group:graph.components)for(auto& f:group.flows){
                    ensure(f.rate>0,"a selected contact has no flow");
                    shipped+=f.rate;
                }
                for(int i=0;i<3;++i)
                    ensure(graph.rate(p,i,"mid")>=0&&graph.rate(p,i+3,"mid")<=0,"negative belt residual");
                ensure(nearly(shipped+graph.carried.at("mid"),3.),"lost direct or belt flow");
            }
        }
        ensure(found==expected,"independent component widths lost a contact graph");
        count+=int(found.size());
    }
    cout<<"contact supports="<<count<<" across five group limits\n";
    // A fixed three-slot window cannot simultaneously expose a 1:2
    // and a 2:1 star. Replay both on one board with the residual belt.
    p.limit=fixture.ir.at("limit");
    Arrangement d;
    d.depth=p.limit;d.effort=5;d.variant=0;
    d.partition.directOrder[{"window-source:mid",0,1}]=1;
    d.partition.directOrder[{"window-demand:mid",3,2}]=1;
    PartitionDomain::reorderEdges(p,d);
    ensure(p.limit==3&&d.partition.handoffs->size()==4,"lost an unequal contact block");
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    d.partition.sites=m.siteDomain.used;d.partition.faces=m.faces;
    d.partition.transfers=m.transfers;d.partition.offsets=m.offsets;
    d.floor={68,44,{}};
    for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{10+24*i,18},0});
    mt19937 rng(0);
    d.plan(m,rng,0);
    auto out=fixture.replay(d.decisions());
    ensure(out.metrics.at("verified")&&out.metrics.at("residual")==0&&
           out.metrics.at("topology").at("direct")==4,"independent contact blocks lost their physical binding");
}
void partitionChoices(const J& hw){
    auto ir=smallPlant(hw);
    ir["modules"]=J::array({smallRow("part","feed","out",4)});
    ir["nets"]={{"feed",item(4)},{"out",item(0,1)}};
    auto check=[&](auto match){
        Physical fixture(ir);
        auto report=fixture.search();
        auto& archive=report.at("archive");
        auto it=ranges::find_if(archive,[&](const J& row){return match(row.at("placement"));});
        ensure(report.at("attempts")<=8&&it!=archive.end()&&it->at("verified")&&it->at("residual")==0,
               "a feasible partition was only reachable by explicit replay");
        auto proposal=it->at("placement");
        auto result=fixture.replay(proposal);
        if(proposal.contains("direct_edges")){
            // Pin another feasible base and check both the materialized
            // arm and the independent physical replay.
            proposal["local_sites"]=physical::SiteChoices{{{"arm",0,1},1}};
            auto changed=fixture.replay(proposal);
            ensure(result.code!=changed.code,"a different direct-arm site had no effect");
        }
    };
    check([](const J& d){return d.contains("inlet_counts")&&d.at("inlet_counts").at("feed")==2;});
    auto first=smallRow("part","feed","out"),rest=first;
    first.update(J{{"id","minor"},{"crafts",.5}});
    rest.update(J{{"id","full"},{"count",3},{"crafts",3.}});
    ir["modules"]={first,rest};ir["limit"]=12;
    ir["nets"]={{"feed",item(3.5)},{"out",item(0,3.5)}};
    check([](const J& d){return d.contains("cuts")&&d.at("cuts")==J{1};});
    // Compare the real mapping, not just the cursor, with every partition
    // of four devices. In particular [0,3) must survive the depth limit.
    ir["limit"]=3;
    Physical four(ir);
    physical::Hardware hardware(four.hardware,four.ir);
    physical::Problem p(four.ir,hardware);
    physical::Netlist rows(p);
    physical::PartitionDomain domain(p,{}, {},rows.boundaries(),{},{});
    set<set<int>> found;
    do{
        auto d=domain.at(domain.product.value);
        auto& cuts=d.partition.cuts;
        if(cuts.empty())continue;
        physical::Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
        set<int> actual;
        for(auto& bank:m.banks)if(auto id=bank.devices.front().first)actual.insert(id);
        ensure(actual==cuts&&found.insert(cuts).second,"explicit row boundary changed in mapping");
    }while(domain.product.next());
    ensure(found.size()==7,"missing an admissible interval partition");
    physical::Arrangement split,option;
    split.depth=p.limit;split.partition.cuts={1,2};
    physical::PartitionDomain fromSplit(p,split,{},{1,2},{},{});
    set<set<int>> visited;
    while(fromSplit.next(option))visited.insert(option.partition.cuts);
    ensure(visited.size()==4&&visited.contains(set<int>{}),"lost the unsplit origin after normalization");
    ir=smallPlant(hw);
    ir["modules"]={smallRow("a","feed","x"),smallRow("b","x","y"),smallRow("c","y","out")};
    ir["nets"]={{"feed",item(1)},{"out",item(0,1)},{"x",item()},{"y",item()}};
    check([](const J& d){return d.contains("direct_edges")&&d.at("direct_edges")==J::array({{"x",0,1},{"y",1,2}});});
    // The first mapping cannot meet the area cap by translating its banks.
    // It must share the same eight trials before it earns a valid sample.
    ir["optimization"]["max_area"]=75;
    Physical capped(ir);
    auto result=capped.search();
    auto& archive=result.at("archive");
    ensure(result.at("attempts")<=8&&!archive.empty()&&
           ranges::any_of(result.at("trace"),[](const J& event){
               return event.value("trim_lower_bound",0)>75&&event.value("remap_reserve",0)>0;
           }),"an over-limit parent starved the structural choices");
    for(auto& row:archive)
        ensure(row.at("verified")&&row.at("residual")==0&&row.at("body_area")<=75,"unacceptable area repair");
    auto best=ranges::min_element(archive,{},[](const J& row){return row.at("body_area").get<int>();});
    capped.replay(best->at("placement"));
    // 72 still admits the first rigid envelope, 70 rules it out. Neither
    // proof applies to a different set of contacts. The last two trials
    // must be distinct audited installations of the same partition.
    for(int area:{72,70}){
        ir["optimization"]["max_area"]=area;
        Physical tight(ir);
        auto search=tight.search();
        set<string> decisions;
        for(auto& row:search.at("archive"))if(!row.contains("local_variant")){
            ensure(row.at("verified")&&row.at("residual")==0&&row.at("body_area")<=area,
                   "a partial or over-limit witness entered the archive");
            auto& d=row.at("placement");
            tight.replay(d);
            decisions.insert(d.dump());
        }
        ensure(search.at("attempts")<=8&&search.at("unique_layouts")>=2&&decisions.size()>=2,
               "a frozen trim or a different sample cohort consumed the only remaining trials");
    }
    // End the first round after the first legal sample. The continuation
    // must retain the unfinished work but earn two new independent samples.
    ir["optimization"].update(J{{"passes",7},{"rounds",1},{"max_area",70}});
    Physical resume(ir);
    auto continued=resume.search();
    ensure(continued.at("attempts")<=14&&continued.at("valid")>=2&&
           ranges::any_of(continued.at("trace"),[](const J& e){
               return e.value("previous_sample_shortfall",0)==1&&e.at("generation")==1&&e.at("sample")==0;
           }),"an unfinished parent was lost or counted as a fresh sample");
    for(auto& row:continued.at("archive"))
        ensure(row.at("generation")==1&&row.at("version")>1&&row.at("body_area")<=70&&row.at("verified"),
               "an old or over-area parent entered the resumed sample");
    auto& pending=continued.at("profile").at("diagnostics").at("candidate_domains");
    ensure(pending.at("pending_area_parents")>0,"resuming a legal parent discarded unrelated area repairs");
}
void independentDeliveries(const J& hw){
    auto ir=smallPlant(hw);
    ir["signals"]="strong";
    ir["regulation"]="quota";
    auto source=smallRow("s","feed","mid");
    auto a=smallRow("a","mid","out"),b=smallRow("b","mid","other");
    a["cycle"]=b["cycle"]=.375;
    source.update(J{{"count",2},{"crafts",2.}});
    ir["modules"]={source,a,b};
    ir["nets"]={{"feed",item(2)},{"mid",item()},{"out",item(0,1)},{"other",item(0,1)}};
    auto check=[&](bool dedicated){
        Physical fixture(ir);
        physical::Hardware hardware(fixture.hardware,fixture.ir);
        physical::Problem p(fixture.ir,hardware);
        physical::SiteDomain order;
        auto edges=physical::handoffFlows(p,physical::Netlist::transferable,order);
        ensure(p.competingDraw("mid"),"quota erased potential competition");
        if(!dedicated){
            ensure(edges.empty(),"a partial withdrawal claimed a shared source");
            return;
        }
        ensure(edges.size()==2&&edges.at({"mid",0,2})==1&&edges.at({"mid",1,3})==1,
               "sharing a material name removed dedicated sources");
        physical::Partition pick;
        pick.handoffs=set<physical::Handoff>{{"mid",0,2},{"mid",1,3}};
        physical::Netlist net(p,pick);
        ensure(net.carried.at("mid")==0&&net.components.size()==2,"dedicated handoffs lost flow balance");
        physical::FactoryState s;
        for(int i=0;i<4;++i){
            s.machines.push_back({{},0,1.});
            s.tracks.push_back({"mid",i,1,1,{{i,{(i%2)*30+(i/2)*4,0},i<2?1.:-1.,i}}});
        }
        auto regions=[&]{return physical::localSupply(p,s,"mid",{0,1},{2,3},8.);};
        ensure(regions().size()==2,"independent supplies were forced onto the same belt");
        // One valid X for all four topologies. Only T determines which
        // customers can actually compete for a given source.
        s.shipments={{"mid",0,2,1},{"mid",1,3,1}};
        s.circuits.push_back({"mid",false,1,{0,2,1,3},0,0});
        physical::bindDestinations(p,s);
        ensure(s.destinations==sharing::Consumers{{1,{"other"}}},"late deposit reached an upstream pickup");
        s.circuits.front().tracks={0,1,2,3};
        physical::bindDestinations(p,s);
        ensure(s.destinations.empty(),"FIFO pairing narrowed a common supply");
        physical::SupplyBranches choices;
        physical::ForkSite gate{2,{7,3},1,1,false};
        choices.emplace(gate.index(),gate);
        auto root=physical::TransportSearch::capture(p,s,{"mid"},nullptr,choices);
        ensure(root->edges("mid").size()==4&&root->devices.size()==1,"ordered cut missing from root");
        root->explicitKeys.insert("mid");
        auto plan=root->project();
        ensure(plan.links.size()==4&&plan.devices.front().p==gate.trunk&&
               ranges::count_if(plan.links,[](auto& e){return e.out==1;})==1,
               "ordered cut lost placement or socket in graph projection");
        s.circuits.front().branches={{2,4,{},1}};
        auto fork=physical::supplyTopology(p,s,{"mid"});
        ensure(ranges::count_if(fork.nodes,[&](const auto& n){
            return ranges::count_if(n.exits,[&](int id){
                return fork.arcs[id].channel.medium==logistics::Medium::Belt;
            })==2;
        })==1,"takeoff became a serial pickup");
        physical::bindDestinations(p,s);
        ensure(s.destinations.empty(),"a fork separated shared sources");
        s.circuits.front().branches.clear();
        s.circuits.front().tracks={1,3};
        s.direct.push_back({s.shipments.front(),4});
        physical::bindDestinations(p,s);
        ensure(s.destinations==sharing::Consumers{{0,{"out"}},{1,{"other"}}},
               "direct and belt supplies lost their distinct endpoints");
        s.tracks[1].taps.front().machine=0;
        ensure(regions().size()==1,"a shared producer was split without proving independence");
    };
    check(true);
    ir["modules"][0].update(J{{"count",1},{"cycle",.375}});
    check(false);
    for(string mode:{"auto","strong","none"}){
        using namespace physical;
        ir["signals"]=mode;
        if(mode=="none")ir["regulation"]="off";
        Physical fixture(ir);
        Hardware kit(fixture.hardware,fixture.ir);
        Problem p(fixture.ir,kit);
        SiteDomain order;
        order.requested[{"paced:mid",0,1}]=1;
        auto links=Netlist::contacts(p,order);
        ensure((links.size()==2)==(mode=="auto"),"clock permissions ignored on shared inventory");
        if(links.empty())continue;
        Partition part;
        part.directOrder=order.used;
        part.handoffs=set<Handoff>{{"mid",0,1}};
        Netlist net(p,part);
        ensure(net.carried.at("mid")==1&&net.rate(p,0,"mid")==1,"clocked split lost its residual");
        Mapping map(p,p.limit,false,2,part);
        Arrangement d;
        d.depth=p.limit;d.effort=5;d.partition=part;
        d.floor.width=40;d.floor.height=46;
        for(int i=0;i<int(map.banks.size());++i)d.floor.poses.push_back({{10,7+i*18},0});
        mt19937 rng(0);
        d.plan(map,rng,0);
        Trial trial;
        RouteFeedback feedback;
        d.prepare(map,trial,1);
        d.realize(p,trial,feedback);
        auto& clocks=trial.s.controls;
        ensure(clocks.size()==2&&clocks.at(1).pulses==1&&clocks.at(2).pulses==1,
               "missing completion obligations on split");
        fixture.replay(d.decisions(trial.forks.sites));
    }
}
void contactObligations(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto wet=smallRow("source","water","mid"),sink=smallRow("receiver","mid","out");
    wet["ports"].push_back(pin("other",1));
    wet["fluid_ports"]=J::array({J{{"direction",0},{"role","input"},{"flow_direction","input"},
                                   {"index",1},{"x",1.5},{"y",-.5}}});
    sink["size"]={2,4};
    ir["modules"]={wet,sink};
    ir["nets"]={{"water",{{"kind","fluid"},{"supply",1.},{"demand",0},{"temperature",25}}},
                {"mid",item()},{"other",item(0,1)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    SiteDomain order;
    ensure(Netlist::contacts(p,order).empty()&&order.last.contains({"pin-domain",0,0}),
           "extended endpoints replaced the original proposal");
    Arrangement d;
    d.partition.directOrder[{"pin-domain",0,0}]=1;
    PartitionDomain::reorderEdges(p,d);
    ensure(d.partition.handoffs==set<Handoff>{{"mid",0,1}},"mixed machine excluded from graph");
    for(int turn:{0,1}){
        auto part=d.partition;
        if(turn)part.sites[{"contact-turn",1,0}]=turn;
        Mapping map(p,p.limit,false,2,part);
        auto& b=map.banks.at(0);
        ensure(map.banks.size()==1&&b.direct.size()==1&&b.tracks.size()==3,"lost residual interfaces");
        auto& arm=b.assets.at(b.direct.front().arm);
        ensure(kit.at(arm.name).filters>0,"unfiltered direct coproduct");
        auto& device=b.devices.at(1).second;
        auto q=arm.drop(kit)-device.origin,extent=p.module(1).extent(device.turn);
        ensure(device.turn==turn&&q.x>=0&&q.y>=0&&q.x<extent.x&&q.y<extent.y,"wrong rectangular endpoint");
        auto fluid=ranges::find(b.tracks,string("water"),&Track::key);
        ensure(fluid!=b.tracks.end()&&fluid->dir<0&&fluid->taps.front().arm<0&&fluid->taps.front().p!=arm.p,
               "fluid approach consumed as a hand");
        ensure(map.siteDomain.used==part.sites,"contact choices did not round trip");
        auto placed=d;
        placed.depth=p.limit;placed.effort=5;placed.partition=part;
        placed.floor.width=b.size.x+14;placed.floor.height=b.size.y+14;
        placed.floor.poses={{{7,7},0}};
        mt19937 rng(0);
        placed.plan(map,rng,0);
        Trial trial;
        RouteFeedback feedback;
        placed.prepare(map,trial,1);
        placed.realize(p,trial,feedback);
        auto result=fixture.replay(placed.decisions(trial.forks.sites));
        ensure(result.summary.at("targets")==J{{"other",1.},{"out",1.}},"coproduct lost after routing");
        if(!turn){
            part.sites[{"stops:out",1,0}]=1;
            Mapping split(p,p.limit,false,2,part);
            int stops=0;
            double total=0;
            for(auto& track:split.banks.front().tracks)if(track.key=="out"){
                ++stops;total+=track.rate();
            }
            ensure(stops==2&&abs(total-1)<eps&&split.siteDomain.used==part.sites,
                   "reopening a stop changed the gross output");
        }
    }
    Blocked blocked(Conflict::Interface,"stroke");
    blocked.owners={0,1};
    auto scope=blocked.dependencies({{{"contact",1,0},2},{{"tap:other",0,0},1},{{"perimeter",4,0},1}});
    ensure(scope.size()==2&&!scope.contains({"perimeter",4,0}),"conflict widened to an unrelated component");
}
void deliveryComplement(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto supply=smallRow("supply","feed","x");
    supply.update(J{{"count",2},{"crafts",2.}});
    ir["modules"]={supply,smallRow("user","x","out")};
    ir["nets"]={{"feed",item(2)},{"x",item(0,1)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    FactoryState s;
    s.width=32;s.height=18;
    for(int id=0;id<3;++id){
        s.machines.push_back({{},0,1.});
        s.assets.push_back({{1,id},kit.pick("x",1.,1).arm->name,0,0,"x"});
        s.tracks.push_back({"x",id,1,1,{{id,{0,id},id==2?-1.:1.,id}}});
    }
    s.circuits={{"x",false,1,{0,2},0,0},{"x",false,1,{1},0,1}};
    auto graph=TransportSearch::capture(p,s,{"x"});
    ensure(graph->station[1]<0&&graph->edges("x").size()==1,"delivery froze the internal route");
    graph->explicitKeys.insert("x");
    auto internal=graph->project();
    ensure(internal.links.size()==1,"external discharge became an internal source");
    s.circuits.clear();
    allocate(p,s,0,{}, {},nullptr,{}, {},nullptr,internal);
    ensure(s.circuits.size()==2&&s.circuits.front().network&&s.circuits.back().output==1&&
           s.circuits.back().tracks==vector<int>{1},"unaccounted delivery complement");
}
void fractionalSupply(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="none";
    auto s=smallRow("source","feed","part");
    s.update(J{{"count",3},{"crafts",2.5}});
    ir["modules"]={s,smallRow("a","part","first"),smallRow("b","part","second",1.5)};
    ir["nets"]={{"feed",item(2.5)},{"part",item()},{"first",item(0,1)},{"second",item(0,1)}};
    Physical fixture(ir);
    Hardware devices(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,devices);
    Partition choice;
    choice.handoffs.emplace();
    auto check=[&](bool separate){
        choice.supplyTails=separate;
        Netlist net(p,choice);
        SupplyPlan plan;
        double produced=0;
        for(int i=0;i<3;++i){
            double q=net.rate(p,i,"part");
            ensure(q>0&&q<=p.module(i).cap,"supplier over capacity or unused");
            plan.sources.push_back({i,i,-1,q});
            produced+=q;
        }
        plan.add({"first"},{3,3,3,3,1,1});
        plan.add({"second"},{4,4,4,4,1.5,1.5});
        ensure(nearly(produced,2.5)&&plan.independent().size()==(separate?2:0),
               "lost a feasible whole-machine supply cut or changed total production");
        plan.demands.clear();
        plan.total=0;
        plan.add({"first"},{3,3,3,3,1.5,1.5});
        plan.add({"second"},{4,4,4,4,1,1});
        ensure(plan.independent().size()==(separate?2:0),"goal order forced a fractional split");
    };
    check(false);
    check(true);
    check(false);
}
void sharedOutlet(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="none";
    auto a=smallRow("a","feed","mid"),b=smallRow("b","mid","out");
    a.update(J{{"count",2},{"crafts",1.5}});
    ir["modules"]={a,b};
    ir["nets"]={{"feed",item(1.5)},{"mid",item(0,.5)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware hwSet(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hwSet);
    ensure(p.retention.empty()&&p.outgoing("mid")==.5,"a delivery created a protected inventory");
    auto check=[&](const Partition& pick,double direct){
        Netlist net(p,pick);
        double supply=net.rate(p,0,"mid")+net.rate(p,1,"mid"),need=-net.rate(p,2,"mid");
        ensure(nearly(supply,1.5-direct)&&nearly(need,1-direct)&&nearly(net.carried.at("mid"),supply)&&
               nearly(supply-need,p.outgoing("mid")),"direct contact lost the external share");
    };
    Partition pick;
    check(pick,1.);
    pick.partial=true;
    check(pick,.75);
    pick.partial=false;
    pick.handoffs.emplace();
    check(pick,0.);
    pick.handoffs->emplace("mid",0,2);
    check(pick,.75);
}
void inventoryDestinations(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="strong";ir["regulation"]="quota";
    auto a=smallRow("a","feed","x"),b=smallRow("b","x","y");
    a["ports"][1]["amount"]=2;
    b.update(J{{"count",2},{"crafts",2.}});
    ir["modules"]={a,b,smallRow("c","y","one"),smallRow("d","y","two")};
    ir["nets"]={{"feed",item(1)},{"x",item()},{"y",item()},
                {"one",item(0,1)},{"two",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    FactoryState s;
    for(int id=0;id<5;++id)s.machines.push_back({{},0,1.});
    auto leg=[&](const string& key,int from,int to){
        int i=int(s.tracks.size());
        s.tracks.push_back({key,from,1,1,{{from,{0,i},1.,i}}});
        s.tracks.push_back({key,to,1,1,{{to,{1,i},-1.,i+1}}});
        s.circuits.push_back({key,false,1,{i,i+1},0,0});
        s.shipments.push_back({key,from,to,1});
    };
    leg("x",0,1);leg("x",0,2);
    leg("y",1,3);leg("y",2,4);
    bindDestinations(p,s);
    ensure(s.destinations.at(1)==sharing::Delivery{"one"}&&s.destinations.at(2)==sharing::Delivery{"two"},
           "identical conversions did not refine downstream goals");
    bool blocked=false;
    try{checkInventorySharing(p,s);}catch(const Blocked& e){blocked=e.conflict==Conflict::Controls&&e.net=="x";}
    ensure(blocked,"independent belts bypassed shared source control");
    PortPlan disconnected;
    disconnected.links={{0,0,1,0},{2,0,3,0}};
    s.width=48;s.height=24;
    s.network=make_shared<const BeltNetwork>(p,s,disconnected);
    s.circuits.erase(s.circuits.begin()+1);
    s.circuits.front().network=true;
    s.circuits.front().tracks={0,1,2,3};
    bindDestinations(p,s);
    blocked=false;
    try{checkInventorySharing(p,s);}catch(const Blocked& e){blocked=e.conflict==Conflict::Controls&&e.net=="x";}
    ensure(blocked,"one network record hid disjoint uncontrolled outlets");
    // A fork upstream of both extra deposits does not allocate either
    // deposit. Weak connectivity alone would accept this counterexample.
    auto connected=s;
    connected.tracks[0].taps[0].amount=connected.tracks[2].taps[0].amount=.5;
    connected.tracks.push_back({"x",0,1,1,{{0,{4,4},1.,8}}});
    connected.circuits.front().tracks.insert(connected.circuits.front().tracks.begin(),8);
    auto fork=disconnected;
    fork.devices.push_back({{12,10},1,1,kit.belts.at(1).splitter});
    fork.links.insert(fork.links.begin(),{{8,0,-1,0},{-1,0,0,0},{-1,1,2,0}});
    connected.network=make_shared<const BeltNetwork>(p,connected,fork);
    bindDestinations(p,connected);
    blocked=false;
    try{checkInventorySharing(p,connected);}catch(const Blocked& e){blocked=e.conflict==Conflict::Controls&&e.net=="x";}
    ensure(blocked,"upstream fork claimed downstream injections");
    // Independently reconstruct the ordered export. No quota or reader
    // is required for a player to request strong distribution.
    auto contract=fixture.ir;
    contract["regulation"]="off";
    J layout={{"entities",J::array()},{"ports",J::array()},{"machines",{{"a"},{"b"},{"b"},{"c"},{"d"}}}};
    J x={{"key","x"},{"assets",{10,11,12,13}},{"segments",{{10,11,0,0,1},{12,13,0,0,1}}},
         {"taps",{{1,10,1,1},{2,11,2,-1},{1,12,3,1},{3,13,4,-1}}}};
    layout["paths"]=J::array({x,J{{"key","y"},{"assets",{14,15}},{"taps",{{2,14,5,1},{4,15,6,-1}}}},
                                  J{{"key","y"},{"assets",{16,17}},{"taps",{{3,16,7,1},{5,17,8,-1}}}}});
    blocked=false;
    try{signals::assess(contract,layout,J::array(),J::array());}
    catch(const invalid_argument& e){blocked=string(e.what()).find("uncontrolled shared inventory")!=string::npos;}
    ensure(blocked,"export audit skipped unmetered strong control");
    // Split only the source inventory. The two outlet rates, routes and
    // distinct customers are identical. Neither producer now has a choice.
    {
        auto separate=ir;
        auto& source=separate["modules"][0];
        source["ports"][0]["amount"]=.5;
        source["ports"][1]["amount"]=1.;
        auto second=source;
        second["id"]="e";
        separate["modules"].push_back(second);
        separate["regulation"]="off";
        Physical independent(separate);
        Problem next(independent.ir,kit);
        auto paired=s;
        paired.machines.push_back({{},0,1.});
        paired.tracks[2].group=paired.tracks[2].taps[0].machine=paired.shipments[1].from=5;
        paired.network=make_shared<const BeltNetwork>(next,paired,disconnected);
        bindDestinations(next,paired);
        checkInventorySharing(next,paired);
        auto exported=layout;
        exported.at("machines").push_back(J::array({"e"}));
        exported.at("paths")[0]["taps"][2][0]=6;
        signals::assess(independent.ir,exported,J::array(),J::array());
    }
    // Put both outputs into one connected supply. Each side of x now
    // serves the same two end customers. Recompute, do not reuse the cut.
    s.circuits.pop_back();
    s.circuits.back().tracks={4,6,5,7};
    bindDestinations(p,s);
    checkInventorySharing(p,s);
}
void inventoryRatios(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="strong";
    auto source=smallRow("a","feed","x"),c=smallRow("c","x","one"),d=smallRow("d","x","two");
    source["ports"][1]["amount"]=6;
    for(auto* row:{&c,&d})row->update(J{{"count",3},{"crafts",3.}});
    ir["modules"]={source,c,d};
    ir["nets"]={{"feed",item(1)},{"x",item()},{"one",item(0,3)},{"two",item(0,3)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    FactoryState s;
    for(int id=0;id<7;++id)s.machines.push_back({{},0,1.});
    for(int i=0;i<8;++i)s.tracks.push_back({"x",i,1,1,{{max(0,i-1),{0,i},i<2?3.:-1.,i}}});
    s.circuits={{"x",false,1,{0,2,3,5},0,0},{"x",false,1,{1,4,6,7},0,0}};
    bool blocked=false;
    try{checkInventorySharing(p,s);}catch(const Blocked& e){blocked=e.conflict==Conflict::Controls&&e.net=="x";}
    ensure(blocked,"distinct 2:1 and 1:2 meters credited as 1:1");
    s.tracks[0].taps[0].amount=2;s.tracks[1].taps[0].amount=4;
    s.circuits[0].tracks={0,2,5};s.circuits[1].tracks={1,3,4,6,7};
    checkInventorySharing(p,s);
}
void sharedGoalMix(){
    // Same set of customers on both sides. A balanced passive root
    // enforces the contract only for equal loads or equal percentages.
    auto passive=[](double a,double b,bool swapFirst){
        fcc::sharing::Passage graph;
        vector<int> order{0};
        graph.inject(0,77);
        for(int side=0;side<2;++side){
            double load=side?b:a;
            int base=1+5*side;
            for(int i=0;i<5;++i)order.push_back(base+i);
            graph.connect(0,base,load);
            graph.connect(base,base+1,load/2);
            graph.connect(base,base+2,load/2);
            graph.connect(base+2,base+3,load/4);
            graph.connect(base+2,base+4,load/4);
        }
        graph.propagate(order);
        for(int side=0;side<2;++side){
            double load=side?b:a;
            int base=1+5*side;
            graph.claim({side&&swapFirst?"B":"A"},base+1,load/2,true);
            graph.claim({side&&swapFirst?"A":"B"},base+3,load/4,true);
            graph.claim({"C"},base+4,load/4,true);
        }
        graph.attribute(order,graph.obligations);
        return graph.separated(order);
    };
    ensure(passive(4,2,false)&&passive(3,3,true)&&!passive(4,2,true),
           "equal reachable goal sets erased unequal service obligations");
    // A gets the whole left leg and half of the right leg. The shared
    // customer does not prevent either fork from splitting its own input.
    fcc::sharing::Passage graph;
    vector<int> order{0,1,2,3,4};
    graph.inject(0,1);
    graph.connect(0,1,2);graph.connect(0,2,2);
    graph.connect(2,3,1);graph.connect(2,4,1);
    graph.propagate(order);
    graph.claim({"A"},1,2,true);graph.claim({"A"},3,1,true);graph.claim({"B"},4,1,true);
    graph.attribute(order,graph.obligations);
    ensure(graph.separated(order)&&graph.forks.size()==2,"a shared goal excluded legal half splits");
}
void residualTransfers(){
    using namespace physical;
    // Three sources of two and two consumers of three have no nontrivial
    // independent partition. The middle segment carries one unit.
    TrunkWalk walk{{},{},4.};
    auto put=[&](int x,double q){
        SupplyStop stop;stop.source=q>0;stop.tap(q);
        walk.stops.push_back({int(walk.stops.size()),{x,0},{x,0},stop});
    };
    put(0,2);put(20,2);put(3,-3);put(2,2);put(21,-3);
    SupplyChoices choices{1};
    vector<int> original{0,1,2,3,4};
    auto better=walk.propose(choices);
    ensure(ranges::is_permutation(original,better)&&walk.score(better)<walk.score(original),
           "a nonzero regional balance blocked a shorter trunk");
    ensure(!isfinite(walk.score({0,1,3,2,4}))&&!isfinite(walk.score({0,2,1,3,4})),
           "a trunk borrowed unavailable throughput or capacity");
    walk.planned[9]=6;walk.stops[4].flow.peaks[9]=5;
    ensure(!isfinite(walk.score(original)),"last injection ignored downstream peak");
    // A blocked nearest walk must leave the original order available.
    TrunkWalk dead{{},{},3.};
    for(auto q:{2.,-2.,3.,-3.}){
        SupplyStop stop;stop.source=q>0;stop.tap(q);
        int i=int(dead.stops.size());
        dead.stops.push_back({i,{i,0},{i,0},stop});
    }
    ensure(dead.propose(choices)==vector<int>{0,1,2,3},"a feasible incumbent was discarded");
}
void downstreamInjection(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="strong";ir["regulation"]="off";
    auto a=smallRow("a","feed","x"),b=smallRow("b","feed","x");
    auto c=smallRow("c","x","one"),d=smallRow("d","x","two");
    a["ports"][1]["amount"]=4;
    c.update(J{{"count",2},{"crafts",2.}});
    d.update(J{{"count",3},{"crafts",3.}});
    ir["modules"]={a,b,c,d};
    ir["nets"]={{"feed",item(2)},{"x",item()},{"one",item(0,2)},{"two",item(0,3)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    FactoryState s;
    s.width=48;s.height=24;
    for(int id=0;id<7;++id)s.machines.push_back({{},0,1.});
    for(int i=0;i<8;++i)s.tracks.push_back({"x",i,1,1,{{max(0,i-1),{0,i},i<2?2.:i==2?1.:-1.,i}}});
    s.circuits={{"x",false,1,{0,1,2,3,4,5,6,7},0,0}};
    s.circuits.front().network=true;
    PortPlan split;
    for(int y:{6,14})split.devices.push_back({{12,y},1,1,kit.belts.at(1).splitter});
    // A injects twice. Each fork sends exactly one unit to each goal.
    // B contributes one more only after the first fork on the D side.
    split.links={{0,0,-1,0},{-1,0,3,0},{-1,1,2,0},{2,0,5,0},{5,0,6,0},
                 {1,0,-2,0},{-2,0,4,0},{-2,1,7,0}};
    s.network=make_shared<const BeltNetwork>(p,s,split);
    bindDestinations(p,s);
    checkInventorySharing(p,s);
    J layout={{"entities",J::array()},{"ports",J::array()},
              {"machines",{{"a"},{"b"},{"c"},{"c"},{"d"},{"d"},{"d"}}}};
    J x={{"key","x"},{"assets",{10,11,12,13,14,15,16,17,18,19}},
         {"segments",{{10,12,0,0,2},{11,13,0,0,2},{12,15,0,0,1},{12,14,1,0,1},{14,17,0,0,2},
                      {17,18,0,0,1},{13,16,0,0,1},{13,19,1,0,1}}},
         {"taps",{{1,10,1,2},{1,11,2,2},{2,14,3,1},{3,15,4,-1},{4,16,5,-1},
                  {5,17,6,-1},{6,18,7,-1},{7,19,8,-1}}}};
    layout["paths"]=J::array({x});
    auto& entities=layout["entities"];
    for(int id=1;id<=19;++id)entities.push_back({{"entity_number",id},
        {"name",id<9?"inserter":id==12||id==13?"splitter":"transport-belt"}});
    auto audit=signals::assess(fixture.ir,layout,entities,J::array());
    ensure(audit.at("audit").at("balanced_forks")==2,"downstream supply changed the two upstream obligations");
    auto& segments=layout["paths"][0]["segments"];
    segments[2][4]=.75;segments[3][4]=1.25;
    bool refused=false;
    try{signals::assess(fixture.ir,layout,entities,J::array());}
    catch(const invalid_argument& e){refused=string(e.what()).find("uncontrolled shared inventory")!=string::npos;}
    ensure(refused,"different upstream shares passed an independent signal check");
}
void constrainedJunction(const J& hw){
    using namespace physical;
    for(double unit:{1.,1.e-6,1.e-10}){
        CapacityFlow locked;
        int fork=locked.node(),a=locked.node(),b=locked.node();
        auto left=locked.link(fork,a,10.,4*unit),right=locked.link(fork,b,10.,3*unit);
        auto movable=locked;
        movable.link(b,a,unit);
        ensure(!locked.equalize({{left,right}},{})&&movable.equalize({{left,right}},{})&&
               fcc::rates::balanced(movable.amount(left),0.,movable.amount(right))&&
               !fcc::rates::balanced(4*unit,-3.5*unit,0.),"absolute tolerance manufactured an equal service");
    }
    auto ir=smallPlant(hw);
    ir["signals"]="strong";
    auto g=smallRow("g","feed","x");
    g["ports"][1]["amount"]=4;
    ir["modules"]={g,smallRow("a","x","one",2),smallRow("b","x","two",2)};
    ir["nets"]={{"feed",item(1)},{"x",item()},{"one",item(0,1)},{"two",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    auto spec=kit.arms.front();
    kit.arms.clear();
    auto add=[&](string name,double speed,int reach){
        spec.name=name;spec.reach=reach;spec.hand=1;spec.full=false;spec.swings=speed;
        spec.rings.clear();spec.weight=int(10*speed);
        kit.arms.push_back(spec);
    };
    add("supply",5,2);add("small",.7,1);add("large",1.1,1);
    Problem p(fixture.ir,kit);
    FactoryState seed;
    seed.width=48;seed.height=24;
    for(int j=0;j<3;++j)seed.machines.push_back({{},0,1.});
    for(int i:{0,1,1,2,2,2}){
        int id=int(seed.tracks.size());
        seed.assets.push_back({{1,id},i==0?"supply":i==1?"large":"small",0,0,"x"});
        seed.tracks.push_back({"x",id,1,1,{{i,{0,id},i==0?4.:i==1?-1.:-2./3,id}}});
    }
    PortPlan plan;
    for(int y:{6,12,18})plan.devices.push_back({{12,y},1,1,kit.belts.at(1).splitter});
    plan.links={{0,0,-1,0},{-1,0,-2,0},{-1,1,-3,0},{-2,0,1,0},{-2,1,3,0},
                {-3,0,2,0},{-3,1,4,0},{4,0,5,0}};
    plan.pooled.insert("x");
    // Free service fits all existing hands. Equal service requires one
    // full unit on B's first arm, which is currently limited to 0.7.
    auto state=seed;
    BeltNetwork free(p,state,plan);
    ensure(state.assets[3].name=="small"&&-state.tracks[3].rate()<1.,"free witness forced an upgrade");
    for(auto& d:plan.devices)d.equalLoad=true;
    auto replay=PortPlan::read(plan.encode(),seed.width*seed.height);
    ensure(plan==replay,"lost equal service on replay");
    state=seed;
    BeltNetwork balanced(p,state,replay);
    ensure(state.assets[3].name=="large"&&abs(state.tracks[3].rate()+1)<eps,
           "a free positive flow prevented the equal-service arm change");
    for(int j:{1,3,5})ensure(abs(balanced.streams[j].at("x").rate-balanced.streams[j+1].at("x").rate)<eps,
                             "a later flow edit undid a sibling's equal load");
    // The free witness still fits, but B now requires a filter, which
    // the only faster replacement cannot provide.
    p.modules[2].filtered.insert("x");
    kit.arms[1].filters=1;
    kit.arms.back().filters=0;
    state=seed;
    bool refused=false;
    try{BeltNetwork denied(p,state,replay);}catch(const Blocked& e){refused=e.conflict==Conflict::Capacity;}
    ensure(refused&&state.assets[3].name=="small"&&abs(state.tracks[3].rate()+2./3)<eps,
           "an impossible equal-service projection changed its parent");
    state.machines[2].actual=Module::Reading{1.1,155000};
    ensure(!ContactFlow(p,state,"x").movableReceiver(2),"spare contested withdrawal became movable");
}
void pooledJunction(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto g=smallRow("g","feed","x"),a=smallRow("a","feed","x");
    g["ports"][1]["amount"]=2;a["ports"][1]["amount"]=4;
    ir["modules"]={g,a,smallRow("c","x","out",4),smallRow("d","x","out",2)};
    ir["nets"]={{"feed",item(2)},{"x",item()},{"out",item(0,2)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    FactoryState s;
    s.width=48;s.height=24;
    for(int j=0;j<4;++j)s.machines.push_back({{},0,1.});
    auto station=[&](int machine,double rate){
        int id=int(s.tracks.size());
        auto arm=ranges::find_if(kit.arms,[&](auto& type){
            Asset asset{{},type.name,0,0,"x"};
            return !type.full&&asset.movingRate(kit,"x",kit.count(),false)>=4.;
        });
        ensure(arm!=kit.arms.end(),"no suitable physical arm");
        s.assets.push_back({{1,id},arm->name,0,0,"x"});
        s.tracks.push_back({"x",id,1,1,{{machine,{0,id},rate,id}}});
    };
    station(0,2);station(1,2);station(1,2);station(2,-4);station(3,-2);
    PortPlan plan;
    plan.devices.push_back({{12,10},1,1,kit.belts.at(1).splitter});
    plan.links={{0,0,-1,0},{-1,0,1,0},{-1,1,2,0},{1,0,3,0},{2,0,4,0}};
    bool blocked=false;
    try{BeltNetwork locked(p,s,plan);}catch(const Blocked& e){blocked=e.conflict==Conflict::Capacity;}
    ensure(blocked,"the initial 2/2 forces a dead branch");
    auto original=s;
    {
        auto local=s;
        local.tracks[4].intakeOrder=1;
        local.circuits={{"x",false,1,{0,4},0,0},{"x",false,1,{1,2,3},0,0}};
        auto graph=TransportSearch::capture(p,local,{"x"});
        ensure(graph->station[4]<0&&graph->station[0]<0&&graph->edges("x").size()==2,
               "pinned receiver froze an independent route or lost its source");
        auto pinned=graph->graph.service.front();
        graph->release({"x"});
        ensure(!pinned.empty()&&!graph->graph.service.front().empty()&&graph->edges("x").empty(),
               "rewiring a local circuit removed a fixed service");
        PortPlan part;
        part.links={{1,0,2,0},{2,0,3,0}};
        local.circuits.clear();
        allocate(p,local,0,{}, {},nullptr,{}, {},nullptr,part);
        ensure(local.circuits.size()==2&&local.circuits[0].network&&!local.circuits[1].network&&
               local.circuits[1].tracks==vector<int>{0,4},"residual stations lost or used twice");
        auto restored=TransportSearch::capture(p,local,{"x"});
        ensure(restored->project()==part,"projected protected stations into editable network");
    }
    plan.pooled.insert("x");
    auto replay=PortPlan::read(plan.encode(),s.width*s.height);
    ensure(plan==replay,"lost shared inventory decision");
    for(auto selected:{plan,replay}){
        auto state=original;
        BeltNetwork net(p,state,selected);
        auto rate=[&](int id){return state.tracks[id].rate();};
        ensure(abs(rate(1)-3)<eps&&abs(rate(2)-1)<eps&&abs(rate(0)-2)<eps&&
               abs(rate(3)+4)<eps&&abs(rate(4)+2)<eps&&
               abs(net.streams[1].at("x").rate-1)<eps&&abs(net.streams[2].at("x").rate-1)<eps,
               "failed to share inventory across both outlets");
    }
    auto bad=plan;
    bad.pooled.insert("out");
    blocked=false;
    try{BeltNetwork unknown(p,s,bad);}catch(const Blocked& e){blocked=e.conflict==Conflict::Interface;}
    ensure(blocked,"foreign inventory accepted");
    {
        // One customer, two receiving hands and 10% spare machine speed.
        // The fixed 3/3 split would leave the first branch at zero.
        auto receipt=ir;
        auto h=smallRow("h","feed","x"),n=smallRow("n","feed","x");
        h["ports"][1]["amount"]=3;
        receipt["modules"]={g,h,n,smallRow("c","x","out",6)};
        receipt["nets"]["feed"]=item(3);
        receipt["nets"]["out"]=item(0,1);
        Physical single(receipt);
        Problem one(single.ir,kit);
        auto state=original;
        state.tracks[1].taps.front().amount=3;
        state.tracks[2].taps.front().machine=2;
        state.tracks[2].taps.front().amount=1;
        for(int i:{3,4}){
            state.tracks[i].taps.front().machine=3;
            state.tracks[i].taps.front().amount=-3;
        }
        state.machines[3].hits=0;
        state.machines[3].actual=Module::Reading{1.1,155000};
        BeltNetwork net(one,state,plan);
        ensure(!one.feeds.contains("x")&&abs(state.tracks[3].rate()+4)<eps&&
               abs(state.tracks[4].rate()+2)<eps,"spare speed froze a single user's gross consumption");
        receipt["signals"]="strong";
        receipt["nets"]["out"]=item();
        for(auto k:{"final1","final2"}){
            receipt["nets"][k]=item(0,1);
            receipt["modules"].push_back(smallRow(k,"out",k,.5));
        }
        Physical downstream(receipt);
        Problem chain(downstream.ir,kit);
        ensure(chain.feeds.contains("x")&&ContactFlow(chain,state,"x").movableReceiver(3),
               "two downstream goals duplicated a single receiving inventory");
        // The same distinction must survive the earlier partition gate.
        // Two suppliers provide 2 and 4. The single recipient starts at
        // 3+3 and has spare speed. It subsequently serves two final goals.
        receipt["modules"].erase(2);
        receipt["modules"][1]["ports"][1]["amount"]=4.;
        receipt["modules"][2]["cycle"]=.75/1.1;
        receipt["nets"]["feed"]=item(2);
        Physical linear(receipt);
        Problem serial(linear.ir,kit);
        auto paths=original;
        paths.machines.resize(5,Machine{{},0,1.});
        paths.tracks.erase(paths.tracks.begin()+2);
        paths.tracks[1].taps[0].amount=4;
        for(int i:{2,3}){
            auto& tap=paths.tracks[i].taps[0];
            tap.amount=-3;
            paths.tracks[i].group=tap.machine=2;
        }
        const SupplyGroups groups{{0,2},{1,3}};
        auto projected=paths;
        ensure(projectPaths(serial,projected,"x",groups,kit.lane("x"))&&
               projected.tracks[2].rate()==-2&&projected.tracks[3].rate()==-4,"no 2+4 projection");
        ensure(serial.feeds.contains("x")&&!serial.competingDraw("x")&&
               variablePins(serial,paths,"x",{0,1,2,3}),"downstream goals froze the preceding partition");
        SupplyChoices choices{receipt.at("optimization").at("passes").get<size_t>()-1};
        allocate(serial,paths,0,{},{},&choices,groups,{{"x",groups}});
        ensure(choices.partitions.at("x").variable&&paths.circuits.size()==2&&
               paths.tracks[2].rate()==-2&&paths.tracks[3].rate()==-4,"missing two independent lines");
        checkInventorySharing(serial,paths);
        // Keep the recipe and total consumption. Two copies of the
        // same step may now feed different customers and compete.
        receipt["modules"][2]["count"]=2;
        Physical doubled(receipt);
        Problem two(doubled.ir,kit);
        auto rivals=original;
        rivals.machines.resize(6,Machine{{},0,1.});
        rivals.machines[2].load=rivals.machines[3].load=.5;
        rivals.tracks.erase(rivals.tracks.begin()+2);
        rivals.tracks[1].taps[0].amount=4;
        for(int i:{2,3})rivals.tracks[i].taps[0].amount=-3;
        ensure(two.competingDraw("x")&&!variablePins(two,rivals,"x",{0,1,2,3})&&
               !projectPaths(two,rivals,"x",groups,kit.lane("x")),
               "separate receivers inherited a shared withdrawal");
    }
    {
        // Reprice only a full-hand deposit preserving the chosen two
        // layers. An unstacked fast hand is not a witness for that cut.
        auto stacked=kit;
        stacked.beltStacks["x"]=2;
        auto state=original;
        auto arm=kit.at(state.assets[1].name);
        arm.full=true;arm.hand=2;arm.beltStack=2;arm.swings=1.25;arm.name="slow-full";
        stacked.arms.push_back(arm);
        for(int id:{0,1,2}){
            state.assets[id].name=arm.name;
            state.assets[id].stack=2;
        }
        state.tracks[0].taps.front().amount=1;
        state.tracks[4].taps.front().amount=-1;
        Problem limited(fixture.ir,stacked);
        bool shortfall=false;
        try{BeltNetwork denied(limited,state,plan);}catch(const Blocked& e){shortfall=e.conflict==Conflict::Capacity;}
        ensure(shortfall,"non-stacking arm replaced a full-hand deposit");
        arm.swings=1.875;arm.name="fast-full";
        stacked.arms.push_back(arm);
        BeltNetwork net(limited,state,plan);
        ensure(state.assets[1].name==arm.name&&state.assets[1].stack==2&&
               state.assets[2].name=="slow-full"&&state.tracks[1].rate()>3.,
               "a compatible faster full-hand deposit was not considered");
    }
    cout<<"junction ledger frozen=blocked pooled=3/1 delivered=4/2 replayed\n";
}
void inventoryCircuits(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["modules"]=J::array({smallRow("maker","feed","out")});
    ir["nets"]={{"feed",item(1)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    Mapping m(p,1);
    Arrangement d;
    d.floor={36,24,{{{12,8},0}}};
    auto base=d.stations(m);
    auto id=int(ranges::find(base.tracks,"out",&Track::key)-base.tracks.begin());
    auto& first=base.tracks.at(id).taps.front();
    // Fix the physical station set for the allocation test. Both deposits
    // must be charged against the same machine and the same output contract.
    first.amount=.5;
    auto other=base.tracks[id];
    int second=int(base.tracks.size());
    auto& tap=other.taps.front();
    tap.p.y+=2;
    auto arm=base.assets.at(tap.arm);
    arm.p.y+=2;
    tap.arm=int(base.assets.size());
    base.assets.push_back(arm);
    base.tracks.push_back(other);
    SupplyGroups outlets{{id},{second}};
    InternalStations split{{"out",outlets}};
    SupplyChoices choices{7};
    auto state=base;
    allocate(p,state,0,{},{},&choices,{},split);
    auto& cursor=choices.partitions.at("out");
    size_t work=100;
    bool seen=false;
    while(auto offer=cursor.next(work))seen|=*offer==outlets;
    ensure(seen,"two real hands at one inventory forced onto one belt");
    auto bill=solve_static({p,state});
    Dependencies inventories(m.banks.size());
    sharedFactors(inventories,state);
    auto common=ranges::find(inventories.factors,Dependencies::Kind::Inventory,&Dependencies::Factor::kind);
    ensure(common!=inventories.factors.end()&&common->key=="out"&&common->pins.size()==2&&
           common->pins.front().entity==common->pins.back().entity&&
           common->pins.front().track!=common->pins.back().track,"lost gross inventory relation");
    double total=0;
    for(auto& shipment:bill.shipments)if(shipment.key=="out")total+=shipment.rate;
    ensure(total==1&&ranges::count_if(state.circuits,[](auto& c){return c.key=="out";})==2,
           "double credit for shared inventory");
    base.tracks[second].taps[0].arm=base.tracks[id].taps[0].arm;
    ensure(!coupledGroups(p,base,"out",{id,second},outlets,false),"same hand sold to two tracks");
}
void endpointOrders(const J& hw){
    auto ir=smallPlant(hw);
    ir["optimization"].update(J{{"rounds",1},{"passes",12}});
    auto a=smallRow("a","feed","mid"),b=smallRow("b","mid","out");
    for(auto row:{&a,&b})row->update(J{{"count",2},{"crafts",2.}});
    ir["modules"]={a,b};
    ir["nets"]={{"feed",item(2)},{"mid",item()},{"out",item(0,2)}};
    Physical fixture(ir);
    physical::Hardware hardware(fixture.hardware,fixture.ir);
    physical::Problem p(fixture.ir,hardware);
    physical::SiteDomain order;
    {
        // Two pairs of nearby endpoints. Capacity permits collecting all
        // deposits, but doing so would double back across the gap.
        physical::FactoryState s;
        for(auto [x,q]:{pair{0,1.},pair{40,1.},pair{3,-1.},pair{43,-1.}}){
            physical::Track track{"mid",x,1};
            track.taps.push_back({-1,{x,1},q,-1});
            s.tracks.push_back(track);
        }
        auto schedule=[&](bool lanes){
            s.circuits={{"mid",false,1,{0,1,2,3},0.,0.}};
            s.circuits.front().laneSupply=lanes;
            mt19937 rng(0);
            physical::SupplyChoices choices{2};
            physical::orderStops(p,s,rng,0,&choices);
            ensure(!choices.cursors.empty(),"lost alternative station prefixes");
            auto& path=s.circuits.front().tracks;
            ensure((path[1]>=2)==!lanes,"confused serial ordering with the two-lane deposit constraint");
        };
        schedule(false);
        schedule(true);
    }
    {
        using namespace physical;
        Arrangement serial;
        serial.depth=1;serial.effort=5;serial.opposed=false;
        serial.partition.handoffs.emplace();
        Mapping m(p,serial.depth,serial.opposed,serial.gap,serial.partition);
        auto& floor=serial.floor;
        floor.width=16;floor.height=12;
        for(auto& bank:m.banks){
            floor.poses.push_back({{6,floor.height-6},0});
            floor.width=max(floor.width,bank.size.x+12);floor.height+=bank.size.y+6;
        }
        mt19937 rng(0);
        SupplyChoices options{2};
        serial.plan(m,rng,0,&options);
        ensure(serial.internal.empty()&&options.internal.at("mid").size()==2,
               "a serial parent froze its first minimum-cost pairing");
        auto split=serial;
        split.internal["mid"]=options.internal.at("mid").front().groups;
        SupplyChoices next{2};
        split.plan(m,rng,0,&next,&serial);
        ensure(split.chains.size()==serial.chains.size()+1,"selected partition did not rebuild circuits");
        ensure(split.chains.front()==serial.chains.front()&&split.chains.back()==serial.chains.back()&&
               next.cursors.size()>=split.chains.size(),"regrouping replaced or froze another material");
        Trial trial;
        RouteFeedback feedback;
        split.prepare(m,trial,1);
        // Verify the strict area comparison on the same physical leaf,
        // independently of which neighbors a search happens to visit.
        int lower=0,observed=0;
        J bound;
        ensure(!overArea(INT_MAX,split,m,trial.s,lower,bound)&&bound.at("area_lower_bound")==lower,
               "unjustified area rejection");
        J tight,equal;
        ensure(lower>0&&overArea(lower-1,split,m,trial.s,observed,tight)&&observed==lower&&
               tight.at("limit")==lower-1&&!overArea(lower,split,m,trial.s,observed,equal)&&observed==lower,
               "area limit must exclude strictly larger leaves only");
        split.realize(p,trial,feedback);
        ensure(lower<=trial.value.bodyArea,"area bound exceeded the routed body");
        fixture.replay(split.decisions(trial.forks.sites));
        auto& groups=split.internal.at("mid");
        groups.back().back()=groups.front().back();
        bool rejected=false;
        try{split.bind(m);}catch(const Blocked&){rejected=true;}
        ensure(rejected,"replayed a duplicate station");
    }
    auto aligned=physical::handoffFlows(p,physical::Netlist::transferable,order);
    ensure(aligned.contains({"mid",0,2})&&aligned.contains({"mid",1,3}),"missing aligned endpoints");
    auto orders=physical::PartitionDomain::permutations(p,{},order.last);
    ensure(orders.product.next(),"missing another endpoint order");
    auto crossed=orders.at(orders.product.value);
    auto subsets=physical::PartitionDomain::reorderEdges(p,crossed);
    ensure(*crossed.partition.handoffs==set<physical::Handoff>{{"mid",0,3},{"mid",1,2}},
           "a machine ID fixed its direct partner");
    set<set<physical::Handoff>> seen;
    while(subsets.product.next()){
        auto d=subsets.at(subsets.product.value);
        physical::Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
        auto& chosen=*d.partition.handoffs;
        seen.insert(chosen);
        ensure(m.graph.components.size()==chosen.size()&&
               abs(m.graph.carried.at("mid")+double(chosen.size())-2.)<1e-9,
               "lost the residual belt load of a crossed direct assignment");
    }
    ensure(seen.size()==3,"a failed matching could hide an edge subset");
    {
        // The belt joins 0 to 3. That pair is NOT among the direct edges.
        // Without the belt the middle contact would be forced to zero.
        using namespace physical;
        Arrangement open;
        open.depth=p.limit;
        open.partition.directOrder[{"window-support:mid",0,2}]=1;
        auto sets=PartitionDomain::reorderEdges(p,open);
        set<Handoff> wanted{{"mid",0,2},{"mid",1,2},{"mid",1,3}};
        bool reached=false;
        int masks=0;
        while(sets.product.next()){
            auto node=sets.at(sets.product.value);
            ++masks;
            if(*node.partition.handoffs!=wanted)continue;
            reached=true;
            auto& part=node.partition;
            part.sites[{"belt-pin:mid",0,1}]=1;
            part.sites[{"belt-pin:mid",3,0}]=1;
            Mapping map(p,p.limit,false,2,part);
            double q=map.graph.rate(p,0,"mid");
            ensure(q>0&&q<1&&map.graph.rate(p,1,"mid")==0&&map.graph.rate(p,2,"mid")==0&&
                   map.graph.rate(p,3,"mid")==-q&&map.graph.carried.at("mid")==q,
                   "independent belt ends lost a physical residual");
            auto& group=map.graph.components.front();
            for(auto& f:group.flows)ensure(f.rate==((f.from==1&&f.to==2)?q:1.-q),
                                          "the proposal fixed a direct flow");
            auto pins=group.ports(p,map.siteDomain,[](int,const string&){return 1.;});
            auto adjusted=group.project([](auto& f){return f.from==1&&f.to==2?.125:1.;},pins);
            ensure(adjusted&&adjusted->at(1).rate>0&&adjusted->at(1).rate<=.125,
                   "changing a physical cut did not reopen the direct shares");
        }
        ensure(masks==15&&reached,"the contact domain excluded a selected forest");
    }
    auto report=fixture.search();
    auto& archive=report.at("archive");
    auto other=ranges::find_if(archive,[&](const J& row){
        auto& placement=row.at("placement");
        return placement.contains("direct_order")&&placement.at("direct_edges")==J(*crossed.partition.handoffs);
    });
    ensure(report.at("attempts")<=24&&other!=archive.end(),"crossed pairs never reached ordinary search");
    fixture.replay(other->at("placement"));

    // Two diagonal contacts remain from the proportional four-edge plan.
    // Either keep half the goods on the belt, or rebalance both pairs.
    physical::Partition pairs;
    pairs.directOrder[{"transport:mid",0,2}]=2;
    pairs.handoffs=set<physical::Handoff>{{"mid",0,2},{"mid",1,3}};
    physical::SiteDomain ranks;
    physical::Netlist half(p,pairs,&ranks);
    ensure(half.carried.at("mid")==1.&&ranks.last.size()==2,"a contact subset lost its belt alternative");
    pairs.sites=ranks.last;
    physical::Mapping all(p,p.limit,false,2,pairs);
    ensure(all.graph.carried.at("mid")==0.&&all.siteDomain.used==pairs.sites,"a deleted contact froze all other rates");
    for(int i=0;i<4;++i)ensure(all.graph.rate(p,i,"mid")==0.,"reallocation left an unserved pin");
    physical::Arrangement d;
    d.partition=pairs;d.depth=p.limit;d.effort=5;
    d.floor.width=12;d.floor.height=8;
    for(auto& bank:all.banks){
        d.floor.poses.push_back({{4,d.floor.height-4},0});
        d.floor.width=max(d.floor.width,bank.size.x+8);d.floor.height+=bank.size.y+4;
    }
    mt19937 rng(0);
    d.plan(all,rng,0);
    physical::Trial trial;
    physical::RouteFeedback feedback;
    d.prepare(all,trial,1);
    d.realize(p,trial,feedback);
    fixture.replay(d.decisions(trial.forks.sites));
}
void fixedSplits(const J& hw){
    using namespace physical;
    // Exact local oracle. Only x in [6-min(in,out,lane), a+b] can
    // meet both margins. Both installed arms and both taps must be live.
    for(double a:{1.,2.5})for(double b:{1.,2.5})for(double cap:{.5,1.,3.,5.}){
        TransferFlow flow;
        double x=1,y=1,in=4,out=-4;
        flow.hand(0,1,x,a);flow.hand(0,1,y,b);
        int head=flow.tap(-1,0,in,2.4,cap);
        flow.tap(head,1,out,45./22,cap);
        bool ok=flow.assign(eps);
        ensure(ok==(a+b+min(cap,45./22)>=6.),"wrong mixed-path cut");
        if(ok)ensure(x>0&&x<=a&&y>0&&y<=b&&in>0&&in<=cap&&in<=45./22&&
                      in==-out&&abs(x+y+in-6.)<eps,"invalid direct/belt witness");
        else ensure(x==1&&y==1&&in==4&&out==-4,"failed flow changed the installed margins");
    }
    // Conservation at belt vertices rules out a withdrawal before supply.
    TransferFlow backward;
    double x=2,in=4,out=-4;
    backward.hand(0,1,x,6);
    int head=backward.tap(-1,1,out,5,7);
    backward.tap(head,0,in,5,7);
    ensure(!backward.assign(eps),"borrowed from a later deposit");
    // Equal input and output on one machine cannot be netted to zero.
    for(double capacity:{1.5,2.}){
        TransferFlow cycle;
        double outflow=2,returned=2;
        cycle.hand(0,1,outflow,capacity);
        cycle.hand(1,0,returned,capacity);
        ensure(cycle.assign(eps)==(capacity==2.)&&outflow==2&&returned==2,
               "a material return cancelled its own transport");
    }
    // Disjoint paths have independent inventories, even on the same material.
    TransferFlow paths;
    double send=3,take=-3;
    paths.tap(-1,0,send,3,3);paths.tap(-1,1,take,3,3);
    ensure(!paths.assign(eps),"borrowed from a disconnected belt");

    auto ir=smallPlant(hw);
    ir["limit"]=12;ir["allowed_devices"]["arms"]={"inserter"};
    ir["optimization"]["passes"]=12;
    auto a=smallRow("left","feed","mid"),b=smallRow("right","mid","out",6);
    a["ports"][1]["amount"]=6.;
    ir["modules"]={a,b};
    ir["nets"]={{"feed",item(1)},{"mid",item()},{"out",item(0,1)}};
    Physical fixture(ir);
    auto report=fixture.search();
    auto& archive=report.at("archive");
    auto pair=ranges::find_if(archive,[](auto& c){return c.at("direct")==2;});
    ensure(pair!=archive.end()&&report.at("attempts")<=12,"parallel arms with a belt never reached physical search");
    auto result=fixture.replay(pair->at("placement"));
    double direct=0,belt=0;
    for(auto& path:result.layout.at("paths"))if(path.at("key")=="mid"){
        if(path.contains("direct"))direct+=path.at("direct").at(2).get<double>();
        else{
            ensure(path.at("taps").size()==2,"unnecessary parallel belt taps");
            belt+=path.at("taps").at(0).at(3).get<double>();
        }
    }
    ensure(direct>0&&direct<=5+eps&&belt>0&&belt<=45./22+eps&&abs(direct+belt-6.)<eps,"mixed transport was not conserved");
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Partition part;
    part.partial=true;
    part.sites[{"parallel:mid",0,1}]=1;
    Mapping single(p,p.limit,true,2,part);
    ensure(abs(single.graph.rate(p,0,"mid")-3.5)<eps,"lost the single-arm profile");
    part={};part.handoffs=set<Handoff>{{"mid",0,1}};part.sites[{"belt:mid",0,1}]=1;
    Mapping mixed(p,p.limit,true,2,part);
    ensure(mixed.banks.front().direct.size()==2&&mixed.graph.rate(p,0,"mid")>0,"graph froze the belt residual");
}
void contactCapacity(const J& hw){
    // Greedy s0 -> d0 blocks s1. A residual path moves the former to d1.
    physical::Transport net(2,2);
    for(int i:{0,1}){net.supply(i,1.);net.demand(i,1.);}
    net.contact(0,0,1.);net.contact(0,1,1.);net.contact(1,0,1.);
    ensure(net.solve(1.e-9)==2.&&net.flow(0,0)==0.,"ignored a residual displacement");
    ensure(!net.activate(0,0),"a contact without a residual cycle was reopened");
    // All feasible matrices with both margins equal to 3 are
    // [x,3-x;3-x,x]. Compare with their exact interval, including the
    // boundary where a maximum flow exists but an edge cannot be positive.
    for(int a=0;a<=3;++a)for(int b=0;b<=3;++b)for(int c=0;c<=3;++c)for(int d=0;d<=3;++d){
        physical::Transport t(2,2);
        for(int i:{0,1}){t.supply(i,3);t.demand(i,3);}
        t.contact(0,0,a);t.contact(0,1,b);t.contact(1,0,c);t.contact(1,1,d);
        bool supported=t.solve(0.)==6.;
        for(int i:{0,1})for(int j:{0,1})supported=supported&&t.activate(i,j);
        int lo=max(3-b,3-c),hi=min(a,d);
        ensure(supported==(lo<=hi&&hi>0&&lo<3),"contact cut disagrees with the exact transportation interval");
        if(!supported)continue;
        double x=t.flow(0,0);
        ensure(x>0&&x<3&&x>=lo&&x<=hi&&t.flow(0,1)==3-x&&t.flow(1,0)==3-x&&t.flow(1,1)==x,
               "residual activation changed a marginal");
    }
    // A competing contact might need one of the two 4/s positions.
    // All feasible multisets must remain reachable without naming any tile.
    vector<double> capacities{5,4,4,3,1};
    set<vector<double>> expected,actual;
    for(unsigned mask=1;mask<(1u<<capacities.size());++mask){
        vector<double> sub;
        for(size_t i=0;i<capacities.size();++i)if(mask&(1u<<i))sub.push_back(capacities[i]);
        if(accumulate(sub.begin(),sub.end(),0.)>=6.)expected.insert(sub);
    }
    set<physical::SiteChoices> seen;
    deque<physical::SiteChoices> open(1);
    while(!open.empty()){
        physical::SiteDomain sites{move(open.front())};open.pop_front();
        if(!seen.insert(sites.requested).second)continue;
        actual.insert(physical::DirectSites::profile({"mid",0,1,6.},capacities,&sites));
        for(auto& [key,last]:sites.last)for(int i=1;i<=last;++i){
            auto edit=sites.used;edit[key]=i;open.push_back(move(edit));
        }
    }
    ensure(actual==expected,"a competing arm lost a feasible capacity profile");
    physical::HandComponent cycle{{0,1,2,3},{{"mid",0,2,3.},{"mid",0,3,1.},
                                              {"mid",1,2,1.},{"mid",1,3,3.}}};
    auto clipped=cycle.project([](auto& f){return f.from==0&&f.to==2?1.5:4.;});
    ensure(clipped&&clipped->size()==4,"a single saturated contact closed a feasible cycle");
    map<int,double> totals;
    for(auto& f:*clipped){
        ensure(f.rate>0&&f.rate<=((f.from==0&&f.to==2)?1.5:4.),"ignored a measured contact limit");
        totals[f.from]+=f.rate;totals[f.to]-=f.rate;
    }
    ensure(totals==map<int,double>{{0,4.},{1,4.},{2,-4.},{3,-4.}},"changed a pin's supply to repair geometry");
    ensure(!cycle.project([](auto& f){return f.to==2?1.5:4.;}),"an undersized cut passed");
    ensure(cycle.project([](auto&){return 4.;}).has_value(),"one cut excluded a different geometry");
    {
        auto ir=smallPlant(hw);
        ir["allowed_devices"]["arms"]={"long-handed-inserter"};
        ir["optimization"]["passes"]=12;
        ir["modules"]={smallRow("left","feed","mid"),smallRow("right","mid","out")};
        ir["nets"]={{"feed",item(1)},{"mid",item()},{"out",item(0,1)}};
        Physical model(ir);
        auto report=model.search();
        auto& rows=report.at("archive");
        auto via=ranges::find_if(rows,[](const J& v){return v.at("direct")==1;});
        ensure(via!=rows.end()&&report.at("attempts")<=12,"a contact assumed a one-tile arm");
        model.replay(via->at("placement"));
    }
    for(int n:{1,2}){
        auto ir=smallPlant(hw);
        ir["limit"]=12;
        ir["allowed_devices"]["arms"]={"inserter"};
        ir["optimization"]["passes"]=12;
        auto a=smallRow("left","feed","mid"),b=smallRow("right","mid","out",4);
        a["ports"][1]["amount"]=4.;
        for(auto row:{&a,&b})row->update(J{{"count",n},{"crafts",double(n)}});
        ir["modules"]={a,b};
        ir["nets"]={{"feed",item(n)},{"mid",item()},{"out",item(0,n)}};
        Physical fixture(ir);
        auto report=fixture.search();
        auto& archive=report.at("archive");
        auto solution=ranges::find_if(archive,[&](const J& row){
            auto& d=row.at("placement");
            return d.contains("direct_edges")&&int(d.at("direct_edges").size())==n*n&&row.at("direct")==2*n;
        });
        ensure(report.at("attempts")<=12&&solution!=archive.end()&&solution->at("residual")==0,
               "parallel or many-to-many transfers never reached physical search");
        auto result=fixture.replay(solution->at("placement"));
        set<int> hands;
        map<int,double> balance;
        for(auto& path:result.layout.at("paths"))if(path.at("key")=="mid"){
            ensure(path.contains("direct")&&hands.insert(path.at("assets").front().get<int>()).second,
                   "a contact used a belt or reused another hand");
            auto& link=path.at("direct");
            double rate=link.at(2);
            ensure(rate>0&&rate<=path.at("capacity").get<double>()+1.e-9,"exceeded hand capacity");
            balance[link.at(0).get<int>()]+=rate;balance[link.at(1).get<int>()]-=rate;
        }
        ensure(int(hands.size())==2*n,"wrong number of parallel transfers");
        for(int i=1;i<=2*n;++i)ensure(abs(balance[i]-(i<=n?4.:-4.))<1.e-9,"contact flow mismatch");
    }
}
void laneChoices(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto row=smallRow("assembly","left","out");
    row["ports"].push_back(pin("right",-1));
    ir["modules"]=J::array({row});
    ir["nets"]={{"left",item(1)},{"right",item(1)},{"out",item(0,1)}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Arrangement d;
    SiteKey site{"lanes",0,0};
    for(int rank:{0,1,2}){
        d.partition.sites[site]=rank;
        Mapping m(p,p.limit,false,2,d.partition);
        auto& b=m.banks.front();
        ensure(m.siteDomain.last.at(site)==2&&b.tracks.size()==3,"lost logical lane choices");
        auto& a=*ranges::find(b.tracks,"left",&Track::key);
        auto& c=*ranges::find(b.tracks,"right",&Track::key);
        ensure((a.mate>=0)==(rank>0)&&(c.mate>=0)==(rank>0),"lost independent belts");
        if(!rank)continue;
        ensure(a.lastPickup(b.tracks)==c.lastPickup(b.tracks)&&
               a.feed+delta[a.entry]==c.feed+delta[c.entry],"inconsistent physical suffix");
        ensure(a.selective(b.tracks,a.taps[0])==(rank==1)&&
               (a.taps[0].arm==c.taps[0].arm)==(rank==2),"lane sharing fixed arm sharing");
        if(rank==1)ensure(a.taps[0].p!=c.taps[0].p&&
            hardware.at(b.assets[a.taps[0].arm].name).filters>0,"unfiltered parallel pickups");
    }
}
void jointIntakes(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    // No proper prefix of this order fills half the external contract.
    ir["modules"]=J::array({smallRow("a","feed","out",2),smallRow("b","feed","out",2),
                            smallRow("c","feed","out",3),smallRow("d","feed","out",3)});
    ir["nets"]={{"feed",item(10)},{"out",item(0,4)}};
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    Partition part;
    part.inlets["feed"]=2;
    Mapping original(p,p.limit,false,2,part);
    SiteKey mode{"intake:feed",-1,0};
    ensure(original.siteDomain.last.at(mode)==2,"missing whole or residual intake choice");
    part.sites[mode]=1;
    auto inspect=[&](const Mapping& m,bool whole){
        array<double,2> amounts{};
        vector<int> from;
        for(int id=0;id<4;++id){
            auto& shares=m.feeds.get(id,"feed");
            ensure(!shares.empty()&&(!whole||shares.size()==1),"whole inlet split");
            double sum=0;
            for(auto& share:shares){amounts.at(share.inlet)+=share.rate;sum+=share.rate;}
            ensure(abs(sum-(id<2?2:3))<eps,"withdrawal changed");
            from.push_back(shares.front().inlet);
        }
        ensure(abs(amounts[0]-5)<eps&&abs(amounts[1]-5)<eps,"changed inlet margin");
        return from;
    };
    inspect(original,false);
    Mapping first(p,p.limit,false,2,part);
    auto before=inspect(first,true);
    int id=first.graph.stationOrder().front();
    SiteKey source{"source:feed",id,0};
    part.sites[source]=1;
    Mapping next(p,p.limit,false,2,part);
    auto after=inspect(next,true);
    ensure(before[id]!=after[id]&&inner_product(before.begin(),before.end(),after.begin(),0,
           plus<>(),not_equal_to<>())>=2,"only the split row was reopened");
    part.sites[mode]=2;
    part.sites[source]=2;
    Mapping partial(p,p.limit,false,2,part);
    ensure(inspect(partial,false)[id]==1,"residual fill moved a fixed station");
    Mapping replay(p,p.limit,false,2,part);
    ensure(inspect(replay,false)==inspect(partial,false),"intake replay changed the prefix");
}

void terminalReservations(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["input_layout"]="distributed";
    ir["modules"]=J::array();
    // Three rows compete for two disjoint mixed tails. The third row
    // must be able to use independent contacts without changing demand.
    for(auto key:{"a","b","c","d"})ir["nets"][key]=item(1.5);
    for(auto output:{"x","y","z"}){
        auto row=smallRow(output,"a",output);
        row.update(J{{"crafts",.5},{"count",2},{"cycle",3.}});
        for(auto key:{"b","c","d"})row["ports"].push_back(pin(key,-1));
        ir["modules"].push_back(row);
        ir["nets"][output]=item(0,.5);
    }
    Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,kit);
    Mapping m(p,p.limit);
    map<string,double> totals;
    set<string> tails;
    for(auto& b:m.banks)for(auto& t:b.tracks){
        if(t.mate>=0)ensure(tails.insert(t.key).second,"reused a reserved terminal");
        totals[t.key]+=t.rate();
    }
    for(auto& [key,rate]:p.boundary)ensure(nearly(totals[key],-rate),"regrouping changed a delivery");
    auto released=ranges::find_if(m.alternatives,[](auto& a){
        return a.kind==Alternative::ReleaseLanes;
    });
    ensure(tails.size()==4&&released!=m.alternatives.end(),"no backtrack to an earlier competing owner");
    Partition alt;
    alt.faces[released->first]=released->mode;
    Mapping changed(p,p.limit,false,2,alt);
    set<int> stations;
    for(auto& b:changed.banks)for(auto& t:b.tracks)if(t.mate>=0)
        for(auto& tap:t.taps)stations.insert(tap.machine);
    ensure(!stations.contains(released->first)&&stations.contains(5),"terminal reservation did not move");
    // Two individually capable far hands cannot be replaced by one
    // hand when their combined swing time exceeds one second.
    for(auto& arm:kit.arms)if(arm.covers(2)){
        arm.hand=1;
        arm.swings=.4;
    }
    ensure(!Asset::sharedPickup(kit,2,"a",-.25,"b",-.25).arm,"fixture still has a shared far hand");
    Mapping separate(p,p.limit);
    ensure(ranges::any_of(separate.banks,[](auto& bank){
        return ranges::any_of(bank.tracks,[&](auto& t){
            return t.mate>=0&&t.taps.front().arm!=bank.tracks[t.mate].taps.front().arm;
        });
    }),"no filtered two-hand assignment");
    // A tower to the right of a receiver is blocking the next bank.
    // A budget miss cannot partially move the floor.
    p.beacons.push_back({"beacon","normal",3,3,1000,{}});
    m.banks.clear();m.banks.resize(3);
    for(int i=0;i<3;++i){
        m.banks[i].size={3,3};
        m.banks[i].devices.push_back({i,{{0,0},0,.25}});
    }
    m.banks[0].size.x=6;
    m.banks[0].assets.emplace_back(Point{3,0},"beacon",0,0,"");
    m.banks[0].assets.back().beacon=0;
    Floorplan f{12,3,{{{0,0},0},{{6,0},0},{{9,0},0}}};
    auto original=f.poses;
    ensure(!separateFields(f,m,44)&&f.poses==original&&f.width==12,"partial field movement");
    ensure(separateFields(f,m,45)&&f.width==15&&f.poses[1].pos.x==9&&f.poses[2].pos.x==12&&
           !separateFields(f,m,45),"incorrect propagated field clearance");
}
void terminalPairs(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto row=smallRow("assembly","first","out");
    ir["nets"]={{"first",item(1)},{"out",item(0,1)}};
    for(int i=1;i<10;++i){
        auto key="supply"+to_string(i);
        row["ports"].push_back(pin(key.c_str(),-1));
        ir["nets"][key]=item(1);
    }
    ir["modules"]=J::array({row});
    cout<<"terminal pairs contacts="<<row.at("ports").size()<<'\n';
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    auto contacts=[](const Mapping& m){
        auto& b=m.banks.front();
        set<pair<string,string>> pairs;
        for(auto& t:b.tracks)if(t.mate>=0){
            auto& other=b.tracks.at(t.mate);
            ensure(t.taps.front().arm==other.taps.front().arm&&t.entry!=other.entry,
                   "paired ingredients lost one physical hand");
            pairs.insert(minmax(t.key,other.key));
        }
        ensure(pairs.size()==3,"missed a simultaneous terminal pair");
        return pairs;
    };
    Mapping origin(p,p.limit);
    auto initial=contacts(origin);
    Arrangement plan;
    plan.floor={56,56,{{{12,12},0}}};
    auto state=plan.stations(origin);
    Dependencies graph(1);
    sharedFactors(graph,state);
    int arms=0,lanes=0;
    for(auto& factor:graph.factors){
        if(factor.kind==Dependencies::Kind::Arm){
            auto& a=factor.pins.at(0);auto& b=factor.pins.at(1);
            ensure(factor.pins.size()==2&&a.entity==b.entity&&a.track!=b.track&&
                state.tracks[a.track].key!=state.tracks[b.track].key,"shared hand lost one service demand");
            ++arms;
        }
        lanes+=factor.kind==Dependencies::Kind::Lane;
    }
    ensure(arms==3&&lanes==3,"shared resource indexed once per material");
    auto it=ranges::find_if(origin.siteDomain.last,[](auto& entry){
        return get<0>(entry.first)=="outer-pair"&&entry.second>1;
    });
    ensure(it!=origin.siteDomain.last.end(),"terminal pair fixed before routing");
    Partition next;
    for(int i=2;i<=it->second;i+=2){
        next.sites[it->first]=i;
        Mapping changed(p,p.limit,false,2,next);
        if(contacts(changed)!=initial&&changed.siteDomain.used==next.sites)return;
    }
    throw runtime_error("failed to reopen a competing lane pair");
}
void sharedFace(const J& hw){
    auto ir=smallPlant(hw);
    ir["modules"]={smallRow("producer","feed","mid"),smallRow("consumer","mid","out")};
    ir["nets"]={{"feed",item(1)},{"mid",item()},{"out",item(0,1)}};
    ir["allowed_devices"]["arms"]={"inserter"};
    Physical fixture(ir);
    physical::Hardware hardware(fixture.hardware,fixture.ir);
    physical::Problem p(fixture.ir,hardware);
    physical::Arrangement root;
    root.depth=p.limit;root.effort=5;
    physical::PartitionDomain::bind(root,{{"mid",0,1}});
    auto mapping=[&](const auto& d){return physical::Mapping(p,d.depth,d.opposed,d.gap,d.partition);};
    physical::SiteKey offset{"contact",1,0},tap{"tap:feed",0,0};
    auto original=mapping(root);
    int end=original.siteDomain.last.at(offset);
    // Find a staggered contact using the actual domain. A belt terminal
    // and the direct arm must occupy different cells on the same side.
    for(int i=1;i<=end;++i)try{
        auto d=root;
        d.partition.sites[offset]=i;
        auto shifted=mapping(d);
        int count=shifted.siteDomain.last.at(tap);
        for(int j=1;j<=count;++j){
            d.partition.sites[tap]=j;
            auto m=mapping(d);
            auto& b=m.banks.front();
            auto origin=b.device(0).origin;
            auto side=[&](int arm){
                auto v=b.assets.at(arm).p-origin;
                return v.x<0?3:v.y<0?0:v.x>=p.module(0).size?1:2;
            };
            int a=b.direct.at(0).arm,c=b.tracks.at(0).taps.at(0).arm;
            if(side(a)!=side(c)||b.assets[a].p==b.assets[c].p)continue;
            d.partition.sites=m.siteDomain.used;
            d.floor.width=b.size.x+8;d.floor.height=b.size.y+8;
            d.floor.poses={{{4,4},0}};
            mt19937 rng(0);
            d.plan(m,rng,0);
            physical::Trial t;
            physical::RouteFeedback feedback;
            d.prepare(m,t,1);
            try{d.realize(p,t,feedback);}catch(const physical::Blocked&){continue;}
            fixture.replay(d.decisions(t.forks.sites));
            return;
        }
    }catch(const physical::Blocked&){}
    throw runtime_error("an arm on a partial overlap blocked an entire face");
}
void outletConflicts(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["modules"]={smallRow("first","feed","a"),smallRow("second","feed","b")};
    ir["nets"]={{"feed",item(2)},{"a",item(0,1)},{"b",item(0,1)}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    FactoryState s;
    s.width=13;s.height=7;
    {
        // The last exit cannot flip until BOTH other tracks have moved.
        // Blocking the only spare tile makes this particular matching fail.
        FactoryState row=s;
        Board board(p,row);
        for(int i=0;i<3;++i){
            Track t{"feed",i,1,1,{{-1,{2+2*i,3},-1,-1}}};
            t.enterOnTap=true;
            row.tracks.push_back(t);
            board.claim(t.end());
        }
        ensure(board.matchExits(row,{},{},{2})==vector<int>{0,1,2},"missed joint exit reassignment");
        board.claim({1,3});
        ensure(board.matchExits(row,{},{},{2}).empty(),"displaced a fixed obstacle");
    }
    s.machines.resize(2);s.machines[0].bank=0;s.machines[1].bank=1;
    for(int i=0;i<2;i++){
        string key=i?"b":"a";
        s.tracks.push_back({key,i,1,1,{{i,{3,2+2*i},1,0}}});
        s.circuits.push_back({key,false,1,{i},0,1,{12,2+2*i}});
        s.circuits.back().range={1,5,2};
    }
    // Compare to every admissible pair on every pattern of obstacles.
    // Repeat with a fixed fluid mouth in the second position.
    for(bool fixed:{false,true})for(int mask=0;mask<32;++mask){
        auto state=s;
        state.circuits.back().fluid=fixed;
        Board board(p,state);
        auto blocked=[&](int lane){return mask&(1<<(lane-1));};
        for(int lane=1;lane<=5;++lane)if(blocked(lane))board.claim({11,lane},{Reservation::Machine,1});
        int best=INT_MAX;
        for(int a=1;a<=5;++a)for(int b=a+2;b<=5;++b)
            if(!blocked(a)&&!blocked(b)&&(!fixed||b==4))best=min(best,max(abs(a-2),abs(b-4)));
        int changed=board.assignOutlets(state);
        int x=state.circuits.front().boundary.y,y=state.circuits.back().boundary.y;
        if(best==INT_MAX){
            ensure(!changed&&x==2&&y==4,"failed outlet assignment changed the frozen board");
        }else{
            ensure(x>=1&&y<=5&&y-x>=2&&!blocked(x)&&!blocked(y)&&(!fixed||y==4)&&
                   max(abs(x-2),abs(y-4))==best,"outlet assignment disagrees with enumeration");
            ensure(changed==(x!=2)+(y!=4),"wrong outlet movement count");
        }
    }
    Board b(p,s);
    b.claim({11,2},{Reservation::Machine,1});
    set<TileConflict> learned;
    try{b.claim({11,2},{Reservation::Approach,0});}
    catch(const OccupiedTile& e){
        const auto& hit=e.clash;
        TileScope scope(s,hit);
        ensure(hit.held==Reservation{Reservation::Machine,1}&&hit.requested==Reservation{Reservation::Approach,0}&&
               scope.banks==set<int>{0,1}&&scope.tracks==set<int>{0,1}&&scope.external,
               "conflict did not span the owner and the other circuit");
        learned.insert(hit);
    }
    ensure(learned.size()==1&&b.assignOutlets(s)==1,"one obstacle moved independent outlets");
    // Same order and owners, different occupied cells. A learned pair
    // cannot exclude either outlet after the legal reallocation.
    for(int i=0;i<2;i++)b.claim(s.circuits[i].boundary-delta[1],{Reservation::Approach,i});
}
void controlBoundaries(const J& hw){
    using namespace physical;
    using Kind=Dependencies::Kind;
    auto ir=smallPlant(hw);
    ir["signals"]="strong";
    ir["modules"]={smallRow("first","feed","a"),smallRow("second","feed","b"),smallRow("third","feed","c")};
    ir["nets"]={{"feed",item(3)},{"a",item(0,1)},{"b",item(0,1)},{"c",item(0,1)}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Mapping m(p,p.limit,false,0,{});
    auto potential=m.dependencies();
    ensure(m.banks.size()==3&&ranges::any_of(potential.factors,[](auto& f){
        return f.kind==Kind::Control&&f.banks.size()==3;
    }),"missing provisional control dependency");
    FactoryState s;
    s.machines.resize(3);
    for(int i=0;i<3;++i){
        s.machines[i].bank=i;
        s.tracks.push_back({"feed",i,1,1,{{i,{i,0},-1.,-1}}});
    }
    s.circuits={{"feed",false,1,{0,1},2,0},{"feed",false,1,{2},1,0}};
    auto installed=m.dependencies(&s);
    int shared=0;
    for(auto& f:installed.factors)if(f.kind==Kind::Control){
        ++shared;
        ensure(f.pins.size()==2&&f.pins.back().entity==2&&f.pins.back().tap==0&&f.external,
               "independent inlet still bound to competing pickups");
    }
    ensure(shared==1,"installed competition lost its scope");
    s.add({3,3},"relay");
    s.signals={{1,4,1},{4,2,1},{4,3,2}};
    Dependencies wires(3);
    installedSignalFactors(wires,s);
    set<set<int>> moves;
    wires.grow({0},[&](auto banks){moves.insert(banks);});
    ensure(moves==set<set<int>>{{0,1}}&&wires.boundary({2}).size()==1,
           "wire colours merged or relay became a movable machine");
    auto e=controlObstruction("reach","feed",{{4,9}});
    ensure(e.conflict==Conflict::Controls&&e.controlSites.front()==pair{4,9},"lost control pressure");
}
void boundaryWitnesses(const physical::Mapping& m,physical::Arrangement plan){
    using namespace physical;
    // Keep the complete oriented pair and a replayable predecessor.
    // No single bit value distinguishes the two disjoint relations.
    plan.floor.width+=20;plan.floor.height+=20;
    plan.floor.poses[1].pos.x+=12;
    auto state=plan.stations(m);
    int a=0,b=0;
    while(state.tracks.at(b).group==state.tracks[a].group)++b;
    PortPlan chain;
    chain.devices.resize(3);
    chain.links={{a,0,~0,0},{~0,0,~1,0},{~1,0,b,0},{a,0,~2,0}};
    RouteFeedback fb;
    fb.links={{-1,b},{a,-1},{-1,-1},{-1,b},{a,-1}};
    fb.indexPorts(chain,1);
    fb.failure.cut={0,5,2,1,{2}};
    vector<int> owners;
    ensure(!fb.owners(2,[&](int i){owners.push_back(i);})&&owners==vector<int>{a,b},
           "internal junction route lost movable stations");
    owners.clear();
    fb.owners(4,[&](int i){owners.push_back(i);});
    ensure(owners==vector<int>{a},"shared station fused unrelated devices");
    auto graph=installedDependencies(m,state,fb);
    auto conflict=ranges::find(graph.factors,Dependencies::Kind::Conflict,&Dependencies::Factor::kind);
    ensure(conflict!=graph.factors.end()&&conflict->banks==vector<int>{0,1},"cut did not reopen adjacent banks");
    auto parent=make_shared<const BoundaryContext>(plan,move(graph),5,1);
    MotionDomain walk(m,parent,{}, {},1);
    map<pair<int,int>,RegionMove> witnesses;
    while(!walk.done()){
        size_t work=1;
        auto proposal=walk.take(m,work,true);
        if(!proposal)continue;
        auto x=proposal->at(0),y=proposal->at(1);
        if(x.turn>0&&x.turn<=2&&y.turn>0&&y.turn<=2)
            witnesses.emplace(pair{x.turn-1,y.turn-1},*proposal);
    }
    ensure(witnesses.size()==4,"orientation pair missing from boundary");
    auto price=[&](bool equal,array<int,2> outside){
        pair<int,int> best{INT_MAX,-1};
        for(auto& [pins,predecessor]:witnesses){
            auto [x,y]=pins;
            if(x!=y||(x==y)!=equal)continue;
            auto restored=predecessor.apply();
            ensure(restored.floor.poses[0].turn==x+1&&restored.floor.poses[1].turn==y+1&&
                   predecessor.state.context==parent,"mixed unrelated parents");
            best=min(best,pair{(x?3:1)+outside[y],x});
        }
        return best;
    };
    ensure(price(false,{1,1}).second==-1,"joined disjoint boundary relations");
    ensure(price(true,{1,10})==pair{2,0}&&price(true,{10,1})==pair{4,1},
           "local price erased the other socket");
    ensure(parent->parent.floor.poses[0].turn==0,"edited a frozen predecessor");
}
void simultaneousMotion(const J& hw){
    auto ir=smallPlant(hw);
    ir["modules"]={smallRow("first","feed","a"),smallRow("second","feed","b")};
    ir["nets"]={{"feed",item(2)},{"a",item(0,1)},{"b",item(0,1)}};
    Physical fixture(ir);
    using namespace physical;
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Arrangement d;
    d.depth=p.limit;d.effort=5;
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    ensure(m.banks.size()==2,"expected two independent banks");
    auto& f=d.floor;
    f.width=12+m.banks[0].size.x+m.banks[1].size.x;
    f.height=12+max(m.banks[0].size.y,m.banks[1].size.y);
    f.poses={{{5,5},0},{{5+m.banks[0].size.x,5},0}};
    boundaryWitnesses(m,d);
    auto parent=make_shared<BoundaryContext>(d,m.dependencies(),1,0);
    MotionDomain domain(m,parent,{{5+m.banks[0].size.x,5}},{},1);
    BankCells fixed(m,f);
    // Independent small oracle. Project the two new footprints directly,
    // including cells that were occupied in the old installation.
    using Key=array<int,6>;
    set<Key> expected,found;
    auto key=[](const Pose& a,const Pose& b){return Key{a.pos.x,a.pos.y,a.turn,b.pos.x,b.pos.y,b.turn};};
    auto edit=[](Pose v,int i){
        if(i<4)v.pos=v.pos+delta[i];else v.turn=i-3;
        return v;
    };
    for(int i=0;i<7;++i)for(int j=0;j<7;++j){
        if(i==j&&i<4)continue;
        auto a=edit(f.poses[0],i),b=edit(f.poses[1],j);
        set<Point> occupied;
        for(auto q:fixed.cells[0])occupied.insert(m.banks[0].position(a,q));
        if(ranges::none_of(fixed.cells[1],[&](Point q){return occupied.contains(m.banks[1].position(b,q));}))
            expected.insert(key(a,b));
    }
    bool replayed=false;
    while(!domain.done()){
        size_t work=1;
        auto next=domain.take(m,work);
        if(!next)continue;
        auto plan=next->apply();
        auto& poses=plan.floor.poses;
        ensure(found.insert(key(poses[0],poses[1])).second,"repeated a simultaneous move");
        if(replayed||poses[0].turn||poses[1].turn)continue;
        try{
            mt19937 rng(0);
            plan.plan(m,rng,0);
            Trial t;
            RouteFeedback feedback;
            plan.prepare(m,t,1);
            plan.realize(p,t,feedback);
            fixture.replay(plan.decisions(t.forks.sites));
            replayed=true;
        }catch(const Blocked&){}
    }
    ensure(found==expected&&replayed,"lost a feasible relative placement or its physical replay");
    // Independent small product, including translation+rotation and
    // endpoints with no legal one-step intermediate assignment.
    f.width=m.banks[0].size.x+m.banks[1].size.x;
    f.height=max({m.banks[0].size.x,m.banks[0].size.y,m.banks[1].size.x,m.banks[1].size.y});
    f.poses={{{0,0},0},{{m.banks[0].size.x,0},0}};
    parent=make_shared<BoundaryContext>(d,m.dependencies(),1,0);
    MotionDomain wider(m,parent,{{1,0}},{},2);
    auto options=[&](int id){
        vector<Pose> positions;
        for(int turn=0;turn<4;++turn){
            auto box=m.banks[id].box(turn);
            for(int x=0;x+box.x<=f.width;++x)for(int y=0;y+box.y<=f.height;++y){
                Pose v{{x,y},turn};
                if(distance(v.pos,f.poses[id].pos)+(turn!=f.poses[id].turn)<=2)positions.push_back(v);
            }
        }
        return positions;
    };
    expected.clear();found.clear();
    bool rotated=false,jumped=false;
    for(auto& a:options(0))for(auto& b:options(1)){
        if(max(distance(a.pos,f.poses[0].pos)+bool(a.turn),distance(b.pos,f.poses[1].pos)+bool(b.turn))<2)continue;
        set<Point> occupied;
        for(auto q:fixed.cells[0])occupied.insert(m.banks[0].position(a,q));
        if(ranges::none_of(fixed.cells[1],[&](Point q){return occupied.contains(m.banks[1].position(b,q));}))
            expected.insert(key(a,b));
    }
    while(!wider.done()){
        size_t work=1;
        auto next=wider.take(m,work);
        if(!next)continue;
        auto poses=next->apply().floor.poses;
        bool extra=false;
        for(int i:{0,1}){
            int span=distance(poses[i].pos,f.poses[i].pos);
            rotated|=span>0&&poses[i].turn!=0;
            jumped|=span>=2;
            extra|=span+bool(poses[i].turn)>=2;
        }
        if(extra)ensure(found.insert(key(poses[0],poses[1])).second,"duplicate extended pose");
    }
    ensure(rotated&&jumped&&expected==found,"extended displacement lost legal endpoints");
}
void physicalGrouping(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["input_layout"]="distributed";ir["limit"]=12;
    auto a=smallRow("big","feed","a"),b=smallRow("small","feed","b");
    for(auto* row:{&a,&b})row->update(J{{"count",4},{"crafts",2.}});
    a["size"]={15,15};
    ir["modules"]={a,b};
    ir["nets"]={{"feed",item(4)},{"a",item(0,2)},{"b",item(0,2)}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Arrangement original;original.depth=p.limit;
    Mapping m(p,original.depth,original.opposed,original.gap,original.partition);
    ensure(m.banks.size()==2,"unexpected footprint test grouping");
    auto next=splitLongBanks(m,original,0);
    ensure(next&&original.partition.cuts.empty()&&next->depth==original.depth,
           "a physical proposal changed the original count domain");
    auto big=ranges::find_if(m.banks,[](auto& bank){return bank.size.y>=60;});
    ensure(big!=m.banks.end()&&next->partition.cuts==set<int>{big->devices[2].first},
           "long row and short row with the same machine count were treated alike");
    int length=max(big->size.x,big->size.y);
    ensure(!splitLongBanks(m,original,0,length)&&splitLongBanks(m,original,0,length-1),
           "an envelope that fits the requested span took an opening window");
    Mapping split(p,next->depth,next->opposed,next->gap,next->partition);
    DeliverySpace deliveries;
    Floorplanner site(split,2,deliveries,false,false);
    ensure(site.priceCorridors()>0,"an inlet trunk with several banks has no placement price");
    set<int> ids;
    for(auto& bank:split.banks)for(auto& [id,_]:bank.devices)
        ensure(ids.insert(id).second,"split installed a machine twice");
    ensure(ids.size()==8&&split.banks.size()==3,"footprint split lost devices or split the short row");

    // Use the physical entry point to check ordering and separate sample
    // windows. A probe never gets extra attempts, even when it fails.
    auto run=[&](int passes,bool feedback=true){
        auto cfg=searchSettings(fixture.ir);
        cfg["passes"]=passes;
        cfg["feedback"]=feedback;
        auto report=invokePhysical(fixture.ir,fixture.hardware,cfg,false);
        ensure(report.at("attempts")<=passes,"footprint proposal exceeded the batch budget");
        J trials=J::array();
        for(auto& e:report.at("trace"))if(e.contains("request")&&e.at("phase")!="validated")trials.push_back(e);
        ensure(!trials.empty(),"missing opening trace");
        return trials;
    };
    auto both=run(4),shortRun=run(3),disabled=run(4,false);
    auto& first=both.front();
    auto normal=ranges::find_if(both,[](const J& e){return e.at("request")=="map and place";});
    ensure(first.at("request")=="split by footprint"&&first.at("row_cuts")==next->partition.cuts&&
           first.at("groups")==split.banks.size(),"footprint grouping did not lead the search");
    ensure(normal!=both.end()&&normal->at("version")<=3&&normal->at("sample")==0&&
           normal->at("branch")!=first.at("branch")&&!normal->contains("row_cuts"),
           "the original mapping lost its sample window");
    for(auto& other:{shortRun,disabled}){
        auto& seed=other.front();
        ensure(seed.at("request")=="map and place"&&seed.at("groups")==m.banks.size()&&
               seed.at("seed")==normal->at("seed")&&seed.at("area")==normal->at("area"),
               "probing row envelopes changed the original random stream");
        ensure(ranges::none_of(other,[](const J& e){return e.at("request")=="split by footprint";}),
               "a split took the only window or ignored disabled feedback");
    }

    // Occupy opposite edges. Neither edge can be trimmed independently.
    int space=Floorplanner::routingGap(m);
    auto left=m.banks[0].box(1),right=m.banks[1].box(0);
    int x=left.x+space+7;
    Floorplan floor{x+right.x,max(left.y,right.y),{{{0,0},1},{{x,0},0}}};
    ensure(closeInteriorGap(floor,m)&&floor.poses[0].pos.x==0&&floor.poses[1].pos.x==x-7&&
           floor.width==x+right.x-7&&!closeInteriorGap(floor,m),
           "interior compaction crossed a rotated bank or removed the service aisle");
}
void sharedPipeRows(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto row=smallRow("convert","feed","product");
    row["count"]=2;row["crafts"]=2.;
    row["fluid_ports"]={
        {{"direction",0},{"role","input"},{"flow_direction","input"},{"index",1},{"x",1.5},{"y",-.5}},
        {{"direction",0},{"role","output"},{"flow_direction","output"},{"index",2},{"x",1.5},{"y",3.5}}};
    ir["modules"]=J::array({row});
    ir["nets"]={{"feed",{{"kind","fluid"},{"supply",2.},{"demand",0},{"temperature",25}}},
                {"product",{{"kind","fluid"},{"supply",0},{"demand",2.},{"temperature",25}}}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Trial t;
    auto& s=t.s;
    s.width=12;s.height=10;
    s.machines={{{2,4},0,1.},{{6,4},0,1.}};
    // The first pickup is also the point where the external pipe surfaces.
    for(int k:{0,1}){
        string key=k?"product":"feed";
        auto& c=s.circuits.emplace_back(Circuit{key,true,0,{},k?0.:2.,k?2.:0.});
        c.boundary=k?Point{11,7}:Point{0,3};
        c.span=2;
        auto place=[&](Point q,int d=-1){
            c.path.push_back(s.add(q,d<0?hardware.pipe:hardware.buried,max(0,d),0,key));
        };
        if(!k){place({0,3},3);place({2,3},1);}
        else place(c.boundary);
        for(int i:{0,1}){
            Point q{3+4*i,k?7:3};
            place(q);
            c.tracks.push_back(int(s.tracks.size()));
            s.tracks.push_back({key,i,-1,0,{{i,q,k?1.:-1.,-1}}});
        }
    }
    s.pipeStart=int(s.assets.size());
    manifolds::Domain domain(p,s);
    ensure(domain.pinned.contains(0)&&domain.ports.size()==4,"boundary removed a shared row");
    auto original=t;
    manifolds::Forest f(p,s,domain,0);
    ensure(f.decision.at("strips").size()==2,"missing parallel pipe headers");
    f.compact(t);
    manifolds::replay(p,original,f.decision);
    ensure(original.s.assets.size()==s.assets.size()&&s.tracks[0].taps[0].p==Point{3,3},
           "pipe replay moved the inlet");
}
void pipelineExtent(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    auto row=smallRow("wet","feed","part");
    J box={{"limit",10},{"bounds",{-1.5,-1.5,1.5,1.5}}};
    row["fluid_ports"]=J::array({J{{"direction",0},{"role","input"},{"flow_direction","input-output"},
                                    {"index",1},{"x",1.5},{"y",-.5},{"pipeline",box}}});
    ir["modules"]=J::array({row});
    ir["nets"]={{"feed",{{"kind","fluid"},{"supply",1.},{"demand",0},{"temperature",25}}},{"part",item(0,1)}};
    auto missing=[](const char* field,auto&& prepare){
        try{prepare();}
        catch(const Issue& e){
            ensure(e.outcome==Outcome::Unsupported&&e.code=="PIPELINE_DATA_REQUIRED"&&e.details.at("field")==field,
                   "missing measurement reported as a layout failure");
            return;
        }
        ensure(false,"accepted a fluid segment with incomplete measurements");
    };
    auto old=ir;
    auto& socket=old["modules"][0]["fluid_ports"][0];
    socket.erase("pipeline");
    missing("pipeline",[&]{Compiler({}).prepare(old);});
    socket["flow_direction"]="input";
    Compiler({}).prepare(old);
    socket.erase("flow_direction");
    missing("flow_direction",[&]{Compiler({}).prepare(old);});
    socket["flow_direction"]="input";
    socket.erase("x");
    missing("x",[&]{Compiler({}).prepare(old);});
    old=ir;
    old["hardware"]["items"]["pipe"].erase("pipeline");
    missing("pipeline",[&]{Compiler({}).prepare(old);});
    old["nets"]["feed"]=item(1);
    Compiler({}).prepare(old);
    Physical fixture(ir);
    auto prepared=Compiler({}).prepare(ir);
    auto& options=prepared.form["options"];
    options["pipes"][0].erase("pipeline");
    missing("pipeline",[&]{Catalog{}.resolve(fixture.ir,options);});
    auto incomplete=fixture.hardware;
    incomplete["buried_pipes"][0]["pipeline"].erase("limit");
    missing("pipeline.limit",[&]{Hardware check(incomplete,fixture.ir);});
    incomplete=fixture.hardware;
    incomplete["pipes"][0]["pipeline"]["bounds"]={1.,0.,-1.,0.};
    missing("pipeline.bounds",[&]{Hardware check(incomplete,fixture.ir);});
    fixture.hardware["pipes"][0]["pipeline"]={{"limit",4},{"bounds",{-.5,-.5,.5,.5}}};
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    FactoryState state;
    state.machines.push_back({{0,1},0,1.});
    auto pipe=[&](int x){
        state.circuits.back().path.push_back(state.add({x,0},hardware.pipe,0,0,"feed"));
    };
    state.circuits.push_back({"feed",true,0,{},0,0});
    for(int x=0;x<4;++x)pipe(x);
    state.circuits.push_back({"feed",true,0,{},0,0});
    pipe(30);pipe(31);
    auto valid=[&](){
        try{FluidGraph graph(p,state);return true;}
        catch(const Blocked& e){
            ensure(e.conflict==Conflict::Pipeline&&e.net=="feed","wrong pipeline failure");
            return false;
        }
    };
    ensure(valid(),"joined two disjoint segments or rejected exact pipeline span");
    auto& port=p.modules.front().sockets.front();
    ensure(port.pipeline&&port.pipeline->limit==10,"lost the fluid box limit");
    port.pipeline->limit=3;
    ensure(!valid(),"missed the most restrictive fluid box on the segment");
    port.emits=false;
    ensure(valid(),"a one-way inlet enlarged the pipe segment");
    pipe(32);pipe(33);pipe(34);
    ensure(!valid(),"overextended pipe accepted");
}
void powerDetour(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["modules"]=J::array({smallRow("line","feed","part")});
    ir["nets"]={{"feed",item(1)},{"part",item(0,1)}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    hardware.poles.resize(1);
    auto& pole=hardware.poles.front();
    pole.size=1;pole.wire=2;pole.connections=2;
    Problem p(fixture.ir,hardware);
    // All feasible paths must first increase distance to the target.
    auto check=[&](bool excluded){
        FactoryState s;s.width=9;s.height=5;
        Board b(p,s);GridReport report;
        PowerGrid grid{p,s,b,{},report};
        set<Point> free{{2,1},{2,3},{4,3},{6,3},{6,1}};
        for(int y=0;y<s.height;++y)for(int x=0;x<s.width;++x)
            if(!free.contains({x,y}))b.claim({x,y});
        if(excluded)report.excluded.insert({4,3});
        grid.add({2,1},pole);grid.add({6,1},pole);
        try{
            auto wires=grid.connect(false);
            ensure(!excluded&&wires.size()==4&&report.relays==3,"wrong detour through a blocked aisle");
            vector<int> degree(s.assets.size());degree[0]=1;
            for(auto [i,j]:wires)
                ensure(++degree[i]<=2&&++degree[j]<=2&&copperLength(separation2(grid.center(i),grid.center(j)),pole,pole),
                       "relay path exceeded measured power limits");
        }catch(const Blocked& e){
            ensure(excluded&&string_view(e.what())=="power bridge","available relay chain rejected");
        }
    };
    check(false);check(true);
}
void powerChoices(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    const double rate=2./1.1;
    auto m=device(3,1.0625,.1,350000,J::array({{{"name","productivity-module-3"},{"quality","normal"},{"count",1}}}));
    m.update(J{{"id","gear"},{"recipe","iron-gear-wheel"},{"cycle",.5},{"crafts",rate},{"count",1},
               {"ports",{pin("iron-plate",-2),pin("iron-gear-wheel",1.1)}}});
    ir["modules"]=J::array({m});
    ir["nets"]={{"iron-plate",item(rate*2)},{"iron-gear-wheel",item(0,2)}};
    ir["input_limits"]={{"iron-plate",3.7}};
    Physical fixture(ir);
    physical::Hardware hardware(fixture.hardware,fixture.ir);
    physical::Problem p(fixture.ir,hardware);
    physical::Arrangement d;
    d.depth=p.limit;d.effort=5;d.gap=1;d.batchInputs=true;
    d.grid=physical::GridPolicy::Cover;d.partition.balanced=true;
    d.floor.width=11;d.floor.height=5;
    d.floor.poses={{{3,0},0,{0}}};
    d.chains={{1},{0}};
    physical::Mapping rows(p,d.depth,d.opposed,d.gap,d.partition);
    // Single-pole solutions protrude from the body. A second pole can
    // save a whole strip. Walk the real root sites, never inject a pole.
    for(int i=0;i<=6;++i){
        physical::Trial trial;
        physical::RouteFeedback feedback;
        d.prepare(rows,trial,i);
        d.realize(p,trial,feedback);
        auto metrics=physical::check(p,trial);
        ensure(metrics.at("verified")&&metrics.at("residual")==0,"unverified replacement pole");
        physical::PoleDomain proposals(d,trial,i);
        if(i==6){
            ensure(metrics.at("body_area")==24&&metrics.at("power").at("poles")==2,
                   "a smaller multi-pole solution disappeared");
            fixture.replay(d.decisions());
            // Neither single choice has to install to expose the pair.
            proposals.next();proposals.next();
            ensure(proposals.next().avoidPoles.size()==d.avoidPoles.size()+2,"lost simultaneous pole changes");
            return;
        }
        ensure(metrics.at("body_area")==32&&proposals.placed.size()==1,"unexpected grid parent");
        d=proposals.next();
    }
}
void localChoices(const J& hw){
    auto ir=smallPlant(hw);
    auto row=smallRow("part","feed","out");
    row["beacon"]={{"name","beacon"},{"quality","normal"},{"size",{3,3}},{"count",1},{"radius",3},
                   {"watts",480000},{"inventory",1},{"module_slots",2},
                   {"upgrades",J::array({{{"name","speed-module-3"},{"quality","normal"},{"count",2}}})}};
    ir["modules"]=J::array({row});
    ir["nets"]={{"feed",item(1)},{"out",item(0,1)}};
    Physical fixture(ir);
    physical::Hardware hardware(fixture.hardware,fixture.ir);
    physical::Problem p(fixture.ir,hardware);
    physical::Arrangement base;
    base.depth=p.limit;
    physical::Mapping m(p,base.depth,true);
    auto original=m.towerChoices();
    ensure(original.size()==1,"expected a single tower");
    physical::PartitionDomain towers(p,base,{}, {},{}, {},original);
    ensure(towers.product.next(),"missing tower site choice");
    auto alternate=towers.at(towers.product.value);
    physical::Mapping moved(p,base.depth,true,base.gap,alternate.partition);
    auto changed=moved.towerChoices();
    ensure(changed.size()==1&&changed!=original,"cover kept an excluded site");

    physical::SiteDomain sites;
    vector<int> items{0,1,2,3};
    sites.order("face",0,items);
    physical::PartitionDomain permutations(p,base,{}, {},sites.last,{});
    set<vector<int>> orders;
    do{
        auto d=permutations.at(permutations.product.value);
        physical::SiteDomain apply{d.partition.sites};
        auto order=items;
        apply.order("face",0,order);
        orders.insert(order);
    }while(permutations.product.next());
    ensure(orders.size()==24,"lost a joint permutation of four machine interfaces");
}
void selectDistribution(physical::Arrangement& d,const physical::Mapping& m,size_t cuts=0){
    using namespace physical;
    auto& p=m.p;
    std::mt19937 rng(0);
    d.plan(m,rng,0);
    Trial trial;
    d.prepare(m,trial,1);
    auto domain=proposeBranches(p,trial.s,0,true);
    if(cuts)erase_if(domain.balanced,[&](auto& v){return v.pattern->preferred.size()!=cuts;});
    ensure(!domain.balanced.empty(),"no regional candidates");
    d=d.withBranch(m,domain,rng);
}
void mixedBranch(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="strong";ir["regulation"]="quota";
    auto row=smallRow("assembly","left","out");
    row["ports"].push_back(pin("right",-1));
    ir["modules"]={row,smallRow("downstream","left","other")};
    ir["nets"]={{"left",item(2)},{"right",item(1)},{"out",item(0,1)},{"other",item(0,1)}};
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    for(int rank:{1,2}){
        Arrangement d;
        d.depth=p.limit;d.effort=5;d.variant=1;
        d.partition.sites[{"lanes",0,0}]=rank;
        Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
        d.floor.width=36;d.floor.height=25;
        for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{8+12*i,12},0});
        selectDistribution(d,m);
        ensure(d.supplyForks.size()==1,"lost the split before a mixed pickup");
        auto installed=fixture.replay(d.decisions());
        auto& entities=installed.layout.at("entities");
        auto n=ranges::count_if(entities,[](const J& e){return e.value("use_filters",false);});
        ensure(n==(rank==1?2:0),"incorrect filters on a paired pickup");
        if(rank==1){
            // The identity of a shared side is geometric, never the order
            // in which the two station objects were appended to a bank.
            auto state=d.bind(m);
            auto view=[&]{return logistics::Decision::write(supplyTopology(p,state,{"left","right"}));};
            auto before=view();
            int last=int(state.tracks.size())-1;
            ranges::reverse(state.tracks);
            for(auto& t:state.tracks)if(t.mate>=0)t.mate=last-t.mate;
            for(auto& c:state.circuits)for(int& id:c.tracks)id=last-id;
            ensure(view()==before,"renumbering tracks flipped a belt side");
            test::rejectTransport(installed,[](auto& t){
                int sides=0;
                for(auto& a:t.arcs){
                    auto& lane=a.channel.lane;
                    if(lane==logistics::Lane::Unbound)continue;
                    lane=lane==logistics::Lane::A?logistics::Lane::B:logistics::Lane::A;
                    ++sides;
                }
                ensure(sides>=2,"shared lanes missing from installed topology");
            });
            test::rejectTransport(installed,[](auto& t){
                for(auto& v:t.resources)if(v.function==logistics::Function::Distributor)
                    v.priority=v.priority<0?1:-1;
            });
            test::rejectTransport(installed,[](auto& t){
                for(auto& row:t.service)if(row.size()>=2){swap(row[0],row[1]);return;}
            },"inconsistent transport traversal");
        }
    }
}
void fourRegions(const J& hw){
    using namespace physical;
    auto ir=smallPlant(hw);
    ir["signals"]="strong";ir["regulation"]="quota";
    ir["nets"]["feed"]=item(4);
    for(int i=0;i<4;++i){
        auto name="part"+to_string(i);
        ir["modules"].push_back(smallRow(name,"feed",name.c_str()));
        ir["nets"][name]=item(0,1);
    }
    Physical fixture(ir);
    Hardware hardware(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hardware);
    Arrangement d;
    d.depth=p.limit;d.effort=5;d.variant=1;
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    d.floor.width=60;d.floor.height=28;
    for(int i=0;i<4;++i)d.floor.poses.push_back({{7+12*i,15},0});
    auto partial=d;
    selectDistribution(d,m);
    ensure(d.supplyForks.size()==3,"no nested takeoff");
    auto installed=fixture.replay(d.decisions());
    auto& paths=installed.layout.at("paths");
    ensure(ranges::any_of(paths,[](const J& path){
        return path.contains("branches")&&path.at("branches").size()==3&&
            ranges::all_of(path.at("branches"),[](const J& b){return b.value("balanced",false);});
    }),"nested takeoffs did not certify their demand");
    selectDistribution(partial,m,1);
    auto local=fixture.replay(partial.decisions());
    ensure(local.layout.at("feed_shares").size()==4&&ranges::any_of(local.layout.at("paths"),[](const J& path){
        return path.contains("branches")&&path.at("branches").size()==1&&path.at("branches")[0].value("balanced",false);
    }),"regional split lost its equal outlets or metered pickups");
    // One side can keep a serial tail while the other splits again.
    // Ask the normal branch cursor for both asymmetric choices.
    mt19937 rng(0);
    partial.plan(m,rng,0);
    Trial trial;
    partial.prepare(m,trial,1);
    BranchDomain domain;
    proposeBalanced(p,trial.s,supplyCuts(p,trial.s),domain);
    set<int> expanded;
    int steps=ir.at("optimization").at("passes");
    for(int i=0;i<steps&&!domain.empty()&&expanded.size()<2;++i){
        auto child=partial.withBranch(m,domain,rng);
        if(child.supplyForks.size()!=2)continue;
        for(auto& [_,site]:child.supplyForks)if(site.count==1)expanded.insert(site.track);
        auto out=fixture.replay(child.decisions());
        ensure(ranges::any_of(out.layout.at("paths"),[](const J& path){
            return path.contains("branches")&&path.at("branches").size()==2&&
                   ranges::all_of(path.at("branches"),[](const J& b){return b.value("balanced",false);});
        }),"partial subtree did not deliver its declared shares");
    }
    ensure(expanded.size()==2,"only one child can keep a serial tail");
}
void branches(const J& hw){
    auto ir=smallPlant(hw);
    ir["optimization"].update(J{{"seed",7},{"passes",6}});
    for(int i:{0,1}){
        auto input="feed"+to_string(i),output="out"+to_string(i);
        auto m=smallRow("part"+to_string(i),input.c_str(),output.c_str(),2);
        m.update(J{{"crafts",1.5},{"cycle",.5}});
        ir["modules"].push_back(m);
        ir["nets"][input]=item(3);
        ir["nets"][output]=item(0,1.5);
        ir["input_rules"][input]={{"edge","left"},{"through",true}};
    }
    Physical fixture(ir);
    auto report=fixture.search();
    auto& rows=report.at("archive");
    auto joint=ranges::find_if(rows,[](const J& row){
        return row.at("placement").contains("supply_bus")&&row.at("topology").at("takeoffs")==2;
    });
    ensure(report.at("attempts")<=6&&joint!=rows.end(),"no joint pre-routing proposal reached the archive");
    fixture.replay(joint->at("placement"));

    // Freeze the original counterexample's exterior. Query the generator
    // before any serial route exists. Locate each desired coordinate on
    // its own axis, then request the joint assignment in one visit.
    physical::Hardware hardware(fixture.hardware,fixture.ir);
    physical::Problem p(fixture.ir,hardware);
    physical::Arrangement d;
    d.depth=9;d.effort=5;d.variant=1;
    d.floor.width=10;d.floor.height=13;
    d.floor.poses={{{3,0},2},{{3,6},2}};
    d.chains={{0},{2},{1},{3}};
    physical::Mapping mapping(p,d.depth,d.opposed,d.gap,d.partition);
    physical::Trial trial;
    d.prepare(mapping,trial,1);
    auto domain=physical::proposeBranches(p,trial.s,0,true);
    // A small independent oracle for the oriented footprints, including
    // the four borders. No route, ranking or primary proposal is required.
    set<physical::ForkSite> expectedSites,actualSites;
    int track=domain.leaves.at(0).track;
    for(int y=0;y<d.floor.height;++y)for(int x=0;x<d.floor.width;++x)
        for(int dir=0;dir<4;++dir)for(int side:{-1,1}){
            physical::ForkSite site{track,{x,y},dir,side,false};
            auto inside=[&](physical::Point q){
                return q.x>=0&&q.y>=0&&q.x<d.floor.width&&q.y<d.floor.height;
            };
            if(inside(site.leaf())&&inside(site.input())&&inside(site.takeoff())&&inside(site.onward()))
                expectedSites.insert(site);
        }
    auto count=domain.product.last.at(0)-domain.leaves.at(0).preferred.size();
    for(size_t k=0;k<count;++k)actualSites.insert(domain.site(track,k));
    ensure(actualSites==expectedSites&&actualSites.size()==count,"junction domain lost or duplicated a coordinate");
    {
        // A whole two-station delivery must be able to leave the first
        // splitter recommendation without losing its order or orientation.
        physical::BranchDomain grouped;
        grouped.width=domain.width;grouped.height=domain.height;
        auto first=*expectedSites.rbegin();
        vector<int> stations{track,track+1,track+2};
        physical::BranchDomain::Pattern split{{0,stations,{{{track,track+1}},{-1}},{track+1}},{{first}}};
        grouped.balanced.emplace_back(std::make_shared<const physical::BranchDomain::Pattern>(move(split)),count);
        set<physical::ForkSite> reached;
        std::mt19937 rng(0);
        for(size_t test=0;test<=count;++test){
            vector<vector<int>> chains(1);
            set<int> flipped;
            auto site=grouped.take(chains,rng,flipped).at({track,-2});
            ensure(site.count==2&&chains[0]==stations&&flipped==set<int>{track+1},"grouped delivery changed");
            site.count=1;
            ensure(test||site==first,"lost preferred balanced junction");
            reached.insert(site);
        }
        ensure(grouped.empty()&&reached==expectedSites,"the first junction fixed the delivery geometry");
    }
    auto values=domain.product.value;
    ensure(values.size()==2,"lost an independent input circuit");
    for(size_t i=0;i<values.size();++i){
        int id=domain.leaves[i].track;
        physical::ForkSite expected{id,{7,4+3*id},1,1,false};
        for(values[i]=1;values[i]<=domain.product.last[i];++values[i])
            if(domain.at(values).at(expected.index())==expected)break;
        ensure(values[i]<=domain.product.last[i],"ranked junctions removed a valid site");
    }
    std::mt19937 rng(7);
    set<int> flipped;
    d.supplyForks=domain.take(d.chains,rng,flipped);
    ensure(flipped.empty(),"unrelated inlet rows were flipped");
    ensure(d.supplyForks==domain.at(values),"the joint proposal needs a successful serial route");
    auto serial=trial;
    physical::RouteFeedback feedback;
    auto baseline=d;
    baseline.supplyForks.clear();
    bool congested=false;
    try{baseline.realize(p,serial,feedback);}
    catch(const physical::Blocked& e){congested=string_view(e.what())=="routing congestion";}
    ensure(congested,"the serial counterexample no longer exercises a blocked path");
    for(auto& [id,site]:d.supplyForks){
        auto single=d;
        single.supplyForks.erase(id);
        auto result=invokePhysical(fixture.ir,fixture.hardware,single.decisions(),true);
        ensure(result.at("metrics").at("verified")&&result.at("metrics").at("bill")>=148,
               "unexpected single branch score");
    }
    auto proposal=d.decisions();
    auto verified=invokePhysical(fixture.ir,fixture.hardware,proposal,true);
    auto& metrics=verified.at("metrics");
    ensure(metrics.at("verified")&&metrics.at("body_area")==130&&metrics.at("bill")==129&&
           metrics.at("residual")==0,"joint branches changed throughput or cost");
    auto& topology=metrics.at("topology");
    ensure(topology.at("transport_work")>0&&topology.at("detour_steps")>=0&&
           topology.at("steps")==topology.at("ordered_steps").get<int>()+topology.at("detour_steps").get<int>(),
           "lost a junction or counted a shared trunk twice in the material distance");
    fixture.replay(proposal);
}
}
int main(){
    try{
        auto hw=fcc::J::parse(fcc::resource("FCC_EXAMPLE_JSON")).at("hardware");
        contactGroups();
        movingContacts(hw);
        tunnelContacts(hw);
        depositOrders();
        groupedLoads(hw);
        contactSupports(hw);
        partitionChoices(hw);
        independentDeliveries(hw);
        contactObligations(hw);
        deliveryComplement(hw);
        fractionalSupply(hw);
        sharedOutlet(hw);
        inventoryCircuits(hw);
        inventoryDestinations(hw);
        inventoryRatios(hw);
        sharedGoalMix();
        residualTransfers();
        downstreamInjection(hw);
        pooledJunction(hw);
        constrainedJunction(hw);
        endpointOrders(hw);
        contactCapacity(hw);
        fixedSplits(hw);
        laneChoices(hw);
        terminalPairs(hw);
        terminalReservations(hw);
        jointIntakes(hw);
        sharedFace(hw);
        outletConflicts(hw);
        controlBoundaries(hw);
        simultaneousMotion(hw);
        physicalGrouping(hw);
        pipelineExtent(hw);
        sharedPipeRows(hw);
        powerDetour(hw);
        powerChoices(hw);
        localChoices(hw);
        fourRegions(hw);
        mixedBranch(hw);
        branches(hw);
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
