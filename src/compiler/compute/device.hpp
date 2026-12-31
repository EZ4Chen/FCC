#pragma once
#include "cuda/guide.hpp"
#include <cstdint>
#include <string>

namespace compute {
// A bit at (direction, origin, length - 2) means both ordinary surface
// cells are clear. Request endpoints are handled by the caller.
std::vector<uint32_t> outlets(guide::Grid,int cells);
void reverseLabels(guide::Grid,int cells,const Request*,int count,int* labels);
std::string deviceName();
}
