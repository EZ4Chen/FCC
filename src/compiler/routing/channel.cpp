// FactoryCC negotiated multi-layer belt router. Padding covers the longest permitted jump.
// A state is the next surface tile and the heading of the material entering it.
#include <algorithm>
#include <array>
#include <queue>
#include <tuple>
#include <limits>
#include <vector>
#include <cstdint>
#include <cmath>
using namespace std;

#include "routing/channel.hpp"
using Route=ChannelPath;
struct Entry {
    int cost,actual,state;
    bool operator<(const Entry &e)const {
        if(cost!=e.cost)return cost>e.cost;
        if(actual!=e.actual)return actual<e.actual;
        return state>e.state;
    }
};
struct Maze {
    const ChannelRules& rules;
    int w,n,disc,offset[4],endpoints;
    const unsigned char *wall;
    vector<int> busy,price,parent,span,level;
    // Higher words decrease for successive requests. A score from a prior
    // request is always larger than any cost in the current one.
    vector<uint64_t> dist;
    uint64_t serial=0;
    vector<Entry> heap;
    // Marks belong to one expanded state, including any underground mouths.
    vector<uint32_t> recent;
    uint32_t epoch=0;
    const int* hint=nullptr;
    int stuck=0;
    bool compact,tariff=false;
    int refine;
    Maze(int stride,int size,int depth,const unsigned char *blocked,const ChannelRules& profile):
        rules(profile),w(stride),n(size),disc(depth),endpoints((1+rules.layers*2)*n),
        wall(blocked),busy(endpoints+n),price(busy.size()),
        parent(4*n),span(4*n),level(4*n),dist(4*n,UINT64_MAX),recent(n){
        refine=(disc-1)/8;
        disc-=refine*8;
        compact=disc>4;
        if(compact)disc-=4;
        offset[0]=-w;offset[1]=1;offset[2]=w;offset[3]=-1;
    }
    // Charge short local connections in the same resource graph as long
    // routes. The extra layer excludes two tunnels sharing a single pickup.
    template<class F> void resources(const Crossing& c,int grade,F visit)const{
        int step=offset[c.dir];
        if(!grade){
            for(int k=1;k<c.length;k++)visit(c.first+step*k);
        }else{
            int base=n*(1+c.dir%2+2*(grade-1));
            for(int k=0;k<=c.length;k++)visit(base+c.first+step*k);
            visit(endpoints+c.first);visit(endpoints+c.first+step*c.length);
        }
    }
    void occupy(const Crossing& c,int change){
        resources(c,c.level,[&](int r){busy[r]+=change;});
    }
    void choose(Crossing& c,int penalty){
        if(c.fixed)return;
        if(!c.level){
            bool conflict=false;
            resources(c,0,[&](int r){conflict|=busy[r]>1;});
            if(!conflict)return;
        }
        occupy(c,-1);
        auto crossingCost=[&](int grade){
            int value=grade?14+2*(grade-c.minLevel):0;
            resources(c,grade,[&](int r){
                if(r>=endpoints&&busy[r])value=10000000;
                else value+=price[r]+penalty*busy[r];
            });
            return value;
        };
        c.level=0;
        int best=crossingCost(0);
        for(int grade=c.minLevel;grade<=rules.layers;++grade){
            if(c.length>rules.span[grade])continue;
            int val=crossingCost(grade);
            if(val<best&&val<10000000){c.level=grade;best=val;}
        }
        occupy(c,1);
    }
    bool route(const Request& t, Route& r,int penalty,vector<int>* expanded=nullptr){
        if(!serial){fill(dist.begin(),dist.end(),UINT64_MAX);}
        serial-=uint64_t{1}<<32;
        heap.clear();
        int src=t.a*4+t.h,dest=-1;
        int x=t.b%w,y=t.b/w;
        // Penalize a pair of portals independently of buried length. Late
        // sweeps use a stricter price while keeping all other routes locked.
        int portals=refine<7?14:(refine==7?22:refine==8?29:37);
        // With all other routes fixed, price the actual installed belts and
        // both mouths of each jump. Intermediate underground cells cost no
        // hardware. The bound holds even for the longest legal tunnel.
        if(tariff&&!rules.belt[t.minLevel])return false;
        int unit=tariff?rules.belt[t.minLevel]:10;
        auto arrival=[&](int q){return tariff&&q==t.b?unit:0;};
        auto man=[&](int p){return abs(p%w-x)+abs(p/w-y);};
        auto fee=[&](int p){return price[p]+penalty*busy[p];};
        auto bias=[&](int q){
            if(t.axis<0)return 0;
            int a=q%w-rules.padding,b=q/w-rules.padding;
            if(t.axis)swap(a,b);
            return min(2,min(abs(a-t.line),abs(b-t.band)));
        };
        dist[src]=serial;parent[src]=-1;
        heap.push_back({0,0,src});
        int nearest=10000000;
        int landing=-1,landingLength=0,landingGrade=0,bestCost=100000000;
        while(!heap.empty()){
            pop_heap(heap.begin(),heap.end());Entry e=heap.back();heap.pop_back();
            int s=e.state,p=s/4,h=s%4;
            if(dist[s]!=serial+e.actual)continue;
            if(e.cost>=bestCost)break;
            if(p==t.b){if((h+2)%4!=t.end){dest=s;landing=-1;break;}continue;}
            if(expanded)expanded->push_back(s);
            if(man(p)<nearest){nearest=man(p);stuck=p;}
            // A dominated transition cannot change the route. On first
            // improvement mark the states in jump range just once for
            // all legal headings, jump lengths and tunnel grades.
            bool marked=false;
            auto relax=[&](int q,int a,int jump,int tier,int v){
                int z=q*4+a;
                if(v>=100000000||serial+v>=dist[z])return;
                if(hint&&hint[z]>=100000000) return;
                if(!marked){
                    marked=true;
                    if(++epoch==0){fill(recent.begin(),recent.end(),0);++epoch;}
                    for(int u=s,k=0;u!=-1&&k<rules.reach+2;u=parent[u],++k){
                        recent[u/4]=epoch;
                        if(u!=src&&span[u]>1)recent[u/4-offset[u%4]]=epoch;
                    }
                }
                if(recent[q]==epoch||(jump>1&&recent[q-offset[a]]==epoch))return;
                parent[z]=s;span[z]=jump;level[z]=tier;dist[z]=serial+v;
                int estimate=hint&&!tariff?hint[z]:man(q)*(tariff?rules.bound[t.minLevel]:refine>=5?9:12);
                heap.push_back({v+estimate,v,z});
                push_heap(heap.begin(),heap.end());
            };
            for(int a:{h,(h+1)%4,(h+3)%4}){
                int q=p+offset[a];
                if(q==t.a || (wall[q] && q!=t.b))continue;
                int surface=fee(q);
                if(refine&&surface>=10000000)continue;
                relax(q,a,1,t.minLevel,e.actual+unit+arrival(q)+(a==h?0:tariff?1:6)+surface+bias(q));
            }
            int inc=offset[h];
            // Test the geometry once per outlet, independent of grade. Only a
            // legal outlet needs a buried price. Extend each layer's prefix
            // lazily and stop when its nonnegative lower bound cannot win.
            int charged[33],prefix[33];
            for(int layer=t.minLevel;layer<=t.maxLevel;++layer){charged[layer]=0;prefix[layer]=0;}
            for(int len=1;len<=rules.reach;++len){
                int u=p+inc*len,q=u+inc;
                if(u==t.a||(u==t.b&&!compact))break;
                if(len<2)continue;
                bool sink=u==t.b;
                if(sink?h!=t.end:(wall[u]||(q!=t.b&&wall[q])||q==t.a))continue;
                int mouth=fee(u),after=sink?0:fee(q);
                if(refine&&(mouth>=10000000||after>=10000000))continue;
                // Every buried surcharge is nonnegative. If the two surface
                // cells alone cannot improve this heading, leave every layer's
                // lazy prefix untouched until the next competitive outlet.
                int base=e.actual+mouth+after+(tariff?(sink?0:arrival(q)):10*(len+!sink)+portals-disc*len);
                if(sink?base>=bestCost:serial+base>=dist[q*4+h])continue;
                int best=100000000,choice=0;
                for(int layer=t.minLevel;layer<=t.maxLevel;++layer){
                    if(rules.span[layer]<len)continue;
                    if(tariff&&!rules.mouth[layer])continue;
                    int premium=tariff?2*rules.mouth[layer]:(layer-t.minLevel)*2;
                    if(!tariff&&premium>=best)break;
                    int& extra=prefix[layer];
                    if(extra>=10000000||extra+premium>=best)continue;
                    int origin=n*(1+(h%2)+2*(layer-1))+p;
                    for(int k=charged[layer];k<=len;++k){
                        extra+=fee(origin+inc*k);
                        if(extra>=10000000)break;
                    }
                    charged[layer]=len+1;
                    if(extra<10000000&&extra+premium<best){best=extra+premium;choice=layer;}
                }
                if(!choice)continue;
                if(sink){
                    // A correctly oriented final outlet is itself the socket.
                    int v=base+best;
                    if(v<bestCost){bestCost=v;landing=s;landingLength=len;landingGrade=choice;}
                }else if(best<10000000)relax(q,h,len+1,choice,base+best);
            }
        }
        if(dest==-1 && landing==-1)return false;
        r.tiles.clear();r.use.clear();
        if(landing!=-1){
            dest=landing;
            int p=dest/4,a=t.end;
            r.tiles.push_back({t.b,a,2,landingGrade});r.use.push_back(t.b);
            r.tiles.push_back({p,a,1,landingGrade});r.use.push_back(p);
            int base=n*(1+(a%2)+2*(landingGrade-1));
            for(int k=0;k<=landingLength;k++)r.use.push_back(base+p+k*offset[a]);
        }else{r.tiles.push_back({t.b,t.end,0,t.minLevel});r.use.push_back(t.b);}
        for(int z=dest;z!=src;z=parent[z]){
            int p=parent[z]/4,a=z%4,len=span[z],grade=level[z];
            if(len>1){
                int exit=z/4-offset[a];
                r.tiles.push_back({exit,a,2,grade});r.use.push_back(exit);
                int base=n*(1+(a%2)+2*(grade-1));
                for(int k=0;k<len;k++)r.use.push_back(base+p+k*offset[a]);
            }
            r.tiles.push_back({p,a,len>1?1:0,grade});r.use.push_back(p);
        }
        reverse(r.tiles.begin(),r.tiles.end());
        return true;
    }
};

