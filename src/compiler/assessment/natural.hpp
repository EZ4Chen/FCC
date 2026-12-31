#pragma once
#include <fcc/common.hpp>

namespace fcc::assessment {
// Conditional trace for the installed input contacts. No feasibility verdict.
J natural(const J& layout,const J& scenario=J::object(),bool trace=false);
}
