#pragma once
#include <fcc/common.hpp>

namespace fcc::service {
// Post-measurement diagnostics only. No search decision or acceptance verdict
// is an output of this interface.
J diagnose(const J& contract,const J& report);
}
