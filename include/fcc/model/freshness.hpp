#pragma once
#include <algorithm>
#include <cmath>
#include <limits>

namespace fcc::freshness {
struct Exposure {
    double life;      // seconds for a newly made item
    double transit;   // moving belts, arm travel and fixed waits
    double waiting;   // mean queued items, excluding items in transit
    double arrival(double entry,double rate)const{
        return entry-(transit+waiting/rate)/life;
    }
    // R = q * (f - (travel + queue/q)/life), in fresh equivalents/s.
    double required(double equivalent,double entry)const{
        double usable=entry-transit/life;
        return usable>0?(equivalent+waiting/life)/usable:std::numeric_limits<double>::infinity();
    }
    double minimum(double equivalent,double capacity)const{
        return transit/life+(equivalent+waiting/life)/capacity;
    }
};
inline double product(double inherited,double seconds,double life,double spoiled,bool fixed,bool reset){
    double initial=(fixed?1.:inherited)*(1.-spoiled);
    double left=initial-seconds/life;
    return left>0&&reset?1.:left;
}
}
