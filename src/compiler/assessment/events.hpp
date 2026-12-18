#pragma once
#include "assessment/variability.hpp"

namespace fcc::assessment {
// Screening evidence for an installed layout. Never changes the static
// proof, the target rates, the requested initial charges or FB acceptance.
J simulate(const J& ir,const J& layout,const Routes& routes,stop_token stop={});
}
