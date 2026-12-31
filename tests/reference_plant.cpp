#include "logistics_reference.hpp"
#include "small_plant.hpp"
#include "assessment/signals.hpp"
#include "search/joint.hpp"
#include <bit>
#include <iostream>

namespace {
using namespace fcc;
using namespace physical;
using namespace test::small;
using Ids=reference::Row;

void portCoverage(const char* label,const J& p){
    auto n=[&](const char* key){return p.at(key).get<long long>();};
    ensure(n("port_proposed")==n("port_attempted")+n("port_pending")&&n("port_pending")>=0&&
           n("port_unexpanded_ranges")>=0&&n("port_reviewed")<=n("port_installed")&&
           n("port_installed")<=n("port_attempted")&&n("port_resumed")<=n("port_attempted")&&
           n("port_attempted")<=n("attempts"),
           "inconsistent joint search accounting");
    cout<<label;
    for(auto key:{"port_parents","port_structures","port_proposed","port_attempted","port_pending","port_resumed",
                  "port_unexpanded_ranges","port_installed","port_reviewed","port_multi_material",
                  "port_pose_changes","port_generation_work","port_route_expansions"})
        cout<<" "<<key<<"="<<n(key);
    cout<<'\n';
}

void measure(const char* label,const Result& installed){
    const auto& m=installed.metrics;
    ensure(m.at("verified")&&m.at("residual")==0,"unverified reference installation");
    const auto& t=m.at("topology");
    cout<<label<<" area="<<m.at("body_area")<<" bill="<<m.at("bill")<<" variable_us="<<m.at("variable_us")
        <<" steps="<<t.at("steps")<<" infrastructure="<<t.at("infrastructure")
        <<" takeoffs="<<t.at("takeoffs")<<" direct="<<t.at("direct")<<'\n';
}

// Compare the compiler's recommendation under the original search
// settings. The archive insertion order is not a selection criterion.
void freePlacement(const char* label,const J& ir){
    Compiler compiler({});
    auto plan=compiler.prepare(ir);
    Progress progress{[](auto){},[](bool,int){},{}};
    auto out=compiler.compile(plan,plan.form.at("settings"),"static",progress);
    auto& p=out.profile;
    ensure(p.at("attempts")<=ir.at("optimization").at("passes")&&p.at("valid")>0,"tiny planner regression");
    portCoverage(label,p);
    for(auto& [key,v]:p.items())
        if(key.starts_with("port_")||key.starts_with("joint_")||key=="tree_resumed"||key=="contact_work")
            ensure(out.summary.at("profile").at(key)==v,"missing joint search accounting");
    if(p.contains("contact_work")){
        auto& contact=p.at("contact_work");
        ensure(contact.at("events")<=contact.at("budget"),"contact evaluation exceeded its budget");
    }
    auto checked=compiler.verify(out.design,"static",progress);
    ensure(out.layout==checked.layout&&out.code==checked.code,"free placement did not replay");
    measure(label,checked);
    auto& diagnostics=p.at("diagnostics");
    auto& topology=checked.metrics.at("topology");
    cout<<label<<" work="<<topology.at("transport_work")<<" detour="<<topology.at("detour_steps");
    for(auto& path:checked.layout.at("paths"))if(path.at("taps").size()>1)
        cout<<" "<<path.at("key")<<" taps="<<path.at("taps").size()<<" trunk="<<path.at("assets").size();
    auto& timing=out.summary.at("delivery_timing");
    auto& selection=out.summary.at("delivery_selection");
    ensure(!timing.at("truncated").get<bool>()&&selection.at("events")<=selection.at("event_budget"),
           "reference observation exceeded its event budget");
    auto& compared=selection.at("compared");
    auto winner=ranges::find_if(compared,[&](const auto& row){return row.at("sig")==out.summary.at("sig");});
    ensure(winner!=compared.end()&&winner->at("competitive")==true&&winner->at("preserves_nominal")==true&&
           winner->at("nominal")==timing.at("nominal").at("minimum_fulfillment"),
           "delivered a candidate other than the eligible recommendation");
    for(auto& row:compared)if(row.at("competitive")==true)
        ensure(row.at("max_loss")>=winner->at("max_loss"),"delivery choice increased worst loss");
    auto& nominal=timing.at("nominal");
    double latest=0;
    for(auto& [_,delivery]:nominal.at("deliveries").items()){
        latest=max(latest,delivery.at("first_seconds").get<double>());
        double change=0;
        for(auto k:{"hand_change","belt_change","machine_change","store_change"})change+=delivery.at(k).get<double>();
        ensure(abs(change-delivery.at("unshipped_change").get<double>())<1.e-8,"unaccounted delivery stock");
    }
    cout<<" latest="<<latest<<" nominal="<<nominal.at("minimum_fulfillment")
        <<" adjacent="<<nominal.at("adjacent").at("status")<<" events="<<selection.at("events")
        <<" limited="<<timing.at("limited").at("minimum_fulfillment")
        <<" recovered="<<timing.at("recovery").back().at("minimum_fulfillment");
    cout<<" page_used_up="<<p.at("joint_pages_used_up")<<" reused="<<p.at("joint_factor_hits")
        <<"/"<<p.at("joint_factor_queries")<<'\n';
    ensure(diagnostics.at("joint_layouts")>0&&diagnostics.at("joint_reviewed")>0,
           "joint choices never passed physical review");
    cout<<label<<" attempts="<<p.at("attempts")<<" valid="<<p.at("valid")<<" joint="<<diagnostics.at("joint_layouts")
        <<" reviewed="<<diagnostics.at("joint_reviewed")<<" branches="<<diagnostics.at("joint_branches")
        <<" revisits="<<diagnostics.at("joint_revisits")<<" cuts="<<diagnostics.at("channel_capacity_cuts")
        <<" routes="<<p.at("routes")
        <<" expanded="<<p.at("route_expansions")<<" search_us="<<p.at("search_wall_us")<<'\n';
}

void optionalClearance(const Problem& p){
    // The first row can turn at (11,10). Making it a terminal reserves
    // (12,10), exactly the exit required by the last row. Splitting off
    // the other withdrawal leaves that exit free.
    FactoryState s;
    s.width=28;s.height=24;
    s.tracks={{"feed",0,1,1,{{0,{4,5},4,-1}}},
              {"feed",1,1,1,{{0,{10,10},-1,-1},{0,{11,10},-1,-1}}},
              {"feed",2,1,1,{{0,{10,16},-1,-1}}},
              {"feed",3,2,1,{{0,{12,9},-1,-1}}}};
    s.circuits.push_back({"feed",false,1,{0,1,2,3},0,0});
    for(size_t i=0;i<s.tracks.size();++i)s.tracks[i].endpoints(i>0,i+1<s.tracks.size());
    auto reserve=[&](const SupplyBranches& sites){
        auto next=s;
        Board board(p,next);
        ExitConflicts exits;
        try{reserveBranches(p,next,board,sites,exits);}
        catch(const Blocked&){return false;}
        return true;
    };
    ForkSite first{1,{7,5},1,1,false},other{2,{7,12},1,1,false};
    ensure(!reserve({{first.index(),first}})&&reserve({{other.index(),other}}),
           "terminal clearance lost its conditional ownership");
    auto domain=proposeBranches(p,s,0,true,"feed");
    ensure(domain.leaves.size()==2&&domain.leaves[1].track==2,
           "requiring every possible endpoint rejected a feasible sibling");
}
void passageCompression(const J& hardware){
    auto ir=smallPlant(hardware);
    ir.erase("allowed_devices");
    ir["modules"].push_back(smallRow("source","feed","part"));
    ir["nets"]={{"feed",item(1)},{"part",item(0,1)}};
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    optionalClearance(p);
    ensure(hw.count()>=3,"rate comparison needs three measured grades");
    for(int code=0;code<243;++code){
        FactoryState s;
        Circuit c{"feed",false,1,{},1,1};
        vector<double> rates;
        int rest=code;
        for(int i=0;i<5;++i,rest/=3){
            int tier=1+rest%3;
            c.path.push_back(i);
            s.assets.push_back({{i,0},hw.belts[tier].name,1,0,c.key});
            rates.push_back(hw.capacity(c.key,tier,true));
        }
        BeltSpan span(p,s,c);
        c.input=c.output=*min_element(rates.begin(),rates.end());
        for(auto& readers:{set<int>{},set<int>{2},set<int>{0,1,2,3,4}}){
            auto net=span.graph(p,s,c,readers);
            ProductionTiming model(p,s);
            model.passage(p,s,c.key,net);
            double slots=0;
            for(size_t i=0;i<net.stops.size();++i){
                auto& v=net.stops[i];
                int a=i?net.stops[i-1].asset:0,b=v.asset;
                double cut=*min_element(rates.begin()+a,rates.begin()+b+1);
                ensure(v.capacity==cut&&model.plant.stops[i].capacity==rates[b],
                       "passage compression changed an edge cut or local service");
                slots+=v.slots;
            }
            ensure(slots==span.slots&&net.stops.back().asset==4,"changed transport storage");
            auto run=model.plant.run({{5,1},{9,1}},5000);
            ensure(!run.truncated,"rate audit lacks a complete window");
            auto delivered=run.samples[1].delivered.at(c.key)-run.samples[0].delivered.at(c.key);
            ensure(delivered==4*c.input,"resampling an open passage changed its bottleneck rate");
        }
    }
}
void contactAccounting(const Problem& p,const Mapping& m,const Arrangement& d){
    Trial trial;
    RouteFeedback feedback;
    d.prepare(m,trial,0);
    d.realize(p,trial,feedback);
    auto& state=trial.s;
    for(auto& c:state.circuits){
        BeltSpan span(p,state,c);
        set<int> readers(c.path.begin(),c.path.end());
        for(auto& branch:c.branches)readers.insert(branch.path.begin(),branch.path.end());
        for(auto& net:{span.graph(p,state,c),span.graph(p,state,c,readers)}){
            double capacity=0;
            for(auto& node:net.stops){
                ensure(node.slots>0&&node.contactSeconds>0,"contact has no measured belt tile");
                capacity+=node.slots;
            }
            ensure(capacity==span.slots,"resampling changed physical belt storage");
        }
    }
    auto original=feedShares(p,state);
    ensure(!original.empty(),"no metered contacts");
    int id=original.front().pickups.front();
    auto& arm=state.assets.at(id);
    auto& key=original.front().key;
    int before=arm.handSize(p.hw,key);
    ensure(before>1,"no adjustable hand in the fixture");
    arm.stack=1;
    auto revised=feedShares(p,state);
    ensure(original.front().ceiling-revised.front().ceiling==2*(before-1)*original.front().total,
           "pickup credit used the prototype hand");
    ProductionTiming model(p,state);
    for(auto& c:state.circuits)model.passage(p,state,c.key,BeltSpan(p,state,c).graph(p,state,c,model.readers));
    bool found=false;
    for(auto& s:model.plant.stops)for(auto& pin:s.take)if(pin.arm==id){
        ensure(pin.hand==1&&abs(pin.contact.throughput(pin.hand,.5/pin.delay)-
               min(pin.contact.rate,arm.armRate(p.hw,key)))<1.e-9,"installed hand and event capacity disagree");
        found=true;
    }
    ensure(found&&model.covered,"missing physical contact");
}

// At this fixed boundary each track has one pickup, no priority, no lane
// mate and no fixed orientation. Every order of withdrawals is legal.
void stationCoverage(const Mapping& m,const Arrangement& d,const Trial& trial,int ci,SupplyChoices choices){
    auto initial=d.bind(m);
    const auto& c=initial.circuits.at(ci);
    auto context=make_shared<const BoundaryContext>(d,installedDependencies(m,trial.s,{}),1,0);
    StationSearch search(m,context,move(choices),{},"");
    auto axis=ranges::find(search.axes,ci,&StationSearch::Axis::circuit);
    ensure(axis!=search.axes.end()&&axis->orders.has_value(),"station domain missing");
    size_t offered=axis->known.size();
    auto ids=c.tracks;
    ranges::sort(ids);
    ensure(ids.size()==4&&c.input>0&&c.output==0&&c.inward==1,"expected a four-stop left feed");
    double total=0;
    for(int id:ids){
        auto& t=initial.tracks.at(id);
        ensure(t.taps.size()==1&&t.rate()<0&&t.mate<0&&!t.ordered&&!t.intakeOrder&&!t.sortedStart(),
               "unexpected station constraint");
        total-=t.rate();
    }
    ensure(total==c.input&&total<=m.p.hw.capacity(c.key,m.p.maxTier,true),"invalid station load");
    auto length=[&](const Ids& order,const set<int>& reverse){
        int cost=0;
        Point previous{};
        for(int id:order){
            auto& t=initial.tracks[id];
            Point entry=reverse.contains(id)?t.end():t.start();
            cost+=id==order.front()?entry.x:abs(entry.x-previous.x)+abs(entry.y-previous.y);
            previous=reverse.contains(id)?t.start():t.end();
        }
        return cost;
    };
    set<pair<Ids,set<int>>> exact;
    int optimum=INT_MAX;
    do{
        for(int mask=0;mask<(1<<ids.size());++mask){
            set<int> reverse;
            for(size_t i=0;i<ids.size();++i)if(mask&(1<<i))reverse.insert(ids[i]);
            exact.emplace(ids,reverse);
            optimum=min(optimum,length(ids,reverse));
        }
    }while(next_permutation(ids.begin(),ids.end()));
    set<int> chosen;
    for(int id:ids)if(initial.tracks[id].dir!=trial.s.tracks[id].dir)chosen.insert(id);
    int actual=length(d.chains.at(ci),chosen);
    ensure(actual==optimum,"serial DP missed the shortest endpoint traversal");
    // Exhaust only a copy of the single axis. Never run the physical solver
    // for all these orders, or change its real work or attempt limits.
    size_t work=SIZE_MAX;
    axis->load(exact.size()+1,work);
    ensure(!axis->open()&&axis->known==exact,"station cursor disagrees with exact oriented permutations");
    cout<<"serial oriented="<<exact.size()<<" initially materialized="<<offered<<" after cursor="<<axis->known.size()
        <<" endpoint distance="<<actual<<" minimum="<<optimum<<'\n';
}

void sharedService(Hardware hw){
    // Each lane by itself and even the combined bare strokes fit. Only
    // their combined contact times distinguish the two otherwise legal arms.
    hw.arms={{"lo",1,1,0,1.,60./72,3,1.,1.},{"hi",1,2,0,1.,1.,3,1.,1.}};
    hw.belts.at(1).speed=15.;
    auto choose=[&](double q){return Asset::sharedPickup(hw,1,"a",q,"b",q,1);};
    auto installed=Asset::straight({},choose(1),1,"a");
    ensure(installed.name=="lo"&&installed.sharedLoad(hw,"a",1.1,"b",1.1)<1&&
           abs(installed.sharedLoad(hw,"a",1.1,"b",1.1,1)-2.2*88/180)<1.e-8,
           "the two contacts were assigned independent swing budgets");
    ensure(choose(1.1).arm==&hw.arms[1],"the common hand is a bottleneck");
    hw.arms.pop_back();
    ensure(choose(1.1).arm==&hw.arms[0]&&!choose(1.3).arm,
           "estimated waiting time became a rejection or unavoidable load was ignored");
    hw.stackCaps["a"]=1;
    ensure(abs(installed.sharedLoad(hw,"a",.5,"b",.5,1)-(.6+44./180))<1.e-8,
           "a shared arm lost material-specific stack limits");
}

// Independent ordered grammar. The next customer either remains on
// the trunk or starts a branch ending at k. The branch needs its last
// customer as a continuation, so its interior ends immediately before k.
using Spans=vector<pair<size_t,size_t>>;
vector<Spans> forests(size_t begin,size_t end){
    if(begin==end)return {Spans{}};
    auto result=forests(begin+1,end);
    for(size_t k=begin;k<end;++k){
        auto left=forests(begin,k),right=forests(k+1,end);
        for(auto& l:left)for(auto& r:right){
            auto& v=result.emplace_back();
            v.emplace_back(begin,k+1);
            v.insert(v.end(),l.begin(),l.end());
            v.insert(v.end(),r.begin(),r.end());
        }
    }
    return result;
}
void orderedAisles(const J& hardware){
    // Several nearby withdrawals, a gap and another cluster. The final
    // customer stays on the continuing trunk. Neither fork is an equal cut.
    for(int n:{5,7}){
        auto ir=smallPlant(hardware);
        ir["nets"]["feed"]=item(n);
        for(int i=0;i<n;++i){
            string key="p"+to_string(i);
            ir["modules"].push_back(smallRow(key,"feed",key.c_str()));
            ir["nets"][key]=item(0,1);
        }
        test::Physical fixture(ir);
        Hardware hw(fixture.hardware,fixture.ir);
        Problem p(fixture.ir,hw);
        Arrangement d;
        d.depth=p.limit;d.effort=5;d.variant=1;
        Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
        d.floor.width=30+9*n;d.floor.height=30;
        for(int i=0;i<n;++i)d.floor.poses.push_back({{7+8*i+(i>=n/2?13:0),15},0});
        mt19937 rng(0);d.plan(m,rng,0);
        Trial trial;d.prepare(m,trial,1);
        auto& s=trial.s;
        auto domain=proposeBranches(p,s,0,true,"feed");
        auto& lanes=domain.leaves;
        ensure(int(lanes.size())==n-1,"lost a bus withdrawal or branched the continuing customer");
        auto expected=forests(0,lanes.size());
        auto& c=s.circuits.at(supplyCuts(p,s).front().circuit);
        set<Spans> received;
        DecisionProduct shape;
        for(auto& lane:lanes)shape.axis(lane.lengths);
        do{
            auto values=shape.value;
            for(size_t i=0;i<values.size();++i)if(values[i])values[i]+=lanes[i].preferred.size();
            auto sites=domain.at(values);
            SupplyPlan::Regions spans;
            Spans key;
            for(size_t i=0;i<lanes.size();++i)for(auto& [_,fork]:forksAt(sites,lanes[i].track)){
                key.emplace_back(i,i+fork.count);
                auto& span=spans.emplace_back();
                for(int j=0;j<fork.count;++j)span.push_back(lanes.at(i+j).track);
            }
            if(SupplyPlan::intervals(c.tracks,spans,c.through).size()==spans.size())
                ensure(received.insert(key).second,"two interval codes denote the same forest");
        }while(shape.next());
        ensure(set<Spans>(expected.begin(),expected.end())==received,"a nested bus structure is unreachable");
        cout<<"ordered forests withdrawals="<<lanes.size()<<" generated="<<received.size()<<'\n';
        // The outer takeoff consumes two units out of five or seven. Its
        // child starts at the same withdrawal. No equal split at the root
        // can produce either layout. Use the ordinary physical site axes.
        auto nested=d;
        vector<size_t> values(lanes.size());
        for(size_t j=0;j<2;++j){
            auto& leaf=lanes[j];
            ForkSite target{lanes[0].track,j?Point{4,4}:Point{8,8},1,1,false};
            size_t k=0,count=2*(domain.sites(0)+domain.sites(1));
            while(k<count&&domain.site(target.track,k)!=target)++k;
            ensure(k<count&&leaf.lengths>j,"missing backward interval or physical footprint");
            values[j]=leaf.preferred.size()+k*leaf.lengths+j+1;
        }
        nested.supplyForks=domain.at(values);
        auto physical=fixture.replay(nested.decisions());
        ensure(physical.metrics.at("verified")&&physical.metrics.at("residual")==0&&
               physical.metrics.at("topology").at("takeoffs")==2,"nested takeoff did not survive physical replay");
        // Witness every consecutive partition without iterating over the
        // (much larger) site product. A grouping is not a routing proof.
        for(unsigned mask=0;mask<(1u<<(n-2));++mask){
            vector<size_t> selected(lanes.size());
            for(size_t i=0,j=1;j<=lanes.size();++j)if(j==lanes.size()||(mask&(1u<<(j-1)))){
                ensure(j-i<=lanes[j-1].lengths,"a grouped takeoff was never generated");
                selected[j-1]=lanes[j-1].preferred.size()+j-i;
                ensure(selected[j-1]<=domain.product.last[j-1],"group outside site product");
                i=j;
            }
            auto sites=domain.at(selected);
            size_t covered=0;
            for(auto& lane:lanes)for(auto& [_,fork]:forksAt(sites,lane.track)){
                ensure(fork.track==lanes.at(covered).track,"gap or overlap in the ordered partition");
                covered+=fork.count;
            }
            ensure(covered==lanes.size()&&int(sites.size())==std::popcount(mask)+1,"partition lost a customer");
        }
        auto proposal=ranges::find_if(domain.ranked|views::reverse,[&](auto& a){
            return a.sites.size()==2&&ranges::all_of(a.sites,[&](auto& site){return site.count==n/2;});
        });
        ensure(proposal!=domain.ranked.rend(),"the mixed bus partition was not offered");
        auto child=d;
        child.supplyForks=proposal->install(child.chains);
        ensure(child.chains==d.chains,"reordered a fixed bus while opening groups");
        auto out=fixture.replay(child.decisions());
        ensure(out.metrics.at("verified")&&out.metrics.at("residual")==0&&
               out.metrics.at("topology").at("takeoffs")==2,"an ordered bus did not survive physical replay");
        cout<<"ordered bus withdrawals="<<lanes.size()<<" branches=2 terminal=1 verified\n";
    }
}

// Integer box sections have integer vertices. Enumerate coordinates, not
// orderings, as an independent oracle for the shared-source generator.
void residualVertices(const J& hardware){
    int checked=0;
    for(int n=2;n<=5;++n){
        int space=n*(n+1)/2;
        for(int total=1;total<space;++total){
            ResidualLoads domain;
            DecisionProduct orders;
            for(int i=0;i<n;++i){
                domain.add(i,i+1,i+1.+double(total)*(n-i)/space,n+1.);
                if(i+1<n)orders.axis(n-i-1);
            }
            set<vector<int>> exact,found;
            vector<int> x(n);
            int least=n;
            auto solve=[&](auto& self,int i,int left,int free)->void{
                if(i==n){
                    if(!left){
                        exact.insert(x);
                        least=min(least,n-int(ranges::count(x,0)));
                    }
                    return;
                }
                for(int q=0;q<=min(n-i,left);++q){
                    int inner=free+(q>0&&q<n-i);
                    if(inner<=1){x[i]=q;self(self,i+1,left-q,inner);}
                }
            };
            solve(solve,0,total,0);
            do{
                SiteDomain sites;
                for(int i=0;i<n-1;++i)if(orders.value[i])
                    sites.requested[{"residual-order:mid",0,i}]=int(orders.value[i]);
                vector<double> load(n);
                auto work=domain;
                work.fill("mid",0,sites,load);
                for(int i=0;i<n;++i){
                    x[i]=int(round(load[i]))-i-1;
                    ensure(abs(load[i]-x[i]-i-1)<eps,"lost a hand obligation");
                }
                if(found.empty())ensure(n-int(ranges::count(x,0))==least,"nonminimal exposure");
                found.insert(x);
            }while(orders.next());
            ensure(found==exact,"a residual vertex cannot be reached");
            checked+=int(found.size());
        }
    }
    auto ir=smallPlant(hardware);
    ir["nets"]={{"feed",item(2.5)},{"mid",item()},{"first",item(0,3)},{"other",item(0,1)}};
    auto source=smallRow("src","feed","mid"),receiver=smallRow("dst","mid","first",3);
    source["count"]=3;source["crafts"]=2.5;source["ports"][1]["amount"]=4;
    receiver["count"]=3;receiver["crafts"]=3;
    ir["modules"]={source,receiver,smallRow("next","mid","other")};
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=p.limit;d.effort=5;d.variant=0;d.partition.partial=true;
    Mapping base(p,d.depth,d.opposed,d.gap,d.partition);
    ensure(base.graph.compact.size()==1,"no optional redistribution");
    for(int i=0;i<3;++i)ensure(abs(base.graph.rate(p,i,"mid")-1./3)<eps,"lost uniform alternative");
    d.partition.sites=base.graph.compact;
    d.partition.sites[{"residual-order:mid",0,0}]=2;
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    for(int i=0;i<3;++i){
        ensure(abs(m.graph.rate(p,i,"mid")-(i==2))<eps&&
               abs(m.graph.byHand.totals.at({i,"mid"}).sent-3)<eps,"changed a transfer or dropped an outlet");
    }
    d.partition.sites=m.siteDomain.used;d.partition.offsets=m.offsets;d.partition.faces=m.faces;
    d.partition.transfers=m.transfers;
    d.floor={72,40,{}};
    for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{9+20*i,18},0});
    mt19937 rng(0);
    d.plan(m,rng,0);
    auto out=fixture.replay(d.decisions());
    ensure(out.metrics.at("verified")&&out.metrics.at("topology").at("direct")==3,
           "redistributed contacts did not survive replay");
    auto isolated=d.partition;
    isolated.sites=base.graph.dedicated;
    Netlist split(p,isolated);
    ensure(split.rows.front().edges.size()==2&&abs(split.carried.at("mid")-4)<eps,
           "releasing a contact lost its common supply");
    for(int i=0;i<3;++i){
        auto hand=split.byHand.totals.at({i,"mid"}).sent;
        ensure(hand==0||split.rate(p,i,"mid")==0,"shared inventory escaped isolation");
        ensure(abs(hand+split.rate(p,i,"mid")-4*split.load[i])<eps&&
               abs(hand-split.rate(p,i+3,"mid")-3)<eps,"released an endpoint only on one side");
    }
    for(int mask=0;mask<8;++mask){
        Partition edit;
        edit.partial=true;
        for(int i=0;i<3;++i)if(mask&(1<<i))edit.sites[{"unpair:mid",i,i+3}]=1;
        Netlist subset(p,edit);
        ensure(abs(subset.carried.at("mid")-1-3*popcount(unsigned(mask)))<eps,
               "a paired subset lost its fallback belt volume");
        for(int i=0;i<3;++i)ensure((subset.byHand.totals.at({i,"mid"}).sent==0)==bool(mask&(1<<i)),
                                  "a partial unpair changed another contact");
    }
    // Give one customer headroom. The uniform split is no longer safe,
    // but two dedicated direct producers remain physically realizable.
    ir["modules"][2]["cycle"]=.375;
    ir["signals"]="strong";ir["regulation"]="quota";
    test::Physical guarded(ir);
    Hardware kit(guarded.hardware,guarded.ir);
    Problem limited(guarded.ir,kit);
    Partition origin;
    origin.partial=true;
    Netlist initial(limited,origin);
    ensure(limited.competingDraw("mid")&&initial.byHand.totals.empty()&&initial.dedicated.size()==1,
           "competition did not leave an independent dedicated choice");
    origin.sites=initial.dedicated;
    Netlist contracted(limited,origin);
    ensure(contracted.rows.front().edges.size()==2&&abs(contracted.carried.at("mid")-4)<eps,
           "competition suppressed a feasible dedicated subset");
    for(auto& row:contracted.rows)for(auto& f:row.edges)
        ensure(contracted.rate(limited,f.from,f.key)==0,"a competing withdrawal can bypass control");
    // One shared station and one initially belt-only peer. A direct
    // withdrawal of 3 and an independent belt delivery of 4 both fit.
    ir["modules"][0].update(J{{"count",2},{"crafts",1.75}});
    ir["modules"][1].update(J{{"count",1},{"crafts",1.}});
    ir["modules"][2]["ports"][0]["amount"]=4;
    ir["nets"]["feed"]=item(1.75);ir["nets"]["first"]=item(0,1);
    ir["modules"][2]["cycle"]=.75;
    test::Physical spare(ir);
    Hardware shw(spare.hardware,spare.ir);
    Problem extra(spare.ir,shw);
    Partition free;
    free.partial=true;
    // Only the first recipient is paired in this row family.
    free.released.insert(3);
    free.sites=Netlist(extra,free).compact;
    Netlist separate(extra,free);
    ensure(!free.sites.empty()&&separate.load.at(0)==.75&&separate.load.at(1)==1&&
           separate.rate(extra,0,"mid")==0&&separate.rate(extra,1,"mid")==4,
           "spare capacity in the belt-only row was not reachable");
    cout<<"shared output vertices="<<checked<<" exposed=3->1 direct=3 verified\n";
}

