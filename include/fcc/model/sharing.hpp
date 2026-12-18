#pragma once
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
inline Feeds feeds(const nlohmann::json& ir){
    Feeds result;
    const bool quota=ir.value("regulation","off")=="quota";
    const auto& nets=ir.at("nets");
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
        if(outputs.empty())continue;
        // Co-products cannot be driven independently. One machine has
        // only one input stream even when several products leave it.
        for(const auto& pin:row.at("ports"))if(pin.at("side")=="in"){
            auto key=pin.at("net").get<std::string>();
            if(!quota||nets.at(key).at("kind")=="fluid")result[key][index]=outputs;
        }
    }
    std::erase_if(result,[](const auto& entry){
        const auto& users=entry.second;
        for(auto& [_,item]:users)if(item!=users.begin()->second)return false;
        return true;
    });
    return result;
}
}
