#pragma once
#include "search/state.hpp"

namespace physical {
inline double halfSwing(const Problem& p,const FactoryState& s,int id){
    if(id<0)return 0.;
    auto& a=s.assets.at(id);
    return .5/a.stroke.swings(p.hw.at(a.name));
}
// The distance between paired underground endpoints belongs to this belt.
// Splitter branches begin at their own origin on the measured trunk.
struct BeltSpan {
    struct Position {double seconds=0,slots=0;int tier=0;};
    map<Point,Position> positions;
    Position end;
    double speed=numeric_limits<double>::infinity();
    double slots=0;
    BeltSpan(const Problem& p,const FactoryState& s,const Circuit& c){
        auto measure=[&](const vector<int>& path,Position current){
            for(size_t i=0;i<path.size();++i){
                auto& a=s.assets.at(path[i]);
                int tier=a.branchSide?p.hw.splitters.at(a.name):p.hw.grades.at(a.name);
                double rate=p.hw.capacity(c.key,tier,true);
                speed=min(speed,rate);
                current.tier=tier;
                positions[a.p]=current;
                int tiles=i+1==path.size()?1:max(1,distance(a.p,s.assets.at(path[i+1]).p));
                double carried=tiles*8.*p.hw.layers(c.key);
                current.seconds+=carried/rate;
                current.slots+=carried;
                slots+=carried;
            }
            return current;
        };
        end=measure(c.path,{});
        for(auto& b:c.branches)measure(b.path,positions.at(s.assets[b.splitter].p));
    }
    // Integrate travel over the amount actually carried on each segment.
    // Summing source and sink times also handles many-to-many belts.
    J describe(const Problem& p,const FactoryState& s,const Circuit& c)const{
        double time=c.output*end.seconds,flow=c.output;
        bool shared=false;
        for(int track:c.tracks){
            auto& t=s.tracks.at(track);
            shared|=t.mate>=0;
            for(auto& tap:t.taps){
                double amount=s.researchRate(p,c.key,tap.machine,tap.amount);
                time+=abs(amount)*halfSwing(p,s,tap.arm)-amount*positions.at(tap.p).seconds;
                if(amount<0)flow-=amount;
            }
        }
        return {{"seconds",flow>0?max(0.,time/flow):0.},{"rate",flow},{"slots",slots/(shared?2:1)},
                {"input",s.inletRate(p,c)},{"output",c.output}};
    }
};
}
