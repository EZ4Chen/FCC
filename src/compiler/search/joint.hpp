#pragma once
#include "search/regions.hpp"
#include "placement/transport_bound.hpp"
#include <functional>

namespace physical {
// A pose has its own ordered support axes. The zero entry is the preferred
// choice at this pose, not the parent's decision. Expand alternative axes
// before any binding or routing result is known. Each eligible material
// has its own switch for rebuilding its tree, independent of the cuts.
struct JointSearch {
    struct Axis {
        string key;
        vector<SupplyGroups> values;
        bool keep=false;
        size_t size()const{return values.size()+keep;}
        void assign(Reconnection& edit,size_t index)const{
            if(keep&&index==values.size()){
                edit.keys.erase(key);
                return;
            }
            auto& pick=values.at(index);
            if(!pick.empty())edit.groups.emplace(key,pick);
        }
    };
    RegionMove pose;
    vector<Axis> cuts;
    vector<string> trees;
    Combinations pending;
    bool first=true;
    bool done()const{return !first&&pending.pending.empty();}
    RegionMove take(){
        auto next=pose;
        next.reconnect->revisit=!first;
        vector<size_t> index(cuts.size()+trees.size());
        if(!exchange(first,false)){
            auto step=pending.next();
            for(auto [i,j]:step->values)index[i]=j;
            auto [k,n]=step->values.back();
            size_t count=k<cuts.size()?cuts[k].size():2;
            pending.expand(step,true,n+1<count,true);
        }
        auto& edit=*next.reconnect;
        for(size_t i=0;i<cuts.size();++i)cuts[i].assign(edit,index[i]);
        for(size_t i=0;i<trees.size();++i)if(index[cuts.size()+i])
            if(!edit.branches.erase(trees[i]))edit.branches.insert(trees[i]);
        return next;
    }
};

// A neighborhood belongs to one mapping and one installed exterior. Grow
// from the measured bottleneck through incident material factors. Moving
// a bank can change its other deliveries, without moving every customer.
struct JointNeighborhood {
    const Mapping& m;
    shared_ptr<const BoundaryContext> base;
    set<string> focus;
    map<string,const Dependencies::Factor*> materials;
    map<string,vector<Point>> terminals;
    vector<const Track*> tracks;
    DeliverySpace space;
    set<string> branching;
    set<string> bounded;

    // At a newly grouped parent the old station ids no longer have
    // meaning. Contact the new banks by material, choose all poses first
    // and check the final footprint once. A bank may move into a cell
    // vacated by another bank in this same proposal.
    static bool position(Arrangement& d,const Mapping& m,PortSpace::Proposal& proposal,size_t width){
        auto& path=proposal.visit;
        // A complete sampled graph can keep a good floor without drawing
        // the unchanged value separately for every bank coordinate.
        if(path.draw&&!path.choose(JointChoices::Exterior,2))return false;
        set<string> keys;
        for(auto& move:proposal.moves){
            keys.insert(move.key);
            if(!move.other.empty())keys.insert(move.other);
        }
        auto& f=d.floor;
        auto coordinate=[&](int start,int end){
            start=clamp(start,0,end);
            int rank=int(path.choose(JointChoices::Location,size_t(end)+1));
            int radius=min(start,end-start);
            if(rank<=2*radius)return start+(rank%2?(rank+1)/2:-rank/2);
            return start+(start>radius?radius-rank:rank-radius);
        };
        // Touching the material is a good locality preference. A bank
        // outside that set may still occupy a required tile. Allow all
        // owners to vacate their old sites in the same request.
        auto touches=[&](auto& bank){
            return ranges::any_of(bank.tracks,[&](auto& t){return keys.contains(t.key);});
        };
        bool expand=!ranges::all_of(m.banks,touches)&&path.choose(JointChoices::Exterior,2);
        map<int,Pose> targets;
        for(int i=0;i<int(m.banks.size());++i){
            auto& bank=m.banks[i];
            if(!expand&&!touches(bank))continue;
            auto& before=f.poses.at(i);
            auto after=before;
            after.turn=(before.turn+int(path.choose(JointChoices::Orientation,4)))%4;
            auto box=bank.box(after.turn);
            if(box.x>f.width||box.y>f.height)throw Blocked("bank orientation outside port floor",i);
            after.pos={coordinate(before.pos.x,f.width-box.x),coordinate(before.pos.y,f.height-box.y)};
            if(after.turn!=before.turn||after.pos!=before.pos)targets.emplace(i,move(after));
        }
        if(targets.empty())return false;
        if(!BankCells(m,f).compatible(m,f,targets))throw Blocked("joint bank footprint conflict");
        // A moved station participates in other material factors as well.
        // Lift exactly those factors at the new poses. The old support,
        // release for allocation and re-priced supports are siblings.
        set<int> changed;
        for(auto& [id,_]:targets)changed.insert(id);
        auto parent=make_shared<const BoundaryContext>(d,m.dependencies(),0,0);
        RegionMove motion{{parent,move(changed)}};
        motion.targets=move(targets);
        JointNeighborhood live(m,parent,nullptr,keys,width);
        auto affected=live.incident(motion);
        for(auto& key:keys)affected.erase(key);
        if(auto options=live.lift(motion,affected,nullptr)){
            auto& edit=motion.reconnect.emplace();
            for(auto& axis:options->cuts){
                edit.keys.insert(axis.key);
                axis.assign(edit,path.choose(JointChoices::Assignment,axis.size()));
            }
        }
        d=motion.apply();
        d.clearTraversal();
        return true;
    }

