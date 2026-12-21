#include "assessment/events.hpp"
#include <iostream>

namespace {
using namespace fcc;
using namespace fcc::assessment;
void check(bool ok,const char* message){if(!ok)throw runtime_error(message);}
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
    try{compareRisks();exercise();protectedSeed();unloadDuringIdle();return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
