#pragma once
#include <fcc/language.hpp>
#include <fcc/model/circulation.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace retention {
// stack_size is the actual prototype limit. A player may budget fewer
// items per slot without changing recipe quantities or the game's limit.
inline int slotSize(const nlohmann::json& ir,const std::string& key){
    const auto& net=ir.at("nets").at(key);
    if(ir.contains("stack_multipliers")&&ir.at("stack_multipliers").contains(key)){
        double perSlot=net.at("stack_base").get<double>()*ir.at("stack_multipliers").at(key).get<double>();
        if(!std::isfinite(perSlot)||perSlot<1||perSlot>net.at("stack_size").get<double>()+1.e-8||
           std::abs(perSlot-std::round(perSlot))>1.e-8)
            throw std::invalid_argument(fcc::tr("无效的每格物品数量 ","Invalid items per slot: ")+key);
        return int(std::round(perSlot));
    }
    return net.value("stack_size",0);
}
enum class Port { none, incoming, returned, recycle, internal, dispatch };
struct Rule {
    bool fluid=false,exported=false,returned=false,deficit=false;
    int first=0,minimum=0,cycle=0;
    int working=0,margin=0,fill=0;
    // A deterministic self-return can fund an early withdrawal from
    // completed crafts. A multi-step cycle still needs its whole pipeline.
    std::string grower;
    int requested=0;
    int automatic()const{
        // A downstream batch is a flow requirement. Only a withdrawal
        // inside the same circulation component can consume a return.
        if(!returned)return 0;
        return grower.empty()?std::max(first,working)+margin:margin;
    }
    int protectedCycle()const{return std::max(cycle,working)+margin;}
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
inline Rules assess(const nlohmann::json& ir,const Loops& loops){
    Rules rules;
    std::map<std::string,double> first;
    for(auto& m:ir.at("modules")){
        auto id=m.at("id").get<std::string>();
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
            auto loop=loops.find(key);
            bool draws=loop!=loops.end()&&loop->second.withdrawals.contains(id);
            bool replenishes=loop!=loops.end()&&loop->second.producers.contains(id);
            if(take>0){
                // Item hands take whole items per device. Fluids share a
                // continuous volume and only the combined sensor is integral.
                bool fluid=ir.at("nets").at(key).at("kind")=="fluid";
                double batch=(fluid?take:std::ceil(take-1.e-9))*m.at("count").get<int>();
                first[key]+=batch;
                if(!(first[key]>=0&&first[key]<=1.e9))throw std::invalid_argument(fcc::tr("首批投料超出可计量范围 ","Initial charge exceeds the supported range for ")+key);
                r.first=std::max(1,int(std::ceil(first[key]-1.e-9)));
                if(draws){
                    r.returned=true;
                    r.cycle+=int(batch);
                    r.feed+=take*crafts;
                }else r.local+=take*crafts;
            }
            if(replenishes)r.back+=give*crafts;
            else r.fresh+=give*crafts;
        }
    }
    for(auto it=rules.begin();it!=rules.end();){
        const auto& k=it->first;
        auto& r=it->second;
        auto& n=ir.at("nets").at(k);
        r.fluid=n.at("kind")=="fluid";
        r.exported=n.at("demand")>0&&r.first>0;
        r.fresh+=n.at("supply").get<double>();
        r.deficit=r.feed>r.back+1.e-8;
        // A closed, exactly returned seed without an outlet remains local.
        if(!r.exported&&(r.fluid||!r.returned||(!r.deficit&&r.local==0&&r.fresh==0))){
            it=rules.erase(it);continue;
        }
        r.delivery=n.at("demand");
        // Reserve one additional, indivisible lot past the working
        // inventory. Pump delay and simultaneous picks are added later.
        if(auto loop=loops.find(k);loop!=loops.end()){
            r.working=loop->second.working;
            r.margin=loop->second.lot;
            if(!r.fluid&&!r.deficit&&loop->second.steps==1&&loop->second.withdrawals.size()==1&&
               (r.exported||r.local>0)){
                const auto& [id,lot]=*loop->second.withdrawals.begin();
                for(auto& row:ir.at("modules"))if(row.at("id")==id)
                    for(auto& pin:row.at("ports"))if(pin.at("side")=="out"&&pin.at("net")==k&&
                        !pin.contains("probability")&&!pin.value("variable_amount",false)){
                        double base=pin.value("exempt",0.);
                        double payout=base+(pin.at("amount").get<double>()-base)/(1.+row.value("bonus",0.));
                        if(payout+1.e-9>=lot+1)r.grower=id;
                    }
            }
        }
        if(ir.contains("accumulation")&&ir.at("accumulation").contains(k))
            r.fill=ir.at("accumulation").at(k).at("required");
        r.minimum=r.automatic();
        if(ir.contains("outlet_reserves")&&ir.at("outlet_reserves").contains(k))
            r.minimum=r.requested=ir.at("outlet_reserves").at(k).get<int>();
        ++it;
    }
    return rules;
}
// The settings form also lists ordinary shared outlets so players can set
// a reserve. Only active rules may allocate storage, ports and controls.
inline Rules derive(const nlohmann::json& ir,const Loops& loops){
    auto rules=assess(ir,loops);
    std::erase_if(rules,[](const auto& entry){
        const auto& r=entry.second;
        return !r.returned&&!r.requested;
    });
    return rules;
}
inline Rules derive(const nlohmann::json& ir){return derive(ir,circulation(ir));}
// The sensor reads just this tank. No pipe contents or fluid being
// processed in a machine are credited towards the one-time cutoff.
inline int cutoff(const std::string& key,const Loop& loop,double volume,double stroke,const Rules& rules){
    int floor=loop.working+loop.lot;
    double target=std::max(std::ceil(volume/4),double(loop.working))+loop.lot;
    if(auto it=rules.find(key);it!=rules.end()){
        if(it->second.minimum<floor)
            throw std::invalid_argument(fcc::tr("回路外排保留量至少需要 ","Minimum reserve before draining the loop: ")+std::to_string(floor)+" "+key);
        target=std::min(target,double(it->second.minimum));
    }
    if(!(target<=2.e9&&target+loop.working+std::ceil(4*stroke)<volume))
        throw std::invalid_argument(fcc::tr("启动液和回流余量超过储罐容量 ","Starter fluid and return reserve exceed tank capacity for ")+key);
    return int(target);
}
inline bool uses(const Rules& rules,bool fluid){
    for(auto& [_,r]:rules)if(r.fluid==fluid)return true;
    return false;
}
}
