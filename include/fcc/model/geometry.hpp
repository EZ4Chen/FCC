#pragma once
#include <limits>

namespace fcc::geometry {
inline constexpr int gridCells=300000;
// Squared distances are summed on two axes in half-tile coordinates.
inline constexpr int axisLimit=std::numeric_limits<short>::max()/2;
constexpr bool fits(int w,int h){
    return w>0&&h>0&&w<=axisLimit&&h<=axisLimit&&w<=gridCells/h;
}
}
