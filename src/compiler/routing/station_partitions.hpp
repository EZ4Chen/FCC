#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <vector>

namespace physical {
using SupplyGroups=std::vector<std::vector<int>>;

// Fixed ordered stops, empty head, one homogeneous lane. Every j in
// (i, last[i]] is a possible end of a run starting at i. Its outgoing
// rate is the remaining stock in flight, possibly zero. No chosen count.
struct OutletCuts {
    std::vector<size_t> last;
    OutletCuts(const std::vector<double>& changes,double capacity):last(changes.size(),changes.size()){
        std::deque<std::pair<size_t,long double>> active{{0,0}};
        long double sum=0;
        for(size_t i=0;i<changes.size();++i){
            sum+=changes[i];
            // Every surviving start has passed each later start. Thus
            // their prefixes are ordered, and each is removed only once.
            while(!active.empty()&&sum-active.front().second>capacity){
                last[active.front().first]=i;
                active.pop_front();
            }
            while(!active.empty()&&sum<active.back().second){
                last[active.back().first]=i;
                active.pop_back();
            }
            active.emplace_back(i+1,sum);
        }
    }
    // One linear-time proposal through the interval DAG. Jump over seams
    // which cut an inventory. The other ends remain in the domain above.
    template<class Allowed>
    std::vector<size_t> witness(Allowed allowed)const{
        size_t n=last.size(),covered=0;
        std::vector<size_t> parent(n+1,n);
        for(size_t i=0;i<n&&covered<n;++i){
            if(i&&parent[i]==n)continue;
            while(covered<last[i]){
                ++covered;
                if(covered==n||allowed(covered))parent[covered]=i;
            }
        }
        std::vector<size_t> ends;
        if(parent[n]!=n)for(size_t j=n;j;j=parent[j])ends.push_back(j);
        std::ranges::reverse(ends);
        return ends;
    }
};

// A restricted growth string labels groups by the first station they
// contain. A prefix may use an old label or introduce exactly one new
// label. This gives one path per unordered partition, without enumerating
// permutations of the groups or fixing their number up front.
struct StationPartitions {
    struct Station {int id;double flow;std::vector<int> inventories;};
    struct Step {
        size_t groups=0,next=0;
        std::array<size_t,2> missing{};
    };
    struct Pin {
        int id;
        double flow;
        size_t root,label=0;
        unsigned before=0;
        std::array<size_t,2> remaining{};
    };
    std::vector<Pin> pins;
    std::vector<Step> path;
    std::vector<unsigned> signs;
    std::set<SupplyGroups> skip;
    double tolerance,outlet;
    size_t depth=0;
    bool done=false,includeCommon=false,variable=false;

    StationPartitions(std::vector<Station> rows,double margin,double capacity=0):
            path(rows.size()),signs(rows.size()),tolerance(margin),outlet(capacity){
        std::ranges::sort(rows,{},&Station::id);
        // A station may have several arms and share an inventory with
        // each neighbour. Contract the transitive closure, including ties
        // discovered after the first occurrence of either inventory.
        std::map<int,size_t> first;
        auto root=[&](size_t i){
            while(pins[i].root!=i){
                pins[i].root=pins[pins[i].root].root;
                i=pins[i].root;
            }
            return i;
        };
        for(auto& row:rows){
            size_t i=pins.size();
            pins.push_back({row.id,row.flow,i});
            for(int owner:row.inventories){
                auto a=root(i),b=root(first.try_emplace(owner,i).first->second);
                pins[std::max(a,b)].root=std::min(a,b);
            }
        }
        std::array<size_t,2> remaining{};
        for(size_t i=pins.size();i-->0;){
            auto& p=pins[i];
            p.root=root(i);
            p.remaining=remaining;
            ++remaining[p.flow>0];
        }
        done=!remaining[1]||(!outlet&&!remaining[0]);
    }
    std::optional<SupplyGroups> next(size_t& work){
        while(!done&&work){
            auto& p=pins[depth];auto& step=path[depth];
            bool tied=p.root!=depth;
            if(step.next==(tied?1:step.groups+1)){
                if(!depth){done=true;break;}
                auto& old=pins[--depth];signs[old.label]=old.before;
                continue;
            }
            --work;
            size_t j=step.next++;
            if(tied)j=pins[p.root].label;
            Step child{step.groups,0,step.missing};
            if(j==step.groups){
                ++child.groups;
                for(auto& missing:child.missing)++missing;
            }
            unsigned side=p.flow>0?1u:0u;
            if(!(signs[j]&(1u<<side)))--child.missing[side];
            // Every group needs a producer. An external delivery can
            // consume the entire remainder, even in a producer-only group.
            if((!outlet&&child.missing[0]>p.remaining[0])||child.missing[1]>p.remaining[1])continue;
            p.label=j;
            if(depth+1<pins.size()){
                p.before=signs[j];signs[j]|=1u<<side;
                path[++depth]=child;
                continue;
            }
            if(child.groups<2&&!includeCommon)continue;
            // Same summation order and tolerance as closedGroups. A
            // floating-point residual on an unfinished group is no proof.
            if(!variable){
                std::vector<double> net(child.groups);
                for(auto& pin:pins)net[pin.label]+=pin.flow;
                if(std::ranges::any_of(net,[&](double x){return x< -tolerance||x>outlet+tolerance;}))continue;
            }
            SupplyGroups groups(child.groups);
            for(auto& pin:pins)groups[pin.label].push_back(pin.id);
            if(!skip.contains(groups))return groups;
        }
        return {};
    }
};
}
