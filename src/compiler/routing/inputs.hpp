#pragma once
#include "search/state.hpp"

namespace physical {
// The player selects a maximum grade for every external item inlet. Thus
// all candidate ports of one material can use the same tier. Cut the
// actual withdrawals at equal intervals, before constructing any rows.
// The cut has a physical consequence: a straddling machine gets two arms.
struct InletPlan {
    struct Share {int inlet; double rate;}; // -1 draws from local producers
    using Shares=vector<Share>;
    vector<map<string,Shares>> shares;
    map<string,int> counts;
    const Shares& get(int machine,const string& key)const{
        static const Shares none;
        if(shares.empty()||machine<0)return none;
        auto& m=shares.at(machine);
        auto it=m.find(key);
        return it==m.end()?none:it->second;
    }
    bool split(int id)const{
        return !shares.empty()&&ranges::any_of(shares[id],[](auto& entry){return entry.second.size()>1;});
    }
    bool separate(int a,int b)const{
        if(shares.empty())return false;
        if(split(a)||split(b))return true;
        for(auto& [k,part]:shares[a]){
            auto& other=get(b,k);
            if(!other.empty()&&part.front().inlet!=other.front().inlet)return true;
        }
        return false;
    }
    // Without a clock, a machine upstream of a shared pickup can run at
    // nameplate speed. In each repeating, symmetric bundle put the spare
    // capacity on its common tail, fed from the two sides. The middle
    // machine then receives exactly the residual from each side. Do not
    // redistribute work across recipes, direct connections or metered rows.
    static void loadTails(const Problem& p,const vector<bool>& mapped,vector<double>& load){
        if(!p.centralized||p.quota)return;
        for(auto& m:p.modules){
            if(m.count<2||!m.draw.empty()||!m.charge.empty()||
               find(mapped.begin()+m.first,mapped.begin()+m.first+m.count,true)!=mapped.begin()+m.first+m.count)continue;
            const Pin* input=nullptr;
            for(auto& x:m.pins)if(x.amount<0){
                if(input||x.fluid){input=nullptr;break;}
                input=&x;
            }
            if(!input||p.retention.contains(input->key))continue;
            double capacity=p.hw.capacity(input->key,p.maxTier,true);
            double total=p.boundary.at(input->key);
            if(total<=capacity+eps||abs(total+input->amount*m.crafts)>eps)continue;
            int ports=int(ceil((total-eps)/capacity)),groups=gcd(m.count,ports),width=m.count/groups;
            if((ports/groups)%2||width<3)continue;
            double tail=m.crafts/groups-(width-1)*m.cap;
            if(tail<=eps||tail>=m.cap-eps)continue;
            for(int i=0;i<m.count;++i)load[m.first+i]=i%width==width/2?tail:m.cap;
        }
    }
    InletPlan(const Problem& p,const vector<double>& load,const vector<int>& order,
              const string& material={},const vector<int>& priority={}){
        require(material.empty()==priority.empty()&&(p.centralized||priority.empty()),"invalid inlet grouping");
        set<string> local;
        for(auto& m:p.modules)for(auto& x:m.pins)
            if(!x.fluid&&x.amount>0&&p.boundary.at(x.key)>eps)local.insert(x.key);
        if(!p.centralized&&local.empty())return;
        map<string,vector<pair<int,double>>> jobs;
        for(int id:order)for(auto& x:p.module(id).pins){
            if(x.fluid||x.amount>=0||p.retention.contains(x.key))continue;
            // A local deposit and an external belt can share one lane.
            // Above it, allocate a real pickup for each source of supply.
            bool shared=local.contains(x.key);
            if((!p.centralized&&!shared)||p.boundary.at(x.key)<=p.hw.capacity(x.key,p.maxTier,!shared)+eps)continue;
            jobs[x.key].emplace_back(id,-x.amount*load[id]);
        }
        if(!priority.empty()){
            auto it=jobs.find(material);
            require(it!=jobs.end()&&it->second.size()==priority.size(),"unknown inlet grouping");
            vector<int> rank(load.size(),-1);
            for(int i=0;i<int(priority.size());++i){
                int id=priority[i];
                require(id>=0&&id<int(load.size())&&rank[id]<0,"invalid inlet priority");
                rank[id]=i;
            }
            auto& items=it->second;
            for(auto [id,rate]:items)require(rank[id]>=0,"machine outside inlet grouping");
            ranges::sort(items,{},[&](auto& v){return rank[v.first];});
        }
        if(jobs.empty())return;
        shares.resize(load.size());
        for(auto& [key,items]:jobs){
            double cap=p.hw.capacity(key,p.maxTier,true);
            double amount=p.boundary.at(key);
            int n=int(ceil((amount-eps)/cap));
            counts[key]=n;
            double target=amount/n;
            // Prefer whole withdrawals in each bucket. Preserve station
            // order unless a complete withdrawal fits the gap further on.
            int inlet=0;
            double free=target;
            for(auto i=items.begin();i!=items.end();++i){
                if(inlet<n&&i->second>free+eps){
                    auto fit=find_if(i+1,items.end(),[&](auto& v){return abs(v.second-free)<=eps;});
                    if(fit!=items.end())iter_swap(i,fit);
                }
                auto [machine,rate]=*i;
                while(rate>eps){
                    if(inlet>=n){
                        if(!local.contains(key))throw Blocked("external supply mismatch",-1,key);
                        shares[machine][key].push_back({-1,rate});
                        break;
                    }
                    double take=min(rate,free);
                    shares[machine][key].push_back({inlet,take});
                    rate-=take;
                    free-=take;
                    if(free<=eps){++inlet;free=target;}
                }
            }
            require(inlet==n&&abs(free-target)<eps,"unassigned input quantity "+key);
        }
    }
};
}
