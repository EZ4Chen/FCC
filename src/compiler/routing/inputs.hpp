#pragma once
#include "search/state.hpp"

namespace physical {
// A grouped inlet supplies an equal share of the external contract. The
// fastest enabled belt sets a lower bound, not the chosen number of feeds.
struct InletPlan {
    struct Share {int inlet; double rate;}; // -1 draws from local producers
    using Shares=vector<Share>;
    vector<map<string,Shares>> shares;
    map<string,int> counts;
    struct Range {int machines=0,slots=0;};
    using Ranges=map<string,Range>;
    Ranges stations;
    static Ranges candidates(const Problem& p){
        Ranges result;
        if(!p.centralized)return result;
        set<string> dedicated;
        for(auto& m:p.modules)for(auto& x:m.pins)if(!x.fluid&&p.boundary.at(x.key)>eps){
            if(x.amount>=0||p.retention.contains(x.key)||p.entry(x.key).through||
               p.perish.contains(x.key)||m.ejection||m.thermal){
                dedicated.insert(x.key);
                continue;
            }
            auto& range=result[x.key];
            range.machines+=m.count;
            range.slots+=4*m.size*m.count;
        }
        for(auto& key:dedicated)result.erase(key);
        return result;
    }
    static int minimum(const Problem& p,const string& key,int tier){
        return max(1,int(ceil((p.boundary.at(key)-eps)/p.hw.capacity(key,tier,true))));
    }
    static int count(const Problem& p,const string& key,const map<string,int>& chosen){
        auto it=chosen.find(key);
        return it==chosen.end()?minimum(p,key,p.maxTier):it->second;
    }
    // Priority proposals only. The partition cursor also covers integers
    // between and beyond these breaks, including jointly changed counts.
    void propose(const Problem& p,const map<string,int>& chosen,vector<Alternative>& moves)const{
        if(stations.empty())return;
        set<map<string,int>> seen;
        auto offer=[&](map<string,int> candidate){
            if(candidate!=chosen&&seen.insert(candidate).second)
                moves.push_back({-1,{},Alternative::Inlets,{},move(candidate)});
        };
        for(int grade=p.maxTier-1;grade>0;--grade){
            auto next=chosen;
            for(auto& [key,range]:stations){
                int n=minimum(p,key,grade);
                if(n>count(p,key,chosen)&&n<=range.slots)next[key]=n;
            }
            offer(move(next));
        }
        for(auto& [key,range]:stations){
            int n=count(p,key,chosen);
            auto tryCount=[&](int ports){
                auto next=chosen;
                next[key]=ports;
                offer(move(next));
            };
            if(n>1&&n<range.machines&&range.machines%n)tryCount(n+1);
            for(int grade=p.maxTier-1;grade>0;--grade){
                int ports=minimum(p,key,grade);
                if(ports>n&&ports<=range.slots)tryCount(ports);
            }
        }
    }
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
    // A fractional supplement should not take a full hand. Decide the
    // restriction only once the installed beacons and arms are known.
    void sizeHands(const Problem& p,FactoryState& s)const{
        if(shares.empty())return;
        for(auto& t:s.tracks)for(auto& u:t.taps){
            if(u.arm<0||get(u.machine,t.key).size()<2)continue;
            auto& arm=s.assets.at(u.arm);
            auto& type=p.hw.at(arm.name);
            double batch=-u.amount/s.machines.at(u.machine).load;
            int hand=max(1,int(round(batch)));
            bool fixed=abs(batch-hand)<eps;
            if(!type.full&&(fixed||batch<1)&&hand<=p.hw.hand(type,t.key)&&
               arm.stroke.rate(type,hand)+eps>=peakRate(p,s,u))arm.stack=hand;
            t.intakeOrder=fixed?2:1;
        }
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
    static void loadTails(const Problem& p,const vector<bool>& mapped,vector<double>& load,
                          const map<string,int>& chosen){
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
            double total=p.boundary.at(input->key);
            if(total<=eps||abs(total+input->amount*m.crafts)>eps)continue;
            int ports=count(p,input->key,chosen),groups=gcd(m.count,ports),width=m.count/groups;
            if((ports/groups)%2||width<3)continue;
            double tail=m.crafts/groups-(width-1)*m.cap;
            if(tail<=eps||tail>=m.cap-eps)continue;
            for(int i=0;i<m.count;++i)load[m.first+i]=i%width==width/2?tail:m.cap;
        }
    }
    InletPlan(const Problem& p,const vector<double>& load,const vector<int>& order,
              const map<string,int>& chosen,const string& material={},const vector<int>& priority={}){
        require(material.empty()==priority.empty()&&(p.centralized||priority.empty()),"invalid inlet grouping");
        require(p.centralized||chosen.empty(),"distributed feed cannot specify grouped inlets");
        set<string> local;
        for(auto& m:p.modules)for(auto& x:m.pins)
            if(!x.fluid&&x.amount>0&&p.boundary.at(x.key)>eps)local.insert(x.key);
        if(!p.centralized&&local.empty())return;
        stations=candidates(p);
        map<string,vector<pair<int,double>>> jobs;
        for(int id:order)for(auto& x:p.module(id).pins){
            if(x.fluid||x.amount>=0||p.retention.contains(x.key))continue;
            // A local deposit and an external belt can share one lane.
            // Above it, allocate a real pickup for each source of supply.
            bool shared=local.contains(x.key);
            if(p.boundary.at(x.key)<=eps)continue;
            if(!chosen.contains(x.key)&&((!p.centralized&&!shared)||
               p.boundary.at(x.key)<=p.hw.capacity(x.key,p.maxTier,!shared)+eps))continue;
            jobs[x.key].emplace_back(id,-x.amount*load[id]);
        }
        for(auto& [key,n]:chosen)
            require(stations.contains(key)&&n>minimum(p,key,p.maxTier)&&n<=stations.at(key).slots,"invalid grouped inlet choice");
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
            int n=count(p,key,chosen);
            require(n>0&&amount/n<=cap+eps,"insufficient inlet capacity");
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
            if(inlet!=n||abs(free-target)>=eps)throw Blocked("unassigned input quantity",-1,key);
        }
    }
};
}
