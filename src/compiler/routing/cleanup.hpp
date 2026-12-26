#pragma once
#include "placement/place.hpp"

namespace physical {
// Expired items are an intermittent stream. A cleanup outlet does not
// count as planned production, delivery or catalyst makeup.
using CleanupSite=tuple<int,int,string>;
inline set<CleanupSite> cleanupSites(const Problem& p,const FactoryState& s){
    set<CleanupSite> sites;
    if(p.perish.empty())return sites;
    auto add=[&](int machine,int asset,const string& k){
        auto it=p.perish.find(k);
        if(it!=p.perish.end()&&!it->second.result.empty())sites.emplace(machine,asset,it->second.result);
    };
    for(int i=0;i<int(s.machines.size());++i)if(!p.module(i).maturation)
        for(auto& pin:p.module(i).pins)add(i,-1,pin.key);
    for(auto& c:s.circuits)if(p.perish.contains(c.key)){
        auto terminal=[&](int track,int id){
            int end=s.tracks[track].taps.back().machine;
            if(c.output||end<0||!p.module(end).maturation)add(-1,id,c.key);
        };
        terminal(c.tracks.back(),c.path.back());
        for(auto& branch:c.branches)terminal(c.stations(branch).back(),branch.path.back());
        for(int track:c.tracks)for(auto& u:s.tracks[track].taps){
            if(u.chest>=0)add(-1,u.chest,c.key);
            if(u.buffer>=0)add(-1,u.buffer,c.key);
        }
    }
    for(auto& u:s.deposits)add(-1,u.chest,s.assets[u.chest].net);
    for(auto& q:s.charges)add(-1,q.box,q.key);
    return sites;
}

inline void routeCleanup(const Problem& p,FactoryState& s,Board& b,bool powered){
    if(p.perish.empty())return;
    auto sites=cleanupSites(p,s);
    if(sites.empty())return;
    auto& belt=p.hw.belts.at(1);
    set<Point> mouths;
    for(auto& c:s.circuits)if(!c.fluid){
        auto clear=[&](int id){auto& a=s.assets[id];mouths.insert(a.p+delta[a.dir]);};
        if(c.network){for(int id:c.terminals)clear(id);}
        else clear(c.path.back());
        for(auto& branch:c.branches)clear(branch.path.back());
    }
    auto inside=[&](Point q){return q.x>=0&&q.y>=0&&q.x<s.width&&q.y<s.height;};
    auto free=[&](Point q){return inside(q)&&!b.wall[b.index(q)];};
    auto install=[&](Asset a){
        int id=int(s.assets.size());b.claim(a.p,id);s.assets.push_back(move(a));return id;
    };
    // Pick at the most constrained sites first. The last belt segment is
    // a real pickup, even when an upstream arm normally empties the belt.
    while(!sites.empty()){
        struct Choice {Asset arm;vector<pair<Point,int>> path;};
        optional<Choice> chosen;
        CleanupSite source;
        int fewest=INT_MAX;
        for(auto& site:sites){
            auto& [machine,id,key]=site;
            Point origin=machine<0?s.assets[id].p:s.machines[machine].origin;
            int width=machine<0?p.hw.side(s.assets[id].name):p.module(machine).size;
            Point extent=machine<0?Point{width,width}:p.module(machine).extent(s.machines[machine].turn);
            int count=0;
            optional<Choice> best;
            for(int d=0;d<4;d++)for(int k=0;k<(d%2?extent.y:extent.x);++k){
                Point base=origin+array<Point,4>{{{k,-1},{extent.x,k},{k,extent.y},{-1,k}}}[d];
                for(auto& arm:p.hw.arms){
                    if(arm.full||!arm.filters)continue;
                    int reach=arm.reach;
                    // A long arm may stand on the perimeter of a large
                    // machine, or two cells from a one-tile pickup.
                    Point pos=base+delta[d]*max(0,reach-(d%2?extent.x:extent.y));
                    Point drop=pos+delta[d]*reach;
                    if(!free(pos)||!free(drop)||mouths.contains(drop))continue;
                    if(powered&&!ranges::any_of(s.assets,[&](auto& a){
                        auto pole=p.hw.pole(a.name);return pole&&covers(pos,a.p,*pole);
                    }))continue;
                    if(!powered&&pos.x==0&&pos.y==0)continue;
                    if(best&&best->arm.p==pos&&best->arm.drop(p.hw)==drop&&
                       p.hw.at(best->arm.name).weight<=arm.weight)continue;
                    vector<int> prev(b.n,-1),queue{b.index(drop)};
                    prev[queue[0]]=queue[0];
                    int end=-1,exit=0;
                    for(size_t i=0;i<queue.size()&&end<0;++i){
                        int now=queue[i];Point q=b.point(now);
                        for(int dir=0;dir<4;dir++){
                            Point next=q+delta[dir];
                            if(!inside(next)){
                                if(p.repeatAxis!=dir%2){end=now;exit=dir;break;}
                                continue;
                            }
                            int at=b.index(next);
                            if(next==pos||(!powered&&next==Point{})||b.wall[at]||prev[at]>=0||mouths.contains(next))continue;
                            prev[at]=now;queue.push_back(at);
                        }
                    }
                    if(end<0)continue;
                    ++count;
                    Choice trial{Asset::straight(pos,{&arm,reach},(d+2)%4,key),{}};
                    for(;;){
                        trial.path.emplace_back(b.point(end),exit);
                        if(prev[end]==end)break;
                        Point step=b.point(end)-b.point(prev[end]);
                        for(exit=0;exit<4&&step!=delta[exit];++exit){}
                        end=prev[end];
                    }
                    ranges::reverse(trial.path);
                    if(!best||trial.path.size()+arm.weight<best->path.size()+p.hw.at(best->arm.name).weight)
                        best=move(trial);
                }
            }
            if(!best)throw Blocked(machine>=0?"machine spoil outlet":"transport spoil outlet",-1,key);
            if(count<fewest){fewest=count;chosen=move(best);source=site;}
        }
        auto& [machine,id,key]=source;
        auto& outlet=s.cleanup.emplace_back(Cleanup{machine,id,install(move(chosen->arm)),key});
        for(auto& [pos,d]:chosen->path)outlet.path.push_back(install({pos,belt.name,d,0,key}));
        sites.erase(source);
    }
}

template<class Supply,class Inside>
inline void reviewCleanup(const Problem& p,const FactoryState& s,set<int>& used,Supply supply,Inside inside){
    auto sites=cleanupSites(p,s);
    for(auto& c:s.cleanup){
        auto& arm=s.assets.at(c.arm);
        require(sites.erase({c.machine,c.source,c.result})&&used.insert(c.arm).second&&
                p.hw.at(arm.name).filters>0&&arm.net==c.result&&!c.path.empty(),"invalid spoil filter");
        supply(arm.p);
        Point q=arm.pickup(p.hw);
        if(c.machine>=0)require(inside(q,c.machine),"cleanup pickup outside machine");
        else{
            auto& target=s.assets.at(c.source);int z=p.hw.side(target.name);
            auto r=q-target.p;
            require(min(r.x,r.y)>=0&&max(r.x,r.y)<z,"missing spoil pickup");
        }
        q=arm.drop(p.hw);
        for(int id:c.path){
            auto& a=s.assets.at(id);
            require(a.p==q&&a.net==c.result&&a.name==p.hw.belts[1].name&&!a.kind&&used.insert(id).second,
                    "broken spoil outlet");
            q=q+delta[a.dir];
        }
        auto& end=s.assets.at(c.path.back());
        require(end.p==s.edge((end.dir+2)%4,laneAt(end.p,end.dir))&&p.repeatAxis!=end.dir%2,"blocked spoil exit");
    }
    require(sites.empty(),"missing spoil outlet");
}

inline J emitCleanup(const FactoryState& s,J& entities,int first){
    J outlets=J::array();
    for(auto& c:s.cleanup){
        auto& arm=entities.at(first+c.arm-1);
        arm["use_filters"]=true;
        arm["filters"]=J::array({{{"index",1},{"name",c.result}}});
        auto& end=s.assets[c.path.back()];
        J path=J::array();
        for(int id:c.path)path.push_back(id+first);
        outlets.push_back({{"source",c.machine>=0?c.machine+1:c.source+first},{"arm",c.arm+first},
            {"item",c.result},{"edge",edgeName[(end.dir+2)%4]},{"entity_id",c.path.back()+first},{"path",move(path)}});
    }
    return outlets;
}
}
