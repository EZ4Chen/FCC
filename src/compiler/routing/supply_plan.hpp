#pragma once
#include "routing/whole_lots.hpp"
#include <fcc/model/sharing.hpp>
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
        bool operator==(const Leg&)const=default;
    };
    using Routes=std::vector<Leg>;
    using Regions=std::vector<std::vector<int>>;
    static Regions groups(const Routes& routes){
        Regions result;
        for(auto& leg:routes){
            auto& ids=result.emplace_back(leg.from);
            ids.insert(ids.end(),leg.to.begin(),leg.to.end());
        }
        return result;
    }
    std::vector<Deposit> sources;
    std::map<Goal,DemandGroup> demands;
    double total=0;
    void add(const Goal& goal,Withdrawal w){
        demands[goal].add(w);
        total+=w.rate;
    }
    static bool same(double a,double b){return WholeLots::same(a,b);}
    // A common trunk feeds complete delivery groups. If two goals share a
    // station the cut is not representable at this resolution. The serial
    // and metered alternatives still own their original withdrawals.
    Routes legs(bool includeOutlet=false)const{
        if(demands.size()<2)return {};
        std::set<int> used;
        Routes result;
        double sum=0;
        for(auto& [_,g]:demands){
            std::set<int> ids;
            for(auto& w:g.withdrawals){
                if(w.station<0&&!(includeOutlet&&w.station==-1&&w.machine<0&&w.arm<0))return {};
                ids.insert(w.station);
            }
            for(int i:ids)if(!used.insert(i).second)return {};
            result.push_back({{},{ids.begin(),ids.end()},g.rate});
            sum+=g.rate;
        }
        if(!same(sum,total))return {};
        return result;
    }
    // Keep inventory equivalence separate from any choice of supplier.
    // Labels can be recomputed after moving or turning the banks.
    struct Allocation {
        WholeLots lots;
        Regions stations;
        Routes routes;
        size_t width=0;
        Routes bind(const WholeLots::Labels& labels)const{
            auto choice=routes;
            for(size_t i=0;i<labels.size();++i){
                auto& ids=choice.at(labels[i]).from;
                ids.insert(ids.end(),stations[i].begin(),stations[i].end());
            }
            return choice;
        }
    };
    // A receiving region may be a delivery claim or an ordinary whole
    // withdrawal station. Both compete for the same producer inventories.
    Allocation allocation(const Routes& routes,size_t limit)const{
        if(routes.size()<2||!limit)return {};
        // A machine with two output arms still has one inventory. Contract
        // those stations before searching, including transitive ties.
        std::map<int,int> parent,first;
        auto root=[&](int id){
            while(parent.at(id)!=id){
                parent.at(id)=parent.at(parent.at(id));
                id=parent.at(id);
            }
            return id;
        };
        for(auto& w:sources){
            if(w.station<0)return {};
            parent.emplace(w.station,w.station);
            if(w.machine<0)continue;
            auto [it,added]=first.emplace(w.machine,w.station);
            if(!added){
                int a=root(it->second),b=root(w.station);
                parent.at(std::max(a,b))=std::min(a,b);
            }
        }
        Allocation out;
        auto& lots=out.lots;
        auto& stations=out.stations;
        std::map<int,size_t> index;
        for(auto [id,_]:parent){
            auto [it,added]=index.emplace(root(id),stations.size());
            if(added)stations.emplace_back();
            stations[it->second].push_back(id);
        }
        lots.amounts.resize(stations.size());
        for(auto& w:sources)lots.amounts[index.at(root(w.station))]+=w.rate;
        for(auto& leg:routes)lots.targets.push_back(leg.rate);
        size_t entries=sources.size()+routes.size();
        for(auto& leg:routes)entries+=leg.to.size();
        out.width=std::min(limit,std::max<size_t>(1,(1u<<exactStops)/entries));
        out.routes=routes;
        return out;
    }
    std::vector<Routes> supports(size_t limit)const{
        auto a=allocation(legs(),limit);
        size_t work=1u<<exactStops;
        std::vector<Routes> result;
        for(auto& labels:a.lots.choices(a.width,work))result.push_back(a.bind(labels));
        return result;
    }
    Routes independent()const{
        auto choices=supports(1);
        return choices.empty()?Routes{}:std::move(choices.front());
    }
    // Each takeoff owns a contiguous interval in a depth-first traversal.
    // Nested intervals describe sub-trees. Disjoint intervals are siblings.
    // A crossing, a repeated cut or two cuts with the same end would leave
    // at least one splitter without a distinct onward destination.
    struct Interval {
        size_t begin,end;
        int parent;
    };
    static std::vector<Interval> intervals(const std::vector<int>& order,const Regions& spans,bool onward=false){
        std::map<int,size_t> position;
        for(int id:order)if(!position.emplace(id,position.size()).second)return {};
        std::vector<Interval> tree;
        std::vector<int> open;
        for(auto& ids:spans){
            if(ids.empty()||!position.contains(ids.front()))return {};
            size_t lo=position.at(ids.front()),hi=lo+ids.size();
            if(hi>order.size()||(!onward&&hi==order.size())||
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
        // An explicit residual order is the final demand on the trunk.
        // It cannot be moved onto a branch or passed to a station binder.
        auto routes=legs(true);
        bool outlet=std::ranges::any_of(routes,[](auto& leg){
            return std::ranges::find(leg.to,-1)!=leg.to.end();
        });
        auto tree=intervals(order,spans,outlet);
        if(routes.size()!=demands.size()||tree.size()!=spans.size())return false;
        std::map<int,size_t> position;
        for(int id:order)position.emplace(id,position.size());
        size_t first=tree[0].begin;
        for(auto& w:sources)if(w.station>=0&&(!position.contains(w.station)||position.at(w.station)>=first))return false;
        std::vector<double> target(tree.size()+1);
        target[0]=total;
        std::map<int,size_t> owner;
        for(size_t j=first;j<order.size();++j)owner[order[j]]=0;
        if(outlet){position[-1]=order.size();owner[-1]=0;}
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
    // Both the takeoff and the onward stream can split again. Their
    // common parent is a flow decision, even when the two intervals are
    // disjoint in the traversal. Stopping a split stops all descendants.
    struct Tree {
        Regions spans;
        std::vector<int> parent;
        bool operator==(const Tree&)const=default;
        using Mask=std::vector<bool>;
        // Preorder makes every parent precede its children. Clear the
        // last live non-root bit, then restore the maximal legal suffix.
        // Each nonempty ancestor-closed subtree appears exactly once.
        bool next(Mask& active)const{
            for(size_t i=active.size();i>1;){
                if(!active[--i])continue;
                active[i]=false;
                for(size_t j=i+1;j<active.size();++j)active[j]=active[parent[j]];
                return true;
            }
            return false;
        }
    };
    // Sweep equal-flow cuts at complete delivery boundaries.
    static Tree tree(const Routes& groups,size_t levels=SIZE_MAX){
        Tree result;
        std::vector<double> prefix{0};
        for(auto& leg:groups)prefix.push_back(prefix.back()+leg.rate);
        auto divide=[&](auto& self,size_t first,size_t end,size_t depth,int parent)->void{
            if(end-first<2||depth>=levels)return;
            size_t middle=first+1;
            const double flow=prefix[end]-prefix[first];
            while(middle<end&&!fcc::rates::atMost(flow,2*(prefix[middle]-prefix[first])))++middle;
            if(middle>=end||!same(flow,2*(prefix[middle]-prefix[first])))return;
            int node=int(result.spans.size());
            result.parent.push_back(parent);
            auto& left=result.spans.emplace_back();
            for(size_t i=first;i<middle;++i)left.insert(left.end(),groups[i].to.begin(),groups[i].to.end());
            self(self,first,middle,depth+1,node);
            self(self,middle,end,depth+1,node);
        };
        divide(divide,0,groups.size(),0,-1);
        return result;
    }
    static Regions regions(const Routes& groups,size_t levels=SIZE_MAX){
        return tree(groups,levels).spans;
    }
    std::vector<Routes> binaryOrders(const std::vector<int>& order)const{
        auto result=legs();
        if(result.empty())return {};
        std::map<int,size_t> rank;
        for(int id:order)rank.emplace(id,rank.size());
        for(auto& leg:result)std::ranges::sort(leg.to,{},[&](int i){return rank.at(i);});
        // The station scheduler already chose an order using the installed
        // ports. Keep that order whenever it admits a whole-delivery cut.
        auto spatial=result;
        std::ranges::sort(spatial,{},[&](auto& leg){return rank.at(leg.to.front());});
        std::ranges::stable_sort(result,{},[&](auto& leg){
            return std::pair{-leg.rate,rank.at(leg.to.front())};
        });
        // A prefix is only one encoding of a cut. Partition complete
        // withdrawals before committing a traversal or a splitter site.
        // Already balanced prefixes have first priority at every level.
        size_t work=1u<<exactStops;
        auto divide=[&](auto& self,size_t begin,size_t end)->bool{
            if(end-begin<2)return false;
            WholeLots lots;
            double totalRate=0;
            for(size_t i=begin;i<end;++i){
                lots.amounts.push_back(result[i].rate);
                totalRate+=result[i].rate;
            }
            lots.targets={totalRate/2,totalRate/2};
            auto cuts=lots.choices(1,work);
            if(cuts.empty())return false;
            auto& labels=cuts.front();
            // Keep the highest-ranked stop on the takeoff. The two
            // children have equal targets, and each retains its ordering.
            size_t middle=begin+std::ranges::count(labels,labels.front());
            if(!std::is_partitioned(labels.begin(),labels.end(),[&](int label){return label==labels.front();})){
                Routes ordered;
                ordered.reserve(end-begin);
                for(int side:{labels.front(),1-labels.front()})
                    for(size_t i=begin;i<end;++i)if(labels[i-begin]==side)
                        ordered.push_back(std::move(result[i]));
                std::move(ordered.begin(),ordered.end(),result.begin()+begin);
            }
            self(self,begin,middle);
            self(self,middle,end);
            return true;
        };
        std::vector<Routes> options;
        if(divide(divide,0,result.size())&&!regions(result,1).empty())options.push_back(std::move(result));
        if((options.empty()||spatial!=options.front())&&!regions(spatial,1).empty())
            options.push_back(std::move(spatial));
        return options;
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
