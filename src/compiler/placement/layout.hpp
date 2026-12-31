#pragma once
#include "placement/mapping.hpp"
#include "routing/supply_groups.hpp"
#include "routing/supply_plan.hpp"
#include "routing/topology.hpp"

namespace physical {

struct Floorplan {
    int width=0,height=0;
    vector<Pose> poses;
    int area()const{return width*height;}
};

// One replayable point in (P,T). Ordered stops refer to the ports of
// these particular poses. Neither flow witnesses nor prices belong here.
struct LayoutDecision {
    int depth=0,variant=0,gap=2;
    J returnCut;
    set<string> localCaps,freshBranches;
    // Material, one-time seed destination, then staged pickups in order.
    // The physical ungated tail is independent of the initial destination.
    J returnStart;
    bool opposed=true;
    Partition partition;
    Floorplan floor;
    vector<vector<int>> chains;
    PortPlan network;
    ExternalStations external;
    InternalStations internal;
    set<string> expedited;
    // Terminal collection is a separate cut from production grouping.
    // Headers refer to track endpoints, never absolute board coordinates.
    vector<vector<int>> collectors;
    vector<pair<int,int>> outletPairs;
    bool directionalPipes=false;
    set<int> mirrors;
    vector<pair<int,int>> headers;

    // A proposed tree has ordered downstream intervals and a port choice,
    // but no junction coordinates. One tree may admit many installations.
    struct Branch {
        int circuit;
        vector<int> traversal;
        SupplyPlan::Tree tree;
        set<int> flipped;
        bool operator==(const Branch&)const=default;
    };

    // Called only after establishing identical physical mappings. A
    // concrete junction is reserved later than this pre-route snapshot.
    bool sameBinding(const LayoutDecision& d)const{
        if(partition.region!=d.partition.region)return false;
        return directionalPipes==d.directionalPipes&&outletPairs==d.outletPairs&&collectors==d.collectors&&mirrors==d.mirrors&&headers==d.headers&&
               localCaps==d.localCaps&&freshBranches==d.freshBranches&&returnStart==d.returnStart&&returnCut==d.returnCut&&network==d.network&&variant==d.variant&&external==d.external&&internal==d.internal&&expedited==d.expedited&&
               floor.width==d.floor.width&&floor.height==d.floor.height&&floor.poses==d.floor.poses&&chains==d.chains;
    }

    // Resolve the durable, directed service order against this mapping.
    // The compact chains supplied to allocation are a local projection.
    // They cannot silently choose a different contact on a signed replay.
    void bindOrder(const Problem& p,FactoryState& s,const fcc::logistics::Transport* pinned)const{
        if(chains.size()!=s.circuits.size())throw Blocked("wrong circuit count");
        if(pinned)require(pinned->service.size()==chains.size(),"wrong service count");
        for(size_t i=0;i<chains.size();++i){
            auto& c=s.circuits[i];
            if(c.network&&chains[i]!=c.tracks)throw Blocked("inconsistent network station order");
            if(pinned&&!c.fluid){
                map<fcc::logistics::Station,int> available;
                for(int id:c.tracks)
                    require(available.emplace(stationAddress(p,s.tracks.at(id)),id).second,"ambiguous station binding");
                vector<int> ordered;
                for(auto& visit:pinned->service[i]){
                    auto it=available.find(visit.station);
                    require(it!=available.end()&&pinned->nodes.at(visit.node).material==pinned->contract.index.at(c.key),
                            "unknown transport contact");
                    ordered.push_back(it->second);
                    available.erase(it);
                }
                require(available.empty()&&ordered==chains[i],"inconsistent transport traversal");
                c.tracks=move(ordered);
            }else{
                if(!ranges::is_permutation(chains[i],c.tracks))throw Blocked("invalid track assignment");
                c.tracks=chains[i];
            }
        }
    }