// One terminal on the trunk has no pickup arm. Its demand is real,
// unlike unused capacity on a through line.
void residualOrder(const J& hardware){
    for(int tail:{1,2}){
        auto ir=smallPlant(hardware);
        ir["signals"]="strong";ir["regulation"]="quota";
        ir["nets"]={{"feed",item(1)},{"mid",item(0,tail)},{"part",item(0,1)}};
        auto source=smallRow("src","feed","mid");
        source["ports"][1]["amount"]=1+tail;
        ir["modules"]={source,smallRow("dst","mid","part")};
        test::Physical fixture(ir);
        Hardware hw(fixture.hardware,fixture.ir);
        Problem p(fixture.ir,hw);
        Arrangement d;
        d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
        d.variant=0;d.effort=5;
        Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
        d.floor={52,30,{}};
        for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{7+19*i,15},0});
        mt19937 rng(0);
        d.plan(m,rng,0);
        Trial trial;
        d.prepare(m,trial,1);
        auto& s=trial.s;
        auto line=ranges::find(s.circuits,"mid",&Circuit::key);
        ensure(line!=s.circuits.end()&&!line->through&&line->output==tail,"missing residual demand");
        auto plan=withdrawalPlan(p,s,*line);
        auto order=line->tracks;
        ensure(plan.legs().empty()&&plan.balanced(order,{{order.back()}})==(tail==1),
               "outlet promoted to an ordinary station or assigned the wrong share");
        auto tree=proposeBranches(p,s,0,true,"mid");
        ensure(!tree.empty(),"missing takeoff before final outlet");
        auto x=fixture.replay(d.withBranch(m,tree,rng).decisions());
        auto& paths=x.layout.at("paths");
        auto path=ranges::find_if(paths,[](const auto& t){return t.at("key")=="mid";});
        ensure(path!=paths.end()&&path->at("branches").size()==1,"missing physical takeoff");
        auto& branch=path->at("branches").front();
        ensure(branch.at("incoming")==tail+1&&branch.at("rate")==1&&branch.at("onward")==tail&&
               branch.value("balanced",false)==(tail==1),"unbalanced delivery ledger");
        auto& ports=x.layout.at("ports");
        auto outlet=ranges::find_if(ports,[](const auto& t){return t.at("item")=="mid";});
        ensure(outlet!=ports.end()&&outlet->at("role")=="output"&&outlet->at("required_rate")==tail&&
               !outlet->contains("continuation")&&stoi(str(outlet->at("entity_id")))==path->at("assets").back(),
               "stream failed to reach the boundary order");
        auto shares=x.layout.value("feed_shares",J::array());
        if(tail==1){
            ensure(shares.empty(),"symmetric residual has a redundant share meter");
            auto bp=J::parse(decode(x.code.substr(1))).at("blueprint");
            auto audit=[&]{signals::assess(fixture.ir,x.layout,bp.at("entities"),bp.value("wires",J::array()));};
            audit();
            (*outlet)["required_rate"]=2;
            bool rejected=false;
            try{audit();}catch(const invalid_argument&){rejected=true;}
            ensure(rejected,"a changed outlet rate silently invalidated the physical split");
        }else ensure(shares.size()==1&&shares[0].at("part")==1&&shares[0].at("total")==3,
                     "asymmetric residual missing the internal withdrawal quota");
    }
}

