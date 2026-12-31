#pragma once
#include <fcc/language.hpp>
#include <fcc/model/production.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace retention {
// Material units differ between recipes. Express work in progress as
// seconds of planned throughput, then convert it back to each input.
struct Loop {
    int component=0,steps=0,wave=0,lot=0,working=0;
    double rate=0;
    std::map<std::string,int> withdrawals;
    std::set<std::string> producers;
};
using Loops=std::map<std::string,Loop>;
inline Loops circulation(const fcc::production::Graph& graph){
    using namespace std;
    // u -> step -> v replaces the input/output Cartesian product. A step
    // and a material are in the same SCC exactly when the step can return
    // that material along a directed path. Boundary vertices are one-way.
    int materials=int(graph.materials.size()),n=materials+int(graph.steps.size());
    vector<vector<int>> succ(n),pred(n);
    for(auto& port:graph.ports)if(!port.external()){
        int u=materials+port.step,v=port.material;
        if(!port.source())swap(u,v);
        succ[u].push_back(v);
        pred[v].push_back(u);
    }
    // Iterative SCC decomposition. A large imported factory must not
    // consume one native stack frame per recipe.
    vector<bool> seen(n);
    vector<int> order,component(n,-1);
    for(int i=0;i<n;++i)if(!seen[i]){
        vector<pair<int,size_t>> stack{{i,0}};
        seen[i]=true;
        while(!stack.empty()){
            auto& [u,next]=stack.back();
            if(next==succ[u].size()){order.push_back(u);stack.pop_back();continue;}
            int v=succ[u][next++];
            if(!seen[v]){seen[v]=true;stack.emplace_back(v,0);}
        }
    }
    while(!order.empty()){
        int i=order.back();order.pop_back();
        if(component[i]>=0)continue;
        vector<int> stack{i};
        component[i]=i;
        while(!stack.empty()){
            int u=stack.back();stack.pop_back();
            for(int v:pred[u])if(component[v]<0){component[v]=i;stack.push_back(v);}
        }
    }
    vector<Loop> loops(materials);
    vector<double> seconds(n),wave(materials),lot(materials);
    vector<int> count(n);
    for(int i=0;i<int(graph.steps.size());++i){
        auto& row=graph.steps[i];
        if(row.count<=0||!(row.crafts>0))throw invalid_argument(fcc::tr("回路缺少有效的生产负载","The loop has no effective production load"));
        int c=component[materials+i];
        map<int,double> draws;
        for(int id:row.ports){
            auto& p=graph.ports[id];
            if(component[p.material]!=c)continue;
            if(p.source())loops[p.material].producers.insert(row.id);
            else draws[p.material]+=p.batch;
        }
        if(draws.empty())continue;
        seconds[c]+=row.count/row.crafts;
        ++count[c];
        for(auto [u,batch]:draws){
            if(!(batch>0&&batch<=1.e9))throw invalid_argument(fcc::tr("回路单批用量超出范围 ","Batch size out of range for loop material ")+row.id);
            loops[u].withdrawals.emplace(row.id,max(1,int(ceil(batch-1.e-9))));
            loops[u].rate+=row.crafts*batch;
            wave[u]+=batch*row.count;
            lot[u]=max(lot[u],batch);
        }
    }
    Loops result;
    auto rounded=[](double x){
        if(!(x>0&&x<=1.e9))throw invalid_argument(fcc::tr("回路库存超出可计量范围","Loop inventory exceeds the supported range"));
        return max(1,int(ceil(x-1.e-9)));
    };
    for(int u=0;u<materials;++u)if(loops[u].rate>0){
        auto& v=loops[u];
        v.component=component[u];
        v.steps=count[v.component];
        v.wave=rounded(wave[u]);
        v.lot=rounded(lot[u]);
        v.working=max(v.wave,rounded(v.rate*seconds[v.component]));
        result.emplace(graph.materials[u].key,std::move(v));
    }
    return result;
}
inline Loops circulation(const nlohmann::json& ir){return circulation(fcc::production::Graph(ir));}
} // namespace retention
