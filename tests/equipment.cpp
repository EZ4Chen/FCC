#include <fcc/compiler.hpp>
#include <iostream>

namespace {
using fcc::J;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}

void pipePairs(const J& example){
    fcc::Compiler compiler({});
    fcc::Catalog catalog;
    auto ir=compiler.prepare(example).source;
    ir.erase("allowed_devices");
    auto& items=ir.at("hardware").at("items");
    auto& placing=ir.at("construction").at("placing");
    items["a-pipe"]=items.at("pipe");
    items["a-pipe"]["categories"]={"second"};
    placing["a-pipe"]=placing.at("pipe");
    for(auto id:{"a-old","b-new"}){
        items[id]=items.at("pipe-to-ground");
        items[id]["span"]=30;
        placing[id]=placing.at("pipe-to-ground");
    }
    items["b-new"]["categories"]={"third","second"};
    auto defaults=catalog.describe(ir).at("defaults");
    check(defaults.at("pipes")==J{"a-pipe"}&&defaults.at("buried_pipes")==J{"b-new"},
          "equal spans paired incompatible pipe categories");
    ir["allowed_devices"]={{"pipes",{"pipe"}}};
    check(catalog.describe(ir).at("defaults").at("buried_pipes")==J{"a-old"},
          "ignored selected surface pipe");
    ir["allowed_devices"]={{"buried_pipes",{"b-new"}}};
    check(catalog.describe(ir).at("defaults").at("pipes")==J{"a-pipe"},
          "ignored selected underground pipe");
}

void equipmentEligibility(const J& example){
    fcc::Compiler compiler({});
    fcc::Catalog catalog;
    auto doc=example;
    auto& items=doc.at("hardware").at("items");
    auto& cost=doc.at("construction");
    auto& place=cost.at("placing");
    doc["ground_planets"].push_back("remote");
    // Scripted sensors can have identical geometry, wire reach and power.
    // Captures without a capability declaration still identify the standard part.
    items.at("constant-combinator").erase("constant_signals");
    items["a-sensor"]=items.at("constant-combinator");
    place["a-sensor"]=place.at("constant-combinator");
    items["b-clock"]=items.at("constant-combinator");
    items["b-clock"]["constant_signals"]=false;
    place["b-clock"]=place.at("constant-combinator");
    items["unobtainable"]=items.at("transport-belt");
    place["unobtainable"]={{"name","missing"},{"count",1}};
    items.at("fast-transport-belt")["worlds"]={{"remote",true}};
    items["local-belt"]=items.at("transport-belt");
    place["local-belt"]=place.at("transport-belt");
    items["local-belt"]["worlds"]={{"remote",true}};
    items.at("underground-belt")["worlds"]={{"remote",true}};
    items.at("splitter")["worlds"]={{"remote",true}};
    items["second-splitter"]=items.at("splitter");
    place["second-splitter"]=place.at("splitter");
    items["wide-splitter"]=items.at("splitter");
    items["wide-splitter"]["size"]={3,1};
    place["wide-splitter"]=place.at("splitter");
    cost.at("processes").at("craft/transport-belt")["worlds"]={{"remote",true}};
    auto plan=compiler.prepare(doc);
    auto& rejected=plan.form.at("rejected");
    for(auto name:{"a-sensor","b-clock","unobtainable","fast-transport-belt"})
        check(rejected.contains(name),"invalid equipment offered in device list");
    auto& belts=plan.form.at("options").at("belts");
    check(belts[0].at("name")=="transport-belt"&&!belts[0].contains("tunnel")&&!belts[0].contains("splitter"),
          "confused an imported belt with its planet-restricted accessories");
    auto& other=plan.form.at("device_profiles").at(0).at("options").at("belts");
    check(other[0].contains("tunnel")&&other[0].contains("splitter")&&other.size()==belts.size()+2,
          "changing planets did not restore eligible devices");
    check(!belts[0].contains("splitters")&&other[0].at("splitters")==J::array({"second-splitter","splitter"})&&
          other[0].at("splitter")==other[0].at("splitters").front(),"lost eligible splitter identities or changed the selected one");
    check(plan.form.at("device_profiles").at(0).at("defaults").at("belts").size()==other.size()-1,
          "default belts selected the same underground layer twice");
    const auto profile=catalog.resolve(plan.source,plan.form.at("options"));
    check(profile.at("startup")[0].at("name")=="constant-combinator","scripted sensor chosen for a static signal");
    bool refused=false;
    try{
        fcc::Catalog::checkEquipment(plan.source,{{"machines",J::array()},{"entities",J::array({J{{"name","unobtainable"}}})}});
    }catch(const fcc::Issue& e){refused=e.code=="DEVICE_UNAVAILABLE";}
    check(refused,"final check accepted an unavailable device");
    items.at("constant-combinator")["locked"]=true;
    plan=compiler.prepare(doc);
    auto early=catalog.resolve(plan.source,plan.form.at("options"));
    for(const auto& b:early.at("belts"))check(b.at("open_inlet")==true,"unavailable marker was replaced by a sensor");
}
}

int main(){
    try{
        equipmentEligibility(J::parse(fcc::resource("FCC_EXAMPLE_JSON")));
        pipePairs(J::parse(fcc::resource("FCC_EXAMPLE_JSON")));
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