    JointNeighborhood(const Mapping& mapping,shared_ptr<const BoundaryContext> parent,const FactoryState* s,
                      set<string> keys,size_t width):
        m(mapping),base(move(parent)),focus(move(keys)){
        for(auto& b:m.banks)for(auto& t:b.tracks)tracks.push_back(&t);
        set<string> byStation;
        for(auto& f:base->graph.factors)if(f.kind==Dependencies::Kind::Material){
            if(f.pins.empty()||tracks.at(f.pins.front().track)->dir<0)continue;
            materials.emplace(f.key,&f);
            set<int> receivers,sources;
            for(auto& pin:f.pins)(pin.flow<0?receivers:sources).insert(pin.track);
            // Eligibility for an actual cut depends on the NEW traversal,
            // belt and port selection. Never ask the old tree for a witness.
            bool onward=m.p.boundary.at(f.key)<0||m.p.entry(f.key).through;
            if(!receivers.empty()&&(receivers.size()>1||onward)&&!m.p.hw.splitters.empty()&&!m.p.retention.contains(f.key))
                branching.insert(f.key);
            if(!receivers.empty()&&!sources.empty()&&m.p.boundary.contains(f.key)&&m.p.boundary.at(f.key)==0&&
               !m.p.retention.contains(f.key)&&ranges::all_of(f.pins,[&](auto& p){return plainStation(*tracks.at(p.track));}))
                bounded.insert(f.key);
            // Independent supply is also meaningful without a metering
            // policy. Give each ordinary receiving station its own demand,
            // without inventing control claims or splitting an inventory.
            if(receivers.size()>1&&sources.size()>1&&!m.p.feeds.contains(f.key)&&bounded.contains(f.key)){
                map<int,int> sinks;
                if(ranges::all_of(f.pins,[&](auto& pin){
                    auto& t=*tracks.at(pin.track);
                    int machine=t.taps.at(pin.tap).machine;
                    return pin.flow>0||sinks.try_emplace(machine,pin.track).first->second==pin.track;
                }))byStation.insert(f.key);
            }
        }
        if(s)for(auto& c:s->circuits)if(!c.fluid){
            if(c.input)terminals[c.key].push_back(c.inlet());
            if(c.output)terminals[c.key].push_back(s->outlet(c));
        }
        DeliveryTargets demands;
        for(auto& [key,plan]:DeliverySpace::claims(m,{}))if(materials.contains(key))
            for(auto& [goal,g]:plan.demands)for(auto& w:g.withdrawals)
                demands[key].emplace(w.machine,goal);
        space=DeliverySpace::propose(m,demands,width,true,byStation);
    }

    set<string> incident(const RegionMove& v)const{
        require(v.state.context==base,"joint displacement belongs to another layout");
        set<string> keys;
        for(int i:v.state.section.banks)for(int k:base->graph.incident.at(i)){
            auto& f=base->graph.factors[k];
            if(f.kind==Dependencies::Kind::Material&&materials.contains(f.key))keys.insert(f.key);
        }
        return keys;
    }
    bool adjustable(const string& key)const{
        return branching.contains(key)||space.supports.contains(key)||
               base->parent.internal.contains(key)||base->parent.external.contains(key);
    }

