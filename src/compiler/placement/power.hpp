#pragma once
#include "placement/place.hpp"
#include "routing/reservoir.hpp"
#include "search/parallel.hpp"
#include <cstdint>
#include <limits>
#include <queue>

namespace physical {
// Half-tile integer coordinates handle both square substations and thin poles.
inline Point center2(Point q,const Hardware::Pole& pole){
    return q*2+Point{pole.size,pole.size};
}
// A pole supplies a multi-tile load when its supply square includes
// any occupied tile of the load. Both even and odd side lengths occur.
inline bool covers(Point pt,Point origin,const Hardware::Pole& pole,Point extent){
    Point d=pt*2+extent-center2(origin,pole);
    return max(abs(d.x)-extent.x,abs(d.y)-extent.y)<=2*pole.radius-1+eps;
}
inline bool covers(Point pt,Point origin,const Hardware::Pole& pole,int side=1){
    return covers(pt,origin,pole,Point{side,side});
}
enum class GridPolicy { Local, Cover, Reserve };
struct GridReport {
    int relays=0,removed=0,shifted=0;
    optional<Point> gap;
    set<Point> excluded;
    vector<Point> placed;
};
// The site limit bounds area. A single half-tile axis can still
// exceed 46,340, so widen before multiplying and when ranking edges.
inline int64_t separation2(Point x,Point y){
    Point v=x-y;return int64_t(v.x)*v.x+int64_t(v.y)*v.y;
}
inline bool copperLength(int64_t squared,const Hardware::Pole& a,const Hardware::Pole& b){
    double reach=2*min(a.wire,b.wire);
    return squared<=reach*reach+eps;
}


// An interior tap can often slide along the same straight belt and the
// same machine face. Keep both route endpoints and every withdrawal in
// order. Only move when this opens a better shared supply position.
inline int openPowerSites(const Problem& p,FactoryState& s,Board& occupied){
    int moves=0;
    for(auto& track:s.tracks){
        if(track.dir<0||track.mate>=0||track.ordered||track.underArms||
           track.port!=retention::Port::none||track.taps.size()<3)continue;
        auto axis=delta[track.dir];
        for(int i=1;i+1<int(track.taps.size());++i){
            auto& tap=track.taps[i];
            auto& before=track.taps[i-1];auto& after=track.taps[i+1];
            if(tap.machine<0||tap.arm<0||tap.chest>=0||tap.buffer>=0||tap.across>=0||
               tap.relay>=0||tap.sorted>=0||before.arm<0||after.arm<0)continue;
            auto& arm=s.assets.at(tap.arm);
            if(!p.hw.arm(arm.name)||arm.stroke.active()||arm.dir%2==track.dir%2)continue;
            auto& machine=s.machines[tap.machine];
            auto corner=machine.origin;
            auto end=corner+p.module(tap.machine).extent(machine.turn);
            auto pin=tap.amount<0?arm.drop(p.hw):arm.pickup(p.hw);
            auto left=s.assets.at(before.arm).p,right=s.assets.at(after.arm).p;
            auto belt=[&](Point q){
                int id=occupied.surface.at(occupied.index(q));
                if(id<0)return -1;
                auto& a=s.assets[id];
                return a.kind==0&&a.dir==track.dir&&p.hw.grades.contains(a.name)&&
                       !a.branchSide?id:-1;
            };
            int source=belt(tap.p);
            if(source<0)continue;
            for(Point step:{axis,axis*-1}){
                auto target=pin+step,base=arm.p+step,q=tap.p+step;
                if(target.x<corner.x||target.x>=end.x||target.y<corner.y||target.y>=end.y||
                   q==before.p||q==after.p||!occupied.freeSquare(base,1,s.width,s.height))continue;
                int to=belt(q);
                if(to<0||s.assets[to].name!=s.assets[source].name)continue;
                int old=occupied.index(arm.p),next=occupied.index(base);
                occupied.wall[old]=0;occupied.wall[next]=1;
                bool opens=ranges::any_of(p.hw.supply(s.powerPrototype),[&](auto& pole){
                    auto shared=[&](Point post){return covers(left,post,pole)&&covers(right,post,pole);};
                    return shared(arm.p)&&!shared(base)&&covers(base,arm.p,pole)&&
                           occupied.freeSquare(arm.p,pole.size,s.width,s.height);
                });
                if(!opens){occupied.wall[old]=1;occupied.wall[next]=0;continue;}
                occupied.surface[old]=-1;occupied.surface[next]=tap.arm;
                arm.p=base;tap.p=q;
                ++moves;
                break;
            }
        }
    }
    return moves;
}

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
        return !report.excluded.contains(q)&&b.freeSquare(q,size,s.width,s.height);
    }
    int add(Point q,const Pole& pole){
        int id=s.add(q,pole.name);
        for(int y=0;y<pole.size;++y)for(int x=0;x<pole.size;++x)b.claim(q+Point{x,y},id);
        pending.push_back(id);
        report.placed.push_back(q);
        return id;
    }
    void root(bool coverEntry){
        // Score every reachable entry against the actual rectangular loads.
        // Rectangle differences count a load once, independent of its area.
        if(coverEntry){
            vector<Load> loads;
            Bounds envelope;
            demand([&](Load load){
                loads.push_back(load);
                envelope.include(load.pos,load.side);
                envelope.include(load.pos+load.tail,load.side);
            });
            set<Point> strips(s.serviceStrip.begin(),s.serviceStrip.end());
            const Pole* best=nullptr;
            Point pos{};
            int score=0;
            tuple<int,bool,int64_t,int,int> tie{};
            for(auto& pole:options){
                int rows=entryDepth(s.height,pole)+1,cols=s.width-pole.size+1;
                if(rows<=0||cols<=0||loads.empty())continue;
                int stride=cols+1;
                vector<int> gain((rows+1)*stride);
                for(auto load:loads){
                    auto [lo,hi]=load.sites(pole,cols,rows);
                    if(hi.x<=lo.x||hi.y<=lo.y)continue;
                    ++gain[lo.y*stride+lo.x];--gain[lo.y*stride+hi.x];
                    --gain[hi.y*stride+lo.x];++gain[hi.y*stride+hi.x];
                }
                for(int y=0;y<rows;++y)for(int x=0;x<cols;++x){
                    int i=y*stride+x;
                    if(x)gain[i]+=gain[i-1];
                    if(y)gain[i]+=gain[i-stride];
                    if(x&&y)gain[i]-=gain[i-stride-1];
                    int n=gain[i];
                    if(!n||(pole.connections==1&&n<int(loads.size())))continue;
                    int64_t diff=best?int64_t(n)*best->weight-int64_t(score)*pole.weight:1;
                    Point q{x,y};
                    if(diff<0||!fits(q,pole.size))continue;
                    auto bounds=envelope;bounds.include(q,pole.size);
                    auto key=tuple{bounds.area(),!strips.contains(q),
                                   separation2(center2(q,pole),envelope.lo+envelope.hi),y,x};
                    if(diff>0||key<tie){best=&pole;pos=q;score=n;tie=key;}
                }
            }
            if(best){s.anchor=pos;add(pos,*best);return;}
        }
        // The external supply is outside the top edge. The placement pass
        // reserves this footprint before it gives the board to the router.
        for(auto& pole:options)if(s.anchor.y<=entryDepth(s.height,pole)&&fits(s.anchor,pole.size)){
            add(s.anchor,pole);
            return;
        }
        // A fixed paired production row has no pre-reserved service square.
        for(auto& pole:options)for(int y=0;y<=entryDepth(s.height,pole);++y)
            for(int x=0;x<=s.width-pole.size;++x)if(fits({x,y},pole.size)){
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
        // Half-open rectangle of pole origins that cover at least one tile.
        Bounds sites(const Pole& pole,int cols,int rows)const{
            double reach=min<double>(pole.radius,fcc::geometry::axisLimit);
            int lo=int(ceil((pole.size-1)*.5-reach-eps));
            int hi=int(floor((pole.size-1)*.5+reach+eps));
            return {{max(0,pos.x-hi),max(0,pos.y-hi)},
                    {min(cols,pos.x+side+tail.x-lo),min(rows,pos.y+side+tail.y-lo)}};
        }
        bool served(Point post,const Pole& pole)const{
            return covers(pos,post,pole,Point{side,side}+tail);
        }
    };
    template<class F> void demand(F visit)const{demand(p,s,visit);}
    template<class F> static void demand(const Problem& p,const FactoryState& s,F visit){
        for(int i=0;i<int(s.machines.size());i++)if(p.module(i).electric){
            auto d=p.module(i).extent(s.machines[i].turn);
            visit(Load{s.machines[i].origin,1,d-Point{1,1}});
        }
        for(auto& a:s.assets){
            if(a.name==p.hw.arithmetic||(a.name==p.hw.decider&&a.net.empty()))
                visit(Load{a.p,1,secondCell(a.p,a.dir)-a.p});
            else if(p.hw.poweredPort(a.name))visit(Load{a.p,p.hw.side(a.name)});
        }
    }
    // Once the tree and controls are complete, a quality bonus only matters
    // where it is actually needed for coverage, copper or a signal relay.
    void sizePoles(const vector<array<int,2>>& wires,EquipmentChange& changes){
        if(!s.powerPrototype.empty()||ranges::none_of(options,[&](auto& a){return p.hw.level(a.name)>0;}))return;
        vector<int> poles;
        for(int i=0;i<int(s.assets.size());++i)if(p.hw.pole(s.assets[i].name))poles.push_back(i);
        vector<Load> loads;
        demand([&](Load item){loads.push_back(item);});
        vector<int> count(loads.size());
        for(int id:poles)for(size_t j=0;j<loads.size();++j)
            count[j]+=loads[j].served(s.assets[id].p,type(id));
        set<int> signals;
        int first=int(s.machines.size())+1;
        for(auto [a,z,color]:s.signals){signals.insert(a-first);signals.insert(z-first);}
        for(auto [a,i,z,j]:s.meterWires){signals.insert(a);signals.insert(z);}
        for(int id:poles){
            auto& site=s.assets[id];
            const auto& old=type(id);
            if(!p.hw.level(old.name))continue;
            int degree=site.p==s.anchor;
            int64_t span=0;
            for(auto [i,j]:wires)if(i==id||j==id){
                int other=i==id?j:i;
                ++degree;
                span=max(span,separation2(center2(site.p,old),center2(s.assets[other].p,type(other))));
            }
            auto best=&old;
            for(auto& pole:options){
                if(p.hw.prototype(pole.name)!=p.hw.prototype(old.name)||p.hw.level(pole.name)>=p.hw.level(best->name)||
                   pole.size!=old.size||pole.connections<degree||!copperLength(span,pole,pole))continue;
                if(site.p==s.anchor&&site.p.y>entryDepth(s.height,pole))continue;
                if(signals.contains(id)&&(!p.hw.circuitReach.contains(pole.name)||
                   p.hw.circuitReach.at(pole.name)<p.hw.circuitReach.at(old.name)))continue;
                bool valid=true;
                for(size_t j=0;j<loads.size();++j)if(count[j]==1&&loads[j].served(site.p,old)&&!loads[j].served(site.p,pole)){
                    valid=false;break;
                }
                if(valid)best=&pole;
            }
            if(best==&old)continue;
            for(size_t j=0;j<loads.size();++j)
                count[j]+=int(loads[j].served(site.p,*best))-int(loads[j].served(site.p,old));
            changes.record(p.hw,site.name,best->name);
            site.name=best->name;
            ++changes.poles;
        }
    }
    void cover(){
        Timer coverage(ParallelWork::current?&ParallelWork::current->cover:nullptr);
        vector<Load> loads;
        demand([&](Load load){
            int id=pending.front();
            if(!load.served(s.assets[id].p,type(id)))loads.push_back(load);
        });
        if(loads.empty())return;

        struct Site {
            Point pos;
            const Pole* pole;
            int gain=0;
            pair<bool,int64_t> link{true,numeric_limits<int64_t>::max()};
        };
        vector<Site> sites;
        vector<int> index(options.size()*s.width*s.height,-1);
        auto update=[&](Load load,int change){
            int offset=0;
            for(auto& pole:options){
                auto [lo,hi]=load.sites(pole,s.width-pole.size+1,s.height-pole.size+1);
                for(int y=lo.y;y<hi.y;++y)for(int x=lo.x;x<hi.x;++x){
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
        // Track copper components while choosing sites. For equal coverage,
        // a pole that joins two banks can save an otherwise necessary relay.
        // connect() still builds and checks the actual degree-limited tree.
        vector<int> component{0};
        struct Candidate {
            Site* site=nullptr;
            int joined=0;
            vector<int> seen;
            int stamp=0;
        };
        int groups=1,labels=1;
        auto contacts=[&](const Site& site,Candidate& local){
            auto& seen=local.seen;
            seen.resize(labels);
            int stamp=++local.stamp;
            int count=0;
            for(size_t i=0;i<pending.size();++i){
                int id=pending[i];
                if(seen[component[i]]==stamp||!copperLength(separation2(center(id),
                   center2(site.pos,*site.pole)),type(id),*site.pole))continue;
                seen[component[i]]=stamp;
                if(++count==min(groups,site.pole->connections))break;
            }
            return count;
        };
        // Reduce contiguous slices in enumeration order. Earlier sites
        // still win exact ties, including when a helper is unavailable.
        auto pool=ParallelWork::team;
        int partitions=pool?min(pool->limit,max(1,int(sites.size()/4096))):1;
        vector<Candidate> candidates(partitions);
        auto difference=[](const Site& a,const Site* best)->int64_t{
            return best?int64_t(a.gain)*best->pole->weight-int64_t(best->gain)*a.pole->weight:1;
        };
        auto consider=[&](Candidate& result,Site& site,int links){
            auto gain=difference(site,result.site);
            if(gain>0||(gain==0&&(links>result.joined||(links==result.joined&&site.link<result.site->link)))){
                result.site=&site;result.joined=links;
            }
        };
        while(!loads.empty()){
            int last=pending.back();
            auto origin=center(last);
            auto& source=type(last);
            auto scan=[&](int lane,int width){
                auto& local=candidates[lane];
                local.site=nullptr;local.joined=0;
                for(size_t i=sites.size()*lane/width;i<sites.size()*(lane+1)/width;++i){
                    auto& site=sites[i];
                    if(!site.gain||!fits(site.pos,site.pole->size))continue;
                    auto d=separation2(origin,center2(site.pos,*site.pole));
                    site.link=min(site.link,pair{!copperLength(d,source,*site.pole),d});
                    if(difference(site,local.site)<0)continue;
                    consider(local,site,site.link.first?0:groups==1?1:contacts(site,local));
                }
            };
            int lanes=1;
            if(partitions>1)lanes=pool->lanes(partitions,scan);
            else scan(0,1);
            if(lanes>1)++ParallelWork::current->coverRounds;
            auto& chosen=candidates.front();
            for(int i=1;i<lanes;++i)if(candidates[i].site)
                consider(chosen,*candidates[i].site,candidates[i].joined);
            auto best=chosen.site;
            int joined=chosen.joined;
            if(!best)fail("power coverage",loads.front().pos);
            if(joined){
                int label=component.front();
                if(groups>1){
                    contacts(*best,chosen);
                    auto& seen=chosen.seen;
                    auto stamp=chosen.stamp;
                    label=int(find(seen.begin(),seen.end(),stamp)-seen.begin());
                    for(int& id:component)if(seen[id]==stamp)id=label;
                }
                component.push_back(label);
            }else{
                component.push_back(labels++);
            }
            groups+=1-joined;
            add(best->pos,*best->pole);
            erase_if(loads,[&](Load load){
                if(!load.served(best->pos,*best->pole))return false;
                update(load,-1);
                return true;
            });
        }
    }
    ReservePin relay(Point pos,const Pole& pole)const{
        auto it=p.hw.circuitReach.find(pole.name);
        return {center2(pos,pole),it==p.hw.circuitReach.end()?0.:it->second};
    }
    // Covering each terminal does not ensure a connected signal network:
    // other controllers may have claimed the intermediate poles. Grow
    // either frontier by a real, powered relay. This is a constructive
    // move only. An unresolved gap is local to this wire assignment.
    int bridge(ReservePin a,ReservePin z,vector<array<int,2>>& copper){
        vector<int> degree(s.assets.size(),0),posts;
        for(auto [i,j]:copper){++degree[i];++degree[j];}
        for(int i=0;i<int(s.assets.size());++i)if(p.hw.pole(s.assets[i].name)&&
            degree[i]+(s.assets[i].p==s.anchor)<type(i).connections)posts.push_back(i);
        auto gap=separation2(a.center2,z.center2);
        tuple<int64_t,int,int64_t> rank{gap,INT_MAX,INT64_MAX};
        Point best{};
        const Pole* selected=nullptr;
        int peer=-1;
        for(int end:{0,1}){
            if(end)swap(a,z);
            for(auto& pole:options){
                auto it=p.hw.circuitReach.find(pole.name);
                if(it==p.hw.circuitReach.end()||it->second<=0||pole.connections<1)continue;
                int span=int(ceil(min(a.reach,it->second)+.5*pole.size));
                for(int y=max(0,a.center2.y/2-span);y<=min(s.height-pole.size,a.center2.y/2+span);++y)
                for(int x=max(0,a.center2.x/2-span);x<=min(s.width-pole.size,a.center2.x/2+span);++x){
                    Point q{x,y};
                    auto pin=relay(q,pole);
                    auto left=separation2(pin.center2,z.center2);
                    if((left>=gap&&!pin.reaches(z))||!pin.reaches(a)||!fits(q,pole.size))continue;
                    auto cost=tuple{pin.reaches(z)?int64_t{0}:left,pole.weight,left};
                    if(cost>=rank)continue;
                    for(int id:posts)if(copperLength(separation2(pin.center2,center(id)),type(id),pole)){
                        best=q;selected=&pole;peer=id;rank=cost;
                        break;
                    }
                }
            }
        }
        if(!selected)return -1;
        int id=add(best,*selected);
        ++report.relays;
        copper.push_back({peer,id});
        return id;
    }
    // A large substation can power a control outside the reach of its
    // red/green wire. Include these loads before building the copper tree.
    void signalLoads(bool joint=false){
        if(!joint&&(!p.reserves.empty()||!p.retention.empty())){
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
                auto it=p.hw.circuitReach.find(pole.name);
                if(it==p.hw.circuitReach.end()||it->second<=0)continue;
                int reach=int(ceil(min(pin.reach,it->second)+.5*pole.size));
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
    // A closer relay is sufficient, but not necessary, for a connection.
    // Search outward from every tree socket. Vertices are (site, pole type);
    // a different footprint or wire reach at the same tile is a different move.
    struct Relay {Point pos;const Pole* pole;};
    struct Bridge {int from,to;vector<Relay> path;};
    template<class Visit>
    bool relaySites(Point start,const Pole& source,Visit visit)const{
        size_t offset=0;
        auto from=center2(start,source);
        for(auto& pole:options){
            if(pole.connections>=2){
                int r=int(ceil(min<double>(max(s.width,s.height),min(source.wire,pole.wire))+
                               .5*abs(source.size-pole.size)));
                for(int y=max(0,start.y-r);y<=min(s.height-pole.size,start.y+r);++y)
                for(int x=max(0,start.x-r);x<=min(s.width-pole.size,start.x+r);++x){
                    Point q{x,y};
                    if(copperLength(separation2(from,center2(q,pole)),source,pole)&&
                       visit(offset+y*s.width+x,q,pole))return true;
                }
            }
            offset+=size_t(s.width)*s.height;
        }
        return false;
    }
    optional<Bridge> bridge(const vector<int>& tree,const vector<int>& degree)const{
        struct Step {Relay post;int parent;};
        vector<Step> wave;
        const size_t area=size_t(s.width)*s.height;
        vector<int> target(area*options.size(),-1);
        vector<bool> seen(target.size());
        for(int j:pending)relaySites(s.assets[j].p,type(j),[&](size_t id,Point,const Pole&){
            target[id]=j;return false;
        });
        bool large=ranges::any_of(options,[](auto& pole){return pole.size>1;});
        Bridge result{};
        auto extend=[&](Point p0,const Pole& source,int parent){
            return relaySites(p0,source,[&](size_t id,Point q,const Pole& pole){
                if(seen[id])return false;
                if(!fits(q,pole.size)){seen[id]=true;return false;}
                // A large footprint may intersect a different site on this path.
                if(large)for(int k=parent;k>=0;k=wave[k].parent){
                    auto [pos,other]=wave[k].post;
                    if(q.x<pos.x+other->size&&q.y<pos.y+other->size&&
                       pos.x<q.x+pole.size&&pos.y<q.y+pole.size)return false;
                }
                seen[id]=true;
                wave.push_back({{q,&pole},parent});
                if(target[id]<0)return false;
                result.to=target[id];
                int k=int(wave.size())-1;
                for(;k>=0;k=wave[k].parent)result.path.push_back(wave[k].post);
                result.from=~k;
                ranges::reverse(result.path);
                return true;
            });
        };
        for(int id:tree)if(degree[id]<type(id).connections&&extend(s.assets[id].p,type(id),~id))return result;
        for(int i=0;i<int(wave.size());++i){
            auto post=wave[i].post;
            if(extend(post.pos,*post.pole,i))return result;
        }
        return {};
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
                if(edge.parent<0||!available(tree[edge.parent])){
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
                relaySites(s.assets[from].p,type(from),[&](size_t,Point pos,const Pole& pole){
                    auto d=separation2(center2(pos,pole),center(to));
                    if(d<best&&fits(pos,pole.size)){q=pos;best=d;chosen=&pole;}
                    return false;
                });
                if(chosen){
                    ++report.relays;
                    to=add(q,*chosen);degree.resize(s.assets.size());
                }else{
                    auto path=bridge(tree,degree);
                    if(!path){
                        Point mid=center(from)+center(to);
                        fail("power bridge",{mid.x/4,mid.y/4});
                    }
                    from=path->from;to=path->to;
                    for(auto [pos,pole]:path->path){
                        int id=add(pos,*pole);
                        pending.pop_back();
                        degree.resize(s.assets.size());
                        ++report.relays;
                        ++degree[from];++degree[id];wires.push_back({from,id});
                        tree.push_back(id);from=id;
                    }
                    // Several vertices entered the tree in one expansion.
                    for(int j:pending)bestEdge[j-base]=Edge{};
                }
            }
            ++degree[from];++degree[to];wires.push_back({from,to});tree.push_back(to);erase(pending,to);
        }
        if(reduce)prune(tree,wires);

        return wires;
    }
};
inline vector<array<int,2>> power(const Problem& p,FactoryState& s,Board& b,GridReport& report,GridPolicy policy,bool reduce,
                           vector<ReservePin> controls={}){
    report.placed.clear();
    report.gap.reset();
    PowerGrid grid{p,s,b,{},report};
    grid.controls=move(controls);
    if(policy==GridPolicy::Reserve){
        // Board::reserve already owns every tile of the inlet.
        grid.pending.push_back(s.add(s.anchor,grid.options.front().name));
    }else grid.root(policy==GridPolicy::Cover);
    if(policy==GridPolicy::Local&&p.beacons.empty())grid.supply();
    else grid.cover();
    // Pre-routing reservations do not yet have a readable return belt.
    if(policy!=GridPolicy::Reserve)grid.signalLoads(s.routeSignals);
    Timer connections(ParallelWork::current?&ParallelWork::current->connect:nullptr);
    return grid.connect(reduce);
}

// Use twice the entity centre. A 2x2 collector sits on a tile corner.
inline vector<Point> strikeTargets(const Problem& p,const FactoryState& s){
    vector<Point> targets;
    for(int i=0;i<int(s.machines.size());++i){
        auto& m=s.machines[i];
        targets.push_back(m.origin*2+p.module(i).extent(m.turn));
    }
    for(auto& a:s.assets)if(!p.hw.attractors.contains(a.name)){
        int size=p.hw.side(a.name);
        Point end=a.branchSide?a.other():p.hw.twoTiles(a.name)?secondCell(a.p,a.dir):a.p+Point{size-1,size-1};
        targets.push_back(a.p+end+Point{1,1});
    }
    return targets;
}
inline bool protectedBy(Point target,Point q,const Hardware::Attractor& rod){
    return separation2(target,q*2+Point{rod.size,rod.size})<=4*rod.radius*rod.radius+eps;
}
inline void coverSite(const Problem& p,FactoryState& s,Board& b,bool beforeGrid=false){
    if(!p.lightning)return;
    auto targets=strikeTargets(p,s);
    if(s.jointServices&&!beforeGrid){
        for(auto& a:s.assets)if(p.hw.attractors.contains(a.name))
            erase_if(targets,[&](Point q){return protectedBy(q,a.p,p.hw.attractors.at(a.name));});
        if(targets.empty())return;
    }
    vector<int> poles;
    for(int i=0;i<int(s.assets.size());++i)if(p.hw.pole(s.assets[i].name))poles.push_back(i);
    struct Site {Point q;string name;};
    map<string,double> price;
    for(auto& [name,rod]:p.hw.attractors){
        auto quote=p.hw.construction.evaluate({{{p.hw.prototype(name),p.hw.quality(name),true},1}});
        price[name]=quote.unknown.empty()&&quote.us>0?double(quote.us):double(rod.size)*rod.size;
    }
    // Generate only sites covering the current pivot. The construction
    // order is a proposal, never a proof of infeasibility.
    auto hits=[&](const Site& a,Point t){return protectedBy(t,a.q,p.hw.attractors.at(a.name));};
    auto complete=[&](vector<Site> plan,bool weighted,bool reverse,int limit){
        vector<Point> pending=targets;
        if(reverse)ranges::reverse(pending);
        auto take=[&](const Site& a){erase_if(pending,[&](Point t){return hits(a,t);});};
        for(auto& a:plan)take(a);
        while(!pending.empty()){
            if(int(plan.size())>=limit)return vector<Site>{};
            Point pivot=pending.back();
            Site best{};
            tuple<double,int,int,int> rank{};
            for(auto& [name,r]:p.hw.attractors){
                int n=r.size,reach=int(ceil(min(r.radius,double(max(s.width,s.height)))))+1;
                Point mid{(pivot.x-n)/2,(pivot.y-n)/2};
                for(int y=max(0,mid.y-reach);y<=min(s.height-n,mid.y+reach);++y)
                for(int x=max(0,mid.x-reach);x<=min(s.width-n,mid.x+reach);++x){
                    Point q{x,y};
                    if(!protectedBy(pivot,q,r)||!b.freeSquare(q,n,s.width,s.height))continue;
                    if(ranges::any_of(plan,[&](auto& a){
                        int m=p.hw.side(a.name);
                        return x<a.q.x+m&&a.q.x<x+n&&y<a.q.y+m&&a.q.y<y+n;
                    }))continue;
                    if(!beforeGrid&&!ranges::any_of(poles,[&](int id){
                        auto& a=s.assets[id];return covers(q,a.p,*p.hw.pole(a.name),n);
                    }))continue;
                    int gain=int(ranges::count_if(pending,[&](Point t){return protectedBy(t,q,r);}));
                    auto value=tuple{gain/(weighted?price.at(name):1.),-p.hw.level(name),-n,gain};
                    if(value>rank){rank=value;best={q,name};}
                }
            }
            if(best.name.empty())return vector<Site>{};
            take(best);plan.push_back(move(best));
        }
        return plan;
    };
    vector<Site> best;
    Score incumbent{};
    auto consider=[&](vector<Site> plan){
        if(plan.empty())return;
        auto count=s.assets.size();
        for(auto& a:plan)s.add(a.q,a.name);
        auto cost=score(p,s);
        s.assets.erase(s.assets.begin()+count,s.assets.end());
        if(best.empty()||cost.effort.fewerPremium(incumbent.effort)||
           (!incumbent.effort.fewerPremium(cost.effort)&&
            (cost.effort.cheaper(incumbent.effort)||(!incumbent.effort.cheaper(cost.effort)&&
              tuple{plan.size(),cost.bill,cost.bodyArea}<tuple{best.size(),incumbent.bill,incumbent.bodyArea})))){
            best=move(plan);incumbent=move(cost);
        }
    };
    for(bool reverse:{false,true}){
        consider(complete({},false,reverse,INT_MAX));
        if(p.hw.attractors.size()>1)consider(complete({},true,reverse,INT_MAX));
    }
    if(best.empty())throw Blocked("lightning coverage");
    // Redundancy elimination and bounded 2->1 / 3->2 exchanges.
    for(int i=int(best.size())-1;i>=0;--i){
        auto plan=best;
        plan.erase(plan.begin()+i);
        consider(complete(move(plan),false,false,int(best.size())-1));
    }
    for(int width:{2,3})for(int i=0;i+width<=int(best.size());++i){
        auto plan=best;
        plan.erase(plan.begin()+i,plan.begin()+i+width);
        consider(complete(move(plan),false,true,int(best.size())-1));
    }
    for(auto& a:best){
        int id=s.add(a.q,a.name),n=p.hw.side(a.name);
        for(int y=0;y<n;++y)for(int x=0;x<n;++x)b.claim(a.q+Point{x,y},id);
    }
}
}
