#pragma once
#include "search/state.hpp"
#include "routing/controls.hpp"
#include "routing/network.hpp"

namespace physical {

inline int beltGrade(const Problem& p,const Asset& a){
    int grade=p.hw.grades.at(a.name);
    require(p.hw.belts[grade].type(a.kind)==a.name,"physical layer does not match belt type");
    return grade;
}
// Keep both the old and proposed layers reserved. Rejecting the edits
// of one material must never invalidate another material's new pairing.
struct ServiceSpans {
    map<tuple<int,int,int>,map<int,int>> axes;
    bool reserve(const Asset& a,int length,int grade){
        bool horizontal=a.dir%2;
        auto& axis=axes[{grade,a.dir%2,horizontal?a.p.y:a.p.x}];
        int first=horizontal?a.p.x:a.p.y;
        auto end=a.p+delta[a.dir]*length;
        int last=horizontal?end.x:end.y;
        if(first>last)swap(first,last);
        auto it=axis.upper_bound(last);
        if(it!=axis.begin()&&prev(it)->second>=first)return false;
        axis.emplace_hint(it,first,last);
        return true;
    }
    bool index(const Problem& p,const FactoryState& s){
        set<int> seen;
        bool valid=true;
        auto add=[&](int id,int,int length){
            auto& a=s.assets.at(id);
            if(seen.insert(id).second&&!reserve(a,length,beltGrade(p,a)))valid=false;
        };
        s.collection.tunnels(s.assets,add);
        if(s.installed)for(auto& [_,pass]:s.installed->passages)for(auto& edge:pass.segments){
            auto& a=s.assets.at(edge.from);
            if(a.kind==1)add(edge.from,edge.to,distance(a.p,s.assets.at(edge.to).p));
        }
        auto scan=[&](const vector<int>& path){
            for(size_t i=1;i<path.size();++i){
                auto& a=s.assets[path[i-1]];
                if(a.kind==1)add(path[i-1],path[i],distance(a.p,s.assets[path[i]].p));
            }
        };
        for(auto& c:s.circuits)if(!c.fluid&&!c.network){
            scan(c.path);
            for(auto& b:c.branches)scan(b.path);
        }
        return valid;
    }
};
// Only transit cells may change. Contacts, underground pairing, shared
// lanes and control/retention paths keep their installed contracts.
inline vector<pair<int,int>> serviceGrades(const Problem& p,const FactoryState& s){
    vector<pair<int,int>> edits;
    ServiceSpans spans;
    optional<bool> indexed;
    for(auto& c:s.circuits){
        if(c.fluid||c.network||c.input||c.output||c.through||c.expedited||c.tier<2||
           c.laneSupply||c.opposedOutput||!c.branches.empty()||p.retention.contains(c.key)||
           p.perish.contains(c.key))continue;
        map<Point,const Tap*> contacts;
        ServiceCut cut;
        bool eligible=true,draw=false,interleaved=false;
        for(int id:c.tracks){
            auto& row=s.tracks.at(id);
            if(row.mate>=0||row.bus>=0||row.ordered||row.inletLane>=0){eligible=false;break;}
            for(auto& u:row.taps){
                if(u.machine<0||u.buffer>=0||u.relay>=0||u.sorted>=0||u.across>=0||
                   p.module(u.machine).stochastic.contains(c.key)||!contacts.emplace(u.p,&u).second){
                    eligible=false;break;
                }
                if(u.amount<0){
                    draw=true;
                    cut.extraDraw+=max(0.,peakRate(p,s,u)+u.amount);
                }else if(draw)interleaved=true;
            }
            if(!eligible)break;
        }
        if(!eligible||!interleaved)continue;
        // Parallel hands of one machine do not guarantee a fixed split.
        // Charge all drops at its first hand, all draws at its last.
        struct Group {int at=-1;double rate=0,peak=0;};
        map<pair<int,bool>,Group> groups;
        set<int> pinned;
        for(int id:c.path){
            auto it=contacts.find(s.assets[id].p);
            if(it==contacts.end())continue;
            auto& u=*it->second;
            auto& g=groups[{u.machine,u.amount>0}];
            if(g.at<0||u.amount<0)g.at=id;
            g.rate+=u.amount;g.peak+=peakRate(p,s,u);
            pinned.insert(id);
        }
        if(pinned.size()!=contacts.size())continue;
        map<int,Group> at;
        for(auto& [_,g]:groups)at.emplace(g.at,g);
        auto start=edits.size();
        bool depositing=false;
        for(size_t i=0;i<c.path.size();++i){
            int id=c.path[i];
            if(auto it=at.find(id);it!=at.end()){
                cut.pass(it->second.rate,it->second.peak);
                depositing=it->second.rate>0;
            }
            auto& tile=s.assets[id];
            if(pinned.contains(id)||tile.kind==2||tile.branchSide)continue;
            int old=beltGrade(p,tile);
            int grade=p.hw.tier(c.key,cut.upper());
            if(grade>=old)continue;
            // Do not create an exactly saturated merge after a deposit.
            if(depositing&&p.hw.capacity(c.key,grade)<=cut.upper()+eps)continue;
            auto& prices=tile.kind?p.hw.channels.mouth:p.hw.channels.belt;
            if(!prices[old])continue;
            if(!tile.kind){
                if(prices[grade]&&prices[grade]<prices[old])edits.emplace_back(id,grade);
                continue;
            }
            if(i+1==c.path.size()||pinned.contains(c.path[i+1]))continue;
            int out=c.path[i+1];
            auto& other=s.assets[out];
            if(other.kind!=2||other.dir!=tile.dir||other.name!=tile.name||other.net!=tile.net)continue;
            int length=distance(tile.p,other.p);
            if(!indexed)indexed=spans.index(p,s);
            if(!*indexed)continue;
            vector<int> available;
            for(int g=grade;g<old;++g)if(prices[g]&&prices[g]<prices[old]&&p.hw.belts[g].span>=length)
                available.push_back(g);
            ranges::sort(available,{},[&](int g){return pair{prices[g],-g};});
            for(int g:available)if(spans.reserve(tile,length,g)){
                edits.emplace_back(id,g);
                edits.emplace_back(out,g);
                break;
            }
        }
        if(abs(cut.flow)>eps)edits.resize(start);
    }
    return edits;
}
// At equality a missed slot can never be recovered on this cut at full
// supply. Keep the first strictly faster installed grade at a merge if
// one is available. This is an alternative, not a feasibility condition.
inline int mergeGrade(const Hardware& hw,const string& key,double load,double addition,int grade,int upper){
    if(addition<=0||load<=addition+eps||grade>=upper||abs(load-hw.capacity(key,grade))>eps)return grade;
    for(int g=grade+1;g<=upper;++g)if(hw.capacity(key,g)>load+eps)return g;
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
        if(p.hw.movingRate(a,t.key,tier,t.mate<0&&t.bus<0,n,0.,s.assets.at(u.arm).stroke.swings(a))+eps<rate)continue;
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
    if(arm.stack||a.full||t.ordered||t.mate>=0||t.bus>=0||u.machine<0||u.buffer>=0)return arm.stack;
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
        burst=max(burst,prior.handSize(p.hw,t.key));
    }
    int hand=p.hw.hand(a,t.key);
    for(int n=1;n<=hand&&n<=255;++n){
        if(p.hw.movingRate(a,t.key,tier,false,n,0.,arm.stroke.swings(a))+eps<peak)continue;
        if(arm.stroke.rate(a,n)+eps>=peak&&n+eps>=peak*(period+(burst+n-1)/p.hw.capacity(t.key,tier)))return n;
    }
    return 0;
}
inline fcc::transfer::Tracking pickupMotion(const Hardware& hw,const Asset& arm,const Asset& belt,int grade){
    auto relative=belt.p-arm.p,axis=delta[belt.dir];
    double speed=hw.belts.at(grade).speed/(60.*LaneUse::stock(2,1,true));
    return fcc::transfer::Tracking::tile(relative.x*axis.x+relative.y*axis.y,
                                         relative.x*axis.y-relative.y*axis.x,speed);
}
// Saturated throughput alone cannot describe picking up a moving item.
// Use the actual tile after span and lane sizing. Keep the same stroke,
// effective hand, filtering and circuit capabilities. Where both options
// exist the economical installation remains a replayable local choice.
inline const Hardware::Arm* trackingChoice(const Hardware& hw,const Asset& arm,const Asset& belt,
                                           const string& key,EquipmentChange& changes,int receiver,
                                           const SiteChoices& choices){
    const auto& old=hw.at(arm.name);
    auto motion=pickupMotion(hw,arm,belt,hw.grades.at(belt.name));
    if(motion.fits(old.rotation,old.extension))return nullptr;
    const Hardware::Arm* best=nullptr;
    for(auto& a:hw.arms){
        if(!motion.fits(a.rotation,a.extension)||a.full!=old.full||a.filters<old.filters||
           a.wire<old.wire||a.beltStack<old.beltStack||arm.stack>a.hand||
           arm.stroke.on(old,a,arm.dir)!=arm.stroke||
           arm.stroke.swings(a)<arm.stroke.swings(old)||hw.hand(a,key,arm.stack)!=arm.handSize(hw,key))continue;
        if(!best||a.cost()<best->cost())best=&a;
    }
    if(best){
        SiteKey site{"pickup:"+key,receiver,0};
        changes.siteOptions[site]=1;
        if(!choices.contains(site)){++changes.tracking;return best;}
    }
    ++changes.limited;
    return nullptr;
}
// On a given axis and line, tunnels of the same grade must have
// disjoint closed intervals. Swapping two grades on an entire connected
// component preserves that invariant, even when their directions differ.
struct TunnelRun {
    int axis,line,first,last,grade,minimum;
    bool transit;
    int follows=0,contact=-1;
    TunnelRun(const Asset& a,const Asset& b,int layer,int floor,bool free):
        axis(a.dir%2),line(axis?a.p.y:a.p.x),first(axis?min(a.p.x,b.p.x):min(a.p.y,b.p.y)),
        last(first+distance(a.p,b.p)),grade(layer),minimum(floor),transit(free){}
};
inline vector<int> exchangeLayers(vector<TunnelRun>& runs,const Hardware& hw){
    set<pair<int,int>> pairs;
    for(auto& r:runs)if(r.contact>=0)
        for(int g=r.minimum;g<=r.follows;++g)if(hw.belts[g].span>=r.last-r.first)pairs.emplace(g,r.grade);
    vector<int> changed,order;
    for(auto [low,high]:pairs){
        order.clear();
        for(int i=0;i<int(runs.size());++i)if(runs[i].grade==low||runs[i].grade==high)order.push_back(i);
        ranges::sort(order,{},[&](int i){auto& r=runs[i];return tuple{r.axis,r.line,r.first,i};});
        for(size_t i=0,j;i<order.size();i=j){
            auto& start=runs[order[i]];
            int end=start.last,balance=0,witness=-1;
            bool valid=true;
            for(j=i;j<order.size();++j){
                auto& r=runs[order[j]];
                if(r.axis!=start.axis||r.line!=start.line||r.first>end)break;
                end=max(end,r.last);
                int next=r.grade==low?high:low;
                // Accelerate only plain transit. Keep locked spans, peak
                // loads, contacts and the reach of both grades intact.
                valid&=next>=r.minimum&&r.last-r.first<=hw.belts[next].span&&(next==low||r.transit);
                balance+=r.grade==high?1:-1;
                if(r.grade==high&&r.contact>=0&&low<=r.follows&&r.follows<high)witness=r.contact;
            }
            if(!valid||witness<0||balance<0||
               (balance>0&&hw.prices.at(hw.belts[low].tunnel)>hw.prices.at(hw.belts[high].tunnel)))continue;
            for(size_t k=i;k<j;++k){
                auto& grade=runs[order[k]].grade;
                grade=grade==low?high:low;
            }
            changed.push_back(witness);
        }
    }
    return changed;
}
inline EquipmentChange sizeEquipment(const Problem& p,FactoryState& s,bool batchInputs=false,
                              const set<string>& expedited={},const SiteChoices& choices={},map<int,string>* originals=nullptr){
    EquipmentChange changes;
    vector<int> demand(s.assets.size());
    // A boundary belt and its loader form one interface. The carrier
    // restoration domain contains only independently replaceable tiles.
    set<int> interfaces;
    map<int,string> original;
    struct Pickup {int arm,belt,receiver;const string* key;};
    vector<Pickup> movingPickups;
    struct Span {int input,output,length,grade;bool transit;};
    vector<Span> spans;
    for(auto& c:s.circuits)if(!c.fluid){
        // The link solver already sized its independent cuts. A serial
        // prefix would price a merge as two copies of the common path.
        if(c.network)continue;
        bool timed=expedited.contains(c.key)&&c.expedited;
        // A faster carrier does not imply a faster or larger hand. Guard
        // thresholds depend on this hand, so retain normal cost sizing.
        bool rapidArm=timed&&(!p.retention.contains(c.key)||p.retention.at(c.key).grower.empty());
        map<Point,double> taps;
        map<Point,int> injections;
        multimap<Point,const Tap*> draws;
        map<Point,int> requiredGrade;
        bool stagedOutput=false;
        double downstream=c.output;
        bool pureInlet=c.input>0&&s.tracks[c.tracks.front()].inletLane<0;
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
            dedicated=t.mate<0&&t.bus<0&&!t.ordered&&ranges::all_of(t.taps,[&](auto& u){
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
                if(u.machine>=0&&u.relay<0&&u.buffer<0)injections.emplace(u.p,u.machine);
            }
            if(u.sorted>=0)continue;
            auto& arm=s.assets[u.arm];
            // Coverage and stroke are now known. A replacement has to clear
            // the peak load on this belt and preserve the exact pickup/drop.
            const auto& track=s.tracks[id];
            if(u.amount<0&&u.machine>=0&&u.arm>=0&&track.mate<0&&arm.pickup(p.hw)==u.p)
                draws.emplace(u.p,&u);
            int tier=u.routedTier?min(u.routedTier,c.tier):c.tier;
            bool align=dedicated&&(!timed||!p.perish.contains(c.key))&&
                       (intakes.size()==1||intakes.at(u.machine)>1)&&!track.intakeOrder&&!p.hw.at(arm.name).full;
            int lot=align?intakeStack(p,s,track,u,tier,p.hw.at(arm.name)):0;
            if(u.buffer<0&&u.machine>=0&&track.mate<0&&track.bus<0&&!track.ordered&&!p.hw.at(arm.name).full&&
               (rapidArm||(u.relay<0&&u.across<0&&!track.intakeOrder))){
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
                    if(a.full||arm.stroke.on(old,a,arm.dir)!=arm.stroke||
                       arm.stack>a.hand||(controlled&&a.wire<old.wire)||
                       (module.filtered.contains(c.key)&&!a.filters))continue;
                    if(!rapidArm&&pair{!clears(a),a.cost()}>=pair{!clears(*best),best->cost()})continue;
                    double rate=p.hw.movingRate(a,c.key,tier,c.input&&u.amount<0,arm.stack,0.,arm.stroke.swings(a));
                    if(rate+eps<peak)continue;
                    // A cheaper arm has to carry a feasible recipe-aligned
                    // lot at this tap before it can replace the current arm.
                    int batch=align?intakeStack(p,s,track,u,tier,a):0;
                    if(lot&&!batch)continue;
                    if(!rapidArm||arm.stroke.swings(a)>arm.stroke.swings(*best)||
                       (arm.stroke.swings(a)==arm.stroke.swings(*best)&&a.cost()<best->cost())){
                        best=&a;lot=batch;
                    }
                }
                if(best!=&old){
                    original.try_emplace(u.arm,old.name);
                    arm.name=best->name;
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
                bool intake=c.input>0&&s.tracks[id].mate<0&&s.tracks[id].bus<0&&u.amount<0;
                if(u.relay>=0){
                    grade=tier;
                    stagedOutput|=u.amount>0;
                }
                double peak=peakRate(p,s,u);
                grade=max(grade,arm.requiredGrade(p.hw,c.key,peak,intake,tier));
                if(track.mate>=0){
                    auto& peer=s.tracks.at(track.mate);
                    auto tap=ranges::find(peer.taps,u.arm,&Tap::arm);
                    if(tap!=peer.taps.end()){
                        double other=peakRate(p,s,*tap);
                        while(grade<tier&&arm.sharedLoad(p.hw,c.key,peak,peer.key,other,grade)>1+eps)++grade;
                    }
                }
            }
        }
        // Keep headroom at every drop. A separate final belt can release
        // batches at a constant rate when its lane exactly matches the
        // deterministic row at full speed. Never narrow the merge itself.
        int portTier=c.tier;
        if(!timed&&exporting&&!c.opposedOutput&&c.outletPeer<0&&c.tracks.size()==1&&!c.path.empty()){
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
            int margin=0;
            for(int i=0;i<int(path.size());i++){
                int id=path[i];auto& a=s.assets[id];
                if(a.branchSide){cut.demand-=taps.at(a.p);margin=0;continue;}
                if(tail.mate>=0&&tail.inletLane<0&&a.p==tail.feed+delta[tail.entry])single=true;
                auto stop=taps.find(a.p);
                // On an ending tile the load can stop and wait for the
                // hand. Free-running contacts also compete with a successor.
                if(stop!=taps.end()&&(i+1<int(path.size())||through)){
                    auto [begin,end]=draws.equal_range(a.p);
                    for(;begin!=end;++begin){
                        auto& tap=*begin->second;
                        movingPickups.push_back({tap.arm,id,tap.machine,&c.key});
                    }
                }
                double change=stop==taps.end()?0.:stop->second;
                // A deposit loads its own tile. A withdrawal frees capacity
                // only beyond that tile. Until the last parallel pickup a
                // machine may still need its entire share on the belt.
                if(change<0)cut.supply-=change;
                int grade=c.laneSupply?p.hw.tier(c.key,laneLoads.at(a.p)):cut.grade(p,c,!single);
                if(stop!=taps.end())margin=0;
                if(change<0&&single&&!through&&!stagedOutput&&!c.opposedOutput&&!timed&&
                   cut.demand>cut.supply+eps&&injections.contains(a.p)){
                    double load=c.laneSupply?laneLoads.at(a.p):cut.supply;
                    int target=mergeGrade(p.hw,c.key,load,-change,grade,c.tier);
                    if(target>grade){
                        // A single faster tile followed by the same bottleneck
                        // cannot supply the extra service. Retain it through
                        // the whole segment to the next deposit, or not at all.
                        int j=i;
                        while(j<int(path.size())){
                            auto& tile=s.assets[path[j]];
                            if(j>i&&taps.contains(tile.p))break;
                            if(tile.branchSide||beltGrade(p,tile)<target)break;
                            ++j;
                        }
                        if(j>i&&j<int(path.size())&&injections.contains(s.assets[path[j]].p)){
                            SiteKey site{"merge:"+c.key,injections.at(a.p),0};
                            changes.siteOptions[site]=1;
                            if(!choices.contains(site)){margin=target;++changes.merges;}
                        }
                    }
                }
                grade=max(grade,margin);
                if(change>0)cut.demand-=change;
                // Reserve the installed inlet speed all the way to the next site.
                // A slower belt just after a chest backs a whole grab
                // up onto the drop tile and stalls both parallel arms.
                bool boundary=(c.input||c.output)&&a.p==c.boundary;
                if(boundary&&originals)interfaces.insert(id);
                if(through||stagedOutput||c.opposedOutput||boundary)grade=portTier;
                if(c.outletPeer>=0&&i+2>=int(path.size()))grade=c.tier;
                if(auto it=requiredGrade.find(a.p);it!=requiredGrade.end())grade=max(grade,it->second);
                if(timed)grade=max(grade,c.tier);
                demand[id]=max(demand[id],grade);
                // Both lane demands contribute to demand[id], but there is
                // only one physical span to reserve and to price.
                if(a.kind==1&&c.inletOwner<0){
                    int out=path.at(i+1);
                    auto& b=s.assets.at(out);
                    bool transit=!through&&!timed&&!stagedOutput&&!c.opposedOutput&&
                        !taps.contains(a.p)&&!taps.contains(b.p)&&
                        (!(c.input||c.output)||(a.p!=c.boundary&&b.p!=c.boundary));
                    spans.push_back({id,out,distance(a.p,b.p),beltGrade(p,a),transit});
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
            if(originals&&!interfaces.contains(i))originals->emplace(i,a.name);
            a.name=p.hw.belts[demand[i]].name;
            ++changes.belts;
            changes.record(p.hw,p.hw.belts[tier].name,a.name);
        }
    }

    // Shorter tunnels may use a lower grade only if their whole axis/layer
    // span is free. Visit the lowest layers first to account for every pair.
    stable_sort(spans.begin(),spans.end(),[](auto a,auto b){return a.grade<b.grade;});
    set<tuple<int,int,Point>> occupied;
    vector<TunnelRun> runs;
    vector<int> endpoint(s.assets.size(),-1);
    auto fixedTunnel=[&](int id,int out,int length){
        auto& a=s.assets[id];
        int grade=beltGrade(p,a);
        runs.emplace_back(a,s.assets[out],grade,grade,false);
        for(int k=0;k<=length;++k)occupied.emplace(grade,a.dir%2,a.p+delta[a.dir]*k);
    };
    s.collection.tunnels(s.assets,fixedTunnel);
    if(s.installed){
        set<int> registered;
        for(auto& [_,pass]:s.installed->passages)for(auto& edge:pass.segments){
            auto& a=s.assets.at(edge.from);
            if(a.kind==1&&registered.insert(edge.from).second)
                fixedTunnel(edge.from,edge.to,distance(a.p,s.assets.at(edge.to).p));
        }
    }
    for(auto span:spans){
        auto& a=s.assets[span.input];
        auto& b=s.assets[span.output];
        int minimum=max(demand[span.input],demand[span.output]);
        int grade=min(span.grade,minimum);
        auto resource=[&](int j){return tuple{grade,a.dir%2,a.p+delta[a.dir]*j};};
        for(;grade<span.grade;grade++){
            if(span.length>p.hw.belts[grade].span)continue;
            int j=0;
            while(j<=span.length&&!occupied.contains(resource(j)))++j;
            if(j>span.length)break;
        }
        for(int j=0;j<=span.length;j++)
            require(occupied.insert(resource(j)).second,"overlapping underground span");
        endpoint[span.input]=endpoint[span.output]=int(runs.size());
        runs.emplace_back(a,b,grade,minimum,span.transit);
    }
    // First try to resolve the motion deficit without a more expensive
    // arm. Slot 1 replays the original layers, independently of slot 0
    // which selects the hand at the resulting belt speed.
    auto layerSite=[](const Pickup& u){return SiteKey{"pickup:"+*u.key,u.receiver,1};};
    for(int i=0;i<int(movingPickups.size());++i){
        auto& u=movingPickups[i];
        if(endpoint[u.belt]<0)continue;
        auto& r=runs[endpoint[u.belt]];
        if(choices.contains(layerSite(u))){r.minimum=r.grade;continue;}
        auto& arm=s.assets[u.arm];
        auto& a=p.hw.at(arm.name);
        for(int g=r.grade;g>=r.minimum;--g){
            if(!pickupMotion(p.hw,arm,s.assets[u.belt],g).fits(a.rotation,a.extension))continue;
            if(g<r.grade&&g>r.follows){r.follows=g;r.contact=i;}
            break;
        }
    }
    for(int i:exchangeLayers(runs,p.hw))changes.siteOptions[layerSite(movingPickups[i])]=1;
    for(auto span:spans){
        int grade=runs[endpoint[span.input]].grade;
        if(grade!=span.grade){
            auto& a=s.assets[span.input];
            auto& b=s.assets[span.output];
            if(originals){
                originals->emplace(span.input,a.name);
                originals->emplace(span.output,b.name);
            }
            a.name=b.name=p.hw.belts[grade].tunnel;
            ++changes.pairs;
            changes.record(p.hw,p.hw.belts[span.grade].tunnel,a.name,2);
        }
    }
    for(auto& u:movingPickups){
        auto& arm=s.assets[u.arm];
        if(auto best=trackingChoice(p.hw,arm,s.assets[u.belt],*u.key,changes,u.receiver,choices)){
            original.try_emplace(u.arm,arm.name);
            arm.name=best->name;
        }
    }
    for(auto& [id,name]:original)if(name!=s.assets[id].name){
        if(originals)originals->emplace(id,name);
        changes.record(p.hw,name,s.assets[id].name);
        ++changes.arms;
    }
    return changes;
}
}
