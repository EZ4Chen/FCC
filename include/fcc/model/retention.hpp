#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace retention {
enum class Port { none, incoming, returned, recycle, internal, dispatch };
struct Rule {
    bool fluid=false,exported=false,returned=false,deficit=false;
    int first=0,minimum=0,cycle=0,stack=0;
    double fresh=0,back=0,feed=0,local=0,delivery=0;
    // Positive ports leave the shared inventory. Fresh supply must not
    // block a net consumer's returned items. A productive loop gives its
    // own machines a separate, unconditional feed before any other user.
    std::map<Port,double> ports()const{
        std::map<Port,double> cuts;
        auto add=[&](Port role,double q){if(std::abs(q)>1.e-9)cuts.emplace(role,q);};
        add(Port::incoming,-fresh-(deficit?0.:back));
        if(deficit)add(Port::returned,-back);
        else add(Port::recycle,feed);
        add(Port::internal,local+(deficit?feed:0.));
        add(Port::dispatch,delivery);
        return cuts;
    }
};
using Rules=std::map<std::string,Rule>;
// Gross, per-craft withdrawal sizes determine the first batch. In contrast,
// expected production and planned crafts determine transport demand. Never
// subtract a return before sizing the two physical arms of a recycling step.
inline Rules derive(const nlohmann::json& ir){
    Rules rules;
    std::map<std::string,double> first;
    for(auto& m:ir.at("modules")){
        std::map<std::string,std::pair<double,double>> rates;
        for(auto& pin:m.at("ports")){
            auto& flow=rates[pin.at("net").get<std::string>()];
            (pin.at("side")=="out"?flow.second:flow.first)=pin.at("amount").get<double>();
        }
        if(m.contains("fuel")){
            auto& fuel=m.at("fuel");
            rates[fuel.at("net").get<std::string>()].first+=fuel.at("amount").get<double>();
        }
        for(auto& [key,flow]:rates){
            auto [take,give]=flow;
            auto& r=rules[key];
            double crafts=m.at("crafts");
            if(take>0){
                // Item hands take whole items per device. Fluids share a
                // continuous volume and only the combined sensor is integral.
                bool fluid=ir.at("nets").at(key).at("kind")=="fluid";
                double batch=(fluid?take:std::ceil(take-1.e-9))*m.at("count").get<int>();
                first[key]+=batch;
                if(!(first[key]>=0&&first[key]<=1.e9))throw std::invalid_argument("首批投料超出可计量范围 "+key);
                r.first=std::max(1,int(std::ceil(first[key]-1.e-9)));
                if(give>0){
                    r.returned=true;r.deficit|=take>give+1.e-8;
                    r.cycle+=int(batch);
                    r.back+=give*crafts;r.feed+=take*crafts;
                }else r.local+=take*crafts;
            }else r.fresh+=give*crafts;
        }
    }
    for(auto it=rules.begin();it!=rules.end();){
        const auto& k=it->first;
        auto& r=it->second;
        auto& n=ir.at("nets").at(k);
        r.fluid=n.at("kind")=="fluid";
        r.exported=n.at("demand")>0&&r.first>0;
        r.fresh+=n.at("supply").get<double>();
        // A closed, exactly returned seed without an outlet remains local.
        if(!r.exported&&(r.fluid||!r.returned||(!r.deficit&&r.local==0&&r.fresh==0))){
            it=rules.erase(it);continue;
        }
        r.stack=n.value("stack_size",0);
        r.delivery=n.at("demand");
        r.minimum=r.first;
        if(ir.contains("outlet_reserves")&&ir.at("outlet_reserves").contains(k))
            r.minimum=ir.at("outlet_reserves").at(k).get<int>();
        ++it;
    }
    return rules;
}
inline bool uses(const Rules& rules,bool fluid){
    for(auto& [_,r]:rules)if(r.fluid==fluid)return true;
    return false;
}
}
