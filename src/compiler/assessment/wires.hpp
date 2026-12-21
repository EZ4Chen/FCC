#pragma once
#include <map>
#include <utility>
#include <vector>

namespace fcc::signals {
// Entity numbers alone would short the two colours and both sides of
// every combinator. A conductor joins only the indicated connectors.
using Port=std::pair<int,int>;
struct Conductors {
    std::map<Port,std::vector<Port>> edges;
    std::map<Port,int> net;
    std::vector<std::vector<Port>> components;
    void join(int a,int i,int b,int j){
        edges[{a,i}].emplace_back(b,j);
        edges[{b,j}].emplace_back(a,i);
    }
    void resolve(){
        net.clear();components.clear();
        for(auto& [start,_]:edges)if(!net.contains(start)){
            int id=int(components.size());
            auto& work=components.emplace_back();
            work.push_back(start);
            net.emplace(start,id);
            for(std::size_t i=0;i<work.size();++i)
                for(auto next:edges.at(work[i]))if(net.emplace(next,id).second)work.push_back(next);
        }
    }
};
}