// D3 observes two installed decisions through the same clock and the
// compiler's real timing graph. The interventions are outside selection.
void serviceWindows(string label,const Result& result,const assessment::timing::Observations& observed){
    using namespace assessment::timing;
    ensure(observed.completed.size()==1,"no complete delivery observation");
    const auto& [plant,evidence]=observed.completed.front();
    ensure(evidence==result.summary.at("delivery_timing"),"independent replay changed the timing model");
    auto& signals=result.summary.at("signals").at("audit");
    ensure(signals.at("quota_targets")==plant.tasks.size()&&
           signals.at("clocks")==ranges::count_if(plant.tasks,[](auto& t){return t.clocked;}),
           "physical completion controls differ from the event model");
    map<string,double> orders;
    for(auto& s:plant.stops)for(auto& tap:s.take)if(tap.external())orders[s.key]+=tap.rate;
    ensure(orders.size()==plant.tasks.size(),"D3 requires distinct final products");
    auto blocked=orders.begin()->first;
    vector<pair<double,double>> phases{{300,1},{420,1},{540,2./3},{840,1},{960,1},{1080,1}};
    vector<set<string>> gates(phases.size());
    gates[3].insert(blocked);
    auto trace=plant.run(phases,Window{}.events,{},gates);
    ensure(!trace.truncated&&trace.events<=Window{}.events,"D3 event window was cut short");
    J log={{"layout",label},{"events",trace.events},{"blocked",blocked},{"signals",signals}};
    Frame before;
    before.started.resize(plant.tasks.size());
    before.finished.resize(plant.tasks.size());
    auto get=[](const auto& m,const string& k){return m.contains(k)?m.at(k):0.;};
    auto stock=[&](const Frame& f,const string& k){
        return get(f.in_machine,k)+get(f.on_belt,k)+get(f.in_hand,k)+get(f.stored,k);
    };
    for(size_t i=0;i<trace.samples.size();++i){
        auto& after=trace.samples[i];
        double dt=after.at-before.at;
        map<string,double> produced,planned,net=after.supplied;
        for(size_t j=0;j<plant.tasks.size();++j){
            auto& task=plant.tasks[j];
            for(auto& [k,q]:task.inputs)net[k]-=after.started[j]*q;
            for(auto& [k,q]:task.outputs){
                net[k]+=after.finished[j]*q;
                produced[k]+=(after.finished[j]-before.finished[j])*q;
                planned[k]+=task.rate*dt*q;
            }
        }
        for(auto& [k,q]:after.delivered)net[k]-=q;
        for(auto& [k,q]:net)ensure(abs(q-stock(after,k))<1.e-8,"inventory mismatch at D3 boundary");
        J window={{"until",after.at},{"supply",phases[i].second}};
        for(auto& [k,rate]:orders){
            auto& service=trace.service.at(i).at(k);
            double delivery=get(after.delivered,k)-get(before.delivered,k);
            double error=produced[k]-planned[k];
            ensure(error<=1+1.e-8,"completion limit exceeded by more than the boundary cycle");
            if(i==3&&k==blocked)ensure(!delivery&&service.gap==dt&&produced[k]<planned[k],
                                        "blocked outlet did not apply backpressure");
            if(i==5)ensure(delivery>0,"target failed to restart");
            window["goals"][k]={{"order",dt*rate},{"delivered",delivery},{"stock_delta",stock(after,k)-stock(before,k)},
                {"first",service.first<0?J(nullptr):J(service.first-before.at)},{"longest_gap",service.gap},
                {"completed",produced[k]},{"completion_minus_plan",error}};
        }
        log["windows"].push_back(move(window));
        before=after;
    }
    cout<<"D3 "<<log.dump()<<'\n';
}

