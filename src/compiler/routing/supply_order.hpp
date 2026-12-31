#pragma once
#include "routing/lanes.hpp"
#include "routing/station_partitions.hpp"
#include <climits>
#include <map>
#include <set>
#include <string>
#include <tuple>

namespace physical {
// Enumerate whole physical cuts. Equal quantities can share the scalar
// feasibility proof, never the location of a port. A paused walk retains
// the next branch, including when the first witness has not been found.
struct CutCursor {
    struct Entry {int id;double flow;};
    struct Choice {size_t index;double before;};
    std::vector<Entry> order;
    std::vector<double> suffix;
    std::vector<Choice> path;
    double target=0,tolerance=0;
    size_t pos=0;
    bool done=false,witness=false;
    CutCursor()=default;
    template<class Amount>
    CutCursor(const std::vector<int>& ids,double need,double margin,Amount amount):
        suffix(ids.size()+1),target(need),tolerance(margin){
        for(int id:ids)order.push_back({id,amount(id)});
        std::ranges::stable_sort(order,std::greater<>(),&Entry::flow);
        for(size_t i=ids.size();i>0;--i)suffix[i-1]=suffix[i]+order[i-1].flow;
    }
    std::optional<std::vector<int>> next(size_t& work){
        while(!done){
            if(target<=tolerance){
                witness=true;
                std::vector<int> result;
                for(auto pick:path)result.push_back(order[pick.index].id);
                retreat();
                return result;
            }
            while(pos<order.size()&&order[pos].flow>target+tolerance)++pos;
            if(pos<order.size()&&suffix[pos]+tolerance>=target){
                if(!work)return {};
                --work;
                path.push_back({pos,target});
                target-=order[pos++].flow;
            }else retreat();
        }
        return {};
    }
    void retreat(){
        if(path.empty()){done=true;return;}
        auto [i,before]=path.back();path.pop_back();
        target=before;pos=i+1;
        // Prior to the first hit, the just-finished subtree proved that
        // no subset at this residual works with one copy of this amount.
        if(!witness)while(pos<order.size()&&order[pos].flow==order[i].flow)++pos;
    }
};

template<class Amount>
inline std::optional<std::vector<int>> balancedStations(const std::vector<int>& ids,double target,
        double tolerance,Amount amount,size_t limit=0,std::vector<std::vector<int>>* others=nullptr,
        CutCursor* continuation=nullptr){
    CutCursor cursor(ids,target,tolerance,amount);
    size_t work=(1u<<exactStops)-1;
    auto first=cursor.next(work);
    if(first&&others)while(others->size()<limit){
        auto cut=cursor.next(work);
        if(!cut)break;
        others->push_back(std::move(*cut));
    }
    if(!first&&cursor.done)first.emplace();
    if(continuation)*continuation=std::move(cursor);
    return first;
}

// The grouping covers all local stations exactly once. A group with a
// positive remainder also owns an outlet. Rates are never read from here.
using InternalStations=std::map<std::string,SupplyGroups>;
struct SupplyOrder {
    int cost=INT_MAX;
    std::vector<int> tracks;
    std::set<int> reversed;
    SupplyGroups groups;
};
using ExternalStations=std::map<std::string,std::vector<int>>;

// In both DPs eligibility depends on the visited set/counts and the next
// station. The previous endpoint affects cost only. Thus every reachable
// predecessor of the reduced state is a valid extension, even when it
// lost the local distance comparison. Seed each final endpoint first,
// then reopen predecessor decisions, keeping the suffix fixed.
template<class Cell,class Drop,class Emit>
inline void stationPaths(int full,int width,const std::vector<int>& ends,size_t limit,
                  Cell at,Drop drop,Emit emit){
    std::vector<std::vector<int>> pending;
    for(int end:ends)if(pending.size()<limit)pending.push_back({end});
    for(size_t k=0;k<pending.size();++k){
        auto suffix=std::move(pending[k]);
        int code=full;
        for(size_t j=0;j+1<suffix.size();++j)code=drop(code,suffix[j]);
        for(;;){
            int last=suffix.back(),best=at(code,last).prev;
            code=drop(code,last);
            if(!code)break;
            for(int i=0;i<width&&pending.size()<limit;++i)if(i!=best&&at(code,i).cost!=INT_MAX){
                pending.push_back(suffix);
                pending.back().push_back(i);
            }
            suffix.push_back(best);
        }
        std::ranges::reverse(suffix);
        emit(suffix);
    }
}

// Sufficient statistics for a fixed, oriented station in the capacity DP.
// Equal statistics do not imply equal physical ports or equal routing cost.
struct SupplyStop {
    bool source=false,terminal=false;
    double amount=0,low=0,high=0;
    std::map<int,double> peaks;
    auto operator<=>(const SupplyStop&)const=default;
    void tap(double flow){
        amount+=flow;
        low=std::min(low,amount);high=std::max(high,amount);
    }
    bool fits(double level,double cap,double tolerance,bool last,bool reverse=false)const{
        // Reversing the taps replaces each prefix p by amount-p.
        return (!terminal||last)&&level+(reverse?amount-high:low)>=-tolerance&&
               level+(reverse?amount-low:high)<=cap+tolerance;
    }
};

// Once the last deposit has passed, the downstream demand only decreases.
// Bound it at that cut, counting each shared consumer's planned rate once.
template<class Stop,class Left>
inline bool tailFits(int n,Stop stop,Left left,const std::map<int,double>& planned,
              double residual,double cap,double tolerance){
    std::map<int,double> peaks;
    for(int i=0;i<n;++i)if(int count=left(i))
        for(auto [row,q]:stop(i).peaks)peaks[row]+=count*q;
    for(auto [row,q]:peaks)residual+=std::min(q,planned.at(row));
    return residual<=cap+tolerance;
}

// A bounded list of good witnesses is only the front of the domain. This
// cursor visits physical IDs and orientations, not capacity classes. It
// owns its data so it can resume after the trial's FactoryState is gone.
struct OrderCursor {
    struct Stop {
        int id;
        SupplyStop flow;
        bool reversible;
    };
    std::vector<Stop> stops;
    std::map<int,double> planned;
    double inlet=0,residual=0,cap=0,tolerance=0;
    bool depositPrefix=false,variable=false;
    struct Frame {size_t next;double level;int sources;};
    std::vector<Frame> stack;
    std::vector<unsigned char> used;
    std::vector<size_t> path;
    bool done=false;

