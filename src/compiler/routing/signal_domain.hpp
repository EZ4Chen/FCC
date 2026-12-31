#pragma once
#include "search/state.hpp"
#include <queue>

namespace physical {
// Stock normally uses green. Red can also carry return counts or a
// separate tank reading. Relays share wires only for distinct signals.
struct ReservePin {
    Point center2;
    double reach;
    bool reaches(const ReservePin& b)const{
        Point d=center2-b.center2;
        return hypot(double(d.x),double(d.y))<=2*min(reach,b.reach)+eps;
    }
};

// Undirected geometric possibility graph. Membership of a connected
// component is not ownership of a colour. Only installed wires join nets.
struct SignalDomain {
    using Pins=map<int,ReservePin>;
    Pins pins;
    set<int> relays;
    map<int,vector<int>> adj;
    explicit SignalDomain(Pins points,set<int> poles):pins(move(points)),relays(move(poles)){
        vector<int> sorted;
        for(auto& [id,pin]:pins){sorted.push_back(id);adj[id];}
        ranges::sort(sorted,{},[&](int i){return pair{pins.at(i).center2.x,i};});
        for(size_t i=0;i<sorted.size();i++){
            int a=sorted[i];
            auto& p=pins.at(a);
            for(size_t j=i+1;j<sorted.size();j++){
                int b=sorted[j];
                auto& q=pins.at(b);
                if(q.center2.x-p.center2.x>2*p.reach+eps)break;
                if(!p.reaches(q))continue;
                adj[a].push_back(b);adj[b].push_back(a);
            }
        }
    }
    struct Tree {
        vector<pair<int,int>> edges;
        set<int> used,reachable;
        int missing=0;
    };
    // A terminal can carry its own signal, never a foreign one. Build
    // one shortest-path tree, then keep only ancestors of actual sinks.
    Tree route(int source,const set<int>& terminals,const set<int>& taken,
               const map<int,int>& pressure={})const{
        Tree result;
        using Step=pair<int,int>;
        priority_queue<Step,vector<Step>,greater<>> queue;
        map<int,Step> path;
        path[source]={0,source};queue.emplace(0,source);
        while(!queue.empty()){
            auto [cost,i]=queue.top();queue.pop();
            if(!result.reachable.insert(i).second)continue;
            for(int j:adj.at(i)){
                if(taken.contains(j)||(!relays.contains(j)&&!terminals.contains(j)))continue;
                int next=cost+1+(pressure.contains(j)?pressure.at(j):0);
                if(path.contains(j)&&path.at(j).first<=next)continue;
                path[j]={next,i};queue.emplace(next,j);
            }
        }
        for(int end:terminals){
            if(!path.contains(end)){result.missing=end;break;}
            for(int i=end;i!=source&&result.used.insert(i).second;){
                int prev=path.at(i).second;
                result.edges.emplace_back(prev,i);
                i=prev;
            }
        }
        result.used.insert(source);
        return result;
    }
    pair<int,int> gap(const Tree& t,const set<int>& terminals,const set<int>& taken)const{
        auto other=route(t.missing,terminals,taken);
        pair<int,int> best{*t.reachable.begin(),t.missing};
        int64_t cost=INT64_MAX;
        for(int a:t.reachable)for(int b:other.reachable){
            auto d=pins.at(a).center2-pins.at(b).center2;
            int64_t n=int64_t(d.x)*d.x+int64_t(d.y)*d.y;
            if(n<cost){cost=n;best={a,b};}
        }
        return best;
    }
};
}