struct Changes {
    ChannelMemo* memo;
    vector<unsigned char> dirty;
    bool compare=false;
    int n,w,reach,position=0;
    void invalidate(int k){
        int q=k%n;
        if(dirty[q]==31)return;
        dirty[q]=31;
        // Straight jumps inspect both mouths, all buried tiles and the
        // first surface cell beyond the outlet. Turns inspect one cell.
        int inc[4]={-w,1,w,-1};
        for(int h=0;h<4;++h){
            int at=q-inc[h];
            dirty[at]|=15;
            for(int j=2;j<=reach+1;j++)dirty[q-j*inc[h]]|=static_cast<unsigned char>(1<<h);
        }
    }
    void changed(vector<int>& old,const vector<int>& next){
        if(compare&&old!=next){
            for(int i:old)invalidate(i);
            for(int i:next)invalidate(i);
        }
        old=next;
    }
    Changes(ChannelMemo* store,const Maze& grid,const int* locks,int m,vector<Crossing>* gaps):
        memo(store),n(grid.n),w(grid.w),reach(grid.rules.reach){
        if(!memo)return;
        int mode=grid.refine<7?min(grid.refine,5):min(grid.refine,9);
        compare=memo->stride==w&&memo->mode==mode&&int(memo->wall.size())==n;
        if(compare){
            dirty.resize(n);
            for(int u=0;u<n;++u)if(memo->wall[u]!=grid.wall[u])invalidate(u);
        }else memo->prefix.clear();
        memo->wall.assign(grid.wall,grid.wall+n);
        memo->stride=w;memo->mode=mode;
        vector<int> reserved;
        if(m)reserved.assign(locks,locks+m);
        changed(memo->locks,reserved);
        reserved.clear();
        if(gaps)for(auto& c:*gaps)grid.resources(c,c.level,[&](int i){reserved.push_back(i);});
        changed(memo->openings,reserved);
    }
    bool initial(Maze& grid,const Request& job,Route& out,int penalty){
        auto& routes=memo->prefix;
        bool old=position<int(routes.size());
        if(!old)routes.emplace_back();
        auto& c=routes[position++];
        auto& prev=c.request;
        if(old&&compare&&prev.a==job.a&&prev.b==job.b&&prev.h==job.h&&prev.end==job.end&&
           prev.minLevel==job.minLevel&&prev.maxLevel==job.maxLevel&&prev.axis==job.axis&&
           prev.band==job.band&&prev.line==job.line&&
           none_of(c.expanded.begin(),c.expanded.end(),[&](int s){return dirty[s/4]&(1<<(s%4));})){
            out.tiles=c.tiles;out.use=c.resources;
            ++memo->reused;
            return true;
        }
        ++memo->routed;
        c.request=job;c.expanded.clear();
        if(!grid.route(job,out,penalty,&c.expanded)){
            routes.resize(position-1);
            return false;
        }
        if(compare&&old&&out.use!=c.resources){
            for(int i:c.resources)invalidate(i);
            for(int i:out.use)invalidate(i);
        }
        c.tiles=out.tiles;c.resources=out.use;
        return true;
    }
    ~Changes(){
        if(memo&&int(memo->prefix.size())>position)memo->prefix.resize(position);
    }
};

