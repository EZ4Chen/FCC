#pragma once
#include "search/state.hpp"
#include "routing/controls.hpp"

namespace physical {

int beltGrade(const Problem& p,const Asset& a){
    int grade=p.hw.grades.at(a.name);
    require(p.hw.belts[grade].type(a.kind)==a.name,"physical layer does not match belt type");
    return grade;
}

struct EquipmentChange {
    int belts=0,pairs=0,arms=0,saving=0,stacks=0;
};
// A dedicated intake sees discrete swings. Align the hand with
// whole crafts or equal subdivisions, near one second of peak intake.
// This limits bursts without reducing the rated throughput of the tap.
int intakeStack(const Problem& p,const FactoryState& s,const Track& t,const Tap& u){
    const auto& a=p.hw.at(s.assets.at(u.arm).name);
    const auto& m=p.module(u.machine);
    // A completion clock already determines the intake cadence. A second
    // fixed batch can run out of phase with it, even at the same mean rate.
    int hand=p.hw.hand(a,t.key);
    if(hand<=1||paced(p,s,u.machine)||m.draw.contains(t.key)||t.key==m.fuel)return 0;
    auto it=ranges::find_if(m.pins,[&](auto& pin){return pin.amount<0&&pin.key==t.key;});
    if(it==m.pins.end())return 0;
    double lot=round(-it->amount);
    if(lot<1||abs(lot+it->amount)>eps)return 0;
    double rate=peakRate(p,s,u),target=max(1.,ceil(rate-eps));
    double best=numeric_limits<double>::infinity();
    int limit=0;
    for(int n=1;n<=min(255,hand);++n){
        if(a.bulk&&p.hw.movingRate(a,t.key,t.tier,t.mate<0,n)+eps<rate)continue;
        if(s.assets.at(u.arm).stroke.rate(a,n)+eps<rate||(fmod(lot,n)!=0&&fmod(n,lot)!=0))continue;
        double error=max(n/target,target/n);
        if(error<=best){best=error;limit=n;}
    }
    return limit<hand?limit:0;
}
// Parallel arms share the same output inventory. A large grab by one arm
// leaves its peers idle and releases the output in bursts. Use the smallest
// hand that clears each peak share, including belt advance between drops.
int exportStack(const Problem& p,const FactoryState& s,const Track& t,const Tap& u){
    auto& arm=s.assets.at(u.arm);
    auto& a=p.hw.at(arm.name);
    if(arm.stack||a.full||t.ordered||t.mate>=0||u.machine<0||u.buffer>=0)return arm.stack;
    auto& m=p.module(u.machine);
    if(m.stochastic.contains(t.key)||m.draw.contains(t.key)||paced(p,s,u.machine))return 0;
    double peak=peakRate(p,s,u);
    double period=1./arm.stroke.swings(a);
    // Taps are sized in belt order. At the start of unloading we can meet
    // a whole grab from an independent upstream producer on the same lane.
    // Sibling arms draw from the same inventory and already share its peak.
    int burst=0;
    for(auto& before:t.taps){
        if(&before==&u)break;
        if(before.machine==u.machine)continue;
        auto& prior=s.assets.at(before.arm);
        burst=max(burst,prior.stack?prior.stack:p.hw.hand(p.hw.at(prior.name),t.key));
    }
    int hand=p.hw.hand(a,t.key);
    for(int n=1;n<hand&&n<=255;++n){
        if(a.bulk&&p.hw.movingRate(a,t.key,t.tier,false,n)+eps<peak)continue;
        if(arm.stroke.rate(a,n)+eps>=peak&&n+eps>=peak*(period+(burst+n-1)/p.hw.capacity(t.key,t.tier)))return n;
    }
    return 0;
}
EquipmentChange sizeEquipment(const Problem& p,FactoryState& s,bool batchInputs=false,
                              const set<string>& expedited={}){
    EquipmentChange changes;
    vector<int> demand(s.assets.size());
    struct Span {int input,output,length,grade;};
    vector<Span> spans;
    for(auto& c:s.circuits)if(!c.fluid){
        bool timed=expedited.contains(c.key);
        map<Point,double> taps;
        map<Point,int> requiredGrade;
        bool stagedOutput=false;
        double downstream=c.output;
        int sources=0;
        bool exporting=c.output>0&&!c.input&&!p.retention.contains(c.key)&&
            ranges::all_of(c.tracks,[&](int id){
                return ranges::all_of(s.tracks[id].taps,[](const Tap& u){return u.amount>0;});
            });
        map<int,int> drops,intakes;
        // Only a player-specified ceiling makes the boundary's burst
        // size relevant. A planned supply alone is not a ceiling.
        bool dedicated=batchInputs&&p.limitedInputs.contains(c.key)&&c.input>0&&c.output==0&&
                       p.boundary.at(c.key)>0&&c.tracks.size()==1;
        if(dedicated){
            const auto& t=s.tracks.at(c.tracks.front());
            dedicated=t.mate<0&&!t.ordered&&ranges::all_of(t.taps,[&](auto& u){
                return u.amount<0&&u.machine>=0&&p.owner.at(u.machine)==p.owner.at(t.taps.front().machine);
            });
        }
        for(int id:c.tracks){
            auto& row=s.tracks.at(id);
            map<int,int> pickups;
            for(int i=int(row.taps.size())-1;i>=0;--i){
                auto& u=row.taps[i];
                if(exporting)++drops[u.machine];
                if(u.amount>=0||u.machine<0)continue;
                if(dedicated)++intakes[u.machine];
                // Parallel arms do not split an exact fraction in game.
                // Keep the whole machine load to the last reachable arm.
                auto [position,first]=pickups.emplace(u.machine,i);
                (void)first;
                taps[row.taps[int(position->second)].p]+=peakRate(p,s,u);
            }
            for(auto& u:row.taps)if(u.amount<0&&u.machine>=0)taps.try_emplace(u.p,0.);
        }
        for(int id:c.tracks)for(auto& u:s.tracks.at(id).taps){
            if(u.amount<0){
                // A running consumer can take more than its mean contract rate.
                // Leave the entire remaining nameplate demand on one lane when
                // narrowing a trunk. Do not throttle injection onto the trunk.
                double peak=peakRate(p,s,u);
                if(u.machine<0)taps[u.p]=peak;
                downstream+=peak;
            }else{++sources;taps[u.p]=-1.;}
            if(u.sorted>=0)continue;
            auto& arm=s.assets[u.arm];
            // Only slow an unshared arm whose peak demand at nameplate speed
            // remains well below a single-item swing rate.
            if(timed&&u.buffer<0&&u.machine>=0&&s.tracks[id].mate<0&&!s.tracks[id].ordered&&!p.hw.at(arm.name).full){
                auto& old=p.hw.at(arm.name);
                auto* best=&old;
                for(auto& a:p.hw.arms){
                    if(a.full||a.reach!=old.reach||!arm.stroke.legal(a,arm.dir)||arm.stack>a.hand||
                       (p.module(u.machine).filtered.contains(c.key)&&!a.filters))continue;
                    double peak=peakRate(p,s,u);
                    if(arm.stroke.rate(a,arm.stack?arm.stack:p.hw.hand(a,c.key))+eps<peak||
                       (!arm.stroke.active()&&p.hw.movingRate(a,c.key,c.tier,c.input&&u.amount<0,arm.stack)+eps<peak))continue;
                    if(arm.stroke.swings(a)>arm.stroke.swings(*best))best=&a;
                }
                if(best!=&old){
                    changes.saving+=old.weight-best->weight;
                    ++changes.arms;arm.name=best->name;
                }
            }
            if(!timed&&u.buffer<0&&!p.hw.at(arm.name).full&&!arm.stroke.active()&&p.hw.at(arm.name).reach==1&&!p.hw.at(arm.name).bulk&&s.tracks[id].mate<0&&
               peakRate(p,s,u)<=.45+eps){
                auto cheaper=p.hw.pick(c.key,peakRate(p,s,u),1,true,u.machine>=0&&p.module(u.machine).filtered.contains(c.key));
                int saving=p.hw.at(arm.name).weight-cheaper.arm->weight;
                if(saving>0){
                    arm=Asset::straight(arm.p,cheaper,arm.dir,arm.net,arm.stack);
                    ++changes.arms;changes.saving+=saving;
                }
            }
            int before=arm.stack;
            // On a shared feed, competing pickups of one machine must still
            // take recipe-aligned lots. Leave independent single arms free.
            if(dedicated&&(!timed||!p.perish.contains(c.key))&&(intakes.size()==1||intakes.at(u.machine)>1)&&
               !s.tracks[id].intakeOrder&&!p.hw.at(arm.name).full)
                arm.stack=intakeStack(p,s,s.tracks[id],u);
            if(exporting&&drops.at(u.machine)>1)arm.stack=exportStack(p,s,s.tracks[id],u);
            if(before!=arm.stack)++changes.stacks;
            if(p.hw.at(arm.name).bulk){
                auto& grade=requiredGrade[u.p];
                grade=max(1,grade);
                bool intake=c.input>0&&s.tracks[id].mate<0&&u.amount<0;
                if(u.relay>=0){
                    grade=c.tier;
                    stagedOutput|=u.amount>0;
                }
                while(grade<c.tier&&abs(u.amount)>arm.movingRate(p.hw,c.key,grade,intake)+eps)++grade;
            }
        }
        // Keep headroom at every drop. A separate final belt can release
        // batches at a constant rate when its lane exactly matches the
        // deterministic row at full speed. Never narrow the merge itself.
        int portTier=c.tier;
        if(!timed&&exporting&&!c.opposedOutput&&c.tracks.size()==1&&!c.path.empty()){
            auto& last=s.assets.at(c.path.back());
            int grade=p.hw.tier(c.key,c.output);
            if(grade<c.tier&&abs(p.hw.capacity(c.key,grade)-c.output)<=eps&&
               last.p==c.boundary&&!last.kind&&!last.branchSide&&!taps.contains(last.p)&&
               ranges::all_of(s.tracks.at(c.tracks.front()).taps,[&](const Tap& u){
                   return u.machine>=0&&u.buffer<0&&!p.module(u.machine).stochastic.contains(c.key)&&
                          peakRate(p,s,u)<=u.amount+eps;
               }))portTier=grade;
        }
        auto laneLoads=c.laneSupply?installedLaneLoads(p,s,c):map<Point,double>{};
        auto sizePath=[&](const vector<int>& path,double load,bool through){
            for(int i=0;i<int(path.size());i++){
                int id=path[i];auto& a=s.assets[id];
                if(a.branchSide){load-=taps.at(a.p);continue;}
                int grade=sources?c.tier:clamp(p.hw.tier(c.key,load*1.07),1,beltGrade(p,a));
                if(c.laneSupply)grade=p.hw.tier(c.key,laneLoads.at(a.p));
                if(auto it=taps.find(a.p);it!=taps.end()){
                    if(it->second<0)--sources;
                    else load-=it->second;
                }
                // Reserve the installed inlet speed all the way to the next site.
                // A slower belt just after a chest backs a whole grab
                // up onto the drop tile and stalls both parallel arms.
                if(through||stagedOutput||((c.input||c.output)&&a.p==c.boundary))grade=portTier;
                if(auto it=requiredGrade.find(a.p);it!=requiredGrade.end())grade=max(grade,it->second);
                if(timed)grade=max(grade,c.tier);
                demand[id]=max(demand[id],grade);
                if(a.kind==1){
                    int out=path.at(i+1);
                    spans.push_back({id,out,distance(a.p,s.assets.at(out).p),beltGrade(p,a)});
                }
            }
        };
        for(auto& branch:c.branches){
            double load=0;
            for(auto& tap:s.tracks.at(branch.track).taps)load+=taps.at(tap.p);
            taps[s.assets.at(branch.splitter).p]=load;
            sizePath(branch.path,load,false);
        }
        sizePath(c.path,downstream,c.through);
        c.tier=portTier;
    }
    for(int i=0;i<int(demand.size());i++)if(demand[i]&&s.assets[i].kind==0){
        auto& a=s.assets[i];int tier=beltGrade(p,a);
        if(tier>demand[i]){
            a.name=p.hw.belts[demand[i]].name;
            ++changes.belts;
            changes.saving+=p.hw.prices.at(p.hw.belts[tier].name)-p.hw.prices.at(a.name);
        }
    }

    // Shorter tunnels may use a lower grade only if their whole axis/layer
    // span is free. Visit the lowest layers first to account for every pair.
    stable_sort(spans.begin(),spans.end(),[](auto a,auto b){return a.grade<b.grade;});
    set<tuple<int,int,Point>> occupied;
    s.collection.tunnels(s.assets,[&](int id,int,int length){
        auto& a=s.assets[id];
        for(int k=0;k<=length;++k)occupied.emplace(beltGrade(p,a),a.dir%2,a.p+delta[a.dir]*k);
    });
    for(auto span:spans){
        auto& a=s.assets[span.input];
        auto& b=s.assets[span.output];
        int minTier=max(demand[span.input],demand[span.output]);
        int grade=minTier;
        auto resource=[&](int j){return tuple{grade,a.dir%2,a.p+delta[a.dir]*j};};
        for(;grade<span.grade;grade++){
            if(span.length>p.hw.belts[grade].span)continue;
            int j=0;
            while(j<=span.length&&!occupied.contains(resource(j)))++j;
            if(j>span.length)break;
        }
        for(int j=0;j<=span.length;j++)
            require(occupied.insert(resource(j)).second,"overlapping underground span");
        if(grade<span.grade){
            a.name=b.name=p.hw.belts[grade].tunnel;
            ++changes.pairs;
            changes.saving+=2*(p.hw.prices.at(p.hw.belts[span.grade].tunnel)-p.hw.prices.at(a.name));
        }
    }
    return changes;
}
}