    std::optional<SupplyOrder> next(size_t& work){
        if(done)return {};
        const size_t n=stops.size();
        if(stack.empty()){
            used.resize(n);
            int sources=0;
            for(auto& s:stops)sources+=s.flow.source;
            stack.push_back({0,inlet,sources});
        }
        while(!stack.empty()){
            auto& frame=stack.back();
            if(frame.next==2*n){
                stack.pop_back();
                if(path.empty())break;
                used[path.back()%n]=0;
                path.pop_back();
                continue;
            }
            if(!work)return {};
            --work;
            auto digit=frame.next++,i=digit%n;
            auto& s=stops[i];
            if(used[i]||(digit>=n&&!s.reversible))continue;
            if(depositPrefix&&frame.sources&&!s.flow.source)continue;
            // A seed flow cannot rule out an order after the direct shares
            // change. An empty, closed path of strictly signed stations
            // still has to start with a deposit and end with a withdrawal.
            if(variable){
                if((path.empty()&&!s.flow.source)||(path.size()+1==n&&s.flow.source))continue;
            }else if(!s.flow.fits(frame.level,cap,tolerance,path.size()+1==n,digit>=n))continue;
            if(!variable&&s.flow.source&&frame.sources==1&&!planned.empty()&&
               !tailFits(int(n),[&](int k)->const SupplyStop&{return stops[k].flow;},
                   [&](int k){return !used[k]&&size_t(k)!=i;},planned,residual,cap,tolerance))continue;
            if(path.size()+1==n){
                SupplyOrder result{0};
                auto append=[&](size_t d){
                    int id=stops[d%n].id;
                    result.tracks.push_back(id);
                    if(d>=n)result.reversed.insert(id);
                };
                for(auto d:path)append(d);
                append(digit);
                return result;
            }
            path.push_back(digit);
            used[i]=1;
            stack.push_back({0,frame.level+s.flow.amount,frame.sources-int(s.flow.source)});
        }
        done=true;
        return {};
    }
};
// The signature deliberately omits coordinates and distance. It is used
// only for feasibility at fixed oriented stops. Reconstruct IDs from the
// current allocation; a capacity proof never implies a geometric result.
struct StationFacts {
    std::vector<SupplyStop> stops;
    std::map<int,double> planned;
    double inlet,tolerance;
    auto operator<=>(const StationFacts&)const=default;
};
struct CapacitySearch {
    std::map<StationFacts,double> impossible;
    std::map<std::pair<StationFacts,double>,OrderCursor> incomplete;
    size_t learned=0;
    bool excludes(const StationFacts& facts,double cap)const{
        auto proof=impossible.find(facts);
        return proof!=impossible.end()&&cap<=proof->second;
    }
    void remember(const StationFacts& facts,double cap){
        if(excludes(facts,cap))return;
        impossible.insert_or_assign(facts,cap);
        ++learned;
        // A proof at a wider capacity also closes paused walks at tighter
        // capacities, but only for exactly the same station statistics.
        auto end=incomplete.upper_bound({facts,cap});
        auto first=incomplete.lower_bound({facts,0.});
        incomplete.erase(first,end);
    }
    // If the class DP did not fit and its proposals found no order, resume
    // a physical walk. nullopt is still unknown. An empty witness means
    // that every reachable prefix was exhausted.
    std::optional<SupplyOrder> resume(const StationFacts& facts,double cap,
                                      const std::vector<int>& ids,size_t& work){
        auto [it,fresh]=incomplete.try_emplace(std::pair{facts,cap});
        auto& cursor=it->second;
        if(fresh){
            cursor.cap=cap;cursor.inlet=cursor.residual=facts.inlet;
            cursor.planned=facts.planned;cursor.tolerance=facts.tolerance;
            for(int i=0;i<int(facts.stops.size());++i){
                cursor.stops.push_back({i,facts.stops[i],false});
                cursor.residual+=facts.stops[i].amount;
            }
        }
        auto order=cursor.next(work);
        if(!order&&!cursor.done)return {};
        incomplete.erase(it);
        if(!order)return SupplyOrder{};
        for(int& id:order->tracks)id=ids.at(id);
        return order;
    }
};
struct SupplyChoices {
    size_t limit;
    std::map<std::string,std::vector<std::vector<int>>> external;
    std::vector<SupplyOrder> orders;
    std::vector<OrderCursor> cursors;
    std::map<std::string,CutCursor> cuts;
    CapacitySearch* capacity=nullptr;
    size_t* work=nullptr;
    std::map<std::string,std::vector<SupplyOrder>> internal;
    std::map<std::string,StationPartitions> partitions;
    std::set<std::string> pendingOrders;
    bool spatial=false;
    int exchanges=0,walks=0;
};

// A digit counts the visited members of one capacity class. Keep individual
// digits when the full distance DP fits. On larger networks only the capacity
// proof is exhaustive: order within a class follows the proposed traversal.
// nullopt means the state space exceeds the existing subset-DP allowance.
template<class Distance>
inline std::optional<SupplyOrder> capacityOrder(const std::vector<int>& ids,const std::vector<SupplyStop>& stops,
    const std::map<int,double>& planned,double cap,double inlet,double tolerance,Distance distance,
    SupplyChoices* choices=nullptr){
    struct Group {int first,stride=0;std::vector<int> ids;};
    std::vector<Group> groups;
    std::map<SupplyStop,int> index;
    double residual=inlet;
    for(int i=0;i<int(ids.size());++i){
        int g=int(groups.size());
        if(ids.size()>exactStops)g=index.try_emplace(stops[i],g).first->second;
        if(g==int(groups.size()))groups.push_back({i});
        groups[g].ids.push_back(ids[i]);
        residual+=stops[i].amount;
    }
    int n=int(groups.size()),states=1;
    for(auto& group:groups){
        group.stride=states;
        int radix=int(group.ids.size())+1;
        if(states>(1<<exactStops)/radix)return std::nullopt;
        states*=radix;
    }
    auto count=[&](int code,int i){return code/groups[i].stride%(int(groups[i].ids.size())+1);};
    struct Cell {int cost=INT_MAX,prev=-1;};
    std::vector<Cell> dp(states*n);
    auto at=[&](int code,int i)->Cell&{return dp[code*n+i];};
    std::vector<int> used(n);
    for(int code=0;code<states-1;++code){
        double level=inlet;
        int sources=0;
        for(int i=0;i<n;++i){
            auto& stop=stops[groups[i].first];
            used[i]=count(code,i);
            level+=used[i]*stop.amount;
            if(stop.source)sources+=int(groups[i].ids.size())-used[i];
        }
        if(level< -tolerance||level>cap+tolerance)continue;
        if(!sources&&!tailFits(n,[&](int i)->const SupplyStop&{return stops[groups[i].first];},
            [&](int i){return int(groups[i].ids.size())-used[i];},planned,residual,cap,tolerance))continue;
        for(int i=0;i<n;++i){
            auto& g=groups[i];
            if(used[i]==int(g.ids.size()))continue;
            auto& stop=stops[g.first];
            int next=code+g.stride;
            if(!stop.fits(level,cap,tolerance,next==states-1))continue;
            double after=level+stop.amount;
            int penalty=stop.amount<0&&sources>int(stop.source)?int(120./(1.+after)):
                stop.amount>0&&code&&next!=states-1?int(120./(1.+cap-after)):0;
            auto& dest=at(next,i);
            if(!code)dest.cost=penalty;
            for(int j=0;j<n;++j)if(at(code,j).cost!=INT_MAX){
                int last=groups[j].ids[used[j]-1];
                int d=at(code,j).cost+distance(last,g.ids[used[i]])+penalty;
                if(d<dest.cost)dest={d,j};
            }
        }
    }
    SupplyOrder result;
    int last=-1,code=states-1;
    for(int i=0;i<n;++i)if(at(code,i).cost<result.cost){result.cost=at(code,i).cost;last=i;}
    while(last>=0){
        result.tracks.push_back(groups[last].ids[count(code,last)-1]);
        int prev=at(code,last).prev;
        code-=groups[last].stride;last=prev;
    }
    std::ranges::reverse(result.tracks);
    if(choices&&choices->limit&&!result.tracks.empty()){
        std::vector<int> ends;
        for(int i=0;i<n;++i)if(at(states-1,i).cost!=INT_MAX)ends.push_back(i);
        std::ranges::stable_sort(ends,{},[&](int i){return at(states-1,i).cost;});
        auto remaining=choices->limit;
        auto offer=[&](std::vector<int> tracks){
            int cost=0;
            for(size_t i=1;i<tracks.size();++i)cost+=distance(tracks[i-1],tracks[i]);
            choices->orders.push_back({cost,std::move(tracks)});
            --remaining;
        };
        // Capacity classes lose no feasibility by permuting their members.
        // Preserve physical alternatives even when the class path is unique.
        for(auto& g:groups)for(size_t i=1;i<g.ids.size()&&remaining;++i){
            auto path=result.tracks;
            std::iter_swap(std::ranges::find(path,g.ids.front()),std::ranges::find(path,g.ids[i]));
            offer(std::move(path));
        }
        if(remaining)stationPaths(states-1,n,ends,remaining+1,at,
            [&](int state,int i){return state-groups[i].stride;},[&](auto& order){
                std::fill(used.begin(),used.end(),0);
                std::vector<int> tracks;
                for(int i:order)tracks.push_back(groups[i].ids[used[i]++]);
                if(tracks!=result.tracks)offer(std::move(tracks));
            });
    }
    return result;
}
}
