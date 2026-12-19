#pragma once
#include "routing/flow.hpp"
#include "placement/place.hpp"

namespace physical {

// The last product can take the residual flow without a gate. Prefer
// leaving the larger bank there: stopping many arms at once amplifies
// each pulse and can starve a small consumer between two full swings.
map<int,int> freePickups(const Problem& p,const FactoryState& s,const Circuit& c){
    auto it=p.feeds.find(c.key);
    if(it==p.feeds.end()||c.fluid||c.through||c.output||p.retention.contains(c.key))return {};
    struct Bank {int arms=0;double planned=0,peak=0;set<int> tracks;};
    map<fcc::sharing::Delivery,Bank> groups;
    for(int id:c.tracks)for(auto& tap:s.tracks[id].taps)if(tap.amount<0&&tap.machine>=0){
        auto product=it->second.find(p.owner[tap.machine]);
        if(product==it->second.end())continue;
        auto& group=groups[product->second];
        group.tracks.insert(id);
        ++group.arms;
        group.planned-=tap.amount;
        group.peak+=peakRate(p,s,tap);
    }
    map<int,int> savings;
    if(groups.size()>1)for(auto& [_,group]:groups)
        if(!fcc::rates::atMost(group.peak,group.planned))
            for(int id:group.tracks)savings[id]=group.arms;
    return savings;
}

// Choose a traversal over oriented row ports. The stations on a belt share
// a single upstream inventory, so the source prefix precedes withdrawals.
void orderStops(const Problem& p,FactoryState& s,mt19937& rng,int jitter){
    for(auto& c:s.circuits)if(!c.fluid){
        int n=int(c.tracks.size());
        // A single free-edge feed is already facing its chosen inlet.
        // Reversing just the pickup would turn the terminal into its own
        // return path, with no change in the order of consumers.
        if(n==1){
            auto& t=s.tracks.at(c.tracks.front());
            if(t.sortedStart()||(t.separateInlet&&t.mate<0&&t.entry==c.inward&&t.dir==t.entry))continue;
        }
        // The supply DP already chose the required interleaving when the
        // total would overflow a lane. Keep it, including on long chains.
        if(c.input==0||sharedInlet(s,c)){
            double q=c.input;
            for(int id:c.tracks)if(s.tracks[id].rate()>0)q+=s.tracks[id].rate();
            double capacity=p.hw.capacity(c.key,c.tier)*(c.laneSupply?2.:1.);
            if(q>(c.through?c.input:capacity)+eps)continue;
        }
        auto savings=freePickups(p,s,c);
        auto saved=[&](int id){auto it=savings.find(id);return it==savings.end()?0:it->second;};
        // Allocation already found a capacity-feasible order. Bound exact
        // optimization on long chains by optimizing orientation in that order.
        if(n>exactStops){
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
        int intake[3]{};
        double available=c.input;
        vector<double> full(n);
        for(int i=0;i<n;i++){
            auto& t=track(2*i);
            for(auto& u:t.taps){
                full[i]+=peakRate(p,s,u);
            }
            if(t.rate()>0){src|=1<<i;available+=full[i];}
            intake[t.intakeOrder]|=1<<i;
            if(t.mate>=0)for(auto& u:t.taps)
                if(abs(u.amount)>s.assets[u.arm].armRate(p.hw,false,t.key)+eps)
                    throw Blocked(Conflict::Capacity,"paired pickup capacity",t.group,c.key);
        }
        vector<int> dist(4*n*n);
        for(int u=0;u<n*2;u++)for(int v=0;v<n*2;v++)
            dist[u*2*n+v]=distance(exit(u),entry(v))+noise();
        struct Path {int cost=INT_MAX,prev=-1;};
        vector<Path> dp((mask+1)*2*n);
        auto at=[&](int used,int v)->Path&{return dp[used*2*n+v];};
        for(int used=0;used<mask;used++){
            int next=(src&~used)?(src&~used):(mask&~used);
            // Shared tails can take the residual from either feeder. Give
            // whole consumers and limited supplements first access.
            for(int group:intake)if(next&group){next&=group;break;}
            for(int v=0;v<2*n;v++){
                int bit=1<<(v/2);
                if(!(bit&next)||((track(v).ordered||track(v).sortedStart())&&v%2)||(track(v).mate>=0&&(v%2||(used|bit)!=mask)))continue;
                int penalty=(!(bit&src)&&full[v/2]>=available-eps&&(used|bit)!=mask)?1000:0;
                auto& to=at(used|bit,v);
                if(!used)to.cost=(c.input?edgeDistance(entry(v),c.inward,s.width,s.height):0)+noise()+penalty;
                else for(int u=0;u<2*n;u++){
                    auto& from=at(used,u);
                    if(from.cost==INT_MAX)continue;
                    int d=from.cost+dist[u*2*n+v]+penalty;
                    if(d<to.cost)to={d,u};
                }
            }
        }
        int best=INT_MAX,last=-1,free=-1;
        for(int u=0;u<2*n;u++)if(at(mask,u).cost<INT_MAX){
            int cost=at(mask,u).cost;
            if(c.output&&p.surplus.contains(c.key))cost+=distance(exit(u),c.boundary);
            else if(c.output||c.through)cost+=edgeDistance(exit(u),(c.inward+2)%4,s.width,s.height);
            int count=saved(c.tracks[u/2]);
            if(count>free||(count==free&&cost<best)){free=count;best=cost;last=u;}
        }
        if(last<0)throw Blocked("unreachable terminal",-1,c.key);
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
void balanceDeposits(const Problem& p,FactoryState& s,Circuit& c){
    vector<int> deposits;
    for(int id:c.tracks)if(s.tracks[id].rate()>0)deposits.push_back(id);
    vector<DepositLoad> loads;
    for(int id:deposits){
        auto& t=s.tracks[id];
        double side[2]{};
        for(auto& u:t.taps)if(u.amount>0)addDeposit(side,s,u,t.dir);
        loads.push_back({side[0],side[1],!t.ordered&&t.mate<0&&!t.sortedStart()});
    }
    auto flip=depositDirections(loads,p.hw.lane(c.key),eps);
    if(!flip)throw Blocked(Conflict::Capacity,"deposit lane capacity",-1,c.key);
    for(size_t i=0;i<deposits.size();++i)if((*flip)[i]){
        auto& t=s.tracks[deposits[i]];
        ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
    }
}
void assignPorts(const Problem& p,FactoryState& s,const set<string>& expedited={}){
    for(auto& c:s.circuits)if(!c.fluid){
        if(c.laneSupply){
            LaneSupply load;
            double combined=0;
            for(int id:c.tracks)for(auto& u:s.tracks[id].taps){
                load.pass(s,u,s.tracks[id].dir);
                combined=max(combined,load.remaining);
            }
            // Routing can turn at a tap. Reserve the possible merged
            // lane here, then size each tile from its installed direction.
            c.tier=p.hw.tier(c.key,max(load.peak,min(combined,p.hw.lane(c.key))));
            if(c.tier>p.hw.count())throw Blocked(Conflict::Capacity,"deposit lane capacity",-1,c.key);
        }
        bool timed=expedited.contains(c.key);
        if(timed)c.tier=c.input?p.maxTier:p.hw.count();
        if(c.laneSupply||timed){
            for(int id:c.tracks)s.tracks[id].tier=c.tier;
        }
        for(int i=0;i<int(c.tracks.size());i++){
            auto& segment=s.tracks[c.tracks[i]];
            if(segment.mate>=0)continue;
            bool in=i>0||c.input>0,out=i+1<int(c.tracks.size())||c.output>0||c.through;
            // Catalyst return depends on the short path between these
            // pickups. An underground mouth may be much faster than the
            // row, leaving a slow arm no opportunity to recover its seed.
            bool sideFed=segment.taps.front().sorted>=0;
            segment.enterOnTap=in&&!segment.ordered&&!sideFed;
            // A single stop cannot be owned by two independent searches.
            segment.leaveOnTap=!sideFed&&!segment.ordered&&out&&(!in||segment.taps.size()>1);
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
    boundaryTargets(p,s,true);
}
void schedule(const Problem& p,FactoryState& s,mt19937& rng,int jitter){
    orderStops(p,s,rng,jitter);
    for(auto& c:s.circuits)if(c.laneSupply)balanceDeposits(p,s,c);
    assignPorts(p,s);
}
}
