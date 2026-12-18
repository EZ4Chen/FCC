#pragma once
#include <fcc/model/probability.hpp>

namespace fcc::assessment {
struct Route {
    double belt=0,boxes=0,stop=0,seconds=0;
    double capacity()const{return boxes>0?boxes:belt;}
};
using Routes=map<string,Route>;
Routes measuredRoutes(const J& ir,const J& layout);
J variability(const J& ir,const Routes& routes);
}
