#pragma once
#include "placement/floorplan.hpp"

namespace physical {

// Pre-route estimates rank physical moves only. Recompute them in the
// candidate's local coordinate system, including any regrouped banks.
// No price, legality test or replay depends on the coarse grid.
struct PlacementPressure {
    struct Estimate {
        double span=0,load=0,history=0,crowding=0;
        int service=0,pitch=0;
        string pole;
        double total()const{return span+load+history+crowding+service;}
        J trace()const{
            return {{"span",span},{"load",load},{"history",history},{"crowding",crowding},
                    {"service",service},{"pitch",pitch},{"pole",pole},{"estimate",total()}};
        }
    };
    const Mapping& m;
    const TransportDemand& demand;
    struct Area {
        Point lo,hi;
        void add(Point q){
            lo.x=min(lo.x,q.x);lo.y=min(lo.y,q.y);
            hi.x=max(hi.x,q.x);hi.y=max(hi.y,q.y);
        }
        void edge(int dir,Point site){
            if(dir==0)hi.y=site.y-1;
            if(dir==1)lo.x=0;
            if(dir==2)lo.y=0;
            if(dir==3)hi.x=site.x-1;
        }
    };
    Estimate project(const Floorplan& f,const string& prototype)const{
        Point site{f.width,f.height};
        int bin=max(4,(max(site.x,site.y)+11)/12);
        int nx=(site.x+bin-1)/bin,ny=(site.y+bin-1)/bin;
        struct Cell {double free=0,traffic=0;};
        vector<Cell> board(nx*ny);
        auto index=[&](Point q){return q.x/bin+nx*(q.y/bin);};
        // Area-weighted overlap keeps a one-tile corridor visible even
        // when two terminals fall on a bin boundary.
        auto tiles=[&](Point q,Point last,auto use){
            for(int y=q.y/bin;y<=last.y/bin;++y)for(int x=q.x/bin;x<=last.x/bin;++x){
                int w=min(last.x+1,(x+1)*bin)-max(q.x,x*bin);
                int h=min(last.y+1,(y+1)*bin)-max(q.y,y*bin);
                use(board[x+nx*y],w*h);
            }
        };
        tiles({},site-Point{1,1},[](Cell& c,int n){c.free=n;});
        vector<Point> loads;
        map<string,Area> nets;
        for(int i=0;i<int(m.banks.size());++i){
            auto& b=m.banks[i];auto& pose=f.poses[i];
            for(auto& [id,v]:b.devices){
                auto& machine=m.p.module(id);
                auto placed=b.placed(m.p,id,v,pose);
                Point d=machine.extent(placed.turn);
                tiles(placed.origin,placed.origin+d-Point{1,1},[](Cell& c,int n){c.free-=n;});
                if(machine.electric)loads.push_back(placed.origin+Point{d.x/2,d.y/2});
            }
            for(auto& a:b.assets){
                auto placed=b.placed(m.p,a,pose);
                auto q=placed.p;
                int z=m.p.hw.side(a.name);
                auto end=q+Point{z-1,z-1};
                if(m.p.hw.twoTiles(a.name))end=q+(placed.dir%2?Point{1,0}:Point{0,1});
                tiles(q,end,[](Cell& c,int n){c.free-=n;});
                if(m.p.hw.poweredPort(a.name))loads.push_back(q+Point{z/2,z/2});
            }
            for(auto& t:b.tracks){
                auto& box=nets.try_emplace(t.key,Area{site,{}}).first->second;
                auto pin=[&](Point relative){
                    auto q=b.position(pose,relative);
                    box.add({clamp(q.x,0,site.x-1),clamp(q.y,0,site.y-1)});
                };
                for(auto& tap:t.taps)pin(tap.p);
                if(t.mate>=0&&t.inletLane<0)pin(t.feed);
            }
        }
        Estimate result;
        for(auto& [key,box]:nets){
            double q=m.p.boundary.at(key);
            if(q>0){
                auto [direction,through]=m.p.entry(key);
                box.edge(direction,site);
                if(through)box.edge((direction+2)%4,site);
            }else if(m.p.surplus.contains(key))box.add({site.x-1,m.p.topSurplus?0:site.y-1});
            else if(m.p.outgoing(key)>0)box.edge((m.p.productDir()+2)%4,site);
            auto it=demand.find(key);
            // A newly released direct handoff has no previous route.
            auto cut=it==demand.end()?TransportLoad{1}:it->second;
            Point span=box.hi-box.lo;
            double wire=double(cut.circuits)*(span.x+span.y);
            result.span+=wire;
            result.load+=wire*cut.peak*cut.peak;
            result.history+=wire*cut.conflicts/(cut.conflicts+double(cut.circuits));
            // Uniform expected track usage inside this bounding rectangle.
            // Horizontal and vertical runs compete for the same surface.
            double density=wire/((span.x+1.)*(span.y+1.));
            tiles(box.lo,box.hi,[&](Cell& c,int n){c.traffic+=n*density;});
        }
        // Estimate one pole footprint per occupied service square. A wide
        // supply radius with short wires still requires a tighter pitch.
        // The real cover may mix prototypes and must rebuild the copper tree.
        double best=numeric_limits<double>::infinity();
        for(auto& pole:m.p.hw.supply(prototype)){
            double span=min({2*pole.radius,pole.wire,double(max(site.x,site.y))});
            int pitch=max(1,int(floor(span+eps)));
            set<Point> sites;
            sites.insert(Point{});
            for(auto q:loads)sites.insert({(q.x+pitch/2)/pitch,(q.y+pitch/2)/pitch});
            auto used=board;
            for(auto q:sites){
                Point pos{min(site.x-1,q.x*pitch),min(site.y-1,q.y*pitch)};
                used[index(pos)].free-=pole.size*pole.size;
            }
            int service=int(sites.size())*pole.size*pole.size;
            double risk=0;
            for(auto& cell:used)risk+=cell.traffic*cell.traffic/max(1.,cell.free);
            if(risk+service<best){
                best=risk+service;
                result.service=service;result.crowding=risk;
                result.pitch=pitch;result.pole=pole.name;
            }
        }
        return result;
    }
};
}
