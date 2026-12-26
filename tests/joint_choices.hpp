#pragma once
#include "search/joint_choices.hpp"
#include "search/shared_segment.hpp"
#include <iostream>
#include <climits>
#include <map>
#include <set>
#include <stdexcept>

namespace joint_reference {
using namespace physical;
inline void check(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
inline void placement(){
    // D1. The incumbent is the all-zero decision. Neither improvement
    // nor success at an intermediate node is required to open a child.
    JointChoices frontier;
    std::set<std::array<int,3>> seen;
    long long low=LLONG_MAX;
    int probes=0,comparisons=0;
    while(!frontier.done()){
        auto visit=frontier.take();
        int d=visit.choose(JointChoices::Assignment,2)?2:8;
        int y=int(visit.choose(JointChoices::Orientation,4));
        int common=int(visit.choose(JointChoices::Structure,2));
        check(seen.insert({d,y,common}).second,"D1 duplicate");
        auto distance=[](int a,int b){return std::abs(a%12-b%12)+std::abs(a/12-b/12);};
        int a=y*12,b=(y+d)*12,c=11,e=8*12+11;
        auto enter=[&](int i){return distance(a,i)+distance(b,i);};
        auto leave=[&](int i){return distance(i,c)+distance(i,e);};
        long long price=distance(a,c)+distance(b,e);
        if(common){
            auto best=SharedSegment::minimum(12,12,enter,leave);
            int reference=INT_MAX;
            for(int i=0;i<144;++i)for(int j=0;j<144;++j){
                reference=std::min(reference,enter(i)+distance(i,j)+leave(j));
                ++comparisons;
            }
            check(best.price==reference&&enter(best.from)+distance(best.from,best.to)+leave(best.to)==reference,
                  "D1 witness disagrees with full grid");
            price=best.price+2;
        }
        price+=std::abs(3-y);
        if(!probes)check(price==25,"D1 altered parent");
        if(price<25)check(d==2&&y>0&&common,"D1 improved without three decisions");
        low=std::min(low,price);
        ++probes;
        frontier.release(std::move(visit),common?144:1);
    }
    check(probes==16&&comparisons==165888&&low==23,"D1 coupled move missing");
    std::cout<<"D1 choices="<<probes<<" independent socket pairs="<<comparisons<<" parent=25 best="<<low<<'\n';
}
inline void continuation(){
    auto drain=[](JointChoices& domain,int steps){
        std::vector<std::array<int,2>> seen;
        while(!domain.done()&&steps--){
            auto visit=domain.take();
            int a=int(visit.choose(JointChoices::Structure,2)),b=int(visit.choose(JointChoices::Structure,2));
            seen.push_back({a,b});
            domain.release(std::move(visit),1);
        }
        return seen;
    };
    JointChoices full,paused;
    auto expected=drain(full,9),first=drain(paused,1);
    auto saved=paused;
    auto rest=drain(saved,9);
    first.insert(first.end(),rest.begin(),rest.end());
    check(first==expected&&std::set<std::array<int,2>>(first.begin(),first.end()).size()==4,"D2 pause changed prefix");
    check(!paused.done()&&drain(paused,9)==rest,"D2 replaced parent stole a continuation");
    JointChoices dynamic;
    std::set<std::array<int,3>> visited;
    while(!dynamic.done()){
        auto page=dynamic.take();
        int parent=int(page.choose(JointChoices::Assignment,2));
        int placement=int(page.choose(JointChoices::Location,2+parent));
        int port=int(page.choose(JointChoices::Socket,2));
        visited.insert({parent,placement,port});
        // A collision at one location has no authority over another.
        if(placement!=0)page.choose(JointChoices::Orientation,1);
        dynamic.release(std::move(page),placement?100:1);
    }
    check(visited.size()==10,"D2 inherited location or assembly conflict");
    std::cout<<"D2 material switches="<<first.size()<<" conditional poses="<<visited.size()<<'\n';
}
}
