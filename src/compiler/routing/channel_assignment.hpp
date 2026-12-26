#pragma once
#include "placement/transport.hpp"

namespace physical {
// One row consumes exactly one resource per unit of flow. Sharing a hand,
// traversing several cuts or taking a whole station needs separate constraints.
struct ChannelAssignment {
    struct Row { double load; std::vector<int> allowed; };
    std::vector<double> capacity;
    std::vector<Row> rows;

    struct Split {
        std::vector<std::vector<std::pair<int,double>>> witness;
        std::vector<int> restricted,channels;
        double required=0,available=0;
        bool violated()const{return required>available;}
    };
    // This proof is used on integer crossing counts only. Supply to a row
    // bounds its flow, so the eligibility arcs can be unbounded. Reachability
    // then closes the restricted rows under ALL their permitted channels.
    Split split()const{
        int n=int(rows.size()),m=int(capacity.size());
        CapacityFlow f(n+m);
        for(int j=0;j<m;++j)f.link(n+j,f.sink,capacity[j]);
        for(int i=0;i<n;++i){
            f.link(f.source,i,rows[i].load);
            for(int j:rows[i].allowed)f.link(i,n+j,std::numeric_limits<double>::infinity());
        }
        f.solve(0.);
        Split out;
        std::vector<int> queue{f.source};
        std::vector<bool> seen(f.graph.size());
        seen[f.source]=true;
        for(size_t k=0;k<queue.size();++k)for(auto& a:f.graph[queue[k]])if(a.room>0&&!seen[a.to]){
            seen[a.to]=true;
            queue.push_back(a.to);
        }
        if(queue.size()>1){
            for(int i=0;i<n;++i)if(seen[i]){
                out.restricted.push_back(i);
                out.required+=rows[i].load;
            }
            for(int j=0;j<m;++j)if(seen[n+j]){
                out.channels.push_back(j);
                out.available+=capacity[j];
            }
        }else{
            out.witness.resize(n);
            for(int i=0;i<n;++i)for(auto& a:f.graph[i])if(a.to>=n&&a.to<n+m){
                double q=f.graph[a.to][a.back].room;
                if(q>0)out.witness[i].emplace_back(a.to-n,q);
            }
        }
        return out;
    }
};

// A prefix is a decision, not a permanent commitment. When there are
// exactly two columns the remaining total fixes column 1 once column 0
// is known. Tabulate reachable suffix loads, not one predecessor per load.
// Without an exact small table, the same cursor just visits more prefixes.
struct WholeChannels {
    std::vector<std::vector<double>> suffix;
    std::vector<double> total;
    template<class GetRow>
    WholeChannels(const std::vector<double>& cap,int n,GetRow row,double tolerance){
        if(cap.size()!=2)return;
        // Certify exact binary additions/subtractions. Never round rates
        // onto an invented unit. Sparse tables are an optimization only.
        double bound=std::max(cap[0],cap[1]),scale=1;
        for(int i=0;i<n;++i)bound+=row(i).load;
        auto exact=[&](double v){
            while(std::trunc(v*scale)!=v*scale&&bound*scale<0x1p51)scale*=2;
            return bound*scale<0x1p51;
        };
        if(!exact(cap[0])||!exact(cap[1]))return;
        for(int i=0;i<n;++i)if(!exact(row(i).load))return;
        constexpr size_t maxEntries=(1<<20)/sizeof(double);
        if(size_t(n)>=maxEntries)return;
        std::vector<std::vector<double>> table(n+1);
        std::vector<double> sum(n+1);
        table[n].push_back(0);
        size_t entries=1;
        for(int i=n-1;i>=0;--i){
            const auto& r=row(i);
            sum[i]=sum[i+1]+r.load;
            auto& values=table[i];
            for(double x:table[i+1])for(int j:r.allowed){
                double y=x+(j==0?r.load:0.);
                if(y<=cap[0]+tolerance&&sum[i]-y<=cap[1]+tolerance)values.push_back(y);
            }
            std::ranges::sort(values);
            values.erase(std::unique(values.begin(),values.end()),values.end());
            entries+=values.size();
            if(entries>maxEntries)return;
        }
        suffix=std::move(table);total=std::move(sum);
    }
    template<class Allowed>
    std::vector<int> choices(int i,double load,const Allowed& allowed,const std::vector<double>& free,
                             double tolerance)const{
        std::vector<int> legal;
        for(int j:allowed){
            if(load>free[j]+tolerance)continue;
            if(!suffix.empty()){
                double a=free[0]-(j==0?load:0.),b=free[1]-(j==1?load:0.);
                auto& values=suffix[i+1];
                auto it=std::partition_point(values.begin(),values.end(),
                    [&](double x){return total[i+1]-x>b+tolerance;});
                if(it==values.end()||*it>a+tolerance)continue;
            }
            legal.push_back(j);
        }
        return legal;
    }
};
}
