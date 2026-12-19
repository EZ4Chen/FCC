#pragma once
#include "placement/coverage.hpp"

namespace physical {
// Origins are the top-left occupied tile, not blueprint centres. Two
// rectangles must overlap strictly after expanding the tower by its radius.
bool illuminates(Point q,const Beacon& b,Point origin,int size){
    return q.x<origin.x+size+b.radius&&q.x+b.side+b.radius>origin.x&&
           q.y<origin.y+size+b.radius&&q.y+b.side+b.radius>origin.y;
}

// A forbidden footprint is local to a receiver, before floor rotation.
// This keeps the choice stable across repacking, bank merges and replay.
using BeaconExclusions=map<int,set<pair<int,int>>>;

// A bank poses and rotates machines, inserters and their effect sources as
// one unit. Its local solution is not a certificate for a placed factory.
template<class Bank>
bool coverBank(const Problem& p,Bank& bank,bool align,int stripX,bool mixed,const BeaconExclusions& avoid){
    if(p.beacons.empty())return true;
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
    for(auto& [id,m]:bank.devices)mark(m.origin,p.module(id).size);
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
        if(t.mate>=0){fixed.insert(t.feed);fixed.insert(t.feed+delta[t.entry]);}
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
                if(!illuminates(q,b,m.origin,p.module(id).size))continue;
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
        if(t.mate>=0)t.feed=t.feed-origin;
    }
    for(auto& u:bank.deposits)u.p=u.p-origin;
    for(auto& c:bank.charges)for(auto& a:c.equipment)a.p=a.p-origin;
    return true;
}

// The outside belt on a production face can pass beneath a tower. Slide
// two pickups along their own machines, keeping the reach, flow, order
// and lane unchanged. Global terminals and special-purpose arms stay put.
template<class Bank>
bool openFace(const Problem& p,Bank& b,int track,int side){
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
            if(min(q.x,q.y)<0||max(q.x,q.y)>=p.module(u.machine).size)break;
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
bool placeBeacons(const Problem& p,Bank& bank,const BeaconExclusions& avoid,bool align,int stripX=-1,bool mixed=false){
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
vector<Module::Field> beaconHits(const Problem& p,const FactoryState& s,vector<Field>* fields=nullptr){
    vector<Module::Field> count(s.machines.size());
    // Prune by the actual placed X interval before testing rectangles.
    // This is also used on unsuccessful trials, before detailed routing.
    vector<pair<int,int>> byX;
    byX.reserve(count.size());
    int widest=0;
    for(int i=0;i<int(count.size());++i){
        if(p.module(i).thermal||p.module(i).maturation)continue;
        byX.emplace_back(s.machines[i].origin.x,i);
        widest=max(widest,p.module(i).size);
    }
    ranges::sort(byX);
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
            auto first=ranges::lower_bound(byX,pair{q.x-b.radius-widest+1,0});
            for(auto it=first;it!=byX.end()&&it->first<q.x+b.side+b.radius;++it){
                int i=it->second;
                auto& m=p.module(i);
                if(!illuminates(q,b,s.machines[i].origin,m.size))continue;
                // Import and measurement account for towers within one
                // blueprint. A neighbour copy must not change its effects.
                if(k||(!p.optimizeBeacons&&m.beacon!=a.beacon))throw Blocked(Conflict::Beacon,"beacon interference",-1,m.key);
                if(fields)fields->back().receivers.push_back(i);
                count[i].push_back(a.beacon);
                ++hits;
            }
        }
        if(!hits)throw Blocked(Conflict::Beacon,"unused beacon");
    }
    for(auto& field:count)ranges::sort(field);
    return count;
}

void checkBeacons(const Problem& p,const FactoryState& s){
    if(p.beacons.empty())return;
    auto count=beaconHits(p,s);
    for(int i=0;i<int(count.size());++i){
        auto& m=p.module(i);
        if(int(count[i].size())!=s.machines[i].coverage(m)||m.effect(count[i])!=s.machines[i].rating(m))
            throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
    }
}

// Only row equipment exists here. Rebase its indices before any circuit,
// port, startup chest or wire is assigned.
void removeTowers(FactoryState& s,vector<int>& index){
    int kept=0;
    for(int i=0;i<int(index.size());++i)if(index[i]>=0){
        if(i!=kept)s.assets[kept]=move(s.assets[i]);
        index[i]=kept++;
    }
    s.assets.resize(kept);
    auto remap=[&](Tap& t){
        for(int* id:{&t.arm,&t.chest,&t.buffer})if(*id>=0)*id=index.at(*id);
    };
    for(auto& t:s.tracks)for(auto& u:t.taps)remap(u);
    for(auto& u:s.deposits)remap(u);
    for(auto& d:s.direct)d.arm=index.at(d.arm);
}

// Resolve cross-row contacts before scheduling. Extra speed is capacity,
// never additional material demand. Each tap retains its assigned workload.
void bindBeacons(const Problem& p,FactoryState& s){
    if(!p.optimizeBeacons)return checkBeacons(p,s);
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
        if(!supports(i,count[i]))throw Blocked(Conflict::Beacon,"beacon interference",-1,m.key);
        auto& machine=s.machines[i];
        if(int(count[i].size())==machine.coverage(m)&&!machine.actual&&
           (count[i].empty()||(count[i].front()==m.beacon&&count[i].back()==m.beacon)))continue;
        machine.hits=int(count[i].size());
        machine.actual=m.effect(count[i]);
        changed[i]=true;
    }
    for(auto& t:s.tracks)if(t.dir>=0)for(auto& tap:t.taps){
        if(tap.machine<0||tap.arm<0||!changed[tap.machine])continue;
        auto& arm=s.assets.at(tap.arm);
        double peak=peakRate(p,s,tap);
        if(arm.armRate(p.hw,false,t.key)+eps>=peak)continue;
        if(t.mate>=0||p.hw.at(arm.name).full)throw Blocked(Conflict::Capacity,"shared arm capacity",t.group,t.key);
        auto choices=receiverArms(p,p.module(tap.machine),arm,t.key);
        auto it=ranges::find_if(choices,[&](auto& v){return v.first+eps>=peak;});
        if(it==choices.end())throw Blocked(Conflict::Capacity,"mixed coverage arm capacity",t.group,t.key);
        arm=move(it->second);
    }
}
}
