#include <fcc/language.hpp>
#include <deque>
#include <memory>
#include <iostream>
#include "physical_fixture.hpp"
#include "search/partition_domain.hpp"
#include "search/packing.hpp"
#include "search/regions.hpp"

namespace {
using namespace fcc;
using test::Physical;
J item(double in=0.,double out=0.){
    return {{"kind","item"},{"supply",in},{"demand",out},{"stack_size",100}};
}
J pin(const char* key,double amount){
    return {{"net",key},{"amount",abs(amount)},{"side",amount>0?"out":"in"}};
}
J plant(const J& hw){
    return {{"schema","factorycc.production.v1"},{"hardware",hw},{"mods",hw.at("mods")},{"name","test"},
            {"planet","nauvis"},{"delivery","belt"},{"fixed_machines",false},
            {"optimization",{{"seed",0},{"islands",2},{"rounds",1},{"samples",2},{"workers",2},{"passes",32},{"guide","off"}}}};
}
J device(int tier,double speed,double bonus,int watts,J upgrades=J::array()){
    return {{"machine","assembling-machine-"+to_string(tier)},{"speed",speed},{"bonus",bonus},
            {"watts",watts},{"electric",true},{"recipe_finished",true},{"inventory",4},{"size",{3,3}},{"module_slots",tier==3?4:2},
            {"machine_type","assembling-machine"},{"fluid_ports",J::array()},{"upgrades",move(upgrades)}};
}
J smallPlant(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["input_layout"]="centralized";
    ir["allowed_devices"]={{"belts",{"transport-belt"}}};
    ir["optimization"].update(J{{"islands",1},{"workers",1},{"rounds",0},{"passes",8}});
    return ir;
}
J smallRow(string id,const char* input,const char* output,double amount=1){
    auto m=device(2,.75,0,155000);
    m.update(J{{"id",id},{"recipe",id},{"cycle",.75},{"crafts",1.},{"count",1},
               {"ports",{pin(input,-amount),pin(output,1)}}});
    return m;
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
        s.tracks[1].taps.front().machine=0;
        ensure(regions().size()==1,"a shared producer was split without proving independence");
    };
    check(true);
    ir["modules"][0].update(J{{"count",1},{"cycle",.375}});
    check(false);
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
    if(cuts)erase_if(domain.balanced,[&](auto& v){return v.preferred.size()!=cuts;});
    ensure(!domain.balanced.empty(),"no regional candidates");
    set<int> flipped;
    d.supplyForks=domain.take(d.chains,rng,flipped);
    int id=0;
    for(size_t i=0;i<m.banks.size();++i){
        auto& rev=d.floor.poses[i].reverse;
        for(int j=0;j<int(m.banks[i].tracks.size());++j)
            if(flipped.contains(id++)&&!rev.erase(j))rev.insert(j);
    }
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
        physical::BranchDomain::Split split{{0,{first},0,-1,stations,{track+1}}};
        split.route.sites.front().count=2;
        split.preferred={{first}};
        split.locations.axis(count);
        grouped.balanced.push_back(move(split));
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
        partitionChoices(hw);
        independentDeliveries(hw);
        fractionalSupply(hw);
        sharedOutlet(hw);
        endpointOrders(hw);
        contactCapacity(hw);
        fixedSplits(hw);
        laneChoices(hw);
        sharedFace(hw);
        outletConflicts(hw);
        controlBoundaries(hw);
        simultaneousMotion(hw);
        physicalGrouping(hw);
        pipelineExtent(hw);
        powerDetour(hw);
        powerChoices(hw);
        localChoices(hw);
        fourRegions(hw);
        mixedBranch(hw);
        branches(hw);
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
