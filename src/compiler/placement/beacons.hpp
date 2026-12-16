#pragma once
#include "placement/coverage.hpp"

namespace physical {
// Origins are the top-left occupied tile, not blueprint centres. Two
// rectangles must overlap strictly after expanding the tower by its radius.
bool illuminates(Point q,const Beacon& b,Point origin,int size){
    return q.x<origin.x+size+b.radius&&q.x+b.side+b.radius>origin.x&&
           q.y<origin.y+size+b.radius&&q.y+b.side+b.radius>origin.y;
}

// A bank poses and rotates machines, inserters and their effect sources as
// one unit. Its local solution is not a certificate for a placed factory.
template<class Bank>
bool placeBeacons(const Problem& p,Bank& bank,bool align,int stripX=-1,bool mixed=false){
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
    for(auto& c:bank.charges)for(auto& a:c.equipment)mark(a.p,p.hw.side(a.name));
    for(auto& t:bank.tracks){
        for(auto& u:t.taps)fixed.insert(u.p);
        for(auto q:t.manifold)fixed.insert(q);
        if(t.mate>=0){fixed.insert(t.feed);fixed.insert(t.feed+delta[t.entry]);}
        if(t.dir<0||t.taps.empty())continue;
        Point d=delta[t.dir],a=t.taps.front().p,z=t.taps.back().p;
        int length=(z.x-a.x)*d.x+(z.y-a.y)*d.y;
        for(int i=min(0,length)-1;i<=max(0,length)+1;++i)fixed.insert(a+d*i);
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
                if(p.module(id).beacon!=type){hit=0;break;}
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
    if(mixed)mixCoverage(p,bank,sites,stripX,best);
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

void checkBeacons(const Problem& p,const FactoryState& s){
    if(p.beacons.empty())return;
    vector<int> count(s.machines.size());
    // Prune by the actual placed X interval before testing rectangles.
    // This is also used on unsuccessful trials, before detailed routing.
    vector<pair<int,int>> byX;
    byX.reserve(count.size());
    int widest=0;
    for(int i=0;i<int(count.size());++i){
        byX.emplace_back(s.machines[i].origin.x,i);
        widest=max(widest,p.module(i).size);
    }
    ranges::sort(byX);
    Point pitch=p.repeatAxis==0?Point{0,s.height}:Point{s.width,0};
    int copies=p.repeatAxis<0?0:1;
    for(auto& a:s.assets)if(a.beacon>=0){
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
                if(m.beacon!=a.beacon||++count[i]>s.machines[i].coverage(m))throw Blocked("beacon interference",-1,m.key);
                ++hits;
            }
        }
        if(!hits)throw Blocked("unused beacon");
    }
    for(int i=0;i<int(count.size());++i)if(count[i]!=s.machines[i].coverage(p.module(i)))
        throw Blocked("beacon coverage",-1,p.module(i).key);
}
}
