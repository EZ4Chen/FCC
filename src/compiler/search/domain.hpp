#pragma once
#include <algorithm>
#include <cstddef>
#include <numeric>
#include <random>
#include <vector>

namespace physical {
// Axis i has the parent's choice 0 and alternatives 1..last[i]. Walk
// bounded compositions of increasing sum. There is no product-size counter
// to overflow, no frontier proportional to the number of combinations and
// no dependency on any previously installed combination being feasible.
struct DecisionProduct {
    std::vector<size_t> last, value;
    size_t distance=0;
    void axis(size_t alternatives){
        last.push_back(alternatives);
        value.push_back(0);
    }
    bool done()const{return value==last;}
    bool next(){
        size_t sum=0,capacity=0;
        for(size_t i=value.size();i-->0;){
            if(value[i]&&sum<capacity){
                --value[i];
                fill(i+1,sum+1);
                return true;
            }
            sum+=value[i];
            capacity+=last[i];
        }
        if(distance==capacity)return false;
        fill(0,++distance);
        return true;
    }
    // An independent proposal must not advance or discard the ordered
    // cursor. A sparse draw still gives every non-parent assignment support.
    template<class Rng>
    std::vector<size_t> draw(Rng& rng)const{
        std::vector<size_t> result(last.size());
        if(last.empty())return result;
        std::uniform_int_distribution<size_t> select(0,last.size()-1);
        auto forced=select(rng);
        for(size_t i=0;i<last.size();++i)if(last[i]&&(i==forced||select(rng)==0))
            result[i]=std::uniform_int_distribution<size_t>(1,last[i])(rng);
        return result;
    }
private:
    void fill(size_t first,size_t total){
        for(size_t i=first;i<value.size();++i){
            value[i]=std::min(total,last[i]);
            total-=value[i];
        }
    }
};
}
