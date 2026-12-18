#pragma once
#include "placement/place.hpp"
#include "routing/reservoir.hpp"
#include <cstdint>
#include <limits>
#include <queue>

namespace physical {
// Half-tile integer coordinates handle both square substations and thin poles.
Point center2(Point q,const Hardware::Pole& pole){
    return q*2+Point{pole.size,pole.size};
}
// A pole supplies a multi-tile load when its supply square includes
// any occupied tile of the load. Both even and odd side lengths occur.
bool covers(Point pt,Point origin,const Hardware::Pole& pole,Point extent){
    Point d=pt*2+extent-center2(origin,pole);
    return max(abs(d.x)-extent.x,abs(d.y)-extent.y)<=2*pole.radius-1+eps;
}
bool covers(Point pt,Point origin,const Hardware::Pole& pole,int side=1){
    return covers(pt,origin,pole,Point{side,side});
}
enum class GridPolicy { Local, Cover, Reserve };
struct GridReport {
    int relays=0,removed=0;
    optional<Point> gap;
};
// The site limit bounds area. A single half-tile axis can still
// exceed 46,340, so widen before multiplying and when ranking edges.
int64_t separation2(Point x,Point y){
    Point v=x-y;return int64_t(v.x)*v.x+int64_t(v.y)*v.y;
}
bool copperLength(int64_t squared,const Hardware::Pole& a,const Hardware::Pole& b){
    double reach=2*min(a.wire,b.wire);
    return squared<=reach*reach+eps;
}
void coverSite(const Problem& p,FactoryState& s,Board& b,const vector<int>& poles);

struct PowerGrid {
    using Pole=Hardware::Pole;
    const Problem& p;
    FactoryState& s;
    Board& b;
    vector<int> pending;
    GridReport& report;
    span<const Pole> options=p.hw.supply(s.powerPrototype);
    vector<ReservePin> controls;
    [[noreturn]] void fail(const char* reason,Point q){
        report.gap=q;
        throw Blocked(reason);
    }
    const Pole& type(int id)const{return *p.hw.pole(s.assets[id].name);}
    Point center(int id)const{return center2(s.assets[id].p,type(id));}
    bool fits(Point q,int size)const{
        if(q.x<0||q.y<0||q.x+size>s.width||q.y+size>s.height)return false;
        int k=b.index(q);
        return !b.wall[k]&&(size==1||(!b.wall[k+1]&&!b.wall[k+b.w]&&!b.wall[k+b.w+1]));
    }
    int add(Point q,const Pole& pole){
        int id=s.add(q,pole.name);
        for(int y=0;y<pole.size;++y)for(int x=0;x<pole.size;++x)b.claim(q+Point{x,y},id);
        pending.push_back(id);
        return id;
    }
    void root(bool coverEntry){
        // Let the external connection share a pole with local loads. Keep
        // the same top-edge reach as compactEntry and the fixture.
        if(coverEntry&&!s.serviceStrip.empty()){
            const Pole* best=nullptr;
            Point pos{};
            int score=0;
            for(auto& pole:options){
                vector<int> gain(4*s.width);
                demand([&](auto load){
                    int reach=int(ceil(pole.radius))+pole.size;
                    for(int y=max(0,load.pos.y-reach);y<min(4,s.height);++y)
                    for(int x=max(0,load.pos.x-reach);x<min(s.width,load.pos.x+load.side+load.tail.x+reach);++x)
                        if(load.served({x,y},pole))++gain[y*s.width+x];
                });
                for(auto q:s.serviceStrip)if(q.y<4){
                    int i=q.y*s.width+q.x;
                    if(!gain[i]||(best&&gain[i]*best->weight<=score*pole.weight))continue;
                    if(fits(q,pole.size)){best=&pole;pos=q;score=gain[i];}
                }
            }
            if(best){s.anchor=pos;add(pos,*best);return;}
        }
        // The external supply is outside the top edge. The placement pass
        // reserves this footprint before it gives the board to the router.
        for(auto& pole:options)if(fits(s.anchor,pole.size)){
            add(s.anchor,pole);
            return;
        }
        // A fixed paired production row has no pre-reserved service square.
        for(int y=0;y<min(s.height,4);++y)for(int x=0;x<s.width;++x)
            for(auto& pole:options)if(fits({x,y},pole.size)){
                s.anchor={x,y};
                add(s.anchor,pole);
                return;
            }
        throw Blocked("power inlet footprint");
    }
    // Local policy grows around the centre of each machine in row order.
    void supply(){
        vector<Point> loads;
        for(int i=0;i<int(s.machines.size());i++)if(p.module(i).electric){
            auto d=p.module(i).extent(s.machines[i].turn);
            loads.push_back(s.machines[i].origin+Point{d.x/2,d.y/2});
        }
        for(auto& a:s.assets)if(p.hw.poweredPort(a.name))loads.push_back(a.p);
        // Integral image of electrical loads. Evaluate a supply square in O(1).
        int stride=s.width+1;
        vector<int> sum(stride*(s.height+1));
        for(auto q:loads)++sum[(q.y+1)*stride+q.x+1];
        for(int y=1;y<=s.height;++y)for(int x=1;x<=s.width;++x){
            int i=stride*y+x;sum[i]+=sum[i-1]+sum[i-stride]-sum[i-stride-1];
        }
        // Local policy tests only single-tile load centres. Mark each new
        // supply square once instead of rescanning every pole for every load.
        vector<unsigned char> supplied(s.width*s.height);
        auto mark=[&](Point pos,const Pole& pole){
            // Same inclusive half-tile test as covers(..., side=1).
            const double reach=2*pole.radius+eps;
            int lo=int(ceil((pole.size-1-reach)*.5));
            int hi=int(floor((pole.size-1+reach)*.5));
            int left=max(0,pos.x+lo),right=min(s.width,pos.x+hi+1);
            for(int y=max(0,pos.y+lo);y<=min(s.height-1,pos.y+hi);++y)
                fill_n(supplied.begin()+y*s.width+left,right-left,uint8_t{1});
        };
        for(int id:pending)mark(s.assets[id].p,type(id));
        for(Point load:loads){
            if(supplied[load.y*s.width+load.x])continue;
            Point pos{};
            const Pole* chosen=nullptr;
            int value=0;
            for(auto& pole:options){
                int lo=int(ceil((pole.size-1)*.5-pole.radius-eps));
                int hi=int(floor((pole.size-1)*.5+pole.radius+eps));
                for(int y=max(0,load.y-hi);y<=min(s.height-pole.size,load.y-lo);++y)
                for(int x=max(0,load.x-hi);x<=min(s.width-pole.size,load.x-lo);++x){
                    if(!fits({x,y},pole.size))continue;
                    int a=max(0,x+lo),c=min(s.width,x+hi+1);
                    int d=max(0,y+lo)*stride,e=min(s.height,y+hi+1)*stride;
                    int count=sum[e+c]+sum[d+a]-sum[d+c]-sum[e+a];
                    int v=10*count-distance(load,{x,y});
                    if(!chosen||v*chosen->weight>value*pole.weight){value=v;pos={x,y};chosen=&pole;}
                }
            }
            if(!chosen)fail("power coverage",load);
            add(pos,*chosen);
            mark(pos,*chosen);
        }
    }
    // Solve the weighted cover on the current board. A load contributes
    // exactly once to each admissible site, even for a 7 x 7 machine.
    // Remove its entire contribution on the first successful connection.
    struct Load {
        Point pos;
        int side;
        Point tail{};
        bool served(Point post,const Pole& pole)const{
            return covers(pos,post,pole,Point{side,side}+tail);
        }
    };
    template<class F> void demand(F visit)const{
        for(int i=0;i<int(s.machines.size());i++)if(p.module(i).electric){
            auto d=p.module(i).extent(s.machines[i].turn);
            visit(Load{s.machines[i].origin,1,d-Point{1,1}});
        }
        for(auto& a:s.assets){
            if(a.name=="arithmetic-combinator"||(a.name=="decider-combinator"&&a.net.empty()))
                visit(Load{a.p,1,secondCell(a.p,a.dir)-a.p});
            else if(p.hw.poweredPort(a.name))visit(Load{a.p,p.hw.side(a.name)});
        }
    }
    void cover(){
        vector<Load> loads;
        demand([&](Load load){
            int id=pending.front();
            if(!load.served(s.assets[id].p,type(id)))loads.push_back(load);
        });
        if(loads.empty())return;

        struct Site {Point pos;const Pole* pole;int gain=0;};
        vector<Site> sites;
        vector<int> index(options.size()*s.width*s.height,-1);
        auto update=[&](Load load,int change){
            int offset=0;
            for(auto& pole:options){
                int lo=int(ceil((pole.size-1)*.5-pole.radius-eps));
                int hi=int(floor((pole.size-1)*.5+pole.radius+eps));
                int x0=max(0,load.pos.x-hi),x1=min(s.width-pole.size,load.pos.x+load.side-1+load.tail.x-lo);
                int y0=max(0,load.pos.y-hi),y1=min(s.height-pole.size,load.pos.y+load.side-1+load.tail.y-lo);
                for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x){
                    int& id=index[offset+y*s.width+x];
                    if(id<0){
                        if(change<0||!fits({x,y},pole.size))continue;
                        id=int(sites.size());
                        sites.push_back({{x,y},&pole});
                    }
                    sites[id].gain+=change;
                }
                offset+=s.width*s.height;
            }
        };
        for(auto load:loads)update(load,1);
        while(!loads.empty()){
            Site* best=nullptr;
            int64_t nearest=numeric_limits<int64_t>::max();
            for(auto& site:sites){
                if(!site.gain||!fits(site.pos,site.pole->size))continue;
                int gain=best?site.gain*best->pole->weight-best->gain*site.pole->weight:1;
                if(gain<0)continue;
                // Break equal cover prices by the distance to the last
                // placed pole. The copper tree is checked independently.
                auto d=separation2(center(pending.back()),center2(site.pos,*site.pole));
                if(gain>0||d<nearest){best=&site;nearest=d;}
            }
            if(!best)fail("power coverage",loads.front().pos);
            add(best->pos,*best->pole);
            erase_if(loads,[&](Load load){
                if(!load.served(best->pos,*best->pole))return false;
                update(load,-1);
                return true;
            });
        }
    }
    ReservePin relay(Point pos,const Pole& pole)const{
        return {center2(pos,pole),p.hw.circuitReach.at(pole.name)};
    }
    // A large substation can power a control outside the reach of its
    // red/green wire. Include these loads before building the copper tree.
    void signalLoads(){
        if(!p.reserves.empty()||!p.retention.empty()){
            int first=int(s.machines.size())+1;
            for(auto& [id,pin]:reservePins(p,s,inventories(p,s))){
                if(id>=first&&p.hw.pole(s.assets[id-first].name))continue;
                controls.push_back(pin);
            }
        }
        for(auto& pin:controls){
            if(ranges::any_of(pending,[&](int i){return pin.reaches(relay(s.assets[i].p,type(i)));}))continue;
            Point mid{pin.center2.x/2,pin.center2.y/2},best{};
            const Pole* selected=nullptr;
            pair<int,int64_t> rank{INT_MAX,INT64_MAX};
            for(auto& pole:options){
                int reach=int(ceil(min(pin.reach,p.hw.circuitReach.at(pole.name))))+1;
                for(int y=max(0,mid.y-reach);y<=min(s.height-pole.size,mid.y+reach);++y)
                for(int x=max(0,mid.x-reach);x<=min(s.width-pole.size,mid.x+reach);++x){
                    Point pos{x,y};
                    if(!fits(pos,pole.size)||!pin.reaches(relay(pos,pole)))continue;
                    auto cost=pair{pole.weight,separation2(pin.center2,center2(pos,pole))};
                    if(cost<rank){best=pos;selected=&pole;rank=cost;}
                }
            }
            if(!selected)fail("reserve signal reach",mid);
            add(best,*selected);
        }
    }
    // All newly placed poles are adjacent in the asset vector. No paths
    // built before this stage reference them. Check the remaining coverage
    // and rebuild a degree-limited tree before releasing any occupied cells.
    void prune(vector<int>& tree,vector<array<int,2>>& wires){
        int base=tree.front(), n=int(tree.size());
        if(n<=1)return;
        require(base+n==int(s.assets.size()),"non-contiguous power sites");
        vector<vector<int>> serves(n);
        vector<int> count;
        demand([&](Load load){
            int id=int(count.size());
            count.push_back(0);
            for(int i=0;i<n;++i)if(load.served(s.assets[base+i].p,type(base+i))){
                serves[i].push_back(id);++count.back();
            }
        });
        for(auto& pin:controls){
            int id=int(count.size());
            count.push_back(0);
            for(int i=0;i<n;++i)if(pin.reaches(relay(s.assets[base+i].p,type(base+i)))){
                serves[i].push_back(id);++count.back();
            }
        }
        vector<int> order;
        auto redundant=[&](int i){
            return ranges::all_of(serves[i],[&](int j){return count[j]>1;});
        };
        for(int i=1;i<n;++i)if(redundant(i))order.push_back(i);
        if(order.empty())return;
        sort(order.begin(),order.end(),[&](int i,int j){
            return tuple{-type(base+i).weight,serves[i].size(),-i}<
                   tuple{-type(base+j).weight,serves[j].size(),-j};
        });
        vector<vector<pair<int64_t,int>>> adjacent(n);
        for(int i=0;i<n;++i)for(int j=0;j<i;++j){
            auto d=separation2(center(base+i),center(base+j));
            if(copperLength(d,type(base+i),type(base+j))){
                adjacent[i].emplace_back(d,j);
                adjacent[j].emplace_back(d,i);
            }
        }

        vector<bool> removed(n);
        for(int drop:order)if(redundant(drop)){
            using Edge=tuple<int64_t,int,int>;
            priority_queue<Edge,vector<Edge>,greater<>> candidates;
            vector<array<int,2>> links;
            vector<int> degree(n);
            auto attach=[&](int i){
                ++degree[i]; // Parent wire, or the external power connection.
                if(degree[i]>=type(base+i).connections)return;
                for(auto [d,j]:adjacent[i])if(!degree[j]&&!removed[j]&&j!=drop)
                    candidates.emplace(d,i,j);
            };
            attach(0);
            while(!candidates.empty()){
                auto [distance2,i,j]=candidates.top();candidates.pop();
                if(degree[j]||degree[i]>=type(base+i).connections)continue;
                ++degree[i];attach(j);links.push_back({base+i,base+j});
            }
            if(links.size()+1!=wires.size())continue;
            wires=move(links);
            for(int j:serves[drop])--count[j];
            removed[drop]=true;
        }

        // Earlier control footprints keep their ids. Compact the pole
        // block before any signal or reserved-first route references it.
        if(wires.size()+1==tree.size())return;
        const int relayStart=n-report.relays;
        vector<int> remap(n);
        tree.clear();
        for(int i=0;i<n;++i){
            int id=base+int(tree.size());
            auto& a=s.assets[base+i];
            int size=type(base+i).size;
            if(i)for(int y=0;y<size;++y)for(int x=0;x<size;++x){
                int k=b.index(a.p+Point{x,y});
                b.wall[k]=!removed[i];b.surface[k]=removed[i]?-1:id;
            }
            if(removed[i]){
                ++report.removed;
                if(i>=relayStart)--report.relays;
                continue;
            }
            if(id!=base+i)s.assets[id]=move(a);
            tree.push_back(id);remap[i]=id;
        }
        s.assets.resize(base+tree.size());
        for(auto& edge:wires)for(int& id:edge)id=remap[id-base];
    }
    vector<array<int,2>> connect(bool reduce){
        vector<array<int,2>> wires;
        vector<int> tree{pending.front()};
        pending.erase(pending.begin());
        vector<int> degree(s.assets.size());
        degree[tree.front()]=1; // one connection to the external fixture
        // For a waiting pole only the newest tree vertex can improve its
        // best edge. Rescan if its previous parent has run out of sockets.
        // Tree order, then pending order, breaks ties exactly as before.
        struct Edge {
            bool relay=true;
            int64_t distance=numeric_limits<int64_t>::max();
            int parent=-1;
            auto operator<=>(const Edge&)const=default;
        };
        const int base=tree.front();
        vector<Edge> bestEdge(s.assets.size()-base);
        auto available=[&](int i){return degree[i]<type(i).connections;};
        while(!pending.empty()){
            int to=-1;
            Edge next;
            for(int j:pending){
                auto& edge=bestEdge[j-base];
                auto consider=[&](int k){
                    int i=tree[k];
                    if(!available(i))return;
                    auto d=separation2(center(i),center(j));
                    edge=min(edge,Edge{!copperLength(d,type(i),type(j)),d,k});
                };
                if(edge.parent>=0&&!available(tree[edge.parent])){
                    edge=Edge{};
                    for(int k=0;k<int(tree.size());++k)consider(k);
                }else consider(int(tree.size())-1);
                if(edge<next){next=edge;to=j;}
            }
            if(to<0)fail("power reach",s.assets[pending.front()].p);
            int from=tree[next.parent];
            if(next.relay){
                Point q{};
                const Pole* chosen=nullptr;
                auto best=next.distance;
                for(auto& pole:options)if(pole.connections>=2){
                    int radius=int(ceil(min(type(from).wire,pole.wire)))+1;
                    Point start=s.assets[from].p;
                    for(int y=max(0,start.y-radius);y<=min(s.height-pole.size,start.y+radius);++y)
                    for(int x=max(0,start.x-radius);x<=min(s.width-pole.size,start.x+radius);++x){
                        Point c=center2({x,y},pole);
                        if(!fits({x,y},pole.size)||!copperLength(separation2(c,center(from)),type(from),pole))continue;
                        auto d=separation2(c,center(to));
                        if(d<best){q={x,y};best=d;chosen=&pole;}
                    }
                }
                if(!chosen){
                    Point mid=center(from)+center(to);
                    fail("power bridge",{mid.x/4,mid.y/4});
                }
                ++report.relays;
                to=add(q,*chosen);degree.resize(s.assets.size());
            }
            ++degree[from];++degree[to];wires.push_back({from,to});tree.push_back(to);erase(pending,to);
        }
        if(reduce)prune(tree,wires);
        if(p.lightning)coverSite(p,s,b,tree);
        return wires;
    }
};
vector<array<int,2>> power(const Problem& p,FactoryState& s,Board& b,GridReport& report,GridPolicy policy,bool reduce,
                           vector<ReservePin> controls={}){
    PowerGrid grid{p,s,b,{},report};
    grid.controls=move(controls);
    if(policy==GridPolicy::Reserve){
        // Board::reserve already owns every tile of the inlet.
        grid.pending.push_back(s.add(s.anchor,grid.options.front().name));
    }else grid.root(policy==GridPolicy::Cover);
    if(policy==GridPolicy::Local&&p.beacons.empty())grid.supply();
    else grid.cover();
    // Pre-routing reservations do not yet have a readable return belt.
    if(policy!=GridPolicy::Reserve)grid.signalLoads();
    return grid.connect(reduce);
}

