#pragma once
#include "fcc/model/rates.hpp"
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
    void raiseCapacity(Edge e,double capacity){
        auto& arc=graph[e.from][e.index];
        arc.room=std::max(arc.room,capacity-amount(e));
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
        double q=augment(a.to,e.from,0.,a.room,Path::Preserve);
        a.room-=q;graph[a.to][a.back].room+=q;
        return q>0;
    }
    // Increase e and close the change through residual contacts only.
    // Exclude e's own reverse, even for a partly used contact. Reaching
    // a bound is intentional here: the new support can drop old contacts.
    double pivot(Edge e,double tolerance,double limit=std::numeric_limits<double>::infinity()){
        auto& a=graph[e.from][e.index];
        double room=std::min(a.room,limit);
        if(room<=tolerance)return 0;
        double q=augment(a.to,e.from,tolerance,room,Path::Exchange,a.back);
        a.room-=q;graph[a.to][a.back].room+=q;
        return q;
    }
    // Project a *proposal* onto selected equal-output cuts in topological
    // order. At the current incoming rate, shifting d from b to a is
    // exactly a residual flow of d from head(a) to head(b). Remove both
    // arcs during that search so later corrections cannot change the cut.
    // A failure concerns this choice of incoming rates only. The caller
    // discards the scratch flow and keeps the unrestricted alternative.
    bool equalize(const std::vector<std::pair<Edge,Edge>>& cuts,const std::vector<Edge>& free){
        struct Fixed {Edge e;double rate,room;};
        std::vector<Fixed> fixed;
        for(auto [a,b]:cuts){
            if(amount(a)>amount(b))std::swap(a,b);
            double target=(amount(a)+amount(b))*.5,need=target-amount(a);
            if(target<=0)return false;
            for(Edge e:{a,b}){
                auto& arc=graph[e.from][e.index];
                double capacity=arc.room+amount(e),left=capacity-target;
                if(!fcc::rates::atMost(target,capacity))return false;
                fixed.push_back({e,target,std::max(0.,left)});
                arc.room=graph[arc.to][arc.back].room=0;
            }
            int from=graph[a.from][a.index].to,to=graph[b.from][b.index].to;
            while(from!=to&&need>0){
                double sent=augment(from,to,0.,need,Path::Exchange);
                if(!sent){
                    if(!fcc::rates::atMost(target+need,target))return false;
                    break;
                }
                need-=sent;
            }
        }
        // Saturating a residual path may have emptied a contact. Reopen
        // every selected free arc before making the equal pairs available.
        for(auto e:free)if(!open(e))return false;
        for(auto [e,rate,room]:fixed){
            auto& arc=graph[e.from][e.index];
            arc.room=room;
            graph[arc.to][arc.back].room=rate;
        }
        return true;
    }
private:
    enum class Path { Send, Preserve, Exchange };
    std::vector<Edge> parent;
    std::vector<int> queue;
    double augment(int start,int end,double tolerance,double amount,Path path=Path::Send,int inverse=-1){
        parent.assign(graph.size(),{-1,-1});
        queue.clear();queue.push_back(start);parent[start].from=start;
        for(size_t k=0;k<queue.size()&&parent[end].from<0;++k){
            int u=queue[k];
            for(int i=0;i<int(graph[u].size());++i){
                auto& a=graph[u][i];
                if(parent[a.to].from>=0||a.room<=tolerance)continue;
                if(path!=Path::Send&&(a.to==source||a.to==sink))continue;
                if(u==start&&i==inverse)continue;
                parent[a.to]={u,i};queue.push_back(a.to);
            }
        }
        if(parent[end].from<0)return 0;
        for(int v=end;v!=start;v=parent[v].from){
            auto [u,i]=parent[v];
            amount=std::min(amount,graph[u][i].room);
        }
        if(path==Path::Preserve)amount*=.5;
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
    double supplied=0,required=0;
    void fixed(int at,double balance){
        if(balance>0){flow.link(flow.source,at,balance);supplied+=balance;}
        if(balance<0){flow.link(at,flow.sink,-balance);required-=balance;}
    }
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
    // Before a traversal is selected, each independent belt has its own
    // balance vertex. Refinement replaces it by one vertex per prefix.
    void attach(int at,int machine,double& rate,double cap){
        int id=pin(machine,rate);
        auto e=rate>0?flow.link(id,at,cap):flow.link(at,id,cap);
        loads.push_back({e,&rate});
    }
    int tap(int previous,int machine,double& rate,double cap,double segment){
        int at=flow.node();
        if(previous>=0)flow.link(previous,at,segment);
        attach(at,machine,rate,cap);
        return at;
    }
    // Commit atomically. A zero-flow station changes the discrete topology,
    // so require simultaneous positive support of all selected resources.
    template<class Refine>
    bool assign(double tolerance,Refine&& refine){
        for(auto [_,p]:pins)fixed(p.node,p.balance);
        double sent=flow.solve(0.);
        if(std::max(required,supplied)>sent+tolerance)return false;
        for(auto& v:loads)if(!flow.open(v.edge))return false;
        if(!refine(*this))return false;
        for(auto& v:loads)*v.value=std::copysign(flow.amount(v.edge),*v.value);
        return true;
    }
    bool assign(double tolerance){return assign(tolerance,[](auto&){return true;});}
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
    // Margins and an EXACT positive support, not a list of allowed arcs.
    // A feasible table with one positive witness per requested edge also
    // has a simultaneous witness (take their mean). Without edge bounds
    // this is precisely the union closure of the feasible supply forests.
    // Find that point by residual cycles, without enumerating the forests.
    // With bounds keep the saturated edges and use actual residual room.
    bool realize(const std::vector<Edge>& taps={}){
        double out=0,in=0;
        for(auto& e:graph[source])out+=e.room;
        for(auto& e:graph[sink])in+=graph[e.to][e.back].room;
        if(!fcc::rates::atMost(std::max(out,in),solve(0.)))return false;
        for(auto e:taps)if(!open(e))return false;
        for(int i=0;i<rows;++i)for(int k=0;k<int(graph[i].size());++k){
            int j=graph[i][k].to;
            if(j>=rows&&j<source&&!open({i,k}))return false;
        }
        return true;
    }
};

