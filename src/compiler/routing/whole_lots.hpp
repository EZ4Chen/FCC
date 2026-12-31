#pragma once
#include "routing/lanes.hpp"
#include <fcc/model/rates.hpp>
#include <numeric>
#include <queue>

namespace physical {
// One discrete decision for both independent sources and splitter children.
// A label records which region owns a lot, never how its flow will be paired
// inside that region. All rates are in the original units.
struct WholeLots {
    using Labels=std::vector<int>;
    std::vector<double> amounts,targets;
    static bool same(double a,double b){
        return fcc::rates::atMost(a,b)&&fcc::rates::atMost(b,a);
    }
    // Ordered and largest-residual placements are inexpensive witnesses.
    // Reopen individual labels if they miss, or more choices were requested.
    // The work allowance is shared by all cuts of a tree. Exhausting it
    // means no further proposal on this page, never infeasibility.
    std::vector<Labels> choices(size_t limit,size_t& work,const std::vector<Labels>& preferred={})const{
        using fcc::rates::atMost;
        std::vector<Labels> result;
        size_t n=amounts.size(),k=targets.size();
        auto positive=[](double x){return x>0&&std::isfinite(x);};
        if(!limit||!k||n<k||!std::ranges::all_of(amounts,positive)||!std::ranges::all_of(targets,positive)||
           !atMost(std::ranges::max(amounts),std::ranges::max(targets)))return result;
        Labels owner(n),order(n);
        std::iota(order.begin(),order.end(),0);
        auto offer=[&]{
            if(std::ranges::find(result,owner)!=result.end())return;
            std::vector<double> loads(k);
            for(size_t i=0;i<n;++i)loads[owner[i]]+=amounts[i];
            for(size_t j=0;j<k;++j)if(!same(loads[j],targets[j]))return;
            result.push_back(owner);
        };
        // With prices, search in the order of the actual receiving ports.
        // An unpriced greedy prefix must not fill the priced page.
        if(preferred.empty()){
            size_t first=0;
            for(size_t j=0;j<k;++j){
                double sum=0;
                while(first<n&&!atMost(targets[j],sum)){
                    sum+=amounts[first];owner[first++]=int(j);
                }
                if(!same(sum,targets[j]))break;
            }
            if(first==n)offer();
            if(result.size()==limit)return result;
        }

        std::ranges::stable_sort(order,std::greater<>(),[&](int i){return amounts[i];});
        if(preferred.empty()){
            std::priority_queue<std::pair<double,int>> room;
            for(int j=0;j<int(k);++j)room.emplace(targets[j],j);
            size_t placed=0;
            for(int i:order){
                if(room.empty()||!atMost(amounts[i],room.top().first))break;
                auto [left,j]=room.top();room.pop();
                owner[i]=j;++placed;
                if(!same(amounts[i],left))room.emplace(left-amounts[i],j);
            }
            if(placed==n&&room.empty())offer();
            if(result.size()==limit||!work)return result;
        }

        // Each frame restores its exact previous sum. Equal-sized lots
        // have different physical ports and must retain distinct labels.
        std::vector<double> load(k),before(n);
        std::vector<size_t> next(n);
        size_t depth=0;
        while(work&&result.size()<limit){
            if(next[depth]==k){
                if(!depth)break;
                --depth;
                load[owner[order[depth]]]=before[depth];
                continue;
            }
            --work;
            int i=order[depth],j=int(next[depth]++);
            if(!preferred.empty())j=preferred[i][j];
            double sum=load[j]+amounts[i];
            if(!atMost(sum,targets[j]))continue;
            before[depth]=load[j];load[j]=sum;owner[i]=j;
            if(depth+1==n){
                offer();
                load[j]=before[depth];
            }else next[++depth]=0;
        }
        return result;
    }
};
}