    // Station numbers are local to this mapping. Apply a traversal's
    // orientation edits on the same bank poses before binding any taps.
    template<class Edit>
    void orient(const Mapping& m,Edit edit){
        for(int i=0,id=0;i<int(m.banks.size());++i){
            auto& reversed=floor.poses.at(i).reverse;
            for(int j=0;j<int(m.banks[i].tracks.size());++j,++id)
                edit(id,reversed,j);
        }
    }
};

// Across a remap only the receiving machines and their claims survive.
// Producer rows, stations, traversal and amounts are not fixed by a cut.
using DeliveryTargets=map<string,map<int,SupplyPlan::Goal>>;

// Price one complete assignment at a time. The geometry belongs to the
// trial pose, while rates and shared inventories belong to the mapping.
struct DeliverySpace {
    static int weight(size_t banks){return banks>3?3:2;}
    struct Pin {int bank;array<Point,4> offset;};
    // The placement weight distinguishes 1, 2-3 and 4+ banks. Keeping
    // four distinct ids suffices even when two lots share some banks.
    struct Span {
        int l=INT_MAX,r=INT_MIN,t=INT_MAX,b=INT_MIN;
        array<int,4> banks{};
        size_t count=0;
        void add(int id){
            if(count<banks.size()&&find(banks.begin(),banks.begin()+count,id)==banks.begin()+count)
                banks[count++]=id;
        }
        void add(int id,Point p){
            add(id);
            l=min(l,p.x);r=max(r,p.x);t=min(t,p.y);b=max(b,p.y);
        }
        void include(const Span& a){
            for(size_t i=0;i<a.count;++i)add(a.banks[i]);
            l=min(l,a.l);r=max(r,a.r);t=min(t,a.t);b=max(b,a.b);
        }
        int price()const{return count<2?0:(r-l+b-t)*weight(count);}
    };
    using Labels=WholeLots::Labels;
    enum class Pass { Estimate, Bind, Neighbors };
    struct Domain {
        SupplyPlan::Allocation allocation;
        vector<vector<Pin>> supply,demand;
        vector<Labels> witnesses;
        bool complete=false;
        SupplyGroups groups(const Labels& labels)const{
            return membership(SupplyPlan::groups(allocation.bind(labels)));
        }
        // If the whole-lot search stopped without a witness, the material
        // still has a span. Price that unbound factor during annealing only.
        template<class Locate>
        int estimate(const Locate& locate)const{
            auto options=ranked(locate,Pass::Estimate);
            if(!options.empty())return options.front().first;
            Span net;
            for(auto* sets:{&supply,&demand})for(auto& row:*sets)
                for(auto& p:row)net.add(p.bank,locate(p));
            return net.price();
        }
        static Labels order(const vector<Span>& spans,bool y){
            Labels ids(spans.size());
            iota(ids.begin(),ids.end(),0);
            ranges::stable_sort(ids,{},[&](int i){
                auto& s=spans[i];
                return y?pair{s.t+s.b,s.l+s.r}:pair{s.l+s.r,s.t+s.b};
            });
            return ids;
        }
        // Same two axis sweeps at every pose, including annealing. Only
        // binding and neighborhood expansion need the full contact table.
        template<class Locate>
        vector<pair<int,Labels>> ranked(const Locate& locate,Pass pass=Pass::Bind)const{
            auto project=[&](const auto& rows){
                vector<Span> extents(rows.size());
                for(size_t i=0;i<rows.size();++i)
                    for(auto& p:rows[i])extents[i].add(p.bank,locate(p));
                return extents;
            };
            auto from=project(supply),to=project(demand);
            vector<pair<int,Labels>> result;
            auto offer=[&](const Labels& labels){
                if(ranges::any_of(result,[&](auto& row){return row.second==labels;}))return;
                auto nets=to;
                for(size_t i=0;i<labels.size();++i)nets[labels[i]].include(from[i]);
                int cost=0;
                for(auto& net:nets)cost+=net.price();
                result.emplace_back(cost,labels);
            };
            auto& lots=allocation.lots;
            size_t work=1u<<exactStops;
            bool dense=from.size()<=work/to.size();
            if(!complete)for(bool y:{false,true}){
                auto a=order(from,y),b=order(to,y);
                WholeLots sorted;
                for(int i:a)sorted.amounts.push_back(lots.amounts[i]);
                for(int j:b)sorted.targets.push_back(lots.targets[j]);
                size_t available=pass==Pass::Estimate||dense?0:work;
                for(auto& pick:sorted.choices(available?allocation.width:1,available)){
                    Labels labels(a.size());
                    for(size_t i=0;i<a.size();++i)labels[a[i]]=b[pick[i]];
                    offer(labels);
                }
                if(!dense)work=available;
            }
            // Full repricing uses the union of the actual spans. Pair
            // prices are exact only for one whole lot per destination.
            if(!complete&&dense&&pass!=Pass::Estimate){
                auto price=[&](int i,int j){
                    auto net=to[j];
                    net.include(from[i]);
                    return net.price();
                };
                if(from.size()==to.size()){
                    vector<double> units(from.size(),1);
                    auto allowed=[&](int i,int j){return WholeLots::same(lots.amounts[i],lots.targets[j]);};
                    auto arcs=nearbyDeliveries(units,units,price,0.,allowed);
                    auto submit=[&](const auto& solution){
                        if(solution.size()!=units.size())return;
                        Labels match(units.size());
                        for(auto [i,j,q]:solution)match[i]=j;
                        offer(match);
                    };
                    submit(arcs);
                    if(pass==Pass::Neighbors&&allocation.width>1)
                        submit(exchangeDeliveries(units,units,arcs,price,0.,allowed));
                }else{
                    vector<Labels> preferred;
                    for(size_t i=0;i<from.size();++i){
                        auto& row=preferred.emplace_back(to.size());
                        iota(row.begin(),row.end(),0);
                        ranges::stable_sort(row,{},[&](int j){return price(int(i),j);});
                    }
                    for(auto& labels:lots.choices(allocation.width,work,preferred))offer(labels);
                }
            }
            for(auto& labels:witnesses)offer(labels);
            ranges::stable_sort(result,{},[](const auto& row){return row.first;});
            if(result.size()>allocation.width)result.resize(allocation.width);
            return result;
        }
    };
    map<string,Domain> supports;

