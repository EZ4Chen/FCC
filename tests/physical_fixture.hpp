#pragma once
#include <fcc/compiler.hpp>
#include "physical.hpp"
#include "emit/blueprint.hpp"

namespace test {
using namespace fcc;
struct Physical {
    J ir,hardware;
    explicit Physical(const J& source){
        auto plan=Compiler({}).prepare(source);
        ir=fcc::apply(plan.source,plan.form.at("settings"));
        hardware=Catalog{}.resolve(ir,plan.form.at("options"));
    }
    J search()const{return invokePhysical(ir,hardware,searchSettings(ir),false);}
    Result replay(const J& placement)const{
        auto report=invokePhysical(ir,hardware,placement,true);
        auto result=materialize(ir,hardware,placement,report);
        Progress progress{[](auto){},[](bool,int){},{}};
        auto actual=Compiler({}).verify(result.design,"static",progress);
        ensure(actual.layout==result.layout&&actual.code==result.code,"independent verification changed the installation");
        return actual;
    }
};
} // namespace test
