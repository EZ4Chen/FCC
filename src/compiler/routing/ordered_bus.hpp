#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

namespace physical {
// Fixed traversal, independent half-open intervals. A missing interval
// has no realization in this subproblem. It says nothing about rerouting
// the trunk, changing the order or splitting a withdrawal differently.
struct OrderedBus {
    using Cost=std::int64_t;
    Cost cost=0;
    std::vector<size_t> starts;

    template<class Price>
    static std::optional<OrderedBus> solve(size_t count,Price price){
        struct Prefix {Cost cost;size_t first,groups;};
        std::vector<std::optional<Prefix>> best(count+1);
        best[0]=Prefix{0,0,0};
        for(size_t end=1;end<=count;++end)for(size_t i=0;i<end;++i){
            if(!best[i])continue;
            std::optional<Cost> fee=price(i,end);
            if(!fee)continue;
            if(*fee<0||*fee>std::numeric_limits<Cost>::max()-best[i]->cost)
                throw std::overflow_error("invalid interval price");
            Prefix next{best[i]->cost+*fee,i,best[i]->groups+1};
            auto& at=best[end];
            if(!at||next.cost<at->cost||(next.cost==at->cost&&next.groups<at->groups))at=next;
        }
        if(!best[count])return std::nullopt;
        OrderedBus out{best[count]->cost,{}};
        for(size_t end=count;end;end=best[end]->first)out.starts.push_back(best[end]->first);
        std::reverse(out.starts.begin(),out.starts.end());
        return out;
    }
};
}