void branchWitness(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["signals"]="strong";ir["regulation"]="quota";
    Ids demand{2,1,2,1};
    ir["nets"]["feed"]=item(accumulate(demand.begin(),demand.end(),0));
    for(int i=0;i<int(demand.size());++i){
        auto name="part"+to_string(i);
        ir["modules"].push_back(smallRow(name,"feed",name.c_str(),demand[i]));
        ir["nets"][name]=item(0,1);
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    sharedService(hw);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=p.limit;d.effort=5;d.variant=1;
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    d.floor.width=60;d.floor.height=28;
    for(int i=0;i<4;++i)d.floor.poses.push_back({{7+12*i,15},0});
    mt19937 rng(0);
    SupplyChoices choices{ir.at("optimization").at("passes").get<size_t>()-1};
    d.plan(m,rng,0,&choices);
    Trial trial;
    d.prepare(m,trial,1);
    auto& s=trial.s;
    auto it=ranges::find(s.circuits,"feed",&Circuit::key);
    ensure(it!=s.circuits.end(),"no feed circuit");
    int ci=int(it-s.circuits.begin());
    stationCoverage(m,d,trial,ci,move(choices));
    auto domain=proposeBranches(p,s,0,true);
    auto& order=it->tracks;
    Ids load(s.tracks.size());
    for(int id:order)load[id]=int(-s.tracks[id].rate());
    auto candidates=reference::trees(order,load);
    auto selected=ranges::find_if(candidates,[](auto& tree){return tree.equal&&tree.cuts.size()==1;});
    ensure(selected!=candidates.end(),"the reference order has no balanced fork");
    const auto& leaf=selected->cuts.front();
    auto plan=withdrawalPlan(p,s,*it);
    ensure(plan.equalCuts(order,selected->cuts),"exact branch rejected at the supply boundary");
    ensure(!domain.balanced.empty(),"physical generator missed an admissible balanced root");
    size_t proposed=domain.balanced.size();
    auto parent=d.decisions();
    assessment::timing::Observations serialEvents,splitEvents;
    auto serial=fixture.replay(parent,&serialEvents);
    measure("feed serial",serial);
    auto child=d.withBranch(m,domain,rng);
    ensure(d.decisions()==parent&&child.supplyForks.size()==1,"branch edited the serial parent");
    auto out=fixture.replay(child.decisions(),&splitEvents);
    ensure(out.design.at("production")==serial.design.at("production")&&out.code!=serial.code&&
           out.metrics.at("topology").at("takeoffs")>serial.metrics.at("topology").at("takeoffs"),
           "service comparison changed the contract or lost its branch");
    serviceWindows("serial",serial,serialEvents);
    serviceWindows("split",out,splitEvents);
    // An independent control pair has spare production capacity. Keep
    // the original rate, layouts and the free search case unchanged.
    auto active=ir;
    for(auto& row:active.at("modules"))row["cycle"]=.6;
    test::Physical paced(active);
    for(auto& design:{parent,child.decisions()}){
        assessment::timing::Observations events;
        auto result=paced.replay(design,&events);
        ensure(result.summary.at("signals").at("audit").at("clocks")==demand.size(),
               "spare capacity escaped completion metering");
        serviceWindows(design==parent?"metered serial":"metered split",result,events);
    }
    ensure(ranges::any_of(out.layout.at("paths"),[](const J& path){
        if(path.at("key")!="feed"||!path.contains("branches")||path.at("branches").size()!=1)return false;
        auto& root=path.at("branches")[0];
        return root.value("balanced",false)&&root.at("rate")==3&&root.at("onward")==3;
    }),"physical verifier lost the reference split");
    cout<<"balanced domain="<<proposed<<" verified root, stations per takeoff="<<leaf.size()<<'\n';
    measure("feed split",out);
    contactAccounting(p,m,child);
    auto context=make_shared<const BoundaryContext>(d,installedDependencies(m,s,{}),1,0);
    JointNeighborhood neighborhood(m,context,&s,{"feed"},ir.at("optimization").at("samples"));
    auto cursor=neighborhood.lift({{context,{0}},{1,0}});
    ensure(cursor&&!cursor->done(),"no joint branch at moved pose");
    auto motion=cursor->take();
    ensure(motion.reconnect->branches==set<string>{"feed"}&&!cursor->done(),"lost the parallel serial proposal");
    auto alternate=cursor->take();
    ensure(alternate.reconnect->branches.empty()&&cursor->done(),"branch replaced the shared traversal");
    auto moved=motion.apply();
    ensure(moved.chains.empty()&&moved.supplyForks.empty()&&moved.floor.poses[0].pos.x==8,
           "carried an installed tree across a pose change");
    moved.plan(m,rng,0);
    Trial at;
    moved.prepare(m,at,2);
    auto trees=BranchProduct::propose(p,at.s,0,true,motion.reconnect->branches);
    ensure(!trees.axes.front().domain.balanced.empty(),"new poses did not reopen the balanced cut");
    auto rebuilt=moved.withBranch(m,trees,rng);
    ensure(!rebuilt.supplyForks.empty()&&d.decisions()==parent,"motion replaced original tree");
    measure("feed joint",fixture.replay(rebuilt.decisions()));

    // Ordinary search owns its own floor. Its archive cannot be counted
    // as proposals at the fixed positions in the conditional experiment.
    freePlacement("feed free",ir);
}

// Exhaust only this small independent rectangle. Compare final occupied
// cells, with no assumptions about the order of rotation or translation.
void rigidProduct(const Mapping& m,Arrangement d){
    auto& f=d.floor;
    ensure(m.banks.size()==2,"rigid product needs two banks");
    f.width=m.banks[0].size.x+m.banks[1].size.x+1;
    f.height=max(m.banks[0].size.y,m.banks[1].size.y)+1;
    f.poses={{{0,0},0},{{m.banks[0].size.x+1,0},0}};
    auto base=make_shared<const BoundaryContext>(d,m.dependencies(),1,0);
    auto key=[](const Pose& a,const Pose& b){return array<int,6>{a.pos.x,a.pos.y,a.turn,b.pos.x,b.pos.y,b.turn};};
    set<array<int,6>> expected,found;
    BankCells fixed(m,f);
    vector<vector<Pose>> poses(2);
    for(int i:{0,1})for(int r=0;r<4;++r){
        auto box=m.banks[i].box(r);
        for(int x=0;x+box.x<=f.width;++x)for(int y=0;y+box.y<=f.height;++y)
            poses[i].push_back({{x,y},r});
    }
    for(auto a:poses[0]){
        set<Point> cells;
        for(auto p:fixed.cells[0])cells.insert(m.banks[0].position(a,p));
        for(auto b:poses[1]){
            if(key(a,b)==key(f.poses[0],f.poses[1]))continue;
            if(ranges::none_of(fixed.cells[1],[&](auto p){return cells.contains(m.banks[1].position(b,p));}))
                expected.insert(key(a,b));
        }
    }
    JointNeighborhood root(m,base,nullptr,{},2);
    BoundaryQueue queue;
    JointNeighborhood::Work work;
    size_t page=64;
    queue.generate(root,page,8,work,true);
    ensure(!queue.domains.empty()&&!queue.domains.front().shell,"eager or missing wider placement search");
    size_t revisits=0;
    while(queue.pendingJoint()||!queue.domains.empty()){
        size_t tick=1;
        queue.expandPose([&](const Arrangement&)->const Mapping&{return m;},tick,2,work);
        if(!queue.readyJoint(tick))continue;
        auto step=queue.takeJoint(tick);
        auto plan=step.apply();
        auto& u=plan.floor.poses;
        if(!step.reconnect->revisit)found.insert(key(u[0],u[1]));
        else ++revisits;
        ensure(expected.contains(key(u[0],u[1])),"joint cursor moved through a solid footprint");
    }
    ensure(found==expected&&work.shellPoses>0&&revisits>=3*expected.size(),
           "a successful center lost a pose or its independent tree choices");
    cout<<"fixed poses="<<found.size()<<" wider="<<work.shellPoses<<" reconnect="<<revisits<<'\n';
}

// Four intents at the same new poses. The two-tree installation has to
// pass the physical binder and replay together, including both contracts.
void simultaneousBranches(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["signals"]="strong";ir["regulation"]="quota";
    const set<string> inputs{"left","right"};
    for(auto& key:inputs)ir["nets"][key]=item(2);
    for(int i=0;i<2;++i){
        auto product="pair"+to_string(i);
        ir["nets"][product]=item(0,1);
        auto row=smallRow(product,"left",product.c_str());
        row["ports"].push_back(pin("right",-1));
        ir["modules"].push_back(row);
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=p.limit;d.effort=5;d.variant=1;
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    rigidProduct(m,d);
    d.floor={48,36,{}};
    for(int i=0;i<2;++i)d.floor.poses.push_back({{15+12*i,10+12*i},0});
    mt19937 rng(0);
    d.plan(m,rng,0);
    Trial parent;
    d.prepare(m,parent,1);
    auto base=make_shared<const BoundaryContext>(d,installedDependencies(m,parent.s,{}),1,0);
    JointNeighborhood neighborhood(m,base,&parent.s,inputs,2);
    size_t work=1u<<exactStops;
    BoundaryQueue queue;
    JointNeighborhood::Work totals;
    ensure(queue.generate(neighborhood,work,8,totals)>0,"no multi-material move");
    ensure(accumulate(totals.spent.begin(),totals.spent.end(),work)==(1u<<exactStops),"unaccounted proposal work");
    auto original=queue.joint.front();
    auto choices=original;
    set<set<string>> seen;
    auto both=queue.takeJoint(work);
    ensure(both.reconnect->branches==inputs,"shared conflict did not reopen the two trees together");
    while(!choices.done()){
        auto step=choices.take();
        ensure(seen.insert(step.reconnect->branches).second,"repeated branch mask");
    }
    ensure(seen.size()==4&&seen.contains({})&&seen.contains({"left"})&&seen.contains({"right"}),
           "one requested tree excluded the other");
    // The same two-axis product at several poses. Every early diagonal
    // must include both new poses and alternatives of older ones.
    BoundaryQueue diagonal;
    for(int i=0;i<5;++i){
        auto cursor=original;
        cursor.pose.relief=i;
        diagonal.joint.push_back(move(cursor));
    }
    auto guided=diagonal;
    auto origin=guided.takeJoint(work);
    auto newPose=guided.redirect(origin.state,*inputs.begin());
    auto newTree=guided.redirect(origin.state,*inputs.begin());
    ensure(newPose&&newPose->relief==1&&!newPose->reconnect->revisit&&newPose->reconnect->branches==inputs&&
           newTree&&newTree->relief==0&&newTree->reconnect->revisit&&newTree->reconnect->branches!=inputs,
           "directed repair blocked either a new pose or a new connection");
    size_t credits=15;
    vector<int> prefix;
    set<pair<int,set<string>>> reached;
    while(diagonal.readyJoint(credits)){
        auto step=diagonal.takeJoint(credits);
        prefix.push_back(step.relief);
        ensure(reached.emplace(step.relief,step.reconnect->branches).second,"duplicate diagonal");
    }
    ensure(credits==0&&diagonal.empty()&&reached.size()==20&&
           ranges::equal(prefix|views::take(6),array{0,1,0,2,1,0}),"lost a joint axis or overcharged a first choice");
    cout<<"joint diagonals="<<reached.size()<<" first=5 revisits=15\n";
    auto moved=both.apply();
    moved.plan(m,rng,0);
    Trial at;
    moved.prepare(m,at,2);
    auto trees=BranchProduct::propose(p,at.s,0,true,both.reconnect->branches);
    ensure(trees.axes.size()==2,"missing physical branch axis");
    auto first=moved.withBranch(m,trees,rng);
    ensure(first.supplyForks.size()==2&&!trees.empty(),"joint request silently lost a branch");
    // Force the first two footprints to overlap. The second combination
    // changes just one axis, and retains the other tree without rerolling.
    auto conflict=trees;
    conflict.first=true;
    auto& edits=conflict.axes[0].visited;
    auto obstructed=edits.front();
    obstructed.sites.begin()->second.trunk=conflict.axes[1].visited.front().sites.begin()->second.trunk;
    edits.insert(edits.begin(),move(obstructed));
    auto collision=moved.withBranch(m,conflict,rng);
    bool blocked=false;
    try{
        Trial test;
        collision.prepare(m,test,3);
        Board board(p,test.s);
        ExitConflicts exits;
        collision.reserve(p,test.s,board,exits);
    }catch(const Blocked& e){blocked=string_view(e.what())=="splitter footprint";}
    ensure(blocked&&!conflict.empty(),"a failed combination retired the material product");
    auto retried=moved.withBranch(m,conflict,rng);
    ensure(retried.decisions()==first.decisions(),"retry changed the other material's choice");
    auto installed=fixture.replay(retried.decisions());
    set<string> actual;
    for(auto& path:installed.layout.at("paths"))
        if(path.contains("branches")&&!path.at("branches").empty())actual.insert(path.at("key").get<string>());
    ensure(actual==inputs,"joint trees did not survive physical replay");
    auto second=moved.withBranch(m,trees,rng);
    auto third=moved.withBranch(m,trees,rng);
    ensure(second.supplyForks.size()==2&&third.supplyForks.size()==2&&
           trees.axes[0].visited.size()==2&&trees.axes[1].visited.size()==2&&
           moved.supplyForks.empty()&&d.decisions()==base->parent.decisions(),
           "site alternatives lost or mutated the parent");
    measure("two branch inputs",installed);
}

// Section 7 of the model report. Each independent pair has two pins
// and carries two units, so the placement span is exactly its transport
// work here. B also sends one unit to C. This identity is fixture-local.
void coupledPlacement(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["signals"]="strong";ir["regulation"]="quota";
    ir["nets"]={{"feed",item(2)},{"mid",item()},{"b",item()},{"e",item(0,1)},{"c",item(0,1)}};
    for(auto name:{"A","D"}){
        auto row=smallRow(name,"feed","mid");
        row["ports"][1]["amount"]=2;
        ir["modules"].push_back(row);
    }
    ir["modules"].push_back(smallRow("B","mid","b",2));
    ir["modules"].push_back(smallRow("E","mid","e",2));
    ir["modules"].push_back(smallRow("C","b","c"));
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
    Mapping base(p,d.depth,d.opposed,d.gap,d.partition);
    size_t width=ir.at("optimization").at("samples");
    auto targets=DeliverySpace::expose(base,d.partition,width);
    ensure(targets.size()==1&&targets.at("mid").size()==2,"supplier labels escaped the partition");
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    auto space=DeliverySpace::build(m,targets,width,true);
    auto& domain=space.supports.at("mid");
    vector<int> machine;
    for(auto& bank:m.banks){
        ensure(bank.devices.size()==1,"expected one machine per bank");
        machine.push_back(bank.devices.front().first);
    }
    Ids x{0,11,2,5,13};
    auto position=[&](const DeliverySpace::Pin& pin){return Point{x.at(machine.at(pin.bank)),0};};
    auto work=[&](int b,int index){
        x[2]=b;
        auto choices=domain.ranked(position);
        ensure(choices.size()==2,"discarded an interchangeable supplier");
        ranges::sort(choices,{},[](auto& option){return option.second;});
        return choices.at(index).first+x[4]-b;
    };
    int left=work(2,0)<work(2,1)?0:1;
    ensure(work(2,left)==27&&work(9,left)==34&&work(2,1-left)==39&&work(9,1-left)==18,
           "joint movement counterexample changed");
    InternalStations first;
    for(int b:{2,5,9}){
        x[2]=b;
        InternalStations best;
        int score=space.evaluate(position,&best)+x[4]-b;
        ensure(score==min(b+25,45-3*b),"placement did not compare complete supports");
        if(b==2)first=best;
        if(b==9)ensure(first!=best,"supply was fixed before moving B");
        if(b==5)continue;
        // Place each actual port on the same line at a legal spacing.
        // Vary the common bank orientation as well as B's location.
        d.floor={128,48,{}};
        for(int i=0;i<int(m.banks.size());++i){
            auto& bank=m.banks[i];
            Pose pose{{10+8*x[machine[i]],20},(i+b)%4};
            for(auto& t:bank.tracks)if(t.key=="mid")
                pose.pos=pose.pos-bank.position({{},pose.turn,{}},t.taps.front().p);
            d.floor.poses.push_back(pose);
        }
        d.internal=space.resolve(d.floor);
        ensure(d.internal==best,"bound port rotation disagreed with abstract cost");
        mt19937 rng(0);
        SupplyChoices alternatives{width};
        d.plan(m,rng,0,&alternatives);
        Trial trial;
        d.prepare(m,trial,1);
        auto context=make_shared<const BoundaryContext>(d,installedDependencies(m,trial.s,{}),1,0);
        if(b==2){
            JointNeighborhood neighborhood(m,context,&trial.s,{"mid"},width);
            int id=int(ranges::find(machine,2)-machine.begin());
            auto& banks=neighborhood.materials.at("mid")->banks;
            JointNeighborhood::Page page{neighborhood};
            auto translated=[&](int x,int turn,int offset){
                RegionMove proposal{{context,set<int>(banks.begin(),banks.end())},{}};
                for(int i:banks){
                    auto pose=d.floor.poses.at(i);
                    pose.pos.x+=x+(i==id?offset:0);
                    if(i==id)pose.turn=(pose.turn+turn)%4;
                    proposal.targets.emplace(i,pose);
                }
                auto cached=neighborhood.lift(proposal,{"mid"},&page);
                JointNeighborhood::Page fresh{neighborhood};
                auto exact=neighborhood.lift(proposal,{"mid"},&fresh);
                ensure(exact&&cached&&cached->cuts.front().values==exact->cuts.front().values&&
                       cached->pose.reconnect->transportLower==exact->pose.reconnect->transportLower&&
                       page.change==fresh.change,"conditional factor lost a price or assignment");
            };
            translated(0,0,0);translated(1,0,0);
            translated(1,1,0);translated(1,0,1);
            ensure(page.queries==4&&page.hits==1,"used a load total instead of the complete material boundary");
            size_t workLeft=1u<<exactStops;
            auto motions=neighborhood.moves(workLeft);
            auto destination=d.floor.poses.at(id);
            destination.pos.x+=8*(9-b);
            auto remote=ranges::find_if(motions,[&](auto& step){
                return step.pose.state.section.banks==set<int>{id}&&step.pose.at(id)==destination;
            });
            ensure(remote!=motions.end(),"dependency search never generated the remote pose");
            ensure(remote->pose.reconnect->transportLower.at("mid")>0,
                   "internal work was not evaluated at the new pose");
            auto isolated=remote->pose;
            isolated.reconnect.reset();
            auto preferred=remote->take();
            auto moved=preferred.apply();
            ensure(moved.internal==space.resolve(moved.floor)&&moved.internal!=first,
                   "reused old assignment at new pose");
            set<pair<InternalStations,set<string>>> options{{moved.internal,preferred.reconnect->branches}};
            while(!remote->done()){
                auto step=remote->take();
                ensure(options.emplace(step.apply().internal,step.reconnect->branches).second,"duplicate joint intent");
            }
            ensure(options.size()==6&&options.contains({first,{"mid"}})&&options.contains({{},{}})&&
                   context->parent.internal==first&&isolated.apply().internal==first,
                   "joint search discarded shared or more expensive sibling");
            int other=int(ranges::find(machine,3)-machine.begin());
            ensure(ranges::any_of(motions,[&](auto& choices){
                if(!choices.pose.targets.contains(id)||!choices.pose.targets.contains(other))return false;
                return choices.take().apply().internal!=first;
            }),"a station exchange required a successful one-bank move first");
        }
        StationSearch walk(m,context,alternatives,{},"");
        auto changed=[&](auto& axis){return axis.key=="mid"&&axis.circuit<0;};
        auto next=ranges::find_if(walk.axes,changed);
        ensure(next!=walk.axes.end()&&!next->values.empty()&&next->values.front().groups!=best.at("mid"),
               "initial placement closed an unvisited supply option");
        StationSearch after(m,context,move(alternatives),{},"",walk.allocations);
        ensure(ranges::none_of(after.axes,changed),"cut cursor reopened its own prefix");
    }
    cout<<"coupled move (2,9) fixed=27,34 swapped=39,18 joint=27,18\n";
}

// The original two structural witnesses cannot include all six matchings.
// Keep the same domain and the same proposal width while moving the ports.
void poseAssignment(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["nets"]={{"feed",item(3)},{"mid",item()},{"end",item(0,3)}};
    for(int i=0;i<3;++i){
        ir["modules"].push_back(smallRow("src"+to_string(i),"feed","mid"));
        ir["modules"].push_back(smallRow("dst"+to_string(i),"mid","end"));
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    auto space=DeliverySpace::propose(m,{},2,true,{"mid"});
    auto& domain=space.supports.at("mid");
    ensure(domain.witnesses.size()==2&&domain.supply.size()==3&&domain.demand.size()==3,
           "unexpected three-by-three station domain");
    auto& a=domain.allocation;
    set<Ids> winners;
    Ids x{0,10,20};
    do{
        map<int,Point> ports;
        for(int i=0;i<3;++i){
            ports.emplace(domain.supply[i].front().bank,Point{10*i,0});
            ports.emplace(domain.demand[i].front().bank,Point{x[i],5});
        }
        auto locate=[&](const DeliverySpace::Pin& pin){return ports.at(pin.bank);};
        auto offers=domain.ranked(locate);
        ensure(offers.size()==2,"location-dependent search changed the width");
        int optimum=INT_MAX;
        Ids permutation{0,1,2},wanted;
        do{
            int span=0;
            for(int i=0;i<3;++i)span+=2*(abs(10*i-x[permutation[i]])+5);
            if(span<optimum){optimum=span;wanted=permutation;}
        }while(next_permutation(permutation.begin(),permutation.end()));
        InternalStations chosen;
        ensure(space.evaluate(locate)==optimum&&space.evaluate(locate,&chosen)==optimum&&offers.front().second==wanted&&
               chosen.at("mid")==membership(SupplyPlan::groups(a.bind(wanted))),
               "an unpriced page excluded the nearest feasible matching");
        winners.insert(wanted);
    }while(next_permutation(x.begin(),x.end()));
    ensure(winners.size()==6,"pose search lost an assignment");
    // Neither coordinate order is optimal in two dimensions. The bind
    // pass must still be able to improve a priced positional proposal.
    map<int,Point> ports;
    Point from[]={{0,5},{6,10},{12,0}},to[]={{1,20},{5,2},{9,11}};
    for(int i=0;i<3;++i){
        ports[domain.supply[i].front().bank]=from[i];
        ports[domain.demand[i].front().bank]=to[i];
    }
    auto locate=[&](const DeliverySpace::Pin& pin){return ports.at(pin.bank);};
    InternalStations chosen;
    int estimated=space.evaluate(locate),bound=space.evaluate(locate,&chosen);
    ensure(bound==58&&estimated>=bound&&chosen.at("mid")==domain.groups({0,2,1}),
           "final assignment froze an axis projection");
    cout<<"two-dimensional estimate="<<estimated<<" bound="<<bound<<'\n';
    // A layout with three nearest pairs and a directed second choice.
    // The second-best *individual* contact of each row closes one ring.
    SupplyGroups alternative;
    auto closest=deliveryGroups({0,1,2,3,4,5},[](int id){return id<3?1.:-1.;},
        [](int i,int j){return (j-i)%3;},0.,&alternative);
    ensure(membership(closest)==SupplyGroups{{0,3},{1,4},{2,5}}&&
           membership(alternative)==SupplyGroups{{0,4},{1,5},{2,3}},
           "residual circuit was not projected onto independent stations");
    cout<<"conditional matching width=2 optimal="<<winners.size()<<"/6\n";
    // At just one pose, the priced page can contain only two of the
    // fifteen independent partitions. The same physical parent must keep
    // all remaining two-group or three-group possibilities reachable.
    d.floor={90,32,{}};d.effort=5;
    for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{7+12*i,15},0});
    mt19937 rng(0);
    SupplyChoices choices{2};
    d.plan(m,rng,0,&choices);
    Trial trial;
    d.prepare(m,trial,1);
    auto context=make_shared<const BoundaryContext>(d,installedDependencies(m,trial.s,{}),1,0);
    // Isolate membership from the (separately tested) order product.
    choices.orders.clear();
    choices.cursors.clear();
    // Hold pure dispatch fixed while checking the original 16 internal
    // assignments. Its independent dimension is exercised in jointAllocations.
    StationSearch walk(m,context,move(choices),{},"mid",{"end"});
    auto axis=ranges::find_if(walk.axes,[](auto& v){return v.key=="mid"&&v.partitions.has_value();});
    ensure(axis!=walk.axes.end(),"no cursor for the fixed-pose supply alternatives");
    SupplyGroups installed;
    for(auto& c:trial.s.circuits)if(c.key=="mid")installed.push_back(c.tracks);
    set<SupplyGroups> reachable;
    reachable.insert(membership(installed));
    auto upfront=axis->values.size();
    size_t pages=0;
    bool replayed=false;
    while(!walk.search.pending.empty()){
        ensure(++pages<4096,"whole-station cursor stalled");
        size_t credits=1;
        if(!walk.advance(credits))continue;
        auto next=walk.ready->apply(m);
        walk.ready.reset();
        auto& groups=next.internal.at("mid");
        ensure(reachable.insert(groups).second,"duplicate priced or resumed group");
        next.plan(m,rng,0,nullptr,&d);
        Trial check;
        next.prepare(m,check,1);
        SupplyGroups actual;
        for(auto& c:check.s.circuits)if(c.key=="mid")actual.push_back(c.tracks);
        ensure(membership(actual)==groups,"resumed assignment changed during installation");
        if(!replayed&&axis->values.size()>upfront){
            measure("resumed allocation",fixture.replay(next.decisions()));
            replayed=true;
        }
    }
    ensure(reachable.size()==16&&replayed,"the first supply page fixed the station membership");
    cout<<"one fixed pose: initial cuts="<<upfront<<" reachable including parent="<<reachable.size()<<'\n';
}

void jointAllocations(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["nets"]={{"feed",item(2)},{"first",item()},{"second",item()},{"end",item(0,2)}};
    for(int i=0;i<2;++i){
        ir["modules"].push_back(smallRow("in"+to_string(i),"feed","first"));
        ir["modules"].push_back(smallRow("pass"+to_string(i),"first","second"));
        ir["modules"].push_back(smallRow("out"+to_string(i),"second","end"));
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    d.floor={90,32,{}};d.effort=5;
    for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{7+12*i,15},0});
    // Discard the entire traversal. Even without a successfully installed
    // prefix, each of these two materials admits two pairings and a trunk.
    SupplyChoices choices{1};
    d.bind(m,&choices);
    ensure(choices.partitions.size()==3&&choices.partitions.contains("end")&&d.chains.empty(),
           "allocation still requires a scheduled trunk or lost the outlet axis");
    auto context=make_shared<const BoundaryContext>(d,m.dependencies(),1,0);
    StationSearch walk(m,context,choices,{},"");
    {
        // The first cursor can spend many steps proving a negative. The
        // other material's common trunk takes exactly one step per pin.
        StationSearch busy(m,context,move(choices),{},"",{"end"});
        ensure(busy.axes.size()==2,"missing independent allocation axes");
        for(auto& a:busy.axes){
            a.values.clear();
            a.partitions->skip.clear();
            a.partitions->includeCommon=true;
        }
        vector<StationPartitions::Station> rows;
        for(int i=0;i<12;++i)rows.push_back({i,i<6?1.:-1.});
        busy.axes.front().partitions.emplace(move(rows),eps);
        size_t quick=busy.axes.back().partitions->pins.size();
        for(size_t i=0;i<2*quick&&!busy.ready;++i){
            size_t credit=1;
            busy.advance(credit);
        }
        ensure(busy.ready&&busy.ready->edits.front().key==busy.axes.back().key&&
               busy.axes.front().partitions->depth==quick,"unfinished material monopolized the prefix budget");
    }
    set<InternalStations> visited;
    int pages=0,singles=0,combined=0;
    map<size_t,int> dispatch;
    bool installed=false;
    while(!walk.search.pending.empty()){
        ensure(++pages<1024,"joint allocation cursor stalled");
        size_t work=1;
        if(!walk.advance(work))continue;
        auto next=walk.ready->apply(m);
        walk.ready.reset();
        ensure(visited.insert(next.internal).second,"joint allocation repeated a prefix");
        bool exports=next.internal.contains("end");
        if(exports)++dispatch[next.internal.at("end").size()];
        if(next.internal.size()<2){
            if(!exports)++singles;
            continue; // treat every single edit as unsuccessful
        }
        auto s=next.bind(m);
        for(auto& [key,groups]:next.internal){
            SupplyGroups actual;
            for(auto& c:s.circuits)if(c.key==key)actual.push_back(c.tracks);
            ensure(membership(actual)==groups,"joint binding lost a material");
        }
        if(!installed&&!exports&&ranges::all_of(next.internal,[](auto& v){return v.second.size()==2;})){
            mt19937 rng(0);
            next.plan(m,rng,0);
            measure("combined allocation",fixture.replay(next.decisions()));
            installed=true;
        }
        if(!exports)++combined;
    }
    ensure(singles==6&&combined==9&&installed,"individually blocked prefixes concealed joint cuts");
    // Each internal axis has three explicit choices plus its parent.
    // The output axis can be a shared trunk or two independent outlets.
    ensure(dispatch==map<size_t,int>{{1,16},{2,16}}&&visited.size()==4*4*3-1,
           "the outlet count was fixed before the two internal assignments");
    cout<<"joint allocations without an installed prefix="<<combined<<"/9\n";
}

