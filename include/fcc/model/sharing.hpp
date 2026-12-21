#pragma once
#include <fcc/model/retention.hpp>
#include <nlohmann/json.hpp>
#include <map>
#include <set>
#include <string>

namespace fcc::sharing {
// One terminal recipe can be split across many Planner rows. They all
// serve the same demand. Only distinct deliveries can compete indefinitely
// when the player keeps taking both products off the line.
using Delivery=std::set<std::string>;
using Consumers=std::map<int,Delivery>;
using Feeds=std::map<std::string,Consumers>;
inline Feeds feeds(const nlohmann::json& ir,const retention::Rules& stock){
    Feeds result;
    const auto& nets=ir.at("nets");
    // A free outlet competes for flow, not inventory. Its physical
    // endpoint is added only on the belt or pipe that actually feeds it.
    auto exported=[&](const std::string& k){
        return nets.at(k).at("demand")>0&&!stock.contains(k);
    };
    // In strong mode a competing branch can be several recipes away
    // from its delivery. Propagate demand identities back through the
    // recipe graph. Sets also make cycles and co-products converge.
    std::map<std::string,Delivery> targets;
    for(auto& [key,net]:nets.items())
        if(net.at("demand")>net.value("surplus",0.))targets[key].insert(key);
    if(ir.value("signals","auto")=="strong"){
        bool changed=true;
        while(changed){
            changed=false;
            for(auto& row:ir.at("modules")){
                Delivery out;
                if(row.contains("service"))out.insert(row.at("service").at("key").get<std::string>());
                for(auto& pin:row.at("ports"))if(pin.at("side")=="out"){
                    auto& keys=targets[pin.at("net").get<std::string>()];
                    out.insert(keys.begin(),keys.end());
                }
                if(out.empty())continue;
                for(auto& pin:row.at("ports"))if(pin.at("side")=="in"){
                    auto& keys=targets[pin.at("net").get<std::string>()];
                    auto before=keys.size();
                    keys.insert(out.begin(),out.end());
                    changed|=before!=keys.size();
                }
            }
        }
    }
    int index=-1;
    for(const auto& row:ir.at("modules")){
        ++index;
        Delivery outputs;
        if(row.contains("service"))outputs.insert(row.at("service").at("key").get<std::string>());
        for(const auto& pin:row.at("ports"))if(pin.at("side")=="out"){
            auto key=pin.at("net").get<std::string>();
            const auto& keys=targets[key];
            outputs.insert(keys.begin(),keys.end());
        }
        // A delivery clock constrains completions, not upstream withdrawals.
        // Keep every user's delivery set until the installed routes and peak
        // rates can establish which withdrawals actually compete.
        for(const auto& pin:row.at("ports"))if(pin.at("side")=="in"){
            auto key=pin.at("net").get<std::string>();
            if(!outputs.empty()||exported(key))result[key][index]=outputs;
        }
        if(row.contains("fuel")){
            auto key=row.at("fuel").at("net").get<std::string>();
            if(exported(key))result[key][index]=outputs;
        }
    }
    std::erase_if(result,[&](const auto& entry){
        if(exported(entry.first))return false;
        const auto& users=entry.second;
        for(auto& [_,item]:users)if(item!=users.begin()->second)return false;
        return true;
    });
    return result;
}
}
