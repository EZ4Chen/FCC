#pragma once
#include "placement/coverage.hpp"
#include "search/measure.hpp"
#include "../reuse.hpp"

namespace physical {
// Origins are the top-left occupied tile, not blueprint centres. Two
// rectangles must overlap strictly after expanding the tower by its radius.
inline bool illuminates(Point q,const Beacon& b,Point origin,Point extent){
    return q.x<origin.x+extent.x+b.radius&&q.x+b.side+b.radius>origin.x&&
           q.y<origin.y+extent.y+b.radius&&q.y+b.side+b.radius>origin.y;
}

// A forbidden footprint is local to a receiver, before floor rotation.
// This keeps the choice stable across repacking, bank merges and replay.
using BeaconExclusions=map<int,set<pair<int,int>>>;

// A bank poses and rotates machines, inserters and their effect sources as
// one unit. Its local solution is not a certificate for a placed factory.
template<class Bank>
inline bool coverBank(const Problem& p,Bank& bank,bool align,int stripX,bool mixed,const BeaconExclusions& avoid){
    if(p.beacons.empty())return true;
    auto* stats=BeaconWork::active;
    Timer timer(stats?&stats->search:nullptr);
    if(stats)++stats->searches;
    const int n=int(bank.devices.size());
    vector<int> need;
    set<int> kinds;
    for(auto& [id,m]:bank.devices){
        auto& line=p.module(id);
        need.push_back(line.beaconCount);
        if(line.beacon>=0)kinds.insert(line.beacon);
    }
    if(kinds.empty())return true;
    require(n<=64,"beacon row exceeds device mask");
    // Keep both possible ends of each reversible track free. A tower may
    // span an underground path, but never an arm, tap, pipe or surface belt.
    set<Point> fixed;
    auto mark=[&](Point q,int side){
        for(int y=0;y<side;++y)for(int x=0;x<side;++x)fixed.insert(q+Point{x,y});
    };
    for(auto& [id,m]:bank.devices){
        auto d=p.module(id).extent(m.turn);
        for(int y=0;y<d.y;++y)for(int x=0;x<d.x;++x)fixed.insert(m.origin+Point{x,y});
    }
    for(auto& a:bank.assets)mark(a.p,p.hw.side(a.name));
    for(auto& c:bank.charges)for(auto& a:c.equipment){
        mark(a.p,p.hw.side(a.name));
        if(p.hw.twoTiles(a.name))fixed.insert(secondCell(a.p,a.dir));
    }
    for(auto& t:bank.tracks){
        for(auto& u:t.taps){
            fixed.insert(u.p);
            if(t.bypass!=Point{})fixed.insert(u.p+t.bypass);
        }
        for(auto q:t.manifold)fixed.insert(q);
        if(t.mate>=0&&t.inletLane<0){fixed.insert(t.feed);fixed.insert(t.feed+delta[t.entry]);}
        if(t.dir<0||t.taps.empty())continue;
        Point d=delta[t.dir],a=t.taps.front().p,z=t.taps.back().p;
        int length=(z.x-a.x)*d.x+(z.y-a.y)*d.y;
        set<Point> below;
        for(size_t j=1;j<t.taps.size();++j)if(t.taps[j-1].bridges(t.taps[j])){
            auto q=t.taps[j-1].p;
            for(int i=1;i<distance(q,t.taps[j].p);++i)below.insert(q+d*i);
        }
        for(int i=min(0,length)-1;i<=max(0,length)+1;++i)
            if(!below.contains(a+d*i))fixed.insert(a+d*i);
    }
    using Site=BeaconSite;
    vector<Site> sites;
    for(int type:kinds){
        auto& b=p.beacons[type];
        int gap=b.side+b.radius-1;
        Point lo=bank.size,hi{};
        for(auto& [id,m]:bank.devices)if(p.module(id).beacon==type){
            int d=p.module(id).size+b.radius-1;
            lo={min(lo.x,m.origin.x-gap),min(lo.y,m.origin.y-gap)};
            hi={max(hi.x,m.origin.x+d),max(hi.y,m.origin.y+d)};
        }
        if(stripX>=0){
            lo.x=max(lo.x,stripX);hi.x=min(hi.x,stripX);
            if(!mixed){lo.y=max(lo.y,0);hi.y=min(hi.y,bank.size.y-b.side);}
        }
        for(int x=lo.x;x<=hi.x;++x)for(int y=lo.y;y<=hi.y;++y){
            Point q{x,y};
            uint64_t hit=0;
            for(int i=0;i<n;++i){
                auto& [id,m]=bank.devices[i];
                if(!illuminates(q,b,m.origin,p.module(id).extent(m.turn)))continue;
                if(!avoid.empty()){
                    auto it=avoid.find(id);
                    auto d=q-m.origin;
                    if(it!=avoid.end()&&it->second.contains({d.x,d.y})){hit=0;break;}
                }
                if(p.module(id).beacon!=type){
                    // Incidental receivers do not request a tower. Only the
                    // complete placed field determines the incidental effect.
                    auto& receiver=p.module(id);
                    if(p.optimizeBeacons&&ranges::any_of(receiver.exposure,[&](auto& f){return ranges::find(f.first,type)!=f.first.end();}))continue;
                    hit=0;break;
                }
                hit|=uint64_t(1)<<i;
            }
            if(!hit)continue;
            bool clear=true;
            for(int j=0;j<b.side&&clear;++j)for(int i=0;i<b.side;++i)
                if(fixed.contains(q+Point{i,j})){clear=false;break;}
            if(!clear)continue;
            int area=(max(bank.size.x,x+b.side)-min(0,x))*(max(bank.size.y,y+b.side)-min(0,y));
            // Promote full-length side strips on a repeatable lattice for
            // crowded banks. Short rows also try the compact end positions.
            int phase=(x==lo.x||x==hi.x)?((y-lo.y)%b.side==0?0:2):
                (y==lo.y||y==hi.y)&&x>=lo.x+b.side&&x<=hi.x-b.side&&(x-lo.x)%b.side==0?1:3;
            sites.push_back({q,type,b.side,area,phase,hit});
        }
    }
    if(sites.empty())return false;
    bool strips=align||*ranges::max_element(need)>=6;
    ranges::sort(sites,[&](const Site& a,const Site& b){
        auto rank=[&](const Site& v){
            return tuple{-popcount(v.hit),strips?v.phase:0,v.area,v.phase,v.q.y,v.q.x,v.type};
        };
        return rank(a)<rank(b);
    });
    vector<vector<int>> choices(n);
    auto each=[](uint64_t mask,auto fn){
        while(mask){fn(countr_zero(mask));mask&=mask-1;}
    };
    for(int j=0;j<int(sites.size());++j)each(sites[j].hit,[&](int i){choices[i].push_back(j);});
    // A bounded exact multicover. Branch on the first unsatisfied machine,
    // trying the most shared footprints first. Never accept a partial cover.
    vector<int> selected,best;
    uint64_t full=0;
    for(int i=0;i<n;++i)if(!need[i])full|=uint64_t(1)<<i;
    int budget=16000;
    const int maxHits=popcount(sites.front().hit);
    auto search=[&](auto&& self,int pivot,int begin,int remaining)->void{
        if(!remaining){best=selected;return;}
        if(!best.empty()&&int(selected.size())+(remaining+maxHits-1)/maxHits>=int(best.size()))return;
        while(pivot<n&&!need[pivot]){++pivot;begin=0;}
        if(pivot==n)return;
        auto& options=choices[pivot];
        for(int k=begin;k+need[pivot]<=int(options.size());++k){
            if(--budget<0)return;
            int j=options[k];const auto& a=sites[j];
            if(a.hit&full)continue;
            if(ranges::any_of(selected,[&](int z){return a.intersects(sites[z]);}))continue;
            auto previous=full;
            each(a.hit,[&](int i){if(!--need[i])full|=uint64_t(1)<<i;});
            selected.push_back(j);
            self(self,pivot,k+1,remaining-popcount(a.hit));
            selected.pop_back();
            each(a.hit,[&](int i){++need[i];});
            full=previous;
            if(!best.empty()&&int(selected.size())+(remaining+maxHits-1)/maxHits>=int(best.size()))return;
        }
    };
    search(search,0,0,accumulate(need.begin(),need.end(),0));
    if(mixed&&p.optimizeBeacons)mixCoverage(p,bank,sites,stripX,best);
    if(best.empty())return false;
    Point origin{},hi=bank.size;
    for(int j:best){
        auto& a=sites[j];auto& spec=p.beacons[a.type];
        Asset tower{a.q,spec.name,0,0,{}};
        tower.beacon=a.type;
        bank.assets.push_back(move(tower));
        origin={min(origin.x,a.q.x),min(origin.y,a.q.y)};
        hi={max(hi.x,a.q.x+a.side),max(hi.y,a.q.y+a.side)};
    }
    bank.size=hi-origin;
    for(auto& [id,m]:bank.devices)m.origin=m.origin-origin;
    for(auto& a:bank.assets)a.p=a.p-origin;
    for(auto& t:bank.tracks){
        for(auto& u:t.taps)u.p=u.p-origin;
        for(auto& q:t.manifold)q=q-origin;
        if(t.mate>=0&&t.inletLane<0)t.feed=t.feed-origin;
    }
    for(auto& u:bank.deposits)u.p=u.p-origin;
    for(auto& c:bank.charges)for(auto& a:c.equipment)a.p=a.p-origin;
    return true;
}

// The outside belt on a production face can pass beneath a tower. Slide
// two pickups along their own machines, keeping the reach, flow, order
// and lane unchanged. Global terminals and special-purpose arms stay put.
template<class Bank>
inline bool openFace(const Problem& p,Bank& b,int track,int side){
    auto& t=b.tracks[track];
    if(t.dir<0||t.ordered||t.mate>=0||t.inletGroup>=0||t.underArms||t.taps.size()<4)return false;
    Point axis=delta[t.dir];
    auto offsets=[&](Tap& u,int sign){
        vector<int> out;
        if(u.arm<0||u.machine<0||u.chest>=0||u.buffer>=0)return out;
        auto& arm=b.assets[u.arm];
        if(arm.stroke.active()||arm.dir%2==t.dir%2)return out;
        auto it=ranges::find_if(b.devices,[&](auto& v){return v.first==u.machine;});
        if(it==b.devices.end())return out;
        Point at=(u.amount<0?arm.drop(p.hw):arm.pickup(p.hw))-it->second.origin;
        for(int k=0;;++k){
            Point step=axis*(k*sign),q=at+step;
            auto d=p.module(u.machine).extent(it->second.turn);
            if(min(q.x,q.y)<0||q.x>=d.x||q.y>=d.y)break;
            if(k&&ranges::any_of(b.assets,[&](const Asset& a){return a.p==arm.p+step;}))continue;
            out.push_back(k*sign);
        }
        return out;
    };
    bool opened=false;
    for(size_t j=2;j+1<t.taps.size();++j){
        auto& a=t.taps[j-1];auto& z=t.taps[j];
        if(a.machine==z.machine||ranges::count(t.taps,a.machine,&Tap::machine)!=1||
           ranges::count(t.taps,z.machine,&Tap::machine)!=1)continue;
        auto left=offsets(a,-1),right=offsets(z,1);
        int lo=0,hi=0,best=INT_MAX;
        for(int x:left)for(int y:right){
            int len=distance(a.p,z.p)+y-x;
            if(len<side+1||len>p.hw.channels.reach||len>=best||
               distance(t.taps[j-2].p,a.p)<=-x||distance(z.p,t.taps[j+1].p)<=y)continue;
            lo=x;hi=y;best=len;
        }
        if(best==INT_MAX)continue;
        auto shift=[&](Tap& u,int move){
            u.p=u.p+axis*move;
            auto& arm=b.assets[u.arm];arm.p=arm.p+axis*move;
        };
        shift(a,lo);shift(z,hi);
        a.across=z.machine;
        opened=true;
        ++j;
    }
    return opened;
}

template<class Bank>
inline bool placeBeacons(const Problem& p,Bank& bank,const BeaconExclusions& avoid,bool align,int stripX=-1,bool mixed=false){
    if(!mixed||!p.optimizeBeacons||stripX>=0||bank.devices.size()<4||!bank.direct.empty()||
       !bank.charges.empty()||!bank.deposits.empty())
        return coverBank(p,bank,align,stripX,mixed,avoid);
    int kind=p.module(bank.devices.front().first).beacon;
    if(kind<0||ranges::any_of(bank.devices,[&](auto& v){return p.module(v.first).beacon!=kind;}))
        return coverBank(p,bank,align,stripX,mixed,avoid);
    Bank best=bank;
    bool found=coverBank(p,best,align,stripX,mixed,avoid);
    auto rank=[](const Bank& b){
        return pair{ranges::count_if(b.assets,[](auto& a){return a.beacon>=0;}),b.size.x*b.size.y};
    };
    for(int i=0;i<int(bank.tracks.size());++i){
        if(bank.tracks[i].taps.size()<4)continue;
        Bank candidate=bank;
        if(!openFace(p,candidate,i,p.beacons[kind].side)||!coverBank(p,candidate,align,stripX,mixed,avoid))continue;
        if(!found||rank(candidate)<rank(best)){best=move(candidate);found=true;}
    }
    if(found)bank=move(best);
    return found;
}

struct Field {
    int asset;
    vector<int> receivers;
};
inline vector<Module::Field> beaconHits(const Problem& p,const FactoryState& s,vector<Field>* fields=nullptr,int* singles=nullptr){
    auto* stats=BeaconWork::active;
    Timer timer(stats?&stats->fields:nullptr);
    if(stats)++stats->queries;
    vector<Module::Field> count(s.machines.size());
    // Prune by the actual placed X interval before testing rectangles.
    // This is also used on unsuccessful trials, before detailed routing.
    vector<pair<int,int>> local;
    auto& byX=stats&&fcc::reuseEnabled()?stats->columns:local;
    int widest=0,eligible=0;
    auto receiver=[&](int i){return !p.module(i).thermal&&!p.module(i).maturation;};
    for(int i=0;i<int(count.size());++i)if(receiver(i)){
        ++eligible;widest=max(widest,p.module(i).size);
    }
    // The sorted index depends only on receiver IDs and their relative X.
    // Re-read Y, extents, tower type, pitch and all field effects below.
    int origin=s.machines.empty()?0:s.machines.front().origin.x;
    auto x=[&](int i){return s.machines[i].origin.x-origin;};
    if(stats&&eligible&&int(byX.size())==eligible&&ranges::all_of(byX,[&](auto entry){
        auto [col,i]=entry;
        return i<int(count.size())&&receiver(i)&&x(i)==col;
    }))++stats->indexHits;
    else{
        byX.clear();byX.reserve(eligible);
        for(int i=0;i<int(count.size());++i)if(receiver(i))byX.emplace_back(x(i),i);
        ranges::sort(byX);
    }
    Point pitch=p.repeatAxis==0?Point{0,s.height}:Point{s.width,0};
    int copies=p.repeatAxis<0?0:1;
    for(int id=0;id<int(s.assets.size());++id){
        auto& a=s.assets[id];
        if(a.beacon<0)continue;
        if(fields)fields->push_back({id,{}});
        auto& b=p.beacons.at(a.beacon);
        require(a.name==b.name,"wrong beacon prototype");
        int hits=0;
        for(int k=-copies;k<=copies;++k){
            Point q=a.p+pitch*k;
            auto first=ranges::lower_bound(byX,pair{q.x-origin-b.radius-widest+1,0});
            for(auto it=first;it!=byX.end()&&it->first<q.x-origin+b.side+b.radius;++it){
                int i=it->second;
                auto& m=p.module(i);
                if(!illuminates(q,b,s.machines[i].origin,m.extent(s.machines[i].turn)))continue;
                // Import and measurement account for towers within one
                // blueprint. A neighbour copy must not change its effects.
                if(k||(!p.optimizeBeacons&&m.beacon!=a.beacon))throw Blocked(Conflict::Beacon,"beacon interference",-1,m.key);
                if(fields)fields->back().receivers.push_back(i);
                count[i].push_back(a.beacon);
                ++hits;
            }
        }
        if(!hits)throw Blocked(Conflict::Beacon,"unused beacon");
        if(singles&&hits==1)++*singles;
    }
    for(auto& field:count)ranges::sort(field);
    return count;
}

inline int checkBeacons(const Problem& p,const FactoryState& s){
    if(p.beacons.empty())return 0;
    int singles=0;
    auto count=beaconHits(p,s,nullptr,&singles);
    for(int i=0;i<int(count.size());++i){
        auto& m=p.module(i);
        if(int(count[i].size())!=s.machines[i].coverage(m)||m.effect(count[i])!=s.machines[i].rating(m))
            throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
    }
    return singles;
}

// Before routing, only row equipment and startup sites have asset IDs.
// Track and machine IDs stay unchanged when the equipment is compacted.
inline void removeTowers(FactoryState& s,vector<int>& index){
    int kept=0;
    for(int i=0;i<int(index.size());++i)if(index[i]>=0){
        if(i!=kept)s.assets[kept]=move(s.assets[i]);
        index[i]=kept++;
    }
    s.assets.resize(kept);
    auto rebase=[&](int& id){if(id>=0)id=index.at(id);};
    auto remap=[&](Tap& t){for(int* id:{&t.arm,&t.chest,&t.buffer,&t.relay,&t.sorted})rebase(*id);};
    for(auto& t:s.tracks)for(auto& u:t.taps)remap(u);
    for(auto& u:s.deposits)remap(u);
    for(auto& d:s.direct)rebase(d.arm);
    for(auto& x:s.charges){rebase(x.arm);rebase(x.box);rebase(x.indicator);}
    for(auto& x:s.sorters){rebase(x.box);rebase(x.relay);}
    auto& c=s.collection;
    for(auto& x:c.sources){rebase(x.belt);rebase(x.arm);}
    for(auto& x:c.links){rebase(x.from);rebase(x.to);}
    for(int& id:c.belts)rebase(id);
    for(int& id:c.stages)rebase(id);
    auto remapKeys=[&](auto& tab){
        auto old=move(tab);tab.clear();
        for(auto& [id,value]:old)tab.emplace(index.at(id),move(value));
    };
    remapKeys(c.filters);remapKeys(c.outlets);
}

// The installed rows know the machine poses and fixed transport cells.
// Replace two disjoint, identical fields only if one footprint reproduces
// their complete receiver set. The new layout still has to route and win.
using SharedTower=array<int,4>; // two source assets and the offset from the first
template<class Grid>
inline optional<SharedTower> proposeSharedTower(const Problem& p,const FactoryState& s,Grid& fixed,
                                        const FactoryState& installed,const BeaconExclusions& avoid){
    vector<Field> fields;
    beaconHits(p,s,&fields);
    int widest=0;
    for(auto& m:p.modules)widest=max(widest,m.size);
    ranges::sort(fields,{},[&](auto& f){return s.assets[f.asset].p;});
    for(auto q:s.serviceStrip)fixed.wall.at(fixed.index(q))=1;
    vector<bool> used(fixed.n);
    for(auto& a:installed.assets){
        int side=p.hw.side(a.name);
        for(int x=0;x<side;++x)for(int y=0;y<side;++y)used[fixed.index(a.p+Point{x,y})]=true;
        if(a.branchSide)used[fixed.index(a.other())]=true;
        if(p.hw.twoTiles(a.name))used[fixed.index(secondCell(a.p,a.dir))]=true;
    }
    // A single local move lets the router diagnose its effect in isolation.
    // Minimise disruption of the actual routed plant before using free space.
    pair<int,int> least{INT_MAX,INT_MAX};
    optional<SharedTower> best;
    for(size_t i=0;i<fields.size();++i){
        auto& left=fields[i];
        auto& a=s.assets[left.asset];
        auto& b=p.beacons.at(a.beacon);
        int reach=b.side+b.radius-1,span=2*(reach+widest+b.radius-1);
        for(size_t j=i+1;j<fields.size();++j){
            auto& right=fields[j];
            auto& z=s.assets[right.asset];
            if(z.p.x-a.p.x>span)break;
            if(a.beacon!=z.beacon||abs(a.p.y-z.p.y)>span)continue;
            Point lo{},hi{s.width-b.side,s.height-b.side};
            set<int> receivers;
            auto intersect=[&](int id){
                if(avoid.contains(id)||!receivers.insert(id).second)return false;
                Point q=s.machines[id].origin;
                int d=p.module(id).size+b.radius-1;
                lo={max(lo.x,q.x-reach),max(lo.y,q.y-reach)};
                hi={min(hi.x,q.x+d),min(hi.y,q.y+d)};
                return lo.x<=hi.x&&lo.y<=hi.y;
            };
            if(!ranges::all_of(left.receivers,intersect)||!ranges::all_of(right.receivers,intersect))continue;
            auto inside=[&](Point d){return min(d.x,d.y)>=0&&max(d.x,d.y)<b.side;};
            for(int x=lo.x;x<=hi.x;++x)for(int y=lo.y;y<=hi.y;++y){
                Point q{x,y};
                int added=0,displaced=0;
                bool clear=true;
                for(int u=0;u<b.side&&clear;++u)for(int v=0;v<b.side;++v){
                    auto cell=q+Point{u,v};
                    if(inside(cell-a.p)||inside(cell-z.p))continue;
                    if(fixed.wall[fixed.index(cell)])clear=false;
                    displaced+=used[fixed.index(cell)];
                    ++added;
                }
                if(!clear||pair{displaced,added}>=least)continue;
                for(int id=0;id<int(s.machines.size());++id){
                    auto& m=p.module(id);
                    if(!m.thermal&&!m.maturation&&illuminates(q,b,s.machines[id].origin,m.extent(s.machines[id].turn))&&
                       !receivers.contains(id)){clear=false;break;}
                }
                if(clear){
                    least={displaced,added};
                    best=SharedTower{left.asset,right.asset,x-a.p.x,y-a.p.y};
                }
            }
        }
    }
    return best;
}

inline void shareTowerSite(const Problem& p,FactoryState& s,SharedTower move){
    auto [a,z,dx,dy]=move;
    if(a==z||min(a,z)<0||max(a,z)>=int(s.assets.size())||s.assets[a].beacon<0||
       s.assets[a].beacon!=s.assets[z].beacon||dx< -s.width||dx>s.width||dy< -s.height||dy>s.height)
        throw Blocked(Conflict::Beacon,"beacon pair unavailable");
    int side=p.beacons.at(s.assets[a].beacon).side;
    auto q=s.assets[a].p+Point{dx,dy};
    if(min(q.x,q.y)<0||q.x>s.width-side||q.y>s.height-side)
        throw Blocked(Conflict::Beacon,"beacon outside site");
    auto original=beaconHits(p,s);
    s.assets[a].p=q;
    vector<int> index(s.assets.size());
    index[z]=-1;
    removeTowers(s,index);
    if(beaconHits(p,s)!=original)throw Blocked(Conflict::Beacon,"beacon coverage");
}

// The field is known only after packing. A faster receiver may need a
// second hand on the very same track. Keep the inlet, work and total
// withdrawal fixed. Never turn a shared or metered tap into two jobs.
inline bool sharePickup(const Problem& p,FactoryState& s,Track& t,int index,const Asset& hand){
    auto tap=t.taps[index];
    if(t.ordered||t.mate>=0||t.intakeOrder||t.underArms||t.separateInlet||t.separateOutlet||
       tap.across>=0||tap.relay>=0||tap.buffer>=0||tap.chest>=0||hand.stack||hand.stroke.active()||
       (hand.dir%2==t.dir%2)||p.hw.at(hand.name).full)return false;
    auto& device=s.machines[tap.machine];
    Point extent=p.module(tap.machine).extent(device.turn);
    Point end=tap.amount<0?hand.drop(p.hw):hand.pickup(p.hw);
    for(int sign:{1,-1}){
        Point shift=delta[t.dir]*sign;
        Point inside=end+shift-device.origin;
        if(inside.x<0||inside.y<0||inside.x>=extent.x||inside.y>=extent.y)continue;
        auto extra=hand;
        extra.p=extra.p+shift;
        auto occupied=[&](Point q){
            for(auto& a:s.assets){
                auto d=q-a.p;
                if(min(d.x,d.y)>=0&&max(d.x,d.y)<p.hw.side(a.name))return true;
            }
            for(auto& other:s.tracks)
                if(ranges::find(other.taps,q,&Tap::p)!=other.taps.end()||
                   ranges::find(other.manifold,q)!=other.manifold.end())return true;
            return false;
        };
        if(occupied(extra.p)||occupied(tap.p+shift))continue;
        s.assets[tap.arm]=hand;
        tap.amount*=.5;
        t.taps[index].amount=tap.amount;
        tap.arm=int(s.assets.size());
        tap.p=tap.p+shift;
        s.assets.push_back(move(extra));
        t.taps.insert(t.taps.begin()+index+(sign>0),tap);
        return true;
    }
    return false;
}

// Resolve cross-row contacts before scheduling. Extra speed is capacity,
// never additional material demand. Each tap retains its assigned workload.
inline void bindBeacons(const Problem& p,FactoryState& s){
    if(!p.optimizeBeacons){checkBeacons(p,s);return;}
    vector<Field> fields;
    auto count=beaconHits(p,s,&fields);
    auto supports=[&](int i,const Module::Field& hits){
        auto& m=p.module(i);
        auto rating=m.effect(hits);
        return rating&&fcc::rates::atMost(s.machines[i].load,rating->cap);
    };
    // A tower chosen by one row may now serve the entire neighbouring
    // row. Remove the least shared sites first, checking all receivers
    // again after every deletion. No work is moved between rows.
    stable_sort(fields.begin(),fields.end(),[](auto& a,auto& b){return a.receivers.size()<b.receivers.size();});
    vector<int> index;
    for(auto& field:fields){
        int kind=s.assets[field.asset].beacon;
        auto without=[&](int i){
            auto hits=count[i];
            hits.erase(ranges::find(hits,kind));
            return hits;
        };
        if(!ranges::all_of(field.receivers,[&](int i){return supports(i,without(i));}))continue;
        if(index.empty())index.resize(s.assets.size());
        index[field.asset]=-1;
        for(int i:field.receivers)count[i]=without(i);
    }
    if(!index.empty())removeTowers(s,index);
    vector<bool> changed(count.size());
    for(int i=0;i<int(count.size());++i){
        auto& m=p.module(i);
        if(!supports(i,count[i])){
            Blocked failure(Conflict::Beacon,"beacon interference",s.machines[i].bank,m.key);
            failure.fieldReceiver=i;
            throw failure;
        }
        auto& machine=s.machines[i];
        if(int(count[i].size())==machine.coverage(m)&&!machine.actual&&
           (count[i].empty()||(count[i].front()==m.beacon&&count[i].back()==m.beacon)))continue;
        machine.hits=int(count[i].size());
        machine.actual=m.effect(count[i]);
        changed[i]=true;
    }
    for(auto& t:s.tracks)if(t.dir>=0)for(int j=0;j<int(t.taps.size());++j){
        auto& tap=t.taps[j];
        if(tap.machine<0||tap.arm<0||!changed[tap.machine])continue;
        auto& arm=s.assets.at(tap.arm);
        double peak=peakRate(p,s,tap);
        bool intake=t.mate<0&&t.bus<0&&tap.amount<0&&p.boundary.at(t.key)>0;
        if(arm.movingRate(p.hw,t.key,intake?p.maxTier:p.hw.count(),intake)+eps>=peak)continue;
        if(t.mate>=0||p.hw.at(arm.name).full){
            Blocked failure(Conflict::Capacity,"shared arm capacity",t.group,t.key);
            failure.fieldReceiver=tap.machine;
            failure.requiredRate=peak;failure.availableRate=arm.movingRate(p.hw,t.key,intake?p.maxTier:p.hw.count(),intake);
            throw failure;
        }
        auto choices=receiverArms(p,p.module(tap.machine),arm,t.key,intake);
        if(t.bus>=0){
            erase_if(choices,[&](auto& v){return !p.hw.at(v.second.name).filters;});
            if(choices.empty())throw Blocked(Conflict::Interface,"no filtered bus pickup",t.group,t.key);
        }
        auto it=ranges::find_if(choices,[&](auto& v){return v.first+eps>=peak;});
        if(it==choices.end()){
            auto best=ranges::max_element(choices,{},&pair<double,Asset>::first);
            if(best->first*2+eps>=peak&&sharePickup(p,s,t,j,best->second)){++j;continue;}
            Blocked failure(Conflict::Capacity,"mixed coverage arm capacity",t.group,t.key);
            failure.fieldReceiver=tap.machine;
            failure.requiredRate=peak;failure.availableRate=best->first;
            throw failure;
        }
        arm=move(it->second);
    }
}
}