// Either consumer can be fed directly from outside. Moving a parent
// that had selected one cut must also permit exchanging or releasing it.
void movedInlet(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["nets"]={{"feed",item(1)},{"mid",item(1)},{"end",item(0,2)}};
    ir["modules"]={smallRow("source","feed","mid"),smallRow("x","mid","end"),smallRow("y","mid","end")};
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    d.floor={48,28,{}};
    for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{7+12*i,12},0});
    mt19937 rng(0);
    SupplyChoices initial{2};
    d.plan(m,rng,0,&initial);
    auto& cuts=initial.external.at("mid");
    ensure(cuts.size()==2,"expected a whole residual at either consumer");
    d.external["mid"]=cuts[0];
    d.floor.poses.back().pos.y+=2;
    SupplyChoices alternatives{1};
    d.plan(m,rng,0,&alternatives);
    auto parent=make_shared<const BoundaryContext>(d,m.dependencies(),1,0);
    StationSearch search(m,parent,move(alternatives),{},"mid");
    auto axis=ranges::find_if(search.axes,[](auto& a){return a.key=="mid"&&a.circuit<0;});
    ensure(axis!=search.axes.end(),"moving a selected inlet froze its membership");
    size_t work=100;
    while(axis->open()&&work)axis->load(axis->values.size()+1,work);
    ensure(!axis->open()&&axis->values.size()==2&&axis->values[0].tracks.empty()&&
           axis->values[1].tracks==cuts[1],"inlet walk lost the common trunk or the alternative residual");
}

