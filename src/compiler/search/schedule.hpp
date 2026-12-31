#pragma once
#include "routing/flow.hpp"
#include "placement/place.hpp"

namespace physical {

// The last product can take the residual flow without a gate. Prefer
// leaving the larger bank there: stopping many arms at once amplifies
// each pulse and can starve a small consumer between two full swings.
inline map<int,int> freePickups(const Problem& p,const FactoryState& s,const Circuit& c){
    if(c.output||p.signalMode=="strong")return {};
    auto plan=withdrawalPlan(p,s,c);
    map<int,int> savings;
    if(plan.demands.size()>1)for(auto& [_,group]:plan.demands)
        if(p.signalMode=="auto"||!fcc::rates::atMost(group.peak,group.rate))
            for(auto& w:group.withdrawals)savings[w.station]=int(group.withdrawals.size());
    return savings;
}

// A regrouping moves circuit indices. Look up an unchanged traversal by
// its physical members, never by its former position in the circuit array.
struct ParentOrders {
    map<int,const vector<int>*> byFirst;
    set<int> reversed;
    bool reuse(FactoryState& s,Circuit& c)const{
        if(byFirst.empty())return false;
        auto found=byFirst.find(ranges::min(c.tracks));
        if(found==byFirst.end()||!ranges::is_permutation(*found->second,c.tracks))return false;
        c.tracks=*found->second;
        for(int id:c.tracks)if(reversed.contains(id)){
            auto& t=s.tracks[id];
            ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
        }
        return true;
    }
};

// Rank traversals over oriented row ports. An available source is a
// preference. A legal prefix can withdraw before another source arrives.
inline void orderStops(const Problem& p,FactoryState& s,mt19937& rng,int jitter,SupplyChoices* choices,
                       const ParentOrders& parent={}){
    for(auto& c:s.circuits)if(!c.fluid){
        if(c.network)continue; // its precedence is the explicit port graph
        int n=int(c.tracks.size());
        // A single free-edge feed is already facing its chosen inlet.
        // Reversing just the pickup would turn the terminal into its own
        // return path, with no change in the order of consumers.
        if(n==1){
            auto& t=s.tracks.at(c.tracks.front());
            if(t.sortedStart()||(t.separateInlet&&t.mate<0&&t.entry==c.inward&&t.dir==t.entry))continue;
        }
        // The grade of the first witness is not the ceiling on another
        // order. A through connection reserves the unused inlet capacity.
        bool feed=c.input>0&&!sharedInlet(s,c);
        double cap=c.through?c.input:p.hw.capacity(c.key,c.input?p.maxTier:p.hw.count(),
                                                 feed||c.laneSupply||c.opposedOutput);
        vector<int> sinks;
        double supplied=c.input;
        for(int id:c.tracks){
            double q=s.tracks[id].rate();
            if(q>0)supplied+=q;
            else sinks.push_back(id);
        }
        bool mixed=!sinks.empty()&&sinks.size()!=c.tracks.size()&&!c.laneSupply;
        Withdrawals demand(p,s,sinks);
        OrderCursor domain;
        domain.inlet=c.input;domain.residual=c.output;domain.cap=cap;domain.tolerance=eps;
        domain.depositPrefix=c.laneSupply;
        domain.variable=mixed&&!c.input&&!c.output&&variablePins(p,s,c.key,c.tracks);
        if(mixed)domain.planned=demand.planned;
        for(int id:c.tracks){
            auto& t=s.tracks[id];
            domain.stops.push_back({id,demand.station(id,t.rate()>0),t.mate<0&&!t.ordered&&!t.sortedStart()});
        }
        auto defer=[&]{
            if(choices&&(n>1||domain.stops.front().reversible))choices->cursors.push_back(move(domain));
        };
        // Keep the other circuits as the first witness only. Their full
        // oriented cursors stay open under the new allocation.
        if((choices&&choices->pendingOrders.contains(c.key))||parent.reuse(s,c)){defer();continue;}
        auto savings=freePickups(p,s,c);
        // A common cut saves deposit readers. Strong control meters both
        // ends, so it gets no bonus for putting the biggest bank last.
        const bool preferPrefix=p.retention.contains(c.key)||!savings.empty()||
            (p.feeds.contains(c.key)&&(c.output>0||p.signalMode=="strong"));
        auto saved=[&](int id){auto it=savings.find(id);return it==savings.end()?0:it->second;};
        // Allocation already found a capacity-feasible order. Bound exact
        // optimization on long chains by optimizing orientation in that order.
        if(n>exactStops){
            defer();
            if(mixed)continue; // keep the feasible allocation, including its interleaving
            vector<int> order=c.tracks;
            if(!savings.empty())ranges::stable_sort(order,{},saved);
            stable_partition(order.begin(),order.end(),[&](int id){return s.tracks[id].mate<0;});
            ranges::stable_sort(order,{},[&](int id){return s.tracks[id].intakeOrder;});
            Point last=c.input?s.edge(c.inward,s.lanes(c.inward)/2):Point{0,s.height/2};
            for(int id:order){
                auto& t=s.tracks[id];
                if(t.mate<0&&!t.ordered&&!t.sortedStart()&&distance(last,t.end())<distance(last,t.start())){
                    ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
                }
                last=t.end();
            }
            c.tracks=move(order);
            continue;
        }
        auto track=[&](int v)->Track&{return s.tracks[c.tracks[v/2]];};
        auto entry=[&](int v){auto& t=track(v);return (v%2!=0)?t.end():t.start();};
        auto exit=[&](int v){auto& t=track(v);return (v%2!=0)?t.start():t.end();};
        auto noise=[&](){return jitter?int(rng()%jitter):0;};
        int src=0,mask=(1<<n)-1;
        auto stop=[&](int i)->const SupplyStop&{return domain.stops[i].flow;};
        double available=c.input;
        vector<double> full(n);
        for(int i=0;i<n;i++){
            auto& t=track(2*i);
            for(auto& u:t.taps){
                full[i]+=peakRate(p,s,u);
            }
            if(t.rate()>0){src|=1<<i;available+=full[i];}
            if(t.mate>=0)for(auto& u:t.taps)
                if(abs(u.amount)>s.assets[u.arm].armRate(p.hw,t.key)+eps)
                    throw Blocked(Conflict::Capacity,"paired pickup capacity",t.group,c.key);
        }
        vector<int> dist(4*n*n);
        for(int u=0;u<n*2;u++)for(int v=0;v<n*2;v++)
            dist[u*2*n+v]=distance(exit(u),entry(v))+noise();
        // A priority violation is a preference, not a distance in tiles.
        // Compare it separately so map size cannot turn it into a cutoff.
        struct Path {
            int cost=INT_MAX,prev=-1,skips=0;
            auto rank()const{return pair{skips,cost};}
        };
        vector<Path> dp((mask+1)*2*n);
        auto at=[&](int used,int v)->Path&{return dp[used*2*n+v];};
        for(int used=0;used<mask;used++){
            int next=mask&~used;
            // Only the two-lane deposit model requires a contiguous prefix
            // (LaneSupply::pass). Ordinary serial belts use signed flow.
            if(c.laneSupply&&(src&next))next&=src;
            double level=c.input;
            int priority=INT_MAX;
            for(int i=0;i<n;++i){
                if(used&(1<<i))level+=stop(i).amount;
                if(next&(1<<i))priority=min(priority,track(2*i).intakeOrder);
            }
            if(mixed&&!(src&next)&&!tailFits(n,stop,
                [&](int i){return (next>>i)&1;},demand.planned,c.output,cap,eps))continue;
            for(int v=0;v<2*n;v++){
                int bit=1<<(v/2);
                if(!(bit&next)||((track(v).ordered||track(v).sortedStart())&&v%2)||(track(v).mate>=0&&(v%2||(used|bit)!=mask)))continue;
                if(mixed&&!stop(v/2).fits(level,cap,eps,(used|bit)==mask,v%2!=0))continue;
                int skips=int(track(v).intakeOrder>priority);
                if(!(bit&src)){
                    skips+=int(full[v/2]>=available-eps&&(used|bit)!=mask);
                    skips+=int(preferPrefix&&(src&next)&&supplied<=cap+eps);
                }
                auto& to=at(used|bit,v);
                if(!used)to={(c.input?edgeDistance(entry(v),c.inward,s.width,s.height):0)+noise(),-1,skips};
                else for(int u=0;u<2*n;u++){
                    auto& from=at(used,u);
                    if(from.cost==INT_MAX)continue;
                    Path candidate{from.cost+dist[u*2*n+v],u,from.skips+skips};
                    if(to.cost==INT_MAX||candidate.rank()<to.rank())to=candidate;
                }
            }
        }
        int last=-1;
        tuple<int,int,int> best;
        for(int u=0;u<2*n;u++)if(at(mask,u).cost<INT_MAX){
            int cost=at(mask,u).cost;
            if(c.output&&p.surplus.contains(c.key))cost+=distance(exit(u),c.boundary);
            else if(c.output||c.through)cost+=edgeDistance(exit(u),(c.inward+2)%4,s.width,s.height);
            auto rank=tuple{-saved(c.tracks[u/2]),at(mask,u).skips,cost};
            if(last<0||rank<best){best=rank;last=u;}
        }
        if(last<0)throw Blocked("unreachable terminal",-1,c.key);
        if(choices&&n>1){
            vector<int> ends{last};
            for(int u=0;u<2*n;++u)if(u!=last&&at(mask,u).cost!=INT_MAX)ends.push_back(u);
            stable_sort(ends.begin()+1,ends.end(),[&](int a,int b){return at(mask,a).rank()<at(mask,b).rank();});
            bool primary=true;
            stationPaths(mask,2*n,ends,choices->limit+1,at,
                [](int used,int v){return used^(1<<(v/2));},[&](auto& path){
                    if(exchange(primary,false))return;
                    SupplyOrder candidate{0};
                    int previous=-1;
                    for(int v:path){
                        if(previous>=0)candidate.cost+=distance(exit(previous),entry(v));
                        int id=c.tracks[v/2];
                        candidate.tracks.push_back(id);
                        if(v%2)candidate.reversed.insert(id);
                        previous=v;
                    }
                    choices->orders.push_back(move(candidate));
                });
        }
        defer();
        vector<int> order;
        while(mask){
            int u=last;
            last=at(mask,u).prev;
            if(u%2){
                auto& t=track(u);ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
            }
            order.push_back(c.tracks[u/2]);mask^=1<<(u/2);
        }
        ranges::reverse(order);c.tracks=move(order);
    }
}
// Reversing a whole producing row exchanges its two lanes without moving
// a machine or a hand. Keep the shorter traversal on equal loads.
inline void balanceDeposits(const Problem& p,FactoryState& s,Circuit& c){
    vector<int> deposits;
    for(int id:c.tracks)if(s.tracks[id].rate()>0)deposits.push_back(id);
    vector<DepositLoad> loads;
    for(int id:deposits){
        auto& t=s.tracks[id];
        double side[2]{};
        for(auto& u:t.taps)if(u.amount>0)addDeposit(side,p.hw,s,u,t.dir);
        loads.push_back({side[0],side[1],!t.ordered&&t.mate<0&&!t.sortedStart()});
    }
    auto flip=depositDirections(loads,p.hw.lane(c.key),eps);
    if(!flip)throw Blocked(Conflict::Capacity,"deposit lane capacity",-1,c.key);
    for(size_t i=0;i<deposits.size();++i)if((*flip)[i]){
        auto& t=s.tracks[deposits[i]];
        ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
    }
}
inline void assignPorts(const Problem& p,FactoryState& s,const set<string>& expedited={}){
    for(auto& c:s.circuits)if(!c.fluid){
        if(c.network){
            for(int id:c.tracks){
                auto& node=s.network->nodes.at(id);
                s.tracks[id].endpoints(node.inputs()!=0,node.outputs()!=0);
            }
            continue;
        }
        if(c.laneSupply){
            LaneSupply load;
            double combined=0;
            for(int id:c.tracks)for(auto& u:s.tracks[id].taps){
                load.pass(p.hw,s,u,s.tracks[id].dir);
                combined=max(combined,load.remaining);
            }
            // Routing can turn at a tap. Reserve the possible merged
            // lane here, then size each tile from its installed direction.
            // A pure collector is checked again on the actual tile
            // directions, including turns at taps. Only its busiest
            // lane has to fit the outlet, never their sum on one side.
            c.tier=p.hw.tier(c.key,c.output>0?load.peak:max(load.peak,min(combined,p.hw.lane(c.key))));
            if(c.tier>p.hw.count())throw Blocked(Conflict::Capacity,"deposit lane capacity",-1,c.key);
        }
        bool timed=expedited.contains(c.key);
        if(timed&&p.retention.contains(c.key)&&!p.retention.at(c.key).grower.empty()){
            // A net outlet and a circulation share a material key but
            // shortening the former does not shorten the latter.
            timed=ranges::any_of(c.tracks,[&](int id){
                auto port=s.tracks[id].port;
                return port==retention::Port::incoming||port==retention::Port::recycle;
            });
        }
        c.expedited=timed;
        if(timed)c.tier=c.input?p.maxTier:p.hw.count();
        if(c.laneSupply||timed){
            for(int id:c.tracks)s.tracks[id].tier=c.tier;
        }
        for(int i=0;i<int(c.tracks.size());i++){
            // Catalyst return depends on the short path between these
            // pickups. An underground mouth may be much faster than the
            // row, leaving a slow arm no opportunity to recover its seed.
            s.tracks[c.tracks[i]].endpoints(i>0||c.input>0,i+1<int(c.tracks.size())||c.continues());
        }
        auto& t=s.tracks[c.tracks.back()];
        if(t.mate<0)continue;
        auto& mate=s.tracks[t.mate];
        for(auto& d:s.circuits)if(d.tracks.back()==t.mate){
            // Only the common tail must carry the faster lane. Changing the
            // feeder would also change the loader outside the plant.
            t.tier=mate.tier=max(c.tier,d.tier);
        }
    }
    // A two-material tail ends at the last common pickup. There is
    // no continuation for an export, or for another station on either
    // lane. Check the final allocation, not the initial set of taps.
    for(auto& c:s.circuits)if(!c.fluid&&!c.network)for(int id:c.tracks){
        auto& t=s.tracks[id];
        if(t.bus>=0||t.mate<0||t.inletLane>=0)continue;
        if(c.output>0||id!=c.tracks.back())
            throw Blocked(Conflict::Interface,"mixed terminal cannot continue",-1,c.key);
    }
    boundaryTargets(p,s,true);
}
// Prices are only a source of neighbouring memberships. The incumbent's
// chain, branch and bus choices remain available to the physical search.
inline void proposeGroups(const Problem& p,const FactoryState& s,const InternalStations& selected,SupplyChoices& choices){
    InternalStations paths;
    for(auto& c:s.circuits)if(!c.fluid&&!c.input&&choices.partitions.contains(c.key))
        paths[c.key].push_back(c.tracks);
    for(auto& [key,current]:paths){
        auto parent=membership(current);
        vector<int> ids;
        for(auto& g:parent)ids.insert(ids.end(),g.begin(),g.end());
        ranges::sort(ids);
        auto open=choices.partitions.find(key);
        if(open==choices.partitions.end())continue;
        open->second.skip.insert(parent);
        if(open->second.outlet){
            erase_if(choices.internal[key],[&](auto& proposal){return proposal.groups==parent;});
            continue;
        }
        auto rate=[&](int id){return s.tracks[id].rate();};
        auto reach=[&](int i,int j){
            auto& a=s.tracks[i].taps;
            auto& b=s.tracks[j].taps;
            return min({distance(a.front().p,b.front().p),distance(a.front().p,b.back().p),
                        distance(a.back().p,b.front().p),distance(a.back().p,b.back().p)});
        };
        auto offer=[&](SupplyGroups groups){
            if(groups.empty())return;
            groups=membership(move(groups));
            if(groups==parent||!independentGroups(s,ids,groups))return;
            auto& values=choices.internal[key];
            if(ranges::none_of(values,[&](auto& v){return v.groups==groups;}))
                values.push_back({0,{},{},move(groups)});
        };
        // Limit optional proposal tables by their own size, not by a
        // machine count or the amount of material. Replay has no such bound.
        constexpr size_t page=1u<<exactStops;
        size_t sources=ranges::count_if(ids,[&](int id){return rate(id)>0;});
        size_t sinks=ids.size()-sources;
        if(p.feeds.contains(key)){
            auto plan=withdrawalPlan(p,s,Circuit{key,false,0,ids,0.,0.});
            for(auto& routes:plan.supports(max<size_t>(1,choices.limit)))
                offer(SupplyPlan::groups(routes));
        }
        if(selected.contains(key)){
            // Give substitutions preserving the current claims priority.
            // A different partition will be rebound and checked as a whole.
            if(sources<=page/sinks)offer(nearbySuppliers(parent,rate,reach));
            continue;
        }
        SupplyGroups nearby,rotated;
        if(sources<=page/sinks)nearby=deliveryGroups(ids,rate,reach,eps,&rotated);
        offer(nearby);
        offer(rotated);
        if(ids.size()>page/ids.size())continue;
        // A serial parent has no pair of circuits to exchange yet. Project
        // its actual traversal onto the proposed components, so even that
        // parent can offer a different assignment in the same search axis.
        if(current.size()==1&&!nearby.empty()){
            map<int,int> order;
            for(int id:current.front())order.emplace(id,int(order.size()));
            for(auto& group:nearby)ranges::sort(group,{},[&](int id){return order.at(id);});
        }
        auto& pathsToSwap=current.size()==1?nearby:current;
        if(pathsToSwap.size()>1)offer(stationExchange(pathsToSwap,rate,[&](int i,int j){
            return distance(s.tracks[i].end(),s.tracks[j].start());
        },eps));
    }
}
inline void schedule(const Problem& p,FactoryState& s,mt19937& rng,int jitter,SupplyChoices* choices,
                     const ParentOrders& parent={}){
    orderStops(p,s,rng,jitter,choices,parent);
    for(auto& c:s.circuits)if(c.laneSupply)balanceDeposits(p,s,c);
    bindDestinations(p,s);
}
}
