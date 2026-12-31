#pragma once
// Independent finite models. No production algorithms, heuristics, floating
// point tolerances or physical search budget enter the reference sets.
#include <algorithm>
#include <cstdlib>
#include <map>
#include <numeric>
#include <set>
#include <vector>

namespace reference {
using Row=std::vector<int>;
using Rows=std::vector<Row>;

// Enumerate the entire integer transportation polytope at fixed margins.
// The caller can intersect it with many different boxes of arc capacities.
inline Rows flows(Row supply,Row demand){
    Rows result;
    if(std::accumulate(supply.begin(),supply.end(),0)!=std::accumulate(demand.begin(),demand.end(),0))
        return result;
    Row x(supply.size()*demand.size());
    auto fill=[&](auto& self,size_t k)->void{
        if(k==x.size()){
            if(std::ranges::count(demand,0)==int(demand.size()))result.push_back(x);
            return;
        }
        size_t i=k/demand.size(),j=k%demand.size();
        int low=j+1==demand.size()?supply[i]:0;
        int high=std::min(supply[i],demand[j]);
        for(int q=low;q<=high;++q){
            supply[i]-=q;demand[j]-=q;x[k]=q;
            self(self,k+1);
            supply[i]+=q;demand[j]+=q;
        }
    };
    fill(fill,0);
    return result;
}

// Ordered positive demand vectors, including those no whole-lot assignment
// can meet. Generate them independently of the assignment map.
inline Rows demands(int total,int targets){
    Rows result;
    Row demand(targets);
    auto split=[&](auto& self,int i,int left)->void{
        if(i+1==targets){
            demand[i]=left;
            result.push_back(demand);
            return;
        }
        for(int q=1;q<=left-(targets-i-1);++q){
            demand[i]=q;
            self(self,i+1,left-q);
        }
    };
    if(targets>0&&total>=targets)split(split,0,total);
    return result;
}

// Only a connected 2-regular difference with unit entries is one move.
// Conservation already forces the signs to alternate around the cycle.
inline int ring(const Row& a,const Row& b,int n){
    Rows edges(2*n);
    int start=-1,length=0;
    for(int i=0;i<n*n;++i)if(a[i]!=b[i]){
        if(std::abs(a[i]-b[i])!=1)return 0;
        int u=i/n,v=n+i%n;
        edges[u].push_back(v);edges[v].push_back(u);
        start=u;
        ++length;
    }
    if(!length)return 0;
    for(auto& e:edges)if(!e.empty()&&e.size()!=2)return 0;
    int u=start,last=-1,count=0;
    do{
        int v=edges[u][edges[u][0]==last];
        last=u;u=v;++count;
    }while(u!=start);
    return count==length?length:0;
}

// Whole source stations. A witness specifies a single target per source.
// Preserve labels even if the stations or customers have equal rates.
inline std::map<Row,std::set<Row>> allocations(const Row& lots,int targets){
    std::map<Row,std::set<Row>> result;
    Row demand(targets),owner(lots.size());
    auto assign=[&](auto& self,size_t i)->void{
        if(i==lots.size()){
            if(std::ranges::find(demand,0)==demand.end())result[demand].insert(owner);
            return;
        }
        for(int j=0;j<targets;++j){
            owner[i]=j;demand[j]+=lots[i];
            self(self,i+1);
            demand[j]-=lots[i];
        }
    };
    assign(assign,0);
    return result;
}

// An ordered leaf is one serial run. Each inner vertex sends half the
// incoming flow into its first child, the remainder down the trunk.
// Enumerate ALL decompositions, including unbalanced ones for negative
// tests. The preorder list of first-child labels encodes the ordered tree.
struct Tree { Rows cuts;bool equal; };
inline std::vector<Tree> trees(const Row& order,const Row& load){
    std::vector<Tree> result{{{},true}};
    auto total=[&](const Row& part){
        int sum=0;
        for(int i:part)sum+=load.at(i);
        return sum;
    };
    for(size_t k=1;k<order.size();++k){
        Row a(order.begin(),order.begin()+k),b(order.begin()+k,order.end());
        bool half=total(a)==total(b);
        auto left=trees(a,load),right=trees(b,load);
        for(auto& x:left)for(auto& y:right){
            auto& t=result.emplace_back(Rows{a},half&&x.equal&&y.equal);
            t.cuts.insert(t.cuts.end(),x.cuts.begin(),x.cuts.end());
            t.cuts.insert(t.cuts.end(),y.cuts.begin(),y.cuts.end());
        }
    }
    return result;
}
}