void poseLots(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["nets"]={{"feed",item(4)},{"mid",item()},{"end",item(0,2)}};
    for(int i=0;i<4;++i)ir["modules"].push_back(smallRow("src"+to_string(i),"feed","mid"));
    for(int i=0;i<2;++i)ir["modules"].push_back(smallRow("dst"+to_string(i),"mid","end",2));
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    auto space=DeliverySpace::propose(m,{},1,true,{"mid"});
    auto& domain=space.supports.at("mid");
    ensure(domain.supply.size()==4&&domain.demand.size()==2,"wrong whole-lot dimensions");
    Ids labels{0,0,1,1};
    int count=0;
    do{
        map<int,Point> ports;
        for(int i=0;i<4;++i)ports[domain.supply[i].front().bank]={20*labels[i],0};
        for(int i=0;i<2;++i)ports[domain.demand[i].front().bank]={20*i,5};
        auto locate=[&](const DeliverySpace::Pin& p){return ports.at(p.bank);};
        InternalStations chosen;
        ensure(space.evaluate(locate,&chosen)==20&&chosen.at("mid")==domain.groups(labels),
               "whole-lot partition was fixed before seeing the moved ports");
        ++count;
    }while(next_permutation(labels.begin(),labels.end()));
    cout<<"four lots two destinations width=1 positional="<<count<<"/6\n";
}