    // Each page has a single frozen parent. Reuse its prices, and retain
    // the very offers which determined a moved pose's rank in the queue.
    using Rank=pair<long long,double>; // span first, then change in relaxed transport work
    struct Page {
        const JointNeighborhood& owner;
        // Within one frozen mapping all endpoints, lot sizes, orientations
        // of local taps and search widths are fixed. For an internal factor,
        // relative translations and turns of its ordered banks determine
        // both its supply offers and its transportation relaxation.
        using Boundary=vector<array<int,3>>;
        struct Priced {
            vector<pair<int,DeliverySpace::Labels>> offers;
            Rank price;
        };
        map<string,map<Boundary,Priced>> local;
        size_t queries=0,hits=0;
        map<string,Rank> parent;
        Rank change;
    };
    double lower(const string& key,const RegionMove* moved)const{
        TransportBound domain;
        // The mapping has removed direct handoffs. Pool parallel arms of
        // each remaining inventory, even if the binding used separate taps.
        map<pair<int,bool>,size_t> inventory;
        for(auto& pin:materials.at(key)->pins){
            auto& tap=tracks.at(pin.track)->taps.at(pin.tap);
            auto pose=moved?moved->at(pin.bank):base->parent.floor.poses.at(pin.bank);
            auto q=m.banks[pin.bank].position(pose,tap.p);
            auto [it,fresh]=inventory.try_emplace({tap.machine,pin.flow>0},domain.ports.size());
            if(fresh)domain.add({q.x,q.x,q.y,q.y},pin.flow);
            else{
                domain.ports[it->second].include(q.x,q.y);
                domain.rates[it->second]+=pin.flow;
            }
        }
        return domain.lower(1u<<exactStops);
    }
    int sharedSpan(const string& key,const RegionMove* moved)const{
        auto& net=*materials.at(key);
        int l=INT_MAX,r=INT_MIN,t=INT_MAX,b=INT_MIN;
        auto add=[&](Point pt){
            l=min(l,pt.x);r=max(r,pt.x);t=min(t,pt.y);b=max(b,pt.y);
        };
        for(auto& pin:net.pins){
            auto local=tracks.at(pin.track)->taps.at(pin.tap).p;
            auto pose=moved?moved->at(pin.bank):base->parent.floor.poses.at(pin.bank);
            add(m.banks[pin.bank].position(pose,local));
        }
        // Old terminal positions are hints. The binder picks new sockets.
        if(auto it=terminals.find(key);it!=terminals.end())for(auto q:it->second)add(q);
        return (r-l+b-t)*DeliverySpace::weight(net.banks.size());
    }

