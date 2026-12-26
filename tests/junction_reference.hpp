#pragma once
#include "placement/transport.hpp"
#include "routing/port_graph.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace junction_reference {
// B3. The union of all compatible permutations gives precisely the pairs
// that can be forced. Check the returned pairing from every legal seed.
inline void sockets(){
    using Row=std::vector<int>;
    if(physical::SocketMatch::force({{0,1},{1,2},{2,0}},{0,1,2},0,1)!=Row{1,2,0})
        throw std::runtime_error("missed the six-edge alternating ring");
    auto edges=[](const Row& p){
        unsigned mask=0;
        for(int i=0;i<4;++i)mask|=1u<<(4*i+p[i]);
        return mask;
    };
    Row order{0,1,2,3};
    std::vector<std::pair<unsigned,Row>> permutations;
    do{permutations.emplace_back(edges(order),order);}
    while(std::next_permutation(order.begin(),order.end()));
    int feasible=0,checked=0;
    for(unsigned graph=0;graph<65536;++graph){
        unsigned possible=0;
        for(auto& [mask,_]:permutations)if(!(mask&~graph))possible|=mask;
        if(!possible)continue;
        ++feasible;
        std::vector<Row> allowed(4);
        for(int e=0;e<16;++e)if(graph>>e&1u)allowed[e/4].push_back(e%4);
        for(auto& [mask,mate]:permutations)if(!(mask&~graph)){
            for(int e=0;e<16;++e){
                ++checked;
                auto p=physical::SocketMatch::force(allowed,mate,e/4,e%4);
                bool expected=((possible>>e)&1u)!=0;
                if(p.empty()==expected)
                    throw std::runtime_error("forced socket reachability differs from permutations");
                if(!p.empty()&&(!std::ranges::is_permutation(p,mate)||p[e/4]!=e%4||(edges(p)&~graph)))
                    throw std::runtime_error("invalid socket assignment after reconnection");
            }
        }
    }
    if(feasible!=37823||checked!=24*4096*16)
        throw std::runtime_error("incomplete 4x4 socket reference");
    std::cout<<"socket tables="<<feasible<<" forced pairs="<<checked<<'\n';
}

// B3. Integral capacities and balances admit an integral maximizer for
// the new edge. Averaging it with the old flow preserves old positive arcs.
// Index all binary witnesses by net balance, independently of residual paths.
inline void missingArcs(){
    std::array<std::pair<int,int>,12> arcs;
    int next=0;
    for(int u=0;u<4;++u)for(int v=0;v<4;++v)if(u!=v)arcs[next++]={u,v};
    std::array<int,4096> key{};
    for(int f=0;f<4096;++f){
        std::array<int,4> net{};
        for(int i=0;i<12;++i)if(f>>i&1){
            auto [u,v]=arcs[i];
            ++net[u];--net[v];
        }
        for(int b:net)key[f]=7*key[f]+b+3;
    }
    int checked=0;
    physical::CapacityFlow flow(4);
    for(int g=0;g<4096;++g){
        std::array<unsigned,7*7*7*7> possible{};
        for(int f=g;;f=(f-1)&g){
            for(int i=0;i<12;++i)if(!(g>>i&1))possible[key[f|(1<<i)]]|=1u<<i;
            if(!f)break;
        }
        for(int f=g;;f=(f-1)&g){
            physical::CapacityFlow seed(4);
            std::array<physical::CapacityFlow::Edge,12> handles{};
            for(int i=0;i<12;++i)if(g>>i&1){
                auto [u,v]=arcs[i];
                handles[i]=seed.link(u,v,1.,(f>>i)&1);
            }
            for(int i=0;i<12;++i)if(!(g>>i&1)){
                ++checked;
                flow=seed;
                auto [u,v]=arcs[i];
                handles[i]=flow.link(u,v,1.);
                bool opened=flow.open(handles[i]);
                if(opened!=bool(possible[key[f]]>>i&1u))
                    throw std::runtime_error("opening one edge disagrees with binary flow witnesses");
                std::array<double,4> delta{};
                for(int j=0;j<12;++j)if(j==i||(g>>j&1)){
                    auto [a,b]=arcs[j];
                    double old=(f>>j)&1,q=flow.amount(handles[j]);
                    if(!(q>=0&&q<=1)||(old>0&&q==0)||(j==i&&opened&&q==0)||(!opened&&q!=old))
                        throw std::runtime_error("edge opening lost support or changed a rejected flow");
                    delta[a]+=q-old;delta[b]-=q-old;
                }
                for(double d:delta)if(std::abs(d)>1e-12)
                    throw std::runtime_error("edge opening changed a node balance");
            }
            if(!f)break;
        }
    }
    if(checked!=2125764)throw std::runtime_error("incomplete single-edge reference");
    std::cout<<"single-edge insertions="<<checked<<'\n';
}

// B4. Choose at most one interval ending at each boundary. With earlier
// right ends already assigned, only a crossing left endpoint is illegal.
inline void skeletons(){
    using Cuts=std::vector<std::pair<int,int>>;
    auto choose=[](int n,int k){
        std::uint64_t x=1;
        for(int i=1;i<=k;++i)x=x*(n-i+1)/i;
        return x;
    };
    physical::OrderedSkeletons domain(8);
    for(int n=1;n<=8;++n){
        std::vector<std::set<Cuts>> exact(n);
        Cuts cuts;
        auto enumerate=[&](auto& self,int hi)->void{
            if(hi==n){
                auto ordered=cuts;
                std::ranges::sort(ordered,[](auto a,auto b){
                    return a.first!=b.first?a.first<b.first:a.second>b.second;
                });
                exact[cuts.size()].insert(ordered);
                return;
            }
            self(self,hi+1);
            for(int lo=0;lo<hi;++lo){
                if(std::ranges::any_of(cuts,[&](auto c){return c.first<lo&&lo<c.second;}))continue;
                cuts.emplace_back(lo,hi);
                self(self,hi+1);
                cuts.pop_back();
            }
        };
        enumerate(enumerate,1);
        for(int k=0;k<n;++k){
            auto count=domain.count(n,k);
            if(count!=exact[k].size()||count!=choose(2*k,k)/(k+1)*choose(n+k-1,2*k))
                throw std::runtime_error("ordered skeleton count differs from intervals or closed form");
            for(std::uint64_t rank=0;rank<count;++rank)
                if(!exact[k].erase(domain.at(n,k,rank)))
                    throw std::runtime_error("duplicate or invalid ordered skeleton at rank");
        }
    }
}
}

inline void junctionReference(){
    junction_reference::sockets();
    junction_reference::missingArcs();
    junction_reference::skeletons();
}
