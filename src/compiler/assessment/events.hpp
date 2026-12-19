#pragma once
#include "assessment/variability.hpp"

namespace fcc::assessment {
inline bool needsSimulation(const J& ir,const J& layout){
    return ir.contains("risk_horizon")||layout.contains("freshness")||
           (layout.contains("sorting")&&layout.at("sorting").at("summary").at("by_quality")==true);
}
// Screening evidence for an installed layout. Never changes the static
// proof, the target rates, the requested initial charges or FB acceptance.
J simulate(const J& ir,const J& layout,const Routes& routes,stop_token stop={});
}