// Try to shorten an expensive detour even when its cheaper path needs an
// occupied resource. Reroute the displaced connections as one transaction:
// fixed walls, crossings and all untouched routes stay locked throughout.
bool betterInstallation(const ChannelQuote& next,const ChannelQuote& current){
    if(next.bill<0)return false;
    if(current.bill<0)return true;
    // Follow savings when proposing the next exchange. The caller keeps
    // the complete installations on both sides of an area/work tradeoff.
    if(next.unknown==current.unknown&&next.work!=current.work)return next.work<current.work;
    return next.bodyArea<current.bodyArea;
}
template<class Cost,class Assess>
void exchangeRoutes(Maze& grid,Request* jobs,vector<Route>& paths,vector<int>& prices,
                    const int* guides,Cost cost,Assess assess,ChannelQuote current,RouteExchange& report,
                    const RouteAccess* access){
    const int n=grid.n,count=int(paths.size());
    if(count<2&&!access)return;
    const auto* rigid=grid.wall;
    vector<unsigned char> open;
    if(access&&!access->passages.empty()){
        open.assign(rigid,rigid+n);
        for(int cell:access->passages)open[cell]=0;
    }
    vector<int> owner(grid.busy.size(),-1),order;
    vector<int> detour(count);
    auto reverseExit=[&](int j){
        if(!access||!access->reversible.at(j))return false;
        auto& t=jobs[j];
        int shift=grid.offset[t.h];
        return abs((t.a+shift)/grid.w-t.b/grid.w)+abs((t.a+shift)%grid.w-t.b%grid.w)>
               abs(t.a/grid.w-t.b/grid.w)+abs(t.a%grid.w-t.b%grid.w);
    };
    auto update=[&](int j,const Route& r,int change){
        bool legal=true;
        for(int k:r.use){
            if(change>0&&grid.busy[k])legal=false;
            grid.busy[k]+=change;
            if(j>=0)owner[k]=change>0?j:-1;
        }
        return legal;
    };
    auto saving=[&](int j){
        auto& t=jobs[j];
        int steps=abs(t.a/grid.w-t.b/grid.w)+abs(t.a%grid.w-t.b%grid.w)+1;
        return prices[j]-grid.rules.bound[t.minLevel]*steps;
    };
    for(int j=0;j<count;++j){
        for(int k:paths[j].use)owner[k]=j;
        if(reverseExit(j)||!open.empty()){
            auto& t=jobs[j];
            int prev=t.a;
            for(auto& v:paths[j].tiles){
                detour[j]+=abs(v.cell/grid.w-prev/grid.w)+abs(v.cell%grid.w-prev%grid.w);
                prev=v.cell;
            }
            detour[j]-=abs(t.a/grid.w-t.b/grid.w)+abs(t.a%grid.w-t.b%grid.w);
        }
        if(saving(j)>0)order.push_back(j);
    }
    // Count the surface a replacement can free as well as the possible
    // construction savings. A long underground jump ties up only two cells.
    auto pressure=[&](int j){
        return saving(j)+1LL*grid.rules.bound[jobs[j].minLevel]*paths[j].tiles.size();
    };
    stable_sort(order.begin(),order.end(),[&](int a,int b){return pressure(a)>pressure(b);});
    // Negotiate shared belts first. Use one of the same probes to close
    // the largest detour against the resulting fixed neighboring routes.
    int joint=-1;
    if(!order.empty()){
        auto at=max_element(order.begin(),order.end(),[&](int a,int b){return detour[a]<detour[b];});
        if(detour[*at]>0){joint=*at;order.erase(at);}
    }
    // Bound extra path searches, even on a large congested floorplan.
    size_t budget=size_t(ceil(sqrt(count)))-size_t(joint>=0);
    if(order.size()>budget)order.resize(budget);
    if(joint>=0)order.push_back(joint);
    auto reroute=[&](int j,Route& r,int penalty){
        grid.hint=guides?guides+size_t(j)*4*n:nullptr;
        return grid.route(jobs[j],r,penalty);
    };
    for(int j:order){
        ++report.probes;
        Route probe;
        update(j,paths[j],-1);
        bool local=j==joint;
        auto request=jobs[j];
        if(local&&reverseExit(j))request.h=(request.h+2)%4;
        if(local&&!open.empty())grid.wall=open.data();
        bool found=local?grid.route(request,probe,10000000):
                         reroute(j,probe,max(1,grid.rules.belt[jobs[j].minLevel]/2));
        grid.wall=rigid;
        update(j,paths[j],1);
        if(!found||cost(probe)>=prices[j])continue;
        vector<int> group{j};
        bool legal=true;
        for(int k:probe.use)if(grid.busy[k]){
            int id=owner[k];
            if(id<0){legal=false;break;}
            if(find(group.begin(),group.end(),id)==group.end())group.push_back(id);
            if(group.size()>3){legal=false;break;}
        }
        if(!legal||(group.size()<2&&!local))continue;
        for(int id:group)update(id,paths[id],-1);
        vector<Route> next(group.size());
        next[0]=move(probe);
        int installed=0,delta=0;
        for(int id:group){
            auto& proposal=next[installed];
            if(installed&&!reroute(id,proposal,10000000)){legal=false;break;}
            ++installed;
            if(!update(-1,proposal,1)){legal=false;break;}
            int change=cost(proposal)-prices[id];
            delta+=change;
        }
        // Price a whole transaction on the same machine placement. Keep
        // the old paths until every displaced route and its power grid
        // have closed. A lower nominal channel cost is only a proposal.
        if(legal){
            auto swapGroup=[&](){
                for(size_t i=0;i<group.size();++i)swap(paths[group[i]],next[i]);
            };
            swapGroup();
            ++report.quoted;
            ChannelQuote candidate=assess(j);
            bool accept=betterInstallation(candidate,current);
            if(accept){
                if(current.bill<0)++report.rescued;
                else{
                    report.saving+=current.bill-candidate.bill;
                    for(int id:group)report.concessions+=candidate.legs.at(id)>current.legs.at(id);
                }
                ++report.accepted;
                report.after=candidate.bill;
                current=move(candidate);
                for(int id:group)prices[id]=cost(paths[id]);
            }else{
                if(candidate.bill<0)++report.blocked;
                if(delta<0)++report.rejectedCheaper;
                swapGroup();
            }
            for(size_t i=0;i<group.size();++i)
                update(-1,accept?paths[group[i]]:next[i],-1);
        }else for(int i=0;i<installed;++i)update(-1,next[i],-1);
        for(int id:group)update(id,paths[id],1);
    }
}

