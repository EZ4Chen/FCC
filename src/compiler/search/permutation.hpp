#pragma once
#include <algorithm>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <vector>

namespace physical {
// Forward Fisher-Yates. std::shuffle leaves both draw order and index
// reduction to the standard library. The planner must spend the same
// random stream on a given sequence, including the next annealing step.
inline void permute(std::vector<int>& values,std::mt19937& rng){
    constexpr std::uint64_t range=std::uint64_t(std::mt19937::max())+1;
    // Banks and tracks have signed int IDs; even the full ID space
    // must fit in a draw before reducing it to an array index.
    if(values.size()>range)throw std::length_error("permutation exceeds the 32-bit ID space");
    for(std::size_t i=1;i<values.size();++i){
        const auto count=i+1;
        // Discard incomplete residue classes to keep all positions equiprobable.
        const auto limit=range-range%count;
        std::uint64_t draw;
        do{draw=rng();}while(draw>=limit);
        std::swap(values[i],values[draw%count]);
    }
}
}