// Two receivers have the same final product. There is no competing
// delivery claim, but either producer can supply either receiver.
// Keep the same three physical stops, channel speed and arm count. Claims
// on the internal withdrawal and the two deliveries must sum exactly once.
void jointTransfer(const J& hardware){
    // Only the 0 -> 3 hand can transfer charge between the two belts.
    // Pairing 0 with 2 and 1 with 3 forces that hand to carry 1/2,
    // regardless of the initial contact witness.
    auto ir=smallPlant(hardware);
    auto a=smallRow("a","feed","mid"),b=smallRow("b","feed","mid");
    a["ports"][1]["amount"]=2.;b["ports"][1]["amount"]=1.5;
    ir["modules"]={a,b,smallRow("c","mid","out",1.5),smallRow("d","mid","out",2.)};
    ir["nets"]={{"feed",item(2)},{"mid",item()},{"out",item(0,2)}};
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=p.limit;d.opposed=false;d.effort=5;
    auto& part=d.partition;
    part.directOrder[{"window-support:mid",0,2}]=1;
    part.handoffs=set<Handoff>{{"mid",0,3}};
    part.sites[{"belt:mid",0,3}]=1;
    Mapping m(p,d.depth,d.opposed,d.gap,part);
    part.sites=m.siteDomain.used;part.faces=m.faces;part.transfers=m.transfers;part.offsets=m.offsets;
    d.floor={72,40,{}};
    for(int i=0;i<int(m.banks.size());++i)d.floor.poses.push_back({{10+19*i,16},0});
    SupplyChoices choices{1};
    auto seed=d.bind(m,&choices);
    map<int,int> track;
    for(size_t id=0;id<seed.tracks.size();++id)if(auto& t=seed.tracks[id];t.key=="mid")
        for(auto& tap:t.taps)track[tap.machine]=int(id);
    auto wanted=membership({{track.at(0),track.at(2)},{track.at(1),track.at(3)}});
    auto& cursor=choices.partitions.at("mid");
    ensure(cursor.variable&&track.size()==4&&abs(seed.tracks[track.at(0)].rate()-1.5)>eps,
           "no adjustable residual to exercise");
    bool found=false;
    while(!cursor.done){
        size_t credit=1;
        if(auto groups=cursor.next(credit);groups&&*groups==wanted){found=true;break;}
    }
    ensure(found,"the original shares ruled out an independent station assignment");
    d.internal["mid"]=wanted;
    mt19937 rng(0);
    d.plan(m,rng,0);
    auto fixed=d.bind(m);
    double sent=0;
    for(auto& h:fixed.direct)if(h.flow.key=="mid")sent+=h.flow.rate;
    ensure(sent==.5&&fixed.tracks[track.at(0)].rate()==1.5&&fixed.tracks[track.at(3)].rate()==-1.5,
           "did not reallocate both paths together");
    measure("joint transfer",fixture.replay(d.decisions()));
}

void transferUpgrades(const J& hardware){
    // The two belts have fixed ends, so each must carry q. The single
    // direct 0 -> 3 contact must carry 4-q. Initially both shares are 2.
    for(double q:{1.,3.})for(bool fast:{false,true}){
        auto ir=smallPlant(hardware);
        auto& arms=ir["allowed_devices"]["arms"];
        arms={"inserter"};
        if(fast)arms.push_back("fast-inserter");
        auto a=smallRow("a","feed","mid"),b=smallRow("b","feed","mid");
        a["ports"][1]["amount"]=4.;b["ports"][1]["amount"]=q;
        ir["modules"]={a,b,smallRow("c","mid","end",q),smallRow("d","mid","end",4.)};
        ir["nets"]={{"feed",item(2)},{"mid",item()},{"end",item(0,2)}};
        test::Physical fixture(ir);
        Hardware hw(fixture.hardware,fixture.ir);
        Problem p(fixture.ir,hw);
        FactoryState seed;
        seed.machines={{{8,8},0,1.},{{12,16},0,1.},{{8,0},0,1.},{{12,8},0,1.}};
        seed.assets.push_back({{11,9},"inserter",3,0,"mid"});
        seed.direct.push_back({{"mid",0,3,2.},0});
        // The fixed-rate endpoints 1 and 2 already have two hands each.
        // Only 0 and 3 exchange volume with the direct connection.
        for(int i=0;i<4;++i){
            int count=i==1||i==2?2:1;
            auto& t=seed.tracks.emplace_back(Track{"mid",i,1,1});
            for(int j=0;j<count;++j){
                Point base=seed.machines[i].origin+Point{j,i<2?-1:3};
                int id=int(seed.assets.size());
                seed.assets.push_back({base,"inserter",2,0,"mid"});
                t.taps.push_back({i,base+Point{0,i<2?-1:1},(i<2?1.:-1.)*(count==1?2.:q/count),id});
            }
        }
        auto project=[&](FactoryState& s){return projectPaths(p,s,"mid",{{0,2},{1,3}},hw.lane("mid"));};
        if(fast&&q==1.){
            auto adjustable=seed;
            // An explicit standard stroke can be implicit on the new
            // prototype even if the latter has no editable positions.
            auto& old=*ranges::find(hw.arms,"inserter",&Hardware::Arm::name);
            auto prior=old;
            old.reach=2;old.rings={1};old.offset=true;
            for(auto& device:adjustable.assets){
                Point axis=delta[device.dir];
                device.stroke={axis,axis*-1,axis*-1};
            }
            auto shifted=adjustable;
            shifted.assets[0].stroke.bias={};
            ensure(!project(shifted),"an upgrade changed the actual deposit offset");
            auto& replacement=*ranges::find(hw.arms,"fast-inserter",&Hardware::Arm::name);
            auto offset=replacement.dropOffset;
            auto different=adjustable;
            replacement.dropOffset=-offset;
            ensure(!project(different),"a reversed offset was mistaken for a matching stroke");
            replacement.dropOffset=0;
            ensure(!project(different)&&project(shifted)&&!shifted.assets[0].stroke.active(),
                   "a centred native deposit was not distinguished from a far-side deposit");
            double sides[2]{};
            addDeposit(sides,hw,shifted,Tap{0,{},2.,0},0);
            ensure(sides[0]==2&&sides[1]==2,"a centre deposit was assumed to have a guaranteed lane");
            replacement.dropOffset=offset;
            auto slowExtension=replacement;
            slowExtension.rotation=.1;slowExtension.extension=.01;slowExtension.swings=1.5;
            slowExtension.offset=true;slowExtension.rings={1};
            auto centred=Stroke{{1,0},{-1,0},{}};
            auto same=centred.on(old,slowExtension,1);
            ensure(same&&same->active()&&same->swings(slowExtension)==6.,
                   "explicit stroke reused an unrelated native extension time");
            ensure(project(adjustable)&&!adjustable.assets[0].stroke.active()&&
                   adjustable.assets[0].name=="fast-inserter"&&adjustable.direct[0].flow.rate==3.,
                   "same endpoints hidden by the old arm's explicit vector");
            old=move(prior);
            auto metered=seed;
            metered.assets[0].stack=hw.at("inserter").hand;
            ensure(!project(metered)&&metered.assets[0].name=="inserter"&&metered.direct.front().flow.rate==2.,
                   "replaced a metered direct hand or changed its flow");
        }
        auto s=seed;
        bool ok=project(s);
        ensure(ok==fast,"fixed arm bound hid a legal upgrade or a disallowed arm was installed");
        ensure(s.assets.size()==seed.assets.size()&&s.direct.size()==1,"changed the selected contacts");
        for(size_t i=0;i<s.assets.size();++i){
            auto& old=seed.assets[i];auto& arm=s.assets[i];
            ensure(arm.p==old.p&&arm.pickup(hw)==old.pickup(hw)&&arm.drop(hw)==old.drop(hw),
                   "an arm upgrade changed a physical endpoint");
            if(!ok)ensure(arm.name==old.name,"failed projection replaced a hand");
        }
        auto& h=s.direct.front();
        ensure(h.flow.rate==(ok?4-q:2.)&&h.flow.rate<=s.assets[h.arm].armRate(hw,"mid")+eps,
               "direct assignment exceeded its installed hand or changed on failure");
        for(int i=0;i<4;++i){
            auto& t=s.tracks[i];
            ensure(t.rate()==(ok?(i<2?q:-q):seed.tracks[i].rate()),"a belt lost its pin margin");
            for(auto& tap:t.taps){
                ensure(abs(tap.amount)<=s.assets[tap.arm].movingRate(hw,"mid",1,false)+eps,
                       "belt assignment exceeded its installed hand");
                if(!ok)ensure(tap.amount==seed.tracks[i].taps.front().amount,"failed projection changed a tap");
            }
        }
    }
}

void residualOutlets(const J& hardware){
    {
        // A single tolerance per external claim. Rounding every outlet
        // independently would lose 1.5 eps and abort the entire search.
        FactoryState s;
        for(double q:{1.,1.+.75*eps,-1.,1.+.75*eps,-1.}){
            int i=int(s.tracks.size());
            auto& track=s.tracks.emplace_back(Track{"mid",i,1,1});
            track.taps.push_back({i,{i,0},q,-1});
        }
        SupplyGroups paths{{0},{1,2},{3,4}};
        auto rates=stationDeliveries(s,"mid",paths,1.+1.5*eps);
        ensure(rates[0]==1&&rates[1]>0&&rates[2]>0&&abs(rates[1]+rates[2]-1.5*eps)<1e-12,
               "independent rounding lost a delivery");
        s.tracks[1].taps[0].amount=s.tracks[3].taps[0].amount=1.-.75*eps;
        bool refused=false;
        try{stationDeliveries(s,"mid",paths,1.-1.5*eps);}catch(const Blocked&){refused=true;}
        ensure(refused,"a locally inconsistent allocation escaped its global balance");
    }
    auto ir=smallPlant(hardware);
    ir["signals"]="strong";ir["regulation"]="quota";
    ir["nets"]={{"feed",item(2)},{"mid",item(0,9)},{"end",item(0,1)}};
    for(int i=0;i<2;++i){
        auto row=smallRow("producer"+to_string(i),"feed","mid");
        row["ports"][1]["amount"]=6;
        ir["modules"].push_back(row);
    }
    ir["modules"].push_back(smallRow("consumer","mid","end",3));
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.effort=5;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    ensure(m.banks.size()==3&&hw.lane("mid")==7.5,"outlet reference boundary changed");
    d.floor={48,28,{}};
    for(int i=0;i<3;++i)d.floor.poses.push_back({{7+12*i,15},0});
    mt19937 rng(0);
    SupplyChoices choices{7};
    d.plan(m,rng,0,&choices);
    auto state=d.bind(m);
    Ids stops;
    for(int i=0;i<int(state.tracks.size());++i)if(auto& t=state.tracks[i];t.key=="mid"){
        ensure(t.taps.size()==1&&t.mate<0&&plainStation(t),"split or mixed a fixed stop");
        stops.push_back(i);
    }
    ensure(stops.size()==3&&state.direct.empty()&&d.internal.at("mid").size()==2,
           "failed to generate a partition for the outlet residual");
    auto producers=stops;
    erase_if(producers,[&](int id){return state.tracks[id].rate()<0;});
    auto whole=balancedStations(producers,p.outgoing("mid"),eps,[&](int id){return state.tracks[id].rate();});
    ensure(whole&&whole->empty(),"whole-source export unexpectedly accounted for the residual");
    auto verify=[&](const Arrangement& proposal){
        auto out=fixture.replay(proposal.decisions());
        vector<double> shares;
        set<string> mouths;
        for(auto& port:out.summary.at("ports"))if(port.at("item")=="mid"){
            ensure(port.at("role")=="output","unexpected external inlet");
            shares.push_back(port.at("required_rate"));
            mouths.insert(str(port.at("entity_id")));
        }
        ranges::sort(shares);
        ensure(shares==vector<double>{3,6}&&mouths.size()==2&&out.summary.at("targets").at("mid")==9&&
               out.metrics.at("residual")==0,"duplicated or missing physical outlet");
        measure("outlet delivery",out);
    };
    verify(d);
    auto invalid=d;
    invalid.internal["mid"]={stops};
    bool blocked=false;
    try{invalid.bind(m);}catch(const Blocked&){blocked=true;}
    ensure(blocked,"accepted a 9/s tail on a 7.5/s lane");
    // The other producer can own the local consumer. It must survive
    // the first proposal, even when every cursor page has just one credit.
    auto context=make_shared<const BoundaryContext>(d,m.dependencies(),1,0);
    StationSearch search(m,context,move(choices),{},"mid");
    auto axis=ranges::find(search.axes,"mid",&StationSearch::Axis::key);
    ensure(axis!=search.axes.end()&&axis->partitions,"missing outlet allocation cursor");
    size_t work=1;
    while(!axis->load(1,work)&&axis->open())work=1;
    ensure(!axis->values.empty()&&!axis->values.front().groups.empty()&&
           axis->values.front().groups!=d.internal.at("mid"),"alternative outlet ownership was lost");
    auto other=d;
    other.internal["mid"]=axis->values.front().groups;
    other.plan(m,rng,0);
    verify(other);
    // Also use the normal search entrance, without giving it the fixed
    // floor or either ownership witness. Keep the unmodified trial cap.
    auto report=fixture.search();
    ensure(report.at("attempts")<=8&&!report.at("archive").empty(),
           "the generated outlet partition did not reach ordinary search");
    auto built=fixture.replay(report.at("archive").front().at("placement"));
    ensure(built.summary.at("targets").at("mid")==9,"ordinary search changed the outlet contract");
    measure("outlet search",built);
}

