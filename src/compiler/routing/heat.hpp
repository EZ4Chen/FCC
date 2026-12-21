#pragma once
#include "placement/place.hpp"

namespace physical::heating {

// A socket needs the exact adjacent pipe. A freezable entity needs a
// pipe within heating radius of any tile of its physical footprint.
struct Load {
    Point lo,hi;
    double watts,minimum;
    int entity;
    bool process;
    template<class F> void each(const FactoryState& s,F f)const{
        for(int y=max(0,lo.y);y<=min(s.height-1,hi.y);++y)
        for(int x=max(0,lo.x);x<=min(s.width-1,hi.x);++x)f(Point{x,y});
    }
};
inline vector<Load> loads(const Problem& p,const FactoryState& s){
    const auto& h=*p.heat;
    vector<Load> out;
    Point margin{h.radius,h.radius},unit{1,1};
    auto warm=[&](const string& name,int entity,Point a,Point z){
        auto it=h.loads.find(name);
        if(it!=h.loads.end())out.push_back({a-margin,z+margin,it->second,30.,entity,false});
    };
    for(int i=0;i<int(s.machines.size());++i){
        auto& m=p.module(i);
        auto& at=s.machines[i];
        if(m.heatSocket){
            Point port=at.origin+rotateBy(*m.heatSocket,at.turn)-corner(m.dimensions,at.turn);
            out.push_back({port,port,m.watts*at.load/m.cap,m.workingTemperature,i+1,true});
        }
        warm(m.name,i+1,at.origin,at.origin+m.extent(at.turn)-unit);
    }
    for(int i=0;i<int(s.assets.size());++i){
        auto& a=s.assets[i];
        int n=p.hw.side(a.name);
        auto last=a.branchSide?a.other():p.hw.twoTiles(a.name)?secondCell(a.p,a.dir):a.p+Point{n-1,n-1};
        warm(p.hw.prototype(a.name),int(s.machines.size())+i+1,{min(a.p.x,last.x),min(a.p.y,last.y)},
             {max(a.p.x,last.x),max(a.p.y,last.y)});
    }
    return out;
}

// Grow from accessible edges. Each new run becomes a zero-distance
// source. Use another edge only if the existing pipes cannot reach a load.
inline void route(const Problem& p,FactoryState& s,Board& b,bool planning=false){
    if(!p.heat)return;
    auto demand=loads(p,s);
    if(planning){
        // A dedicated terminal's tap cannot move once its arm is placed.
        // Shared supplies and returns still need room for a through route.
        Point radius{p.heat->radius,p.heat->radius};
        for(auto& t:s.tracks)for(auto& tap:t.taps)if(tap.machine>=0&&abs(tap.amount+p.boundary.at(t.key))<=eps)
            demand.push_back({tap.p-radius,tap.p+radius,0,30.,tap.machine+1,false});
    }
    vector<int> cost(b.n,INT_MAX),previous(b.n,-1);
    vector<bool> pipe(b.n);
    for(auto& a:s.assets)if(a.name==p.hw.heatPipe)pipe[b.index(a.p)]=true;
    deque<int> queue;
    auto push=[&](int i,int parent,int distance){
        if((pipe[i]||!b.wall[i])&&cost[i]>distance){
            cost[i]=distance;previous[i]=parent;queue.push_back(i);
        }
    };
    for(int d=0;d<4;d++)if(p.repeatAxis!=d%2)
        for(int i=0;i<s.lanes(d);i++){
            int u=b.index(s.edge(d,i));push(u,-1,pipe[u]?0:b.n);
        }
    auto expand=[&](){
        while(!queue.empty()){
            int u=queue.front();queue.pop_front();
            for(int v:{u-b.w,u+1,u+b.w,u-1})push(v,u,cost[u]+int(!pipe[v]));
        }
    };
    expand();
    vector<pair<int,int>> order;
    for(int i=0;i<int(demand.size());++i){
        int ways=0;
        demand[i].each(s,[&](Point q){ways+=cost[b.index(q)]!=INT_MAX;});
        if(!ways){
            auto n=demand[i].entity-1;
            throw Blocked("heat coverage",-1,n<int(s.machines.size())?p.module(n).name:s.assets.at(n-s.machines.size()).name);
        }
        order.emplace_back(ways,i);
    }
    ranges::sort(order);
    for(auto [ways,index]:order){
        int best=-1;
        demand[index].each(s,[&](Point q){
            int u=b.index(q);
            if(best<0||cost[u]<cost[best])best=u;
        });
        for(int at=best;at>=0&&cost[at]>0;at=previous[at]){
            if(!pipe[at]){
                auto q=b.point(at);
                b.claim(q,s.add(q,p.hw.heatPipe));pipe[at]=true;
            }
            cost[at]=0;queue.push_back(at);
        }
        expand();
    }
}

// Reconstruct components from installed tiles. Diagonal contact warms a
// machine, but only cardinal neighbours conduct between heat pipes.
inline J review(const Problem& p,const FactoryState& s,set<int>* used=nullptr){
    if(!p.heat)return nullptr;
    const auto& h=*p.heat;
    map<Point,int> ids;
    int first=int(s.machines.size())+1;
    for(int i=0;i<int(s.assets.size());++i)if(auto& a=s.assets[i];a.name==p.hw.heatPipe){
        require(ids.emplace(a.p,i).second&&(!used||used->insert(i).second),"duplicate heat pipe");
    }
    struct Supply {
        Point inlet;
        int edge=0;
        double watts=0,minimum=0;
        int served=0;
    };
    vector<Supply> supplies;
    map<Point,pair<int,int>> network;
    for(auto& [at,id]:ids)if(!network.contains(at)){
        int d=0;
        while(d<4&&(p.repeatAxis==d%2||edgeDistance(at,d,s.width,s.height)))++d;
        if(d==4)continue;
        int index=int(supplies.size());
        supplies.push_back({at,d});
        network[at]={index,0};
        deque<Point> queue{at};
        while(!queue.empty()){
            Point u=queue.front();queue.pop_front();
            for(auto dir:delta){
                Point v=u+dir;
                if(ids.contains(v)&&network.emplace(v,pair{index,network.at(u).second+1}).second)queue.push_back(v);
            }
        }
    }
    if(ids.empty()||network.size()!=ids.size())throw Blocked("heat connection");
    double heating=0,process=0;
    for(auto& load:loads(p,s)){
        int closest=INT_MAX,group=-1;
        load.each(s,[&](Point q){
            if(auto it=network.find(q);it!=network.end()&&it->second.second<closest){
                group=it->second.first;closest=it->second.second;
            }
        });
        if(group<0)throw Blocked("heat coverage");
        auto& supply=supplies[group];
        supply.watts+=load.watts;++supply.served;
        supply.minimum=max(supply.minimum,load.minimum+(closest+int(load.process))*h.gradient);
        (load.process?process:heating)+=load.watts;
    }
    if(abs(process-h.process)>1.e-5*max(1.,h.process))throw Blocked("heat balance");
    J inlets=J::array();
    for(auto& source:supplies){
        if(!source.served||source.watts>h.capacity+eps||source.minimum>=h.maximum)throw Blocked(Conflict::Capacity,"heat capacity");
        inlets.push_back({{"entity_id",first+ids.at(source.inlet)},{"edge",edgeName[source.edge]},
                          {"watts",source.watts},{"minimum_temperature",source.minimum},{"served",source.served}});
    }
    return {{"process_watts",process},{"heating_watts",heating},{"planned_heating_watts",h.heating},
            {"watts",heating+process},{"pipes",ids.size()},{"inlets",move(inlets)}};
}
}
