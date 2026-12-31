#pragma once
#include "search/state.hpp"
#include "placement/transport.hpp"
#include "routing/lanes.hpp"
#include "routing/supply_order.hpp"
#include "routing/supply_groups.hpp"
#include "routing/supply_plan.hpp"
#include "routing/service.hpp"
#include "routing/topology.hpp"
#include "routing/transfer.hpp"
#include <deque>
namespace physical {
// A reserve has distinct inlet, return, seed, local and dispatch circuits.
// Only material already released towards ordinary users can compete.
inline bool releasedSupply(const FactoryState& s,const Circuit& c){
    return ranges::any_of(c.tracks,[&](int i){return s.tracks[i].port==retention::Port::internal;});
}
inline void bindDestinations(const Problem& p,FactoryState& s,const fcc::logistics::Transport* current=nullptr){
    if(p.destinations.split.empty())return;
    optional<fcc::logistics::Transport> partial;
    if(!current){
        set<string> keys;
        for(auto& [_,outputs]:p.destinations.split)
            for(auto& [key,goals]:outputs.via)keys.insert(key);
        current=&partial.emplace(supplyTopology(p,s,keys));
    }
    // Only products whose declared destinations can narrow need a trace.
    // The allocation ledger is one possible matching, not reachability.
    fcc::sharing::Destinations::Links links;
    current->trace([&](const auto& source){
        if(source.machine<0)return false;
        auto it=p.destinations.split.find(p.owner.at(source.machine));
        return it!=p.destinations.split.end()&&it->second.via.contains(p.production.materials[source.material].key);
    },[&](const auto& source,const auto& sink){
        if(sink.machine>=0||p.production.ports.at(sink.port).role==fcc::production::Role::Delivery)
            links[source.machine][p.production.materials[source.material].key].insert(
                sink.machine>=0?sink.machine:fcc::sharing::Destinations::outlet);
    });
    s.destinations=p.destinations.refine(p.owner,links);
}
inline SupplyPlan withdrawalPlan(const Problem& p,const FactoryState& s,const Circuit& c,
                                 fcc::sharing::Passage* graph=nullptr){
    SupplyPlan plan;
    auto spec=p.feeds.find(c.key);
    if(spec==p.feeds.end()||c.fluid||(p.retention.contains(c.key)&&!releasedSupply(s,c)))return plan;
    if(c.input>0)plan.sources.push_back({-1,-1,-1,c.input});
    if(c.output>0)plan.add({c.key},{-1,-1,-1,-1,c.output,c.output});
    fcc::sharing::SupplyCuts cuts;
    map<Point,int> site;
    if(graph){
        for(int id:c.path)site.emplace(s.assets.at(id).p,id);
        for(auto& edge:s.installed->passages.at(c.key).segments)
            graph->connect(edge.from,edge.to,edge.rate);
        for(int id:c.tracks)for(auto& t:s.tracks[id].taps)
            if(t.amount>0)graph->inject(site.at(t.p),t.arm);
        graph->propagate(c.path);
    }
    for(int id:c.tracks){
        auto& t=s.tracks[id];
        for(auto& tap:t.taps)if(tap.amount<0){
            Withdrawal w{tap.machine,t.group,id,tap.arm,-tap.amount,peakRate(p,s,tap)};
            if(tap.chest>=0){
                w.peak=s.assets.at(tap.arm).armRate(p.hw,c.key);
                plan.add({c.key},w);
            }else if(tap.machine>=0){
                auto goal=spec->second.find(p.owner.at(tap.machine));
                if(goal!=spec->second.end()){
                    auto q=s.serving(tap.machine,goal->second);
                    plan.add(graph?graph->claim(q,site.at(tap.p),w.rate,p.signalMode=="strong"):cuts.draw(q),w);
                }
                else plan.total+=w.rate;
            }else plan.total+=w.rate;
        }else if(tap.amount>0){
            if(!c.network&&p.signalMode=="strong"&&!p.retention.contains(c.key))cuts.inject();
            plan.sources.push_back({tap.machine,id,tap.arm,tap.amount});
        }
    }
    if(graph)graph->attribute(c.path,graph->obligations);
    return plan;
}
inline SupplyPlan::Regions takeoffs(const Circuit& c){
    vector<vector<int>> leaves;
    // The onward stream is not part of the declared local demand.
    if(!c.through)for(auto& b:c.branches)leaves.push_back(c.stations(b));
    return leaves;
}
inline bool equalTakeoffs(const Problem& p,const FactoryState& s,const Circuit& c){
    if(c.branches.empty()||c.through||!withdrawalPlan(p,s,c).equalCuts(c.tracks,takeoffs(c)))return false;
    if(c.itinerary.empty())return true;
    for(auto& peer:s.circuits)if(peer.peerTrack==c.tracks.back())
        return withdrawalPlan(p,s,peer).equalCuts(peer.tracks,takeoffs(peer));
    return false;
}
inline Distribution allocation(const SupplyPlan& plan,const Circuit& c,const string& mode){
    return plan.control(c.tracks,takeoffs(c),mode);
}
// A shared source is a physical inventory, not a recipe. Different
// histories inside one controlled circuit are handled by its allocation
// policy. Independent outlets cannot borrow that policy from one another.
// Check AFTER bindDestinations has refined the end customers.
inline void checkInventorySharing(const Problem& p,const FactoryState& s){
    if(p.feeds.empty())return;
    using Source=pair<string,int>;
    bool strict=p.signalMode=="strong";
    // A circuit can contain disjoint legs, or two injections downstream
    // of the same fork. A common circuit id does not control either draw.
    // Compare the shares of reachable service obligations per release point.
    set<Source> first;
    bool shared=false;
    for(auto& c:s.circuits){
        if(c.fluid||!p.feeds.contains(c.key)||(!strict&&!p.competingDraw(c.key)))continue;
        for(int id:c.tracks)for(auto& t:s.tracks[id].taps)if(t.machine>=0&&t.amount>0)
            shared|=!first.emplace(c.key,t.machine).second;
    }
    if(!shared&&(!strict||s.direct.empty()))return;
    map<Source,fcc::sharing::Entitlement> goals;
    for(auto& c:s.circuits){
        if(c.fluid||!p.feeds.contains(c.key)||(!strict&&!p.competingDraw(c.key)))continue;
        auto plan=withdrawalPlan(p,s,c);
        fcc::sharing::Passage::Shares loads;
        for(auto& [goal,group]:plan.demands)for(auto& w:group.withdrawals)
            loads[c.network?w.station:0].add(goal,w.rate);
        if(c.network){
            fcc::sharing::Passage graph;
            auto& net=*s.network;
            for(size_t j=0;j<net.plan.links.size();++j){
                auto leg=net.streams[j].find(c.key);
                if(leg==net.streams[j].end())continue;
                auto& arc=net.plan.links[j];
                graph.connect(arc.from,arc.to,leg->second.rate);
            }
            graph.attribute(net.order,loads);
        }
        for(auto& src:plan.sources)if(src.machine>=0){
            auto reached=loads[c.network?src.station:0];
            auto [it,fresh]=goals.try_emplace({c.key,src.machine},move(reached));
            if(!fresh&&!it->second.equivalent(reached))
                throw Blocked(Conflict::Controls,"shared inventory bypasses pickup control",-1,c.key);
        }
    }
    if(!strict)return;
    for(auto& hand:s.direct){
        auto& f=hand.flow;
        auto users=p.feeds.find(f.key);
        if(users==p.feeds.end())continue;
        auto use=users->second.find(p.owner.at(f.to));
        if(use==users->second.end())continue;
        auto& targets=goals[{f.key,f.from}];
        targets.add(s.serving(f.to,use->second),f.rate);
        if(targets.rates.size()>1){
            Blocked clash(Conflict::Controls,"shared output bypasses pickup control",-1,f.key);
            clash.release=f.to;
            clash.directSource=f.from;
            throw clash;
        }
    }
}
struct ProductionView {
    const Problem& problem;
    const FactoryState& state;
};
struct Balance {
    int version;
    vector<Shipment> shipments;
    double residual=0,peak=0;
};
// A loader alone can feed both lanes. With an on-belt producer, its
// insertion side must also carry the outstanding upstream material.
inline bool sharedInlet(const FactoryState& s,const Circuit& c){
    return c.input>0&&!c.fluid&&ranges::any_of(c.tracks,[&](int id){return s.tracks[id].rate()>0;});
}
// Upper bound on what can traverse a cut. Production upstream and
// consumption downstream are independent ceilings. Preserve a whole lane
// when its withdrawal order is unknown, up to the original inlet load.
struct BeltCut {
    double supply,demand;
    int grade(const Problem& p,const Circuit& c,bool twoLanes)const{
        double lane=min(supply,demand);
        if(twoLanes)lane=min(lane,c.input*.5);
        return min(c.tier,p.hw.tier(c.key,lane));
    }
};
// Conditional envelope for an internal serial belt. Each station serves
// its planned rate plus [0, spare]. At the cut, extra flow must be both
// produced on the left and absorbed on the right. This does not bound
// transients when a consumer stalls, so retain the independent peak design.
struct ServiceCut {
    double flow=0,extraSupply=0,extraDraw=0;
    void pass(double signedRate,double peak){
        flow+=signedRate;
        double spare=max(0.,peak-abs(signedRate));
        if(signedRate>0)extraSupply+=spare;
        else extraDraw-=spare;
    }
    double upper()const{return max(0.,flow)+max(0.,min(extraSupply,extraDraw));}
};
// Lane identities survive turns and paired underground mouths. A pickup may
// take either side. Past it neither lane can exceed its previous load or
// the remaining combined flow. Only use this envelope on deposits followed
// by withdrawals, never across a mixed belt, side feed or splitter.
inline void addDeposit(double (&side)[2],const Hardware& hw,const FactoryState& s,const Tap& tap,int dir){
    if(tap.sorted>=0){
        auto& feed=s.assets.at(tap.sorted);
        auto travel=delta[dir],approach=delta[feed.dir];
        int cross=travel.x*approach.y-travel.y*approach.x;
        if(cross>=0)side[0]+=tap.amount;
        if(cross<=0)side[1]+=tap.amount;
        return;
    }
    auto& arm=s.assets.at(tap.arm);
    Point drop=arm.stroke.displacement(hw.at(arm.name),arm.dir);
    Point step=delta[dir];
    int cross=step.x*drop.y-step.y*drop.x;
    // An axial drop can land on either lane. Bound both possible loads,
    // while the combined material balance counts the item only once.
    if(cross<=0)side[0]+=tap.amount;
    if(cross>=0)side[1]+=tap.amount;
}
struct LaneSupply {
    double side[2]{},remaining=0,peak=0;
    bool draining=false;
    double pass(const Hardware& hw,const FactoryState& s,const Tap& u,int dir){
        double before=max(side[0],side[1]);
        if(u.amount>0){
            if(draining)throw Blocked("interleaved lane supply");
            addDeposit(side,hw,s,u,dir);
        }else draining=true;
        remaining+=u.amount;
        if(remaining< -eps)throw Blocked("unsupplied lane");
        for(double& q:side)q=min(q,max(0.,remaining));
        double required=max({before,side[0],side[1]});
        peak=max(peak,required);
        return required;
    }
};
inline map<Point,double> installedLaneLoads(const Problem& p,const FactoryState& s,const Circuit& c){
    map<Point,const Tap*> ports;
    for(int id:c.tracks)for(auto& u:s.tracks.at(id).taps)
        require(ports.emplace(u.p,&u).second,"duplicate lane tap");
    map<Point,double> loads;
    LaneSupply lane;
    for(int id:c.path){
        auto& a=s.assets.at(id);
        auto it=ports.find(a.p);
        if(it==ports.end())loads[a.p]=max(lane.side[0],lane.side[1]);
        else{
            loads[a.p]=lane.pass(p.hw,s,*it->second,a.dir);
            ports.erase(it);
        }
    }
    require(ports.empty()&&abs(lane.remaining-c.output)<=eps,"missing lane tap");
    if(lane.peak>p.hw.capacity(c.key,c.tier)+eps)throw Blocked(Conflict::Capacity,"deposit lane capacity",-1,c.key);
    return loads;
}
inline Balance solve_static(ProductionView v){
    const auto& [p,s]=v;
    checkInventorySharing(p,s);
    Balance result{s.version,{}};
    auto boundary=p.boundary;
    // Relay stock is not external supply or delivery. Carry its producer
    // identities across the storage cut for the independent shipment audit.
    map<pair<string,int>,deque<pair<int,double>>> stock;
    vector<map<string,double>> required(s.machines.size());
    vector<bool> seen(s.tracks.size());
    vector<map<string,double>> returns(s.machines.size());
    for(auto& m:p.modules){
        double total=0;
        for(int i=m.first;i<m.first+m.count;++i){
            double q=s.machines.at(i).load;
            if(!fcc::rates::atMost(q,s.machines[i].capacity(m)))throw Blocked("machine capacity "+m.key);
            total+=q;
            for(auto& pin:m.pins)if(!pin.fluid)required[i][pin.key]+=pin.amount*q;
            for(auto& [k,amount]:m.draw)returns[i][k]=amount*q;
        }
        require(abs(total-m.crafts)<=eps,"module load "+m.key);
    }
    for(const auto& drop:s.deposits){
        auto& key=s.assets.at(drop.chest).net;
        require(drop.amount>0,"invalid delivery to chest");
        if(drop.amount>s.assets.at(drop.arm).armRate(p.hw,key)+eps)
            throw Blocked(Conflict::Capacity,"chest inserter capacity",-1,key);
        required.at(drop.machine).at(key)-=drop.amount;
        result.shipments.push_back({key,drop.machine,-1,drop.amount});
        boundary.at(key)+=drop.amount;
    }
    for(const auto& link:s.direct){
        auto& f=link.flow;
        require(f.from!=f.to&&f.rate>0,"invalid direct flow");
        if(f.rate>s.assets.at(link.arm).armRate(p.hw)+eps)
            throw Blocked(Conflict::Capacity,"direct inserter capacity",-1,f.key);
        required.at(f.from).at(f.key)-=f.rate;
        required.at(f.to).at(f.key)+=f.rate;
        result.shipments.push_back(f);
    }
    for(auto& c:s.circuits){
        boundary.at(c.key)-=c.input-c.output;
        if(c.network){
            auto& net=*s.network;
            for(int id:c.tracks){
                auto& t=s.tracks.at(id);
                require(!seen[id]&&t.key==c.key,"duplicate network station");
                seen[id]=true;
                auto& node=net.nodes.at(id);
                result.peak=max(result.peak,node.items.at(c.key).rate/p.hw.capacity(c.key,t.tier));
                for(auto& tap:t.taps){
                    auto& arm=s.assets.at(tap.arm);
                    double need=s.machines.at(tap.machine).hits>=0?peakRate(p,s,tap):abs(tap.amount);
                    if(arm.movingRate(p.hw,c.key,t.tier,false)+eps<need)
                        throw Blocked(Conflict::Capacity,"network arm capacity",t.group,c.key);
                    required.at(tap.machine).at(t.key)-=tap.amount;
                    if(tap.amount<0&&p.module(tap.machine).draw.contains(t.key))
                        returns.at(tap.machine).at(t.key)+=tap.amount;
                }
            }
            auto& witness=net.shipments.at(c.key);
            result.shipments.insert(result.shipments.end(),witness.begin(),witness.end());
            continue;
        }
        double cap=p.hw.capacity(c.key,c.tier,(c.input>0&&!sharedInlet(s,c)&&s.tracks[c.tracks.front()].inletLane<0)||c.opposedOutput||c.laneSupply);
        LaneSupply lanes;
        if(c.fluid){
            // A connected pipe is a shared volume. The ordering used by the
            // balance ledger does not define serial cuts as it does on a belt.
            double rate=max(c.input,c.output)/c.mouths(p.hw);
            if(rate>p.hw.boundaryRate()+eps)throw Blocked(Conflict::Capacity,"fluid port capacity",-1,c.key);
            result.peak=max(result.peak,rate/p.hw.boundaryRate());
            // A tap can serve a series of connected machines. The installed
            // boxes and pipes determine their flows at physical review.
            double net=c.input-c.output;
            for(int id:c.tracks){
                auto& t=s.tracks.at(id);
                require(!seen[id]&&t.key==c.key&&t.dir<0,"invalid fluid header");
                seen[id]=true;
                net+=t.rate();
            }
            result.residual=max(result.residual,abs(net));
            continue;
        }
        double level=0;
        deque<pair<int,double>> sources;
        auto apply=[&](int i,double rate,int group,int box=-1){
            bool buffered=box>=0;
            level+=rate;
            if(!c.fluid&&level>cap+eps)throw Blocked(Conflict::Capacity,"lane capacity",group,c.key);
            if(c.through&&level>c.input+eps)throw Blocked(Conflict::Capacity,"through belt capacity",group,c.key);
            if(level< -eps)throw Blocked("unsupplied consumer",group,c.key);
            if(!c.fluid)result.peak=max(result.peak,level/cap);
            if(buffered&&rate>0){
                auto& stored=stock[{c.key,s.pool(box)}];
                while(rate>1.e-10&&!stored.empty()){
                    auto& [from,remaining]=stored.front();
                    double q=min(rate,remaining);
                    sources.emplace_back(from,q);
                    rate-=q;remaining-=q;
                    if(remaining<1.e-10)stored.pop_front();
                }
                require(rate<=eps,"storage withdrawal exceeds deposits "+c.key);
                return;
            }
            if(rate>0)sources.emplace_back(i,rate);
            while(rate< -1e-10&&!sources.empty()){
                auto& [from,remaining]=sources.front();
                double q=min(-rate,remaining);
                if(buffered)stock[{c.key,s.pool(box)}].emplace_back(from,q);
                else result.shipments.push_back({c.key,from,i,q});
                rate+=q;remaining-=q;
                if(remaining<1e-10)sources.pop_front();
            }
        };
        apply(-1,c.input,-1);
        for(int id:c.tracks){
            const auto& t=s.tracks.at(id);
            require(!seen[id]&&t.key==c.key,"duplicate or mismatched track");
            seen[id]=true;
            // A loader supplies two lanes up to the T. After the join this
            // material owns only one lane, at the grade of the shared belt.
            if(t.mate>=0){
                cap=p.hw.capacity(c.key,t.tier);
                if(level>cap+eps)throw Blocked(Conflict::Capacity,"mixed lane capacity",t.group,c.key);
                result.peak=max(result.peak,level/cap);
            }
            if(t.ordered){
                require(!c.fluid&&t.taps.size()==2&&t.taps[0].amount>0&&t.taps[1].amount<0&&
                        t.taps[0].machine==t.taps[1].machine&&
                        t.taps[0].p+delta[t.dir]==t.taps[1].p,"invalid catalyst circuit");
                returns.at(t.taps[0].machine).at(t.key)+=t.taps[1].amount;
            }
            for(auto& tap:t.taps){
                if(c.laneSupply&&lanes.pass(p.hw,s,tap,t.dir)>p.hw.capacity(c.key,c.tier)+eps)
                    throw Blocked(Conflict::Capacity,"deposit lane capacity",t.group,c.key);
                if(tap.sorted>=0){
                    auto& outlet=s.collection.outlets.at(tap.sorted);
                    require(tap.machine<0&&tap.arm<0&&tap.amount>0&&outlet.key.item==t.key,"invalid sorted supply");
                    double total=0;
                    for(auto [machine,q]:outlet.producers){
                        required.at(machine).at(t.key)-=q;
                        apply(machine,q,t.group);
                        total+=q;
                    }
                    require(abs(total-tap.amount)<=eps,"incomplete collector flow");
                    continue;
                }
                if(!c.fluid){
                    auto& arm=s.assets.at(tap.arm);
                    double armRate=arm.movingRate(p.hw,t.key,t.tier,c.input>0&&t.mate<0&&t.bus<0&&tap.amount<0);
                    double needed=tap.machine>=0&&s.machines.at(tap.machine).hits>=0?peakRate(p,s,tap):abs(tap.amount);
                    if(needed>armRate+eps)throw Blocked(Conflict::Capacity,"inserter capacity",t.group,t.key);
                }
                if(tap.chest>=0)boundary.at(t.key)-=tap.amount;
                else if(tap.buffer<0){
                    required.at(tap.machine).at(t.key)-=tap.amount;
                    if(!t.ordered&&tap.amount<0&&p.module(tap.machine).draw.contains(t.key))
                        returns.at(tap.machine).at(t.key)+=tap.amount;
                }
                apply(tap.machine,tap.amount,t.group,tap.buffer);
            }
        }
        apply(-1,-c.output,-1);
        result.residual=max(result.residual,abs(level));
    }
    for(auto& [k,items]:stock)for(auto [_,q]:items)result.residual=max(result.residual,abs(q));
    for(auto& r:returns)for(auto& [_,q]:r)result.residual=max(result.residual,abs(q));
    for(auto& r:required)for(auto& [_,q]:r)result.residual=max(result.residual,abs(q));
    for(auto& [_,q]:boundary)result.residual=max(result.residual,abs(q));
    require(result.residual<=eps&&ranges::all_of(seen,[](bool b){return b;}),"material imbalance");
    return result;
}

// A downstream subset can draw more than its mean share, up to installed
// speed or the whole recipe's planned consumption. Count that recipe once.
struct Withdrawals {
    const Problem& p;
    const FactoryState& s;
    map<int,double> planned;
    int row(const Tap& u)const{return u.machine<0?-1:p.owner.at(u.machine);}
    Withdrawals(const Problem& problem,const FactoryState& state,const vector<int>& sinks):p(problem),s(state){
        for(int id:sinks)for(auto& u:s.tracks[id].taps)if(u.amount<0)planned[row(u)]-=u.amount;
    }
    SupplyStop station(int id,bool source)const{
        auto& t=s.tracks[id];
        SupplyStop stop;
        stop.source=source;
        stop.terminal=t.mate>=0;
        for(auto& u:t.taps){
            stop.tap(u.amount);
            if(!source&&u.amount<0)stop.peaks[row(u)]+=peakRate(p,s,u);
        }
        return stop;
    }
    double add(const SupplyStop& stop,map<int,double>& installed)const{
        double extra=0;
        for(auto [key,peak]:stop.peaks){
            auto& before=installed[key];
            double after=min(planned.at(key),before+peak);
            extra+=after-before;before=after;
        }
        return extra;
    }
};
// On long lines compare bounded orders. Each such DP considers all
// capacity-feasible interleavings of its two sequences.
inline SupplyOrder orderedSupply(const FactoryState& s,const Withdrawals& demand,
                          const vector<int>& a,const vector<int>& b,double cap,double inlet){
    int n=int(a.size()),m=int(b.size());
    vector<double> supply(n+1),use(m+1);
    supply[0]=inlet;
    auto& t=s.tracks;
    vector<SupplyStop> from,to;
    for(int id:a)from.push_back(demand.station(id,true));
    for(int id:b)to.push_back(demand.station(id,false));
    for(int i=0;i<n;i++)supply[i+1]=supply[i]+from[i].amount;
    for(int j=0;j<m;j++)use[j+1]=use[j]-to[j].amount;
    vector<double> suffix(m+1);
    map<int,double> installed;
    for(int j=m-1;j>=0;--j)suffix[j]=suffix[j+1]+demand.add(to[j],installed);
    struct Cell{int cost=100000000,prev=-1;};
    vector<array<Cell,2>> dp((n+1)*(m+1));
    const int stride=m+1;
    auto at=[&](int i,int j,int side)->Cell&{return dp.at(i*stride+j).at(side);};
    at(0,0,0).cost=0;
    for(int i=0;i<=n;++i)for(int j=0;j<=m;++j)for(int side:{0,1}){
        int cost=at(i,j,side).cost;
        if(cost>=100000000)continue;
        for(int k:{0,1}){
            int u=i+(k==0),v=j+(k==1);
            if(u>n||v>m)continue;
            auto& stop=k?to[j]:from[i];
            if(!stop.fits(supply[i]-use[j],cap,eps,u+v==n+m))continue;
            // After the final injection an early consumer can starve
            // every remaining station even though the mean fits the lane.
            if(u==n&&supply[n]-use[m]+suffix[v]>cap+eps)continue;
            int d=0;
            if(i+j)d=distance(t[side?b[j-1]:a[i-1]].end(),t[k?b[j]:a[i]].start());
            // Prefer a positive reserve on internal cuts. A nearly empty cut
            // strands consumers when upstream machines overdraw by one batch.
            if(k==1&&u<n)d+=int(120./(1.+supply[u]-use[v]));
            // The dual constraint at an injection is free belt space. A
            // permanently full lane blocks upstream output between swings.
            if(k==0&&i&&v<m)d+=int(120./(1.+cap-supply[u]+use[v]));
            if(cost+d<at(u,v,k).cost)at(u,v,k)={cost+d,side};
        }
    }
    int last=supply.back()>use.back()+eps&&at(n,m,0).cost<at(n,m,1).cost?0:1;
    if(at(n,m,last).prev<0)return {};
    SupplyOrder result;
    result.cost=at(n,m,last).cost;
    for(int side=last;n+m;){
        int prev=at(n,m,side).prev;
        result.tracks.push_back(side?b[--m]:a[--n]);side=prev;
    }
    ranges::reverse(result.tracks);
    return result;
}

// A zero net flow permits an independent circuit only if the split does
// not share a machine inventory across the two controlled regions. Within
// each region the installed belt order still determines pickup controls.
inline bool separateInventories(const FactoryState& s,const vector<int>& a,const vector<int>& b){
    set<int> machines;
    for(int i:a)for(auto& tap:s.tracks[i].taps){
        if(tap.machine<0)return false;
        machines.insert(tap.machine);
    }
    for(int i:b)for(auto& tap:s.tracks[i].taps)
        if(tap.machine<0||machines.contains(tap.machine))return false;
    return true;
}

// Walk the actual stations in space. A withdrawal can terminate a local
// circuit only when it consumes the last unit in flight. The next region
// then starts with an independent source. Never clone a tap at the cut.
inline vector<vector<int>> localSupply(const Problem& p,const FactoryState& s,const string& key,
                               const vector<int>& src,const vector<int>& dst,double cap){
    vector<int> remaining=src;
    remaining.insert(remaining.end(),dst.begin(),dst.end());
    vector<vector<int>> regions;
    vector<int> supply,use;
    Point last=s.tracks[src.front()].start();
    double level=0;
    while(!remaining.empty()){
        auto pick=remaining.end();
        tuple<int,int,int> best{INT_MAX,INT_MAX,INT_MAX};
        for(auto it=remaining.begin();it!=remaining.end();++it){
            auto& t=s.tracks[*it];
            double q=t.rate(),after=level+q;
            if(after< -eps||after>cap+eps)continue;
            int reach=distance(last,t.start());
            // At equal distance prefer a closed region, then a pickup.
            auto rank=tuple{reach,abs(after)<=eps?0:q<0?1:2,*it};
            if(rank<best){best=rank;pick=it;}
        }
        if(pick==remaining.end())return {};
        int id=*pick;
        remaining.erase(pick);
        auto& t=s.tracks[id];
        bool source=t.rate()>0;
        (source?supply:use).push_back(id);
        last=t.end();level+=t.rate();
        if(abs(level)>eps)continue;
        if(!remaining.empty()&&p.feeds.contains(key)&&
           (!separateInventories(s,supply,remaining)||!separateInventories(s,use,remaining)))continue;
        // Check all prefixes, including the installed peak demand of the
        // final consumers. Independent circuits cannot borrow one another's
        // inventory. An unfinished proposal does not change the factory.
        Withdrawals demand(p,s,use);
        auto plan=orderedSupply(s,demand,supply,use,cap,0);
        if(plan.tracks.empty())return {};
        regions.push_back(move(plan.tracks));
        supply.clear();use.clear();level=0;
    }
    if(!supply.empty()||!use.empty())return {};
    return regions;
}

// Pin the gross quantities once for the whole material. The unordered
// relaxation is only a proposal. An installed order uses each prefix arc.
inline bool projectPaths(const Problem& p,FactoryState& s,const string& key,const SupplyGroups& paths,
                         double cap,bool ordered=true){
    if(p.boundary.at(key)!=0||p.retention.contains(key))return false;
    ContactFlow contacts{p,s,key};
    contacts.directHands();
    auto& transport=contacts.transport;
    if(transport.loads.empty()){
        InventoryUse use;
        if((contacts.contested&&p.competingDraw(key))||!ranges::any_of(paths,[&](auto& path){
            return ranges::any_of(path,[&](int id){return use.repeated(s.tracks.at(id));});
        }))return false;
    }
    for(auto& path:paths){
        int last=ordered?-1:transport.flow.node();
        for(int id:path){
            auto& t=s.tracks.at(id);
            if(t.dir<0||t.mate>=0||t.ordered||t.intakeOrder||t.sortedStart()||t.port!=retention::Port::none)return false;
            for(auto& u:t.taps){
                if(u.machine<0||u.arm<0||u.buffer>=0||u.chest>=0||u.relay>=0||!u.amount)return false;
                if(ordered){
                    int next=transport.flow.node();
                    if(last>=0)transport.flow.link(last,next,cap);
                    last=next;
                }
                if(!contacts.attach(last,u))return false;
            }
        }
    }
    return contacts.assign([](auto&){return true;});
}
inline bool pathFits(const Problem& p,const FactoryState& s,const string& key,const vector<int>& ids){
    double level=0;
    for(int id:ids)for(auto& u:s.tracks[id].taps){
        level+=u.amount;
        if(level< -eps||level>p.hw.lane(key)+eps)return false;
        if(u.arm>=0&&u.machine>=0){
            double q=s.machines[u.machine].hits>=0?peakRate(p,s,u):abs(u.amount);
            if(q>s.assets.at(u.arm).movingRate(p.hw,key,p.hw.count(),false)+eps)return false;
        }
    }
    return abs(level)<=eps;
}

inline vector<int> interleave(const Problem& p,FactoryState& s,const string& key,vector<int> a,vector<int> b,
                       double cap,double inlet,SupplyChoices* choices,const vector<vector<int>>& chains,
                       bool allowProjection=true,bool variable=false){
    // Cheap initial witness only. A catalyst can overflow *inside* a stop
    // even if its net deposit fits. Scheduling reopens the physical orders.
    double level=inlet;
    bool fits=true;
    for(auto& ids:{&a,&b})for(int id:*ids)for(auto& tap:s.tracks[id].taps){
        level+=tap.amount;
        fits&=level>=-eps&&level<=cap+eps;
    }
    if(fits){
        a.insert(a.end(),b.begin(),b.end());
        return a;
    }
    vector<int> ids=a;
    ids.insert(ids.end(),b.begin(),b.end());
    // Replaying a witness cannot depend on rediscovering it under the
    // first page's budget. Membership is derived anew, capacity checked
    // again below on the actual orientation and tier.
    if(s.circuits.size()<chains.size()&&ranges::is_permutation(ids,chains[s.circuits.size()]))
        return chains[s.circuits.size()];
    if(allowProjection&&inlet==0&&projectPaths(p,s,key,{ids},cap))return ids;
    Withdrawals demand(p,s,b);
    StationFacts facts{{},demand.planned,inlet,eps};
    for(size_t i=0;i<ids.size();++i)facts.stops.push_back(demand.station(ids[i],i<a.size()));
    auto* search=choices?choices->capacity:nullptr;
    bool known=search&&search->excludes(facts,cap);
    auto joint=known?optional<SupplyOrder>{SupplyOrder{}}:
        capacityOrder(ids,facts.stops,demand.planned,cap,inlet,eps,[&](int from,int to){
            return distance(s.tracks[from].end(),s.tracks[to].start());
        },ids.size()>exactStops?choices:nullptr);
    SupplyOrder best=joint?move(*joint):SupplyOrder{};
    // For compressed classes a second physical order can have a much
    // shorter route even though it has the same capacity signature.
    if(!joint||(a.size()+b.size()>exactStops&&!best.tracks.empty())){
        auto orders=[&](const vector<int>& group){
            vector<vector<int>> result{group};
            auto sorted=group;
            for(int sign:{1,-1}){
                ranges::stable_sort(sorted,{},[&](int i){return sign*abs(s.tracks[i].rate());});
                if(ranges::find(result,sorted)==result.end())result.push_back(sorted);
            }
            return result;
        };
        auto src=orders(a),dst=orders(b);
        for(auto& from:src)for(auto& to:dst){
            auto order=orderedSupply(s,demand,from,to,cap,inlet);
            if(order.cost<best.cost)swap(order,best);
            if(choices&&!order.tracks.empty()&&order.tracks!=best.tracks)
                choices->orders.push_back(move(order));
        }
    }
    if(!best.tracks.empty())return move(best.tracks);
    if(!joint&&search&&choices->work){
        joint=search->resume(facts,cap,ids,*choices->work);
        if(joint&&!joint->tracks.empty())return move(joint->tracks);
    }
    if(variable&&choices&&chains.empty()){
        // Only this rate vector failed. Keep a structural parent for the
        // order product. plan() must not install it as a physical witness.
        choices->pendingOrders.insert(key);
        return ids;
    }
    if(search&&joint&&!known)search->remember(facts,cap);
    const Track* largest=nullptr;
    for(int id:ids){
        auto& t=s.tracks[id];
        if(t.taps.size()>1&&(!largest||abs(t.rate())>abs(largest->rate())))largest=&t;
    }
    Blocked error(Conflict::Capacity,joint?"no capacity-feasible supply order":"supply order search limit",
                  largest?largest->group:-1,key);
    error.orders=known?Blocked::Orders::KnownConflict:joint?Blocked::Orders::FixedStations:Blocked::Orders::Limited;
    if(joint)error.stations=move(ids);
    throw error;
}
inline int inletDirection(const Problem& p,const string& key,const Track& head){
    if(!p.centralized&&p.repeatAxis<0&&!p.entries.contains(key)&&head.entry>=0&&head.mate<0&&head.bus<0)return head.entry;
    return p.entry(key).dir;
}
// Price contiguous groups of complete withdrawals on this floor. Opening
// another inlet pays for its marker, both mouths and the run to its first
// station. Only the installed and reviewed result enters final selection.
inline vector<int> pricedInlets(const Problem& p,const FactoryState& s,const string& key,const vector<int>& ids){
    auto& hw=p.hw;
    if(ids.size()<2||p.centralized||p.entry(key).through||p.tightInputs.contains(key)||
       p.retention.contains(key)||p.perish.contains(key)||!hw.inletMarker)return {};
    for(int g=1;g<=p.maxTier;++g)if(!hw.channels.belt[g]||!hw.channels.mouth[g])return {};
    struct Row {double rate;int approach,span,gap,grade;};
    vector<Row> rows;
    for(int id:ids){
        auto& t=s.tracks[id];
        if(t.mate>=0||t.ordered||t.separateInlet||t.separateOutlet||t.inletGroup>=0)return {};
        int grade=1;
        for(auto& u:t.taps){
            if(u.amount>=0||u.relay>=0||u.arm<0)return {};
            auto& arm=s.assets.at(u.arm);
            grade=max(grade,arm.requiredGrade(hw,key,peakRate(p,s,u),true,p.maxTier));
        }
        auto a=t.taps.front().p,z=t.taps.back().p;
        int d=inletDirection(p,key,t);
        int approach=distance(s.edge(d,laneAt(a,d)),a);
        int gap=rows.empty()?0:max(0,distance(s.tracks[ids[rows.size()-1]].taps.back().p,a)-1);
        rows.push_back({-t.rate(),max(0,approach-2),distance(a,z)+1,gap,grade});
    }
    int n=int(rows.size());
    using Cost=pair<int64_t,int>;
    vector<Cost> best(n+1,{INT64_MAX,INT_MAX});
    vector<int> next(n);
    best[n]={0,0};
    for(int first=n-1;first>=0;--first){
        double rate=0;
        int grade=1;
        int64_t length=rows[first].approach;
        for(int j=first;j<n;++j){
            auto& row=rows[j];
            rate+=row.rate;
            grade=max({grade,row.grade,hw.tier(key,rate,true)});
            if(grade>p.maxTier)break;
            length+=row.span+(j>first?row.gap:0);
            if(best[j+1].first==INT64_MAX)continue;
            Cost cost{best[j+1].first+hw.inletMarker+2LL*hw.channels.mouth[grade]+length*hw.channels.belt[grade],
                      best[j+1].second+1};
            if(cost<best[first]){best[first]=cost;next[first]=j+1;}
        }
        if(next[first]==0)return {};
    }
    return next;
}
// The first pass allocates supply. Once the order and orientation of the
// stops are known, project their real access points onto the requested edges.
inline void boundaryTargets(const Problem& p,FactoryState& s,bool scheduled){
    // Logical material circuits keep separate balances. Only the physical
    // mouth and the maze request are shared, including their belt grade.
    if(p.mixedInputs){
        map<int,int> owners;
        for(int i=0;i<int(s.circuits.size());++i){
            auto& c=s.circuits[i];
            c.inletOwner=c.peerTrack=-1;
            c.itinerary.clear();
            if(!c.input||c.fluid)continue;
            int id=c.tracks.front();
            auto& t=s.tracks[id];
            if(t.inletLane<0)continue;
            if((t.bus<0&&c.tracks.size()!=1)||c.network||c.output||p.entry(c.key).through||
               ranges::any_of(c.tracks,[&](int k){return s.tracks[k].bus!=t.bus;}))
                throw Blocked(Conflict::Interface,"inconsistent mixed inlet",-1,c.key);
            auto it=owners.find(t.bus>=0?~t.bus:t.mate);
            if(it==owners.end()){owners.emplace(t.bus>=0?~t.bus:id,i);continue;}
            c.inletOwner=it->second;
            auto& other=s.circuits[it->second];
            if(p.entry(c.key).dir!=p.entry(other.key).dir)
                throw Blocked(Conflict::Interface,"incompatible inlet edges",-1,c.key);
            int grade=max({c.tier,other.tier,p.hw.tier(c.key,c.input),p.hw.tier(other.key,other.input)});
            if(grade>p.maxTier)throw Blocked(Conflict::Capacity,"mixed lane capacity",-1,c.key);
            c.tier=other.tier=grade;
            if(t.bus<0)t.tier=s.tracks[t.mate].tier=grade;
            else{
                if(other.key==c.key||s.tracks[other.tracks.front()].inletLane==t.inletLane)
                    throw Blocked(Conflict::Interface,"split mixed inlet",-1,c.key);
                c.peerTrack=other.tracks.back();other.peerTrack=c.tracks.back();
                size_t a=0,b=0;
                while(a<c.tracks.size()||b<other.tracks.size()){
                    bool take=b==other.tracks.size()||(a<c.tracks.size()&&
                        s.tracks[c.tracks[a]].visitRank<s.tracks[other.tracks[b]].visitRank);
                    int stop=take?c.tracks[a++]:other.tracks[b++];
                    other.itinerary.push_back(stop);
                    s.tracks[stop].tier=grade;
                }
                c.itinerary=other.itinerary;
                if(scheduled)for(int k:c.itinerary)s.tracks[k].endpoints(true,k!=c.itinerary.back());
            }
            owners.erase(it);
        }
        if(!owners.empty())throw Blocked(Conflict::Interface,"unmatched boundary lane");
    }
    for(bool input:{false,true}){
        array<vector<Circuit*>,4> edges;
        for(auto& c:s.circuits)if((input?c.input:c.output)>0){
            auto rule=p.entry(c.key);
            c.inward=input?inletDirection(p,c.key,s.tracks.at(c.tracks.front())):p.outDir(c.key);
            c.through=input&&rule.through;
            if(c.inletOwner<0&&!c.secondOutlet)edges[input?c.inward:(c.inward+2)%4].push_back(&c);
        }
        for(int d=0;d<4;++d)if(!edges[d].empty()){
            auto& side=edges[d];
            auto target=[&](Circuit* c){
                auto& t=s.tracks[input?c->physicalStops().front():c->tracks.back()];
                Point q=!scheduled||c->fluid?t.taps.front().p:input?t.start():t.end();
                return laneAt(q,d);
            };
            ranges::stable_sort(side,{},target);
            int lo=1,end=s.lanes(d)-2;
            if(!input&&!p.surplus.empty()){
                // Keep each material's parallel outlets together, ordered by
                // the median lane of their producers to reduce crossovers.
                auto first=stable_partition(side.begin(),side.end(),[&](auto c){return !p.surplus.contains(c->key);});
                map<string,vector<int>> lanes;
                for(auto it=first;it!=side.end();++it)lanes[(*it)->key].push_back(target(*it));
                stable_sort(first,side.end(),[&](auto a,auto b){
                    auto rank=[&](auto c){
                        auto& l=lanes.at(c->key);
                        return pair{l[l.size()/2],string_view(c->key)};
                    };
                    return rank(a)<rank(b);
                });
                // A horizontal through belt occupies both vertical seams.
                // Use the right end of the free top/bottom edge in that case.
                bool low=d==3&&p.topSurplus;
                if(!low)reverse(first,side.end());
                bool pipe=false;
                for(auto it=first;it!=side.end();++it){
                    auto c=*it;
                    if(pipe&&c->fluid){if(low)++lo;else --end;}
                    if(lo>end)throw Blocked("insufficient surplus space",-1,c->key);
                    c->boundary=s.edge(d,low?lo++:end--);
                    pipe=c->fluid;
                }
                if(first!=side.end()){if(low)++lo;else --end;}
                side.erase(first,side.end());
            }
            int count=int(side.size());
            if(!count)continue;
            int pitch=input&&p.centralized?1:portPitch(end-lo+3,count);
            if(!input&&!p.surplus.empty())pitch=min(pitch,max(1,(end-lo+1)/count));
            int last=lo-1;
            for(int i=0;i<count;i++){
                int hi=end-pitch*(count-i-1);
                if(last+pitch>hi)throw Blocked("insufficient boundary space");
                last=clamp(target(side[i]),last+pitch,hi);
                side[i]->boundary=s.edge(d,last);
                if(!input&&scheduled)side[i]->range={lo,end,pitch};
            }
        }
    }
    for(auto& c:s.circuits){
        if(c.inletOwner>=0)c.boundary=s.circuits.at(c.inletOwner).boundary;
        if(c.secondOutlet){
            auto& peer=s.circuits.at(c.outletPeer);
            c.boundary=peer.boundary;
            int tier=p.hw.tier(c.key,max(c.output,peer.output));
            if(tier>p.hw.count())throw Blocked(Conflict::Capacity,"shared outlet lane capacity",-1,c.key);
            c.tier=peer.tier=max({tier,c.tier,peer.tier});
        }
    }
}
// Physical layers are guaranteed by each producer, including a chest
// unloading onto a second belt. A direct hand-off never enters this set.
inline void stackDeposits(const Problem& p,FactoryState& s){
    if(p.hw.beltStacks.empty())return;
    for(auto& t:s.tracks){
        int height=p.hw.layers(t.key);
        if(height==1)continue;
        for(auto& tap:t.taps)if(tap.amount>0){
            if(tap.arm<0)throw Blocked(Conflict::Interface,"stacked deposit requires an inserter",t.group,t.key);
            auto& asset=s.assets.at(tap.arm);
            const auto& old=p.hw.at(asset.name);
            // Primed returns must never wait for the rest of a hand.
            if(t.ordered||p.localFuel.contains(t.key))throw Blocked("stacked return requires full hand",t.group,t.key);
            bool filter=tap.machine>=0&&p.module(tap.machine).filtered.contains(t.key);
            double rate=abs(tap.amount);
            if(asset.stack==height&&p.hw.stacks(old,t.key)&&(!filter||old.filters)&&
               asset.armRate(p.hw,t.key)+eps>=rate)continue;
            const Hardware::Arm* best=nullptr;
            for(auto& a:p.hw.arms){
                if(!p.hw.stacks(a,t.key)||(filter&&!a.filters))continue;
                auto action=asset.stroke.on(old,a,asset.dir);
                if(!action||action->rate(a,height)+eps<rate)continue;
                if(!best||tuple{a.cost(),a.name}<tuple{best->cost(),best->name})best=&a;
            }
            if(!best)throw Blocked(Conflict::Capacity,"stack inserter capacity",t.group,t.key);
            // An exact override also allows a four-layer arm to produce
            // two- or three-layer stacks without a partial final drop.
            asset.stroke=*asset.stroke.on(old,*best,asset.dir);
            asset.name=best->name;
            asset.stack=height;
        }
    }
}
inline bool plainStation(const Track& t){
    return t.dir>=0&&!t.ordered&&!t.intakeOrder&&!t.separateInlet&&!t.separateOutlet&&
        t.port==retention::Port::none&&!t.taps.empty()&&ranges::all_of(t.taps,[&](auto& tap){
            return tap.machine>=0&&tap.buffer<0&&tap.relay<0&&tap.chest<0&&
                   tap.amount*t.taps.front().amount>0;
        });
}
inline bool plainStations(const Problem& p,const FactoryState& s,const string& key,const vector<int>& ids){
    bool exporting=p.boundary.at(key)<0;
    if(p.boundary.at(key)>0||p.retention.contains(key)||
       (exporting&&(p.storage(key)>0||p.entry(key).through)))return false;
    return ranges::all_of(ids,[&](int id){
        auto& t=s.tracks[id];
        return plainStation(t)&&(!exporting||t.mate<0);
    });
}
// Spatial proposals for a shared, directed trunk. A station boundary is
// allowed to carry a nonzero remainder: the following leg must transport
// it. No item is cloned and no new inlet is introduced at a region edge.
struct TrunkWalk {
    struct Stop {int id;Point enter,leave;SupplyStop flow;};
    vector<Stop> stops;
    map<int,double> planned;
    double cap;