// A transportation relaxation for ordering proposals only. Keep the
// original residual graph and all installed pin balances untouched.
// Rows and columns carry gross rates. Costs are nonnegative tile lengths.
struct DeliveryArc {int source,sink;double amount;};
// Starting at a balanced table, admit one preferred new contact per
// source. The resulting sparse residual graph can close a cycle of any
// length. Failure to find one on this graph says nothing about other arcs.
// The sole quantity changed at each vertex is the same on both incidences.
template<class Distance,class Allowed>
inline std::vector<DeliveryArc> exchangeDeliveries(const std::vector<double>& supply,
        const std::vector<double>& demand,const std::vector<DeliveryArc>& current,
        Distance distance,double tolerance,Allowed allowed){
    int n=int(supply.size()),m=int(demand.size());
    if(n<2||m<2||current.empty())return {};
    Transport t(n,m);
    std::vector<std::vector<int>> occupied(n);
    for(auto [i,j,q]:current){
        if(!allowed(i,j))return {};
        t.contact(i,j,std::min(supply[i],demand[j]),q);
        occupied[i].push_back(j);
    }
    std::vector<CapacityFlow::Edge> enter;
    std::vector<int> used(m,-1);
    for(int i=0;i<n;++i){
        for(int j:occupied[i])used[j]=i;
        int best=-1,price=0;
        for(int j=0;j<m;++j)if(used[j]!=i&&allowed(i,j)){
            int cost=distance(i,j);
            if(best<0||cost<price){price=cost;best=j;}
        }
        if(best>=0)enter.push_back(t.link(i,n+best,std::min(supply[i],demand[best])));
    }
    for(auto edge:enter)if(t.pivot(edge,tolerance)>0){
        std::vector<DeliveryArc> result;
        t.eachContact([&](int i,int j,double q){if(q>0)result.push_back({i,j,q});});
        return result;
    }
    return {};
}

template<class Distance,class Allowed>
inline std::vector<DeliveryArc> nearbyDeliveries(const std::vector<double>& supply,
        const std::vector<double>& demand,Distance distance,double tolerance,Allowed allowed,
        std::vector<long long>* sinkPrices=nullptr){
    if(sinkPrices)sinkPrices->clear();
    int n=int(supply.size()),m=int(demand.size());
    Transport t(n,m);
    std::vector<int> prices(size_t(n)*m);
    double need=0,available=0;
    for(int j=0;j<m;++j){t.demand(j,demand[j]);need+=demand[j];}
    for(int i=0;i<n;++i){
        t.supply(i,supply[i]);available+=supply[i];
        for(int j=0;j<m;++j)if(allowed(i,j)){
            // The margins already limit a contact. Leave it slack when
            // extracting dual prices for an uncapacitated relaxation.
            t.contact(i,j,sinkPrices?supply[i]+demand[j]:std::min(supply[i],demand[j]));
            prices[i*m+j]=distance(i,j);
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
    if(sinkPrices)sinkPrices->assign(potential.begin()+n,potential.begin()+n+m);
    std::vector<DeliveryArc> delivered;
    t.eachContact([&](int i,int j,double q){if(q>0.)delivered.push_back({i,j,q});});
    return delivered;
}
template<class Distance>
inline std::vector<DeliveryArc> nearbyDeliveries(const std::vector<double>& supply,
        const std::vector<double>& demand,Distance distance,double tolerance){
    return nearbyDeliveries(supply,demand,distance,tolerance,[](int,int){return true;});
}
}
