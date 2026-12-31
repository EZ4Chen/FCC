#include <fcc/compiler.hpp>
#include <fcc/language.hpp>
#include <fcc/model/freshness.hpp>
#include <fcc/model/probability.hpp>
#include "physical_fixture.hpp"
#include "search/schedule.hpp"
#include "search/return_domains.hpp"
#include "routing/service_analysis.hpp"
#include "routing/signal_domain.hpp"
#include "routing/supply_tree.hpp"
#include "placement/service_pressure.hpp"
#include "placement/equipment.hpp"
#include <iostream>

namespace {
using fcc::J;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void serviceCuts(){
    // Two production/consumption pairs. Independent peak sums would
    // charge the already served first consumer to the middle segment.
    physical::ServiceCut cut{0,0,5};
    cut.pass(20,23);
    check(cut.upper()==23,"supply headroom");
    cut.pass(-18,22);
    check(cut.upper()==3,"outstanding downstream headroom");
    cut.pass(16,17);
    check(cut.upper()==19,"interleaved deposit");
    cut.pass(-18,19);
    check(cut.upper()==0,"balanced internal belt");
    physical::ServiceSpans spans;
    physical::Asset east{{2,5},"",1,1,{}},west{{10,5},"",3,1,{}},cross{{4,2},"",2,1,{}};
    check(spans.reserve(east,5,2)&&!spans.reserve(west,3,2)&&!spans.reserve(west,9,2),
          "same layer span interception");
    check(spans.reserve(west,2,2)&&spans.reserve(west,9,1)&&spans.reserve(cross,6,2),
          "independent span, grade or crossing");
}
void serviceOrder(){
    // Different arms on opposite faces: reversing the supply traversal
    // alone need not improve the charged machine's first return.
    physical::FactoryState s;
    std::vector<int> deposits,pickups;
    for(int i=0;i<5;++i){
        int x=2+10*i;
        deposits.push_back(int(s.tracks.size()));
        s.tracks.push_back({"item",-1,0,0,{{i,{x,0},2.,0}}});
        pickups.push_back(int(s.tracks.size()));
        s.tracks.push_back({"item",-1,0,0,{{i,{x,3},-1.,0}}});
    }
    auto a=deposits,b=pickups;
    std::swap(b.front(),b.back());
    auto distanceSum=[&]{
        int result=0;
        for(auto path:{a,b}){
            if(path==a)std::reverse(path.begin(),path.end());
            int last=0,work=0;
            for(int id:path){
                int x=s.tracks[id].taps.front().p.x;
                work+=std::abs(x-last);last=x;result+=work;
            }
        }
        return result;
    };
    int before=distanceSum();
    physical::returns::sequence(s,a,b,{0,0},{0,3});
    check(std::ranges::is_permutation(a,deposits)&&std::ranges::is_permutation(b,pickups)&&
          distanceSum()<before,"service order lost a station or retained a dominated detour");
    // In circulation mode the leading arc is paid by every return.
    a=deposits;b=pickups;
    physical::returns::sequence(s,a,b,{0,0},{0,3},true);
    check(a.back()==deposits.front()&&b.front()==pickups.front()&&distanceSum()==220,
          "circulation order ignored the stock sockets or omitted a visit");
    // End points of a measured belt are not interchangeable with the
    // output of its release gate, even for the same material.
    s.tracks.push_back({"item",0,0,0,{{-1,{0,3},5.,0,-1,0}}});
    auto& source=s.tracks.back();
    physical::Circuit c{"item",false,1,{int(s.tracks.size()-1),pickups[0],pickups[1]},0,0,{},{}};
    source.port=retention::Port::internal;
    check(physical::releasedTree(s,c),"net outlet could not branch");
    source.port=retention::Port::recycle;
    check(!physical::releasedTree(s,c),"a splitter would invalidate the stock reader");
    source.port=retention::Port::internal;
    c.tracks.push_back(deposits[0]);
    check(!physical::releasedTree(s,c),"a deposit entered a release-only tree");
}
// Exercise both dispatch decisions above the capacity DP. Vary the actual
// allowed belt list, without changing the four physical stations.
void stationDomain(const J& example){
    test::Physical model(example);
    std::set<std::vector<int>> previous;
    for(int grades:{1,2}){
        auto data=model.hardware;
        auto& belts=data.at("belts");
        while(int(belts.size())>grades)belts.erase(belts.size()-1);
        physical::Hardware hw(data,model.ir);
        physical::Problem p(model.ir,hw);
        p.boundary["probe"]=0.;
        {
            // The same two supplies can terminate together after the
            // surplus has been assigned elsewhere, never before that.
            physical::FactoryState s;
            s.tracks={{"a",0,0,1,{{0,{3,2},-1,0}},1,{2,3},1},
                      {"b",0,0,1,{{0,{3,2},-1,1}},0,{4,3},3},
                      {"a",1,0,1,{{1,{3,6},2,2}}},
                      {"b",1,0,1,{{2,{5,6},1,3}}}};
            s.circuits={{"a",false,1,{2,0},0,1,{},{}},{"b",false,1,{3,1},0,0,{},{}}};
            bool blocked=false;
            try{physical::assignPorts(p,s);}
            catch(const physical::Blocked& e){blocked=e.conflict==physical::Conflict::Interface;}
            check(blocked,"a mixed pickup must not continue to an export");
            s.tracks[2].taps.front().amount=1;
            s.circuits.front().output=0;
            physical::assignPorts(p,s);
        }
        std::vector<double> rates{6,4,-3,-7};
        std::vector<int> path{0,1,2,3};
        std::set<std::vector<int>> expected;
        do{
            double q=0;
            bool ok=true;
            for(int i:path){q+=rates[i];ok&=q>=0&&q<=hw.lane("probe");}
            if(ok)expected.insert(path);
        }while(std::next_permutation(path.begin(),path.end()));
        check(expected.size()==(grades==1?2:6),"unexpected lane capacities in fixture");
        for(int variant:{0,1}){
            physical::FactoryState state;
            state.width=32;state.height=16;
            for(int i:path)state.tracks.push_back({"probe",i,1,0,{{-1,{2+i*5,5},rates[i],-1}}});
            physical::SupplyChoices choices{384};
            physical::allocate(p,state,variant,{},{},&choices);
            std::mt19937 rng(0);
            physical::schedule(p,state,rng,0,&choices);
            check(state.circuits.size()==1,"split an unbalanced subset");
            std::set<std::vector<int>> found{state.circuits.front().tracks};
            for(auto& order:choices.orders)found.insert(order.tracks);
            check(std::ranges::includes(found,previous),"a faster belt removed a feasible station order");
            check(found==expected,"generated orders disagree with physical prefix bounds");
            previous=std::move(found);
            if(grades==1&&!variant){
                physical::CapacitySearch proofs;
                physical::SupplyChoices probe{1};
                probe.capacity=&proofs;
                auto tryLevel=[&](double cap){
                    using Orders=physical::Blocked::Orders;
                    try{
                        auto v=physical::interleave(p,state,"probe",{0,1},{2,3},cap,0,&probe,{});
                        check(v.size()==4,"incomplete supply witness");
                        return Orders::Unspecified;
                    }catch(const physical::Blocked& failure){return failure.orders;}
                };
                using Orders=physical::Blocked::Orders;
                check(tryLevel(6.5)==Orders::FixedStations&&tryLevel(6)==Orders::KnownConflict&&
                      tryLevel(7.5)==Orders::Unspecified,"capacity proof escaped its premises");
            }
        }
    }
}
J item(double input=0.,double output=0.){
    return {{"kind","item"},{"supply",input},{"demand",output},{"stack_size",100}};
}
J op(const char* id,int count,double crafts,double cycle,J pins){
    return {{"id",id},{"recipe",id},{"machine","assembling-machine-2"},{"count",count},{"crafts",crafts},
            {"speed",1.},{"cycle",cycle},{"watts",150000},{"electric",true},{"recipe_finished",true},{"size",{3,3}},{"bonus",0},
            {"upgrades",J::array()},{"inventory",4},{"fluid_ports",J::array()},{"ports",std::move(pins)}};
}
J pin(const char* key,double q,double probability=1.){
    J v={{"net",key},{"side",q<0?"in":"out"},{"amount",std::abs(q)}};
    if(probability<1)v["probability"]=probability;
    return v;
}
void productFreshness(J snapshot){
    fcc::Compiler compiler({});
    const auto baseline=compiler.prepare(snapshot).source;
    const J rule={{"reset_freshness_on_craft",false},{"always_fresh",false},{"percent_spoiled",.5}};
    snapshot["recipes"]["transport-belt"]["products"][0].update(rule);
    snapshot["recipes"]["iron-gear-wheel"]["products"][0]["reset_freshness_on_craft"]=true;
    check(compiler.prepare(snapshot).source==baseline,"recipe flags made a stable product perishable");

    auto& row=snapshot.at("evaluated").at("floor/0");
    row["perishable"]["transport-belt"]={{"ticks",3600},{"trigger",false}};
    auto ir=compiler.prepare(snapshot).source;
    int rules=0;
    for(auto& step:ir.at("modules"))for(auto& p:step.at("ports"))if(p.contains("freshness")){
        check(p.at("side")=="out"&&p.at("net")=="transport-belt"&&p.at("freshness")==rule,
              "freshness rule changed or attached to the wrong product");
        ++rules;
    }
    check(rules==1&&ir.at("nets").at("transport-belt").at("spoil").at("ticks")==3600,
          "lost the measured shelf life or its product rule");
    auto rejected=[&]{
        try{compiler.prepare(snapshot);}catch(const std::invalid_argument&){return true;}
        return false;
    };
    row["perishable"]["transport-belt"]["ticks"]=0;
    check(rejected(),"zero shelf life accepted");
    row.erase("perishable");
    check(rejected(),"missing shelf-life capture treated as an empty capture");
}
void burntResult(J snapshot){
    fcc::Compiler compiler({});
    auto& factory=snapshot["planner"];
    auto& floor=factory["top_floor"];
    auto& row=floor["lines"][0];
    auto& measured=snapshot["evaluated"]["floor/0"];
    measured["prototype"]["electric"]=false;
    measured["prototype"]["idle_power_watts"]=0;
    measured["fuel"]={{"name","fuel"},{"per_second",.15},{"burnt_result","residue"}};
    measured["productivity_bonus"]=.2;
    // Five machines, 1.5 crafts/s each. Only the recipe yield gets +20%.
    factory["products"][0]["amount"]=row["products"][0]["amount"]=18.;
    auto supply=[](const char* name){return J{{"proto",{{"name",name},{"category","item"}}},{"amount",.75}};};
    floor["ingredients"].push_back(supply("fuel"));
    row["machine"]["fuel"]=supply("fuel");
    floor["byproducts"]=row["byproducts"]=J::array({supply("residue")});
    snapshot["item_stack_sizes"].update(J{{"fuel",50},{"residue",200}});
    auto ir=compiler.prepare(snapshot).source;
    const auto& net=ir.at("nets").at("residue");
    check(net.at("demand")==.75&&net.at("surplus")==.75&&net.at("stack_size")==200,"FP residue ledger");
    int mouths=0;
    for(auto& m:ir.at("modules"))for(auto& p:m.at("ports"))if(p.at("net")=="residue"){
        ++mouths;
        check(p.at("side")=="out"&&p.at("exempt")==p.at("amount")&&
              p.at("amount")==m.at("fuel").at("amount"),"residue should follow fuel, not productivity");
    }
    check(mouths==1,"duplicated fuel byproduct");
    row["byproducts"][0]["amount"]=1.5;
    try{compiler.prepare(snapshot);}catch(const std::invalid_argument&){return;}
    check(false,"inconsistent FP residue accepted");
}
void localization(const J& example){
    fcc::Compiler compiler({});
    fcc::Progress progress{[](auto){},[](bool,int){},{}};
    auto compile=[&](fcc::Language lang){
        fcc::LanguageScope locale(lang);
        auto plan=compiler.prepare(example);
        return compiler.compile(plan,plan.form.at("settings"),"static",progress);
    };
    auto zh=compile(fcc::Language::Chinese),en=compile(fcc::Language::English);
    check(zh.design==en.design&&zh.metrics==en.metrics,"language changed the physical design");
    auto reason=[](const auto& r){
        return r.profile.at("allocation").at("rounds").at(0).at("reason");
    };
    check(reason(zh)!=reason(en),"physical worker ignored the request language");
    int markers=0;
    for(auto& e:en.layout.at("entities"))if(e.contains("player_description")){
        check(fcc::str(e.at("player_description")).starts_with("Planned input "),"untranslated input marker");
        ++markers;
    }
    check(markers>0&&zh.code!=en.code,"exported blueprint lacks localized notes");
    fcc::LanguageScope english(fcc::Language::English);
    auto replay=compiler.verify(zh.design,"static",progress);
    check(replay.code==en.code&&replay.layout==en.layout,"cross-language replay changed the blueprint");
}
void speculativeForks(){
    using namespace physical;
    ForkReport report;
    report.sites.push_back({0,{2,2},1,1,false});
    const auto prefix=J(report.sites);
    std::vector<ForkSite> edit{{1,{4,4},1,-1,false}};
    auto invalid=[]()->J{require(false,"bad port");return {};};
    check(!report.validate(false,edit,invalid)&&J(report.sites)==prefix&&
          report.rejected.at(0).at("prefix")==prefix&&report.rejected.at(0).at("edit")==J(edit)&&
          report.rejected.at(0).at("reason")=="bad port","speculative rejection damaged the parent");
    bool rejected=false,propagated=false;
    try{report.validate(true,edit,invalid);}catch(const PhysicalViolation&){rejected=true;}
    try{report.validate(false,edit,[]()->J{throw std::runtime_error("solver");});}
    catch(const std::runtime_error&){propagated=true;}
    check(rejected&&propagated&&report.rejected.size()==1,"replay or solver error was suppressed");
}
void releaseWitnesses(){
    using physical::services::ReleaseGraph;
    ReleaseGraph graph;
    // S--a--b and S--c--d. A second isolated a must not create
    // a shortcut. Each of two loads accepts either branch.
    graph.nodes={{-1,-1,{1,3}},{0,10,{0,2}},{1,11,{1}},
                 {2,12,{0,4}},{3,13,{3}},{0,14,{}}};
    ChannelQuote plan;
    graph.propose({0},{{2,3},{1,4}},plan,64);
    std::set<std::vector<int>> jobs;
    for(auto& r:plan.releases)jobs.insert(r.jobs);
    check(jobs==std::set<std::vector<int>>{{0,1},{0,2},{2,3}},"lost a minimal OR/AND witness");
    ChannelQuote isolated;
    graph.propose({0},{{5},{4}},isolated,64);
    check(isolated.releases.empty(),"contracted disconnected tiles of one job");
    ChannelQuote shortRun;
    graph.propose({0},{{2},{4}},shortRun,1);
    check(shortRun.unfinished&&shortRun.releases.empty(),"lost budget exhaustion");
    ChannelQuote chain;
    ReleaseGraph::Frontier cursor{{0},{{2},{4}}};
    check(!graph.advance(cursor,chain,1)&&graph.advance(cursor,chain,64),"lost paused release graph");
    check(chain.releases==std::vector<ChannelRelease>{{{0,1,2,3},{10,11,12,13}}},
          "release group silently limited to pairs");
}
void pairedService(const J& example){
    using namespace physical;
    test::Physical model(example);
    Hardware hw(model.hardware,model.ir);
    Problem p(model.ir,hw);
    p.mixedInputs=true;
    p.inventory=false;
    p.stochastic=false;
    p.boundary["a"]=2;p.boundary["b"]=2;
    FactoryState base;
    base.width=22;base.height=15;
    p.owner.assign(4,0);
    for(int id=0;id<4;++id){
        base.machines.push_back({{3+4*id,1},0,1.,0,Module::Reading{1,0}});
        Track t{id%2?"b":"a",id,1,1,{{id,{10+5*(id%2),id<2?8:6},-1,-1}}};
        t.bus=0;t.inletLane=id%2;t.visitRank=id;t.endpoints(true,id!=3);
        base.tracks.push_back(t);
    }
    for(int j=0;j<2;++j){
        Circuit c{j?"b":"a",false,1,{j,j+2},2,0,{0,6}};
        c.inletOwner=j?0:-1;c.peerTrack=3-j;c.itinerary={0,1,2,3};
        base.circuits.push_back(c);
    }
    auto domain=proposeBranches(p,base,0,true);
    check(!domain.ranked.empty(),"mixed trunk has no physical fork candidate");
    bool routed=false;
    for(auto& proposal:domain.ranked){
        auto s=base;
        auto site=proposal.sites.front();
        check(site.count==2,"split leaves an unconsumed lane");
        SupplyBranches forks{{site.index(),site}};
        Board board(p,s);ExitConflicts conflicts;RouteFeedback feedback;
        try{
            reserveBranches(p,s,board,forks,conflicts);
            route(p,s,board,feedback,52,5,nullptr,{},forks);
        }catch(const Blocked&){continue;}
        auto& a=s.circuits[0];auto& b=s.circuits[1];
        check(a.branches.size()==1&&b.branches.size()==1&&a.path==b.path&&
              a.branches[0].path==b.branches[0].path&&a.branches[0].splitter==b.branches[0].splitter&&
              a.stations(a.branches[0])==vector<int>{0}&&b.stations(b.branches[0])==vector<int>{1},
              "a shared physical fork needs two distinct logical transfers");
        routed=true;break;
    }
    check(routed&&base.circuits[0].branches.empty(),"no joint installation or modified serial witness");
    auto& s=base;
    s.tracks.clear();s.circuits.clear();s.machines.clear();
    p.modules.resize(2);p.owner={0,0,1};
    p.boundary["x"]=-1.5;p.boundary["y"]=-1;p.boundary["a"]=2.5;
    for(int i=0;i<2;++i){
        p.modules[i].key=i?"y":"x";
        p.modules[i].pins={{"a",-1,false,0},{p.modules[i].key,1,false,0}};
    }
    for(int i=0;i<3;++i){
        double q=i==2?1.:.75;
        s.machines.push_back({{},0,q,0,Module::Reading{1,0}});
        s.tracks.push_back({"a",i,1,1,{{i,{},-q,-1}}});
    }
    s.circuits.push_back({"a",false,1,{0,1,2},2.5,0});
    J goals;
    auto risk=ServicePressure::inspect(p,s,&goals);
    check(risk.competition.contains("a")&&risk.consumers==set<int>{0,1}&&
          goals.at(1).at("residual_if_admitted")==.5,"missed competition for a fractional operation");
    p.owner[2]=0;
    check(ServicePressure::inspect(p,s).competition.empty(),"interchangeable assignments were frozen");
}
void signalDomain(){
    // Two independent circuits. The short path through 5 blocks 3->4;
    // the other path through 6 is accessible to 1 and 2 only.
    physical::SignalDomain domain({
        {1,{{-6,4},4}},{2,{{6,4},4}},
        {3,{{0,-6},3}},{4,{{0,6},3}},
        {5,{{0,0},4}},{6,{{0,8},4}}},{5,6});
    auto first=domain.route(1,{2},{});
    check(!first.missing&&first.used.contains(5),"missing original circuit");
    auto blocked=domain.route(3,{4},first.used);
    check(blocked.missing==4,"relay ownership leaked");
    auto detour=domain.route(1,{2},{},{{5,1}});
    auto second=domain.route(3,{4},detour.used);
    check(!detour.missing&&detour.used.contains(6)&&!second.missing,"parallel stock detour lost");
    check(domain.route(1,{2},{5,6}).missing==2,"foreign terminal used as relay");
    check(!domain.route(1,{2},{}).missing,"pressure changed geometric reach");
    physical::SignalDomain pair({{1,{{0,0},9}},{2,{{7,0},3}}},{});
    check(pair.route(1,{2},{}).missing==2,"one sided circuit reach");
}
void parallelCover(const J& example){
    test::Physical model(example);
    physical::Hardware hw(model.hardware,model.ir);
    physical::Problem p(model.ir,hw);
    auto compute=[&](int workers){
        physical::Team team(workers);
        physical::ParallelWork counters;
        physical::ParallelWork::Scope scope(counters,team);
        physical::FactoryState s;
        s.width=s.height=120;
        physical::Board b(p,s);
        physical::GridReport report;
        physical::PowerGrid grid{p,s,b,{},report};
        grid.add({0,0},hw.poles.front());
        for(int y=4;y<116;y+=6)for(int x=4;x<116;x+=6){
            physical::Point q{x,y};
            b.claim(q,s.add(q,hw.arms.front().name));
        }
        grid.cover();
        if(workers>1)check(counters.coverRounds>0,"missing parallel coverage pass");
        std::vector<std::tuple<int,int,std::string>> poles;
        for(int id:grid.pending){
            auto& a=s.assets[id];
            poles.emplace_back(a.p.x,a.p.y,a.name);
        }
        return poles;
    };
    check(compute(1)==compute(4),"parallel coverage changed pole order or hardware");
}
void servicePressure(const J& example){
    test::Physical model(example);
    physical::Hardware hw(model.hardware,model.ir);
    physical::Problem p(model.ir,hw);
    physical::Trial t;
    auto& s=t.s;
    s.width=13;s.height=8;
    auto& pole=hw.poles.front();
    pole.radius=2.5;pole.wire=12;pole.size=1;
    s.add({0,0},pole.name);s.add({12,0},pole.name);
    for(int x=5;x<=7;++x)s.add({x,3},"transport-belt");
    t.routed.legs.push_back({-1,-1,2,5});
    physical::services::Site site(p,t);
    site.loads={{{4,1},1},{{8,5},1}};
    physical::services::Dependencies map(site.board,s,t.routed);
    map.electrical(site);
    auto at=[&](int x){return map.cells[site.board.index({x,3})];};
    check(at(5).owner<0&&at(7).owner<0&&at(6).owner==0,"routing endpoints incorrectly released");
    check(at(6).power==2,"blocked unique pole not detected");
    physical::services::Posts extra{{0,{0,0}},{1,{4,1}},{0,{8,5}}};
    check(!site.install(extra,{}),"unrequested pole growth");
    auto enlarged=site.install(extra,{},true);
    check(enlarged&&enlarged->s.assets.size()==6&&enlarged->wires.size()==2&&
          enlarged->s.assets.back().p==physical::Point{8,5}&&
          enlarged->s.assets[3].p==physical::Point{6,3},"joint install lost a fixed suffix");
    {
        physical::Trial wired;
        auto& state=wired.s;
        state.width=13;state.height=8;
        state.anchor={0,0};
        state.add({0,0},pole.name);
        state.add({2,0},pole.name);
        state.add({5,0},pole.name);
        state.add({8,0},pole.name);
        state.signals.push_back({1,3,1});
        physical::services::Site constrained(p,wired);
        // Drop slot 1 and change the order. The original signal pole
        // must still be entity 3 after repacking the free service slots.
        physical::services::Posts keep{{0,{0,0}},{2,{5,0}},{3,{8,0}}};
        auto reduced=constrained.install(keep,{});
        check(reduced&&reduced->s.assets.size()==3&&reduced->s.assets[2].p==physical::Point{5,0}&&
              reduced->s.signals==state.signals&&reduced->wires.size()==2,"pinned relay remapped");
        check(constrained.fitsIndices(3)&&!constrained.fitsIndices(2),"pinned service slot bound");
        keep[1].second={6,0};
        check(!constrained.install(keep,{}),"signal pole moved without reconnecting");
        keep.erase(keep.begin()+1);
        check(!constrained.install(keep,{}),"signal pole silently removed");
    }
    check(!site.fitsIndices(int(s.assets.size())-1)&&site.fitsIndices(int(s.assets.size())),
          "fixed suffix lost during pole contraction");
    t.grid.excluded.insert({6,3});
    physical::services::Dependencies excluded(site.board,s,t.routed);
    excluded.electrical(site);
    check(!excluded.cells[site.board.index({6,3})].power,"excluded pole counted");

    {
        auto equipment=model.hardware;
        physical::Hardware cells(equipment,model.ir);
        physical::Problem request(model.ir,cells);
        cells.hub="test-cell";cells.hubSize=1;cells.hubRadius=3;
        physical::Trial t2;
        auto& state=t2.s;
        state.width=14;state.height=8;
        state.provider=state.add({1,3},"transport-belt");
        int box=state.add({11,3},"transport-belt");
        state.charges.push_back({0,0,box,0,1,"seed"});
        state.roboports={state.add({3,3},cells.hub),state.add({9,3},cells.hub)};
        physical::services::Site network(request,t2);
        physical::services::Relocation root(network,state.roboports[0]),leaf(network,state.roboports[1]);
        check(root.allowed({3,3})&&leaf.allowed({9,3})&&root.allowed({4,3})==false,
              "lost the provider while moving the root");
        check(!root.allowed({2,3})&&!leaf.allowed({8,3})&&!leaf.allowed({11,3}),
              "facility edit lost a relay, requester or occupied footprint");
    }
    p.heat.emplace().loads["transport-belt"]=10000;
    physical::Trial cold;
    auto& floor=cold.s;
    floor.width=floor.height=5;
    floor.add({2,1},"transport-belt");
    floor.add({1,1},"transport-belt");
    floor.add({1,2},"transport-belt");
    cold.routed.legs.push_back({-1,-1,0,3});
    physical::Board board(p,floor);
    for(int y=0;y<5;++y)for(int x=0;x<5;++x)
        if(!((x==1&&y==0)||(x==0&&y==1)))board.claim({x,y},x==1&&y==1?1:-2);
    physical::services::Dependencies bridge(board,floor,cold.routed);
    bridge.thermal(p,floor,board,1);
    check(bridge.cells[board.index({1,1})].heat>0,"missed bridge to a second thermal region");
}
void heatComponents(const J& example){
    test::Physical model(example);
    physical::Hardware hw(model.hardware,model.ir);
    physical::Problem p(model.ir,hw);
    p.heat.emplace().loads["transport-belt"]=10000;
    physical::FactoryState s;
    s.width=s.height=5;
    physical::Board b(p,s);
    // Both edge cells can heat the first load diagonally. They
    // cannot transmit to one another through their common corner.
    for(int y=0;y<5;++y)for(int x=0;x<5;++x)
        if(!((x==1&&y==0)||(x==0&&y==1)))b.claim({x,y});
    s.add({1,1},"transport-belt");
    physical::heating::ReachableHeat shared(p,s,b,1);
    shared.select();
    physical::heating::RegionMemo memo;
    physical::heating::FacilityWork work;
    check(shared.regions.size()==2&&shared.mandatory==0&&shared.rebuild(memo,work,true)[0].size()==1,
          "alternative heat access was double counted");
    s.add({2,1},"transport-belt");
    s.add({1,2},"transport-belt");
    physical::heating::ReachableHeat forced(p,s,b,1);
    forced.select();
    check(forced.possible&&forced.mandatory==2&&forced.rebuild(memo,work,true)[1].size()==2,
          "diagonal heat coverage was mistaken for a pipe connection");
    physical::heating::ReachableHeat blocked(p,s,b,0);
    check(!blocked.possible,"invented a heat source on an occupied tile");

    // The two assignments use global load coverage. Reusing a warm
    // region after changing a wall, a target or a root must match a
    // fresh computation, including tie-breaking and pipe order.
    physical::heating::RegionMemo cache;
    physical::heating::FacilityWork cold,hot;
    for(int mask=0;mask<32;++mask){
        physical::FactoryState state;
        state.width=7;state.height=6;
        physical::Board board(p,state);
        for(physical::Point q:std::array<physical::Point,4>{{{1,1},{2,4},{4,1},{5,3}}}){
            state.add(q,"transport-belt");
            board.claim(q);
        }
        for(int y=0;y<5;++y)if(mask&(1<<y))board.claim({3,y});
        physical::heating::ReachableHeat domain(p,state,board,1);
        check(domain.possible,"invalid heat reuse fixture");
        domain.select();
        for(int pass=0;pass<4;++pass){
            if(pass==1)std::ranges::reverse(domain.regions.front().roots);
            if(pass==2)std::ranges::reverse(domain.options.front());
            auto plain=domain.rebuild(cache,cold,false);
            auto saved=domain.rebuild(cache,hot,true);
            check(plain==saved,"cached region changed the ordered pipes");
        }
    }
    check(hot.hits>0&&hot.forks>0&&hot.pops<cold.pops&&cold.trials==hot.trials,
          "thermal reuse did not exercise shared prefixes and exact hits");

    // Only the right region is forced. Both choices at the left still
    // cost a second inlet until two different route tiles are vacated.
    physical::FactoryState two;
    two.width=7;two.height=5;
    two.add({1,1},"transport-belt");two.add({5,1},"transport-belt");
    physical::Board room(p,two);
    for(int y=0;y<5;++y)for(int x=0;x<7;++x)
        if(!((x==1&&y==0)||(x==0&&y==1)||(x==4&&y<=2)))room.claim({x,y});
    physical::heating::ReachableHeat optional(p,two,room,1);
    check(optional.possible&&optional.mandatory==1,"invalid optional component fixture");
    physical::services::Dependencies dep(room,two,{});
    dep.legs={{room.index({2,2})},{room.index({3,2})}};
    for(int j=0;j<2;++j)dep.cells[dep.legs[j][0]].owner=j;
    dep.thermal(p,two,room,1);
    check(!dep.plan.releases.empty()&&dep.plan.releases.front().jobs==std::vector<int>{0,1},
          "mistook a weak lower bound for an optimal inlet count");
}
void thermalSweeps(){
    using namespace physical::heating;
    physical::Hardware::Thermal pipe{1.e9,1000.,1.,1.e6,1};
    Network n{{},{},pipe};
    // One slow loop, one fast tree gaining an inlet, one isolated source.
    // The last alters global tolerance without affecting either trajectory.
    for(int i=0;i<9;++i)n.nodes.push_back({{i,0},i+1,(i==0||i==5||i>=7)?0:-1});
    auto wire=[&](int i,int j){n.nodes[i].links.push_back(j);n.nodes[j].links.push_back(i);};
    wire(0,1);wire(1,2);wire(1,3);wire(2,4);wire(3,4);wire(5,6);wire(6,7);
    using Frame=std::vector<uint64_t>;
    auto bits=[](double d){return std::bit_cast<uint64_t>(d);};
    auto compare=[&](ThermalTrace& trace,bool multi,double other,double loop=1.e6){
        std::vector<Frame> expected;
        ThermalWork work;
        auto run=[&](ThermalTrace* cache){
            n.connect(multi);
            n.nodes[4].load=loop;
            n.nodes[6].load=50000;
            n.nodes[8].load=other;
            size_t index=0;
            auto result=n.solve(cache,multi,cache?&work:nullptr,[&](const Network& net,double residual){
                Frame row{bits(residual)};
                for(auto& u:net.nodes){
                    row.push_back(bits(u.drop));
                    if(u.source)row.push_back(bits(-net.balance(u)));
                }
                if(!cache)expected.push_back(row);
                else check(index<expected.size()&&expected[index]==row,"thermal iterate changed");
                ++index;
            });
            check(index==expected.size(),"thermal stopping round changed");
            return result;
        };
        auto cold=run(nullptr);
        auto hot=run(&trace);
        check(cold.converged==hot.converged&&cold.inlets==hot.inlets&&bits(cold.peak)==bits(hot.peak),
              "thermal component changed a capacity or inlet");
        check(work.logical==work.updates+work.frozen+work.replayed&&work.components==3&&
              trace.bytes<=trace.limit,"thermal work accounting");
        return work;
    };
    ThermalTrace trace;
    auto first=compare(trace,false,100.e6);
    auto next=compare(trace,true,0);
    check(first.frozen>0&&next.sweeps>first.sweeps&&next.replayed>0&&next.hits==1,
          "changed global convergence must continue beyond the shared prefix");
    auto changed=compare(trace,true,0,2.e6);
    check(!changed.replayed&&!changed.hits,"changed node load reused stale temperatures");
    ThermalTrace small;
    small.limit=16*4*sizeof(double);
    auto capped=compare(small,false,0);
    auto resumed=compare(small,true,100.e6);
    check(capped.limited&&resumed.replayed&&resumed.updates,"bounded thermal history lost a suffix");
    ThermalTrace empty;
    empty.limit=0;
    compare(empty,false,0);
    check(!compare(empty,true,0).replayed,"zero storage changed the solver");
}
void heatBalance(){
    using namespace physical::heating;
    physical::Hardware::Thermal pipe{1.e9,1000.,1.,1.e6,1};
    Network n{{},{},pipe};
    for(int i=0;i<8;++i){
        n.nodes.push_back({{i,0},i+1,i==0?3:-1});
        if(i){n.nodes[i-1].links.push_back(i);n.nodes[i].links.push_back(i-1);}
    }
    n.connect(false);
    n.nodes[7].load=30.e6;n.nodes[7].minimum=30;
    check(n.solve().converged&&std::abs(n.nodes[7].drop-21)<1.e-6,"pipe power-dependent drop");
    n.connect(false);
    n.nodes[7].load=100.e6;n.nodes[7].minimum=950;
    bool over=false;
    try{n.solve();}catch(const physical::Blocked&){over=true;}
    check(over,"static gradient alone admitted an overheated supply");
    n.nodes[7].edge=1;
    n.connect(true);
    n.nodes[3].load=30.e6;n.nodes[3].minimum=30;
    auto result=n.solve();
    check(result.converged&&result.inlets.size()==2&&result.residual<3.1&&
          std::abs(n.nodes[0].through+n.nodes[7].through-30.e6)<3.1,"multi-inlet heat balance");
    n.nodes.push_back({{4,1},9});n.nodes[8].links={4};n.nodes[4].links.push_back(8);
    n.connect(false);
    n.nodes[7].load=n.nodes[8].load=30.e6;
    check(n.solve().converged&&std::abs(n.nodes[4].drop-20)<1.e-6,"shared trunk missed a branch load");
}
void exercise(const J& hw){
    fcc::Compiler compiler({});
    fcc::Progress progress{[](auto){},[](bool,int){},{}};
    auto run=[&](const J& ir){
        auto plan=compiler.prepare(ir);
        auto result=compiler.compile(plan,plan.form.at("settings"),"static",progress);
        auto replay=compiler.verify(result.design,"static",progress);
        const auto& author=result.design.at("compiler");
        check(author==result.summary.at("compiler")&&author==result.report.at("compiler")&&
              replay.report.at("compiler")==author&&replay.code==result.code,"compiler identity or blueprint changed on replay");
        check(result.summary.at("sig")==replay.summary.at("sig")&&result.layout==replay.layout,"replay changed a physical commitment");
        check(result.summary.value("simulation",J{})==replay.summary.value("simulation",J{}),
              "event evaluation changed on independent replay");
        auto& signals=result.summary.at("signals");
        check(signals==replay.summary.at("signals"),"control assessment changed on replay");
        if(signals.at("links")==0)check(!signals.contains("feedback"),"simulated a passive installation");
        else{
            auto& feedback=signals.at("feedback");
            check(feedback.at("violations")==0&&feedback.at("max_ticks")<=240&&
                  feedback.at("actuators").get<int>()+feedback.at("static_only").get<int>()==
                  signals.at("audit").at("actuators").get<int>(),"unaccounted or unexpected control response");
        }
        return result;
    };
    J ir={{"schema","factorycc.production.v1"},{"hardware",hw},{"mods",hw.at("mods")},{"name","test"},{"planet","nauvis"},
          {"optimization",{{"workers",1},{"passes",32}}},{"nets",{{"feed",item(1.)},{"seed",item(0,.4)},{"salt",item()}}},
          {"modules",{
            op("split",4,1.,4.,{pin("feed",-1),pin("seed",.1,.1),pin("salt",.9,.9)}),
            op("convert",6,.3,20.,{pin("seed",-6),pin("seed",7),pin("salt",-5),pin("salt",2)})}}};
    {
        auto layered=ir;
        layered["modules"]=J::array({op("part",1,1.,1.,{pin("feed",-1),pin("part",1)})});
        layered["nets"]={{"feed",item(1.)},{"part",item(0,1.)}};
        layered["belt_stacks"]={{"feed",4},{"part",3}};
        auto fails=[&](const char* code){
            try{run(layered);}catch(const fcc::Issue& e){return e.code==code;}
            return false;
        };
        layered["hardware"]["belt_stack_limit"]=1;
        check(fails("BELT_STACK_LIMIT"),"unresearched belt stacking accepted");
        layered["hardware"]["belt_stack_limit"]=4;
        check(fails("BELT_STACK_INSERTER"),"ordinary arm credited with stacked output");
        auto& items=layered["hardware"]["items"];
        items["stack-inserter"]=items.at("bulk-inserter");
        items["stack-inserter"].update(J{{"belt_stack",4},{"full",true},{"hand",16},{"match_stack",true}});
        layered["allowed_devices"]={{"arms",{"fast-inserter","stack-inserter"}},{"belts",{"transport-belt"}}};
        auto built=run(layered);
        bool inlet=false,drop=false;
        for(auto& v:built.layout.at("ports"))if(v.at("role")=="input"){
            inlet=v.at("capacity")==60&&v.at("stack_height")==4&&v.at("rate")==15;
        }
        for(auto& e:built.layout.at("entities"))if(e.at("name")=="stack-inserter")
            drop|=e.at("override_stack_size")==3;
        check(inlet&&drop,"belt stack contract or physical deposit missing");
        auto far=layered;
        auto& stack=far["hardware"]["items"]["stack-inserter"];
        stack["pickup"]={0,-2};stack["drop"]={0,2.2};
        auto moved=run(far);
        bool placed=false;
        for(auto& e:moved.layout.at("entities"))if(e.at("name")=="stack-inserter")
            placed|=e.at("override_stack_size")==3;
        check(placed&&moved.design.at("placement").at("physical").contains("faces"),
              "stacked output did not get an eligible far belt");
        layered["belt_stacks"].erase("part");
        auto ordinary=run(layered);
        for(auto& v:ordinary.layout.at("ports"))if(v.at("role")=="output")
            check(v.at("capacity")==15&&!v.contains("stack_height"),"stacked inlet changed ordinary output density");
    }
    {
        auto high=ir;
        high["modules"]=J::array({op("part",1,1.,1.,{pin("feed",-1),pin("part",1)})});
        high["modules"][0]["quality"]="rare";
        high["nets"]={{"feed",item(1.)},{"part",item(0,1.)}};
        {
            auto fixed=high;
            for(auto& net:fixed.at("nets"))
                net["quality_options"]={{"normal",{{"level",0}}},{"rare",{{"level",2}}}};
            for(auto q:{"normal","rare"})
                fixed["modules"][0]["quality_modes"][q]["items"]={{"feed",q},{"part",q}};
            fixed["material_qualities"]={{"feed","rare"}};
            auto rare=run(fixed);
            check(rare.summary.at("material_qualities").at("part")=="rare"&&
                  rare.layout.at("entities").at(0).at("recipe_quality")=="rare","recipe grade did not reach its product");
            fixed["material_qualities"]["part"]="normal";
            bool conflict=false;
            try{run(fixed);}catch(const fcc::Issue& e){conflict=e.code=="QUALITY_CONFLICT";}
            check(conflict,"inconsistent grades accepted on one material path");
            fixed["modules"][0]["quality_modes"]["rare"]["items"]["part"]="normal";
            auto converted=run(fixed);
            check(!converted.summary.at("material_qualities").contains("part"),"converted level ignored its actual product grade");
        }
        auto built=run(high);
        check(built.layout.at("entities").at(0).at("quality")=="rare","machine quality lost on installation");
        high["modules"][0]["ports"][1]["qualities"]={{"normal",.95},{"uncommon",.045},{"rare",.005}};
        auto upgraded=run(high);
        check(upgraded.summary.at("targets").at("part")==1.&&upgraded.summary.at("quality_rates").at("part").at("rare")==.005,
              "quality distribution must preserve total delivery");
        auto split=high;
        split["sort_qualities"]=true;
        split["optimization"].update(J{{"islands",1},{"passes",3},{"rounds",0}});
        auto graded=run(split);
        J exits=J::object();
        for(auto& v:graded.summary.at("ports"))if(v.at("role")=="output"){
            check(v.at("row")>0&&v.at("column")>0,"missing grade outlet coordinates in report");
            exits[fcc::str(v.at("quality"))]=v.at("required_rate");
        }
        check(graded.summary.at("sorting").at("filters")==2&&exits==upgraded.summary.at("quality_rates").at("part"),
              "assembler output grades must reach distinct belts at their measured rates");
        test::rejectTransport(graded,[](auto& graph){
            using namespace fcc::logistics;
            for(auto& arc:graph.arcs){
                auto& c=arc.channel;
                if(c.resource<0||graph.resources[c.resource].function!=Function::Selector)continue;
                check(c.lane!=Lane::Unbound,"sorting lost the collection lane");
                c.lane=c.lane==Lane::A?Lane::B:Lane::A;
                return;
            }
        });
        auto invalidMix=high;
        invalidMix["modules"][0]["ports"][1]["qualities"]["normal"]=.5;
        bool rejected=false;
        try{compiler.prepare(invalidMix);}catch(const std::exception&){rejected=true;}
        check(rejected,"incomplete quality distribution");
        auto internal=high;
        internal["modules"].push_back(op("finish",1,1.,1.,{pin("part",-1),pin("done",1)}));
        internal["nets"]["part"]=item();
        internal["nets"]["done"]=item(0,1.);
        rejected=false;
        try{compiler.prepare(internal);}catch(const fcc::Issue& e){
            rejected=e.outcome==fcc::Outcome::Unsupported&&e.code=="QUALITY_ROUTING";
        }
        check(rejected,"upgraded products credited to a normal ingredient");
        high["modules"][0]["quality"]="";
        bool invalid=false;
        try{compiler.prepare(high);}catch(const std::exception&){invalid=true;}
        check(invalid,"empty machine quality accepted");
    }
    {
        auto disposal=ir;
        disposal["modules"]=J::array({op("consume",1,1.,1.,J::array({pin("feed",-1)}))});
        disposal["nets"]={{"feed",item(1.)}};
        auto& target=disposal["nets"]["feed"]["consumption_target"];
        target=1.;
        auto done=run(disposal);
        check(done.summary.at("targets").empty()&&done.summary.at("consumption").at("feed")==1.,
              "net disposal must be audited without manufacturing an output");
        target=2.;
        bool rejected=false;
        try{compiler.prepare(disposal);}catch(const std::exception&){rejected=true;}
        check(rejected,"unchecked consumption target");
    }
    {
        auto silo=ir;
        auto machine=op("rocket-part",1,.1,3.,{pin("blue",-1),pin("fuel",-1),pin("frame",-1)});
        machine.update(J{{"machine","rocket-silo"},{"machine_type","rocket-silo"},{"size",{9,9}},
            {"silo",{{"part","rocket-part"},{"recipe","rocket-part"},{"required",50},{"capacity",50},{"platforms",true}}},
            {"service",{{"key","custom-silo-part"},{"amount",1.}}}});
        silo["modules"]=J::array({machine});
        silo["objectives"]={{"custom-silo-part",.1}};
        silo["nets"]={{"blue",item(.1)},{"fuel",item(.1)},{"frame",item(.1)}};
        auto result=run(silo);
        check(result.layout.at("ports").size()==3&&result.summary.at("services").at("custom-silo-part").at("planned")==.1,
              "silo parts must remain in the machine");
        silo.erase("objectives");
        machine.erase("service");
        machine["silo"].update(J{{"platforms",false},{"payload","satellite"},{"launch_speed",.03}});
        machine["ports"].push_back(pin("satellite",-.02));
        auto pad=op("launch",1,.002,1.,J::array({pin("science",1000)}));
        pad.update(J{{"machine","cargo-landing-pad"},{"machine_type","cargo-landing-pad"},{"size",{8,8}},
                     {"electric",false},{"watts",0},{"landing",{{"type","cargo-landing-pad"},{"size",{8,8}},
                     {"name","cargo-landing-pad"},{"grid",2},{"payload","satellite"}}}});
        silo["modules"]={machine,pad};
        silo["nets"]["satellite"]=item(.002);
        silo["nets"]["science"]=item(0.,2.);
        auto launch=run(silo);
        check(launch.layout.at("entities").at(0).at("launch_to_orbit_automatically")==true&&
              !launch.layout.at("entities").at(1).contains("recipe"),"rocket delivery must land at the pad");
        auto placed=J::parse(fcc::decode(launch.code.substr(1))).at("blueprint").at("entities");
        for(auto axis:{"x","y"}){
            auto position=[&](const J& e){return e.at("position").at(axis).get<double>();};
            double origin=position(placed.at(1));
            check(std::fmod(origin,2.)==0,"landing pad not aligned to its build grid");
            auto& original=launch.layout.at("entities");
            for(size_t j=0;j<placed.size();++j)
                check(position(placed[j])-origin==position(original[j])-position(original[1]),"pad snap moved adjacent transport");
        }
        silo["modules"][1]["crafts"]=.003;
        silo["nets"]["science"]["demand"]=3.;
        bool rejected=false;
        try{compiler.prepare(silo);}catch(const std::exception&){rejected=true;}
        check(rejected,"cargo arrivals exceeding actual launches");
    }
    {
        auto split=ir;
        auto machine=op("recycle",1,.5,1.,{pin("feed",-1),pin("a",1),pin("b",1),pin("c",1)});
        machine.update(J{{"machine","recycler"},{"machine_type","furnace"},{"size",{2,4}},{"ejection",{0,-1}}});
        split["modules"]=J::array({machine});
        split["nets"]={{"feed",item(.5)},{"a",item(0,.5)},{"b",item(0,.5)},{"c",item(0,.5)}};
        auto result=run(split);
        int boxes=0,outputs=0;
        for(auto& e:result.layout.at("entities")){
            boxes+=e.at("name")=="wooden-chest";
            outputs+=e.value("use_filters",false);
        }
        check(!boxes&&outputs==3,"compact parallel pickup did not compete with the sorting bank");
        auto& rapid=split["modules"][0];
        rapid["crafts"]=1.;
        rapid["ports"]={pin("feed",-16),pin("a",40),pin("b",24),pin("c",20)};
        rapid["ports"][1]["qualities"]={{"normal",.95},{"uncommon",.05}};
        split["nets"]={{"feed",item(16.)},{"a",item(0,40.)},{"b",item(0,24.)},{"c",item(0,20.)}};
        auto parallel=run(split);
        int pickups=0;
        for(auto& e:parallel.layout.at("entities")){
            check(e.at("name")!="wooden-chest","oversubscribed discharge relay");
            if(!e.value("use_filters",false))continue;
            auto& f=e.at("filters").at(0);
            if(f.at("name")=="a"){
                check(!f.contains("quality"),"direct pickup rejects graded output");
                ++pickups;
            }
        }
        check(pickups>=2,"parallel discharge must divide high-rate products");
        rapid["ports"]={pin("feed",-2),pin("a",50),pin("b",25),pin("c",50),pin("d",50)};
        split["nets"]={{"feed",item(2.)},{"a",item(0,50.)},{"b",item(0,25.)},{"c",item(0,50.)},{"d",item(0,50.)}};
        auto staged=run(split);
        boxes=outputs=0;
        for(auto& e:staged.layout.at("entities")){
            boxes+=e.at("name")=="wooden-chest";
            outputs+=e.value("use_filters",false);
        }
        check(boxes==7&&outputs>=3*boxes&&staged.layout.at("startup").empty(),
              "parallel output chests must filter both sides without any initial stock");
        rapid["crafts"]=.8;
        rapid["ports"]={pin("feed",-1),pin("feed",.25,.25)};
        split["nets"]={{"feed",item(.6)}};
        auto& feed=split["nets"]["feed"];
        feed["stack_size"]=1;
        feed["consumption_target"]=.6;
        auto partial=run(split);
        check(std::abs(partial.summary.at("consumption").at("feed").get<double>()-.6)<1.e-8&&
              partial.layout.at("retention").size()==1,"single-item return must retain its makeup path");
        feed["stack_size"]=50;
        feed["spoil"]={{"ticks",3600},{"result","ore"},{"result_stack",50},{"trigger",false}};
        split["freshness"]={{"feed",.75}};
        auto recycling=run(split);
        auto& age=recycling.summary.at("freshness").at("feed");
        double arrival=age.at("arrival"),inlet=age.at("start");
        double returned=age.at("production").at(0).at("freshness");
        check(arrival<inlet&&std::abs(returned-(arrival-1./60))<1.e-8&&
              std::abs(inlet-(.75*.75+.25*returned))<1.e-8,"freshness must include the gross returned share");
        rapid["ports"][1]["freshness"]={{"reset_freshness_on_craft",true}};
        auto reset=run(split);
        auto& renewed=reset.summary.at("freshness").at("feed");
        check(renewed.at("production").at(0).at("freshness")==1.&&
              std::abs(renewed.at("start").get<double>()-.8125)<1.e-8,"fresh reset lost its return rate");
        rapid["ports"][1].erase("freshness");
        rapid["crafts"]=16.;
        rapid["speed"]=16.;
        feed["supply"]=12.;
        feed["consumption_target"]=12.;
        auto crowded=run(split);
        check(crowded.layout.at("cleanup").size()>=5&&crowded.summary.at("consumption").at("feed")==12.,
              "high-throughput return lost a cleanup site or counted the same deposit twice");
    }
    {
        auto heavy=ir;
        auto press=op("press",1,.09375,8.,{pin("a",-500),pin("b",-500),pin("c",-500),pin("d",-500),pin("finished",1)});
        press["speed"]=.75;
        heavy["modules"]=J::array({press});
        heavy["nets"]={{"a",item(46.875)},{"b",item(46.875)},{"c",item(46.875)},{"d",item(46.875)},
                       {"finished",item(0,.09375)}};
        auto result=run(heavy);
        check(result.design.at("placement").at("physical").at("transfers").at(0)==J::array({0,"staged"}),
              "selected intermediate transfer was not recorded for replay");
        int boxes=0;
        for(auto& e:result.layout.at("entities"))boxes+=e.at("name")=="wooden-chest";
        check(boxes==8&&result.layout.at("startup").empty()&&result.layout.at("ports").size()==17,
              "high-rate inputs need independent feeders and empty staging boxes");
        test::rejectTransport(result,[](auto& graph){
            int first=-1;
            for(auto& n:graph.nodes)if(n.inventory>=0){
                if(first<0)first=n.inventory;
                else if(first!=n.inventory){n.inventory=first;return;}
            }
        });
    }
    {
        auto early=ir;
        auto& devices=early["hardware"]["items"];
        devices["transport-belt"]["open_inlet"]=true;
        devices["underground-belt"]["locked"]=true;
        early["allowed_devices"]={{"belts",{"transport-belt"}},{"arms",{"inserter"}},{"poles",{"small-electric-pole"}}};
        early["modules"]=J::array({op("two-feeds",1,.1,5.,{pin("left",-1),pin("right",-1),pin("result",1)})});
        early["nets"]={{"left",item(.1)},{"right",item(.1)},{"result",item(0,.1)}};
        auto result=run(early);
        for(auto& e:result.layout.at("entities"))
            check(e.at("name")!="underground-belt"&&e.at("name")!="constant-combinator"&&
                  e.at("name")!="long-handed-inserter","locked or excluded early equipment");
    }
    auto linked=ir;
    auto& drops=linked["modules"][0]["ports"];
    drops[1]["draws"]=J::array({fcc::probability::Draw{1,1,0,0,1,0,.1}.encode()});
    drops[2]["draws"]=J::array({fcc::probability::Draw{1,1,0,0,1,.1,1}.encode()});
    auto result=run(linked);
    {
        auto imported=result.design;
        imported["compiler"]["build"]="other-build";
        auto review=compiler.verify(imported,"static",progress);
        check(review.design==imported&&review.code==result.code&&review.summary.at("compiler")==imported.at("compiler")&&
              review.report.at("compiler")==result.report.at("compiler"),"replay confused the author with the verifier");
    }
    auto& risk=result.summary.at("variability");
    auto& simulation=result.summary.at("simulation");
    auto& selection=result.summary.at("runtime_selection");
    check(selection.at("feedback").at("materials")==J::array({"seed"})&&
          selection.at("feedback").at("shortage")>0&&selection.at("reroute")=="screened"&&
          result.profile.at("attempts")<=128,"simulation did not drive a checked layout inside the budget");
    check(simulation.at("trials")==8&&simulation.at("steady")>0&&simulation.at("first_batch_seconds")>0&&
          !simulation.at("requires_charge").get<bool>()&&result.summary.at("runtime_selection").at("compared").size()<=3,
          "automatic accumulation or final candidate screening failed");
    auto& salt=risk.at("materials").at("salt");
    check(fcc::nearly(salt.at("deviation"),18.)&&salt.at("buffer")>=217&&salt.at("box_capacity")>salt.at("buffer")&&
          fcc::nearly(risk.at("covariance").at(0).at("normal"),-.09)&&salt.at("balanced_risk")==true,
          "shared draws, installed buffer or inventory variation lost");
    auto revised=compiler.prepare(linked);
    auto config=revised.form.at("settings");config["reliability"]=.5;config["risk_horizon"]=100;
    auto applied=fcc::apply(revised.source,config);
    check(applied.at("accumulation").at("salt").at("rolls")<217&&applied.at("nets")==revised.source.at("nets"),
          "changing reliability changed the asked rates or failed to resize the buffer");
    drops[1]["draws"][0]["to"]=.2;
    bool inconsistent=false;
    try{compiler.prepare(linked);}catch(const std::exception&){inconsistent=true;}
    check(inconsistent,"accepted inconsistent single-roll distribution");
    auto& startup=result.summary.at("startup");
    check(startup.empty(),"automatic accumulation must start without a box of seed");
    auto& rules=result.summary.at("retention");
    for(auto& r:rules)if(r.at("material")=="seed"){
        check(r.at("minimum")==6&&r.at("open_above")>=6&&r.at("growth").at("period")>=2&&
              r.at("growth").at("machines").size()==6,"completion-funded growth outlet");
        check(r.at("first_machine")>0&&r.at("stages").size()==5,"pickup order");
        check(r.at("growth").at("early_above")>=r.at("open_above")&&
              r.at("open_above").get<int>()+1>=r.at("minimum").get<int>()+r.at("withdrawal_bound").get<int>(),
              "completion credit bypassed the simultaneous withdrawal reserve");
    }else check(r.at("accumulation").at("required")==217&&r.at("stop_at")>=217,"insufficient storage");
    auto passive=ir;
    passive["signals"]="none";
    passive["nets"]={{"feed",item(1.)},{"seed",item()},{"product",item(0,1.)}};
    passive["modules"]=J::array({op("closed",1,1.,1.,{pin("feed",-1),pin("seed",-1),pin("seed",1),pin("product",1)})});
    auto closed=run(passive);
    check(!closed.summary.contains("simulation")&&!closed.summary.contains("variability")&&closed.summary.at("signals").at("links")==0&&closed.summary.at("startup").size()==1,
          "a locally returned catalyst should only require its initial seed");
    {
        auto electric=ir;
        J water={{"kind","fluid"},{"supply",100./3},{"demand",0},{"temperature",15}};
        J steam={{"kind","fluid"},{"supply",0},{"demand",0},{"temperature",165}};
        electric["nets"]={{"water",water},{"steam",steam},{"coal",item(2.5)}};
        electric["objectives"]={{"custom-electric-power",1.e7}};
        auto boiler=op("boil",6,100./3,1.,{pin("water",-1),pin("steam",10)});
        auto generator=op("power",12,1000./3,1.,J::array({pin("steam",-1)}));
        auto pipe=[](int index,double x,double y,const char* name,const char* role){
            return J{{"index",index},{"direction",0},{"filter",name},{"role",role},{"flow_direction",role},{"x",x},{"y",y},{"categories",{"default"}}};
        };
        {
            auto wide=ir;
            auto unit=op("mixed-flows",1,1.,1.,{pin("a",-1),pin("b",-1),pin("c",1),
                pin("feed",-1),pin("rinse",-1),pin("oil",1),pin("vapor",1)});
            unit["size"]={13,13};
            unit["fluid_ports"]={pipe(1,6.5,-.5,"feed","input"),pipe(2,6.5,13.5,"rinse","input"),
                                 pipe(3,-.5,6.5,"oil","output"),pipe(4,13.5,6.5,"vapor","output")};
            wide["modules"]=J::array({unit});
            wide["nets"]={{"a",item(1.)},{"b",item(1.)},{"c",item(0,1.)},
                          {"feed",water},{"rinse",water},{"oil",steam},{"vapor",steam}};
            for(auto k:{"feed","rinse"})wide["nets"][k]["supply"]=1.;
            for(auto k:{"oil","vapor"})wide["nets"][k]["demand"]=1.;
            check(run(wide).layout.at("ports").size()==7,"a fluid socket must not reserve a whole machine face");
            for(auto k:{"d","e","f","g","h","i"}){
                wide["modules"][0]["ports"].push_back(pin(k,-1));
                wide["nets"][k]=item(1.);
            }
            check(run(wide).layout.at("ports").size()==13,"adjacent single stops blocked one another");
        }
        {
            auto fast=ir;
            auto process=op("expand",1,1.,1.,{pin("liquid",-2000),pin("vapor",4000)});
            process["fluid_ports"]={pipe(1,1.5,-.5,"liquid","input"),pipe(2,1.5,3.5,"vapor","output")};
            fast["modules"]=J::array({process});
            fast["nets"]={{"liquid",water},{"vapor",steam}};
            fast["nets"]["liquid"]["supply"]=2000;
            fast["nets"]["vapor"]["demand"]=4000;
            auto fastResult=run(fast);
            check(fastResult.layout.at("ports").size()==6,"parallel external fluid mouths");
            for(auto& port:fastResult.layout.at("ports"))
                check(port.at("required_rate")==1000&&port.at("rate")==1200,"header must respect each inlet rating");
            auto onsite=op("supply",1,1.,1.,{pin("feed",-1),pin("liquid",200)});
            onsite["fluid_ports"]=J::array({pipe(1,1.5,-.5,"liquid","output")});
            fast["modules"].push_back(onsite);
            fast["nets"]["feed"]=item(1);
            fast["nets"]["liquid"]["supply"]=1800;
            auto shared=run(fast);
            int incoming=0;
            for(auto& port:shared.layout.at("ports"))if(port.at("role")=="input"&&port.at("required_rate")==900)++incoming;
            check(incoming==2,"shared fluid header lost its local production or parallel inlets");
        }
        {
            auto split=ir;
            auto a=op("cool",1,1.,1.,{pin("steam|165",-1),pin("water",1)});
            auto b=op("hot",1,1.,1.,{pin("steam|500",-1),pin("ash",1)});
            a["fluid_ports"]=b["fluid_ports"]=J::array({pipe(1,1.5,-.5,"steam","input")});
            auto low=steam;
            low["supply"]=1.;low["prototype"]="steam";
            auto high=low;high["temperature"]=500;
            split["modules"]={a,b};
            split["nets"]={{"steam|165",low},{"steam|500",high},{"water",item(0,1)},{"ash",item(0,1)}};
            auto splitResult=run(split);
            int inlets=0;
            for(auto& port:splitResult.layout.at("ports"))if(port.at("role")=="input"){
                auto& n=split.at("nets").at(fcc::str(port.at("net")));
                check(port.at("item")=="steam"&&port.at("temperature")==n.at("temperature"),"lost inlet temperature");
                ++inlets;
            }
            check(inlets==2&&splitResult.summary.at("fluid_networks").size()==2,"merged independent steam networks");
        }
        {
            auto share=ir;
            auto source=op("melt",1,.5,1.,{pin("ore",-2),pin("liquid",4)});
            auto left=op("thin",1,.25,1.,{pin("liquid",-2),pin("sheet",1)});
            auto right=op("thick",1,.5,1.,{pin("liquid",-3),pin("plate",1)});
            source["fluid_ports"]=J::array({pipe(1,1.5,-.5,"liquid","output")});
            left["fluid_ports"]=right["fluid_ports"]=J::array({pipe(1,1.5,3.5,"liquid","input")});
            share["modules"]={source,left,right};
            share["nets"]={{"ore",item(1)},{"sheet",item(0,.25)},{"plate",item(0,.5)},{"liquid",steam}};
            auto controlled=run(share);
            const auto& entities=controlled.layout.at("entities");
            check(!entities.at(0).contains("control_behavior")&&entities.at(1).contains("control_behavior")&&
                  entities.at(2).contains("control_behavior")&&controlled.layout.at("quota_wires").size()==10,
                  "unregulated competing fluid deliveries");
        }
        boiler.update(J{{"machine","boiler"},{"machine_type","boiler"},{"size",{3,2}},{"speed",6.},{"watts",1800000},
            {"electric",false},{"fuel",{{"net","coal"},{"amount",.075}}},
            {"fluid_ports",{pipe(1,-.5,1.5,"water","input"),pipe(1,3.5,1.5,"water","input"),pipe(2,1.5,-.5,"steam","output")}}});
        {
            auto burning=ir,unit=boiler;
            unit["count"]=1;
            unit["crafts"]=6.;
            unit["fuel"]["burnt_result"]="residue";
            auto ash=pin("residue",.075);
            ash["exempt"]=.075;
            unit["ports"].push_back(ash);
            burning["modules"]=J::array({unit});
            burning["nets"]={{"water",water},{"steam",steam},{"coal",item(.45)},{"residue",item(0,.45)}};
            burning["nets"]["water"]["supply"]=6.;
            burning["nets"]["steam"]["demand"]=60.;
            auto layout=run(burning).layout;
            check(std::ranges::any_of(layout.at("entities"),[](const J& e){
                return e.value("use_filters",false)&&e.at("filters").at(0).at("name")=="residue"&&
                       e.value("filter_mode","whitelist")=="whitelist";
            }),"the residue arm could steal unburnt fuel");
        }
        {
            auto hot=ir;
            auto unit=boiler;
            unit.erase("fuel");
            unit.update(J{{"machine","heat-exchanger"},{"count",1},{"crafts",1.},{"speed",1.},{"watts",1.e7},
                           {"heat",{{"direction",8},{"x",1},{"y",1},{"minimum",500},{"maximum",1000},{"transfer",2.e9},{"specific_heat",1.e6},{"gradient",1.}}}});
            hot["modules"]=J::array({unit});
            hot["nets"]={{"water",water},{"steam",steam}};
            hot["nets"]["water"]["supply"]=1.;
            hot["nets"]["steam"].update(J{{"temperature",500},{"demand",10.}});
            hot["heat"]={{"process",1.e7},{"heating",0}};
            hot["hardware"]["heat"]={{"loads",{{"assembling-machine-2",100000},{"transport-belt",10000},{"inserter",30000}}}};
            auto& equipment=hot["hardware"]["items"];
            equipment["remote-heat-pipe"]=equipment.at("heat-pipe");
            equipment["remote-heat-pipe"].update(J{{"capacity",2.e9},{"worlds",{{"nauvis",true}}}});
            auto source=run(hot).summary.at("heat");
            check(source.at("process_watts")==1.e7&&source.at("inlets").size()==1&&
                  source.at("inlets").at(0).at("minimum_temperature")>500,"heat exchanger needs connected high-temperature heat");
            hot["heat"]["process"]=1.e6;
            bool invalid=false;
            try{compiler.prepare(hot);}catch(const std::exception&){invalid=true;}
            check(invalid,"insufficient heat for planned boiler rate");
            hot["planet"]="aquilo";
            hot["hardware"]["worlds"]["aquilo"]={{"heating",true},{"freezing",30}};
            hot["heat"]={{"process",0},{"heating",1.e5}};
            hot["nets"]={{"feed",item(1.)},{"part",item(0,1.)}};
            hot["modules"]=J::array({op("gear",1,1.,1.,{pin("feed",-1),pin("part",1)})});
            auto cold=run(hot);
            auto& heat=cold.summary.at("heat");
            int pipes=0;
            for(auto& e:cold.layout.at("entities"))pipes+=e.at("name")=="heat-pipe";
            check(pipes>0&&heat.at("pipes")==pipes&&heat.at("heating_watts")>heat.at("planned_heating_watts"),
                  "installed logistics must contribute to Aquilo heating");
            hot["heat"]["heating"]=0;
            check(run(hot).summary.at("heat").at("heating_watts")>0,"absent FP estimate erased the installed load");
            auto storm=hot;
            storm.erase("heat");
            storm["planet"]="storm";
            storm["hardware"]["worlds"]["storm"]={{"lightning",true}};
            auto& devices=storm["hardware"]["items"];
            devices["collector"]={{"kind","lightning-attractor"},{"size",{2,2}},{"radius",1.},
                {"qualities",{{"enhanced",{{"radius",25.},{"quality_level",1}}}}}};
            devices["remote-rod"]={{"kind","lightning-attractor"},{"size",{1,1}},{"radius",100.},{"locked",true}};
            auto protectedSite=run(storm);
            int collectors=0;
            for(auto& e:protectedSite.layout.at("entities"))if(e.at("name")=="collector"){
                ++collectors;
                check(e.at("quality")=="enhanced","unqualified lightning coverage");
            }
            check(collectors==1,"powered 2x2 collector was not selected");
            hot.erase("heat");
            invalid=false;
            try{compiler.prepare(hot);}catch(const std::exception&){invalid=true;}
            check(invalid,"missing onsite heat");
        }
        generator.update(J{{"machine","steam-engine"},{"machine_type","generator"},{"recipe","impostor-electricity"},
            {"size",{3,5}},{"speed",30.},{"watts",0},{"service",{{"key","custom-electric-power"},{"amount",30000.}}},
            {"fluid_ports",{pipe(1,1.5,5.5,"steam","input"),pipe(1,1.5,-.5,"steam","input")}}});
        electric["modules"]={boiler,generator};
        auto power=run(electric);
        auto& watts=power.summary.at("services").at("custom-electric-power");
        check(watts.at("planned")==10000000&&watts.at("installed")==10800000&&power.layout.at("ports").size()==2&&
              power.summary.at("targets").empty(),"power should be delivered directly from connected generators");
        {
            auto self=electric;
            auto load=op("smelt",1,.5,1.,{pin("ore",-1),pin("plate",1)});
            load["fp_watts"]=75000.;load["idle_watts"]=5000.;
            load["emissions"]={{"custom-pollution",2}};
            self["modules"].push_back(load);
            self["nets"]["ore"]=item(.5);
            self["nets"]["plate"]=item(0,.5);
            self["objectives"]["custom-electric-power"]=9925000.;
            auto selfResult=run(self);
            auto& grid=selfResult.summary.at("services").at("custom-electric-power");
            check(grid.at("internal")==75000&&grid.at("planned")==9925000&&
                  std::abs(grid.at("gross").get<double>()-1e7)<.001&&grid.at("minimum_shortfall")>=2500&&
                  selfResult.summary.at("emissions_per_minute").at("custom-pollution")==2,
                  "net generation, idle drain or emissions omitted");
        }
        // A rotated 3x5 engine can meet the bottom of a 13x36 floor.
        // Exercise pressure projection and neighbourhood moves at the original budget.
        for(int workers:{1,2}){
            electric["optimization"]={{"workers",workers},{"islands",4},{"rounds",1},{"samples",2},{"passes",16},{"seed",0}};
            auto rotated=run(electric);
            check(rotated.layout.at("machines").size()==18&&rotated.profile.at("attempts")<=128,
                  "rectangular machine search changed the fleet or exceeded its trial budget");
        }
        auto connected=electric;
        for(auto& m:connected["modules"])for(auto& f:m["fluid_ports"]){
            f["flow_direction"]=f.at("role")=="output"?"output":"input-output";
            if(f.at("flow_direction")=="input-output"){
                double x=m.at("size")[0].get<double>()/2,y=m.at("size")[1].get<double>()/2;
                f["pipeline"]={{"limit",100},{"bounds",{-x,-y,x,y}}};
            }
        }
        auto compact=run(connected);
        // Compare the serialized order, not just a same-compiler round trip.
        auto checkVolumeOrder=[](const fcc::Result& result){
            fcc::production::Graph graph(result.design.at("production"));
            auto t=fcc::logistics::Decision::read(graph,result.design.at("placement").at("transport"),true);
            std::set<int> seen;
            int last=-1;
            for(auto& arc:t.arcs){
                if(arc.channel.medium!=fcc::logistics::Medium::Pipe||
                   t.nodes.at(arc.from).port>=0||t.nodes.at(arc.to).port>=0)continue;
                for(int id:{arc.to,arc.from})if(seen.insert(id).second){
                    check(id>last,"fluid volume IDs must follow receiver-first discovery");
                    last=id;
                }
            }
            check(seen.size()>=2,"missing directed fluid connection");
        };
        checkVolumeOrder(compact);
        int steamNets=0,waterNets=0;
        for(auto& n:compact.summary.at("fluid_networks")){
            if(n.at("key")=="steam"){
                ++steamNets;
                check(n.at("machines").size()==3&&n.at("direct")==2&&
                      std::abs(n.at("supply").get<double>()-1000./18)<1e-6,
                      "steam series has the wrong transfer or machine count");
            }else if(n.at("key")=="water")++waterNets;
        }
        check(steamNets==6&&waterNets==1&&compact.summary.at("body_area")<power.summary.at("body_area"),
              "independent steam columns should not require a common header");
        auto edges=connected;
        edges.erase("optimization");
        edges["input_rules"]={{"coal",{{"edge","left"}}}};
        auto sideFeed=run(edges);
        edges["input_rules"]["water"]={{"edge","left"}};
        auto fixedFeed=run(edges);
        for(auto& port:fixedFeed.layout.at("ports"))
            check(port.at("edge")=="left","ignored a fixed inlet when sharing fluid headers");
        check(sideFeed.summary.at("body_area")<=315&&fixedFeed.summary.at("body_area")<=350&&
              sideFeed.summary.at("services")==fixedFeed.summary.at("services")&&
              fixedFeed.summary.at("fluid_networks").size()==7,"fluid header inlet or power placement regressed");
        for(auto& f:connected["modules"][1]["fluid_ports"])f["flow_direction"]="input";
        auto valves=run(connected);
        checkVolumeOrder(valves);
        for(auto& n:valves.summary.at("fluid_networks"))if(n.at("key")=="steam")
            check(n.at("direct")==0,"used an input-only box as a through connection");
        for(auto& f:connected["modules"][1]["fluid_ports"])f["minimum_temperature"]=166.;
        bool cold=false;
        try{run(connected);}catch(const std::exception&){cold=true;}
        check(cold,"cold steam reached an incompatible socket");
        electric["objectives"]["custom-electric-power"]=11000000;
        bool unmet=false;
        try{compiler.prepare(electric);}catch(const std::invalid_argument&){unmet=true;}
        check(unmet,"accepted an unmet power target");
    }
    {
        auto study=ir;
        study["nets"]={{"automation-science-pack",item(.7)}};
        study["objectives"]={{"custom-research-300",.77}};
        auto lab=op("study",1,.7,5.,J::array({pin("automation-science-pack",-1)}));
        lab.update(J{{"machine","lab"},{"machine_type","lab"},{"recipe","impostor-research-automation-science-pack-300"},
                    {"speed",3.5},{"bonus",.1},{"watts",60000},{"inventory",3},
                    {"service",{{"key","custom-research-300"},{"amount",1.1}}}});
        study["modules"]=J::array({lab});
        auto research=run(study);
        auto& points=research.summary.at("services").at("custom-research-300");
        check(fcc::nearly(points.at("planned"),.77)&&fcc::nearly(points.at("installed"),.77)&&
              research.layout.at("ports").size()==1&&research.summary.at("targets").empty(),
              "research productivity must be applied once, without a physical research output");
        auto farm=study;
        auto& pack=farm["nets"]["automation-science-pack"];
        pack["spoil"]={{"ticks",216000},{"result","spoilage"},{"result_stack",200},{"trigger",false}};
        farm["signals"]="none";
        auto assumed=run(farm);
        auto& evidence=assumed.summary.at("freshness").at("automation-science-pack");
        check(evidence.at("conditional")==true&&evidence.at("research").at("curve").size()==5&&
              evidence.at("research").at("minimum_entry")>0&&assumed.summary.at("cleanup").size()==2,
              "missing freshness curve, machine drain or terminal drain");
        farm["freshness"]={{"automation-science-pack",.5}};
        auto half=run(farm);
        auto& info=half.summary.at("freshness").at("automation-science-pack");
        double input=half.summary.at("inputs").at("automation-science-pack");
        check(input>1.4&&fcc::nearly(input*info.at("arrival").get<double>(),.7)&&
              half.summary.at("services")==research.summary.at("services")&&half.summary.at("signals").at("links")==0&&
              half.design.at("production").at("nets").at("automation-science-pack").at("supply")==.7,
              "research correction changed the plan or ignored time in transit");
        auto tight=farm;
        tight["nets"]["automation-science-pack"]["spoil"]["ticks"]=6000;
        tight["input_limits"]={{"automation-science-pack",1.46}};
        auto rushed=run(tight);
        auto& timed=rushed.summary.at("freshness").at("automation-science-pack");
        check(rushed.design.at("placement").at("physical").contains("expedited")&&
              timed.at("research").at("required_rate")<=1.46&&
              rushed.summary.at("services")==research.summary.at("services"),
              "research must accelerate a short-lived input within the supply limit");
        auto rare=farm;
        auto& food=rare["nets"]["automation-science-pack"];
        food["quality_options"]={{"normal",{{"level",0},{"ticks",216000},{"capacity",1}}},
                                 {"rare",{{"level",2},{"ticks",345600},{"capacity",3},{"result_quality","rare"}}}};
        rare["material_qualities"]={{"automation-science-pack","rare"}};
        rare["input_limits"]={{"automation-science-pack",.5}};
        auto higher=run(rare);
        auto& rareLife=higher.summary.at("freshness").at("automation-science-pack");
        double draw=higher.summary.at("inputs").at("automation-science-pack");
        check(higher.summary.at("services")==research.summary.at("services")&&rareLife.at("lifetime_seconds")==5760&&
              fcc::nearly(3*draw*rareLife.at("arrival").get<double>(),.7)&&higher.layout.at("ports").at(0).at("quality")=="rare",
              "pack quality applied twice, shelf life lost or research target changed");
        farm["input_limits"]={{"automation-science-pack",1.4}};
        bool shortage=false;
        try{run(farm);}catch(const fcc::Issue& e){shortage=e.code=="FRESH_SCIENCE_CAPACITY";}
        check(shortage,"accepted insufficient fresh equivalents");
        farm.erase("input_limits");
        auto fast=farm;
        fast["nets"]["automation-science-pack"]["supply"]=10.;
        fast["objectives"]["custom-research-300"]=11.;
        fast["modules"][0].update(J{{"speed",25.},{"count",2},{"crafts",10.}});
        auto ten=run(fast);
        auto& estimate=ten.summary.at("freshness").at("automation-science-pack");
        double delivered=ten.summary.at("inputs").at("automation-science-pack");
        check(delivered>20&&delivered<21&&fcc::nearly(delivered*estimate.at("arrival").get<double>(),10.),
              "10 fresh equivalents at 50 percent need two belts or sufficient belt grade");
        pack["spoil"]["trigger"]=true;
        bool hatches=false;
        try{compiler.prepare(farm);}catch(const fcc::Issue& e){hatches=e.code=="SPOIL_TRIGGER";}
        check(hatches,"egg hatching treated as a trash stream");
        auto incubator=ir;
        incubator["nets"]={{"egg",item(.5)},{"food",item(0,.5)}};
        incubator["nets"]["egg"]["spoil"]={{"ticks",54000},{"trigger",true},
            {"hatch",{{"entity","hostile-unit"},{"items_per_trigger",25}}}};
        incubator["modules"]=J::array({op("cook",1,.5,2.,{pin("egg",-1),pin("food",1)})});
        auto guarded=run(incubator);
        auto& warning=guarded.summary.at("freshness").at("egg").at("hatch");
        check(!guarded.summary.contains("cleanup")&&warning.at("items_per_trigger")==25&&
              warning.at("minimum_start")>0&&warning.at("entity")=="hostile-unit",
              "lost the hatch hazard or created a fictitious waste outlet");
        auto& stress=guarded.summary.at("simulation").at("restart");
        check(stress.at("expired")>0&&stress.at("hatch_risk")==true&&stress.at("restarted")==false,
              "post-hatch recovery incorrectly certified");
        using namespace fcc::freshness;
        check(fcc::probability::peakBatch(pin("pack",1.5),.5)==2&&
              fcc::probability::peakBatch(J{{"net","pack"},{"amount",2.5},{"exempt",1.}},.5)==3,
              "control threshold did not account for a complete productivity pulse");
        check(fcc::nearly(Exposure{3600,0,0}.required(10,.5),20)&&
              fcc::nearly(Exposure{3600,60,0}.required(10,.5),600./29)&&
              Exposure{3600,10,1000}.required(10,.5)>Exposure{3600,50,0}.required(10,.5)&&
              product(.01,4,300,0,false,true)<=0&&product(.4,4,300,0,false,true)==1.,
              "freshness, batch inventory or reset semantics changed");
        study["modules"][0]["cycle"]=4.;
        bool wrong=false;
        try{compiler.prepare(study);}catch(const std::invalid_argument&){wrong=true;}
        check(wrong,"accepted a mismatched research duration");
    }
    auto small=ir;
    {
        auto food=ir;
        food["delivery"]="chest";
        food["nets"]={{"fruit",item(5)},{"nutrients",item(0,59.75)}};
        food["nets"]["nutrients"]["spoil"]={{"ticks",18000},{"result","spoilage"},{"result_stack",200},{"trigger",false}};
        auto line=op("mix",1,1.,1.,{pin("fruit",-5),pin("nutrients",60)});
        line["electric"]=false;
        line["fuel"]={{"net","nutrients"},{"amount",.25}};
        food["modules"]=J::array({line});
        auto local=run(food);
        check(local.summary.at("simulation").at("steady")==1,"outlet spent the first fuel before the ingredients arrived");
        auto pulsed=food;
        pulsed["delivery"]="belt";
        pulsed["modules"][0].update(J{{"bonus",.5},{"crafts",1./59.75}});
        pulsed["nets"]["fruit"]["supply"]=5./59.75;
        pulsed["nets"]["nutrients"]["demand"]=1.;
        auto lowLoad=run(pulsed);
        auto& observation=lowLoad.summary.at("simulation");
        auto& nutrients=observation.at("materials").at("nutrients");
        check(observation.at("steady")==1&&observation.at("ramp_seconds")<2*59.75&&
              nutrients.at("delivered_per_second")>=.95&&nutrients.at("delivered_per_second")<=1.,
              "low-load self-fuel line missed its first batch or its planned delivery window");
        check(local.layout.at("startup").at(0).at("count")==1&&local.layout.at("stock").size()>=3,
              "self-fuel must be primed and served separately from bulk delivery");
        auto& guard=local.layout.at("retention").at(0);
        check(guard.at("outlets").size()==local.layout.at("stock").size()&&
              local.layout.at("reserve_wires").size()==guard.at("outlets").size()+3&&
              local.layout.at("entities").at(0).at("control_behavior").at("read_fuel")==true,
              "unmetered self-fuel output or refill");
        int controls=0;
        for(auto& wire:local.layout.at("reserve_wires"))if(wire[0]==1){
            auto& arm=local.layout.at("entities").at(wire[2].get<int>()-1);
            auto& limit=arm.at("control_behavior").at("circuit_condition");
            if(wire[1]==2){
                check(limit.at("constant")==1&&limit.at("comparator")=="≤","fuel pickup waits until starved");
                controls|=1;
            }else{
                check(limit.at("constant")==guard.at("minimum")&&limit.at("comparator")=="≤","fuel slot omitted from reserve");
                controls|=2;
            }
        }
        check(controls==3,"burner and shared fuel signals must be independent");
    }
    {
        auto food=ir;
        food["nets"]={{"spoilage",item(3.75)},{"nutrients",item(0,.375)}};
        food["nets"]["nutrients"]["spoil"]={{"ticks",18000},{"result","spoilage"},{"result_stack",200},{"trigger",false}};
        auto line=op("mix",1,.375,2.,{pin("spoilage",-10),pin("nutrients",1)});
        line["speed"]=.75;
        line["ports"][1]["freshness"]={{"percent_spoiled",.5}};
        food["modules"]=J::array({line});
        auto r=run(food);
        auto& life=r.summary.at("freshness").at("nutrients");
        auto probe=r.summary.at("simulation").at("restart");
        check(probe.at("expired")>0&&probe.at("restarted")==true&&r.summary.at("simulation").at("spoiled")==0,
              "planned outage was lost, or counted as a steady spoilage loss");
        check(fcc::nearly(life.at("production").at(0).at("remaining_seconds"),150.-2./.75)&&
              life.at("remaining_seconds")<148&&r.summary.at("cleanup").size()==2,"output-only spoilage lost its clock");
        auto aging=ir;
        aging["nets"]={{"culture",item(1.)},{"ore",item(0,1.)}};
        aging["nets"]["culture"]["spoil"]={{"ticks",3600},{"result","ore"},{"result_stack",50},{"trigger",false}};
        auto box=op("age",1,1.,.6,{pin("culture",-1),pin("ore",1)});
        box.update(J{{"machine","steel-chest"},{"machine_type","container"},{"electric",false},{"watts",0},
                    {"size",{1,1}},{"recipe","impostor-spoiling-culture"},{"speed",48}});
        aging["modules"]=J::array({box});
        auto aged=run(aging);
        check(aged.summary.at("targets").at("ore")==1&&!aged.summary.contains("cleanup"),
              "deliberately matured product diverted to waste");
        aging["nets"]["culture"]["supply"]=20.;
        aging["nets"]["ore"]["demand"]=20.;
        aging["modules"][0]["crafts"]=20.;
        auto fast=run(aging);
        check(fast.layout.at("machines").size()==1&&!fast.summary.contains("cleanup")&&
              fast.summary.at("targets").at("ore")==20,"multi-face maturation lost the conversion target");
        aging["nets"]["culture"]["supply"]=40.;
        aging["nets"]["ore"]["demand"]=40.;
        aging["modules"][0]["crafts"]=40.;
        auto full=run(aging);
        int mixed=0;
        for(auto& e:full.layout.at("entities"))if(e.contains("filters")&&e.at("filters").size()==2)++mixed;
        check(full.layout.at("machines").size()==1&&mixed==6&&!full.summary.contains("cleanup")&&
              full.summary.at("targets").at("ore")==40,"matured items must also pass the inlet relay filters");
    }
    {
        auto heavy=ir;
        heavy["nets"]={{"plates",item(31.25)},{"frames",item(31.25)},{"chips",item(31.25)},
                       {"blocks",item(31.25)},{"building",item(0,.0625)}};
        heavy["modules"]=J::array({op("build",1,.0625,16.,{pin("plates",-500),pin("frames",-500),
            pin("chips",-500),pin("blocks",-500),pin("building",1)})});
        auto bulk=run(heavy);
        int arms=0;
        for(auto& e:bulk.layout.at("entities"))if(e.at("name")=="bulk-inserter")++arms;
        check(arms>=8&&bulk.layout.at("machines").size()==1&&bulk.summary.at("inputs").at("plates")==31.25,
              "independent high-flow inlets changed the supply or machine count");
        // With the same rate contract a continuous band of hands can
        // strand a heat consumer. Exercise the physical spread and replay,
        // without depending on a particular planet name or a rotated pose.
        heavy["planet"]="cold-test";
        heavy["hardware"]["worlds"]["cold-test"]={{"heating",true},{"freezing",30}};
        heavy["heat"]={{"process",0},{"heating",0}};
        heavy["hardware"]["heat"]["loads"]={{"assembling-machine-2",100000},{"bulk-inserter",50000},
            {"long-handed-inserter",50000},{"inserter",30000},{"fast-inserter",30000},
            {"transport-belt",10000},{"fast-transport-belt",10000},{"express-transport-belt",10000},
            {"underground-belt",50000},{"fast-underground-belt",100000},{"express-underground-belt",150000}};
        auto spread=run(heavy);
        auto& heat=spread.layout.at("heat");
        check(heat.at("converged")==true&&heat.at("heating_watts")>0&&spread.layout.at("machines").size()==1,
              "missing heating or changed the machine count");
        std::map<std::string,double> delivered;
        for(auto& port:spread.layout.at("ports"))if(port.at("role")=="input"){
            check(port.at("required_rate")<=port.at("capacity"),"overloaded distributed inlet");
            delivered[port.at("item").get<std::string>()]+=port.at("required_rate").get<double>();
        }
        for(auto key:{"plates","frames","chips","blocks"})
            check(std::abs(delivered[key]-31.25)<1e-7,"distributed withdrawal lost its contract");
    }
    // A change of prototype identifiers must not change the capabilities
    // used for transport, control, placement or independent replay.
    {
        auto kit=ir;
        kit["nets"]={{"plates",item(1)},{"building",item(0,.5)}};
        kit["nets"]["plates"]["stack_size"]=2000;
        auto line=op("build",1,.5,1.,{pin("plates",-2),pin("building",1)});
        line.update(J{{"machine","kit-assembler"},{"machine_type","assembling-machine"}});
        kit["modules"]=J::array({line});
        kit["regulation"]="quota";
        auto& data=kit["hardware"];
        auto& items=data["items"];
        J renamed=J::object();
        for(auto& [id,d]:items.items()){
            if(d.at("kind")=="loader")continue;
            if(d.contains("tunnel"))d["tunnel"]="kit-"+d.at("tunnel").get<std::string>();
            renamed["kit-"+id]=d;
        }
        items=std::move(renamed);
        data["circuit_reach"]={{"kit-assembler",9}};
        auto controlled=run(kit);
        check(!controlled.layout.at("quota_wires").empty(),"missing measured clock");
        for(auto& entity:controlled.layout.at("entities"))
            check(entity.at("name").get<std::string>().starts_with("kit-"),"fabricated an unavailable device");
        for(bool finished:{false,true}){
            auto invalid=kit;
            invalid["fixed_machines"]=true;
            if(finished)invalid["hardware"]["circuit_reach"]["kit-assembler"]=1;
            else invalid["modules"][0].erase("recipe_finished");
            bool proved=false;
            try{run(invalid);}catch(const fcc::Issue& e){
                proved=e.code=="QUOTA_CONTROL"&&e.details.at("attempts")==0&&e.details.at("completion")==finished;
            }
            check(proved,"tried layouts without the required signal or reach");
        }
        kit.erase("regulation");
        kit["modules"][0]["size"]={2,4};
        kit["allowed_devices"]={{"belts",{"kit-transport-belt"}},{"arms",{"kit-fast-inserter"}}};
        kit["input_speed"]=26.25;
        auto& arm=items.at("kit-fast-inserter");
        arm.update(J{{"pickup",{0,-4}},{"drop",{0,4.2}}});
        arm["vectors"]={{"rings",J::array()},
                        {"diagonal",false},{"free",false},{"offset",false}};
        auto measured=[&]()->J{
            auto form=compiler.prepare(kit).form;
            for(auto& option:form.at("options").at("arms"))
                if(option.at("name")=="kit-fast-inserter")return option;
            throw std::runtime_error("lost the fixed arm");
        };
        check(!measured().contains("adjustment"),"empty research produced adjustable positions");
        arm["vectors"]["rings"]={5,1,3,3};
        check(measured().at("vectors").at("rings")==J{1,3,5},"lost a measured ring or invented an intermediate one");
        arm.erase("vectors");
        auto fixedArm=measured();
        check(fixedArm.at("reach")==4&&!fixedArm.contains("adjustment")&&!fixedArm.contains("vectors"),
              "a fixed prototype without research gained adjustable positions");
        auto& belt=items.at("kit-transport-belt");
        belt.erase("tunnel");
        belt["speed"]=26.25;
        auto surface=run(kit);
        check(surface.layout.at("machines").size()==1,"split the rectangular machine");
        for(auto& v:surface.layout.at("ports"))if(v.at("role")=="input")
            check(v.at("surface_inlet")==true&&!v.contains("loader"),"invented an inlet tunnel or loader");
        // Add enough slower prototypes to put the original kit outside a
        // fixed 32-grade table. Keep the inlet speed, recipe and arm intact.
        for(int i=1;i<=32;++i){
            auto id="slow-kit-"+std::to_string(i);
            items[id]=belt;
            items[id]["speed"]=i*.01;
            kit["allowed_devices"]["belts"].push_back(id);
        }
        auto wide=run(kit);
        check(wide.code==surface.code,"irrelevant slow kits changed the installed equipment");
        kit.erase("hardware");
        bool rejected=false;
        try{compiler.prepare(kit);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected,"substituted a reference catalog for missing measurements");
    }
    // Two returned streams above 15/s, plus a fractional fresh source.
    // A red belt can carry these only with deposits on both sides.
    auto dense=ir;
    dense["allowed_devices"]={{"belts",{"transport-belt","fast-transport-belt"}},
        {"arms",{"bulk-inserter","fast-inserter","inserter","long-handed-inserter"}},{"poles",{"medium-electric-pole"}}};
    dense["modules"]={op("split",4,1.,4.,{pin("feed",-1),pin("seed",.1,.1),pin("salt",.9,.9)}),
        op("convert",8,.4,20.,{pin("seed",-40),pin("seed",41),pin("salt",-3.25),pin("salt",1)})};
    dense["nets"]["seed"]["demand"]=.5;
    auto twin=run(dense);
    for(auto& e:twin.layout.at("entities"))check(!e.at("name").get<std::string>().starts_with("express-"),"disallowed belt grade");
    check(twin.layout.at("startup").empty(),"unexpected start lot on the two-lane case");
    {
        auto graded=small;
        auto& devices=graded["hardware"]["items"];
        devices["steel-chest"]={{"kind","startup-box"},{"size",{1,1}},{"slots",48},{"wire",9},
            {"qualities",{{"legendary",{{"slots",120},{"wire",9}}}}}};
        devices["medium-electric-pole"]["qualities"]["rare"]={{"radius",5.5},{"wire",13},{"circuit",13}};
        devices["fast-inserter"]["qualities"]["rare"]={{"rotation",.064},{"extension",.16},{"watts",345000}};
        graded["allowed_devices"]={{"buffers",{"steel-chest@legendary"}},{"poles",{"medium-electric-pole@rare"}},
                                   {"arms",{"fast-inserter@rare","long-handed-inserter"}}};
        auto built=run(graded);
        int chests=0,arms=0,poles=0;
        for(auto& e:built.layout.at("entities")){
            auto id=fcc::str(e.at("name"));
            check(id.find('@')==std::string::npos&&id!="wooden-chest","internal choice or unselected chest in blueprint");
            if(id=="steel-chest"&&e.at("quality")=="legendary")++chests;
            if(id=="fast-inserter"&&e.at("quality")=="rare")++arms;
            if(id=="medium-electric-pole"&&e.at("quality")=="rare")++poles;
        }
        check(chests&&arms&&poles,"installed logistics quality lost");
        check(built.summary.at("rated_power").at("logistics")>=345000.*arms,"missing power for quality inserters");
        for(auto& r:built.summary.at("retention"))if(r.contains("boxes"))
            check(r.at("capacity")==r.at("boxes").size()*120*100,"incorrect graded slot count");
        graded["allowed_devices"]["buffers"].push_back("wooden-chest");
        auto competing=run(graded);
        check(competing.design.at("placement").at("physical").contains("buffer"),"storage selection missing on replay");
    }
    small["hardware"]["items"]["wooden-chest"]["slots"]=1;
    auto smaller=run(small);
    for(auto& r:smaller.summary.at("retention"))if(r.at("material")=="salt")
        check(r.at("boxes").size()>=3&&r.at("stop_at")>=217,"storage ignored box capacity");
    {
        auto tiny=small;
        tiny["stack_multipliers"]={{"salt",.3}};
        auto bank=run(tiny);
        bool expanded=false;
        for(auto& r:bank.summary.at("retention"))if(r.at("material")=="salt")
            expanded=r.at("boxes").size()>7&&r.at("chest").at("per_slot")==30&&
                r.at("capacity")==r.at("boxes").size()*30&&r.at("stop_at")>=217;
        check(expanded,"storage was capped at seven boxes or ignored the planned slot limit");
    }
    // Both outputs first go through a conversion. The return path
    // starts with the usable seed, not the unprocessed rare ingredient.
    auto indirect=ir;
    indirect["nets"]["crystal"]=item();
    indirect["nets"]["brine"]=item();
    indirect["modules"][0]["ports"]={pin("feed",-1),pin("crystal",.1,.1),pin("brine",.9,.9)};
    indirect["modules"].push_back(op("extract",1,.1,10.,{pin("crystal",-1),pin("seed",1)}));
    indirect["modules"].push_back(op("evaporate",1,.9,1.,{pin("brine",-1),pin("salt",1)}));
    auto via=run(indirect);
    auto& charge=via.summary.at("startup");
    check(charge.size()==1&&charge[0].at("material")=="seed"&&charge[0].at("count")==6&&
          charge[0].at("blocked_sources")[0].at("stock")=="brine"&&
          charge[0].at("blocked_sources")[0].at("capacity")==true,"lost indirect dependency during placement");
    // The productive return is another recipe. Ordinary withdrawals
    // must wait until the work in progress and one extra lot are safe.
    ir["nets"]={{"feed",item(.6)},{"alpha",item()},{"beta",item()},{"product",item(0,.2)}};
    ir["modules"]={op("make",3,.6,5.,{pin("feed",-1),pin("alpha",-1),pin("beta",1)}),
                   op("regenerate",1,.2,5.,{pin("beta",-3),pin("alpha",4)}),
                   op("ship",1,.2,5.,{pin("alpha",-1),pin("product",1)})};
    auto loop=run(ir);
    auto& held=loop.summary.at("retention");
    check(held.size()==1&&held[0].at("material")=="alpha"&&held[0].at("cycle")==3&&
          held[0].at("working")==6&&held[0].at("consume_above")>=7&&held[0].at("stages").size()==2,
          "ordinary customer can steal the multi-step seed");
    check(loop.summary.at("startup").size()==1&&loop.summary.at("startup")[0].at("material")=="beta",
          "multi-step startup cut");
    // The same priority must operate through a tank signal when a
    // liquid is both the catalyst and the input of another process.
    J liquid={{"kind","fluid"},{"temperature",25.},{"supply",0.},{"demand",0.}};
    ir["nets"]={{"feed",item(.2)},{"carrier",liquid},{"product",item(0,.2)}};
    ir["modules"]={op("react",1,.2,5.,{pin("feed",-1),pin("carrier",-10),pin("carrier",12)}),
                   op("separate",1,.2,5.,{pin("carrier",-2),pin("product",1)})};
    auto socket=[](int index,double y,const char* role){
        return J{{"direction",0},{"index",index},{"x",1.5},{"y",y},{"role",role},{"flow_direction",role},
                 {"filter","carrier"},{"categories",{"default"}}};
    };
    ir["modules"][0]["fluid_ports"]={socket(1,-.5,"input"),socket(2,3.5,"output")};
    ir["modules"][1]["fluid_ports"]=J::array({socket(1,-.5,"input")});
    auto fluid=run(ir);
    auto& lock=fluid.summary.at("reserves").at(0);
    check(fluid.summary.at("signals").at("feedback").at("observed")>=2,"missed priming or reserve feedback");
    check(lock.at("minimum")==22&&lock.at("consumers")==J::array({2})&&
          fluid.summary.at("startup").at(0).at("threshold")<=lock.at("minimum"),"premature liquid discharge");
    // An unrelated line with a deliberately non-linear speed curve.
    // The last two machines cannot each assume the nominal speed.
    ir["nets"]={{"feed",item(3.)},{"product",item(0,3.)}};
    auto line=op("finish",18,3.,12.,{pin("feed",-1),pin("product",1)});
    line["speed"]=2.1;
    line["beacon"]={{"name","beacon"},{"quality","normal"},{"size",{3,3}},{"count",4},{"radius",3},
                    {"watts",480000},{"inventory",1},{"module_slots",2},{"upgrades",J::array()}};
    int k=0;
    for(double q:{1.,1.45,1.7485,1.9391,2.1})
        line["beacon"]["profile"].push_back({{"count",k++},{"speed",q},{"watts",150000}});
    ir["modules"]=J::array({line});
    ir["limit"]=18;
    auto fixed=ir;
    fixed["modules"][0]["beacon"].erase("profile");
    auto exact=run(fixed);
    check(exact.summary.at("beacons").at("connections")==72,"invented an unmeasured speed");
    auto mixed=run(ir);
    auto& towers=mixed.summary.at("beacons");
    auto& actual=towers.at("lines")[0];
    check(actual.at("coverage").size()>1&&actual.at("capacity")>=actual.at("planned"),"mixed coverage");
    check(towers.at("count")<exact.summary.at("beacons").at("count"),"no tower sharing gain");
    auto strict=ir;
    strict["optimize_beacons"]=false;
    auto uniform=run(strict);
    check(uniform.summary.at("beacons").at("connections")==72&&uniform.summary.at("beacons").at("count")<72,
          "exact coverage must still allow sharing");
    auto joint=ir;
    auto& row=joint["modules"][0];
    row["count"]=9;row["crafts"]=1.33;row["speed"]=1.9391;row["beacon"]["count"]=3;
    joint["nets"]={{"feed",item(1.33)},{"product",item(0,1.33)}};
    auto keep=run(joint);
    check(keep.summary.at("machines")==9&&keep.summary.at("beacons").at("count")<6,"fixed count with mixed coverage");
    joint["fixed_machines"]=false;
    joint["optimize_beacons"]=false;
    auto rated=run(joint);
    check(rated.summary.at("machines")==9&&rated.summary.at("beacons").at("connections")==27,"use reference speed when disabled");
    joint["optimize_beacons"]=true;
    auto optimized=run(joint);
    auto& report=optimized.summary.at("beacons");
    auto& change=report.at("lines")[0];
    check(report.at("joint")==true&&report.at("machines")==8&&report.at("count")<rated.summary.at("beacons").at("count"),
          "joint optimization must try a smaller measured bank");
    check(change.at("reference")==3&&change.at("planned_machines")==9&&change.at("coverage").size()==2&&
          change.at("capacity")>=1.33&&std::abs(change.at("planned").get<double>()-1.33)<1.e-8,"measured capacity vs original plan");
    check(optimized.design.at("placement").at("physical").at("line_counts")==J::array({8})&&
          optimized.design.at("production").at("modules")[0].at("beacon").at("count")==3,"plan or replay lost reference coverage");
    auto measured=fcc::measurementLayout(optimized);
    auto& groups=measured.at("ir").at("modules");
    check(groups.size()==2&&groups[0].at("count")==4&&groups[1].at("count")==4&&
          groups[0].at("speed")==1.9391&&groups[1].at("speed")==2.1,"FB needs individual measured ratings");
    check(measured.at("entities")==optimized.layout.at("entities")&&
          measured.at("shipments")==optimized.layout.at("shipments"),"measurement changed the installation");
    for(auto& dist:change.at("coverage"))for(auto& id:dist.at("entities")){
        auto i=id.get<size_t>()-1;
        auto& tuple=measured.at("machines")[i];
        check(tuple[0]==groups[dist.at("hits").get<int>()-3].at("id")&&tuple[2]==optimized.layout.at("machines")[i][2],
              "measurement changed the receiver or assigned load");
    }
    auto solo=ir;
    solo["modules"][0]["count"]=1;solo["modules"][0]["crafts"]=.13;
    solo["nets"]={{"feed",item(.13)},{"product",item(0,.13)}};
    auto one=run(solo);
    check(one.summary.at("beacons").at("count")==2,"one machine needs only the lowest measured sufficient cover");
    // Four solid ports occupy both long faces. The neighbouring belt
    // sections share a tower across their ends. The spare contact changes
    // the rating of one receiver, not the requested consumptions.
    auto science=ir;
    science["limit"]=12;
    science["nets"]={{"sulfur",item(.25)},{"engine-unit",item(.5)},{"advanced-circuit",item(.75)},
                     {"chemical-science-pack",item(0,.5)}};
    auto& pack=science["modules"][0];
    pack.update(J{{"count",5},{"crafts",.25},{"cycle",24.},{"speed",1.386375},{"watts",473195},
                  {"recipe","chemical-science-pack"},{"ports",{pin("sulfur",-1),pin("engine-unit",-2),
                  pin("advanced-circuit",-3),pin("chemical-science-pack",2)}}});
    auto& effect=pack["beacon"];
    effect["count"]=2;
    effect["upgrades"]=J::array({{{"name","speed-module"},{"quality","normal"},{"count",2}}});
    effect["profile"]=J::array();
    for(auto [speed,power]:std::vector<std::pair<double,int>>{{.75,155000},{1.2,380000},{1.386375,473195}})
        effect["profile"].push_back({{"count",effect["profile"].size()},{"speed",speed},{"watts",power}});
    auto compact=run(science);
    auto& actualTowers=compact.summary.at("beacons");
    auto& flow=actualTowers.at("lines")[0];
    check(actualTowers.at("count")==2&&actualTowers.at("maximum")==4&&actualTowers.at("connections")==6&&
          actualTowers.at("machines")==5,"adjacent belt sections must share their end towers");
    check(fcc::nearly(flow.at("planned"),.25)&&fcc::nearly(flow.at("capacity"),(4*1.2+1.386375)/24.)&&
          fcc::nearly(compact.summary.at("targets").at("chemical-science-pack"),.5)&&
          compact.summary.at("rated_power").at("machines")==4*380000+473195,
          "spare coverage must use measured throughput and power without scaling demand");
    auto face=science;
    auto& receiver=face["modules"][0];
    receiver["count"]=4;
    receiver["speed"]=1.7046;receiver["watts"]=536840;
    auto& fast=receiver["beacon"];
    fast["upgrades"][0]["name"]="speed-module-2";
    fast["profile"][1].update(J{{"speed",1.425},{"watts",425000}});
    fast["profile"][2].update(J{{"speed",1.7046},{"watts",536840}});
    auto covered=run(face);
    const auto& field=covered.summary.at("beacons");
    check(field.at("count")==2&&field.at("maximum")==4&&field.at("connections")==6,
          "a buried pickup span must make the four-machine tower site available");

    auto sharing=science;
    sharing["construction"]=J::parse(fcc::resource("FCC_EXAMPLE_JSON")).at("construction");
    auto pipe=op("pipe",2,3.,.5,{pin("iron-plate",-1),pin("pipe",1)});
    auto green=op("electronic-circuit",2,3.,.5,{pin("iron-plate",-1),pin("copper-cable",-3),pin("electronic-circuit",1)});
    for(auto* r:{&pipe,&green})r->update(J{{"beacon",effect},{"speed",1.386375},{"watts",473195}});
    sharing["nets"]={{"iron-plate",item(6.)},{"pipe",item(0,3.)},{"copper-cable",item(9.)},{"electronic-circuit",item(0,3.)}};
    sharing["modules"]={pipe,green};
    auto cross=run(sharing);
    check(cross.summary.at("beacons").at("count")==1&&cross.summary.at("beacons").at("maximum")==4,
          "the shared strip must use the actual peak of both recipes");
    {
        auto search=test::Physical(sharing).search();
        const J* origin=nullptr;
        bool compared=false;
        for(auto& e:search.at("trace")){
            check(e.at("phase")!="bounded","area alone eliminated a priced alternative");
            if(e.value("request","")=="measure closed parent")origin=&e;
            if(!origin||!e.contains("trim_parent")||e.contains("trim_start")||
               e.at("island")!=origin->at("island")||e.at("branch")!=origin->at("branch")||
               e.at("generation")!=origin->at("generation")||e.at("version")!=origin->at("version").get<int>()+1||
               e.at("body_area")!=origin->at("body_area")||e.at("variable_us")<=origin->at("variable_us"))continue;
            check(e.at("trim_parent")==origin->at("origin"),"an equally large, costlier trim displaced its parent");
            compared=true;
        }
        check(compared,"missing equal-area cost comparison");
    }
    pipe.update(J{{"count",1},{"crafts",1.5}});
    green.update(J{{"count",1},{"crafts",1.5},{"speed",.75},{"watts",155000}});
    green.erase("beacon");
    for(auto& v:sharing["nets"]){
        for(auto attr:{"supply","demand"})v[attr]=v.at(attr).get<double>()*.5;
    }
    sharing["modules"]={pipe,green};
    auto isolated=run(sharing);
    check(isolated.summary.at("beacons").at("connections")==1,"unmeasured contact accepted");
    green["exposure"]=J::array({{{"sources",{{"pipe",1}}},{"speed",1.2},{"watts",380000}}});
    sharing["modules"]={pipe,green};
    auto incident=run(sharing);
    if(incident.summary.at("beacons").at("connections")==1){
        // A single receiver can win on construction cost. Replay a shared
        // candidate from the same search to verify the passive effect too.
        check(incident.summary.at("rated_power").at("machines")==535000,"phantom passive receiver");
        test::Physical fieldTest(sharing);
        auto search=fieldTest.search();
        for(auto& point:search.at("archive"))if(point.at("topology").at("single_beacons")==0){
            incident=fieldTest.replay(point.at("placement"));break;
        }
    }
    check(incident.summary.at("beacons").at("connections")==2&&
          incident.summary.at("rated_power").at("machines")==760000,"passive receiver power missing");
    check(fcc::measurementLayout(incident).at("ir").at("modules")[1].at("speed")==1.2,
          "passive speed missing from measurement");
    sharing["optimize_beacons"]=false;
    auto fixedField=run(sharing);
    check(fixedField.summary.at("beacons").at("connections")==2&&fixedField.summary.at("beacons").at("maximum")==1,
          "disabled optimization changed an unplanned receiver");
    auto wheel=op("iron-gear-wheel",1,1.5,.5,{pin("iron-plate",-2),pin("iron-gear-wheel",1)});
    wheel.update(J{{"beacon",fast},{"speed",1.7046},{"watts",536840}});
    for(auto* r:{&pipe,&wheel})(*r)["exposure"]=J::array({{{"sources",{{"pipe",1},{"iron-gear-wheel",1}}},
                                                         {"speed",1.545525},{"watts",505010}}});
    sharing["optimize_beacons"]=true;
    sharing["nets"]={{"iron-plate",item(4.5)},{"pipe",item(0,1.5)},{"iron-gear-wheel",item(0,1.5)}};
    sharing["modules"]={pipe,wheel};
    auto combination=run(sharing);
    auto production=fcc::measurementLayout(combination).at("ir");
    int shared=0,mixturePower=0;
    for(auto& mixtureLine:production.at("modules")){
        if(mixtureLine.contains("beacon_effects")){
            check(mixtureLine.at("beacon_effects").size()==2&&mixtureLine.at("speed")==1.545525&&mixtureLine.at("watts")==505010,
                  "wrong measured mixture");
            ++shared;mixturePower+=505010;
        }else mixturePower+=mixtureLine.at("recipe")=="pipe"?380000:425000;
    }
    check(shared>0&&combination.summary.at("rated_power").at("machines")==mixturePower&&
          combination.summary.at("beacons").at("connections")==2+shared,"different modules cannot use a uniform rating");
    science["optimize_beacons"]=false;
    auto requested=run(science);
    check(requested.summary.at("beacons").at("connections")==10,"disabled cover must keep two effects per receiver");
    // Factorio 2.1.25. Two productivity modules per furnace and two
    // speed modules per beacon. Each reading is from the game snapshot.
    auto steel=joint;
    auto& furnace=steel["modules"][0];
    double rate=8.18*6.5958/16.;
    steel["limit"]=12;
    steel["construction"]=J::parse(fcc::resource("FCC_EXAMPLE_JSON")).at("construction");
    steel["nets"]={{"iron-plate",item(5*rate)},{"steel-plate",item(0,1.2*rate)}};
    furnace.update(J{{"machine","electric-furnace"},{"machine_type","furnace"},{"recipe","steel-plate"},
                    {"cycle",16.},{"crafts",rate},{"speed",6.5958},{"watts",1128660},{"bonus",.2},{"module_slots",2},
                    {"ports",{pin("iron-plate",-5),pin("steel-plate",1.2)}}});
    auto modules=[](const char* name){return J::array({{{"name",name},{"quality","normal"},{"count",2}}});};
    furnace["upgrades"]=modules("productivity-module-3");
    furnace["beacon"]["upgrades"]=modules("speed-module-3");
    auto& curve=furnace["beacon"]["profile"];
    curve=J::array();
    for(auto [speed,power]:std::vector<std::pair<double,int>>{{1.4,474000},{4.4,852000},{5.6426,1008564},
            {6.5958,1128660},{7.4,1230000},{8.108,1319208},{8.7476,1399794},{9.336,1473918},{9.884,1542984},
            {10.3992,1607892},{10.886,1669236},{11.3496,1727646},{11.7896,1783086}})
        curve.push_back({{"count",curve.size()},{"speed",speed},{"watts",power}});
    auto priced=run(steel);
    auto& cost=priced.summary.at("construction");
    auto& plant=priced.summary.at("beacons");
    auto purchased=[&](const char* name){
        int total=0;
        for(auto& row:cost.at("items"))if(row.at("name")==name&&row.at("quality")=="normal")
            total+=row.at("count").get<int>();
        return total;
    };
    int machines=priced.summary.at("machines"),towerCount=plant.at("count");
    check(machines>0&&towerCount>0&&plant.at("machines")==machines&&plant.at("modules")==2*towerCount&&
          purchased("electric-furnace")==machines&&purchased("beacon")==towerCount&&
          purchased("productivity-module-3")==2*machines&&purchased("speed-module-3")==2*towerCount&&
          cost.at("total_us")>0&&cost.at("total_us")==cost.at("variable_us")&&cost.at("variable_unpriced").empty(),
          "machine and beacon purchases must include both module inventories");
    auto& steelLine=plant.at("lines").at(0);
    int receivers=0,watts=0;
    double capacity=0;
    for(auto& group:steelLine.at("coverage")){
        int n=group.at("machines");
        auto& reading=curve.at(group.at("hits").get<int>());
        receivers+=n;
        watts+=n*reading.at("watts").get<int>();
        capacity+=n*reading.at("speed").get<double>()/16.;
    }
    check(receivers==machines&&priced.summary.at("rated_power").at("machines")==watts&&
          capacity>=rate&&fcc::nearly(steelLine.at("capacity"),capacity)&&fcc::nearly(steelLine.at("planned"),rate)&&
          fcc::nearly(priced.summary.at("targets").at("steel-plate"),rate*1.2),"wrong coverage power or productivity");
    // The compact alternative must still be generated and verifiable
    // even when manufacturing cost selects a different installation.
    test::Physical fieldCase(steel);
    auto fieldSearch=fieldCase.search();
    bool compactField=false;
    for(auto& point:fieldSearch.at("frontier"))if(point.at("machine_count")==8&&point.at("tower_count")==5){
        auto witness=fieldCase.replay(point.at("placement"));
        compactField=witness.summary.at("beacons").at("modules")==10&&
                     witness.summary.at("rated_power").at("machines")==4*(1128660+1230000)&&
                     fcc::nearly(witness.summary.at("targets").at("steel-plate"),rate*1.2);
        if(compactField)break;
    }
    check(compactField,"lost the compact eight-furnace installation");
    auto tight=steel;
    tight["optimization"].update(J{{"max_area",304},{"rounds",0},{"workers",2},{"guide","off"}});
    auto first=run(tight);
    check(first.summary.at("body_area")<=304&&first.profile.at("unique_layouts")>=2&&
          first.profile.at("valid")>=2&&first.profile.at("attempts")<=64,
          "a measured field must not unnecessarily expand the furnace footprint");
    auto partial=tight;
    partial["optimization"]["seed"]=3;
    // The original 64-trial run now closes multiple distinct layouts with
    // the same field and area ceiling. Keep that exact case as a success.
    auto viable=run(partial);
    check(viable.summary.at("body_area")<=304&&viable.profile.at("unique_layouts")>=2&&
          viable.profile.at("valid")>=2&&viable.profile.at("attempts")<=64,
          "lost the newly viable furnace layouts");
    // Reassigning the obstructed outlet now admits a second distinct
    // sample in this window. Verify both actual installations on replay.
    partial["optimization"]["passes"]=14;
    auto shortRun=run(partial);
    check(shortRun.profile.at("attempts")<=28&&shortRun.profile.at("valid")>=2&&
          shortRun.summary.at("body_area")<=286,"outlet repair lost the short furnace window");
    test::Physical shortCase(partial);
    auto shortSearch=shortCase.search();
    std::set<std::string> codes;
    for(auto& entry:shortSearch.at("archive"))if(!entry.contains("local_variant")){
        auto replay=shortCase.replay(entry.at("placement"));
        check(replay.summary.at("body_area")<=304,"replayed furnace violates the cap");
        codes.insert(replay.code);
    }
    check(codes.size()>=2,"one physical installation counted twice");
    // One less pass leaves a single sample per branch. Distinct samples
    // from two different mappings must not close either mapping.
    partial["optimization"]["passes"]=13;
    auto single=run(partial);
    check(!single.code.empty()&&single.summary.at("body_area")<=304&&
          single.profile.at("branches").at("incomplete")>0,"lost a reviewed furnace or closed its branch");
    tight["optimization"]["rounds"]=1;
    for(int cap:{304,305,306}){
        tight["optimization"]["max_area"]=cap;
        auto resumed=run(tight);
        check(resumed.summary.at("body_area")<=304&&resumed.profile.at("valid")>=2&&
              resumed.profile.at("attempts")<=128,"could not continue the unfinished furnace mapping");
    }
    for(int mode=0;mode<3;++mode){
        auto forged=optimized.design;
        auto& source=forged["production"];
        if(mode==0)source["optimize_beacons"]=false;
        if(mode==1)source["modules"][0]["beacon"]["profile"].erase(4);
        if(mode==2)forged["placement"]["physical"]["line_counts"]={7};
        forged["verification"]["design"]=fcc::digest(J::array({source,forged.at("placement")}));
        bool invalid=false;
        try{compiler.verify(forged,"static",progress);}catch(const std::exception&){invalid=true;}
        check(invalid,"unmeasured or forbidden downsizing accepted on replay");
    }
    auto bad=ir;
    bad["modules"][0]["beacon"]["profile"][4]["speed"]=2.5;
    bool rejected=false;
    try{compiler.prepare(bad);}catch(const std::exception&){rejected=true;}
    check(rejected,"curve does not match requested speed");
}
}
int main(){
    try{
        auto example=J::parse(fcc::resource("FCC_EXAMPLE_JSON"));
        serviceCuts();
        heatBalance();
        thermalSweeps();
        heatComponents(example);
        speculativeForks();
        releaseWitnesses();
        pairedService(example);
        signalDomain();
        servicePressure(example);
        parallelCover(example);
        serviceOrder();stationDomain(example);
        productFreshness(example);
        burntResult(example);
        localization(example);
        exercise(example.at("hardware"));
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