// Fulgora's lightning rod extends the search for a strike by 15 tiles.
// Cover even the edge of the plant, so a strike near it sees an attractor.
bool protectedBy(Point p,Point rod){
    return separation2(p,rod)<=15*15;
}
void coverSite(const Problem& problem,FactoryState& s,Board& b,const vector<int>& poles){
    vector<Point> unprotected;
    for(int y=0;y<s.height;y++)for(int x=0;x<s.width;x++)unprotected.push_back({x,y});
    while(!unprotected.empty()){
        int best=0;Point chosen{};
        for(int y=-15;y<=15;y++)for(int x=-15;x<=15;x++){
            Point q=unprotected.back()+Point{x,y};
            if(q.x<0||q.y<0||q.x>=s.width||q.y>=s.height||b.wall[b.index(q)]||
               !protectedBy(unprotected.back(),q))continue;
            if(!ranges::any_of(poles,[&](int id){
                auto& a=s.assets[id];return covers(q,a.p,*problem.hw.pole(a.name));
            }))continue;
            int score=int(ranges::count_if(unprotected,[&](Point p){return protectedBy(p,q);}));
            if(score>best){best=score;chosen=q;}
        }
        if(!best)throw Blocked("lightning coverage");
        b.claim(chosen);s.add(chosen,"lightning-rod");
        erase_if(unprotected,[&](Point p){return protectedBy(p,chosen);});
    }
}

}
