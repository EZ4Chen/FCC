#pragma once
#include <fcc/language.hpp>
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
inline Loops circulation(const nlohmann::json& ir){
    using namespace std;
    map<string,int> id;
    for(auto& [k,_]:ir.at("nets").items())id.emplace(k,int(id.size()));
    struct Step {string id;map<int,double> in;vector<int> out;int count;double crafts;};
    vector<Step> rows;
    int n=int(id.size());
    vector<vector<int>> succ(n),pred(n);
    for(auto& m:ir.at("modules")){
        auto& row=rows.emplace_back();
        row.id=m.at("id");
        row.count=m.at("count");
        row.crafts=m.at("crafts");
        if(row.count<=0||!(row.crafts>0))throw invalid_argument(fcc::tr("回路缺少有效的生产负载","The loop has no effective production load"));
        for(auto& p:m.at("ports")){
            int k=id.at(p.at("net").get<string>());
            if(p.at("side")=="out")row.out.push_back(k);
            else row.in[k]+=p.at("amount").get<double>();
        }
        if(m.contains("fuel")){
            auto& f=m.at("fuel");
            row.in[id.at(f.at("net").get<string>())]+=f.at("amount").get<double>();
        }
        for(auto [u,_]:row.in)for(int v:row.out){
            succ[u].push_back(v);
            pred[v].push_back(u);
        }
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
    vector<Loop> loops(n);
    vector<double> seconds(n),wave(n),lot(n);
    vector<int> count(n);
    for(auto& row:rows){
        set<int> visited;
        for(auto [u,batch]:row.in){
            int c=component[u];
            if(none_of(row.out.begin(),row.out.end(),[&](int v){return component[v]==c;}))continue;
            if(visited.insert(c).second){
                for(int v:row.out)if(component[v]==c)loops[v].producers.insert(row.id);
                seconds[c]+=row.count/row.crafts;
                ++count[c];
            }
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
    for(auto& [key,u]:id)if(loops[u].rate>0){
        auto& v=loops[u];
        v.component=component[u];
        v.steps=count[v.component];
        v.wave=rounded(wave[u]);
        v.lot=rounded(lot[u]);
        v.working=max(v.wave,rounded(v.rate*seconds[v.component]));
        result.emplace(key,v);
    }
    return result;
}
} // namespace retention