    // Charge both a connection and its carried load in lane units. This is
    // a priority only. An invalid proposal never rules out another order.
    double score(const vector<int>& path)const{
        double level=0,cost=0;
        int prev=-1,last=-1;
        for(int i=0;i<int(path.size());++i){
            auto& u=stops[path[i]];
            if(!u.flow.fits(level,cap,eps,i+1==int(path.size())))return INFINITY;
            if(prev>=0)cost+=distance(stops[prev].leave,u.enter)*(1.+level/cap);
            level+=u.flow.amount;
            if(u.flow.source)last=i;
            prev=path[i];
        }
        if(abs(level)>eps||!tailFits(int(path.size()),[&](int i)->const SupplyStop&{
            return stops[path[i]].flow;
        },[&](int i){return int(i>last);},planned,0.,cap,eps))return INFINITY;
        return cost;
    }
    vector<int> propose(SupplyChoices& choices)const{
        int n=int(stops.size());
        vector<int> path(n);
        iota(path.begin(),path.end(),0);
        double best=score(path);
        // Visit a nearby admissible consumer or producer, even if local
        // stock is not zero. For equal distances leave a lighter cut.
        auto walk=path;
        double level=0;
        for(int i=0;i<n;++i){
            int pick=-1;
            pair<double,double> nearest{INFINITY,INFINITY};
            for(int j=i;j<n;++j){
                auto& u=stops[walk[j]];
                if(!u.flow.fits(level,cap,eps,i+1==n))continue;
                double d=i?distance(stops[walk[i-1]].leave,u.enter):0;
                pair value{d,level+u.flow.amount};
                if(value<nearest){nearest=value;pick=j;}
            }
            if(pick<0)break;
            swap(walk[i],walk[pick]);
            level+=stops[walk[i]].flow.amount;
            if(i+1==n){
                double cost=score(walk);
                if(cost<best){best=cost;path=move(walk);++choices.walks;}
            }
        }
        // Equal net quantities preserve all other prefix levels. Check
        // the two internal profiles and the last-source cut by requiring
        // identical stop statistics. Only four incident links can change.
        vector<double> load(n);
        for(int i=0;i<n;++i)load[i]=(i?load[i-1]:0.)+stops[path[i]].flow.amount;
        auto arc=[&](int i){
            return i<0||i+1>=n?0.:distance(stops[path[i]].leave,stops[path[i+1]].enter)*(1.+load[i]/cap);
        };
        if(isfinite(best))for(int i=0;i<n;++i)for(int j=i+1;j<n;++j){
            if(stops[path[i]].flow!=stops[path[j]].flow)continue;
            auto around=[&]{return arc(i-1)+arc(i)+(j==i+1?0.:arc(j-1))+arc(j);};
            double prior=around();
            swap(path[i],path[j]);
            if(around()+eps<prior)++choices.exchanges;
            else swap(path[i],path[j]);
        }
        vector<int> result;
        for(int i:path)result.push_back(stops[i].id);
        return result;
    }
};

// Use the same move on a new packing and on a measured incumbent. Explicit
// junctions, quotas and paired endpoints retain their own precedence rules.
inline vector<int> shorterTrunk(const Problem& p,const FactoryState& s,const string& key,
                                const vector<int>& tracks,SupplyChoices& choices){
    if(tracks.size()<=exactStops||p.boundary.at(key)!=0||!plainStations(p,s,key,tracks)||
       ranges::any_of(tracks,[&](int id){return s.tracks[id].mate>=0;}))return {};
    Withdrawals claims(p,s,tracks);
    TrunkWalk walk{{},claims.planned,p.hw.lane(key)};
    for(int id:tracks){
        auto& t=s.tracks[id];
        walk.stops.push_back({id,t.start(),t.end(),claims.station(id,t.rate()>0)});
    }
    auto next=walk.propose(choices);
    if(next==tracks)return {};
    return next;
}

inline bool variablePins(const Problem& p,const FactoryState& s,const string& key,const vector<int>& ids){
    InventoryUse use;
    return p.boundary.at(key)==0&&!p.retention.contains(key)&&
        (ranges::any_of(s.direct,[&](auto& hand){return hand.flow.key==key;})||
         ranges::any_of(ids,[&](int id){return use.repeated(s.tracks.at(id));}))&&
        ranges::all_of(ids,[&](int id){
            auto& t=s.tracks[id];
            return plainStation(t)&&t.mate<0&&ranges::all_of(t.taps,[](auto& tap){return tap.arm>=0;});
        })&&!(p.competingDraw(key)&&ContactFlow::multipleReceivers(p,s,key));
}
inline bool independentGroups(const FactoryState& s,const vector<int>& ids,const SupplyGroups& groups,
                              double outlet=0,bool variable=false){
    if(!closedGroups(groups,ids,[&](int id){return s.tracks[id].rate();},eps,outlet,variable))return false;
    map<int,size_t> owner;
    for(size_t i=0;i<groups.size();++i)for(int id:groups[i])for(auto& tap:s.tracks[id].taps)
        if(owner.try_emplace(tap.machine,i).first->second!=i)return false;
    return true;
}

// Independence is sufficient for a cheap proposal. A complete selection
// can also contain coupled circuits: one physical arm belongs to one track,
// and all arms at a machine draw from the same gross balance in solve_static.
// Only the completed directed connection can establish delivery identities.
inline bool coupledGroups(const Problem& p,const FactoryState& s,const string& key,
                          const vector<int>& ids,const SupplyGroups& groups,bool variable){
    double limit=p.outgoing(key)>0?p.hw.lane(key):0.;
    if(!closedGroups(groups,ids,[&](int id){return s.tracks[id].rate();},eps,limit,variable))return false;
    map<int,size_t> hand;
    for(size_t i=0;i<groups.size();++i)for(int id:groups[i])for(auto& tap:s.tracks[id].taps)
        if(tap.arm>=0&&hand.try_emplace(tap.arm,i).first->second!=i)return false;
    return true;
}

// The tolerance belongs to one delivery contract, not to every mouth.
// Suppress rounding noise only if the remaining mouths still meet it.
inline vector<double> stationDeliveries(const FactoryState& s,const string& key,const SupplyGroups& groups,
                                        double target){
    vector<double> rates;
    double total=0,large=0;
    for(auto& group:groups){
        double net=0;
        for(int id:group)net+=s.tracks[id].rate();
        if(net< -eps||(!target&&net>eps))
            throw Blocked(Conflict::Capacity,"unbalanced station group",-1,key);
        double out=target>0?max(0.,net):0.;
        rates.push_back(out);
        total+=out;
        if(out>eps)large+=out;
    }
    if(abs(large-target)<=eps){
        for(double& q:rates)if(q<=eps)q=0;
    }else if(abs(total-target)>eps)
        throw Blocked(Conflict::Capacity,"unbalanced station deliveries",-1,key);
    return rates;
}
// Price one fixed order in linear space. A gap is unavailable if it would
// split a common inventory. The partition cursor also covers other orders
// and non-contiguous memberships, including when this proposal is empty.
inline SupplyGroups outletProposal(const FactoryState& s,const vector<int>& order,double cap){
    vector<double> changes;
    vector<size_t> until(order.size());
    map<int,size_t> first;
    for(size_t i=0;i<order.size();++i){
        auto& track=s.tracks[order[i]];
        changes.push_back(track.rate());
        for(auto& tap:track.taps){
            size_t at=first.try_emplace(tap.machine,i).first->second;
            until[at]=i;
        }
    }
    for(size_t i=1;i<until.size();++i)until[i]=max(until[i],until[i-1]);
    auto ends=OutletCuts(changes,cap).witness([&](size_t j){return until[j-1]<j;});
    SupplyGroups groups;
    size_t begin=0;
    for(size_t end:ends){
        groups.emplace_back(order.begin()+begin,order.begin()+end);
        begin=end;
    }
    return membership(move(groups));
}

// A region suggests disjoint stations, never fractional ownership of a
// pipe mouth, belt, arm or direct transfer. Recheck the realized loads:
// rounding and direct contacts can invalidate nominally identical copies.
inline SupplyGroups cycleStations(const Problem& p,const FactoryState& s,const string& key,
                                  const vector<int>& ids,const vector<int>& labels){
    if(!s.region.local.contains(key)||p.boundary.at(key)!=0||p.retention.contains(key))return {};
    SupplyGroups groups(s.region.parts);
    for(auto& d:s.direct)if(d.flow.key==key&&
       (d.flow.from<0||d.flow.to<0||labels.at(d.flow.from)!=labels.at(d.flow.to)))return {};
    for(int id:ids){
        int cell=-1;
        for(auto& t:s.tracks[id].taps){
            if(t.machine<0||labels.at(t.machine)<0)return {};
            if(cell>=0&&cell!=labels[t.machine])return {};
            cell=labels[t.machine];
        }
        if(cell<0)return {};
        groups[cell].push_back(id);
    }
    for(auto& group:groups){
        double added=0,taken=0;
        for(int id:group)for(auto& tap:s.tracks[id].taps)
            (tap.amount>0?added:taken)+=tap.amount;
        if(added<=0||taken>=0||abs(added+taken)>eps)return {};
        if(p.primingFluids.contains(key)&&abs(added-p.loops.at(key).rate/s.region.parts)>eps)
            return {};
    }
    return groups;
}
inline void allocate(const Problem& p,FactoryState& s,int variant,const map<string,int>& inletCounts={},
              const ExternalStations& selected={},SupplyChoices* choices=nullptr,const vector<vector<int>>& chains={},
              const InternalStations& internal={},InternalStations* resolved=nullptr,const PortPlan& network={}){
    stackDeposits(p,s);
    if(!network.empty())s.network=make_shared<const BeltNetwork>(p,s,network);
    size_t applied=0,assigned=0;
    map<string,vector<int>> nets;
    for(int j=0;j<int(s.tracks.size());++j)nets[s.tracks[j].key].push_back(j);
    vector<int> cells;
    if(!s.region.local.empty())cells=p.cells(s.region);
    // Ownership and gross quantities are already fixed at these stations.
    // Open every eligible dimension before *any* material is traversed.
    // Failure of the first serial interleaving must not hide a joint cut.
    if(choices)for(auto& [key,ids]:nets){
        if(s.network&&s.network->stations.contains(key))continue;
        bool exporting=p.outgoing(key)>0;
        if(ids.size()<(exporting?2u:4u)||!plainStations(p,s,key,ids))continue;
        auto sources=size_t(ranges::count_if(ids,[&](int id){return s.tracks[id].rate()>0;}));
        if(sources<2||(!exporting&&ids.size()-sources<2))continue;
        vector<StationPartitions::Station> stations;
        for(int id:ids){
            auto& row=stations.emplace_back(id,s.tracks[id].rate());
            for(auto& tap:s.tracks[id].taps)if(tap.arm>=0)row.ties.push_back(tap.arm);
        }
        auto& cursor=choices->partitions.try_emplace(key,move(stations),eps,exporting?p.hw.lane(key):0.).first->second;
        cursor.variable=variablePins(p,s,key,ids);
        // A shared trunk is itself a complete partition. Erasing a pinned
        // assignment alone would let localSupply immediately split it again.
        cursor.includeCommon=true;
        choices->internal.try_emplace(key);
    }
    for(auto& [k,ids]:nets){
        auto chosen=internal.find(k);
        bool explicitPorts=s.network&&s.network->stations.contains(k);
        if(explicitPorts&&(chosen!=internal.end()||selected.contains(k)))
            throw Blocked("duplicate station ownership",-1,k);
        bool variable=variablePins(p,s,k,ids);
        if(chosen!=internal.end()&&(selected.contains(k)||!plainStations(p,s,k,ids)||
           !coupledGroups(p,s,k,ids,chosen->second,variable)))
            throw Blocked("invalid internal station assignment",-1,k);
        bool fluid=s.tracks[ids.front()].dir<0;
        double boundary=p.boundary.at(k);
        if(boundary<0)boundary=-p.outgoing(k);
        auto tapGrade=[&](int id,bool inlet,int ceiling){
            int grade=1;
            auto& track=s.tracks[id];
            for(auto& tap:track.taps)if(tap.arm>=0){
                auto& arm=s.assets.at(tap.arm);
                const bool both=inlet&&track.mate<0&&track.bus<0&&tap.amount<0;
                const double peak=peakRate(p,s,tap);
                if(track.mate<0&&tap.machine>=0&&tap.relay<0&&tap.buffer<0&&
                   arm.movingRate(p.hw,k,ceiling,both)+eps<peak){
                    // A different route or exposure can change the required
                    // speed. Re-evaluate the installed stroke before giving up.
                    auto options=receiverArms(p,p.module(tap.machine),arm,k,both);
                    for(auto& [rate,choice]:options)if(rate+eps>=peak&&
                        (track.bus<0||p.hw.at(choice.name).filters>0)&&choice.movingRate(p.hw,k,ceiling,both)+eps>=peak){
                        arm=move(choice);break;
                    }
                }
                grade=max(grade,arm.requiredGrade(p.hw,k,peak,both,ceiling));
            }
            return grade;
        };
        if(explicitPorts){
            auto& stops=s.network->stations.at(k);
            // The installed graph proves zero net flow on its own stations.
            // Bind the complement with the original outside obligation. No
            // stop, inventory share or boundary may silently disappear.
            auto removed=erase_if(ids,[&](int id){return s.network->nodes.contains(id);});
            if(removed!=stops.size()||(ids.empty()&&boundary!=0))
                throw Blocked("missing network station",-1,k);
            int grade=1;
            for(int id:stops){
                int tier=max(s.network->nodes.at(id).tier,tapGrade(id,false,p.hw.count()));
                if(tier>p.hw.count())throw Blocked(Conflict::Capacity,"network station capacity",-1,k);
                s.tracks[id].tier=tier;
                grade=max(grade,tier);
            }
            auto& c=s.circuits.emplace_back(Circuit{k,false,grade,stops,0.,0.,{},{}});
            c.network=true;
            if(ids.empty())continue;
            variable=variablePins(p,s,k,ids);
        }
        vector<int> src,dst;
        for(int id:ids){
            auto& t=s.tracks[id];
            // A fully returned catalyst never joins a common trunk.
            if(t.ordered&&abs(t.rate())<=eps){
                // The net rate is zero but the entire returned batch crosses
                // a single lane. Never publish the no-such-grade sentinel.
                double rate=t.taps.front().amount;
                int grade=p.hw.tier(k,rate);
                if(grade>p.hw.count()){
                    Blocked blocked(Conflict::Capacity,"catalyst lane capacity",t.group,k);
                    blocked.requiredRate=rate;blocked.availableRate=p.hw.lane(k);
                    throw blocked;
                }
                grade=max(grade,tapGrade(id,false,p.hw.count()));
                t.tier=grade;
                s.circuits.push_back({k,false,t.tier,{id},0.,0.,{},{}});
            }else (t.rate()>0?src:dst).push_back(id);
        }
        if(src.empty()&&dst.empty())continue;
        auto order=[&](vector<int>& v){
            int d=boundary>0?p.entry(k).dir:1;
            Point last=s.edge(d,(variant%2!=0)?s.lanes(d):0);
            for(auto i=v.begin();i!=v.end();++i){
                auto cost=[&](int a){return distance(last,s.tracks[a].taps.front().p);};
                iter_swap(i,min_element(i,v.end(),[&](int a,int b){return cost(a)<cost(b);}));
                last=s.tracks[*i].taps.back().p;
            }
        };
        order(src);order(dst);
        auto emit=[&](vector<int> tracks,double input,double output){
            // The prefix peak and tier depend on the chosen order. Always
            // derive membership from allocation, including during replay.
            size_t index=s.circuits.size();
            if(index<chains.size()&&chains[index]!=tracks&&ranges::is_permutation(tracks,chains[index]))
                tracks=chains[index];
            int ceiling=input>0?p.maxTier:p.hw.count();
            if(choices&&choices->pendingOrders.contains(k)){
                s.circuits.push_back({k,false,ceiling,move(tracks),input,output,{},{}});
                return;
            }
            bool both=input>0&&ranges::none_of(tracks,[&](int id){return s.tracks[id].rate()>0;});
            if(ranges::count_if(tracks,[&](int id){return s.tracks[id].mate>=0;})>1)
                throw Blocked(Conflict::Interface,"multiple terminal joins on one leg",-1,k);
            if(chosen==internal.end()&&!input&&!output&&ranges::any_of(s.direct,[&](auto& h){return h.flow.key==k;})){
                // A replay or a different station order can tighten a cut.
                // Check both prefix balances and the installed tap speeds.
                if(!pathFits(p,s,k,tracks))projectPaths(p,s,k,{tracks},p.hw.lane(k));
            }
            if(choices&&choices->spatial&&chains.empty()&&!input&&!output){
                auto next=shorterTrunk(p,s,k,tracks,*choices);
                if(!next.empty()){
                    choices->orders.push_back({0,move(tracks)});
                    tracks=move(next);
                }
            }
            double peak=input,total=input;
            vector<int> sinks;
            int last=-1;
            for(int j=0;j<int(tracks.size());++j){
                auto& t=s.tracks[tracks[j]];
                if(t.rate()>0)last=j;
                else sinks.push_back(tracks[j]);
                for(auto& tap:t.taps){
                    total+=tap.amount;peak=max(peak,total);
                }
            }
            // An interleaved chain can need more than its mean peak if
            // several withdrawals of one recipe follow its last deposit.
            // Size and recheck that cut even on a saved non-default order.
            double tail=output;
            if(last>=0&&last+1<int(tracks.size())){
                Withdrawals demand(p,s,sinks);
                map<int,double> installed;
                for(int j=last+1;j<int(tracks.size());++j)
                    tail+=demand.add(demand.station(tracks[j],false),installed);
                double cap=input&&p.entry(k).through?input:p.hw.capacity(k,ceiling);
                if(tail>cap+eps){
                    Blocked e(Conflict::Capacity,"downstream peak capacity",-1,k);
                    e.requiredRate=tail;e.availableRate=cap;
                    // The witness concerns this order only. Moving the last
                    // deposit or splitting a withdrawal can both change it.
                    e.stations.assign(tracks.begin()+last,tracks.end());
                    size_t largest=0;
                    for(int id:e.stations){
                        auto& t=s.tracks[id];
                        if(t.taps.size()>largest){largest=t.taps.size();e.group=t.group;}
                        for(auto& tap:t.taps)if(tap.machine>=0)e.owners.insert(tap.machine);
                    }
                    throw e;
                }
            }
            // A dedicated inlet is fed continuously over both lanes. Reserve
            // the selected through capacity and the actual hand requirements
            // below, without promoting a nearly full inlet to the next tier.
            int tier=min(ceiling,p.hw.tier(k,both&&!p.entry(k).through&&!p.tightInputs.contains(k)?peak:peak*1.07,both));
            if(last>=0&&!sinks.empty())tier=max(tier,min(ceiling,p.hw.tier(k,tail)));
            for(int i:tracks){
                auto& t=s.tracks[i];
                if(t.mate>=0)tier=max(tier,min(ceiling,p.hw.tier(k,abs(t.rate()))));
                tier=max(tier,tapGrade(i,both,ceiling));
            }
            for(int i:tracks)s.tracks[i].tier=tier;
            s.circuits.push_back({k,false,tier,move(tracks),input,output,{},{}});
        };
        auto boundaryBelts=[&](const vector<int>& stations,double cap){
            // The other traversal retains the compact, few-inlet grouping.
            if(variant&&boundary>0){
                auto cuts=pricedInlets(p,s,k,stations);
                if(!cuts.empty()){
                    for(int i=0;i<int(cuts.size());i=cuts[i]){
                        vector<int> group(stations.begin()+i,stations.begin()+cuts[i]);
                        double rate=0;
                        for(int id:group)rate-=s.tracks[id].rate();
                        emit(move(group),rate,0.);
                    }
                    return;
                }
            }
            struct Feed {vector<int> tracks;double rate=0;};
            vector<Feed> feeds;
            for(int id:stations){
                const auto& t=s.tracks[id];double q=abs(t.rate());
                if(q>cap+eps)throw Blocked(Conflict::Capacity,"boundary belt capacity",t.group,k);
                // Local supply follows the station order. In a common strip a
                // later stop can use spare capacity on any earlier feeder.
                size_t next=feeds.size();
                auto fits=[&](const Feed& feed){
                    auto& first=s.tracks[feed.tracks.front()];
                    if(t.mate>=0&&ranges::any_of(feed.tracks,[&](int station){return s.tracks[station].mate>=0;}))return false;
                    return !first.separateInlet&&!first.separateOutlet&&feed.rate+q<=cap+eps;
                };
                if(!t.separateInlet&&!t.separateOutlet){
                    if(boundary<0&&p.surplus.contains(k)){
                        for(size_t j=0;j<feeds.size();++j)if(fits(feeds[j])&&
                                (next==feeds.size()||feeds[j].rate>feeds[next].rate))next=j;
                    }else if(next&&fits(feeds.back()))--next;
                }
                if(next==feeds.size())feeds.emplace_back();
                feeds[next].tracks.push_back(id);
                feeds[next].rate+=q;
            }
            for(auto& f:feeds)emit(move(f.tracks),boundary>0?f.rate:0,boundary<0?f.rate:0);
        };
        if(!fluid&&p.retention.contains(k)){
            using Port=retention::Port;
            auto& rule=p.retention.at(k);
            map<Port,vector<int>> groups;
            auto classify=[&](int id){
                auto& t=s.tracks[id];
                if(t.port!=Port::none)return t.port;
                auto& u=t.taps.front();
                if(u.chest>=0)return Port::dispatch;
                const auto& line=p.module(u.machine).key;
                if(u.amount>0)return rule.deficit&&p.loops.at(k).producers.contains(line)?Port::returned:Port::incoming;
                return rule.returned&&!rule.deficit&&p.loops.at(k).withdrawals.contains(line)?Port::recycle:Port::internal;
            };
            for(int id:src)groups[classify(id)].push_back(id);
            for(int id:dst)groups[classify(id)].push_back(id);
            // Emit all deposits before withdrawals. Each side has an
            // independent directed path and capacity, including gross returns.
            auto ports=rule.ports();
            require(groups.size()==ports.size(),"missing inventory connection "+k);
            for(auto [role,q]:ports){
                auto& path=groups.at(role);
                double input=role==Port::incoming?max(0.,boundary):0.;
                double output=role==Port::dispatch?max(0.,-boundary):0.;
                int maxTier=input?p.maxTier:p.hw.count();
                if(role==Port::incoming&&!input&&s.tracks[path.front()].inletGroup>=0){
                    map<int,vector<int>> lanes;
                    for(int id:path)lanes[s.tracks[id].inletGroup].push_back(id);
                    for(auto& [group,stops]:lanes){
                        require(group>=0,"incomplete inventory supply partition");
                        emit(move(stops),0,0);
                    }
                    continue;
                }
                // Keep the same readers and gated arms. Once released, a
                // pure dispatch has the same lane choices as any other sale.
                if(output>p.hw.lane(k)+eps&&abs(q-output)<=eps&&
                   ranges::all_of(path,[&](int id){return s.tracks[id].rate()>0;})){
                    boundaryBelts(path,p.hw.lane(k));
                    continue;
                }
                bool lanes=!input&&!output&&abs(q)>p.hw.capacity(k,1)+eps&&
                    ranges::count_if(path,[&](int id){return s.tracks[id].rate()>0;})>1;
                if(abs(q)>p.hw.capacity(k,maxTier,input>0||lanes)+eps)throw Blocked(Conflict::Capacity,"inventory belt capacity",-1,k);
                int tier=min(maxTier,p.hw.tier(k,abs(q)*(lanes?1.:1.07),input>0||lanes));
                for(int id:path)tier=max(tier,tapGrade(id,input>0,maxTier));
                for(int id:path)s.tracks[id].tier=tier;
                s.circuits.push_back({k,false,tier,move(path),input,output,{},{}});
                s.circuits.back().laneSupply=lanes;
            }
            continue;
        }
        if(!fluid&&boundary==0&&dst.size()>1){
            auto full=[&](int id){
                double rate=0;
                for(auto& tap:s.tracks[id].taps){
                    rate+=peakRate(p,s,tap);
                }
                return rate;
            };
            double available=0;
            for(int id:src)available+=full(id);
            // An unregulated consumer can draw its nameplate rate while
            // filling buffers. Put it last if that would drain the whole line.
            stable_partition(dst.begin(),dst.end(),[&](int id){return full(id)<available-eps;});
        }
        if(fluid){
            auto pieces=cycleStations(p,s,k,ids,cells);
            if(!pieces.empty()){
                for(auto& group:pieces)s.circuits.push_back({k,true,0,move(group),0.,0.,{},{}});
                continue;
            }
            if(abs(boundary)>p.hw.boundaryRate()+eps&&(src.empty()||dst.empty())){
                // Allocate independent mouths against the selected supply rate.
                // Partition whole headers spatially. Each has a complete
                // balance even without a cross-link to an adjacent header.
                auto& points=src.empty()?dst:src;
                vector<int> group;
                double load=0;
                auto flush=[&]{
                    s.circuits.push_back({k,true,0,move(group),boundary>0?load:0.,boundary<0?load:0.,{},{}});
                    group.clear();load=0;
                };
                for(int id:points){
                    double q=abs(s.tracks[id].rate());
                    if(!group.empty()&&load+q>p.hw.boundaryRate()+eps)flush();
                    group.push_back(id);load+=q;
                }
                if(!group.empty())flush();
            }else{
                // A shared header has both deposits and withdrawals. Its
                // physical mouths are sized for the net boundary flow.
                src.insert(src.end(),dst.begin(),dst.end());
                s.circuits.push_back({k,true,0,src,max(0.,boundary),max(0.,-boundary),{},{}});
            }
            continue;
        }
        int maxTier=boundary>0?p.maxTier:p.hw.count();
        // The terminal merger delivers just one lane of each ingredient.
        // Size the inlet for that cut as well, before either path is routed.
        bool paired=ranges::any_of(dst,[&](int i){return s.tracks[i].mate>=0;});
        if(paired&&boundary>0&&p.entry(k).through)throw Blocked(Conflict::Interface,"mixed terminal cannot continue",-1,k);
        // With no external input the balance of each disjoint circuit is
        // exactly its export. Count a zero tail as an internal connection.
        // Check the external obligation once, after summing ALL remainders.
        auto grouped=[&](const SupplyGroups& groups){
            if(variable){
                SupplyGroups paths;
                for(auto& group:groups){
                    size_t index=s.circuits.size()+paths.size();
                    if(index>=chains.size()||!ranges::is_permutation(group,chains[index]))break;
                    paths.push_back(chains[index]);
                }
                // Test all paths against the same direct flow, not one
                // sequence at a time with the others' shares frozen.
                double capacity=p.hw.lane(k);
                if(paths.size()==groups.size()){
                    if(!ranges::all_of(paths,[&](auto& path){return pathFits(p,s,k,path);})&&
                       !projectPaths(p,s,k,paths,capacity))
                        throw Blocked(Conflict::Capacity,"incompatible station flows",-1,k);
                }else if(!closedGroups(groups,ids,[&](int id){return s.tracks[id].rate();},eps)&&
                         !projectPaths(p,s,k,groups,capacity,false))
                    throw Blocked(Conflict::Capacity,"unbalanced station groups",-1,k);
            }
            auto outputs=stationDeliveries(s,k,groups,-boundary);
            for(size_t i=0;i<groups.size();++i){
                vector<int> from,to;
                for(int id:groups[i])(s.tracks[id].rate()>0?from:to).push_back(id);
                emit(interleave(p,s,k,move(from),move(to),p.hw.lane(k),0.,choices,chains,false,variable),0.,outputs[i]);
            }
        };
        if(chosen!=internal.end()){
            grouped(chosen->second);
            ++assigned;
            continue;
        }
        if(s.region.local.contains(k)&&!explicitPorts&&!paired&&plainStations(p,s,k,ids)){
            auto pieces=cycleStations(p,s,k,ids,cells);
            if(!pieces.empty()&&coupledGroups(p,s,k,ids,pieces,variable)){
                grouped(pieces);
                if(resolved)resolved->emplace(k,move(pieces));
                continue;
            }
        }
        SupplyGroups proposal;
        if(boundary<0&&src.size()>1&&!dst.empty()&&plainStations(p,s,k,ids)){
            vector<int> stops=src;
            stops.insert(stops.end(),dst.begin(),dst.end());
            double limit=p.hw.lane(k);
            auto offer=[&](SupplyGroups groups){
                if(groups.empty()||!independentGroups(s,ids,groups,limit))return;
                groups=membership(move(groups));
                if(proposal.empty())proposal=groups;
                if(choices){
                    auto& values=choices->internal[k];
                    if(ranges::none_of(values,[&](auto& v){return v.groups==groups;}))
                        values.push_back({0,{},{},move(groups)});
                }
            };
            offer(outletProposal(s,stops,limit));
            // Limit only the optional dense pricing table. The full
            // partition cursor does not depend on this proposal budget.
            if((choices||proposal.empty())&&src.size()<=(size_t{1}<<exactStops)/(dst.size()+1)){
                SupplyGroups exchanged;
                offer(deliveryGroups(ids,[&](int i){return s.tracks[i].rate();},
                    [&](int i,int j){return distance(s.tracks[i].end(),s.tracks[j].start());},
                    eps,choices?&exchanged:nullptr,limit));
                offer(move(exchanged));
            }
        }
        if(boundary!=0&&!src.empty()&&!dst.empty()&&!paired&&
           ranges::none_of(ids,[&](int id){return s.tracks[id].ordered;})){
            // Only the residual is external. InletPlan marks the physical
            // cuts when the common lane cannot carry it. On a smaller
            // network the other traversal can also try a whole-station cut.
            auto& stops=boundary>0?dst:src;
            vector<int> external;
            if(boundary>0)for(int id:dst)if(s.tracks[id].inletGroup>=0)external.push_back(id);
            bool required=-boundary>p.hw.lane(k)+eps;
            if(external.empty()&&(!p.entry(k).through||required)){
                auto amount=[&](int id){return abs(s.tracks[id].rate());};
                auto match=selected.find(k);
                if(match!=selected.end()){
                    ++applied;
                    external=match->second;
                    set<int> available(stops.begin(),stops.end());
                    double total=0.;
                    for(int id:external){
                        require(available.erase(id)==1,"invalid external station");
                        total+=amount(id);
                    }
                    require(external.empty()?!required:abs(total-abs(boundary))<=eps,"unbalanced external stations");
                    // A moved parent may carry the previous external cut.
                    // It is a witness, not a restriction on this new pose.
                    if(choices){
                        auto& others=choices->external[k];
                        if(!required&&!external.empty())others.emplace_back();
                        choices->cuts.try_emplace(k,stops,abs(boundary),eps,amount);
                    }
                }else if(variant||required||choices){
                    auto* others=choices?&choices->external[k]:nullptr;
                    CutCursor cursor;
                    auto cut=balancedStations(stops,abs(boundary),eps,amount,choices?choices->limit:0,others,&cursor);
                    if(choices&&!cursor.done)choices->cuts.insert_or_assign(k,move(cursor));
                    if(cut&&!cut->empty()){
                        if(variant||required)external=move(*cut);
                        if(others&&!required)others->insert(others->begin(),variant?vector<int>{}:move(*cut));
                    }else if(!cut&&required&&proposal.empty()){
                        Blocked error(Conflict::Capacity,"supply boundary search limit",-1,k);
                        error.orders=Blocked::Orders::Limited;
                        throw error;
                    }
                }
            }
            if(external.empty()&&required&&!proposal.empty()){
                grouped(proposal);
                if(resolved)resolved->emplace(k,move(proposal));
                continue;
            }
            if(!external.empty()){
                set<int> marked(external.begin(),external.end());
                erase_if(stops,[&](int id){return marked.contains(id);});
                emit(interleave(p,s,k,src,dst,p.hw.lane(k),0.,choices,chains),0.,0.);
                src.clear();dst.clear();
                stops=move(external);
            }
        }
        double cap=p.hw.capacity(k,maxTier,boundary>0&&src.empty());
        // Keep the single circuit as a competing traversal. Nearby balanced
        // regions need not change tier in order to save a long crossing.
        if(variant&&boundary==0&&!paired&&!src.empty()&&!dst.empty()&&
           src.size()+dst.size()>2&&ranges::none_of(ids,[&](int id){
               auto& t=s.tracks[id];
               return t.ordered||t.intakeOrder||t.sortedStart()||t.port!=retention::Port::none;
           })){
            auto regions=localSupply(p,s,k,src,dst,cap);
            if(regions.size()>1||(!regions.empty()&&ids.size()>exactStops)){
                for(auto& path:regions)emit(move(path),0.,0.);
                continue;
            }
        }
        // Alternate traversal proposals may use two independent belts at a
        // lower grade. Split only on complete matched station cuts: neither
        // branch may rely on an imaginary transfer from the other belt.
        if(variant&&boundary==0&&src.size()>1&&dst.size()>1&&
           !paired&&ranges::none_of(ids,[&](int id){return s.tracks[id].ordered;})){
            double total=0;
            for(int id:src)total+=s.tracks[id].rate();
            int whole=p.hw.tier(k,total*1.07);
            double a=0,b=0,best=total;
            size_t cutA=0,cutB=0,j=0;
            for(size_t i=1;i<src.size();++i){
                a+=s.tracks[src[i-1]].rate();
                while(j<dst.size()&&b<a-eps)b-=s.tracks[dst[j++]].rate();
                double peak=max(a,total-a);
                if(j<dst.size()&&abs(a-b)<eps&&peak<best&&peak<=cap+eps&&p.hw.tier(k,peak*1.07)<whole){
                    cutA=i;cutB=j;best=peak;
                }
            }
            if(cutA){
                vector<int> left(src.begin(),src.begin()+cutA),right(src.begin()+cutA,src.end());
                left.insert(left.end(),dst.begin(),dst.begin()+cutB);
                right.insert(right.end(),dst.begin()+cutB,dst.end());
                if(!p.feeds.contains(k)||separateInventories(s,left,right)){
                    emit(move(left),0,0);emit(move(right),0,0);
                    continue;
                }
            }
        }
        if(boundary>0&&!src.empty()){
            if(boundary>cap+eps)throw Blocked(Conflict::Capacity,"shared inlet capacity",-1,k);
            // Reserve the entire continuation on every cut, even where
            // an internal producer replenishes an earlier withdrawal.
            double available=p.entry(k).through?boundary:cap;
            emit(interleave(p,s,k,src,dst,available,boundary,choices,chains),boundary,0);
        }else if(boundary>0&&inletCounts.contains(k)&&inletCounts.at(k)>1){
            // The inlet plan was cut at machine withdrawals. Reconstruct
            // its physical branches and derive port rates from their taps.
            if(!src.empty())throw Blocked("invalid balanced inlet",-1,k);
            int n=inletCounts.at(k);
            vector<vector<int>> groups(n);
            for(int id:dst){
                auto& t=s.tracks[id];
                if(t.inletGroup<0||t.inletGroup>=n)throw Blocked("missing inlet withdrawal",t.group,k);
                groups[t.inletGroup].push_back(id);
            }
            for(auto& group:groups){
                double taken=0;
                for(int id:group)taken-=s.tracks[id].rate();
                if(abs(taken-boundary/n)>=eps||taken>cap+eps)throw Blocked("unbalanced physical input",-1,k);
                emit(move(group),taken,0.);
            }
        }else if(boundary<0&&!dst.empty()){
            // A shop can export an intermediate after its local consumers.
            // Every takeoff and the residual outgoing flow share one circuit.
            if(-boundary>cap+eps||paired)throw Blocked(Conflict::Capacity,"shared output capacity",-1,k);
            emit(interleave(p,s,k,src,dst,cap,0.,choices,chains),0,-boundary);
        }else if(boundary!=0)boundaryBelts(boundary>0?dst:src,cap);
        else emit(interleave(p,s,k,src,dst,cap,0.,choices,chains,true,variable),0,0);
    }
    require(applied==selected.size(),"unavailable external station assignment");
    if(assigned!=internal.size())throw Blocked("unavailable internal station assignment");
    bindDestinations(p,s);
    boundaryTargets(p,s,false);
}
}
