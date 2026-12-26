#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace physical {
// A vertex is a movable bank, local to ONE mapping. A net with n terminals
// is one constraint, not n*(n-1)/2 pairwise decisions. The pins refer back
// to the actual tracks. Never use the cut or its price as a cache key.
struct Dependencies {
    enum class Kind { Material, Inlet, Collection, Circuit, Route, Beacon, Power, Conflict, Control, Wire,
                      Inventory, Arm, Lane };
    // The tap ordinal identifies a particular withdrawal even when the
    // track, owner and amount coincide. Circuit pins are in traversal order.
    // Control pins keep their direction and one-based entity/connector.
    // An off-bank reader has no movable owner. Never invent a bank for it.
    enum class Role { Material, Source, Reader, Actuator, Relay };
    struct Pin {
        int bank,track=-1;
        double flow=0;
        int tap=-1;
        Role role=Role::Material;
        int entity=0,connector=0;
    };
    struct Factor {
        Kind kind;
        std::string key;
        std::vector<Pin> pins;
        std::vector<int> banks;
        bool external;
    };
    std::vector<Factor> factors;
    std::vector<std::vector<int>> incident;
    explicit Dependencies(size_t n=0):incident(n){}
    void add(Kind kind,std::string key,std::vector<Pin> pins,bool external=false){
        if(pins.empty())return;
        std::vector<int> owners;
        for(auto& p:pins){
            if(p.bank>=0)owners.push_back(p.bank);
            else external=true;
        }
        if(owners.empty())return;
        std::ranges::sort(owners);
        owners.erase(std::unique(owners.begin(),owners.end()),owners.end());
        if(owners.size()<2&&!external&&kind!=Kind::Control&&kind!=Kind::Inventory&&
           kind!=Kind::Arm&&kind!=Kind::Lane)return;
        for(int i:owners)incident.at(i).push_back(int(factors.size()));
        factors.push_back({kind,std::move(key),std::move(pins),std::move(owners),external});
    }
    // These indices are relative to ONE immutable installation. The set of
    // changed variables and the identities of crossing factors travel
    // together. An external factor stays open even with all its banks inside.
    struct Section {
        std::set<int> banks;
        std::vector<int> crossing;
    };
    std::vector<int> boundary(const std::set<int>& region)const{
        std::map<int,size_t> hits;
        for(int i:region)for(int f:incident.at(i))++hits[f];
        std::vector<int> result;
        for(auto [f,n]:hits)if(factors[f].external||n<factors[f].banks.size())result.push_back(f);
        return result;
    }
    Section separate(std::set<int> banks)const{
        auto crossing=boundary(banks);
        return {std::move(banks),std::move(crossing)};
    }
    // Reopen one crossing factor at a time. Never take a transitive
    // closure of soft links: it would fuse every bank on the same bus.
    template<class Offer>
    void grow(const std::set<int>& region,Offer offer)const{
        std::set<std::set<int>> offered;
        auto section=separate(region);
        for(int k:section.crossing){
            auto& owners=factors[k].banks;
            auto next=region;
            next.insert(owners.begin(),owners.end());
            if(next.size()>region.size()&&offered.insert(next).second)offer(std::move(next));
        }
    }
    // Least fixed point of the implications for ONE proposed move.
    // include(j) means an actual blocker must move with i. A failed check
    // rejects this displacement only. Shared nets alone imply no such lock.
    template<class Inspect>
    static bool close(std::set<int>& region,Inspect inspect){
        std::vector<int> work(region.begin(),region.end());
        auto include=[&](int j){if(region.insert(j).second)work.push_back(j);};
        for(size_t k=0;k<work.size();++k)if(!inspect(int(work[k]),include))return false;
        return true;
    }
    // Grow a connected region. Prefer closing open constraints to opening
    // new ones, then keeping large transfers together. The supplied order
    // breaks ties and starts the next independent component. The result is
    // a proposal: all permutations and rotations remain legal.
    std::vector<int> order(const std::vector<int>& seed)const{
        struct State {int links=0,cut=0;double flow=0;};
        std::vector<State> state(incident.size());
        std::vector<int> priority(incident.size()),left;
        std::vector<bool> used(incident.size());
        for(auto& f:factors)left.push_back(int(f.banks.size()));
        auto rank=[&](int i){
            auto& v=state[i];
            return std::tuple{!v.links,v.cut,-v.flow,priority[i],i};
        };
        std::set<decltype(rank(0))> queue;
        for(int i:seed){
            priority.at(i)=int(queue.size());
            // Only the variable part of the cut influences adjacency.
            // A terminal tied to a single bank cannot couple two banks.
            for(int e:incident[i])state[i].cut+=factors[e].banks.size()>1;
            queue.insert(rank(i));
        }
        std::vector<int> result;
        while(!queue.empty()){
            int i=std::get<4>(*queue.begin());
            queue.erase(queue.begin());
            result.push_back(i);used[i]=true;
            for(int e:incident[i]){
                auto& f=factors[e];
                bool first=left[e]==int(f.banks.size());
                int remaining=--left[e];
                if(!first&&remaining!=1)continue;
                // Visit a large shared input only when first opened and
                // when it has one owner left, never once per pair.
                for(int j:f.banks)if(!used[j]){
                    queue.erase(rank(j));
                    if(first){++state[j].links;--state[j].cut;}
                    if(remaining==1&&!f.external)--state[j].cut;
                    queue.insert(rank(j));
                }
                if(first)for(auto& p:f.pins)if(p.bank>=0&&!used[p.bank]&&p.flow){
                    queue.erase(rank(p.bank));
                    state[p.bank].flow+=std::abs(p.flow);
                    queue.insert(rank(p.bank));
                }
            }
        }
        return result;
    }
};
}