void ordinarySupply(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["nets"]={{"feed",item(2)},{"mid",item()},{"end",item(0,2)}};
    for(int i=0;i<2;++i){
        ir["modules"].push_back(smallRow("src"+to_string(i),"feed","mid"));
        ir["modules"].push_back(smallRow("dst"+to_string(i),"mid","end"));
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    ensure(!p.feeds.contains("mid")&&m.banks.size()==4,"unexpected competing deliveries");
    d.floor={60,28,{}};
    for(int i=0;i<4;++i)d.floor.poses.push_back({{7+12*i,15},0});
    auto base=make_shared<const BoundaryContext>(d,m.dependencies(),1,0);
    JointNeighborhood domain(m,base,nullptr,{"mid"},ir.at("optimization").at("samples"));
    size_t empty=0;
    ensure(domain.moves(empty).empty(),"joint generation exceeded its page");
    size_t small=64;
    JointNeighborhood::Work counts;
    BoundaryQueue bounded;
    ensure(bounded.generate(domain,small,8,counts)>0&&small>=8&&counts.limited==1&&
           ranges::all_of(counts.spent,[](size_t x){return x>0;})&&
           accumulate(counts.spent.begin(),counts.spent.end(),small)==64,"one family monopolized the page");
    cout<<"joint page=64, remaining="<<small<<" spent="<<J(counts.spent)<<'\n';
    auto cursor=domain.lift({{base,{0}},{1,0}});
    ensure(cursor.has_value(),"no whole-lot offer without metering claims");
    set<InternalStations> assignments;
    while(!cursor->done())assignments.insert(cursor->take().apply().internal);
    ensure(assignments.size()==3&&assignments.contains(InternalStations{}),
           "unmetered site must admit two independent choices and ordinary reallocation");
}

// One unambiguous whole-station solution. Test whether other paths recover
// the missed greedy allocation as the same five banks change positions.
void wholeWitness(const J& hardware){
    const Ids supply{3,2,2},need{4,3};
    auto ir=smallPlant(hardware);
    ir["signals"]="strong";ir["regulation"]="quota";
    ir["nets"]={{"feed",item(3)},{"mid",item()}};
    for(int i=0;i<3;++i){
        auto row=smallRow("src"+to_string(i),"feed","mid");
        row["ports"][1]["amount"]=supply[i];
        ir["modules"].push_back(row);
    }
    for(int j=0;j<2;++j){
        auto name="part"+to_string(j);
        ir["modules"].push_back(smallRow(name,"mid",name.c_str(),need[j]));
        ir["nets"][name]=item(0,1);
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement base;
    base.depth=1;base.effort=5;base.opposed=false;
    base.partition.handoffs.emplace();
    Mapping m(p,base.depth,base.opposed,base.gap,base.partition);
    base.floor.width=72;base.floor.height=28;
    auto exact=reference::allocations(supply,2).at(need);
    ensure(exact.size()==1&&m.banks.size()==5,"expected a unique split on five banks");
    auto tables=reference::flows(supply,need);
    vector<double> source(supply.begin(),supply.end()),sink(need.begin(),need.end());
    Ids columns{0,1,2,3,4};
    int checked=0,byGoal=0,proposed=0,local=0,either=0;
    int strict=0,missStrict=0,missTie=0;
    do{
        Arrangement d=base;
        for(auto& bank:m.banks){
            ensure(bank.devices.size()==1,"expected one machine per bank");
            int i=bank.devices.front().first;
            d.floor.poses.push_back({{7+12*columns.at(i),15},0});
        }
        auto s=d.bind(m);
        Ids track(5,-1);
        for(int id=0;id<int(s.tracks.size());++id)if(auto& t=s.tracks[id];t.key=="mid"){
            ensure(t.taps.size()==1,"whole-station fixture split a machine");
            int machine=t.taps.front().machine;
            ensure(track.at(machine)==-1,"multiple stations for one machine");
            track[machine]=id;
        }
        ensure(ranges::find(track,-1)==track.end(),"missing station");
        for(int i=0;i<5;++i)
            ensure(s.tracks[track[i]].rate()==(i<3?supply[i]:-need[i-3]),"incorrect projected marginal");
        SupplyGroups wanted{{track[3]},{track[4]}};
        for(int i=0;i<3;++i)wanted.at(exact.begin()->at(i)).push_back(track[i]);
        wanted=membership(wanted);
        auto ids=track;
        ranges::sort(ids);
        ensure(plainStations(p,s,"mid",ids)&&independentGroups(s,ids,wanted),"exact cut rejected");
        auto model=withdrawalPlan(p,s,Circuit{"mid",false,0,ids,0.,0.});
        ensure(model.demands.size()==2&&model.sources.size()==3,"missing plant claims");
        byGoal+=!model.independent().empty();
        // Compare the exact relaxed distance objective to the cost of
        // preserving the whole lots. Ties are distinct from strict gaps.
        auto price=[&](int i,int j){
            auto a=s.tracks[track[i]].taps.front().p,b=s.tracks[track[3+j]].taps.front().p;
            return abs(a.x-b.x)+abs(a.y-b.y);
        };
        int best=INT_MAX,whole=0;
        for(auto& x:tables){
            int cost=0;
            for(int i=0;i<6;++i)cost+=x[i]*price(i/2,i%2);
            best=min(best,cost);
        }
        for(int i=0;i<3;++i)whole+=supply[i]*price(i,exact.begin()->at(i));
        double relaxed=0;
        vector<double> sent(source.size()),taken(sink.size());
        for(auto& arc:nearbyDeliveries(source,sink,price,0.)){
            ensure(arc.amount>0,"nonpositive flow in the transport relaxation");
            sent.at(arc.source)+=arc.amount;taken.at(arc.sink)+=arc.amount;
            relaxed+=arc.amount*price(arc.source,arc.sink);
        }
        ensure(sent==source&&taken==sink&&relaxed==best&&best<=whole,"incorrect relaxed assignment");
        strict+=best<whole;
        SupplyChoices choices{ir.at("optimization").at("passes").get<size_t>()-1};
        mt19937 rng(0);
        d.plan(m,rng,0,&choices);
        auto& proposals=choices.internal["mid"];
        auto selected=ranges::find(proposals,wanted,&SupplyOrder::groups);
        bool offer=selected!=proposals.end();
        auto nearby=d;
        nearby.variant=1;
        nearby.chains.clear();
        SupplyGroups initial;
        for(auto& c:nearby.bind(m).circuits)if(c.key=="mid")initial.push_back(c.tracks);
        bool split=membership(initial)==wanted;
        ++checked;proposed+=offer;local+=split;either+=offer||split;
        if(!offer&&!split){
            if(best<whole)++missStrict;
            else ++missTie;
        }
        // Keep the original witness stable if the generator improves.
        if(columns==Ids{0,1,2,4,3}){
            cout<<"columns="<<J(columns)<<" offered="<<(offer||split)<<" relaxed="<<best<<" whole="<<whole<<'\n';
            measure("mid serial",fixture.replay(d.decisions()));
            ensure(offer,"whole-station generator missed the physical witness");
            Trial trial;
            d.prepare(m,trial,1);
            auto context=make_shared<const BoundaryContext>(d,installedDependencies(m,trial.s,{}),1,0);
            StationSearch walk(m,context,move(choices),{},"");
            size_t work=1u<<exactStops;
            ensure(walk.advance(work)&&walk.ready->reallocates(),"no supply cut reached the search queue");
            auto grouped=walk.ready->apply(m);
            ensure(grouped.internal.at("mid")==wanted&&!d.sameBinding(grouped)&&d.internal.empty(),
                   "cut reused the serial allocation");
            grouped.plan(m,rng,0,nullptr,&d);
            auto installed=fixture.replay(grouped.decisions());
            SupplyGroups observed;
            for(auto& path:installed.layout.at("paths"))if(path.at("key")=="mid"){
                auto& pathIds=observed.emplace_back();
                for(auto& tap:path.at("taps"))pathIds.push_back(track.at(tap.at(0).get<int>()-1));
            }
            ensure(membership(observed)==wanted,"installed grouping changed on replay");
            measure("mid grouped",installed);
            JointNeighborhood neighborhood(m,context,&trial.s,{"mid"},ir.at("optimization").at("samples"));
            int sourceBank=s.tracks.at(track.front()).group;
            auto cursor=neighborhood.lift({{context,{sourceBank}},{1,0}});
            ensure(cursor.has_value(),"no joint supply proposal for the whole-station witness");
            auto moved=cursor->take().apply();
            ensure(moved.internal.at("mid")==wanted&&moved.floor.poses!=d.floor.poses&&d.internal.empty(),
                   "moved site lost the exact supply cut");
            bool combined=false;
            while(!cursor->done()){
                auto step=cursor->take();
                combined|=step.reconnect->branches.contains("feed")&&step.apply().internal==moved.internal;
            }
            ensure(combined,"a second material could not branch together with the supply cut");
            moved.plan(m,rng,0);
            measure("mid joint",fixture.replay(moved.decisions()));
        }
    }while(next_permutation(columns.begin(),columns.end()));
    cout<<"whole plant placements="<<checked<<" by goal="<<byGoal<<" regroup="<<proposed
        <<" alternate allocation="<<local<<" union="<<either<<'\n';
    cout<<"strict relaxation gaps="<<strict<<" missed strict="<<missStrict<<" missed ties="<<missTie<<'\n';
    ensure(checked==120&&proposed==checked&&byGoal==checked,"whole-station plant coverage regressed");
    freePlacement("mid free",ir);
}
#include "junction_plant.hpp"
}
void referencePlant(){
    // Even an unending sequence of fresh poses and different station
    // orders cannot permanently displace a waiting family.
    for(int pattern=0;pattern<64;++pattern){
        physical::BoundaryTurns turns;
        for(int i=0;i<6;++i){
            turns.next(true,true,true,(pattern>>i)&1);
            fcc::ensure(std::ranges::max(turns.waiting)<3,"a live boundary family was starved");
        }
        fcc::ensure(turns.next(false,false,true,true)==physical::BoundaryTurns::Outlet,
                    "a dormant boundary family spent a trial");
    }
    auto hw=fcc::J::parse(fcc::resource("FCC_EXAMPLE_JSON")).at("hardware");
    passageCompression(hw);
    residualVertices(hw);
    orderedAisles(hw);
    residualOrder(hw);
    branchWitness(hw);
    wholeWitness(hw);
    coupledPlacement(hw);
    poseAssignment(hw);
    jointAllocations(hw);
    movedInlet(hw);
    poseLots(hw);
    residualOutlets(hw);
    jointTransfer(hw);
    transferUpgrades(hw);
    junctionPlant(hw);
    simultaneousBranches(hw);
    ordinarySupply(hw);
}