    // Machine claims survive both a remap and a local change of poses.
    // In neither case does a claim name the supplier that will serve it.
    static map<string,SupplyPlan> claims(const Mapping& m,const set<string>& focus){
        if(m.p.feeds.empty())return {};
        map<string,SupplyPlan> plans;
        set<string> exclude;
        for(auto& bank:m.banks)for(auto& t:bank.tracks){
            auto users=m.p.feeds.find(t.key);
            if(users==m.p.feeds.end()||m.p.boundary.at(t.key)!=0||m.p.retention.contains(t.key)||
               (!focus.empty()&&!focus.contains(t.key)))continue;
            if(t.dir<0||t.ordered||t.separateInlet||t.separateOutlet){exclude.insert(t.key);continue;}
            auto& plan=plans[t.key];
            for(auto& u:t.taps){
                if(u.machine<0||u.buffer>=0||u.relay>=0||u.chest>=0){exclude.insert(t.key);break;}
                if(u.amount>0)plan.sources.push_back({u.machine,u.machine,u.arm,u.amount});
                else{
                    auto it=users->second.find(m.p.owner.at(u.machine));
                    // Intermediate consumers without a final delivery claim
                    // still need a complete allocation of their own. They
                    // cannot be dropped from the physical balance.
                    plan.add(it==users->second.end()?SupplyPlan::Goal{}:it->second,
                             {u.machine,-1,u.machine,u.arm,-u.amount,-u.amount});
                }
            }
        }
        for(auto& key:exclude)plans.erase(key);
        return plans;
    }
    // At machine resolution, a possible separation may be hidden inside
    // a row. Open it on a new partition, leaving the original available.
    static DeliveryTargets expose(const Mapping& m,Partition& partition,size_t width,const set<string>& focus={}){
        DeliveryTargets targets;
        for(auto& [key,plan]:claims(m,focus)){
            // The witness checks rate balance only. Two adjacent producers
            // may separate at a different pose even if they serve the same
            // destination here. Consumer boundaries follow the actual claims.
            auto a=plan.allocation(plan.legs(),width);
            size_t work=1u<<exactStops;
            auto seed=a.lots.choices(min<size_t>(1,a.width),work);
            if(seed.empty()&&work)continue;
            map<int,int> owner;
            for(auto& w:plan.sources)owner.emplace(w.machine,-1);
            bool distinct=true;
            for(size_t j=0;j<a.routes.size();++j)for(int id:a.routes[j].to)
                if(!owner.emplace(id,int(j)).second)distinct=false;
            if(!distinct)continue;
            for(auto& row:m.graph.rows)for(size_t i=1;i<row.devices.size();++i){
                auto x=owner.find(row.devices[i-1]),y=owner.find(row.devices[i]);
                if(x!=owner.end()&&y!=owner.end()&&(x->second<0||x->second!=y->second))
                    partition.cuts.insert(y->first);
            }
            for(auto& [goal,g]:plan.demands)for(auto& w:g.withdrawals)
                targets[key].emplace(w.machine,goal);
        }
        return targets;
    }