    // Siblings share the same frozen exterior. Reopening a factor leaves
    // its support free. An independent cut, a new branch and the unchanged
    // assignment do not depend on the outcome of any other sibling.
    optional<JointSearch> lift(const RegionMove& v)const{return lift(v,incident(v),nullptr);}
    optional<JointSearch> lift(const RegionMove& v,const set<string>& keys,Page* page)const{
        require(v.state.context==base&&(!page||&page->owner==this),"inconsistent joint search boundary");
        JointSearch cursor{v};
        auto& edit=cursor.pose.reconnect.emplace();
        if(page)page->change={};
        for(auto& key:keys){
            if(branching.contains(key))cursor.trees.push_back(key);
            auto it=space.supports.find(key);
            auto offers=[&](bool moved)->vector<pair<int,DeliverySpace::Labels>>{
                if(it==space.supports.end())return {};
                return it->second.ranked([&](const DeliverySpace::Pin& p){
                    auto pose=moved?v.at(p.bank):base->parent.floor.poses.at(p.bank);
                    return pose.pos+p.offset[pose.turn];
                },moved?DeliverySpace::Pass::Neighbors:DeliverySpace::Pass::Bind);
            };
            Page::Priced local;
            auto* answer=&local;
            bool compute=true;
            if(page&&bounded.contains(key)&&!terminals.contains(key)){
                auto& banks=materials.at(key)->banks;
                auto origin=v.at(banks.front()).pos;
                Page::Boundary boundary;
                boundary.reserve(banks.size());
                for(int id:banks){
                    auto pose=v.at(id);
                    auto q=pose.pos-origin;
                    boundary.push_back({q.x,q.y,pose.turn});
                }
                auto [cached,fresh]=page->local[key].try_emplace(move(boundary));
                answer=&cached->second;
                compute=fresh;
                ++page->queries;
                page->hits+=!fresh;
            }
            if(compute)answer->offers=offers(true);
            auto& prices=answer->offers;
            if(page){
                auto [prior,fresh]=page->parent.try_emplace(key);
                if(fresh){
                    auto old=offers(false);
                    prior->second.first=old.empty()?sharedSpan(key,nullptr):old.front().first;
                    if(bounded.contains(key))prior->second.second=lower(key,nullptr);
                }
                auto& price=answer->price;
                if(compute){
                    price.first=prices.empty()?sharedSpan(key,&v):prices.front().first;
                    if(bounded.contains(key))price.second=lower(key,&v);
                }
                page->change.first+=price.first-prior->second.first;
                if(bounded.contains(key)){
                    edit.transportLower.emplace(key,price.second);
                    page->change.second+=price.second-prior->second.second;
                }
            }
            bool pinned=base->parent.internal.contains(key)||base->parent.external.contains(key);
            if(prices.empty()&&!pinned&&!branching.contains(key))continue;
            edit.keys.insert(key);
            if(prices.empty()&&!pinned)continue;
            auto& axis=cursor.cuts.emplace_back();
            axis.key=key;
            for(auto& [_,labels]:prices)axis.values.push_back(it->second.groups(labels));
            // The local support page need not contain the old assignment.
            // Keep that choice even when the first new support is cheaper.
            axis.keep=pinned&&(!base->parent.internal.contains(key)||
                ranges::find(axis.values,base->parent.internal.at(key))==axis.values.end());
            axis.values.emplace_back(); // release for normal allocation
            cursor.pending.addAxis();
        }
        if(edit.keys.empty())return {};
        ranges::stable_partition(cursor.trees,[&](auto& k){return focus.contains(k);});
        if(cursor.cuts.empty()&&!cursor.trees.empty()){
            // A shared conflict may require all implicated trees from the
            // very first draw. Each remains independently switchable.
            for(auto& key:cursor.trees)if(focus.contains(key))edit.branches.insert(key);
            if(edit.branches.empty())edit.branches.insert(cursor.trees.front());
        }
        for(size_t i=0;i<cursor.trees.size();++i)cursor.pending.addAxis();
        return cursor;
    }

    // For a fixed assignment each axial span is piecewise linear. Align
    // opposite pins and sample the approach on geometrically spaced scales
    // on the way back to the starting pose. An intervening bank is not an
    // obstacle to *relocation*: only the final footprints have to fit.
    template<class Offer>
    void align(const Dependencies::Pin& p,const Dependencies::Pin& other,Offer emit)const{
        auto& f=base->parent.floor;
        auto at=[&](const Dependencies::Pin& pin){
            auto local=tracks.at(pin.track)->taps.at(pin.tap).p;
            return m.banks[pin.bank].position(f.poses[pin.bank],local);
        };
        auto pose=f.poses[p.bank],target=f.poses[other.bank];
        auto box=m.banks[p.bank].box(pose.turn);
        auto size=m.banks[other.bank].box(target.turn);
        auto shift=at(other)-at(p),gap=target.pos-pose.pos;
        for(int x:{gap.x-box.x,gap.x+size.x})emit(Point{x,shift.y});
        for(int y:{gap.y-box.y,gap.y+size.y})emit(Point{shift.x,y});
        for(bool y:{false,true}){
            int d=y?shift.y:shift.x;
            for(int back=0;back<abs(d);back=back?2*back:1){
                int t=d+(d<0?back:-back);
                emit(y?Point{0,t}:Point{t,0});
            }
        }
    }

