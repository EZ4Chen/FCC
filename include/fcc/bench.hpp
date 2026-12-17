#pragma once
#include <fcc/model.hpp>

namespace fcc {
J audit(const J& ir,const J& profile,const J& layout,const J& metrics);
void auditRates(const J& ir,J& observation);
} // namespace fcc