int routeChannels(int w,int n,const unsigned char *wall,const int *locks,int m,
        Request *jobs,int count,int rounds,int discount,Step *steps,int capacity,int *ends,int *stats,
        Congestion* feedback,vector<Crossing>* crossings,ChannelMemo* memo,const int* guides,const ChannelRules& rules,RouteExchange* exchange,const QuoteRoutes& quote,const RouteAccess* access){
    try{
        Maze grid(w,n,discount,wall,rules);
        for(int i=0;i<m;i++){
            grid.price[locks[i]]=10000000;
            ++grid.busy[locks[i]];
        }
        if(crossings)for(auto& c:*crossings)grid.occupy(c,1);
        // A far-away wall can change a reverse potential without changing
        // any locally inspected cell. Reuse only across identical terrain.
        if(guides&&memo&&(int(memo->wall.size())!=n||!equal(memo->wall.begin(),memo->wall.end(),wall)))
            memo->prefix.clear();
        Changes changes(memo,grid,locks,m,crossings);
        vector<Route> paths(count);
        if(feedback){*feedback={};feedback->contention.assign(count,0);}
        vector<int> order(count);
        for(int j=0;j<count;j++)order[j]=j;
        auto length=[&](int i){
            Request &t=jobs[i];return abs(t.a/w-t.b/w)+abs(t.a%w-t.b%w);
        };
        stable_sort(order.begin(),order.end(),[&](int a,int b){return length(a)<length(b);});
        tuple<int,int,int> best{numeric_limits<int>::max(),0,0};
        int stall=0;
        vector<int> over;
        const bool deep=grid.refine>=5;
        if(deep)rounds*=2;
        for(int epoch=0;epoch<rounds;epoch++){
            if(memo)++memo->epochs;
            stats[0]=epoch+1;
            int penalty=grid.refine>=4?min(340,23+epoch*5):grid.compact?min(380,36+epoch*7):min(780,64+epoch*21);
            if(deep)penalty=min(200,15+epoch*2);
            for(int j:order){
                grid.hint=guides?guides+size_t(j)*4*n:nullptr;
                auto &r=paths[j];
                if(epoch)stats[1]++;
                for(int k:r.use)--grid.busy[k];
                if(epoch&&memo)++memo->routed;
                if(!(memo&&!epoch?changes.initial(grid,jobs[j],r,penalty):grid.route(jobs[j],r,penalty))){
                    if(feedback)feedback->job=j;
                    stats[3]=grid.stuck;return -1;
                }
                for(int k:r.use)++grid.busy[k];
            }
            if(crossings)for(auto& c:*crossings)grid.choose(c,penalty);
            order.clear();
            over.clear();
            for(int j=0;j<count;j++){
                bool bad=false;
                for(int k:paths[j].use)if(grid.busy[k]>1){
                    if(feedback){++feedback->contention[j];++feedback->hits;}
                    over.push_back(k);bad=true;
                }
                if(bad)order.push_back(j);
            }
            // Short crossings and fixed tunnels consume the same layers as
            // negotiated paths, including conflicts with no movable owner.
            if(crossings)for(auto& c:*crossings)grid.resources(c,c.level,[&](int k){
                if(grid.busy[k]>1)over.push_back(k);
            });
            for(int i=0;i<m;++i)if(grid.busy[locks[i]]>1)over.push_back(locks[i]);
            sort(over.begin(),over.end());
            over.erase(unique(over.begin(),over.end()),over.end());
            int excess=0,peak=0;
            for(int k:over){
                int extra=grid.busy[k]-1;
                excess+=extra;peak=max(peak,extra);
                grid.price[k]+=extra*(deep?38:grid.refine>=4?32:22);
            }
            stats[2]+=excess;
            auto load=tuple{excess,peak,int(over.size())};
            if(feedback){
                feedback->overloaded+=int(over.size());
                feedback->worst=max(feedback->worst,peak);
                if(load<best){
                    feedback->excess=excess;feedback->peak=peak;
                    feedback->jobs=order;feedback->resources=over;
                }
            }
            if(!excess){
                // A crossing may return to the surface after its last
                // user leaves. Quotes and final output use identical gaps.
                auto releaseUnused=[&](vector<Crossing>& gaps){
                    vector<const Crossing*> surfaced;
                    for(auto& c:gaps)if(c.level&&!c.fixed){
                        bool used=false;
                        grid.resources(c,0,[&](int r){used|=grid.busy[r]!=0;});
                        if(!used){
                            c.level=0;
                            grid.occupy(c,1);
                            surfaced.push_back(&c);
                        }
                    }
                    // Later crossings see earlier decisions in this quote,
                    // but the next quote starts from the negotiated board.
                    for(auto* c:surfaced)grid.occupy(*c,-1);
                };
                // Recover excess detours left by negotiated congestion. Each accepted
                // reroute must avoid all other tracks, including occupied tunnels.
                if(grid.refine){
                    fill(grid.price.begin(),grid.price.end(),0);
                    for(int j=0;j<m;j++)grid.price[locks[j]]=10000000;
                    grid.disc=grid.refine%3;
                    grid.tariff=grid.refine>=7&&rules.quoted;
                    vector<int> priority(count);
                    auto cost=[&](const Route& r){
                        int v=0,prev=-1;
                        for(auto p:r.tiles){
                            if(grid.tariff){
                                int q=p.kind?rules.mouth[p.level]:rules.belt[p.level];
                                if(!q)return -1;
                                v+=q;continue;
                            }
                            if(prev>=0)v+=abs(p.cell/w-prev/w)+abs(p.cell%w-prev%w);
                            prev=p.cell;
                            v+=p.kind?(grid.refine>=7?grid.refine:4):1;
                        }
                        return v;
                    };
                    vector<int> prices(count);
                    auto polish=[&](){
                        bool modified=false;
                        for(int j=0;j<count;j++){
                            priority[j]=j;
                            prices[j]=cost(paths[j]);
                        }
                        stable_sort(priority.begin(),priority.end(),[&](int a,int b){
                            return prices[a]-length(a)>prices[b]-length(b);});
                        for(int sweep=0;sweep<(grid.refine>=7?3:2);sweep++){
                            bool changed=false;
                            for(int j:priority){
                                auto &r=paths[j];
                                // Minimum work per tile of progress across every
                                // legal layer, including the outlet's next step.
                                int cells=length(j)+1;
                                int stride=max(10,rules.reach+1);
                                int bound=grid.tariff?rules.bound[jobs[j].minLevel]*cells:
                                    length(j)+(8*cells+stride-1)/stride;
                                if(prices[j]>=0&&prices[j]<=bound){if(memo)++memo->skipped;continue;}
                                if(memo)++memo->polished;
                                for(int k:r.use)--grid.busy[k];
                                grid.hint=guides?guides+size_t(j)*4*n:nullptr;
                                Route trial;
                                if(grid.route(jobs[j],trial,10000000)&&cost(trial)>=0&&(prices[j]<0||cost(trial)<prices[j])){
                                    bool legal=true;
                                    for(int k:trial.use)if(grid.busy[k]++)legal=false;
                                    for(int k:trial.use)--grid.busy[k];
                                    if(legal){prices[j]=cost(trial);r=move(trial);changed=true;}
                                }
                                for(int k:r.use)++grid.busy[k];
                            }
                            if(!changed)break;
                            modified=true;
                            reverse(priority.begin(),priority.end());
                        }
                        return modified;
                    };
                    polish();
                    if(exchange&&rules.quoted){
                        auto assess=[&](int leg){
                            auto gaps=crossings?*crossings:vector<Crossing>{};
                            releaseUnused(gaps);
                            return quote(paths,gaps,leg);
                        };
                        // Establish a closed reference on the same floorplan.
                        // Price-guided surface detours must leave room for
                        // its poles and controls, including multi-tile sites.
                        auto current=assess(originalRoute);
                        exchange->before=exchange->after=current.bill;
                        if(!grid.tariff){
                            grid.tariff=true;
                            auto reference=paths;
                            for(int k:current.sites)++grid.busy[k];
                            bool changed=polish();
                            for(int k:current.sites)--grid.busy[k];
                            if(changed){
                                ++exchange->quoted;
                                auto candidate=assess(tariffRoute);
                                if(betterInstallation(candidate,current)){
                                    ++exchange->accepted;
                                    if(current.bill<0)++exchange->rescued;
                                    else exchange->saving+=current.bill-candidate.bill;
                                    exchange->after=candidate.bill;
                                    current=move(candidate);
                                }else{
                                    if(candidate.bill<0)++exchange->blocked;
                                    for(int j=0;j<count;++j){
                                        for(int k:paths[j].use)--grid.busy[k];
                                        for(int k:reference[j].use)++grid.busy[k];
                                        prices[j]=cost(reference[j]);
                                    }
                                    paths=move(reference);
                                }
                            }
                        }
                        exchangeRoutes(grid,jobs,paths,prices,guides,cost,assess,move(current),*exchange,access);
                    }
                }
                if(crossings)releaseUnused(*crossings);
                int i=0;
                for(int j=0;j<count;j++){
                    for(auto &s:paths[j].tiles){
                        if(i>=capacity)return -3;
                        steps[i++]=s;
                    }
                    ends[j]=i;
                }
                return i;
            }
            if(load<best){stall=0;best=load;stats[3]=over.front()%n;}
            else if(++stall>=(deep?66:grid.refine>=4?30:grid.compact?18:10))break;
            if(epoch%4==3){
                for(int j=0;j<count;j++){
                    bool near=false;
                    for(int k:paths[j].use)if(k<n && (grid.busy[k+1]>1||grid.busy[k-1]>1||
                        grid.busy[k+w]>1||grid.busy[k-w]>1)){near=true;break;}
                    if(near && find(order.begin(),order.end(),j)==order.end())order.push_back(j);
                }
            }
            if(deep && epoch%12==11){
                // Free the blockades as well as contested routes, retaining prices on scarce tiles.
                for(size_t k=0;k<grid.price.size();k++)if(grid.price[k]<10000000)grid.price[k]=grid.price[k]*4/5;
                order.clear();
                for(int j=0;j<count;j++)order.push_back(j);
                stable_sort(order.begin(),order.end(),[&](int a,int b){
                    return ((epoch/12)%2!=0)?length(a)>length(b):length(a)<length(b);});
            }
            if(epoch%2==0)reverse(order.begin(),order.end());
        }
        return -2;
    }catch(...){return -3;}
}

extern "C" __declspec(dllexport) int solve(int w,int n,const unsigned char *wall,int *locks,int m,
        Request *jobs,int count,int rounds,int discount,Step *steps,int capacity,int *ends,int *stats){
    return routeChannels(w,n,wall,locks,m,jobs,count,rounds,discount,steps,capacity,ends,stats,nullptr);
}