    // One probe costs a cursor step plus its incident pins. Always advance
    // the least charged live family. Empty families return all their share.
    // The final probe can occupy the remainder of the page, as before.
    enum Family : size_t { Translation, Rotation, Exchange, Relocation, Families };
    struct Work {
        array<size_t,Families> spent{};
        size_t limited=0,queries=0,hits=0;
        size_t shellWork=0,shellPoses=0;
        void assign(size_t& work,array<function<bool()>,Families> next){
            array<size_t,Families> page{};
            while(work){
                size_t pick=0;
                for(size_t i=1;i<next.size();++i)if(page[i]<page[pick])pick=i;
                if(page[pick]==SIZE_MAX)return;
                auto before=work;
                --work;
                if(!next[pick]()){
                    ++work;
                    page[pick]=SIZE_MAX;
                    continue;
                }
                page[pick]+=before-work;
                spent[pick]+=before-work;
            }
            ++limited;
        }
    };

    // One-step translations close only over actual rigid blockers. A
    // rotation or an exchange is checked as a simultaneous replacement.
    // No sign test on the improvement of any single-coordinate move.
    vector<JointSearch> moves(size_t& work,Work* totals=nullptr)const{
        set<int> seeds;
        for(auto& [key,factor]:materials)if(focus.empty()?adjustable(key):focus.contains(key))
            seeds.insert(factor->banks.begin(),factor->banks.end());
        if(seeds.empty()||!work)return {};
        if(ranges::none_of(materials,[&](auto& pair){return adjustable(pair.first);}))return {};
        auto& f=base->parent.floor;
        BankCells cells(m,f);
        Page page{*this};
        // Producer scheduling is not a new layout preference. Restore
        // the original stable order for equal geometric scores.
        vector<pair<pair<Rank,Family>,JointSearch>> ranked;
        auto consider=[&](RegionMove v,Family family){
            auto keys=incident(v);
            if(ranges::none_of(keys,[&](auto& key){return adjustable(key);}))return;
            // Charge the shared proposal page for the incident pins. A
            // plant-wide factor costs more to project than a local pair.
            for(auto& key:keys)work-=min(work,materials.at(key)->pins.size());
            if(auto choice=lift(v,keys,&page))ranked.emplace_back(pair{page.change,family},move(*choice));
        };
        auto relative=[&](map<int,Pose> targets,Family family){
            if(!cells.compatible(m,f,targets))return;
            set<int> banks;
            for(auto& [i,_]:targets)banks.insert(i);
            consider({{base,move(banks)},{},0,false,move(targets)},family);
        };

        // Lazy cursors: a large net never materializes all bank pairs or
        // all port pairs simply to divide up a small work allowance.
        set<set<int>> seen;
        auto translate=[&,it=seeds.begin(),direction=0]()mutable{
            if(direction==4)return false;
            auto dir=delta[direction];
            set<int> group{*it};
            if(cells.expand(m,f,group,dir)&&seen.insert(group).second)
                consider({{base,move(group)},dir},Translation);
            if(++it==seeds.end()){++direction;it=seeds.begin();seen.clear();}
            return true;
        };
        auto rotateBank=[&,it=seeds.begin(),turn=1]()mutable{
            if(it==seeds.end())return false;
            auto v=f.poses[*it];v.turn=(v.turn+turn)%4;
            relative({{*it,v}},Rotation);
            if(++turn==4){turn=1;++it;}
            return true;
        };
        set<pair<int,int>> pairs;
        auto swapBanks=[&,it=materials.begin(),a=size_t(0),b=size_t(1)]()mutable{
            while(it!=materials.end()){
                auto& [key,net]=*it;
                if(a+1>=net->banks.size()||(focus.empty()?!adjustable(key):!focus.contains(key))){
                    ++it;a=0;b=1;continue;
                }
                int i=net->banks[a],j=net->banks[b];
                if(++b==net->banks.size())b=++a+1;
                if(!pairs.emplace(i,j).second)continue;
                auto left=f.poses[i],right=f.poses[j];
                swap(left.pos,right.pos);
                relative({{i,left},{j,right}},Exchange);
                return true;
            }
            return false;
        };
        set<pair<int,Point>> shifts;
        deque<pair<int,Pose>> targets;
        vector<const Dependencies::Pin*> sides[2];
        auto relocate=[&,it=materials.begin(),i=size_t(0),j=size_t(0)]()mutable{
            if(!targets.empty()){
                relative({targets.front()},Relocation);targets.pop_front();
                return true;
            }
            while(it!=materials.end()){
                auto& pins=it->second->pins;
                if(!i&&!j)for(auto& p:pins)sides[p.flow>0].push_back(&p);
                if(i==pins.size()){
                    ++it;i=j=0;sides[0].clear();sides[1].clear();continue;
                }
                auto& p=pins[i];
                auto& opposite=sides[p.flow<0];
                if(!seeds.contains(p.bank)||j==opposite.size()){++i;j=0;continue;}
                auto& other=*opposite[j++];
                if(other.bank!=p.bank)align(p,other,[&](Point step){
                    if(abs(step.x)+abs(step.y)<2||!shifts.emplace(p.bank,step).second)return;
                    auto moved=f.poses[p.bank];
                    moved.pos=moved.pos+step;
                    targets.emplace_back(p.bank,moved);
                });
                return true; // charge this port pair separately from its poses
            }
            return false;
        };
        Work local;
        auto& spent=totals?*totals:local;
        spent.assign(work,{translate,rotateBank,swapBanks,relocate});
        spent.queries+=page.queries;
        spent.hits+=page.hits;
        ranges::stable_sort(ranked,{},[](auto& entry){return entry.first;});
        vector<JointSearch> result;
        result.reserve(ranked.size());
        for(auto& [cost,v]:ranked)result.push_back(move(v));
        return result;
    }
};

// A scored page is a priority order, not the domain of placements. Keep
// a lazy cursor at a successful center too. Intermediate displacements do
// not have to route. Only the simultaneous final rigid cells must fit.
struct PoseDomain {
    using Key=vector<array<int,4>>;
    shared_ptr<const BoundaryContext> base;
    set<Key> priced;
    optional<MotionDomain> shell;
    optional<RegionMove> waiting;
    size_t pins=0;
    static Key key(const RegionMove& v){
        Key out;
        for(int id:v.state.section.banks){
            auto x=v.at(id);
            out.push_back({id,x.pos.x,x.pos.y,x.turn});
        }
        return out;
    }
    explicit PoseDomain(const JointNeighborhood& from,const vector<JointSearch>& page):base(from.base){
        for(auto& cursor:page)priced.insert(key(cursor.pose));
    }
    bool done()const{return !waiting&&shell&&shell->done();}
    optional<JointSearch> next(const Mapping& m,size_t& work,size_t width){
        if(!work)return {};
        if(!shell)shell.emplace(m,base,vector<Point>{});
        if(!waiting){
            do{
                waiting=shell->take(m,work,true);
                if(!waiting)return {};
            }while(priced.contains(key(*waiting)));
            set<int> touched;
            for(int i:waiting->state.section.banks)for(int j:base->graph.incident.at(i)){
                const auto& factor=base->graph.factors[j];
                if(factor.kind==Dependencies::Kind::Material&&touched.insert(j).second)pins+=factor.pins.size();
            }
        }
        // Paying a long frontier can span pages. Do not send a partially
        // priced position to the binder or forget its place in the product.
        size_t used=min(work,pins);
        work-=used;pins-=used;
        if(pins)return {};
        auto pose=move(*waiting);waiting.reset();
        JointNeighborhood graph(m,base,nullptr,{},width);
        if(auto cursor=graph.lift(pose))return cursor;
        // A bank need not carry an adjustable pin to block a route.
        // It still has one physical pose with ordinary rebinding.
        pose.reconnect.emplace();
        return JointSearch{move(pose)};
    }
};

// A prepared station order, a regional edit and a relocated outlet are
// alternative visits to physical search. A new motion must not reset the
// age of an already waiting interface. Within a fixed queue a continuously
// eligible family can lose at most one turn to each other family.
struct BoundaryTurns {
    enum Family { Stations, Region, Outlet };
    array<size_t,3> waiting{};
    Family next(bool station,bool region,bool outlet,bool preferStation){
        array available{station,region,outlet};
        Family selected=station&&(preferStation||!region)?Stations:region?Region:Outlet;
        for(auto k:{Stations,Region,Outlet})
            if(available[k]&&waiting[k]>waiting[selected])selected=k;
        for(auto k:{Stations,Region,Outlet})
            waiting[k]=available[k]&&k!=selected?waiting[k]+1:0;
        return selected;
    }
};

struct BoundaryQueue {
    BoundaryTurns turns;
    deque<StationSearch> orders;
    vector<OutletProbe> outlets;
    vector<RegionMove> regions;
    deque<MotionDomain> motions;
    deque<JointSearch> joint,revisits;
    deque<PoseDomain> domains;
    bool widen=false;
    size_t diagonal=0;
    vector<SupplyDomain> cuts;
    deque<PoleDomain> grids;
    int lastVisit=-1;
    size_t pendingJoint()const{return joint.size()+revisits.size();}
    bool empty()const{
        return orders.empty()&&outlets.empty()&&regions.empty()&&motions.empty()&&!pendingJoint()&&domains.empty()&&cuts.empty()&&grids.empty();
    }
    size_t openJoint(const JointNeighborhood& domain,const vector<RegionMove>& moves){
        auto before=joint.size();
        for(auto it=moves.rbegin();it!=moves.rend();++it)
            if(auto cursor=domain.lift(*it))joint.push_front(move(*cursor));
        return joint.size()-before;
    }
    // All active proposal families draw from one page. A wide bus must
    // not use the entire remaining station or displacement cursor budget.
    size_t generate(const JointNeighborhood& domain,size_t& work,size_t slots,JointNeighborhood::Work& totals,
                    bool center=false){
        size_t budget=work/(1+!orders.empty()+!motions.empty());
        // An alternate connection costs one cursor step per trial at
        // most. Leave room on this same page for that diagonal as well.
        budget-=min(budget/2,slots);
        size_t remaining=budget;
        auto moves=domain.moves(remaining,&totals);
        work-=budget-remaining;
        if(center&&ranges::any_of(domain.materials,[&](auto& entry){return domain.adjustable(entry.first);}))
            domains.emplace_back(domain,moves);
        for(auto it=moves.rbegin();it!=moves.rend();++it)joint.push_front(move(*it));
        return moves.size();
    }
    // At most one new pose per diagonal. Alternate scored and wider
    // poses, cycling the frozen exteriors even after an unsuccessful page.
    template<class Rows>
    void expandPose(Rows rows,size_t& work,size_t width,JointNeighborhood::Work& totals){
        if(!work||diagonal||domains.empty())return;
        if(!widen&&!joint.empty()){widen=true;return;}
        widen=false;
        auto domain=move(domains.front());domains.pop_front();
        auto& m=rows(domain.base->parent);
        size_t live=1+!joint.empty()+!revisits.empty()+!orders.empty()+!motions.empty();
        size_t grant=(work+live-1)/live,remaining=grant;
        if(auto next=domain.next(m,remaining,width)){
            joint.push_front(move(*next));
            ++totals.shellPoses;
        }
        totals.shellWork+=grant-remaining;
        work-=grant-remaining;
        if(!domain.done())domains.push_back(move(domain));
    }
    // On a frozen page visit (pose rank, connection rank) by increasing
    // sum: 00, 10, 01, 20, 11, 02, ... . Open one new pose per diagonal
    // and advance every older one once. No Cartesian product in memory.
    bool readyJoint(size_t work)const{return !joint.empty()||(work&&!revisits.empty());}
    RegionMove advanceJoint(deque<JointSearch>& from){
        auto cursor=move(from.front());from.pop_front();
        auto step=cursor.take();
        if(!cursor.done())revisits.push_back(move(cursor));
        return step;
    }
    RegionMove takeFresh(){
        if(!diagonal)diagonal=revisits.size();
        return advanceJoint(joint);
    }
    RegionMove takeJoint(size_t& work){
        if(!work||(!diagonal&&!joint.empty()))return takeFresh();
        if(diagonal)--diagonal;
        --work;
        return advanceJoint(revisits);
    }
    optional<RegionMove> redirect(const BoundaryState& from,const string& key){
        // Project the same diagonal order onto the implicated material.
        // A failed control site is not evidence against other geometries
        // of this topology, nor against another topology at this site.
        auto related=[&](const JointSearch& cursor){
            return cursor.pose.state.context==from.context&&cursor.pose.reconnect->keys.contains(key);
        };
        auto next=ranges::find_if(revisits,related);
        if(size_t(next-revisits.begin())>=diagonal){
            auto fresh=ranges::find_if(joint,related);
            if(fresh!=joint.end()){
                rotate(joint.begin(),fresh,fresh+1);
                return takeFresh();
            }
        }else --diagonal;
        if(next==revisits.end())return {};
        rotate(revisits.begin(),next,next+1);
        return advanceJoint(revisits);
    }
};
}
