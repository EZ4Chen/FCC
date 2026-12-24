#include "assessment/events.hpp"
#include "assessment/timing.hpp"
#include "assessment/delivery_order.hpp"
#include <iostream>

namespace {
using namespace fcc;
using namespace fcc::assessment;
void check(bool ok,const char* message){if(!ok)throw runtime_error(message);}
void deliveryOrder(){
    auto row=[](double start,double join,int forks){
        return J{{"placement",J::object()},{"topology",{{"direct",0},{"internal_belts",1},
            {"trunks",forks>0?1:0},{"takeoffs",forks},{"timing",{{"complete",true},
            {"max_first_seconds",start},{"max_join_wait_seconds",join}}}}}};
    };
    auto a=row(12,7,0),b=row(10,6,0),c=row(9,5,0),d=row(12,6,1),e=row(11,4,1),f=row(6,8,0);
    f["placement"]["internal_stations"]={{"material",{{1,2},{3,4}}}};
    const vector<const J*> rows{&a,&b,&c,&d,&e,&f};
    const vector<size_t> ids{0,1,2,3,4,5};
    timing::DeliveryOrder order(rows,ids);
    for(size_t id:{0,1,4,2,5,3}){
        check(order.next(true)==id,"lost a competitive cost or a distinct supply structure");
        order.record(id);
    }
    check(!order.next(true),"evaluated a scheduled candidate twice");
    e["topology"]["timing"]["complete"]=false;
    timing::DeliveryOrder incomplete(rows,ids);
    for(size_t id:{0,1,5,2,3,4}){
        check(incomplete.next(true)==id,"an unknown forecast was treated as a gain or an exclusion");
        incomplete.record(id);
    }
}
void firstWave(){
    {
        timing::EventBudget small(40,128),standard(128,128);
        check(small.limit<standard.limit&&small.next()==timing::Window{}.events,"lost the full first observation");
        small.account(720000);
        check(small.next()==small.limit-small.used,"unaccounted second observation");
        small.account(300000,false);
        check(small.estimate==720000,"a bounded prefix underestimated a full evaluation");
        check(!small.next()&&small.used<=small.limit,"partial window was used as complete evidence");
        standard.account(200000);
        check(standard.next()==timing::Window{}.events,"cheap observation consumed another full window");
    }
    timing::Plant p;
    p.tasks={{2,0.5,{{"a",1}},{{"b",1}}},{4,.25,{{"b",1},{"c",1}},{{"d",1}}}};
    auto link=[&](string k,int from,int to,double lag){
        int source=p.add(k,-1,0,1);
        p.stops[source].put.push_back({from,1});
        int sink=p.add(k,source,lag,1);
        p.stops[sink].take.push_back({to,1});
    };
    link("a",-1,0,3);link("b",0,1,7);link("c",-1,1,2);link("d",1,-1,1);
    auto f=p.forecast();
    check(f.at("first_seconds").at("d")==18&&f.at("max_join_wait_seconds")==10&&
          f.at("critical_material")=="b","series travel or batch join missing");
    p.stops[0].put.clear();
    check(p.forecast().at("complete")==false,"unseeded input invented stock");
    link("b",-1,1,1);
    check(p.forecast().at("max_first_seconds")==8,"earlier parallel supply ignored");
}
void simultaneousFlow(){
    timing::Plant p;
    p.tasks={{1,1,{{"a",1}},{{"b",2}}},{1,1,{{"b",1},{"c",1}},{{"d",1}}}};
    auto inlet=[&](string k,int machine,double travel){
        int s=p.add(k,-1,0,4);
        p.stops[s].put.push_back({-1,1});
        int end=p.add(k,s,travel,4);
        p.stops[end].take.push_back({machine,1});
    };
    inlet("a",0,1);inlet("c",1,2);
    int b=p.add("b",-1,0,4);
    p.stops[b].put.push_back({0,2});
    int left=p.add("b",b,2,4),right=p.add("b",b,1,4);
    p.stops[left].take.push_back({1,1});
    p.stops[right].take.push_back({-1,1});
    int d=p.add("d",-1,0,4);
    p.stops[d].put.push_back({1,1});
    p.stops[d].take.push_back({-1,1});
    auto trace=p.run({{12,1},{22,0},{32,1}},5000);
    check(!trace.truncated&&trace.samples.size()==3,"event cycle did not settle");
    auto& first=trace.samples[0];auto& pause=trace.samples[1];auto& last=trace.samples[2];
    check(first.first.at("d")==6&&first.first.at("b")==4.25,"belt delay or batch timing lost");
    check(pause.supplied==first.supplied&&pause.finished[0]==12&&pause.finished[1]==12,"unfunded production");
    check(pause.delivered.at("b")+pause.taken[1].at("b")==2*pause.finished[0],"duplicated a fork packet");
    check(last.delivered.at("d")>pause.delivered.at("d")&&p.run({{100,1}},10).truncated,
          "missing restart or ignored event budget");
    auto report=p.evaluate({20,12,.5,20000});
    auto& full=report.at("nominal");
    check(full.at("minimum_fulfillment")==1&&full.at("deliveries").at("d").at("cumulative_deficit")>0,
          "cold deficit confused with sustained loss");
    check(full.at("inventory_change").at("b")==0&&report.at("limited").at("minimum_fulfillment")==1,
          "material ledger or proportional reference drifted");
    check(report.at("recovered_by_seconds")==24&&!p.evaluate({20,12,.5,10}).contains("nominal"),
          "unobserved recovery or partial samples received a score");
    p.stops[2].put.clear();
    auto starved=p.evaluate({20,12,.5,20000}).at("nominal");
    check(starved.at("limiting_input")=="c","full sibling bin blamed for a missing input");
}
void directBatch(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"batch",3}}},{1,1,{{"batch",3}},{{"part",1}}}};
    int hand=p.add("batch",-1,0,3);
    p.stops[hand].direct=true;
    p.stops[hand].put.push_back({0,3});
    p.stops[hand].take.push_back({1,3,.5,3});
    int out=p.add("part",-1,0,1);
    p.stops[out].put.push_back({1,1});
    p.stops[out].take.push_back({-1,1});
    auto log=p.run({{1.5,1},{2.5,1}},100);
    check(!log.truncated&&log.samples[0].taken[1].at("batch")==3&&
          log.samples[1].delivered.at("part")==1,"direct hand lost a batch or its travel time");
    p.stops[hand].take[0].hand=1;
    auto small=p.run({{2.5,1}},100);
    check(small.samples[0].taken[1].at("batch")==2&&small.samples[0].started[1]==0,
          "direct supply exceeded the installed hand capacity");
    timing::Window window{5,10};
    auto complete=p.evaluate(window);
    double gap=1.-complete.at("nominal").at("minimum_fulfillment").get<double>();
    auto cut=p.evaluate(window,{},gap/2.);
    check(gap>0&&cut.at("nominal_loss_bound")==gap&&cut.at("events")<complete.at("events")&&
          !cut.contains("recovery")&&p.evaluate(window,{},gap)==complete,"nominal cut lost a tie or invented recovery");
    timing::Observations observations{{},{128,128}};
    auto baseline=observations.inspect(p);
    auto work=observations.work.used;
    check(observations.inspect(p)==baseline&&observations.work.used==work&&observations.hits==1,
          "repeated the same contact evaluation");
    p.stops[hand].take[0].hand=3;
    check(observations.inspect(p)!=baseline&&observations.runs==2,"a different hand reused stale timing");
    p.tasks[0].rate=.5;
    observations.inspect(p);
    check(observations.runs==3,"identical entities with a different load reused stale timing");
}
void compareRisks(){
    J a={{"seed",1},{"seconds",60},{"trials",3},{"steady",2},{"truncated",false},{"blocked",0},
         {"shortage",1},{"spoiled",0},{"pending",0},{"restart",{{"truncated",false},{"restarted",false}}}};
    auto b=a;
    b["steady"]=3;
    check(safer(b,a)&&!safer(a,b)&&!safer(a,a),"lost a strict improvement or broke an economic tie");
    b["blocked"]=1;
    check(!safer(b,a)&&!safer(a,b),"extra starts masked blockage");
    b["steady"]=2;b["restart"]["restarted"]=true;
    check(!safer(b,a),"restart masked blockage");
    b["blocked"]=0;
    check(safer(b,a),"ignored an unambiguous recovery");
    b["restart"]["truncated"]=true;
    check(!safer(b,a),"compared partial recovery observations");
    b.erase("restart");
    b["shortage"]=0;
    check(!safer(b,a),"compared missing restart evidence");
    a.erase("restart");
    b["seconds"]=30;
    check(!safer(b,a),"a shorter run hid a shortage");
}
void exercise(){
    auto item=[](double in,double out)->J{return {{"kind","item"},{"supply",in},{"demand",out}};};
    J ir={{"optimization",{{"seed",17},{"intensity","quick"}}},{"risk_horizon",200},
          {"nets",{{"ore",item(1.,0.)},{"a",item(0.,.5)},{"b",item(0.,.5)}}}};
    J line={{"id","split"},{"crafts",1.},{"bonus",0.}};
    line["ports"]=J::array({J{{"side","in"},{"net","ore"},{"amount",1}}});
    for(int i=0;i<2;i++){
        auto draw=probability::Draw{1,1,0,0,1,.5*i,.5*(i+1)};
        line["ports"].push_back({{"side","out"},{"net",i?"b":"a"},{"amount",.5},{"probability",.5},
                                 {"draws",J::array({draw.encode()})}});
    }
    ir["modules"]=J::array({line});
    J layout={{"machines",J::array({J::array({"split",0,1.})})},{"paths",J::array()},
              {"stock",J::array()},{"retention",J::array()},{"startup",J::array()}};
    Routes routes={{"ore",{8,0,0,1}},{"a",{1,0,0,.25}},{"b",{1,0,0,.25}}};
    auto tiny=simulate(ir,layout,routes);
    check(tiny==simulate(ir,layout,routes),"same seed changed the event trace");
    check(tiny.at("trials")==4&&tiny.at("steady")==4&&tiny.at("blocked")>0&&tiny.at("shortage")>0&&
          tiny.at("recovered")>0&&tiny.at("events")<10000,"finite co-product buffer did not block and recover");
    for(auto& row:tiny.at("materials"))check(row.at("peak")<=1,"inventory overflow");
    auto sorter=layout;
    sorter["sorting"]["stages"]=J::array({
        J{{"id",7},{"item","a"},{"speed",15},{"from",J::array({J{{"machine",1},{"lane",0},{"tiles",2}}})}},
        J{{"id",9},{"speed",15},{"from",J::array({J{{"stage",7},{"tiles",2}}})}}});
    auto shared=simulate(ir,sorter,routes);
    auto& jam=shared.at("sorting");
    check(shared.at("steady")==4&&jam.at("blocked")>0&&jam.at("recovered")>0&&
          jam.at("blocked").get<int>()==jam.at("recovered").get<int>()+jam.at("pending").get<int>(),
          "a full filter must block the shared lane until it can drain");
    routes.at("a").belt=routes.at("b").belt=1000;
    auto roomy=simulate(ir,layout,routes);
    check(roomy.at("blocked")==0&&roomy.at("shortage")>0,"room hid balanced production risk");
    auto delayed=routes;delayed.at("ore").seconds+=10;
    auto slow=simulate(ir,layout,delayed);
    check(slow.at("ramp_seconds")>roomy.at("ramp_seconds"),"ignored installed transfer delay");
    // A returned catalyst with no external source cannot bootstrap itself.
    auto& row=ir["modules"][0];
    ir["nets"]["ore"]["supply"]=0.;
    row["ports"].push_back({{"side","out"},{"net","ore"},{"amount",1}});
    check(simulate(ir,layout,routes).at("steady")==0,"invented initial catalyst");
    layout["startup"].push_back({{"kind","item"},{"material","ore"},{"count",2}});
    auto charged=simulate(ir,layout,routes);
    check(charged.at("requires_charge")==true&&charged.at("steady")==4,"ignored explicit startup charge");
}
void protectedSeed(){
    auto net=[](double in,double out)->J{return {{"kind","item"},{"supply",in},{"demand",out}};};
    auto pin=[](string name,int q)->J{return {{"net",name},{"side",q<0?"in":"out"},{"amount",abs(q)}};};
    J ir={{"optimization",J::object()},{"nets",{{"feed",net(1,0)},{"seed",net(0,0)},{"pack",net(0,1)}}}};
    ir["nets"]["seed"]["spoil"]={{"ticks",36000}};
    ir["modules"]={J{{"id","grow"},{"ports",{pin("feed",-1),pin("seed",-1),pin("seed",2)}}},
                   J{{"id","use"},{"ports",{pin("seed",-1),pin("pack",1)}}}};
    J layout={{"machines",{{"grow",0,1.},{"use",0,1.}}},{"retention",J::array()},
              {"paths",J::array({J{{"taps",{{0,7,3,1.},{2,8,4,-1.}}}}})},
              {"startup",J::array({J{{"kind","item"},{"material","seed"},{"machine",1},{"count",1}}})}};
    Routes routes={{"feed",{8,0,0,3}},{"seed",{8,20,0,.1}},{"pack",{8,0,0,.1}}};
    // The first seed arrives before the grower's feed. The stock arm is
    // on a box, not on the downstream machine. Only its branch is gated.
    check(simulate(ir,layout,routes).at("steady")==0,"unprotected consumer did not spend the only seed");
    layout["retention"].push_back({{"material","seed"},{"boxes",{5}},{"working",1},{"consumers",{3}},
        {"consume_above",1},{"growth",{{"arm",3},{"period",2},{"machines",{1}}}}});
    auto safe=simulate(ir,layout,routes);
    check(safe.at("steady")==1&&!safe.at("truncated").get<bool>()&&
          safe.at("materials").at("pack").at("delivered_per_second")>.95,"retention did not protect the initial seed");
    ir["modules"][0]["fuel"]={{"net","seed"},{"amount",.25}};
    check(simulate(ir,layout,routes).at("steady")==0,"spent the same seed as both fuel and ingredient");
}
void unloadDuringIdle(){
    // One job every ten seconds, one second of work. Only half the batch
    // fits on the belt, but demand drains the rest before the next start.
    J ir={{"optimization",J::object()},{"nets",{
        {"feed",{{"kind","item"},{"supply",.1},{"demand",0}}},
        {"food",{{"kind","item"},{"supply",0},{"demand",1},{"spoil",{{"ticks",36000}}}}}}}};
    ir["modules"]=J::array({J{{"id","cook"},{"ports",{
        {{"net","feed"},{"side","in"},{"amount",1}},
        {{"net","food"},{"side","out"},{"amount",10}}}}}});
    J layout={{"machines",{{"cook",0,.1}}},{"startup",J::array()},{"paths",J::array()},{"retention",J::array()}};
    layout["freshness"]["food"]["production"].push_back({{"machine",1},{"craft_seconds",1}});
    auto sample=simulate(ir,layout,{{"feed",{1}},{"food",{5}}});
    check(sample.at("ramp_seconds")==11&&sample.at("materials").at("food").at("delivered_per_second")==1.,
          "unloading and planned idle time were counted twice");
}
}
int main(){
    try{deliveryOrder();firstWave();simultaneousFlow();directBatch();compareRisks();exercise();protectedSeed();unloadDuringIdle();return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
