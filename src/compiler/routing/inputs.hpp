#pragma once
#include "search/state.hpp"
#include "routing/channel_assignment.hpp"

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
    // A terminal can consume the entire boundary from several independent
    // contacts. This is a proposal, not a lower bound on inlet count: a
    // single serial belt with additional hands remains in the domain.
    static map<string,int> parallel(const Problem& p,const Module& m,map<string,int> chosen){
        auto ranges=candidates(p);
        for(auto& pin:m.pins){
            auto& key=pin.key;
            auto it=ranges.find(key);
            if(it==ranges.end()||it->second.machines!=1||pin.amount>=0)continue;
            double rate=0;
            for(auto& arm:p.hw.arms)if(!arm.full&&(!m.filtered.contains(key)||arm.filters))
                rate=max(rate,p.hw.movingRate(arm,key,p.maxTier,true));
            double q=p.boundary.at(key);
            if(rate<=eps||q>rate*it->second.slots+eps)continue;
            int n=int(ceil((q-eps)/rate));
            if(n>count(p,key,chosen))chosen[key]=n;
        }
        return chosen;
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
    // Rebuild all rows from the same external contract. Only a selected
    // whole withdrawal is fixed. Flexible rows share the *remaining* margins
    // without inheriting any assignments made by the ordered proposal.
    using Withdrawals=vector<pair<int,double>>;
    bool allocate(const string& key,const Withdrawals& items,int n,double amount,bool local,SiteDomain& sites){
        double target=amount/n,supplement=0;
        if(local){
            for(auto& [id,q]:items)supplement+=q;
            supplement-=amount;
        }
        int columns=n+(supplement>eps);
        if(columns<2||items.size()<2)return false;
        bool whole=int(items.size())>=columns,any=false;
        for(auto& [id,q]:items){
            bool fits=q<=max(target,supplement)+eps;
            whole&=fits;any|=fits;
        }
        if(!any)return false;
        int mode=sites.choose({"intake:"+key,-1,0},whole?3:2);
        if(!mode)return false;
        vector<double> free(n,target);
        if(columns>n)free.push_back(supplement);
        vector<int> allowed(columns);
        iota(allowed.begin(),allowed.end(),0);
        bool all=mode==1&&whole;
        optional<WholeChannels> domain;
        if(all)domain.emplace(free,int(items.size()),[&](int i){
            return ChannelAssignment::Row{items[i].second,allowed};
        },eps);
        Withdrawals flexible;
        auto add=[&](int id,int j,double q){
            shares[id][key].push_back({j<n?j:-1,q});
            free[j]-=q;
        };
        for(int i=0;i<int(items.size());++i){
            auto [id,q]=items[i];
            vector<int> options;
            if(all)options=domain->choices(i,q,allowed,free,eps);
            else{
                options.push_back(-1);
                for(int j:allowed)if(q<=free[j]+eps)options.push_back(j);
            }
            if(options.empty())throw Blocked("indivisible intake prefix exceeds capacity",-1,key);
            int j=options[sites.choose({"source:"+key,id,0},int(options.size()))];
            if(j<0)flexible.emplace_back(id,q);
            else add(id,j,q);
        }
        int j=0;
        for(auto [id,q]:flexible)while(q>eps){
            while(j<columns&&free[j]<=eps)++j;
            if(j==columns)throw Blocked("intake residual exceeds capacity",-1,key);
            double take=min(q,free[j]);
            add(id,j,take);q-=take;
        }
        for(double q:free)if(abs(q)>eps)throw Blocked("unassigned intake quantity",-1,key);
        return true;
    }
    InletPlan()=default;
    InletPlan(const Problem& p,const vector<double>& load,const vector<int>& order,
              const map<string,int>& chosen,const string& material={},const vector<int>& priority={},
              SiteDomain* sites=nullptr){
        require(material.empty()==priority.empty()&&(p.centralized||priority.empty()),"invalid inlet grouping");
        set<string> local;
        for(auto& m:p.modules)for(auto& x:m.pins)
            if(!x.fluid&&x.amount>0&&p.boundary.at(x.key)>eps)local.insert(x.key);
        // An omitted distributed count retains free grouping by the router.
        // An explicit count binds withdrawals, never the edge spacing.
        if(!p.centralized&&chosen.empty()&&local.empty())return;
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
            require(stations.contains(key)&&n>1&&n>=minimum(p,key,p.maxTier)+int(p.centralized)&&n<=stations.at(key).slots,"invalid grouped inlet choice");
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
            if(sites&&allocate(key,items,n,amount,local.contains(key),*sites))continue;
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
