#pragma once
#include <fcc/model/retention.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fcc::sharing {
// Reachability identifies final customers, not the conversions needed
// to serve them. Parallel copies of a conversion may share one account.
using Delivery=std::set<std::string>;
using Consumers=std::map<int,Delivery>;
// Intersection of the recipe and physical partitions. Narrowing a route
// must never merge the credit of two previously distinct obligations.
struct Claim {
    Delivery declared,region;
    int conversion=0,cut=0;
    Claim()=default;
    Claim(std::initializer_list<std::string> d):declared(d){}
    Claim(const Delivery& d):declared(d){}
    Claim(const Claim& d,const Consumers& bound,int id):Claim(d){
        if(auto i=bound.find(id);i!=bound.end())region=i->second;
    }
    auto operator<=>(const Claim&)const=default;
    Claim work()const{auto q=*this;q.cut=0;return q;}
};
// The incoming side of the same reachability relation. Later withdrawals
// can use new sources that earlier ones cannot. Only a new deposit between
// pickups changes that set, never the number of machines in a bank.
struct SupplyCuts {
    int index=0;
    bool used=false;
    void inject(){if(used)++index;used=false;}
    Claim draw(Claim q){used=true;q.cut=index;return q;}
};
using Feeds=std::map<std::string,std::map<int,Claim>>;
// The recipe graph is an upper bound on the destinations of each
// machine. Independent routes can narrow it, but a common belt or an
// output inventory shared by several routes can still reach their union.
struct Destinations {
    // A real delivery on this passage, distinct from all machine ids.
    static constexpr int outlet=-1;
    struct Leg {std::string key;std::set<int> from,to;};
    // Visit the taps in supply order. An injection can reach all later
    // consumers (including takeoff leaves), never a previous withdrawal.
    // Consecutive producers have the same downstream set.
    struct Stream {
        std::vector<Leg>& legs;
        const std::string key;
        const size_t first=legs.size();
        void put(int id){
            if(legs.size()==first||!legs.back().to.empty())legs.push_back({key,{},{}});
            legs.back().from.insert(id);
        }
        void take(int id){
            for(size_t i=first;i<legs.size();++i)legs[i].to.insert(id);
        }
    };
    std::vector<Delivery> rows;
    struct Outputs {Delivery fixed;std::map<std::string,Delivery> via;};
    std::map<int,Outputs> split;
    using Links=std::map<int,std::map<std::string,std::set<int>>>;
    Consumers bind(const std::vector<int>& owner,const std::vector<Leg>& legs)const{
        if(split.empty())return {};
        Links links;
        for(auto& leg:legs)for(int src:leg.from)if(split.contains(owner.at(src))){
            auto& users=links[src][leg.key];
            users.insert(leg.to.begin(),leg.to.end());
        }
        return refine(owner,links);
    }
    Consumers refine(const std::vector<int>& owner,const Links& links)const{
        Consumers result;
        // Descend from the declared sets. The union operation is monotone
        // even around cycles. Each change removes at least one destination.
        bool changed=true;
        while(changed){
            changed=false;
            for(auto& [id,paths]:links){
                auto& out=split.at(owner[id]);
                Delivery next=out.fixed;
                for(auto& [key,all]:out.via){
                    auto it=paths.find(key);
                    if(it==paths.end()||it->second.empty()){
                        next.insert(all.begin(),all.end());
                        continue;
                    }
                    for(int dst:it->second){
                        if(dst==outlet){
                            if(all.contains(key))next.insert(key);
                            continue;
                        }
                        const auto& goals=result.contains(dst)?result.at(dst):rows.at(owner.at(dst));
                        next.insert(goals.begin(),goals.end());
                    }
                }
                auto& current=result.contains(id)?result.at(id):rows.at(owner[id]);
                if(!next.empty()&&next.size()<current.size()&&std::ranges::includes(current,next)){
                    result[id]=std::move(next);
                    changed=true;
                }
            }
        }
        return result;
    }
};
inline Feeds feeds(const nlohmann::json& ir,const retention::Rules& stock,Destinations& routes){
    routes={};
    Feeds result;
    const auto& nets=ir.at("nets");
    // A free outlet competes for flow, not inventory. Its physical
    // endpoint is added only on the belt or pipe that actually feeds it.
    auto exported=[&](const std::string& k){
        return nets.at(k).at("demand")>0&&!stock.contains(k);
    };
    // Customers and control policy are different. An operation making
    // a final product may also supply another product through several
    // intermediate steps. Compute the reachability envelope first.
    const auto mode=ir.value("signals","auto");
    const bool strong=mode=="strong",trace=strong||mode=="auto";
    std::map<std::string,Delivery> targets;
    for(auto& [key,net]:nets.items())
        if(net.at("demand")>net.value("surplus",0.))targets[key].insert(key);
    if(trace){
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
                auto propagate=[&](const auto& pin){
                    auto& keys=targets[pin.at("net").template get<std::string>()];
                    auto before=keys.size();
                    keys.insert(out.begin(),out.end());
                    changed|=before!=keys.size();
                };
                for(auto& pin:row.at("ports"))if(pin.at("side")=="in")propagate(pin);
                if(row.contains("fuel"))propagate(row.at("fuel"));
            }
        }
    }
    // A positive multiple of the same input/output vector is the same
    // work. Keep gross sides distinct for catalysts and use qualified net
    // keys. Neither machine count nor the FP row id belongs in this key.
    using Conversion=std::map<std::pair<std::string,std::string>,double>;
    std::map<Conversion,int> conversions;
    int index=-1;
    for(const auto& row:ir.at("modules")){
        ++index;
        Delivery outputs,immediate;
        if(row.contains("service"))outputs.insert(row.at("service").at("key").get<std::string>());
        immediate=outputs;
        for(const auto& pin:row.at("ports"))if(pin.at("side")=="out"){
            auto key=pin.at("net").get<std::string>();
            const auto& keys=targets[key];
            if(keys.contains(key))immediate.insert(key);
            outputs.insert(keys.begin(),keys.end());
        }
        routes.rows.push_back(outputs);
        if(trace&&outputs.size()>1){
            Destinations::Outputs out;
            if(row.contains("service"))out.fixed.insert(row.at("service").at("key").get<std::string>());
            for(auto& pin:row.at("ports"))if(pin.at("side")=="out"){
                auto key=pin.at("net").get<std::string>();
                const auto& all=targets[key];
                // Export is an endpoint on a particular path, not a fixed
                // destination of every producer. Reservoirs, storage and
                // hydraulic components have separate contact semantics.
                if(stock.contains(key)||nets.at(key).value("kind","item")=="fluid"||
                   (exported(key)&&(all.size()==1||ir.value("delivery","belt")=="chest")))
                    out.fixed.insert(all.begin(),all.end());
                else if(!all.empty())out.via[key]=all;
            }
            if(!out.via.empty())routes.split.emplace(index,std::move(out));
        }
        // A delivery clock constrains completions, not upstream withdrawals.
        // Keep every user's delivery set until the installed routes and peak
        // rates can establish which withdrawals actually compete.
        Claim claim(strong?outputs:immediate);
        if(strong){
            Conversion c;
            auto add=[&](const std::string& side,const nlohmann::json& pin){
                c[{side,pin.at("net").get<std::string>()}]+=pin.value("amount",1.);
            };
            for(auto& pin:row.at("ports"))add(pin.at("side"),pin);
            if(row.contains("fuel"))add("fuel",row.at("fuel"));
            if(row.contains("service"))c[{"service",row.at("service").at("key").get<std::string>()}]=1;
            if(!c.empty()&&c.begin()->second>0){
                const double unit=c.begin()->second;
                for(auto& [_,v]:c)v/=unit;
            }
            claim.conversion=conversions.try_emplace(std::move(c),int(conversions.size())+1).first->second;
        }
        for(const auto& pin:row.at("ports"))if(pin.at("side")=="in"){
            auto key=pin.at("net").get<std::string>();
            if(!claim.declared.empty()||exported(key))result[key][index]=claim;
        }
        if(row.contains("fuel")){
            auto key=row.at("fuel").at("net").get<std::string>();
            if(!claim.declared.empty()||exported(key))result[key][index]=claim;
        }
    }
    std::erase_if(result,[&](const auto& entry){
        if(exported(entry.first))return false;
        const auto& users=entry.second;
        for(auto& [i,item]:users)if(item!=users.begin()->second||routes.split.contains(i))return false;
        return true;
    });
    return result;
}
}
