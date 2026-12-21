#pragma once
#include <fcc/common.hpp>

namespace fcc::signals {
// Inspect precisely the entities and links which will be serialized.
// The installation supplies physical observations, not a program to replay.
J assess(const J& ir,const J& layout,const J& entities,const J& links);
}
