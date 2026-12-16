#include <fcc/compiler.hpp>
#include <iostream>

namespace {
using fcc::J;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
J item(double input=0.,double output=0.){
    return {{"kind","item"},{"supply",input},{"demand",output},{"stack_size",100}};
}
J op(const char* id,int count,double crafts,double cycle,J pins){
    return {{"id",id},{"recipe",id},{"machine","assembling-machine-2"},{"count",count},{"crafts",crafts},
            {"speed",1.},{"cycle",cycle},{"watts",150000},{"electric",true},{"size",{3,3}},{"bonus",0},
            {"upgrades",J::array()},{"inventory",4},{"fluid_ports",J::array()},{"ports",std::move(pins)}};
}
J pin(const char* key,double q,double probability=1.){
    J v={{"net",key},{"side",q<0?"in":"out"},{"amount",std::abs(q)}};
    if(probability<1)v["probability"]=probability;
    return v;
}
void exercise(const J& hw){
    fcc::Compiler compiler({});
    fcc::Progress progress{[](auto){},[](bool,int){},{}};
    auto run=[&](const J& ir){
        auto plan=compiler.prepare(ir);
        auto result=compiler.compile(plan,plan.form.at("settings"),"static",progress);
        auto replay=compiler.verify(result.design,"static",progress);
        check(result.summary.at("sig")==replay.summary.at("sig")&&result.layout==replay.layout,"replay changed a physical commitment");
        return result;
    };
    J ir={{"schema","factorycc.production.v1"},{"hardware",hw},{"mods",hw.at("mods")},{"name","test"},{"planet","nauvis"},
          {"optimization",{{"workers",1},{"passes",32}}},{"nets",{{"feed",item(1.)},{"seed",item(0,.4)},{"salt",item()}}},
          {"modules",{
            op("split",4,1.,4.,{pin("feed",-1),pin("seed",.1,.1),pin("salt",.9,.9)}),
            op("convert",6,.3,20.,{pin("seed",-6),pin("seed",7),pin("salt",-5),pin("salt",2)})}}};
    auto result=run(ir);
    auto& startup=result.summary.at("startup");
    check(startup.empty(),"automatic accumulation must start without a box of seed");
    auto& rules=result.summary.at("retention");
    for(auto& r:rules)if(r.at("material")=="seed"){
        check(r.at("minimum")==42&&r.at("open_above")>=42,"export can spend the catalyst");
        check(r.at("first_machine")>0&&r.at("stages").size()==5,"pickup order");
    }else check(r.at("accumulation").at("required")==217&&r.at("stop_at")>=217,"insufficient storage");
    auto small=ir;
    small["hardware"]["items"]["wooden-chest"]["slots"]=1;
    auto smaller=run(small);
    for(auto& r:smaller.summary.at("retention"))if(r.at("material")=="salt")
        check(r.at("boxes").size()>=3&&r.at("stop_at")>=217,"storage ignored box capacity");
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
        return J{{"direction",0},{"index",index},{"x",1.5},{"y",y},{"role",role},
                 {"filter","carrier"},{"categories",{"default"}}};
    };
    ir["modules"][0]["fluid_ports"]={socket(1,-.5,"input"),socket(2,3.5,"output")};
    ir["modules"][1]["fluid_ports"]=J::array({socket(1,-.5,"input")});
    auto fluid=run(ir);
    auto& lock=fluid.summary.at("reserves").at(0);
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
    auto bad=ir;
    bad["modules"][0]["beacon"]["profile"][4]["speed"]=2.5;
    bool rejected=false;
    try{compiler.prepare(bad);}catch(const std::exception&){rejected=true;}
    check(rejected,"curve does not match requested speed");
}
}
int main(){
    try{
        exercise(J::parse(fcc::resource(L"FCC_EXAMPLE_JSON")).at("hardware"));
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
