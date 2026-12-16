#pragma once
#include "search/state.hpp"

namespace physical {
// Intersect the two machine footprints translated by a legal pickup/drop
// vector. A point in the intersection is a possible inserter base. Store
// relative coordinates so copies of the same station reuse the search.
struct DirectSites {
    struct Option {
        Asset asset;
        int price;
        double capacity;
        auto rank()const{
            auto& s=asset.stroke;
            int reach=abs(s.from.x)+abs(s.from.y)+abs(s.to.x)+abs(s.to.y);
            return tuple{price,asset.stack,asset.stack?capacity:-capacity,s.active(),s.bias!=Point{},reach,asset.p,asset.name};
        }
    };
    const Problem& p;
    using Key=tuple<int,int,Point,double,int,bool>;
    using Cache=map<Key,vector<Option>>;
    // An island tests many partitions of the same immutable hardware.
    // Replay and single-row construction use a private table.
    Cache* shared=nullptr;
    mutable Cache local;
    const vector<Option>& options(int a,int b,Point d,const Shipment& f,bool sharing=false)const{
        double need=f.rate;
        int cap=p.hw.stackCap(f.key);
        auto [it,fresh]=(shared?*shared:local).try_emplace({a,b,d,need,cap,sharing});
        if(!fresh)return it->second;
        auto& result=it->second;
        if(d.x>=a+6||d.x<=-b-6||d.y>=a+6||d.y<=-b-6)return result;
        map<Point,Option> best;
        for(auto& move:p.moves.options){
            if(move.rate+eps<need)continue;
            // A free-running receiver with spare capacity can drain every
            // output before a competing arm moves. Limit that edge's burst
            // first, then prefer the least excess capacity at the same cost.
            int hand=0;
            double frequency=move.rate/move.arm->hand;
            int maximum=min(cap,move.arm->hand);
            double rate=maximum*frequency;
            if(rate+eps<need)continue;
            if(sharing){
                hand=max(1,int(ceil((need-eps)/frequency)));
                if(hand>min(255,maximum))continue;
                rate=hand*frequency;
            }
            auto start=move.from*-1,end=d-move.to;
            int right=min(start.x+a,end.x+b),bottom=min(start.y+a,end.y+b);
            for(int x=max(start.x,end.x);x<right;++x)for(int y=max(start.y,end.y);y<bottom;++y){
                Point base{x,y};
                if((x>=0&&y>=0&&x<a&&y<a)||(x>=d.x&&y>=d.y&&x<d.x+b&&y<d.y+b))continue;
                auto old=best.find(base);
                if(old!=best.end()&&(old->second.price<move.arm->weight||
                   (!sharing&&old->second.price==move.arm->weight&&old->second.capacity>rate+eps)))continue;
                Option v{{base,move.arm->name,move.dir,0,{},hand},move.arm->weight,rate};
                v.asset.stroke=move.stroke;
                if(old==best.end()||v.rank()<old->second.rank())best[base]=std::move(v);
            }
        }
        for(auto& [_,v]:best)result.push_back(move(v));
        ranges::sort(result,{},&Option::rank);
        return result;
    }
    const Asset* at(const Shipment& f,Point from,Point to,Point base)const{
        auto& list=options(p.module(f.from).size,p.module(f.to).size,to-from,f);
        for(auto& v:list)if(v.asset.p+from==base)return &v.asset;
        return nullptr;
    }
    // A full matching is required. Taking each arm's best position greedily
    // could consume the only reachable site of another edge.
    template<class Bank>
    bool install(Bank& b,const vector<Shipment>& flows)const{
        set<Point> blocked;
        map<int,Point> origin;
        set<int> spare;
        map<int,int> incoming,outgoing;
        for(auto& f:flows){++outgoing[f.from];++incoming[f.to];}
        for(auto& [id,m]:b.devices){
            origin[id]=m.origin;
            if(m.load+eps<m.capacity(p.module(id)))spare.insert(id);
            int z=p.module(id).size;
            for(int x=0;x<z;++x)for(int y=0;y<z;++y)blocked.insert(m.origin+Point{x,y});
        }
        for(auto& a:b.assets)blocked.insert(a.p);
        for(auto& t:b.tracks){
            if(t.dir<0)return false;
            for(auto& u:t.taps)blocked.insert(u.p);
            auto start=t.taps.front().p,end=t.taps.back().p;
            for(int i=1;i<distance(start,end);++i)blocked.insert(start+delta[t.dir]*i);
        }
        vector<vector<Asset>> choices(flows.size());
        vector<int> order;
        for(int i=0;i<int(flows.size());++i){
            auto& f=flows[i];
            auto a=origin.at(f.from),d=origin.at(f.to)-a;
            bool sharing=(outgoing[f.from]>1&&spare.contains(f.to))||
                         (incoming[f.to]>1&&spare.contains(f.from));
            for(auto& v:options(p.module(f.from).size,p.module(f.to).size,d,f,sharing)){
                Point q=v.asset.p+a;
                if(q.x<0||q.y<0||q.x>=b.size.x||q.y>=b.size.y||blocked.contains(q))continue;
                auto& arm=choices[i].emplace_back(v.asset);
                arm.p=q;arm.net=f.key;
            }
            if(choices[i].empty())return false;
            order.push_back(i);
        }
        ranges::stable_sort(order,{},[&](int i){return choices[i].size();});
        map<Point,int> owner;
        vector<int> selected(flows.size(),-1);
        auto assign=[&](auto&& self,int edge,set<Point>& visited)->bool{
            for(int i=0;i<int(choices[edge].size());++i){
                Point q=choices[edge][i].p;
                if(!visited.insert(q).second)continue;
                auto it=owner.find(q);
                if(it==owner.end()||self(self,it->second,visited)){
                    owner[q]=edge;selected[edge]=i;
                    return true;
                }
            }
            return false;
        };
        for(int i:order){
            set<Point> visited;
            if(!assign(assign,i,visited))return false;
        }
        for(int i=0;i<int(flows.size());++i){
            b.direct.push_back({flows[i],int(b.assets.size())});
            b.assets.push_back(move(choices[i][selected[i]]));
        }
        return true;
    }
};
}
