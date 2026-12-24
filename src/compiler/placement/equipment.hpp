#pragma once
#include "search/state.hpp"
#include "routing/controls.hpp"

namespace physical {

inline int beltGrade(const Problem& p,const Asset& a){
    int grade=p.hw.grades.at(a.name);
    require(p.hw.belts[grade].type(a.kind)==a.name,"physical layer does not match belt type");
    return grade;
}

// A dedicated intake sees discrete swings. Align the hand with
// whole crafts or equal subdivisions, near one second of peak intake.
// This limits bursts without reducing the rated throughput of the tap.
inline int intakeStack(const Problem& p,const FactoryState& s,const Track& t,const Tap& u,int tier,const Hardware::Arm& a){
    const auto& m=p.module(u.machine);
    // A completion clock already determines the intake cadence. A second
    // fixed batch can run out of phase with it, even at the same mean rate.
    int hand=p.hw.hand(a,t.key);
    if(s.paced(u.machine)||m.draw.contains(t.key)||t.key==m.fuel)return 0;
    auto it=ranges::find_if(m.pins,[&](auto& pin){return pin.amount<0&&pin.key==t.key;});
    if(it==m.pins.end())return 0;
    double lot=round(-it->amount);
    if(lot<1||abs(lot+it->amount)>eps)return 0;
    double rate=peakRate(p,s,u),target=max(1.,ceil(rate-eps));
    double best=numeric_limits<double>::infinity();
    int limit=0;
    for(int n=1;n<=min(255,hand);++n){
        if(p.hw.movingRate(a,t.key,tier,t.mate<0,n,0.,s.assets.at(u.arm).stroke.swings(a))+eps<rate)continue;
        if(fmod(lot,n)!=0&&fmod(n,lot)!=0)continue;
        double error=max(n/target,target/n);
        if(error<=best){best=error;limit=n;}
    }
    return limit;
}
// Parallel arms share the same output inventory. A large grab by one arm
// leaves its peers idle and releases the output in bursts. Use the smallest
// hand that clears each peak share, including belt advance between drops.
inline int exportStack(const Problem& p,const FactoryState& s,const Track& t,const Tap& u,int tier){
    auto& arm=s.assets.at(u.arm);
    auto& a=p.hw.at(arm.name);
    if(arm.stack||a.full||t.ordered||t.mate>=0||u.machine<0||u.buffer>=0)return arm.stack;
    auto& m=p.module(u.machine);
    if(m.stochastic.contains(t.key)||m.draw.contains(t.key)||s.paced(u.machine))return 0;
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
    for(int n=1;n<=hand&&n<=255;++n){
        if(p.hw.movingRate(a,t.key,tier,false,n,0.,arm.stroke.swings(a))+eps<peak)continue;
        if(arm.stroke.rate(a,n)+eps>=peak&&n+eps>=peak*(period+(burst+n-1)/p.hw.capacity(t.key,tier)))return n;
    }
    return 0;
}
inline EquipmentChange sizeEquipment(const Problem& p,FactoryState& s,bool batchInputs=false,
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
        bool pureInlet=c.input>0;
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
            }else{
                pureInlet=false;
                taps[u.p]=-peakRate(p,s,u);
            }
            if(u.sorted>=0)continue;
            auto& arm=s.assets[u.arm];
            // Coverage and stroke are now known. A replacement has to clear
            // the peak load on this belt and preserve the exact pickup/drop.
            const auto& track=s.tracks[id];
            int tier=u.routedTier?min(u.routedTier,c.tier):c.tier;
            bool align=dedicated&&(!timed||!p.perish.contains(c.key))&&
                       (intakes.size()==1||intakes.at(u.machine)>1)&&!track.intakeOrder&&!p.hw.at(arm.name).full;
            int lot=align?intakeStack(p,s,track,u,tier,p.hw.at(arm.name)):0;
            if(u.buffer<0&&u.machine>=0&&track.mate<0&&!track.ordered&&!p.hw.at(arm.name).full&&
               (timed||(u.relay<0&&u.across<0&&!track.intakeOrder))){
                auto& old=p.hw.at(arm.name);
                auto* best=&old;
                double peak=peakRate(p,s,u);
                bool controlled=s.paced(u.machine);
                const auto& module=p.module(u.machine);
                // With no input headroom a single terminal drop should clear
                // a completed batch before the next craft. A larger hand
                // cannot make that batch arrive sooner.
                bool continuous=exporting&&drops[u.machine]==1&&!module.stochastic.contains(c.key)&&
                    ranges::any_of(module.pins,[&](auto& x){return x.amount<0&&p.tightInputs.contains(x.key);});
                auto clears=[&](const Hardware::Arm& a){
                    if(!continuous)return true;
                    double crafts=s.machines[u.machine].load;
                    if(crafts<=0)return true;
                    int batch=max(1,int(ceil(u.amount/crafts-eps)));
                    return p.hw.movingRate(a,c.key,tier,false,min(p.hw.hand(a,c.key),batch),0.,arm.stroke.swings(a))+eps>=peak;
                };
                for(auto& a:p.hw.arms){
                    if(a.full||(!arm.stroke.active()&&a.reach!=old.reach)||
                       !arm.stroke.legal(a,arm.dir)||arm.stack>a.hand||(controlled&&a.wire<old.wire)||
                       (module.filtered.contains(c.key)&&!a.filters))continue;
                    if(!timed&&pair{!clears(a),a.cost()}>=pair{!clears(*best),best->cost()})continue;
                    double rate=p.hw.movingRate(a,c.key,tier,c.input&&u.amount<0,arm.stack,0.,arm.stroke.swings(a));
                    if(rate+eps<peak)continue;
                    // A cheaper arm has to carry a feasible recipe-aligned
                    // lot at this tap before it can replace the current arm.
                    int batch=align?intakeStack(p,s,track,u,tier,a):0;
                    if(lot&&!batch)continue;
                    if(!timed||arm.stroke.swings(a)>arm.stroke.swings(*best)||
                       (arm.stroke.swings(a)==arm.stroke.swings(*best)&&a.cost()<best->cost())){
                        best=&a;lot=batch;
                    }
                }
                if(best!=&old){
                    changes.record(p.hw,old.name,best->name);
                    ++changes.arms;arm.name=best->name;
                }
            }
            int before=arm.stack;
            // On a shared feed, competing pickups of one machine must still
            // take recipe-aligned lots. Leave independent single arms free.
            if(align)arm.stack=lot<p.hw.hand(p.hw.at(arm.name),track.key)?lot:0;
            if(exporting&&drops.at(u.machine)>1){
                arm.stack=exportStack(p,s,track,u,tier);
                // exportStack's burst window assumes this much belt advance.
                requiredGrade[u.p]=tier;
            }
            if(before!=arm.stack)++changes.stacks;
            {
                auto& grade=requiredGrade[u.p];
                grade=max(1,grade);
                bool intake=c.input>0&&s.tracks[id].mate<0&&u.amount<0;
                if(u.relay>=0){
                    grade=tier;
                    stagedOutput|=u.amount>0;
                }
                double peak=peakRate(p,s,u);
                grade=max(grade,arm.requiredGrade(p.hw,c.key,peak,intake,tier));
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
        auto& tail=s.tracks.at(c.tracks.back());
        auto sizePath=[&](const vector<int>& path,BeltCut cut,bool through){
            bool single=!pureInlet;
            for(int i=0;i<int(path.size());i++){
                int id=path[i];auto& a=s.assets[id];
                if(a.branchSide){cut.demand-=taps.at(a.p);continue;}
                if(tail.mate>=0&&a.p==tail.feed+delta[tail.entry])single=true;
                auto stop=taps.find(a.p);
                double change=stop==taps.end()?0.:stop->second;
                // A deposit loads its own tile. A withdrawal frees capacity
                // only beyond that tile. Until the last parallel pickup a
                // machine may still need its entire share on the belt.
                if(change<0)cut.supply-=change;
                int grade=c.laneSupply?p.hw.tier(c.key,laneLoads.at(a.p)):cut.grade(p,c,!single);
                if(change>0)cut.demand-=change;
                // Reserve the installed inlet speed all the way to the next site.
                // A slower belt just after a chest backs a whole grab
                // up onto the drop tile and stalls both parallel arms.
                if(through||stagedOutput||c.opposedOutput||((c.input||c.output)&&a.p==c.boundary))grade=portTier;
                if(auto it=requiredGrade.find(a.p);it!=requiredGrade.end())grade=max(grade,it->second);
                if(timed)grade=max(grade,c.tier);
                demand[id]=max(demand[id],grade);
                if(a.kind==1){
                    int out=path.at(i+1);
                    spans.push_back({id,out,distance(a.p,s.assets.at(out).p),beltGrade(p,a)});
                }
            }
        };
        // A parent path sees a child's entire draw at the child's splitter.
        for(auto& branch:c.branches|views::reverse){
            double load=0;
            for(int id:c.stations(branch))for(auto& tap:s.tracks.at(id).taps)load+=taps.at(tap.p);
            taps[s.assets.at(branch.splitter).p]=load;
            sizePath(branch.path,{load,load},false);
        }
        sizePath(c.path,{c.input,downstream},c.through);
        c.tier=portTier;
    }
    for(int i=0;i<int(demand.size());i++)if(demand[i]&&s.assets[i].kind==0){
        auto& a=s.assets[i];int tier=beltGrade(p,a);
        if(tier>demand[i]){
            a.name=p.hw.belts[demand[i]].name;
            ++changes.belts;
            changes.record(p.hw,p.hw.belts[tier].name,a.name);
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
        // Only a downgrade can move a pair. Otherwise reserve the actual
        // routed layer, just as surface tiles keep their installed speed.
        int grade=min(span.grade,max(demand[span.input],demand[span.output]));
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
            changes.record(p.hw,p.hw.belts[span.grade].tunnel,a.name,2);
        }
    }
    return changes;
}
}
