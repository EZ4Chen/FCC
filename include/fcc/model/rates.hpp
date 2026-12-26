#pragma once
#include <algorithm>
#include <cmath>

namespace fcc::rates {
// Rates can be summed over up to 4096 machines. Allow rounding at that
// scale, without granting a fixed quantity per second to small plans.
inline bool atMost(double value,double bound){
    return std::isfinite(value)&&std::isfinite(bound)&&value>=0&&bound>=0&&
           (value<=bound||value-bound<=bound*1.e-12);
}
// Compare gross incoming and outgoing quantities. Near-zero net flow
// after a withdrawal is not the scale of the rounding error.
inline bool balanced(double incoming,double change,double outgoing){
    double a=incoming+std::max(0.,change),b=outgoing+std::max(0.,-change);
    return atMost(a,b)&&atMost(b,a);
}
inline int required(double work,double capacity){
    double n=std::floor(work/capacity);
    if(!(n>=0&&n<=4096))return 4097;
    return std::max(1,int(n)+int(!atMost(work,n*capacity)));
}
}
