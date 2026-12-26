#pragma once
#include "routing/channel.hpp"
#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <tuple>

namespace physical {
// Exactly the permanent surface restrictions used by the relaxed cut
// proof. Negotiated prices, movable paths and optional spans are absent.
struct RouteFacts {
    int width;
    std::span<const unsigned char> wall;
    std::span<const Request> jobs;
    std::span<const int> locks;
    std::span<const Crossing> crossings;
    std::vector<unsigned char> fixed()const{
        std::vector<unsigned char> cells(wall.begin(),wall.end());
        for(int i:locks)if(i<int(cells.size()))cells[i]=1;
        for(auto& job:jobs)cells[job.a]=cells[job.b]=1;
        for(auto& c:crossings)if(c.fixed&&!c.level){
            const int step[]={-width,1,width,-1};
            for(int k=1;k<c.length;++k)cells[c.first+k*step[c.dir]]=1;
        }
        return cells;
    }
};

ChannelCut channelCut(const ChannelRules& rules,const RouteFacts& facts,const RouteAccess* access=nullptr);

// A learned clause is conditional on physical requests, not job numbers,
// material names or a count of conflicts. It remains true if obstacles
// are added. Removing a premise reopens the branch. Scoped to one island.
struct RouteConflicts {
    using Bits=std::vector<std::uint64_t>;
    struct Proof {
        std::vector<Request> requests;
        int cell;
        Bits blocked;
    };
    using Key=std::tuple<int,size_t,int>;
    std::multimap<Key,Proof> learned;
    ChannelRules rules{0};
    size_t hits=0;
    static Bits obstacles(const RouteFacts& f){
        Bits bits((f.wall.size()+63)/64);
        auto cells=f.fixed();
        for(size_t i=0;i<cells.size();++i)if(cells[i])bits[i/64]|=std::uint64_t{1}<<(i%64);
        return bits;
    }
    bool remember(const ChannelRules& limits,const RouteFacts& f,const Congestion& conflict,bool disconnected){
        if(conflict.workLimited||conflict.roundLimited||conflict.cut.violated())return false;
        Proof p{{},conflict.forcedResource,{}};
        if(disconnected&&conflict.job>=0){
            p.requests.push_back(f.jobs[conflict.job]);
            p.cell=-1;
        }else if(p.cell>=0&&conflict.witness.size()==2){
            for(int j:conflict.witness)p.requests.push_back(f.jobs[j]);
        }else return false;
        if(learned.empty()||!(limits==rules)){learned.clear();rules=limits;}
        auto endpoint=[&](const Request& t){return t.a==p.cell||t.b==p.cell;};
        if(!std::ranges::all_of(p.requests,endpoint))p.blocked=obstacles(f);
        Key key{f.width,f.wall.size(),p.requests.front().a};
        learned.emplace(key,std::move(p));
        return true;
    }
    bool rejects(const ChannelRules& limits,const RouteFacts& f,Congestion& conflict){
        if(learned.empty()||!(limits==rules))return false;
        Bits occupied;
        for(int i=0;i<int(f.jobs.size());++i){
            auto [begin,end]=learned.equal_range({f.width,f.wall.size(),f.jobs[i].a});
            for(auto it=begin;it!=end;++it){
                auto& p=it->second;
                if(!(p.requests.front()==f.jobs[i]))continue;
                int j=0;
                if(p.requests.size()>1){
                    while(j<int(f.jobs.size())&&(j==i||!(p.requests.back()==f.jobs[j])))++j;
                    if(j==int(f.jobs.size()))continue;
                }
                if(!p.blocked.empty()){
                    if(occupied.empty())occupied=obstacles(f);
                    if(!std::equal(p.blocked.begin(),p.blocked.end(),occupied.begin(),
                        [](auto prior,auto now){return (prior&now)==prior;}))continue;
                }
                ++hits;
                conflict={};
                if(p.cell<0)conflict.job=i;
                else{
                    conflict.forcedResource=p.cell;
                    conflict.jobs=conflict.witness={i,j};
                    conflict.resources={p.cell};
                    conflict.claims={conflict.witness};
                }
                return true;
            }
        }
        return false;
    }
};
}
