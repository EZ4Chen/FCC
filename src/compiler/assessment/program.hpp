#pragma once
#include "assessment/wires.hpp"
#include <fcc/common.hpp>
#include <optional>

namespace fcc::signals {
// Channels are typed: fluid temperature is absent from Factorio signals,
// whereas item quality is part of the identity.
struct Signal {
    string type,name,quality="normal";
    auto operator<=>(const Signal&)const=default;
};
inline Signal signalOf(const J& value){
    return {value.value("type","item"),str(value.at("name")),value.value("quality","normal")};
}
inline int colors(const J& field,const char* key){
    if(!field.contains(key))return 3;
    auto& mask=field.at(key);
    return int(mask.at("red")==true)+2*int(mask.at("green")==true);
}
// A perturbation specifies a physical reader and the expected direction
// of the response. The controller itself is evaluated from its instructions.
struct Level {
    vector<int> readers;
    Signal signal;
    int threshold;
    bool above;
};
struct Probe {
    enum Kind { Stock, Clock, Share, Latch, Counter, Growth, Outlet } kind=Stock;
    vector<Level> levels;
    optional<Signal> pulse;
    int memory=0,amount=0,increment=0,phase=0,arrival=0;
    bool local=false,debited=false;
};
// Each source sees a different ordered list of possible withdrawals.
// An unmetered outlet has no actuator but still has a physical position.
struct FeedProbe {
    struct Visit {
        int ticks,arm;
        size_t group;
        int pulse;
        vector<pair<int,bool>> forks; // root to leaf, true takes the side output
    };
    struct Input {int reader;double rate;vector<Visit> visits;};
    Signal item;
    vector<Input> inputs;
    vector<double> fractions;
    vector<int> gates;
};
struct Program {
    Conductors wires;
    map<int,const J*> behaviors;
    map<pair<int,Signal>,vector<int>> writers;
    map<int,set<int>> edges;
    set<int> actuators,logic;
    map<int,Probe> probes;
    vector<FeedProbe> feeds;
    const J& behavior(int id)const{
        static const J empty=J::object();
        auto it=behaviors.find(id);
        return it==behaviors.end()?empty:*it->second;
    }
    // Multiplicity matters. The same speaker on both selected colours
    // contributes twice. A cycle of passive poles contributes only once.
    vector<int> sources(int id,const Signal& signal,int mask=3)const{
        vector<int> result;
        for(int k:{1,2})if(k&mask){
            auto pin=wires.net.find({id,k});
            if(pin==wires.net.end())continue;
            auto v=writers.find({pin->second,signal});
            if(v!=writers.end())result.insert(result.end(),v->second.begin(),v->second.end());
        }
        ranges::sort(result);
        return result;
    }
};
J feedback(const Program& program,const J& layout);
}
