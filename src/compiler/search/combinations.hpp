#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace physical {
// Zero denotes the frozen parent's choice on every axis. Each nonzero
// assignment has a unique predecessor: decrement its last value, removing
// a zero. Visiting a node opens its children even if installation fails.
// Only the chosen prefix is stored, never the Cartesian product.
struct Combinations {
    using Values=std::vector<std::pair<size_t,size_t>>;
    struct Step {
        size_t rank;
        Values values;
        bool operator<(const Step& other)const{
            if(rank!=other.rank)return rank<other.rank;
            if(values.size()!=other.values.size())return values.size()>other.values.size();
            return values<other.values;
        }
    };
    std::set<Step> pending;
    std::optional<Step> preferred;
    size_t count=0;
    auto next()const{return preferred?pending.find(*preferred):pending.begin();}
    // Change an implicated axis and keep as many other choices as possible.
    // This is a backtracking order, not a deletion rule: a change elsewhere
    // can remove a blocker even when the endpoints are unchanged.
    bool redirect(const Values& tried,const std::set<size_t>& conflict){
        if(conflict.empty())return false;
        preferred.reset();
        size_t best=SIZE_MAX;
        for(auto& step:pending){
            bool changes=false;
            size_t other=0,i=0,j=0;
            while(i<tried.size()||j<step.values.size()){
                auto a=i<tried.size()?tried[i].first:SIZE_MAX;
                auto b=j<step.values.size()?step.values[j].first:SIZE_MAX;
                auto axis=std::min(a,b);
                size_t before=axis==a?tried[i++].second:0;
                size_t after=axis==b?step.values[j++].second:0;
                if(before==after)continue;
                if(conflict.contains(axis))changes=true;
                else ++other;
            }
            if(changes&&other<best){
                best=other;preferred=step;
                if(!other)break;
            }
        }
        return preferred.has_value();
    }
    void addAxis(){
        pending.insert({1,{{count++,1}}});
    }
    // The caller distinguishes an exhausted axis from an interrupted
    // lookup. Interruptions leave the entire prefix open for resumption.
    void expand(std::set<Step>::const_iterator pos,bool present,bool more,bool combine,size_t end=SIZE_MAX){
        preferred.reset();
        auto step=pending.extract(pos);
        if(!present)return;
        auto& [rank,key]=step.value();
        ++rank;
        if(combine){
            const size_t first=key.back().first+1;
            for(size_t i=first;i<std::min(count,end);++i){
                key.emplace_back(i,1);
                pending.insert(step.value());
                key.pop_back();
            }
        }
        if(more){
            ++key.back().second;
            pending.insert(std::move(step));
        }
    }
};
}
