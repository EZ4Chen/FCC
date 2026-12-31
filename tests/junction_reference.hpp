#pragma once
#include "placement/transport.hpp"
#include "routing/port_graph.hpp"
#include "search/open_ports.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <random>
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
    for(int n:{3,5,20}){
        std::vector<Row> allowed;
        Row start,goal;
        for(int i=0;i<n;++i){
            allowed.push_back({i,(i+1)%n});
            start.push_back(i);goal.push_back((i+1)%n);
        }
        auto follow=[&](Row mate,const Row& target){
            return physical::SocketMatch::assign(allowed,std::move(mate),[&](int i,const Row&,const Row&){return target[i];});
        };
        if(follow(start,goal)!=goal||follow(goal,start)!=start)throw std::runtime_error("irreversible socket ring");
    }
    auto edges=[](const Row& p){
        unsigned mask=0;
        for(int i=0;i<4;++i)mask|=1u<<(4*i+p[i]);
        return mask;
    };
    Row order{0,1,2,3};
    std::vector<std::pair<unsigned,Row>> permutations;
    do{permutations.emplace_back(edges(order),order);}
    while(std::next_permutation(order.begin(),order.end()));
    int feasible=0,checked=0,prefixes=0;
    for(unsigned graph=0;graph<65536;++graph){
        unsigned possible=0;
        for(auto& [mask,_]:permutations)if(!(mask&~graph))possible|=mask;
        if(!possible)continue;
        ++feasible;
        std::vector<Row> allowed(4);
        for(int e=0;e<16;++e)if(graph>>e&1u)allowed[e/4].push_back(e%4);
        Row start;
        for(auto& [mask,mate]:permutations)if(!(mask&~graph)){
            if(start.empty())start=mate;
            auto reconstructed=physical::SocketMatch::assign(allowed,start,[&](int i,const Row& options,const Row&){
                // Every remaining perfect matching is an independent
                // witness for one of the available choices at this step.
                unsigned prefix=(1u<<(4*i))-1,expected=0,actual=0;
                for(auto& [p,other]:permutations)if(!(p&~graph)&&!((p^mask)&prefix))
                    expected|=1u<<other[i];
                for(int v:options)actual|=1u<<v;
                if(actual!=expected)throw std::runtime_error("wrong extendible socket choices");
                ++prefixes;
                return mate[i];
            });
            if(reconstructed!=mate)throw std::runtime_error("lost a legal socket prefix");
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
    std::cout<<"socket tables="<<feasible<<" forced pairs="<<checked<<" prefixes="<<prefixes<<'\n';
}

// Compare the real degree/port decisions against all typed matchings of
// two producers and two consumers with zero or one distributor. The
// reference constructs no topological order ahead of its cycle check.
inline void openGraphs(){
    using namespace physical;
    using Arc=std::array<int,4>;
    using Edges=std::vector<Arc>;
    std::set<Edges> expected,got;
    for(int starts=1;starts<4;++starts)for(int ends=1;ends<4;++ends)
        for(auto [inputs,outputs]:{std::pair{0,0},{1,2},{2,1},{2,2}}){
            using Slot=std::pair<int,int>;
            std::vector<Slot> in,out;
            for(int i=0;i<2;++i){
                out.emplace_back(i,0);
                if(!(starts>>i&1))in.emplace_back(i,0);
                in.emplace_back(i+2,0);
                if(!(ends>>i&1))out.emplace_back(i+2,0);
            }
            for(int i=0;i<inputs;++i)in.emplace_back(4,i);
            for(int i=0;i<outputs;++i)out.emplace_back(4,i);
            if(in.size()!=out.size())continue;
            std::ranges::sort(in);
            do{
                Edges arcs;
                bool reach[5][5]{};
                for(size_t i=0;i<out.size();++i){
                    auto [a,b]=out[i];auto [c,d]=in[i];
                    arcs.push_back({a,b,c,d});
                    reach[a][c]=true;
                }
                for(int k=0;k<5;++k)for(int i=0;i<5;++i)for(int j=0;j<5;++j)
                    reach[i][j]|=reach[i][k]&&reach[k][j];
                bool cyclic=false;
                for(int i=0;i<5;++i)cyclic|=reach[i][i];
                std::ranges::sort(arcs);
                if(!cyclic)expected.insert(arcs);
            }while(std::next_permutation(in.begin(),in.end()));
        }
    JointChoices frontier;
    while(!frontier.done()){
        auto visit=frontier.take();
        Edges arcs;
        if(OpenPorts{visit}.build({0,1},{2,3},1,[](int,int){return 4;},[&](auto a,auto b){
            arcs.push_back({a.node,a.index,b.node,b.index});
        })){
            std::ranges::sort(arcs);
            got.insert(arcs);
        }
        frontier.release(std::move(visit),0);
    }
    if(expected.empty()||expected!=got)throw std::runtime_error("open graph generator differs from port matchings");
    std::cout<<"open directed graphs="<<got.size()<<'\n';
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

// A single shared inventory can change the incoming load of BOTH forks.
// A sequential projection fixes 5/2 at the first fork and rejects at 5/4.
// The simultaneous solution has four arcs of one under every adjacency order.
inline void jointFlow(){
    using F=physical::CapacityFlow;
    using E=F::Edge;
    for(double unit:{1.,1.e-10,1.e6})for(int permutation=0;permutation<8;++permutation){
        F f;
        int s=f.node(),l=f.node(),r=f.node(),x=f.node(),y=f.node(),a=f.node(),b=f.node();
        E xa{},xb{},ya{},yb{};
        std::vector<E> active;
        for(int i=0;i<2;++i)active.push_back(f.link(s,(i^(permutation&1))?r:l,3*unit));
        active.push_back(f.link(l,x,3*unit));
        active.push_back(f.link(r,y,3*unit));
        for(int i=0;i<2;++i)if(i^(permutation>>1&1))xb=f.link(x,b,3*unit);else xa=f.link(x,a,unit);
        for(int i=0;i<2;++i)if(i^(permutation>>2&1))yb=f.link(y,b,unit);else ya=f.link(y,a,3*unit);
        active.insert(active.end(),{xa,xb,ya,yb});
        f.link(f.source,s,4*unit);
        f.link(a,f.sink,2*unit);f.link(b,f.sink,2*unit);
        if(!fcc::rates::balanced(f.solve(0.),0.,4*unit))throw std::runtime_error("lost gross capacity");
        for(auto e:active)if(!f.open(e))throw std::runtime_error("missing fork support");
        std::vector<F::Limit> both{{{{xa,1.},{xb,-1.}},0.,true},{{{ya,1.},{yb,-1.}},0.,true}};
        if(permutation&1)std::reverse(both.begin(),both.end());
        auto impossible=both;
        impossible.push_back({{{xb,1.},{ya,1.}},1.9*unit});
        double before=f.amount(xb);
        if(f.project(impossible,active)!=F::Projection::Infeasible||before!=f.amount(xb))
            throw std::runtime_error("infeasible projection changed a parent");
        F::Work work;
        if(f.project(both,active,&work)!=F::Projection::Feasible||work.blocks!=1||work.cycles!=2)
            throw std::runtime_error("simultaneous fork inflows were frozen");
        for(auto e:{xa,xb,ya,yb})if(!fcc::rates::balanced(f.amount(e),0.,unit))
            throw std::runtime_error("wrong fork projection");
    }
    // Two independent inventories become coupled only by the resource row.
    F f(6);
    auto a=f.link(0,1,2.,2.),b=f.link(0,1,2.);
    auto c=f.link(2,3,2.,2.),d=f.link(2,3,2.);
    auto untouched=f.link(4,5,2.,1.5);
    f.link(4,5,2.,.5);
    F::Work work;
    if(f.project({{{{a,1.},{c,2.}},1.5}},{a,b,c,d},&work)!=F::Projection::Feasible||
       work.blocks!=1||work.cycles!=3||f.amount(untouched)!=1.5||
       !fcc::rates::atMost(f.amount(a)+2*f.amount(c),1.5)||f.amount(a)<=0||f.amount(c)<=0)
        throw std::runtime_error("lost shared capacity or unrelated cycle");
    if(f.project({{{{a,1.}},0.}},{a,b})!=F::Projection::Infeasible)
        throw std::runtime_error("zero flow on a selected contact");
    std::cout<<"coupled fork orders=8 scales=3 shared block=1\n";
}

struct Rule{int a,b,c;bool exact=false;};
// Exact feasibility of 0 < x,y < 1. Enumerate intersections of the
// bounding lines with integer determinants. Averaging the vertices
// gives strict support iff it is possible on every coordinate.
inline bool strictPolygon(const std::vector<Rule>& rules){
    bool x0=false,x1=false,y0=false,y1=false;
    for(auto u:rules)for(auto v:rules){
        int d=u.a*v.b-u.b*v.a;
        if(!d)continue;
        int x=u.c*v.b-u.b*v.c,y=u.a*v.c-u.c*v.a;
        if(d<0){d=-d;x=-x;y=-y;}
        bool ok=true;
        for(auto [a,b,c,e]:rules){
            int gap=a*x+b*y-c*d;
            if(e?gap!=0:gap>0){ok=false;break;}
        }
        if(ok){x0|=x>0;x1|=x<d;y0|=y>0;y1|=y<d;}
    }
    return x0&&x1&&y0&&y1;
}
inline void flowBoundary(){
    using F=physical::CapacityFlow;
    std::mt19937 rng(21);
    int positive=0;
    for(int trial=0;trial<4000;++trial){
        std::vector<Rule> rows{{1,0,1},{0,1,1},{-1,0,0},{0,-1,0}};
        int n=1+int(rng()%4);
        for(int i=0;i<n;++i){
            int a=int(rng()%7)-3,b=int(rng()%7)-3,c=int(rng()%9)-4;
            if(a||b)rows.push_back({a,b,c,(rng()%3)==0});
        }
        bool truth=strictPolygon(rows);
        for(double u:{1.,1.e-10,1.e6}){
            F f(4);
            auto a=f.link(0,1,u,u),b=f.link(0,1,u),c=f.link(2,3,u,u),d=f.link(2,3,u);
            std::vector<F::Limit> constraints;
            for(size_t i=4;i<rows.size();++i){
                auto [x,y,z,e]=rows[i];
                constraints.push_back({{{a,double(x)},{c,double(y)}},z*u,e});
            }
            auto outcome=f.project(constraints,{a,b,c,d});
            if(outcome!=(truth?F::Projection::Feasible:F::Projection::Infeasible))
                throw std::runtime_error("joint projection disagrees with integer vertices");
            if(!truth)continue;
            ++positive;
            for(auto e:{a,b,c,d})if(!(f.amount(e)>0))
                throw std::runtime_error("strict support lost");
            for(auto [x,y,z,exact]:rows){
                double load=x*f.amount(a)/u+y*f.amount(c)/u;
                if(load>z+1.e-12||(exact&&load<z-1.e-12))
                    throw std::runtime_error("invalid joint projection");
            }
        }
    }
    std::cout<<"strict support cases=12000 feasible="<<positive<<"\n";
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
    using Trees=physical::OrderedSkeletons;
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
            auto word=Trees::degrees(n,k);
            std::ranges::sort(word);
            std::map<Cuts,int> hits;
            do{++hits[Trees::decode(word)];}while(std::next_permutation(word.begin(),word.end()));
            if(hits.size()!=exact[k].size()||hits.size()!=choose(2*k,k)/(k+1)*choose(n+k-1,2*k))
                throw std::runtime_error("ordered skeleton count differs from intervals or closed form");
            for(auto& [spans,count]:hits)if(!exact[k].contains(spans)||count!=n+k)
                throw std::runtime_error("invalid or biased ordered skeleton");
            std::set<Cuts> visited;
            physical::JointChoices cursor;
            while(!cursor.done()){
                auto path=cursor.take();
                auto spans=Trees::prefix(n,k,[&](size_t count){
                    return path.choose(physical::JointChoices::Assignment,count);
                });
                if(!visited.insert(spans).second)throw std::runtime_error("repeated ordered tree prefix");
                cursor.release(std::move(path),0);
            }
            if(visited!=exact[k])throw std::runtime_error("ordered continuation skipped a tree");
        }
    }
    auto large=Trees::degrees(15,10),right=Trees::degrees(16,10);
    large.insert(large.begin(),1);
    large.insert(large.end(),right.begin(),right.end());
    auto t=Trees::decode(large);
    if(t.size()!=21||t.front()!=std::pair{0,15})throw std::runtime_error("large ordered root lost");
}
}

inline void junctionReference(){
    junction_reference::sockets();
    junction_reference::openGraphs();
    junction_reference::missingArcs();
    junction_reference::jointFlow();
    junction_reference::flowBoundary();
    junction_reference::skeletons();
}
