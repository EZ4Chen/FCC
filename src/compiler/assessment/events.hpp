#pragma once
#include "assessment/variability.hpp"

namespace fcc::assessment {
inline bool needsSimulation(const J& ir,const J& layout){
    return ir.contains("risk_horizon")||layout.contains("freshness")||
           (layout.contains("sorting")&&layout.at("sorting").at("summary").at("by_quality")==true);
}
// Only a strict improvement on comparable, completed runs may replace
// the economic recommendation. A gain on one axis cannot buy another risk.
inline bool safer(const J& a,const J& b){
    if(a.at("truncated")==true||b.at("truncated")==true||a.contains("restart")!=b.contains("restart"))return false;
    for(auto key:{"seed","seconds","trials"})if(a.at(key)!=b.at(key))return false;
    if(a.at("steady")<b.at("steady"))return false;
    bool better=a.at("steady")>b.at("steady");
    if(a.contains("restart")){
        auto& x=a.at("restart");auto& y=b.at("restart");
        if(x.at("truncated")==true||y.at("truncated")==true)return false;
        if(x.at("restarted")!=y.at("restarted")){
            if(x.at("restarted")==false)return false;
            better=true;
        }
    }
    for(auto key:{"blocked","shortage","spoiled","pending"}){
        if(a.at(key)>b.at(key))return false;
        better|=a.at(key)<b.at(key);
    }
    return better;
}
// Screening evidence for an installed layout. Never changes the static
// proof, the target rates, the requested initial charges or FB acceptance.
J simulate(const J& ir,const J& layout,const Routes& routes,stop_token stop={});
}
