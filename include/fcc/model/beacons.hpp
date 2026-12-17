#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fcc/model/rates.hpp>

namespace fcc::beacons {
using Json=nlohmann::json;

inline bool measured(const Json& row){
    if(!row.contains("beacon"))return false;
    const auto& b=row.at("beacon");
    return b.contains("profile")&&std::ranges::any_of(b.at("profile"),[&](const Json& v){
        return v.at("count")>0&&v.at("count")!=b.at("count");
    });
}
inline bool available(const Json& ir){
    return std::ranges::any_of(ir.at("modules"),measured);
}
inline bool optimize(const Json& ir){
    return ir.value("optimize_beacons",true)&&available(ir);
}
inline bool joint(const Json& ir){
    return !ir.value("fixed_machines",true)&&optimize(ir);
}

// Use an actual reading as the uniform starting point for a smaller bank.
// The final layout must still prove every hit and every individual load.
inline int required(const Json& row,double speed){
    return rates::required(row.at("crafts"),speed/row.at("cycle").get<double>());
}
inline const Json* reading(const Json& row,int machines){
    if(measured(row))for(auto& v:row.at("beacon").at("profile"))
        if(v.at("count")>0&&required(row,v.at("speed"))<=machines)return &v;
    return nullptr;
}
} // namespace fcc::beacons
