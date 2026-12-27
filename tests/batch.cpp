#include <fcc/batch.hpp>
#include <algorithm>
#include <iostream>
#include <map>
#include <stdexcept>
#include <tuple>

namespace {
using namespace fcc::service;
using namespace std;
void check(bool ok,const char* reason){if(!ok)throw runtime_error(reason);}

// Independent clocked enumeration; no rank or capacity formula is used to
// construct the reference graph. A full slot cannot be reused in the same tick.
void compare(Tick give,Tick take,Tick q,Tick cap,Tick a,Tick b){
    constexpr size_t horizon=12;
    Inventory port{0,1,give,take,q,cap};
    const auto graph=propagate({{1,a},{1,b}},{port},{0,horizon+1},1024);
    check(!graph.truncated,"unexpected work limit");
    using State=tuple<Tick,Tick,Tick>;
    map<State,pair<Tick,Tick>> frontier;
    frontier[{q,0,0}]={0,0};
    for(Tick t=1;t<=horizon;++t){
        map<State,pair<Tick,Tick>> next;
        Tick lo=horizon,hi=0;
        for(auto& [state,bounds]:frontier){
            const auto [n,i,j]=state;
            const bool write=n+give<=cap,read=n>=take;
            for(Tick x=write&&i+1==a;x<=Tick(write);++x)
                for(Tick y=read&&j+1==b;y<=Tick(read);++y){
                    State key={n+x*give-y*take,write&&!x?i+1:0,read&&!y?j+1:0};
                    auto& range=next.try_emplace(key,horizon,0).first->second;
                    range.first=min(range.first,bounds.first+y);
                    range.second=max(range.second,bounds.second+y);
                    lo=min(lo,range.first);hi=max(hi,range.second);
                }
        }
        frontier.swap(next);
        const auto interval=counts(graph,1,0,t);
        check(lo==interval.lower&&hi==interval.upper,"prefix bounds disagree with clocked reference");
    }
    check(sustainableInIsolation(port)==graph.events[1].back().earliest.has_value(),"residue class");
}

void tests(){
    for(Tick a=1;a<=3;++a)for(Tick b=1;b<=3;++b)
        for(Tick cap=max(a,b);cap<=5;++cap)for(Tick q=0;q<=cap;++q)
            for(Tick w=1;w<=2;++w)for(Tick r=1;r<=2;++r)compare(a,b,q,cap,w,r);

    // The same graph can be blocked, initially live or unproven.
    const vector<Action> actors{{1,2},{1,3}};
    vector<Inventory> loop{{0,1,1,1,0,1},{1,0,1,1,0,1}};
    auto none=propagate(actors,loop,{0,1},100);
    check(!none.truncated&&!none.events[1][0].earliest,"invented initial tokens");
    loop[1].initial=1;
    auto live=propagate(actors,loop,{0,2},100);
    check(live.events[1][1].earliest==4&&live.events[1][1].latest==10,"incorrect precedence times");
    auto truncated=propagate(actors,loop,{0,2},1);
    check(truncated.truncated&&truncated.events.empty(),"budget mistaken for a stall");
    check(!counts(truncated,1,0,2).upper,"invented upper bound at cutoff");
    auto partial=propagate({{1,nullopt},{1,3}},loop,{0,2},100);
    check(partial.events[1][1].earliest==4&&!partial.events[1][1].latest,"unproved deadline");
    auto joined=propagate({{1,2},{1,4},{1,2}},{{0,2,2,3,0,4},{1,2,1,2,0,2}},{0,0,1},100);
    check(joined.events[2][0].latest==10&&joined.events[2][0].earliest==3,"multi-input join");
    check(!sustainableInIsolation({0,1,2,3,0,3})&&sustainableInIsolation({0,1,2,3,0,4}),"batch stall");
    check(sustainableInIsolation({0,1,4,6,0,8})&&!sustainableInIsolation({0,1,4,6,1,8}),"initial residue");
    check(required(3,2,7,4)==0&&required(4,2,7,4)==1,"initial vacancy");

    // Ending at the last requested rank does not prove the next one is late.
    auto shortPrefix=propagate({{1,1}},{},{2},8);
    check(!counts(shortPrefix,0,0,2).upper&&counts(shortPrefix,0,0,2).lower==2,"unexpanded suffix");
    auto clock=propagate({{2,2}},{},{5},12);
    check(counts(clock,0,2,8).lower==3&&counts(clock,0,2,8).upper==3,"window endpoint convention");
    auto waiting=propagate({{1,5},{1,2,6}},{{0,1,1,1,0,nullopt}},{0,1},8);
    check(waiting.events[1][0].earliest==6&&waiting.events[1][0].latest==7,"release after predecessor");
    for(auto cap:{1u,2u}){
        auto chain=propagate(actors,{{0,1,1,1,0,cap}},{0,21},500);
        auto bounds=counts(chain,1,0,20);
        check(bounds.lower==(cap==1?4u:6u)&&bounds.upper==(cap==1?10u:19u),"finite handoff window");
    }
}
} // namespace

int main(){
    try{tests();std::cout<<"Batch bounds OK\n";}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
