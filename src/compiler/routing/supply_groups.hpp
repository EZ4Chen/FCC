#pragma once
#include "placement/transport.hpp"
#include "routing/supply_order.hpp"
#include <numeric>

namespace physical {
// A cut owns whole stations. Its order and orientations are scheduled later.
inline SupplyGroups membership(SupplyGroups groups){
    for(auto& g:groups)std::ranges::sort(g);
    std::ranges::sort(groups);
    return groups;
}
template<class Rate>
inline bool closedGroups(const SupplyGroups& groups,const std::vector<int>& ids,Rate rate,double tolerance){
    if(groups.size()<2)return false;
    std::vector<int> used;
    for(auto& g:groups)used.insert(used.end(),g.begin(),g.end());
    std::ranges::sort(used);
    if(used!=ids)return false; // ids are the ascending physical indices for this material
    for(auto& g:groups){
        double net=0;
        bool source=false,sink=false;
        for(int id:g){
            double q=rate(id);
            source|=q>0;sink|=q<0;net+=q;
        }
        if(!source||!sink||std::abs(net)>tolerance)return false;
    }
    return true;
}

// Project positive support, never the relaxed arc quantities, onto the
// indivisible station domain. A fractional shared station joins its two
// components. A connected support offers no independent cut.
template<class Rate,class Distance>
inline SupplyGroups deliveryGroups(const std::vector<int>& ids,Rate rate,Distance distance,double tolerance){
    std::vector<double> supply,demand;
    std::vector<int> a,b;
    for(int i=0;i<int(ids.size());++i){
        double q=rate(ids[i]);
        (q>0?a:b).push_back(i);
        (q>0?supply:demand).push_back(std::abs(q));
    }
    if(a.size()<2||b.size()<2)return {};
    auto arcs=nearbyDeliveries(supply,demand,[&](int i,int j){return distance(ids[a[i]],ids[b[j]]);},tolerance);
    std::vector<int> parent(ids.size());
    std::iota(parent.begin(),parent.end(),0);
    auto root=[&](int i){
        while(i!=parent[i])i=parent[i]=parent[parent[i]];
        return i;
    };
    for(auto [i,j,q]:arcs)if(q>tolerance)parent[root(a[i])]=root(b[j]);
    std::map<int,std::vector<int>> parts;
    for(int i=0;i<int(ids.size());++i)parts[root(i)].push_back(ids[i]);
    SupplyGroups result;
    for(auto& [_,g]:parts)result.push_back(std::move(g));
    if(!closedGroups(result,ids,rate,tolerance))return {};
    return result;
}

// The cheapest supplier-to-customer matching need not give the shortest
// belt. Reopen a pair of equally loaded stations using the incident legs of
// the actual traversal. This price only chooses a neighbour to propose.
template<class Rate,class Distance>
inline SupplyGroups stationExchange(const SupplyGroups& paths,Rate rate,Distance distance,double tolerance){
    struct Stop {size_t group,index;};
    auto cost=[&](Stop p,int id){
        auto& g=paths[p.group];
        return (p.index?distance(g[p.index-1],id):0)+
               (p.index+1<g.size()?distance(id,g[p.index+1]):0);
    };
    std::vector<Stop> seen;
    int best=INT_MAX;
    Stop first{},second{};
    for(size_t i=0;i<paths.size();++i)for(size_t j=0;j<paths[i].size();++j){
        Stop x{i,j};
        int a=paths[i][j];
        for(auto y:seen){
            if(i==y.group)continue;
            int b=paths[y.group][y.index];
            if((rate(a)>0)!=(rate(b)>0)||std::abs(rate(a)-rate(b))>tolerance)continue;
            int change=cost(x,b)+cost(y,a)-cost(x,a)-cost(y,b);
            if(change<best){best=change;first=x;second=y;}
        }
        seen.push_back(x);
    }
    if(best==INT_MAX)return {};
    auto result=paths;
    std::swap(result[first.group][first.index],result[second.group][second.index]);
    return result;
}
}
