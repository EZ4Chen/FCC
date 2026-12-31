#pragma once
#include "placement/collection.hpp"

namespace physical {
// Follow a physical belt, including turns, both splitter faces and buried
// spans. Use the same measured distances for the inventory event model.
struct MixedHop {int id,tiles;Point face;};
template<class At>
inline MixedHop followMixed(const Problem& p,const FactoryState& s,At& at,int id,bool branch){
    auto& a=s.assets.at(id);
    Point exit=branch?a.other():a.p;
    auto dir=delta[a.dir];
    int length=1;
    if(a.kind==1){
        int reach=p.hw.belts.at(p.hw.grades.at(a.name)).span;
        for(length=2;length<=reach;++length){
            int peer=at(exit+dir*length);
            if(peer<0)continue;
            auto& b=s.assets.at(peer);
            if(b.name==a.name&&b.dir==a.dir)break;
        }
        if(length>reach)throw Blocked("broken mixed conveyor");
    }
    Point face=exit+dir*length;
    int next=at(face);
    if(next<0)throw Blocked("broken mixed conveyor");
    auto& z=s.assets[next];
    if((z.dir+2)%4==a.dir||((z.branchSide||z.kind)&&z.dir!=a.dir)||((z.kind==2)!=(a.kind==1)))
        throw Blocked("misdirected mixed flow");
    return {next,length,face};
}

inline J describeCollection(const Problem& p,const FactoryState& s,int first){
    auto& grid=s.collection;
    map<Point,int> cells;
    for(int id:grid.belts){
        auto& a=s.assets[id];
        cells.emplace(a.p,id);
        if(a.branchSide)cells.emplace(a.other(),id);
    }
    auto at=[&](Point q){auto it=cells.find(q);return it==cells.end()?-1:it->second;};
    map<int,J> incoming;
    for(int id:grid.stages)incoming[id]=J::array();
    set<Point> entries,approaches;
    auto trace=[&](int parent,J source){
        int here=parent,tiles=0;
        for(size_t i=0;i<grid.belts.size();++i){
            auto hop=followMixed(p,s,at,here,false);
            here=hop.id;
            tiles+=hop.tiles;
            if(!incoming.contains(here))continue;
            approaches.insert(hop.face);
            if(source.contains("machine"))entries.insert(hop.face);
            source["tiles"]=tiles;
            incoming.at(here).push_back(move(source));
            return;
        }
        throw Blocked("cyclic mixed conveyor");
    };
    bool separate=false;
    for(auto [machine,id,arm]:grid.sources){
        auto& inlet=s.assets[id];
        auto v=delta[inlet.dir];
        auto r=(arm<0?s.machines[machine].origin:s.assets[arm].pickup(p.hw))-inlet.p;
        int lane=(v.x*r.y-v.y*r.x>0)^(arm>=0);
        trace(id,{{"machine",machine+1},{"lane",lane}});
        separate|=p.separate(p.module(machine));
    }
    J stations=J::array();
    for(int id:grid.stages){
        auto& point=s.assets[id];
        int tier=point.branchSide?p.hw.splitters.at(point.name):p.hw.grades.at(point.name);
        require(!incoming.at(id).empty(),"unfed sorting stage");
        J node={{"id",first+id},{"speed",p.hw.belts[tier].speed},{"from",move(incoming.at(id))}};
        if(point.branchSide){
            auto& k=grid.filters.at(id);
            node["item"]=k.item;
            if(!k.quality.empty())node["quality"]=k.quality;
            trace(id,{{"stage",first+id}});
        }
        stations.push_back(move(node));
    }
    return {{"stages",move(stations)},{"summary",{{"machines",grid.sources.size()},
            {"trunks",entries.size()},{"filters",grid.filters.size()},{"merges",approaches.size()-grid.stages.size()},
            {"outlets",grid.outlets.size()},{"by_quality",separate}}}};
}
// The side belongs to the incoming stream. A hand reaches across the belt,
// while an automatic outlet deposits on the near lane.
inline int collectionLane(const Asset& inlet,Point from,bool handled){
    auto v=delta[inlet.dir],offset=from-inlet.p;
    int side=v.x*offset.y-v.y*offset.x;
    require(side!=0&&!inlet.kind,"ambiguous mixed deposit");
    return (side>0)^handled;
}
// Walk the installed tiles, including the two distinct faces of a splitter.
// Neither the proposed order of filters nor the placement grid is evidence
// that a product can actually reach its declared handoff.
template<class At,class Supply,class Inside>
inline void reviewCollection(const Problem& p,const FactoryState& s,set<int>& used,map<int,Point>& discharge,
                      At at,Supply supply,Inside inside){
    auto& grid=s.collection;
    if(grid.sources.empty())return;
    vector<unsigned char> owned(s.assets.size());
    vector<array<double,2>> burden(s.assets.size());
    for(int id:grid.belts){
        require(used.insert(id).second,"duplicate mixed asset");
        owned[id]=1;
    }
    map<int,map<int,double>> received;
    for(auto& t:s.tracks)for(auto& u:t.taps)if(u.sorted>=0){
        auto& feeder=s.assets.at(u.sorted);
        auto& end=grid.outlets.at(u.sorted);
        auto& target=s.assets.at(at(u.p));
        if(feeder.p+delta[feeder.dir]!=u.p||target.kind||!p.hw.grades.contains(target.name)||
           (target.dir+2)%4==feeder.dir||end.key.item!=t.key)throw Blocked("invalid sorting handoff",t.group,t.key);
        require(received.try_emplace(u.sorted).second,"duplicate sorting outlet");
    }
    for(auto [machine,first,arm]:grid.sources){
        auto& m=p.module(machine);
        auto& inlet=s.assets.at(first);
        Point from;
        if(arm<0){
            require(m.ejection&&discharge.at(machine)==inlet.p,"automatic outlet missed belt");
            discharge.erase(machine);
            from=s.machines[machine].origin;
        }else{
            auto& a=s.assets.at(arm);
            from=a.pickup(p.hw);
            require(!m.ejection&&inside(from,machine)&&a.drop(p.hw)==inlet.p&&
                    !p.hw.at(a.name).full&&used.insert(arm).second,"invalid collection arm");
            supply(a.p);
            double total=0;
            for(auto& pin:m.pins)if(pin.amount>0)total+=pin.amount*m.cap;
            require(total<=p.hw.at(a.name).swings+eps,"mixed hand capacity exceeded");
        }
        int lane=collectionLane(inlet,from,arm>=0);
        auto deliveries=productsOf(p,m,s.machines[machine].load);
        for(auto& [key,part]:deliveries.cargo){
            double rate=part.rate[0];
            int id=first;
            for(int n=0;;++n){
                if(n>=int(grid.belts.size())||id<0||!owned.at(id))
                    throw Blocked("unconnected mixed belt",-1,key.item);
                auto& a=s.assets.at(id);
                int tier=a.branchSide?p.hw.splitters.at(a.name):p.hw.grades.at(a.name);
                auto& spec=p.hw.belts[tier];
                if((burden[id][lane]+=rate)>spec.speed/2+eps)
                    throw Blocked(Conflict::Capacity,"mixed lane capacity",-1,key.item);
                if(auto end=grid.outlets.find(id);end!=grid.outlets.end()){
                    require(end->second.key.accepts(key),"sorting contamination");
                    received.at(id)[machine]+=rate;
                    break;
                }
                bool branch=a.branchSide&&grid.filters.at(id).accepts(key);
                id=followMixed(p,s,at,id,branch).id;
            }
        }
    }
    for(int id:grid.belts)require(burden[id][0]+burden[id][1]>0,"unused mixed asset");
    for(auto& [id,exit]:grid.outlets){
        auto& flows=received.at(id);
        require(flows.size()==exit.producers.size(),"wrong sorted source count");
        for(auto [machine,q]:exit.producers)require(abs(flows.at(machine)-q)<eps,"wrong sorted flow");
    }
}
}
