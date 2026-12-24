#pragma once
#include <fcc/model/sharing.hpp>
#include <fcc/model/rates.hpp>
#include <queue>
#include <vector>

namespace physical {
// Machine ids survive a remap. Banks, stations and arm ids identify this
// particular installation only. A delivery can span any number of them.
struct Withdrawal {
    int machine,bank,station,arm;
    double rate,peak;
};
struct DemandGroup {
    double rate=0,peak=0;
    std::vector<Withdrawal> withdrawals;
    void add(Withdrawal w){
        rate+=w.rate;
        peak+=w.peak;
        withdrawals.push_back(w);
    }
};
// A rate ceiling and a share of a varying supply are different
// obligations. A machine can discharge only the former by its speed.
struct DeliveryLimit {
    double rate,capacity;
    bool needsClock()const{return !fcc::rates::atMost(capacity,rate);}
};
struct Distribution {
    enum Rule { Separate, Balanced, Rated, Proportional } rule=Separate;
    std::vector<fcc::sharing::Claim> meter;
};
struct SupplyPlan {
    using Goal=fcc::sharing::Claim;
    struct Deposit {int machine,station,arm;double rate;};
    // An edge is one whole-station takeoff, not one machine row.
    // These ids can denote machines before binding and stations afterwards.
    struct Leg {
        std::vector<int> from,to;
        double rate=0;
    };
    using Routes=std::vector<Leg>;
    using Assignment=std::map<int,int>;
    Assignment assignedMachines()const{
        auto routes=independent();
        Assignment assigned;
        for(size_t k=0;k<routes.size();++k)for(auto* ends:{&routes[k].from,&routes[k].to})
            for(int id:*ends)if(!assigned.emplace(id,int(k)).second)return {};
        return assigned;
    }
    std::vector<Deposit> sources;
    std::map<Goal,DemandGroup> demands;
    double total=0;
    void add(const Goal& goal,Withdrawal w){
        demands[goal].add(w);
        total+=w.rate;
    }
    static bool same(double a,double b){
        return fcc::rates::atMost(a,b)&&fcc::rates::atMost(b,a);
    }
    // A common trunk feeds complete delivery groups. If two goals share a
    // station the cut is not representable at this resolution. The serial
    // and metered alternatives still own their original withdrawals.
    Routes legs()const{
        if(demands.size()<2)return {};
        std::set<int> used;
        Routes result;
        double sum=0;
        for(auto& [_,g]:demands){
            std::set<int> ids;
            for(auto& w:g.withdrawals){
                if(w.station<0)return {};
                ids.insert(w.station);
            }
            for(int i:ids)if(!used.insert(i).second)return {};
            result.push_back({{},{ids.begin(),ids.end()},g.rate});
            sum+=g.rate;
        }
        if(!same(sum,total))return {};
        return result;
    }
    // Prefer contiguous cuts within existing rows. If one would split a
    // station, allocate whole lots to the largest residual demand instead.
    // This is exact for identical full lots plus a single partial lot:
    // while a full lot remains at least one residual must accommodate it.
    // For heterogeneous sources a miss is not a proof of infeasibility.
    Routes independent()const{
        auto routes=legs();
        if(routes.empty())return {};
        std::map<int,double> supplied;
        for(auto& w:sources){
            if(w.station<0)return {};
            supplied[w.station]+=w.rate;
        }
        auto it=supplied.begin();
        for(auto& leg:routes){
            double sum=0;
            while(it!=supplied.end()&&!fcc::rates::atMost(leg.rate,sum)){
                sum+=it->second;
                leg.from.push_back(it++->first);
            }
            if(!same(sum,leg.rate)){
                std::priority_queue<std::pair<double,size_t>> demand;
                for(size_t j=0;j<routes.size();++j){
                    routes[j].from.clear();
                    demand.emplace(routes[j].rate,j);
                }
                std::vector<std::pair<int,double>> lots(supplied.begin(),supplied.end());
                std::stable_sort(lots.begin(),lots.end(),[](auto a,auto b){return a.second>b.second;});
                for(auto [id,q]:lots){
                    if(demand.empty())return {};
                    auto [left,j]=demand.top();
                    demand.pop();
                    if(!fcc::rates::atMost(q,left))return {};
                    routes[j].from.push_back(id);
                    if(!same(q,left))demand.emplace(left-q,j);
                }
                if(!demand.empty())return {};
                return routes;
            }
        }
        if(it!=supplied.end())return {};
        return routes;
    }
    // Each takeoff owns a contiguous interval in a depth-first traversal.
    // Nested intervals describe sub-trees. Disjoint intervals are siblings.
    // A crossing, a repeated cut or two cuts with the same end would leave
    // at least one splitter without a distinct onward destination.
    using Regions=std::vector<std::vector<int>>;
    struct Interval {
        size_t begin,end;
        int parent;
    };
    static std::vector<Interval> intervals(const std::vector<int>& order,const Regions& spans,bool through=false){
        std::map<int,size_t> position;
        for(int id:order)if(!position.emplace(id,position.size()).second)return {};
        std::vector<Interval> tree;
        std::vector<int> open;
        for(auto& ids:spans){
            if(ids.empty()||!position.contains(ids.front()))return {};
            size_t lo=position.at(ids.front()),hi=lo+ids.size();
            if(hi>order.size()||(!through&&hi==order.size())||
               (!tree.empty()&&tree.back().begin>lo)||!std::equal(ids.begin(),ids.end(),order.begin()+lo))return {};
            while(!open.empty()&&tree[open.back()].end<=lo)open.pop_back();
            if(!open.empty()&&tree[open.back()].end<=hi)return {};
            int parent=open.empty()?-1:open.back();
            open.push_back(int(tree.size()));
            tree.push_back({lo,hi,parent});
        }
        return tree;
    }
    // Verify each fork's aggregate load independently from whether its
    // children still need pickup controls. No earlier withdrawal may be
    // counted as material arriving at a later fork on the same leg.
    bool equalCuts(const std::vector<int>& order,const Regions& spans)const{
        if(spans.empty()||demands.size()<spans.size()+1)return false;
        auto routes=legs();
        auto tree=intervals(order,spans);
        if(routes.size()!=demands.size()||tree.size()!=spans.size())return false;
        std::map<int,size_t> position;
        for(int id:order)position.emplace(id,position.size());
        size_t first=tree[0].begin;
        for(auto& w:sources)if(w.station>=0&&(!position.contains(w.station)||position.at(w.station)>=first))return false;
        std::vector<double> target(tree.size()+1);
        target[0]=total;
        std::map<int,size_t> owner;
        for(size_t j=first;j<order.size();++j)owner[order[j]]=0;
        std::vector<size_t> start(target.size(),first);
        for(size_t i=0;i<tree.size();++i){
            auto& node=tree[i];
            start[node.parent+1]=node.end;
            start[i+1]=node.begin;
            target[i+1]=(target[node.parent+1]*=.5);
            for(size_t j=node.begin;j<node.end;++j)owner[order[j]]=i+1;
        }
        std::vector<double> loads(target.size());
        for(auto& leg:routes){
            if(leg.to.empty()||!owner.contains(leg.to.front()))return false;
            auto id=owner.at(leg.to.front());
            loads[id]+=leg.rate;
            for(int stop:leg.to)if(!owner.contains(stop)||owner.at(stop)!=id||position.at(stop)<start[id])return false;
        }
        for(size_t i=0;i<target.size();++i)if(!same(loads[i],target[i]))return false;
        return true;
    }
    bool balanced(const std::vector<int>& order,const Regions& spans)const{
        return demands.size()==spans.size()+1&&equalCuts(order,spans);
    }
    // Sweep equal-flow cuts at complete delivery boundaries. Preserve
    // nearby stations on a serial leg when a finer cut is not warranted.
    static Regions regions(const Routes& groups,size_t levels=SIZE_MAX){
        Regions spans;
        std::vector<double> prefix{0};
        for(auto& leg:groups)prefix.push_back(prefix.back()+leg.rate);
        auto divide=[&](auto& self,size_t first,size_t end,size_t depth)->void{
            if(end-first<2||depth>=levels)return;
            size_t middle=first+1;
            const double flow=prefix[end]-prefix[first];
            while(middle<end&&!fcc::rates::atMost(flow,2*(prefix[middle]-prefix[first])))++middle;
            if(middle>=end||!same(flow,2*(prefix[middle]-prefix[first])))return;
            auto& left=spans.emplace_back();
            for(size_t i=first;i<middle;++i)left.insert(left.end(),groups[i].to.begin(),groups[i].to.end());
            self(self,first,middle,depth+1);
            self(self,middle,end,depth+1);
        };
        divide(divide,0,groups.size(),0);
        return spans;
    }
    Routes binary(const std::vector<int>& order)const{
        auto result=legs();
        if(result.empty())return {};
        std::map<int,size_t> rank;
        for(int id:order)rank.emplace(id,rank.size());
        for(auto& leg:result)std::ranges::sort(leg.to,{},[&](int i){return rank.at(i);});
        std::ranges::stable_sort(result,{},[&](auto& leg){
            return std::pair{-leg.rate,rank.at(leg.to.front())};
        });
        if(regions(result).empty())return {};
        return result;
    }
    Distribution control(const std::vector<int>& order,const std::vector<std::vector<int>>& leaves,
                         const std::string& mode)const{
        if(demands.size()<2)return {};
        if(balanced(order,leaves))return {Distribution::Balanced,{}};
        const bool proportional=mode=="strong"||mode=="auto";
        Distribution result{proportional?Distribution::Proportional:Distribution::Rated,{}};
        std::map<int,size_t> rank;
        for(int id:order)rank.emplace(id,rank.size());
        rank[-1]=order.size(); // a free outlet is a residual sink
        std::map<Goal,size_t> last;
        for(auto& [goal,g]:demands)for(auto& w:g.withdrawals)
            last[goal]=std::max(last[goal],rank.at(w.station));
        for(auto& [goal,g]:demands){
            size_t other=0;
            for(auto& [key,at]:last)if(key!=goal)other=std::max(other,at);
            double draw=0;
            for(auto& w:g.withdrawals)if(w.arm>=0&&(mode=="strong"||rank.at(w.station)<=other))
                draw+=w.peak;
            // A serial tail in automatic mode receives the residual. A
            // full-load upstream row can still starve it at partial supply.
            if(proportional?draw>0:!fcc::rates::atMost(draw,g.rate))result.meter.push_back(goal);
        }
        return result;
    }
};
}
