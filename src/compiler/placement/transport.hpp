#pragma once
#include <algorithm>
#include <limits>
#include <cmath>
#include <functional>
#include <map>
#include <queue>
#include <vector>

namespace physical {
// Capacitated, directed flow. Each physical resource has its own residual
// pair, including parallel arms. An arc handle survives growth of the graph.
struct CapacityFlow {
    struct Edge { int from,index; };
    struct Arc { int to,back; double room; };
    std::vector<std::vector<Arc>> graph;
    int source,sink;
    explicit CapacityFlow(int n=0):graph(n+2),source(n),sink(n+1){}
    int node(){graph.emplace_back();return int(graph.size())-1;}
    Edge link(int a,int b,double capacity,double initial=0.){
        int i=int(graph[a].size()),j=int(graph[b].size());
        graph[a].push_back({b,j,std::max(0.,capacity-initial)});
        graph[b].push_back({a,i,initial});
        return {a,i};
    }
    double amount(Edge e)const{
        auto& a=graph[e.from][e.index];
        return graph[a.to][a.back].room;
    }
    double solve(double tolerance){
        double sent=0;
        while(auto q=augment(source,sink,tolerance,std::numeric_limits<double>::infinity()))sent+=q;
        return sent;
    }
    // After saturating the supply and demand arcs, an unused selected link
    // can be made positive iff there is a residual return path. A strict
    // fraction leaves previous positive arcs positive. Never change margins.
    bool open(Edge e){
        if(amount(e)>0)return true;
        auto& a=graph[e.from][e.index];
        if(a.room<=0)return false;
        double q=augment(a.to,e.from,0.,a.room,true);
        a.room-=q;graph[a.to][a.back].room+=q;
        return q>0;
    }
private:
    std::vector<Edge> parent;
    std::vector<int> queue;
    double augment(int start,int end,double tolerance,double amount,bool cycle=false){
        parent.assign(graph.size(),{-1,-1});
        queue.clear();queue.push_back(start);parent[start].from=start;
        for(size_t k=0;k<queue.size()&&parent[end].from<0;++k){
            int u=queue[k];
            for(int i=0;i<int(graph[u].size());++i){
                auto& a=graph[u][i];
                if(parent[a.to].from>=0||a.room<=tolerance)continue;
                if(cycle&&(a.to==source||a.to==sink))continue;
                parent[a.to]={u,i};queue.push_back(a.to);
            }
        }
        if(parent[end].from<0)return 0;
        for(int v=end;v!=start;v=parent[v].from){
            auto [u,i]=parent[v];
            amount=std::min(amount,graph[u][i].room);
        }
        if(cycle)amount*=.5;
        for(int v=end;v!=start;v=parent[v].from){
            auto [u,i]=parent[v];
            auto& a=graph[u][i];
            a.room-=amount;graph[v][a.back].room+=amount;
        }
        return amount;
    }
};

// One material, fixed directed ports. A separate vertex after each tap
// makes its outgoing arc exactly the inventory on that prefix. Conservation
// at each device fixes its net rate even across several parallel belts.
struct TransferFlow {
    struct Load {CapacityFlow::Edge edge;double* value;};
    CapacityFlow flow;
    struct Pin {int node;double balance;};
    // Consuming and producing the same material are distinct obligations.
    // Netting them at a single vertex would silently cancel a return.
    std::map<std::pair<int,bool>,Pin> pins;
    std::vector<Load> loads;
    int pin(int machine,double balance){
        auto [it,fresh]=pins.try_emplace(std::pair{machine,balance>0});
        if(fresh)it->second.node=flow.node();
        it->second.balance+=balance;
        return it->second.node;
    }
    void hand(int from,int to,double& rate,double cap){
        int a=pin(from,rate),b=pin(to,-rate);
        loads.push_back({flow.link(a,b,cap),&rate});
    }
    int tap(int previous,int machine,double& rate,double cap,double segment){
        int at=flow.node(),id=pin(machine,rate);
        if(previous>=0)flow.link(previous,at,segment);
        auto e=rate>0?flow.link(id,at,cap):flow.link(at,id,cap);
        loads.push_back({e,&rate});
        return at;
    }
    // Commit atomically. A zero-flow station changes the discrete topology,
    // so require simultaneous positive support of all selected resources.
    bool assign(double tolerance){
        double out=0,in=0;
        for(auto [_,p]:pins){
            if(p.balance>0){flow.link(flow.source,p.node,p.balance);out+=p.balance;}
            if(p.balance<0){flow.link(p.node,flow.sink,-p.balance);in-=p.balance;}
        }
        double sent=flow.solve(0.);
        if(std::max(in,out)>sent+tolerance)return false;
        for(auto& v:loads)if(!flow.open(v.edge))return false;
        for(auto& v:loads)*v.value=std::copysign(flow.amount(v.edge),*v.value);
        return true;
    }
};

// Bipartite subproblem at a contact window. A missing contact has zero flow.
struct Transport : CapacityFlow {
    int rows;
    Transport(int n,int m):CapacityFlow(n+m),rows(n){}
    void supply(int i,double q){link(source,i,q);}
    void demand(int j,double q){link(rows+j,sink,q);}
    void contact(int i,int j,double capacity,double initial=0.){link(i,rows+j,capacity,initial);}
    template<class F>
    void eachContact(F visit)const{
        for(int i=0;i<rows;++i)for(int k=0;k<int(graph[i].size());++k){
            int dest=graph[i][k].to;
            if(dest>=rows&&dest<source)visit(i,dest-rows,amount({i,k}));
        }
    }
    Edge find(int i,int j)const{
        for(int k=0;k<int(graph[i].size());++k)if(graph[i][k].to==rows+j)return {i,k};
        return {i,-1};
    }
    double flow(int i,int j)const{
        auto e=find(i,j);
        return e.index<0?0.:amount(e);
    }
    bool activate(int i,int j){
        auto e=find(i,j);
        return e.index>=0&&open(e);
    }
};

// A transportation relaxation for ordering proposals only. Keep the
// original residual graph and all installed pin balances untouched.
// Rows and columns carry gross rates. Costs are nonnegative tile lengths.
struct DeliveryArc {int source,sink;double amount;};
template<class Distance>
inline std::vector<DeliveryArc> nearbyDeliveries(const std::vector<double>& supply,
        const std::vector<double>& demand,Distance distance,double tolerance){
    int n=int(supply.size()),m=int(demand.size());
    Transport t(n,m);
    std::vector<int> prices;
    double need=0,available=0;
    for(int j=0;j<m;++j){t.demand(j,demand[j]);need+=demand[j];}
    for(int i=0;i<n;++i){
        t.supply(i,supply[i]);available+=supply[i];
        for(int j=0;j<m;++j){
            t.contact(i,j,std::min(supply[i],demand[j]));
            prices.push_back(distance(i,j));
        }
    }
    if(std::abs(need-available)>tolerance)return {};
    // Successive shortest augmenting paths. Potentials keep the residual
    // reverse arcs usable so that a nearby first choice can be undone.
    using Cost=long long;
    constexpr Cost inf=std::numeric_limits<Cost>::max();
    std::vector<Cost> potential(t.graph.size()),dist(t.graph.size());
    std::vector<CapacityFlow::Edge> prev(t.graph.size());
    while(need>tolerance){
        using Step=std::pair<Cost,int>;
        std::priority_queue<Step,std::vector<Step>,std::greater<>> queue;
        std::fill(dist.begin(),dist.end(),inf);
        dist[t.source]=0;
        queue.emplace(0,t.source);
        while(!queue.empty()){
            auto [d,u]=queue.top();queue.pop();
            if(dist[u]!=d)continue;
            for(int k=0;k<int(t.graph[u].size());++k){
                auto& a=t.graph[u][k];
                if(a.room<=0.)continue;
                int v=a.to,price=0;
                if(u<t.source&&v<t.source)
                    price=u<n?prices[u*m+v-n]:-prices[v*m+u-n];
                Cost next=d+price+potential[u]-potential[v];
                if(next>=dist[v])continue;
                dist[v]=next;prev[v]={u,k};
                queue.emplace(next,v);
            }
        }
        if(dist[t.sink]==inf)return {};
        for(size_t i=0;i<dist.size();++i)if(dist[i]!=inf)potential[i]+=dist[i];
        double amount=need;
        for(int v=t.sink;v!=t.source;v=prev[v].from)
            amount=std::min(amount,t.graph[prev[v].from][prev[v].index].room);
        for(int v=t.sink;v!=t.source;v=prev[v].from){
            auto& a=t.graph[prev[v].from][prev[v].index];
            a.room-=amount;t.graph[v][a.back].room+=amount;
        }
        need-=amount;
    }
    std::vector<DeliveryArc> delivered;
    t.eachContact([&](int i,int j,double q){if(q>0.)delivered.push_back({i,j,q});});
    return delivered;
}
}
