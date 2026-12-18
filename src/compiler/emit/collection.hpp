#pragma once
#include "placement/collection.hpp"

namespace physical {
// Export distances between successive physical cuts. A turn preserves
// the lane. The bridge between columns moves in one transverse direction,
// so tile distance includes the whole underground span and the approach.
inline J describeCollection(const Problem& p,const FactoryState& s,int first){
    auto& grid=s.collection;
    map<int,int> source;
    for(auto [machine,id,arm]:grid.sources)source[id]=machine;
    J stations=J::array();
    int inputs=0,joins=0;
    bool separate=ranges::any_of(grid.sources,[&](auto& v){return p.separate(p.module(v.machine));});
    for(auto& stage:grid.stages){
        auto& point=s.assets[stage.id];
        int tier=point.branchSide?p.hw.splitters.at(point.name):p.hw.grades.at(point.name);
        J node={{"id",first+stage.id},{"speed",p.hw.belts[tier].speed},{"from",J::array()}};
        if(point.branchSide){
            auto& k=grid.filters.at(stage.id);
            node["item"]=k.item;
            if(!k.quality.empty())node["quality"]=k.quality;
        }
        set<int> lines;
        for(int parent:stage.parents){
            auto& inlet=s.assets[parent];
            int tiles=distance(inlet.p,point.p);
            auto v=delta[inlet.dir];
            int column=v.x*inlet.p.y-v.y*inlet.p.x;
            bool fresh=lines.insert(column).second;
            J edge={{"tiles",tiles}};
            if(auto it=source.find(parent);it!=source.end()){
                auto r=s.machines[it->second].origin-inlet.p;
                edge["lane"]=int((v.x*r.y-v.y*r.x>0)^!p.module(it->second).ejection);
                edge["machine"]=it->second+1;
                if(fresh)++inputs;
            }else edge["stage"]=first+parent;
            node["from"].push_back(move(edge));
        }
        joins+=int(lines.size())-1;
        stations.push_back(move(node));
    }
    return {{"stages",move(stations)},{"summary",{{"machines",grid.sources.size()},
            {"trunks",inputs},{"filters",grid.filters.size()},{"merges",joins},
            {"outlets",grid.outlets.size()},{"by_quality",separate}}}};
}
// Walk the installed tiles, including the two distinct faces of a splitter.
// Neither the proposed order of filters nor the placement grid is evidence
// that a product can actually reach its declared handoff.
template<class At,class Supply,class Inside>
void reviewCollection(const Problem& p,const FactoryState& s,set<int>& used,map<int,Point>& discharge,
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
        auto v=delta[inlet.dir],offset=from-inlet.p;
        int side=v.x*offset.y-v.y*offset.x;
        require(side!=0&&!inlet.kind,"ambiguous mixed deposit");
        int lane=(side>0)^(arm>=0);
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
                    throw Blocked("mixed lane capacity",-1,key.item);
                if(auto end=grid.outlets.find(id);end!=grid.outlets.end()){
                    require(end->second.key.accepts(key),"sorting contamination");
                    received.at(id)[machine]+=rate;
                    break;
                }
                Point atExit=a.p;
                if(a.branchSide&&grid.filters.at(id).accepts(key))atExit=a.other();
                auto dir=delta[a.dir];
                int next=at(atExit+dir);
                if(a.kind==1){
                    next=-1;
                    for(int d=2;d<=spec.span;++d){
                        int other=at(atExit+dir*d);
                        if(other<0)continue;
                        auto& peer=s.assets[other];
                        if(peer.name!=a.name||peer.dir!=a.dir)continue;
                        if(peer.kind==2)next=other;
                        break;
                    }
                }
                if(next<0||!owned.at(next))throw Blocked("broken mixed conveyor",-1,key.item);
                auto& z=s.assets[next];
                require((z.dir+2)%4!=a.dir&&(!(z.branchSide||z.kind)||z.dir==a.dir)&&
                    ((z.kind==2)==(a.kind==1)),"misdirected mixed flow");
                id=next;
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
