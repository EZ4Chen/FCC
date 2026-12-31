#pragma once
#include <algorithm>
#include <map>
#include <numeric>
#include <utility>
#include <vector>

namespace physical {
// One bank, one contact per lane, compatibility independent of the other
// pairs. Only these local faces enter the subset table, never a factory.
// The value of a state is a bound. Its choices retain ALL completions of
// the requested size, including nonmaximum matchings and different orders.
class LanePairs {
public:
    using Row=std::vector<int>;
    using Edge=std::pair<int,int>;
private:
    std::vector<std::vector<bool>> allowed;
    std::map<Row,int> bounds;
public:
    explicit LanePairs(int n):allowed(n,std::vector<bool>(n)){}
    void allow(int i,int j){
        allowed.at(i).at(j)=allowed.at(j).at(i)=true;
        bounds.clear();
    }
    Row all()const{
        Row result(allowed.size());std::iota(result.begin(),result.end(),0);
        return result;
    }
    static Row without(Row row,int a,int b=-1){
        std::erase(row,a);
        if(b>=0)std::erase(row,b);
        return row;
    }
    int maximum(const Row& row){
        if(row.size()<2)return 0;
        auto [it,inserted]=bounds.try_emplace(row);
        if(!inserted)return it->second;
        int first=row.front(),best=0;
        for(size_t j=1;j<row.size();++j)if(allowed[first][row[j]]){
            best=std::max(best,1+maximum(without(row,first,row[j])));
            if(best==int(row.size()/2))return it->second=best;
        }
        return it->second=std::max(best,maximum(without(row,first)));
    }
    // Fix a pair only for this branch. If more pairs must fit, solve
    // again on the remaining pins, with no commitments from the first fit.
    std::vector<Edge> choices(const Row& row,int pairs){
        std::vector<Edge> result;
        if(pairs<=0||size_t(pairs)>row.size()/2)return result;
        for(int i:row)for(int j:row)if(i<j&&allowed[i][j]&&
                (pairs==1||maximum(without(row,i,j))>=pairs-1))result.emplace_back(i,j);
        return result;
    }
};
}
