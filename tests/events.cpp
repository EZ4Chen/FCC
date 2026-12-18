#include "assessment/events.hpp"
#include <iostream>

namespace {
using namespace fcc;
using namespace fcc::assessment;
void check(bool ok,const char* message){if(!ok)throw runtime_error(message);}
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
}
int main(){
    try{exercise();return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
