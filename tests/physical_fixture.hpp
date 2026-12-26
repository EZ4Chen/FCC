#pragma once
#include <fcc/compiler.hpp>
#include <fcc/model/transport_decision.hpp>
#include "physical.hpp"
#include "emit/blueprint.hpp"

namespace test {
using namespace fcc;
// Mutate the decision, not the verification result. Recompute the ordinary
// document digest so this tests the reconstruction below the envelope.
template<class Edit>
void rejectTransport(const Result& original,Edit edit,string_view reason="reconstructed transport"){
    J document=original.design;
    auto& placement=document.at("placement");
    auto& saved=placement.at("transport");
    production::Graph graph(document.at("production"));
    auto changed=logistics::Decision::read(graph,saved,true);
    edit(changed);
    auto packet=logistics::Decision::write(changed,true);
    ensure(packet!=saved,"transport edit made no change");
    saved=std::move(packet);
    document["verification"]["design"]=digest(J::array({document.at("production"),placement}));
    Progress progress{[](auto){},[](bool,int){},{}};
    try{Compiler({}).verify(document,"static",progress);}
    catch(const std::invalid_argument& e){
        ensure(string_view(e.what()).find(reason)!=string_view::npos,"wrong replay rejection: "+std::string(e.what()));
        return;
    }
    throw std::runtime_error("inconsistent transport accepted");
}
struct Physical {
    J ir,hardware;
    explicit Physical(const J& source){
        auto plan=Compiler({}).prepare(source);
        ir=fcc::apply(plan.source,plan.form.at("settings"));
        hardware=Catalog{}.resolve(ir,plan.form.at("options"));
    }
    J search()const{return invokePhysical(ir,hardware,searchSettings(ir),false);}
    Result replay(const J& placement,assessment::timing::Observations* observed=nullptr)const{
        auto report=invokePhysical(ir,hardware,placement,true,nullptr,observed);
        auto result=materialize(ir,hardware,placement,report);
        Progress progress{[](auto){},[](bool,int){},{}};
        auto actual=Compiler({}).verify(result.design,"static",progress);
        ensure(result.design.at("placement").contains("transport")&&actual.design==result.design&&
               actual.layout==result.layout&&actual.code==result.code,"independent verification changed the installation");
        return actual;
    }
};
} // namespace test
