#pragma once
#include <fcc/model/rates.hpp>
#include <fcc/model/sharing.hpp>

namespace fcc::sharing {
// With unrestricted competition for a single inventory, outlet fractions
// are unknown. A mixture preserves the goal vector for every such fraction
// iff each outlet supplies the same normalized vector. The installer and
// the final audit build these vectors from different directed graphs.
struct Entitlement {
    std::map<Claim,double> rates;
    double total=0;
    void add(const Claim& goal,double q){
        rates[goal.work()]+=q;
        total+=q;
    }
    bool equivalent(const Entitlement& other)const{
        if(rates.size()!=other.rates.size())return false;
        for(auto& [goal,q]:rates){
            auto it=other.rates.find(goal);
            if(it==other.rates.end())return false;
            double a=q/total,b=it->second/other.total;
            if(!fcc::rates::atMost(a,b)||!fcc::rates::atMost(b,a))return false;
        }
        return true;
    }
};
// A topological order gives a traversal, never a connection. Both the
// installer and the independent signal check supply their own arcs.
struct Passage {
    using IDs=std::set<int>;
    struct Edge {int to;double rate;};
    std::map<int,std::vector<Edge>> next;
    std::map<int,IDs> origins;
    std::map<IDs,int> cuts;
    std::map<int,std::set<Claim>> draws;
    std::set<int> forks;

    void connect(int from,int to,double rate){next[from].push_back({to,rate});}
    // Reverse the flow of service obligations, not the reachability sets.
    // Every arriving edge owes exactly its own rate times the downstream
    // mix. A deposit after a fork must not enlarge the upstream shares.
    using Shares=std::map<int,Entitlement>;
    Shares obligations;
    void attribute(const std::vector<int>& order,Shares& loads)const{
        for(auto i=order.rbegin();i!=order.rend();++i){
            auto row=next.find(*i);
            if(row==next.end())continue;
            for(auto& edge:row->second){
                auto downstream=loads.find(edge.to);
                if(edge.rate<=0||downstream==loads.end()||downstream->second.total<=0)continue;
                auto& v=downstream->second;
                for(auto& [goal,rate]:v.rates)loads[*i].add(goal,edge.rate*(rate/v.total));
            }
        }
    }
    void inject(int at,int source){origins[at].insert(source);}
    void propagate(const std::vector<int>& order){
        for(int id:order){
            auto& src=origins[id];
            for(auto& edge:next[id])origins[edge.to].insert(src.begin(),src.end());
        }
    }
    Claim claim(Claim q,int at,double rate,bool strict){
        if(strict)q.cut=cuts.try_emplace(origins.at(at),int(cuts.size())).first->second;
        draws[at].insert(q);
        obligations[at].add(q,rate);
        return q;
    }
    // A pickup in front of another goal is contested. At a fork the two
    // disjoint sets of goals receive the two physical shares of *that*
    // fork. Injections further down a leg do not contribute at this cut.
    // Unequal loads can use either half of a passive splitter only if an
    // arbitrary mixture of the two loads preserves every goal's share.
    bool separated(const std::vector<int>& order){
        auto users=draws;
        for(auto i=order.rbegin();i!=order.rend();++i){
            int id=*i;
            auto& out=next[id];
            auto& local=users[id];
            bool pickup=!local.empty();
            for(auto& e:out)local.insert(users[e.to].begin(),users[e.to].end());
            if(pickup&&local.size()>1)return false;
            if(out.size()!=2)continue;
            auto& a=users[out[0].to];auto& b=users[out[1].to];
            if(a==b&&a.empty())continue;
            if(!obligations.contains(out[0].to)||!obligations.contains(out[1].to))return false;
            if(a==b&&obligations.at(out[0].to).equivalent(obligations.at(out[1].to)))continue;
            if(a.empty()||b.empty()||(a!=b&&a.size()+b.size()!=local.size())||
               !rates::atMost(out[0].rate,out[1].rate)||!rates::atMost(out[1].rate,out[0].rate))return false;
            forks.insert(id);
        }
        return true;
    }
    // The serial meter is valid on a shared suffix. Every producer must
    // cross its stock sensor, with no other cut or pickup bypassing it.
    // Return the first eligible position in that suffix.
    int commonSuffix(const std::vector<int>& order)const{
        std::map<int,int> inputs;
        for(auto& [_,arcs]:next)for(auto& e:arcs)++inputs[e.to];
        int begin=0;
        for(int i=0;i<int(order.size());++i){
            int id=order[i];
            if(inputs[id]!=1)begin=i;
            if(next.at(id).size()!=1&&i+1<int(order.size()))begin=i+1;
        }
        return begin;
    }
};
} // namespace fcc::sharing
