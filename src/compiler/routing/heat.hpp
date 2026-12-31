#pragma once
#include "routing/thermal_balance.hpp"
#include "reuse.hpp"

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
inline vector<Load> loads(const Problem& p,const FactoryState& s,int radius){
    const auto& h=*p.heat;
    vector<Load> out;
    Point margin{radius,radius},unit{1,1};
    auto warm=[&](const string& name,int entity,Point a,Point z){
        auto it=h.loads.find(name);
        if(it!=h.loads.end())out.push_back({a-margin,z+margin,it->second,h.freezing,entity,false});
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

inline void grow(const Problem& p,FactoryState& s,Board& b,const string& pipeName,int reach,bool planning,bool branch){
    auto demand=loads(p,s,reach);
    if(planning){
        // A dedicated terminal's tap cannot move once its arm is placed.
        // Shared supplies and returns still need room for a through route.
        Point radius{reach,reach};
        for(auto& t:s.tracks)for(auto& tap:t.taps)if(tap.machine>=0&&abs(tap.amount+p.boundary.at(t.key))<=eps)
            demand.push_back({tap.p-radius,tap.p+radius,0,p.heat->freezing,tap.machine+1,false});
    }
    vector<int> cost(b.n,INT_MAX),previous(b.n,-1);
    vector<bool> pipe(b.n);
    for(auto& a:s.assets)if(a.name==pipeName)pipe[b.index(a.p)]=true;
    deque<int> queue;
    auto push=[&](int i,int parent,int distance){
        if((pipe[i]||!b.wall[i])&&cost[i]>distance){
            cost[i]=distance;previous[i]=parent;queue.push_back(i);
        }
    };
    for(int d=0;d<4;d++)if(p.repeatAxis!=d%2)
        for(int i=0;i<s.lanes(d);i++){
            int u=b.index(s.edge(d,i));push(u,-1,pipe[u]?0:branch?1:b.n);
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
            int n=demand[i].entity-1,first=int(s.machines.size());
            Blocked blocked("heat coverage",-1,n<first?p.module(n).name:s.assets.at(n-first).name);
            if(n<first)blocked.thermalMachine=n;
            else for(auto& track:s.tracks)for(auto& tap:track.taps)
                if(tap.arm==n-first&&tap.machine>=0)blocked.thermalMachine=tap.machine;
            throw blocked;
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
                b.claim(q,s.add(q,pipeName));pipe[at]=true;
            }
            cost[at]=0;queue.push_back(at);
        }
        expand();
    }
}

// Rebuild from actual asset IDs. A diagonal neighbour may warm an
// entity, but only cardinal neighbours can transmit power between pipes.
inline J review(const Problem& p,const FactoryState& s,set<int>* used=nullptr,ThermalWork* stats=nullptr){
    if(!p.heat)return nullptr;
    const auto& h=*p.heat;
    map<Point,int> ids;
    int first=int(s.machines.size())+1;
    string pipe;
    for(int i=0;i<int(s.assets.size());++i)if(auto& a=s.assets[i];p.hw.thermal.contains(a.name)){
        require(ids.emplace(a.p,i).second&&(!used||used->insert(i).second),"duplicate heat pipe");
        require(pipe.empty()||pipe==a.name,"mixed thermal profiles");
        pipe=a.name;
    }
    if(pipe.empty()){
        if(!loads(p,s,0).empty())throw Blocked("heat coverage");
        return {{"process_watts",0.},{"heating_watts",0.},{"planned_heating_watts",h.heating},
                {"watts",0.},{"pipes",0},{"inlets",J::array()}};
    }
    const auto& spec=p.hw.thermal.at(pipe);
    Network net{{},{},spec};
    for(auto& [at,id]:ids){
        int edge=-1;
        for(int d=0;d<4;++d)if(p.repeatAxis!=d%2&&!edgeDistance(at,d,s.width,s.height)){edge=d;break;}
        net.nodes.push_back({at,first+id,edge});
        id=int(net.nodes.size())-1;
    }
    for(auto& u:net.nodes)for(auto dir:delta)
        if(auto it=ids.find(u.at+dir);it!=ids.end())u.links.push_back(it->second);
    auto demand=loads(p,s,spec.radius);
    ThermalTrace trace;
    auto estimate=[&](bool multiple)->J{
        net.connect(multiple);
        double heating=0,process=0;
        for(auto& load:demand){
            int best=-1;
            load.each(s,[&](Point q){
                if(auto it=ids.find(q);it!=ids.end()){
                    int id=it->second;
                    auto rank=[&](int i){return pair{net.nodes[i].depth,net.nodes[i].load};};
                    if(best<0||rank(id)<rank(best))best=id;
                }
            });
            if(best<0)throw Blocked("heat coverage");
            auto& u=net.nodes[best];
            double minimum=load.minimum;
            if(load.process){
                auto& m=p.module(load.entity-1);
                minimum+=max(spec.gradient,m.heatGradient)+load.watts*4/(60*min(spec.specific,m.heatSpecific));
            }
            u.load+=load.watts;++u.served;
            u.minimum=max(u.minimum,minimum);
            (load.process?process:heating)+=load.watts;
        }
        if(abs(process-h.process)>1.e-5*max(1.,h.process))throw Blocked("heat balance");
        auto result=net.solve(fcc::reuseEnabled()?&trace:nullptr,multiple,stats);
        return {{"process_watts",process},{"heating_watts",heating},{"planned_heating_watts",h.heating},
                {"watts",heating+process},{"pipes",ids.size()},{"inlets",move(result.inlets)},
                {"model","steady_estimate"},{"converged",result.converged},
                {"balance_error_watts",result.residual},{"peak_watts",result.peak}};
    };
    J single;
    try{single=estimate(false);}
    catch(const Blocked& e){
        if(e.conflict!=Conflict::Capacity)throw;
        return estimate(true);
    }
    if(single.at("converged")==true)return single;
    try{
        auto shared=estimate(true);
        if(shared.at("balance_error_watts")<single.at("balance_error_watts"))return shared;
    }catch(const Blocked& e){
        if(e.conflict!=Conflict::Capacity)throw;
    }
    return single;
}

// The reservation and the finished plan use the same physical tile size.
// Compare whole installed bills. The original connected-first route and
// the nearest-boundary proposal both compete, with no fixed inlet count.
inline void route(const Problem& p,FactoryState& s,Board& b,bool planning=false){
    if(!p.heat)return;
    optional<FactoryState> selected;
    optional<Board> occupied;
    optional<Score> best;
    bool resolved=false;
    optional<Blocked> error;
    for(auto& [name,spec]:p.hw.thermal)for(bool branch:{false,true}){
        auto candidate=s;
        auto space=b;
        for(auto& a:candidate.assets)if(p.hw.thermal.contains(a.name))a.name=name;
        try{
            grow(p,candidate,space,name,spec.radius,planning,branch);
            bool ok=planning||review(p,candidate).value("converged",true);
            // Before belt routing, marker paths are still empty and no
            // finished body bounds exist. Compare the reserved bill only.
            auto cost=planning?score(p,candidate,0):score(p,candidate);
            if(!best||(ok&&!resolved)||(ok==resolved&&cost<*best)){
                selected=move(candidate);occupied=move(space);best=move(cost);resolved=ok;
            }
        }catch(const Blocked& e){error=e;}
    }
    if(!selected){
        if(error)throw *error;
        throw Blocked("heat connection");
    }
    s=move(*selected);b=move(*occupied);
}
}
