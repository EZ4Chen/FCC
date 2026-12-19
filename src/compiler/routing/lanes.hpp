#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <vector>

namespace physical {
inline constexpr int exactStops=14;

struct DepositLoad {
    double left,right;
    bool reversible;
};

// Each row can exchange its two loads as a unit. Subtract the common
// portion first, including both possible landing lanes of an axial drop.
// Explore the better balanced orientation first, undoing a choice only
// when later deposits cannot fit. No track is mutated until all fit.
inline std::optional<std::vector<bool>> depositDirections(const std::vector<DepositLoad>& loads,
                                                          double capacity,double tolerance){
    struct Move {int index;double amount;bool left;};
    std::vector<Move> moves;
    double left=0,right=0;
    for(int i=0;i<int(loads.size());++i){
        auto [a,b,free]=loads[i];
        if(!free||a==b){left+=a;right+=b;continue;}
        double common=std::min(a,b);
        left+=common;right+=common;
        moves.push_back({i,std::abs(a-b),a>b});
    }
    capacity+=tolerance;
    if(std::max(left,right)>capacity)return {};
    std::ranges::stable_sort(moves,std::greater<>(),&Move::amount);
    struct Frame {double left,right;int next=0;};
    std::vector<Frame> stack{{left,right}};
    std::vector<bool> flip(loads.size());
    // As with stop ordering, bound work on large plants. Reserve the full
    // first traversal plus both orientations of the exact-size tree.
    auto remaining=moves.size()+(1u<<(exactStops+1));
    while(!stack.empty()){
        size_t depth=stack.size()-1;
        if(depth==moves.size())return flip;
        auto& node=stack.back();
        if(node.next==2||(node.next&&node.left==node.right)){stack.pop_back();continue;}
        if(!remaining)break;
        --remaining;
        auto choice=moves[depth];
        bool prefer=node.left==node.right?choice.left:node.left<node.right;
        bool toLeft=node.next++==0?prefer:!prefer;
        double a=node.left+(toLeft?choice.amount:0),b=node.right+(toLeft?0:choice.amount);
        if(std::max(a,b)>capacity)continue;
        flip[choice.index]=toLeft!=choice.left;
        stack.push_back({a,b});
    }
    return {};
}
}