    // Estimate ranks provisional poses. Binding retains the same candidates
    // and may find a better one, but must return a complete allocation.
    template<class Locate>
    int evaluate(const Locate& locate,InternalStations* chosen=nullptr)const{
        int wire=0;
        for(auto& [key,domain]:supports){
            if(!chosen){wire+=domain.estimate(locate);continue;}
            auto options=domain.ranked(locate);
            if(options.empty())throw Blocked("unavailable delivery partition",-1,key);
            wire+=options.front().first;
            (*chosen)[key]=domain.groups(options.front().second);
        }
        return wire;
    }
    InternalStations resolve(const Floorplan& floor)const{
        InternalStations chosen;
        evaluate([&](const Pin& pin){
            auto& pose=floor.poses.at(pin.bank);
            return pose.pos+pin.offset.at(pose.turn);
        },&chosen);
        return chosen;
    }
    // Reconstruct lots from the new physical stations, not from the row
    // split's provisional supplier ids. All pins share their bank's turn.
    static DeliverySpace propose(const Mapping& m,const DeliveryTargets& targets,size_t width,bool taps,
                                 const set<string>& byStation={}){
        DeliverySpace result;
        if(targets.empty()&&byStation.empty())return result;
        map<string,SupplyPlan> plans;
        map<string,SupplyPlan::Routes> withdrawals;
        vector<pair<int,const Track*>> stations;
        for(int i=0;i<int(m.banks.size());++i)for(auto& t:m.banks[i].tracks){
            int id=int(stations.size());
            stations.emplace_back(i,&t);
            auto it=targets.find(t.key);
            if(it==targets.end()&&!byStation.contains(t.key))continue;
            auto& plan=plans[t.key];
            if(it==targets.end()&&t.rate()<0){
                withdrawals[t.key].push_back({{},{id},-t.rate()});
                continue;
            }
            for(auto& u:t.taps){
                if(u.amount>0)plan.sources.push_back({u.machine,id,u.arm,u.amount});
                else{
                    require(it!=targets.end(),"mixed-sign withdrawal station");
                    auto goal=it->second.find(u.machine);
                    if(goal==it->second.end())throw Blocked("changed delivery target",-1,t.key);
                    plan.add(goal->second,{u.machine,i,id,u.arm,-u.amount,-u.amount});
                }
            }
        }
        for(auto& [key,claims]:targets){
            auto& plan=plans[key];
            set<int> bound;
            for(auto& [_,g]:plan.demands)for(auto& w:g.withdrawals)bound.insert(w.machine);
            if(bound.size()!=claims.size())throw Blocked("missing delivery target",-1,key);
        }
        for(auto& [key,plan]:plans){
            Domain domain;
            auto& a=domain.allocation;
            a=plan.allocation(withdrawals.contains(key)?withdrawals.at(key):plan.legs(),width);
            if(!a.width)continue;
            size_t work=1u<<exactStops;
            // One lookahead distinguishes an exhausted set from an exactly
            // full page. Do not rerun a matching when all choices are known.
            domain.witnesses=a.lots.choices(a.width+1,work);
            domain.complete=work&&domain.witnesses.size()<=a.width;
            if(domain.witnesses.size()>a.width)domain.witnesses.pop_back();
            if(domain.complete&&domain.witnesses.empty())continue;
            auto pins=[&](const vector<int>& ids){
                vector<Pin> result;
                auto add=[&](int i,optional<Point> local){
                    auto& bank=m.banks[i];
                    Pin pin{i,{}};
                    for(int r=0;r<4;++r){
                        auto size=bank.box(r);
                        pin.offset[r]=local?bank.position({{},r,{}},*local):Point{size.x/2,size.y/2};
                    }
                    result.push_back(pin);
                };
                for(int id:ids){
                    auto [i,track]=stations.at(id);
                    if(taps)for(auto& tap:track->taps)add(i,tap.p);
                    else add(i,{});
                }
                return result;
            };
            for(auto& ids:a.stations)domain.supply.push_back(pins(ids));
            for(auto& leg:a.routes)domain.demand.push_back(pins(leg.to));
            result.supports.emplace(key,move(domain));
        }
        return result;
    }
    static DeliverySpace build(const Mapping& m,const DeliveryTargets& targets,size_t width,bool taps){
        auto result=propose(m,targets,width,taps);
        for(auto& [key,_]:targets)if(!result.supports.contains(key))
            throw Blocked("no proposed delivery partition",-1,key);
        return result;
    }
};
}
