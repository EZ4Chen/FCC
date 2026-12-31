#pragma once
#include "physical_fixture.hpp"

namespace test::small {
using namespace fcc;
inline J item(double in=0.,double out=0.){
    return {{"kind","item"},{"supply",in},{"demand",out},{"stack_size",100}};
}
inline J pin(const char* key,double amount){
    return {{"net",key},{"amount",abs(amount)},{"side",amount>0?"out":"in"}};
}
inline J plant(const J& hw){
    return {{"schema","factorycc.production.v1"},{"hardware",hw},{"mods",hw.at("mods")},{"name","test"},
            {"planet","nauvis"},{"delivery","belt"},{"fixed_machines",false},
            {"optimization",{{"seed",0},{"islands",2},{"rounds",1},{"samples",2},{"workers",2},{"passes",32},{"guide","off"}}}};
}
inline J device(int tier,double speed,double bonus,int watts,J upgrades=J::array()){
    return {{"machine","assembling-machine-"+to_string(tier)},{"speed",speed},{"bonus",bonus},
            {"watts",watts},{"electric",true},{"recipe_finished",true},{"inventory",4},{"size",{3,3}},{"module_slots",tier==3?4:2},
            {"machine_type","assembling-machine"},{"fluid_ports",J::array()},{"upgrades",move(upgrades)}};
}
inline J smallPlant(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["input_layout"]="centralized";
    ir["allowed_devices"]={{"belts",{"transport-belt"}}};
    ir["optimization"].update(J{{"islands",1},{"workers",1},{"rounds",0},{"passes",8}});
    return ir;
}
inline J smallRow(string id,const char* input,const char* output,double amount=1){
    auto m=device(2,.75,0,155000);
    m.update(J{{"id",id},{"recipe",id},{"cycle",.75},{"crafts",1.},{"count",1},
               {"ports",{pin(input,-amount),pin(output,1)}}});
    return m;
}
}
