// FactoryCC negotiated multi-layer belt router. Padding covers the longest permitted jump.
// A state is the next surface tile and the heading of the material entering it.
#include <algorithm>
#include <atomic>
#include <bit>
#include <array>
#include <queue>
#include <tuple>
#include <limits>
#include <memory>
#include <new>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>
#include <cstdint>
#include <cmath>
#include <fcc/cancellation.hpp>
using namespace std;

#include "routing/channel.hpp"
#include "routing/channel_assignment.hpp"
#include "routing/conflicts.hpp"
#include "cuda/guide.hpp"
#include "compute/device.hpp"
#include "search/parallel.hpp"
using Route=ChannelPath;
// Reuse the indexing array, materialising only words read by this search.
// All refinement rounds, including unsuccessful ones, share the same log.
struct PolishReads {
    struct Word {int index;uint64_t bits;};
    function<bool()> refresh;
    vector<uint64_t> bits;
    vector<int> touched;
    void mark(int k){
        auto& mask=bits[k/64];
        if(!mask)touched.push_back(k/64);
        mask|=uint64_t{1}<<(k%64);
    }
    void finish(vector<Word>& out){
        out.clear();out.reserve(touched.size());
        for(int w:touched)out.push_back({w,exchange(bits[w],0)});
        touched.clear();
    }
};
struct Entry {
    int cost,actual,state;
    bool deferred=false;
    bool operator<(const Entry &e)const {
        if(deferred!=e.deferred)return deferred;
        if(cost!=e.cost)return cost>e.cost;
        if(actual!=e.actual)return actual<e.actual;
        return state>e.state;
    }
};
struct Maze {
    const ChannelRules& rules;
    ChannelWork& work;
    int w,n,disc,offset[4],endpoints;
    const unsigned char *wall;
    const unsigned char *fixedWall=nullptr;
    const uint32_t *outlets=nullptr;
    vector<int> busy,price,parent,span,level;
    vector<int> charged,prefix;
    // Higher words decrease for successive requests. A score from a prior
    // request is always larger than any cost in the current one.
    vector<uint64_t> dist;
    uint64_t serial=0;
    vector<Entry> heap;
    // Only resources that have actually caused a self-intersection enter
    // the state. An empty history uses the original four labels per tile.
    // Sparse extra labels avoid allocating a board for every subset.
    struct Refinement {
        int first;
        struct Extra {int state,mask,previous;};
        vector<Extra> labels;
        vector<int> head;
        explicit Refinement(int count):first(count),head(count,-1){}
        map<vector<int>,int> masks;
        vector<vector<int>> used{{}};
        int include(int mask,int resource){
            auto list=used[mask];
            auto it=lower_bound(list.begin(),list.end(),resource);
            if(it!=list.end()&&*it==resource)return -1;
            list.insert(it,resource);
            auto [found,newMask]=masks.try_emplace(list,int(used.size()));
            if(newMask)used.push_back(move(list));
            return found->second;
        }
        // A cheaper prefix at the same heading dominates only when its
        // tracked resources are a subset. Untracked collisions are checked
        // on the witness and refine the next relaxation.
        int label(int state,int mask,uint64_t cost,const vector<uint64_t>& dist){
            if(!mask)return state;
            int same=-1;
            for(int i=head[state];i>=0;i=labels[i].previous){
                auto& v=labels[i];
                if(v.mask==mask)same=first+i;
                if(dist[first+i]<=cost&&ranges::includes(used[mask],used[v.mask]))return -1;
            }
            if(same>=0)return same;
            labels.push_back({state,mask,head[state]});
            head[state]=int(labels.size())-1;
            return first+head[state];
        }
        int physical(int id)const{return id<first?id:labels[id-first].state;}
        int history(int id)const{return id<first?0:labels[id-first].mask;}
    };
    vector<unsigned char> claimed;
    vector<uint32_t> recent;
    uint32_t epoch=0;
    // Physical work is measured separately. Charge first-sweep cache
    // hits at their cold cost for the decision to stop so that a replay
    // without the cache has the identical budget.
    long long initialWork=0,allowance=0;
    bool opening=true;
    long long spent()const{return work.logical()-initialWork;}
    bool limited=false;
    const int* hint=nullptr;
    PolishReads* footprint=nullptr;
    int stuck=0;
    bool compact,tariff=false;
    int refine;
    Maze(int stride,int size,int depth,const unsigned char *blocked,const ChannelRules& profile,ChannelWork& counter):
        rules(profile),work(counter),w(stride),n(size),disc(depth),endpoints((1+rules.layers*2)*n),
        wall(blocked),busy(endpoints+n),price(busy.size()),
        parent(4*n),span(4*n),level(4*n),charged(rules.layers+1),prefix(rules.layers+1),
        dist(4*n,UINT64_MAX),claimed(endpoints),recent(n){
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
    // Each refinement strengthens the relaxation by one necessary
    // constraint. An elementary path is present in every relaxation. Only
    // a path with no duplicate resource can be installed.
    int overlap(const Route& r){
        int conflict=-1;
        for(int k:r.use){
            if(claimed[k]&1){conflict=k;break;}
            claimed[k]|=1;
        }
        for(int k:r.use)claimed[k]&=2;
        return conflict;
    }
    // A board and its potential are immutable during negotiation. The only
    // varying inputs read by search are fee(k), including zero-price reads
    // on alternatives that lost. Keep at most one certificate per live leg.
    struct Prices {
        long long cost=-1;
        vector<pair<int,int>> reads;
    };
    vector<Prices> history;
    vector<unsigned char> seen;
    size_t retained=0;
    template<class Solve>
    bool negotiate(int j,int count,const Request& t,Route& r,int penalty,bool reopened,Solve solve){
        // A directly conflicted path has just had a surcharge applied.
        // Record only neighbours reopened by the hot zone or full sweep.
        // Every uncached reroute invalidates the old path certificate.
        if(!reopened){
            if(!history.empty())history[j].cost=-1;
            return solve(nullptr);
        }
        if(history.empty()){
            history.resize(count);
            seen.resize(busy.size());
        }
        auto& prior=history[j];
        auto* metrics=physical::ParallelWork::current;
        if(metrics&&prior.cost<0)++metrics->negCold;
        if(prior.cost>=0&&spent()+prior.cost<=allowance&&
           ranges::all_of(prior.reads,[&](auto q){return price[q.first]+penalty*busy[q.first]==q.second;})){
            work.replayed+=prior.cost;
            work.epochReplayed+=prior.cost;
            ++work.epochHits;
            return true; // r still holds this leg's last successful path
        }
        if(metrics&&prior.cost>=0&&spent()+prior.cost<=allowance)++metrics->negRepriced;
        retained-=prior.reads.capacity();
        prior.reads.clear();
        auto before=spent();
        bool ok=route<true>(t,r,penalty,nullptr,&prior);
        for(auto [k,_]:prior.reads)seen[k]=0;
        if(retained+prior.reads.capacity()>busy.size())prior=Prices{};
        else{
            retained+=prior.reads.capacity();
            prior.cost=ok?spent()-before:-1;
        }
        return ok;
    }
    template<bool record=false>
    bool route(const Request& t,Route& r,int penalty,vector<int>* expanded=nullptr,Prices* log=nullptr){
        limited=false;
        if(!search<false,record>(t,r,penalty,expanded,nullptr,log))return false;
        int k=overlap(r);
        if(k<0)return true;
        vector<int> tracked;
        bool found=false;
        do{
            if(claimed[k])throw logic_error("reused a tracked channel resource");
            claimed[k]=2;
            tracked.push_back(k);
            ++work.splits;
            Refinement labels{4*n};
            if(!search<true,record>(t,r,penalty,expanded,&labels,log))break;
            k=overlap(r);
            found=k<0;
        }while(!found);
        for(int id:tracked)claimed[id]=0;
        return found;
    }
    template<bool refined,bool record>
    bool search(const Request& t,Route& r,int penalty,vector<int>* expanded,Refinement* labels,Prices* log){
        ++work.searches;
        auto physical=[&](int id){return refined?labels->physical(id):id;};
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
        // Keep the same directional search on long connections as in
        // compact mode. Inside one tunnel span, let the negotiated prices
        // decide where a deep search should turn or surface.
        auto estimate=[&](int q,int heading){
            if(hint&&!tariff)return hint[q*4+heading];
            int distance=man(q);
            if(tariff)return distance*rules.bound[t.minLevel];
            if(refine<5)return distance*12;
            return 12*distance-3*min(distance,rules.reach);
        };
        auto fee=[&](int p){
            if constexpr(record)if(footprint){
                footprint->mark(p);
                return price[p]+penalty*busy[p];
            }
            int value=price[p]+penalty*busy[p];
            if constexpr(record)if(!seen[p]){
                log->reads.emplace_back(p,value);
                seen[p]=1;
            }
            return value;
        };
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
        // Local overlap affects priority only. A deferred prefix remains
        // reachable, so its witness can still reveal a missing resource.
        constexpr uint64_t delayed=uint64_t{1}<<31;
        bool landingDeferred=false;
        while(!heap.empty()){
            // Same total order (including state and deferred prefixes).
            // Sift the tail once, stopping as soon as it dominates both
            // children, instead of sinking a hole and pushing back up.
            Entry e=heap.front(),tail=heap.back();
            heap.pop_back();
            if(!heap.empty()){
                size_t at=0;
                for(size_t child=1;child<heap.size();child=2*at+1){
                    if(child+1<heap.size()&&heap[child]<heap[child+1])++child;
                    if(!(tail<heap[child]))break;
                    heap[at]=heap[child];at=child;
                }
                heap[at]=tail;
            }
            int s=e.state,raw=physical(s),p=raw/4,h=raw%4;
            auto rank=serial+(e.deferred?delayed:0);
            if(dist[s]!=rank+e.actual)continue;
            if(landing>=0&&pair{e.deferred,e.cost}>=pair{landingDeferred,bestCost})break;
            if(p==t.b){if((h+2)%4!=t.end){dest=s;landing=-1;break;}continue;}
            // Complete the first ordinary sweep for a comparable conflict
            // census. Every refinement, subsequent sweep and optional
            // reroute draws from the same remaining expansion budget.
            if((refined||!opening)&&spent()>=allowance){limited=true;return false;}
            ++work.expanded;
            // Only speculative tasks have a refresh callback. An invalid
            // prefix returns an incomplete trial, never a failed route.
            if constexpr(record)if(footprint&&!(work.expanded&255)&&
               footprint->refresh&&!footprint->refresh()){
                limited=true;return false;
            }
            if((work.expanded&4095)==0)fcc::checkStop(work.stop);
            if(expanded)expanded->push_back(raw);
            if(man(p)<nearest){nearest=man(p);stuck=p;}
            bool marked=false;
            // A transition adds its landing cell, outlet and the exact
            // underground interval. The source surface was consumed on
            // arrival. Different grades can now lead to different states.
            auto extend=[&](int q,int a,int jump,int tier,bool sink){
                int mask=labels->history(s);
                auto add=[&](int k){
                    if(mask>=0&&claimed[k])mask=labels->include(mask,k);
                };
                if(!sink)add(q);
                if(jump>1){
                    add(q-offset[a]);
                    int origin=n*(1+a%2+2*(tier-1))+p;
                    for(int i=0;i<jump;++i)add(origin+i*offset[a]);
                }
                return mask;
            };
            auto relax=[&](int q,int a,int jump,int tier,int v){
                int target=q*4+a;
                if(v>=100000000||rank+v>=dist[target])return;
                if(hint&&hint[target]>=100000000)return;
                int z=target;
                if constexpr(refined){
                    int mask=extend(q,a,jump,tier,false);
                    if(mask<0)return;
                    z=labels->label(target,mask,rank+v,dist);
                    if(z<0)return;
                    if(size_t(z)==dist.size()){
                        dist.push_back(UINT64_MAX);parent.push_back(-1);
                        span.push_back(0);level.push_back(0);
                    }
                    if(rank+v>=dist[z])return;
                }
                if(!e.deferred&&!marked){
                    marked=true;
                    if(++epoch==0){fill(recent.begin(),recent.end(),0);++epoch;}
                    for(int u=s,k=0;u!=-1&&k<rules.reach+2;u=parent[u],++k){
                        int node=physical(u);
                        recent[node/4]=epoch;
                        if(u!=src&&span[u]>1)recent[node/4-offset[node%4]]=epoch;
                    }
                }
                bool defer=e.deferred||recent[q]==epoch||(jump>1&&recent[q-offset[a]]==epoch);
                auto next=serial+(defer?delayed:0)+v;
                if(next>=dist[z])return;
                parent[z]=s;span[z]=jump;level[z]=tier;dist[z]=next;
                heap.push_back({v+estimate(q,a),v,z,defer});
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
            for(int layer=t.minLevel;layer<=t.maxLevel;++layer){charged[layer]=0;prefix[layer]=0;}
            // Enumerate in the original distance order. Keep the two stop
            // events, the special sink and the step immediately before it
            // even when those cells are walled. Off-axis projections can
            // add harmless probes, never remove a legal transition.
            bool cached=outlets&&wall==fixedWall;
            int aStep=cached?(t.a-p)/inc:0,bStep=cached?(t.b-p)/inc:0;
            if(p+inc==t.a||(!compact&&p+inc==t.b))continue;
            for(int begin=2;begin<=rules.reach;begin+=32){
              uint32_t bits=UINT32_MAX>>max(0,begin+31-rules.reach);
              if(cached){
                uint32_t allow=outlets[((begin-2)/32*4+h)*n+p];
                auto include=[&](int d){
                    if(unsigned(d-begin)<32)allow|=1u<<(d-begin);
                };
                include(aStep);include(bStep);include(bStep-1);
                bits&=allow;
              }
              while(bits){
                int len=begin+countr_zero(bits);
                bits&=bits-1;
                int u=p+inc*len,q=u+inc;
                if(u==t.a||(u==t.b&&!compact)){begin=rules.reach;break;}
                bool sink=u==t.b;
                if(sink?h!=t.end:(wall[u]||(q!=t.b&&wall[q])||q==t.a))continue;
                int mouth=fee(u),after=sink?0:fee(q);
                if(refine&&(mouth>=10000000||after>=10000000))continue;
                // Every buried surcharge is nonnegative. If the two surface
                // cells alone cannot improve this heading, leave every layer's
                // lazy prefix untouched until the next competitive outlet.
                int base=e.actual+mouth+after+(tariff?(sink?0:arrival(q)):10*(len+!sink)+portals-disc*len);
                if(sink?pair{e.deferred,base}>=pair{landingDeferred,bestCost}&&landing>=0:rank+base>=dist[q*4+h])continue;
                int best=100000000,choice=0;
                for(int layer=t.minLevel;layer<=t.maxLevel;++layer){
                    if((p==t.a&&layer<t.firstLevel)||(sink&&layer<t.lastLevel))continue;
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
                    if(extra>=10000000||extra+premium>=best)continue;
                    if constexpr(refined){
                        if(!sink){
                            if(extra+premium<10000000)relax(q,h,len+1,layer,base+extra+premium);
                            continue;
                        }
                        if(extend(q,h,len+1,layer,true)<0)continue;
                    }
                    best=extra+premium;choice=layer;
                }
                if(!choice)continue;
                if(sink){
                    // A correctly oriented final outlet is itself the socket.
                    int v=base+best;
                    if(v<100000000&&(landing<0||pair{e.deferred,v}<pair{landingDeferred,bestCost})){
                        bestCost=v;landing=s;landingLength=len;landingGrade=choice;landingDeferred=e.deferred;
                    }
                }else if(best<10000000)relax(q,h,len+1,choice,base+best);
              }
            }
        }
        if(dest==-1 && landing==-1)return false;
        r.tiles.clear();r.use.clear();
        if(landing!=-1){
            dest=landing;
            int p=physical(dest)/4,a=t.end;
            r.tiles.push_back({t.b,a,2,landingGrade});r.use.push_back(t.b);
            r.tiles.push_back({p,a,1,landingGrade});r.use.push_back(p);
            int base=n*(1+(a%2)+2*(landingGrade-1));
            for(int k=0;k<=landingLength;k++)r.use.push_back(base+p+k*offset[a]);
        }else{r.tiles.push_back({t.b,t.end,0,t.minLevel});r.use.push_back(t.b);}
        for(int z=dest;z!=src;z=parent[z]){
            int p=physical(parent[z])/4,a=physical(z)%4,len=span[z],grade=level[z];
            if(len>1){
                int exit=physical(z)/4-offset[a];
                r.tiles.push_back({exit,a,2,grade});r.use.push_back(exit);
                int base=n*(1+(a%2)+2*(grade-1));
                for(int k=0;k<len;k++)r.use.push_back(base+p+k*offset[a]);
            }
            r.tiles.push_back({p,a,len>1?1:0,grade});r.use.push_back(p);
        }
        reverse(r.tiles.begin(),r.tiles.end());
        if(t.firstLevel)r.tiles.front().level=max(r.tiles.front().level,t.firstLevel);
        if(t.lastLevel)r.tiles.back().level=max(r.tiles.back().level,t.lastLevel);
        return true;
    }
};

// Price, guide, tariff, walls and requests are invariant within one pass.
// Only publish the net edits of accepted routes. Each worker replays these
// edits into its own board before starting a job. The owner alone commits.
struct PolishHistory {
    struct Edit {int key;size_t previous;}; // +/- (resource + 1)
    vector<Edit> edits;
    vector<size_t> head;
    vector<signed char> delta;
    explicit PolishHistory(size_t cells):head((cells+63)/64),delta(cells){}
    void publish(const Route& old,const Route& next){
        // Both paths have unique uses (the ordinary legality check ran).
        for(int k:old.use)--delta[k];
        for(int k:next.use)++delta[k];
        auto write=[&](int k){
            if(int change=exchange(delta[k],0)){
                edits.push_back({change*(k+1),head[k/64]});
                head[k/64]=edits.size();
            }
        };
        for(int k:old.use)write(k);
        for(int k:next.use)write(k);
    }
    bool clean(const vector<PolishReads::Word>& reads,size_t since)const{
        for(auto word:reads)
            for(size_t i=head[word.index];i>since;i=edits[i-1].previous){
                int k=abs(edits[i-1].key)-1;
                if(word.bits&(uint64_t{1}<<(k%64)))return false;
            }
        return true;
    }
};
struct PolishTrial {
    Route route;
    vector<int> trace;
    bool used=false;
    vector<PolishReads::Word> reads;
    size_t since=0;
    long long expanded=0,searches=0,splits=0;
    bool found=false,complete=false;
    int stuck=0;
    physical::Duration elapsed{};
    void compute(Maze& board,PolishReads& log,const Request& job,const int* guide,bool record,int penalty=10000000){
        auto start=physical::Clock::now();
        auto before=board.work.expanded;
        auto calls=board.work.searches,refinements=board.work.splits;
        board.hint=guide;
        board.footprint=record?&log:nullptr;
        found=record?board.route<true>(job,route,penalty,board.opening?&trace:nullptr)
                    :board.route(job,route,penalty);
        board.footprint=nullptr;
        complete=record&&!board.limited;
        expanded=board.work.expanded-before;
        searches=board.work.searches-calls;splits=board.work.splits-refinements;
        stuck=board.stuck;
        log.finish(reads);
        elapsed=physical::Clock::now()-start;
    }
    bool valid(const PolishHistory& history,long long remaining)const{
        return complete&&expanded<=remaining&&history.clean(reads,since);
    }
};
struct PolishScratch {
    ChannelWork work;
    Maze local;
    PolishReads log;
    size_t cursor=0;
    explicit PolishScratch(const Maze& grid):
        local(grid.w,grid.n,1,grid.wall,grid.rules,work){
        log.bits.resize((local.busy.size()+63)/64);
    }
    void prepare(const Maze& grid,const vector<int>& occupancy,size_t start){
        cursor=start;local.busy=occupancy;
        local.opening=grid.opening;local.compact=grid.compact;local.tariff=grid.tariff;
        local.fixedWall=grid.fixedWall;local.outlets=grid.outlets;
        local.refine=grid.refine;local.disc=grid.disc;
        local.price=grid.price;
    }
    void sync(const PolishHistory& history){
        while(cursor<history.edits.size()){
            int key=history.edits[cursor++].key;
            local.busy[abs(key)-1]+=key>0?1:-1;
        }
    }
};

// One ordered writer, a bounded number of speculative readers. Scheduling
// hints never decide eligibility, acceptance, or logical work.
template<bool negotiation=false>
class OrderedPass {
    const int penalty;
    using Clock=physical::Clock;
    enum State { pending, running, ready, serial };
    struct Task {
        State state=pending;
        bool retain=false;
        int left=0,right=0,top=0,bottom=0;
        long long estimate=0;
        bool overlaps(const Task& b)const{
            return left<=b.right&&b.left<=right&&top<=b.bottom&&b.top<=bottom;
        }
    };
    Maze& grid;
    vector<Route>& paths;
    const Request* jobs;
    const int* guides;
    physical::ParallelWork* stats;
    PolishHistory history;
    PolishReads log;
    vector<PolishTrial> trials;
    vector<Task> tasks;
    vector<unique_ptr<PolishScratch>>& scratch;
    vector<unsigned char> prepared;
    vector<int> initial;
    size_t base=0;
    atomic_size_t published{0};
    const bool reuse=fcc::reuseEnabled();
    size_t retained=0;
    const int* hint(int j)const{return guides?guides+size_t(j)*4*grid.n:nullptr;}

    // All shared queue state and publication of edits are under this lock.
    // No lock is held during a search or cost/legality check.
    mutex guard;
    condition_variable available,finished;
    int front=0,span=0,maximum=0;
    bool aborted=false;
    long long remaining=0,good=0,bad=0;
    int samples=0;
    void adapt(long long expansions,bool valid){
        (valid?good:bad)+=expansions;
        if(++samples<maximum)return;
        int previous=span;
        if(bad>good/4)span=max(2,span/2);
        else if(bad<=good/16)span=min(maximum,span+1);
        if(stats&&!negotiation){
            stats->retreats+=span<previous;
            stats->advances+=span>previous;
        }
        samples=0;good=bad=0;
    }
    int select(const vector<int>& order){
        if(remaining<=0)return -1;
        int best=-1;
        long long value=-1;
        for(int i=front+1;i<min(int(order.size()),front+span);++i){
            const auto& t=tasks[order[i]];
            if(t.state!=pending)continue;
            // A nearby predecessor may change this route's prices. Prefer
            // expensive independent work and defer overlapping jobs until
            // their predecessors commit.
            bool conflict=false;
            for(int k=front;k<i&&!conflict;++k)conflict=t.overlaps(tasks[order[k]]);
            if(conflict)continue;
            long long score=t.estimate;
            if(score>value){best=order[i];value=score;}
        }
        return best;
    }
    void help(int lane,const vector<int>& order,int reserved){
        auto& ptr=scratch[lane];
        if(!ptr)ptr=make_unique<PolishScratch>(grid);
        if(!prepared[lane]){
            ptr->prepare(grid,initial,base);
            prepared[lane]=1;
        }
        auto& s=*ptr;
        s.log.refresh=[this,&s]{
            // A stale atomic hint only delays checking. The owner still
            // validates the complete certificate before every commit.
            if(published.load(memory_order_relaxed)==s.cursor)return true;
            lock_guard lock(guard);
            for(size_t i=s.cursor;i<history.edits.size();++i){
                int k=abs(history.edits[i].key)-1;
                if(s.log.bits[k/64]&(uint64_t{1}<<(k%64)))return false;
            }
            // No observed fee changed. The prefix is also exactly the
            // serial prefix on this newer board, so advance the snapshot.
            s.sync(history);
            return true;
        };
        unique_lock lock(guard);
        for(;;){
            int j=exchange(reserved,-1);
            auto start=Clock::now();
            available.wait(lock,[&]{
                return aborted||front==int(order.size())||j>=0||(j=select(order))>=0;
            });
            if(stats&&!negotiation)stats->idle+=Clock::now()-start;
            if(aborted||front==int(order.size()))return;
            tasks[j].state=running;
            s.sync(history);
            s.local.allowance=remaining;
            auto& trial=trials[j];
            lock.unlock();
            s.work=ChannelWork{};s.work.stop=grid.work.stop;
            for(int k:paths[j].use)--s.local.busy[k];
            trial.compute(s.local,s.log,jobs[j],hint(j),true,penalty);
            trial.since=s.cursor;
            for(int k:paths[j].use)++s.local.busy[k];
            lock.lock();
            tasks[j].state=ready;
            finished.notify_one();
        }
    }
    template<class Accept>
    void consume(const vector<int>& order,bool parallel,Accept& accept){
        for(int i=0;i<int(order.size());++i){
            int j=order[i];
            auto& t=tasks[j];
            auto& trial=trials[j];
            if(parallel){
                unique_lock lock(guard);
                if(t.state==running){
                    physical::Timer timer(stats?(negotiation?&stats->negWait:&stats->wait):nullptr);
                    finished.wait(lock,[&]{return aborted||t.state==ready;});
                }
                if(aborted)return;
            }
            // Once front reaches i, no helper can claim i. Only the owner
            // mutates history, and it publishes after checking this trial.
            bool guess=t.state==ready;
            bool valid=trial.valid(history,remaining);
            if constexpr(negotiation){
                Route before;
                if(parallel)before.use=paths[j].use;
                // Only the owner decides prefix/epoch hits, failure,
                // budget and the exact request that owns a diagnostic.
                bool ok=accept(j,guess&&valid&&trial.found?&trial:nullptr);
                unique_lock lock(guard,defer_lock);
                if(parallel)lock.lock();
                if(guess){
                    adapt(trial.expanded,trial.used);
                    if(stats){
                        ++stats->negTried;stats->negUsed+=trial.used;
                        stats->negInvalid+=!valid;
                        if(!trial.used)stats->negWaste+=trial.expanded;
                    }
                }
                if(!ok){
                    aborted=true;
                    available.notify_all();return;
                }
                if(parallel){
                    history.publish(before,paths[j]);
                    published.store(history.edits.size(),memory_order_relaxed);
                    remaining=grid.allowance-grid.spent();
                    ++front;lock.unlock();available.notify_all();
                }
                trial=PolishTrial{};
            }else{
                if(guess){
                    {lock_guard lock(guard);adapt(trial.expanded,valid);}
                    if(stats){
                        ++stats->proposed;
                        stats->readWords+=trial.reads.size();
                        if(valid){++stats->committed;stats->useful+=trial.elapsed;}
                        else{
                            stats->discardedExpansions+=trial.expanded;
                            stats->wasted+=trial.elapsed;
                        }
                    }
                }
                auto& old=paths[j];
                for(int k:old.use)--grid.busy[k];
                if(valid){
                    grid.limited=false;
                    grid.hint=hint(j);
                    if(trial.expanded)grid.stuck=trial.stuck;
                    if(guess){
                        grid.work.searches+=trial.searches;
                        grid.work.splits+=trial.splits;
                        grid.work.expanded+=trial.expanded;
                    }else{
                        grid.work.replayed+=trial.expanded;
                        if(stats){++stats->reused;stats->reusedExpansions+=trial.expanded;}
                    }
                }else{
                    if(stats&&trial.complete&&!guess)++stats->invalidated;
                    if(stats&&parallel&&t.state==pending)++stats->delayed;
                    trial.compute(grid,log,jobs[j],hint(j),t.retain&&remaining>0);
                    if(stats){
                        stats->readWords+=trial.reads.size();
                        stats->useful+=trial.elapsed;
                        if(guess)stats->retry+=trial.elapsed;
                    }
                }
                bool install=accept(j,trial);
                auto& chosen=install?trial.route:old;
                for(int k:chosen.use)++grid.busy[k];
                unique_lock lock(guard,defer_lock);
                if(parallel)lock.lock();
                if(install){
                    history.publish(old,chosen);
                    published.store(history.edits.size(),memory_order_relaxed);
                    old=chosen;
                }
                // (board - old) == (published board - chosen). If the search
                // was accepted, a later replay simply compares chosen to itself.
                trial.since=history.edits.size();
                t.estimate=trial.expanded;
                if(!t.retain||!trial.complete||retained+trial.reads.size()>grid.busy.size()){
                    trial.complete=false;
                    vector<PolishReads::Word>().swap(trial.reads);
                }else retained+=trial.reads.size();
                remaining=grid.allowance-grid.spent();
                ++front;
                if(parallel){lock.unlock();available.notify_all();}
            }
        }
    }
public:
    OrderedPass(Maze& board,vector<Route>& routes,const Request* requests,const int* guide,
               const vector<long long>& estimates,vector<unique_ptr<PolishScratch>>& workspace,int price=10000000):
        penalty(price),grid(board),paths(routes),jobs(requests),guides(guide),stats(physical::ParallelWork::current),
        history(grid.busy.size()),trials(paths.size()),tasks(paths.size()),scratch(workspace){
        log.bits.resize(history.head.size());
        for(size_t j=0;j<paths.size();++j)tasks[j].estimate=estimates[j];
    }
    template<class Accept>
    void run(const vector<int>& order,bool last,Accept accept){
        front=0;remaining=grid.allowance-grid.spent();retained=0;
        auto* pool=physical::ParallelWork::team;
        size_t bytes=84ULL*grid.n+10ULL*grid.busy.size();
        int lanes=pool?min({pool->limit,int(order.size()/8),grid.n/4096,int((128ULL<<20)/bytes)}):0;
        int pendingCount=0;
        for(int j:order){
            auto& t=tasks[j];
            auto& trial=trials[j];
            // Keep the predicted work of building reverse-sweep records
            // within one four-heading board, shared equally among active
            // legs. A speculative job always records its reads regardless.
            t.retain=reuse&&!last&&t.estimate<=4LL*grid.n/static_cast<long long>(order.size());
            t.state=trial.valid(history,remaining)?serial:pending;
            pendingCount+=t.state==pending;
            if(lanes<2)continue;
            t.left=t.right=jobs[j].a%grid.w;t.top=t.bottom=jobs[j].a/grid.w;
            if(paths[j].tiles.empty()){
                int x=jobs[j].b%grid.w,y=jobs[j].b/grid.w;
                t.left=min(t.left,x);t.right=max(t.right,x);
                t.top=min(t.top,y);t.bottom=max(t.bottom,y);
                t.estimate=t.right-t.left+t.bottom-t.top;
            }
            for(auto p:paths[j].tiles){
                int x=p.cell%grid.w,y=p.cell/grid.w;
                t.left=min(t.left,x);t.right=max(t.right,x);
                t.top=min(t.top,y);t.bottom=max(t.bottom,y);
            }
        }
        if(lanes<2||pendingCount<2||remaining<=0){
            consume(order,false,accept);return;
        }
        fcc::checkStop(grid.work.stop);
        if(initial.empty()){
            initial=grid.busy;
            // A prior serial sweep can precede the first parallel sweep.
            base=history.edits.size();
        }
        if(int(scratch.size())<lanes)scratch.resize(lanes);
        if(int(prepared.size())<lanes)prepared.resize(lanes);
        maximum=2*lanes;
        span=span?min(span,maximum):maximum;
        // Claim initial independent work before the owner can pass it.
        int first=select(order);
        if(first>=0)tasks[first].state=running;
        pool->lanes(lanes,[&](int lane,int width){
            try{
                if(lane)help(lane,order,lane==1?first:-1);
                else consume(order,width>1,accept);
            }catch(...){
                {lock_guard lock(guard);aborted=true;}
                available.notify_all();finished.notify_all();
                throw;
            }
        });
    }
};

// Necessary capacity on a fixed routing board. These are physical legs,
// after any shared trunks, side loading, handoffs and takeoffs were bound.
// Opposite directions also contend for the same slots. Count one crossing
// per separated request, even if the actual path has to cross repeatedly.
ChannelCut physical::channelCut(const ChannelRules& rules,const RouteFacts& facts,const RouteAccess* access){
    ChannelCut best;
    int w=facts.width,n=int(facts.wall.size());
    if(facts.jobs.size()<2||w<=0||!n||n%w)return best;
    auto wall=facts.fixed();
    // Any terminal may be an outlet even on a blocked cell. Give every
    // request every optional opening and every grade allowed by any job.
    if(access)for(int p:access->passages)wall[p]=0;
    vector<int> eligible(rules.layers+2),spans;
    bool mixed=false;
    for(auto& t:facts.jobs){
        mixed|=t.minLevel!=facts.jobs.front().minLevel||t.maxLevel!=facts.jobs.front().maxLevel;
        wall[t.a]=wall[t.b]=0;
        int first=max(1,t.minLevel),last=min(t.maxLevel,rules.layers);
        if(first<=last){++eligible[first];--eligible[last+1];}
    }
    for(int level=1,users=0;level<=rules.layers;++level){
        users+=eligible[level];
        int reach=min(rules.span[level],rules.reach);
        if(users&&reach>=2)spans.push_back(reach);
    }
    ranges::sort(spans);
    int reach=spans.empty()?1:spans.back();
    auto at=[&](int axis,int cell){return axis?cell/w:cell%w;};
    for(int axis:{0,1}){
        int length=axis?n/w:w,lines=n/length;
        vector<int> demand(length),capacity(length),open,surface(length);
        for(auto& job:facts.jobs){
            int a=at(axis,job.a),b=at(axis,job.b);
            ++demand[min(a,b)];--demand[max(a,b)];
        }
        int peak=0;
        for(int k=0,load=0;k<length;++k){
            load+=demand[k];demand[k]=load;peak=max(peak,load);
        }
        // Single-leg reachability already has its own certificate.
        if(peak<2)continue;
        for(int line=0;line<lines;++line){
            open.clear();
            for(int k=0;k<length;++k)if(!wall[axis?k*w+line:line*w+k])open.push_back(k);
            // In a gap [a,b), the nearest possible mouths are a and b.
            // A surface crossing needs adjacent cells. Each buried grade
            // uses a distinct axis layer over the entire interval. Ignore
            // its other locks, heading and cost: this is an upper bound.
            for(int i=1,first=0,end=0;i<int(open.size());++i){
                int a=open[i-1],b=open[i],gap=b-a;
                if(gap>reach)continue;
                if(gap==1)++surface[a];
                int slots=(gap==1)+int(spans.end()-lower_bound(spans.begin(),spans.end(),gap));
                // One distinct surface tile on EACH side is needed even
                // for a tunnel. Allow every possible mouth in reach.
                while(open[first]<b-reach)++first;
                while(end<int(open.size())&&open[end]-a<=reach)++end;
                slots=min({slots,i-first,end-i});
                capacity[a]+=slots;capacity[b]-=slots;
            }
        }
        for(int k=0,supply=0;k<length-1;++k){
            supply+=capacity[k];
            if(demand[k]-supply>best.required-best.available)best={axis,k,demand[k],supply,{}};
            if(!mixed||best.violated()||demand[k]<2||demand[k]<=surface[k])continue;
            // Even allowing every possible mouth, a subset of the jobs
            // can run out of *its* grades before the aggregate cut fills.
            // One surface slot per open line, at most one tunnel per grade
            // per line. Ignore conflicts between these optimistic slots.
            ChannelAssignment assignment;
            assignment.capacity.resize(rules.layers+1);
            assignment.capacity[0]=surface[k];
            for(int line=0;line<lines;++line){
                auto blocked=[&](int x){return wall[axis?x*w+line:line*w+x];};
                int a=k,b=k+1;
                while(a>=0&&k+1-a<=reach&&blocked(a))--a;
                while(b<length&&b-a<=reach&&blocked(b))++b;
                if(a<0||b>=length||b-a>reach)continue;
                for(int l=1;l<=rules.layers;++l)if(rules.span[l]>=max(2,b-a))++assignment.capacity[l];
            }
            map<pair<int,int>,vector<int>> classes;
            for(int j=0;j<int(facts.jobs.size());++j){
                auto& t=facts.jobs[j];
                if((at(axis,t.a)<=k)!=(at(axis,t.b)<=k))classes[{t.minLevel,t.maxLevel}].push_back(j);
            }
            vector<const vector<int>*> members;
            for(auto& [range,jobs]:classes){
                members.push_back(&jobs);
                auto& row=assignment.rows.emplace_back(double(jobs.size()),vector<int>{0});
                for(int l=max(1,range.first);l<=min(rules.layers,range.second);++l)row.allowed.push_back(l);
            }
            auto cut=assignment.split();
            if(cut.violated()){
                best={axis,k,int(cut.required),int(cut.available),{}};
                for(int i:cut.restricted)best.jobs.insert(best.jobs.end(),members[i]->begin(),members[i]->end());
                ranges::sort(best.jobs);
            }
        }
    }
    if(best.violated()&&best.jobs.empty())for(int j=0;j<int(facts.jobs.size());++j){
        auto& t=facts.jobs[j];
        if((at(best.axis,t.a)<=best.seam)!=(at(best.axis,t.b)<=best.seam))best.jobs.push_back(j);
    }
    return best;
}

// A proof concerns this installation only. Remove every movable path,
// retain immutable walls, locks and terminal claims. Reverse reachability
// even permits self-intersections and free underground layers. If two jobs
// cannot avoid the same surface tile in this superset, they cannot coexist.
struct MandatoryUses {
    vector<int> witness;
    vector<unsigned char> fixed;
    vector<int> visited,queue;
    map<int,map<int,bool>> required;
    int stamp=0;
    long long nextCheck=0,sweep=0;
    bool unavoidable(Maze& grid,const Request& t,int cell){
        if(t.a==cell||t.b==cell)return true;
        auto saved=fixed[cell];
        fixed[cell]=1;
        int span=0;
        for(int grade=t.minLevel;grade<=t.maxLevel;++grade)span=max(span,grid.rules.span[grade]);
        guide::Grid reverse{fixed.data(),grid.w,min(grid.rules.reach,span)};
        ++stamp;
        queue.clear();
        auto add=[&](int state,int){
            if(visited[state]==stamp)return;
            visited[state]=stamp;
            queue.push_back(state);
        };
        for(int h=0;h<4;++h)if((h+2)%4!=t.end)add(4*t.b+h,0);
        int source=4*t.a+t.h;
        ++grid.work.searches;
        ++grid.work.cutChecks;
        auto before=grid.work.expanded;
        for(size_t i=0;i<queue.size()&&visited[source]!=stamp;++i){
            ++grid.work.expanded;
            reverse.back(queue[i],0,t,add);
        }
        fixed[cell]=saved;
        grid.work.cutExpansions+=grid.work.expanded-before;
        return visited[source]!=stamp;
    }
    int prove(Maze& grid,const vector<int>& over,const vector<int>& jobs,const Request* requests,
              const vector<Route>& paths,const int* locks,int m,const vector<Crossing>* gaps){
        // Amortize indexing the padded board over negotiation. Once a
        // mandatory owner is known, finish that certificate immediately
        // if the remaining allowance covers checking the other owner.
        if(grid.spent()<nextCheck)return -1;
        if(fixed.empty()){
            fixed=physical::RouteFacts{grid.w,{grid.wall,size_t(grid.n)},{requests,paths.size()},
                {locks,size_t(m)},gaps?span<const Crossing>(*gaps):span<const Crossing>{}}.fixed();
            // Grid::back only enqueues free surface cells and this job's
            // terminals. Underground spans skip intermediate cells. Each
            // heading is visited at most once, including on padded maps.
            sweep=4LL*(ranges::count(fixed,0)+2);
            visited.resize(4*size_t(grid.n));
        }
        bool paired=false;
        for(int k:over)if(k<grid.n){
            auto& known=required[k];
            int first=-1;
            for(int j:jobs)if(ranges::find(paths[j].use,k)!=paths[j].use.end()){
                auto it=known.find(j);
                if(it==known.end()){
                    if(grid.spent()+sweep>grid.allowance)return -1;
                    if(grid.spent()<nextCheck){
                        if(first<0||paired)return -1;
                        paired=true;
                    }
                    bool forced=unavoidable(grid,requests[j],k);
                    it=known.emplace(j,forced).first;
                    nextCheck=grid.spent()+4LL*grid.n;
                }
                if(it->second){
                    if(first>=0){witness={first,j};return k;}
                    first=j;
                }
            }
        }
        return -1;
    }
};

struct Changes {
    ChannelMemo* memo;
    vector<unsigned char> dirty;
    bool compare=false;
    int n,w,reach,position=0;
    const ChannelRules& rules;
    // Reverse the transition stencil of search(), including rejected moves.
    // A buried price is observable only along its own axis, including the
    // starting tile. The separate crossing-mouth lock is not read by A*.
    void invalidate(int k){
        const int q=k%n,plane=k/n;
        const int inc[4]={-w,1,w,-1};
        if(plane){
            if(plane>2*rules.layers)return;
            const int length=min(reach,rules.span[(plane+1)/2]);
            for(int h=(plane-1)%2;h<4;h+=2)
                for(int j=0;j<=length;++j){
                    int at=q-j*inc[h];
                    if(at<0||at>=n)break;
                    dirty[at]|=static_cast<unsigned char>(1<<h);
                }
            return;
        }
        for(int h=0;h<4;++h){
            int at=q-inc[h];
            // A surface move cannot reverse the incoming heading.
            if(at>=0&&at<n)dirty[at]|=static_cast<unsigned char>(15^(1<<((h+2)%4)));
            for(int j=2;j<=reach+1;j++){
                int p=q-j*inc[h];
                if(p<0||p>=n)break;
                dirty[p]|=static_cast<unsigned char>(1<<h);
            }
        }
    }
    vector<int> removed,added;
    // Occupancy is additive. Cancel equal multiplicities even when a
    // detour rejoins the old path and leaves it again, or locks reorder.
    void difference(const vector<int>& old,const vector<int>& next){
        size_t i=0,a=old.size(),b=next.size();
        while(i<a&&i<b&&old[i]==next[i])++i;
        while(a>i&&b>i&&old[a-1]==next[b-1]){--a;--b;}
        if(a==i||b==i){
            for(size_t j=i;j<a;++j)invalidate(old[j]);
            for(size_t j=i;j<b;++j)invalidate(next[j]);
            return;
        }
        removed.assign(old.begin()+i,old.begin()+a);
        added.assign(next.begin()+i,next.begin()+b);
        ranges::sort(removed);ranges::sort(added);
        size_t u=0,v=0;
        while(u<removed.size()||v<added.size()){
            if(v==added.size()||(u<removed.size()&&removed[u]<added[v]))invalidate(removed[u++]);
            else if(u==removed.size()||added[v]<removed[u])invalidate(added[v++]);
            else{++u;++v;}
        }
    }
    void changed(vector<int>& old,const vector<int>& next){
        if(compare)difference(old,next);
        old=next;
    }
    Changes(ChannelMemo* store,const Maze& grid,const int* locks,int m,vector<Crossing>* gaps,int mode,bool guided):
        memo(store),n(grid.n),w(grid.w),reach(grid.rules.reach),rules(grid.rules){
        if(!memo)return;
        compare=memo->stride==w&&memo->mode==mode&&memo->guided==guided&&
                memo->rules==grid.rules&&int(memo->wall.size())==n;
        if(compare){
            dirty.resize(n);
            for(int u=0;u<n;++u)if(memo->wall[u]!=grid.wall[u])invalidate(u);
        }else memo->prefix.clear();
        memo->wall.assign(grid.wall,grid.wall+n);
        memo->stride=w;memo->mode=mode;memo->guided=guided;memo->rules=grid.rules;
        vector<int> reserved;
        if(m)reserved.assign(locks,locks+m);
        changed(memo->locks,reserved);
        reserved.clear();
        if(gaps)for(auto& c:*gaps)grid.resources(c,c.level,[&](int i){reserved.push_back(i);});
        changed(memo->openings,reserved);
    }
    template<class Solve>
    bool initial(Maze& grid,const Request& job,Route& out,Solve solve){
        ++memo->lookups;
        auto& routes=memo->prefix;
        bool old=position<int(routes.size());
        if(!old)routes.emplace_back();
        auto& c=routes[position++];
        if(old&&compare&&c.request==job&&grid.spent()+static_cast<long long>(c.expanded.size())<=grid.allowance&&
           none_of(c.expanded.begin(),c.expanded.end(),[&](int s){return dirty[s/4]&(1<<(s%4));})){
            grid.work.replayed+=c.expanded.size();
            out.tiles=c.tiles;out.use=c.resources;
            ++memo->reused;
            return true;
        }
        c.request=job;c.expanded.clear();
        if(!solve(&c.expanded)){
            routes.resize(position-1);
            return false;
        }
        if(compare&&old)difference(c.resources,out.use);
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
bool samePath(const Route& a,const Route& b){
    return ranges::equal(a.tiles,b.tiles,[](auto x,auto y){
        return tie(x.cell,x.dir,x.level,x.kind)==tie(y.cell,y.dir,y.level,y.kind);
    });
}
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
        if(!found)continue;
        vector<int> group{j};
        bool legal=true;
        for(int k:probe.use)if(grid.busy[k]){
            int id=owner[k];
            if(id<0){legal=false;break;}
            if(find(group.begin(),group.end(),id)==group.end())group.push_back(id);
            if(group.size()>3){legal=false;break;}
        }
        if(!legal)continue;
        // Route price governs only the legacy search walk. An independent
        // legal alternate gets its full installed quote even if the belt is
        // more expensive. A probe overlapping other legs is not a legal
        // one-leg substitution. Keep the original joint repair schedule.
        bool walk=cost(probe)<prices[j]&&(local||group.size()>1);
        if(!walk&&(group.size()!=1||samePath(paths[j],probe)))continue;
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
            if(!walk)++report.independent;
            ChannelQuote candidate=assess(walk?j:independentRoute(j));
            bool accept=walk&&betterInstallation(candidate,current);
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

// A release is a request for surface space, not a waiver of a lock.
// Allow provisional collisions to discover the owners of further conflicts.
// Every quote sees complete disjoint paths. Restore the negotiated board
// after each probe, including partial or budget-limited probes.
template<class Quote>
void jointBids(Maze& grid,Request* jobs,vector<Route>& paths,const ChannelQuote& plan,Quote quote){
    auto& work=grid.work;
    work.labels+=plan.labels;
    work.merges+=plan.merges;work.subsetChecks+=plan.subsetChecks;
    work.unfinished+=plan.unfinished;
    if(plan.releases.empty())return;
    const int count=int(paths.size());
    vector<int> owner(grid.busy.size(),-1);
    for(int j=0;j<count;++j)for(int k:paths[j].use)owner[k]=j;
    auto savedHint=grid.hint;
    grid.hint=nullptr;
    auto before=work.searches,expanded=work.expanded;
    const int width=int(ceil(sqrt(count)));
    int index=0;
    // If moving another owner helped the soft negotiation, also let
    // the initial set bid with outside routes locked, on the same budget.
    vector<const ChannelRelease*> retry;
    for(size_t probe=0;probe<plan.releases.size()+retry.size();++probe){
        bool locked=probe>=plan.releases.size();
        auto& seed=locked?*retry[probe-plan.releases.size()]:plan.releases[probe];
        if(index>=width||grid.spent()>=grid.allowance){++work.unfinished;break;}
        auto group=seed.jobs;
        if(group.size()<2||!ranges::is_sorted(group)||adjacent_find(group.begin(),group.end())!=group.end()||
           group.front()<0||group.back()>=count||seed.cells.empty()||
           !ranges::all_of(seed.cells,[&](int k){
               return k>=0&&k<grid.n&&ranges::binary_search(group,owner[k]);
           }))continue;
        int code=count+index++;
        ++work.groups;
        vector<pair<int,int>> fees;
        auto price=[&](int k,int value){
            fees.emplace_back(k,grid.price[k]);grid.price[k]=value;
        };
        for(int k:seed.cells)price(k,10000000);
        bool done=false;
        for(int step=0;step<=width&&grid.spent()<grid.allowance;++step){
            for(int j:group)for(int k:paths[j].use)--grid.busy[k];
            vector<Route> next(group.size());
            set<int> displaced,conflicts;
            size_t installed=0;
            for(;installed<group.size();++installed){
                int j=group[installed];
                auto& path=next[installed];
                if(grid.spent()>=grid.allowance||
                   !grid.route(jobs[j],path,(locked||step==width)?10000000:1+step*10))break;
                for(int k:path.use)if(grid.busy[k]++){
                    int other=owner[k];
                    if(other>=0&&find(group.begin(),group.end(),other)==group.end())displaced.insert(other);
                    else conflicts.insert(k);
                }
            }
            bool complete=installed==group.size();
            if(complete&&conflicts.empty()&&displaced.empty()&&
               ranges::none_of(seed.cells,[&](int k){return grid.busy[k];})){
                auto exchange=[&](){
                    for(size_t i=0;i<group.size();++i)swap(paths[group[i]],next[i]);
                };
                exchange();
                work.active={group,seed.cells};
                quote(code);
                work.active={};
                exchange();
                done=true;
            }
            for(size_t i=0;i<installed;++i)for(int k:next[i].use)--grid.busy[k];
            for(int j:group)for(int k:paths[j].use)++grid.busy[k];
            if(done)break;
            if(!complete||step==width)break;
            for(int k:conflicts)if(grid.price[k]<10000000)
                price(k,min(9999999,grid.price[k]+(step+1)*32));
            if(!displaced.empty()){
                if(group.size()==seed.jobs.size())retry.push_back(&seed);
                work.extensions+=displaced.size();
                group.insert(group.end(),displaced.begin(),displaced.end());
            }else rotate(group.begin(),group.begin()+1,group.end());
        }
        if(!done)++work.unfinished;
        for(auto it=fees.rbegin();it!=fees.rend();++it)grid.price[it->first]=it->second;
    }
    work.jointSearches+=work.searches-before;
    work.jointExpanded+=work.expanded-expanded;
    grid.hint=savedHint;
}

// Side quotations only. Use the remaining expansion allowance on the same
// board. Never replace the negotiated paths, mutate a cache entry, or infer
// infeasibility from a missed bid. Keys identify the changed leg.
// -1 obtains the installed hints.
template<class Quote>
void serviceBids(Maze& grid,Request* jobs,vector<Route>& paths,Quote quote){
    int count=int(paths.size());
    auto plan=quote(-1);
    auto& hints=plan.pressure;
    auto bid=[&](int j,Route& alt,int code){
        auto& parent=paths[j];
        if(samePath(parent,alt))return;
        for(int k:parent.use)--grid.busy[k];
        bool legal=true;
        for(int k:alt.use)if(grid.busy[k]++)legal=false;
        if(legal){
            swap(parent,alt);
            quote(code);
            swap(parent,alt);
        }
        for(int k:alt.use)--grid.busy[k];
        for(int k:parent.use)++grid.busy[k];
    };
    if(int(hints.size())!=count)return;
    vector<pair<long long,int>> order;
    for(int j=0;j<count;++j)if(!hints[j].empty()){
        long long weight=0;
        for(auto [cell,gain]:hints[j])weight+=gain;
        order.emplace_back(-weight,j);
    }
    ranges::sort(order);
    size_t limit=size_t(ceil(sqrt(count)));
    for(auto [weight,j]:order){
        if(!limit--||grid.spent()>=grid.allowance)break;
        auto& path=paths[j];
        // Penalties only steer this proposal. The quotation uses actual
        // installed hardware, including the two ends of each tunnel.
        int unit=grid.tariff?grid.rules.belt[jobs[j].minLevel]:10;
        vector<pair<int,int>> before;
        for(auto [cell,gain]:hints[j]){
            if(cell<0||cell>=grid.n||gain<=0||grid.price[cell]>=10000000)continue;
            before.emplace_back(cell,grid.price[cell]);
            grid.price[cell]=int(min(9999999LL,grid.price[cell]+1LL*unit*gain));
        }
        for(int k:path.use)--grid.busy[k];
        Route candidate;
        grid.hint=nullptr;
        bool found=grid.route(jobs[j],candidate,10000000);
        for(int k:path.use)++grid.busy[k];
        for(auto it=before.rbegin();it!=before.rend();++it)grid.price[it->first]=it->second;
        if(found)bid(j,candidate,j);
    }
    jointBids(grid,jobs,paths,plan,quote);
}

int routeChannels(int w,int n,const unsigned char *wall,const int *locks,int m,
        Request *jobs,int count,int rounds,int discount,Step *steps,int capacity,int *ends,int *stats,
        Congestion* feedback,vector<Crossing>* crossings,ChannelMemo* memo,const int* guides,const ChannelRules& rules,RouteExchange* exchange,const QuoteRoutes& quote,const RouteAccess* access,ChannelWork* localWork,const QuoteRoutes& facilities){
    try{
        if(!rules.canIndex(n))return -3;
        ChannelWork unused;
        Maze grid(w,n,discount,wall,rules,memo?memo->work:localWork?*localWork:unused);
        // Each path uses its two surface endpoints even when it starts
        // or ends underground. A zero-length path claims its tile once.
        // Only immutable crossings and locks can join this lower bound.
        int forced=-1;
        auto reserve=[&](int k){if(++grid.busy[k]>1)forced=k;};
        for(int i=0;i<m;i++){
            grid.price[locks[i]]=10000000;
            reserve(locks[i]);
        }
        if(crossings)for(auto& c:*crossings)if(c.fixed)grid.resources(c,c.level,reserve);
        vector<unsigned char> hot(n),scheduled(count);
        auto endpoint=[&](int k){
            if(grid.busy[k]||hot[k])forced=k;
            hot[k]=1;
        };
        for(int i=0;i<count;++i){
            endpoint(jobs[i].a);
            if(jobs[i].b!=jobs[i].a)endpoint(jobs[i].b);
        }
        if(crossings)for(auto& c:*crossings)if(!c.fixed)grid.occupy(c,1);
        // A far-away wall can change a reverse potential without changing
        // any locally inspected cell. Reuse only across identical terrain.
        if(!fcc::reuseEnabled())memo=nullptr;
        if(guides&&memo&&(int(memo->wall.size())!=n||!equal(memo->wall.begin(),memo->wall.end(),wall)))
            memo->prefix.clear();
        Changes changes(memo,grid,locks,m,crossings,discount,guides!=nullptr);
        vector<Route> paths(count);
        vector<long long> estimates(count);
        if(feedback){*feedback={};feedback->contention.assign(count,0);}
        vector<int> order(count);
        for(int j=0;j<count;j++)order[j]=j;
        auto length=[&](int i){
            Request &t=jobs[i];return abs(t.a/w-t.b/w)+abs(t.a%w-t.b%w);
        };
        stable_sort(order.begin(),order.end(),[&](int a,int b){return length(a)<length(b);});
        tuple<int,int,int> best{numeric_limits<int>::max(),0,0};
        int stall=0,unchanged=0;
        vector<int> over,lastOver,lastJobs,priced;
        auto last=best;
        // Refinement controls the price model and final polishing. Extra
        // negotiation is a separate decision, made on the live board.
        const bool detailed=grid.refine>=5;
        constexpr int cycle=12;
        const int window=min(cycle,rounds-1);
        int limit=rounds,prior=0;
        // Charge actual graph expansions, not wall time. A full sweep visits
        // four headings per tile. A nearly connected layout can spend the
        // same extension as the round-based rule below.
        grid.initialWork=grid.work.logical();
        const long long allowance=4LL*n*rounds;
        grid.allowance=allowance;
        MandatoryUses mandatory;mandatory.nextCheck=4LL*n;
        auto* counters=physical::ParallelWork::current;
        vector<uint32_t> masks;
        // Never share a mask across wall versions. All tiers, epochs,
        // and private searches on this immutable board share its words.
        if(count>=16&&rules.reach>=8&&rules.reach<=n&&
           4ULL*n*((rules.reach+30)/32)<=(32ULL<<20)){
            physical::Timer timer(counters?&counters->geometry:nullptr);
            masks=compute::outlets({wall,w,rules.reach},n);
            grid.outlets=masks.data();grid.fixedWall=wall;
            if(counters)++counters->boards;
        }
        vector<unique_ptr<PolishScratch>> workspace;
        physical::Timer negotiating(counters?&counters->negotiation:nullptr);
        for(int epoch=0;epoch<limit;epoch++){
            fcc::checkStop(grid.work.stop);
            if(epoch&&grid.outlets&&counters)++counters->boardHits;
            if(memo)++memo->epochs;
            stats[0]=epoch+1;
            if(feedback)feedback->rounds=epoch+1;
            int penalty=grid.refine>=4?min(340,23+epoch*5):grid.compact?min(380,36+epoch*7):min(780,64+epoch*21);
            if(detailed)penalty=min(200,15+epoch*2);
            physical::Timer routing(counters?(epoch?&counters->repair:&counters->first):nullptr);
            int failure=0;
            auto routeOne=[&](int j,PolishTrial* prediction){
                grid.hint=guides?guides+size_t(j)*4*n:nullptr;
                auto& r=paths[j];
                if(epoch)stats[1]++;
                for(int k:r.use)--grid.busy[k];
                auto priorWork=grid.work.logical();
                auto solve=[&](vector<int>* trace){
                    if(!prediction)return grid.route(jobs[j],r,penalty,trace);
                    prediction->used=true;
                    grid.limited=false;
                    if(prediction->expanded)grid.stuck=prediction->stuck;
                    grid.work.searches+=prediction->searches;
                    grid.work.splits+=prediction->splits;
                    grid.work.expanded+=prediction->expanded;
                    r=move(prediction->route);
                    if(trace)*trace=move(prediction->trace);
                    return true;
                };
                bool ok=!memo?solve(nullptr):!epoch?changes.initial(grid,jobs[j],r,solve):
                    grid.negotiate(j,count,jobs[j],r,penalty,epoch%4==0&&!scheduled[j],solve);
                estimates[j]=grid.work.logical()-priorWork;
                if(!ok){
                    if(grid.limited&&epoch){
                        if(feedback)feedback->workLimited=true;
                        failure=-2;
                    }else{
                        if(feedback){feedback->job=j;feedback->workLimited=grid.limited;}
                        stats[3]=grid.stuck;failure=-1;
                    }
                    return false;
                }
                for(int k:r.use)++grid.busy[k];
                return true;
            };
            // The epoch boundary freezes prices. Crossings, price decay
            // and changes to order run only after all helpers have joined.
            auto team=physical::ParallelWork::team;
            if(team&&team->limit>1&&order.size()>=16&&n>=8192){
                OrderedPass<true> pass(grid,paths,jobs,guides,estimates,workspace,penalty);
                pass.run(order,true,routeOne);
            }else for(int j:order)if(!routeOne(j,nullptr))break;
            if(failure)return failure;
            routing.stop();
            physical::Timer scan(counters?&counters->conflicts:nullptr);
            grid.opening=false;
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
                if(detailed&&!grid.price[k])priced.push_back(k);
                grid.price[k]+=extra*(detailed?38:grid.refine>=4?32:22);
            }
            stats[2]+=excess;
            auto load=tuple{excess,peak,int(over.size())};
            if(excess&&forced<0&&detailed)
                forced=mandatory.prove(grid,over,order,jobs,paths,locks,m,crossings);
            if(feedback){
                if(!epoch)feedback->initialExcess=excess;
                feedback->overloaded+=int(over.size());
                feedback->worst=max(feedback->worst,peak);
                if(load<best||forced>=0){
                    feedback->excess=excess;feedback->peak=peak;
                    feedback->jobs=order;feedback->resources=over;
                    feedback->claims.assign(over.size(),{});
                    for(int j:order)for(int k:paths[j].use)if(grid.busy[k]>1){
                        auto index=lower_bound(over.begin(),over.end(),k)-over.begin();
                        feedback->claims[index].push_back(j);
                    }
                }
            }
            scan.stop();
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
                negotiating.stop();
                // Recover excess detours left by negotiated congestion. Each accepted
                // reroute must avoid all other tracks, including occupied tunnels.
                if(grid.refine){
                    fill(grid.price.begin(),grid.price.end(),0);
                    for(int j=0;j<m;j++)grid.price[locks[j]]=10000000;
                    grid.disc=grid.refine%3;
                    // Ordinary candidates have only one refinement pass. Price
                    // the actual surface tiles and both mouths in that pass.
                    // An exchange also evaluates the unpriced reference below.
                    grid.tariff=rules.quoted&&(!exchange||grid.refine>=7);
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
                    // The price bound says nothing about bends. Ties may
                    // simplify a route only without trading extra distance
                    // or extra underground pairs for fewer turns.
                    auto geometry=[&](int j,const Route& r){
                        int steps=0,turns=0,pairs=0,cell=jobs[j].a,dir=jobs[j].h;
                        for(auto p:r.tiles){
                            steps+=abs(p.cell/w-cell/w)+abs(p.cell%w-cell%w);
                            turns+=p.dir!=dir;
                            pairs+=p.kind==1;
                            cell=p.cell;dir=p.dir;
                        }
                        return array{steps,turns,pairs};
                    };
                    auto simpler=[&](int j,const Route& candidate){
                        auto old=geometry(j,paths[j]),next=geometry(j,candidate);
                        return next!=old&&next[0]<=old[0]&&next[1]<=old[1]&&next[2]<=old[2];
                    };
                    vector<int> prices(count);
                    // Lower bound for this pass's integer cost(), never a
                    // construction quote. A path of length L covers L+1 cells.
                    // Relax walls, headings and exact spans: one belt covers
                    // one cell, a pair of mouths covers up to span+1. Allow
                    // overshoot and minimize (cost, pairs) lexicographically.
                    using Minimum=pair<long long,int>;
                    vector<Minimum> cover;
                    auto optimal=[&](int j){
                        auto& t=jobs[j];
                        int d=length(j);
                        int belt=grid.tariff?rules.belt[t.minLevel]:1;
                        if(!belt||prices[j]<0)return false;
                        auto [distance,turns,pairs]=geometry(j,paths[j]);
                        if(distance!=d)return false;
                        // A shortest path must visit every direction of
                        // nonzero displacement, in one of the two orders.
                        auto bend=[](int a,int b){int n=abs(a-b);return min(n,4-n);};
                        int dx=t.b%w-t.a%w,dy=t.b/w-t.a/w;
                        int x=dx>0?1:3,y=dy>0?2:0;
                        auto via=[&](int a,int b){return bend(t.h,a)+bend(a,b)+bend(b,t.end);};
                        int least=dx&&dy?min(via(x,y),via(y,x)):dx?via(x,x):dy?via(y,y):bend(t.h,t.end);
                        if(turns!=least)return false;
                        cover.clear();cover.emplace_back(0,0);
                        for(int k=1;k<=d+1;++k){
                            auto best=cover.back();
                            best.first+=belt;
                            for(int l=t.minLevel;l<=t.maxLevel;++l){
                                int span=min(rules.reach,rules.span[l]);
                                if(span<2)continue;
                                int mouth=grid.tariff?rules.mouth[l]:(grid.refine>=7?grid.refine:4);
                                if(!mouth)return false;
                                auto tunnel=cover[max(0,k-span-1)];
                                tunnel.first+=2LL*mouth;++tunnel.second;
                                best=min(best,tunnel);
                            }
                            cover.push_back(best);
                        }
                        auto bound=cover.back();
                        if(!grid.tariff)bound.first+=d;
                        // Equal cost alone does not rule out a simpler route.
                        return bound==Minimum{prices[j],pairs};
                    };
                    auto polish=[&](){
                        physical::Timer timing(counters?&counters->polish:nullptr);
                        bool modified=false;
                        vector<int> examined(count,-1);
                        int revision=0;
                        for(int j=0;j<count;j++){
                            priority[j]=j;
                            prices[j]=cost(paths[j]);
                        }
                        stable_sort(priority.begin(),priority.end(),[&](int a,int b){
                            return prices[a]-length(a)>prices[b]-length(b);});
                        OrderedPass<> pass(grid,paths,jobs,guides,estimates,workspace);
                        int sweeps=grid.refine>=7?3:2;
                        for(int sweep=0;sweep<sweeps;++sweep){
                            int start=revision;
                            vector<int> pending;
                            // At the start of a reverse sweep the paths last
                            // examined at this revision form a prefix (apart
                            // from optimal legs, which never change). No
                            // other path can acquire this revision in advance.
                            for(int j:priority){
                                if(examined[j]==revision)continue;
                                if(optimal(j)){
                                    if(memo)++memo->skipped;
                                }else pending.push_back(j);
                            }
                            pass.run(pending,sweep+1==sweeps,[&](int j,const PolishTrial& result){
                                if(memo)++memo->polished;
                                const auto& trial=result.route;
                                int next=result.found?cost(trial):-1;
                                bool better=next>=0&&(prices[j]<0||next<prices[j]||
                                                    (next==prices[j]&&simpler(j,trial)));
                                if(better){
                                    for(int k:trial.use)if(grid.busy[k]++)better=false;
                                    for(int k:trial.use)--grid.busy[k];
                                }
                                if(better){prices[j]=next;++revision;}
                                examined[j]=revision;
                                return better;
                            });
                            if(revision==start)break;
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
                        physical::Timer exchanging(counters?&counters->exchange:nullptr);
                        exchangeRoutes(grid,jobs,paths,prices,guides,cost,assess,move(current),*exchange,access);
                    }
                }
                if(facilities&&count&&grid.refine){
                    auto before=grid.work.searches,expanded=grid.work.expanded;
                    serviceBids(grid,jobs,paths,[&](int key){
                        auto gaps=crossings?*crossings:vector<Crossing>{};
                        releaseUnused(gaps);
                        return facilities(paths,gaps,key);
                    });
                    grid.work.serviceSearches+=grid.work.searches-before;
                    grid.work.serviceExpanded+=grid.work.expanded-expanded;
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
            else ++stall;
            // Report the proving sweep so layout repair sees its actual jobs.
            // No price update can remove two mandatory claims on one tile.
            if(forced>=0){
                if(feedback){
                    feedback->forcedResource=forced;
                    feedback->witness=move(mandatory.witness);
                    if(feedback->witness.empty()&&forced<n)
                        for(int j=0;j<count&&feedback->witness.size()<2;++j)
                            if(jobs[j].a==forced||jobs[j].b==forced)feedback->witness.push_back(j);
                }
                stats[3]=forced%n;
                return -2;
            }
            // The same participants can eventually take a longer path:
            // prices and the epoch penalty still change on each sweep.
            unchanged=(load==last&&over==lastOver&&order==lastJobs)?unchanged+1:0;
            last=load;lastOver=over;lastJobs=order;
            bool near=get<0>(best)<=2;
            if(detailed&&grid.spent()>=grid.allowance){
                if(feedback)feedback->workLimited=true;
                return -2;
            }
            // Let the first sweep supply actual congestion for repair. Do
            // not confuse that measurement with the static capacity proof.
            if(!epoch&&count>1){
                physical::RouteFacts facts{w,{wall,size_t(n)},{jobs,size_t(count)},{locks,size_t(m)},
                    crossings?span<const Crossing>(*crossings):span<const Crossing>{}};
                auto cut=physical::channelCut(rules,facts,access);
                if(cut.violated()){
                    if(feedback)feedback->cut=move(cut);
                    return -2;
                }
            }
            int patience=detailed?(near?66:2*cycle):grid.refine>=4?30:grid.compact?18:10;
            if(feedback&&(stall>=patience||unchanged>=(near?2:1)*cycle))feedback->stalled=true;
            if(epoch+1==rounds-window)prior=get<0>(best);
            if(detailed&&epoch+1==rounds&&window>0){
                // A last pair is worth another negotiation. Otherwise the
                // observed rate of progress must cover the remaining excess
                // within one more sweep budget. Never restart the paths.
                int left=get<0>(best);
                if(left<=2||1LL*(prior-left)*rounds>=1LL*left*window){
                    limit+=rounds;
                    grid.allowance+=allowance;
                    if(feedback)feedback->extended=true;
                }
            }
            if(epoch%4==3){
                // An occupied tunnel may block a landing even when the
                // surface itself is clear. Expand around the conflicting
                // resources, including all affected grades at that point.
                fill(hot.begin(),hot.end(),0);
                for(int k:over){
                    int q=k%n;
                    hot[q]=1;
                    for(int inc:grid.offset)if(q+inc>=0&&q+inc<n)hot[q+inc]=1;
                }
                fill(scheduled.begin(),scheduled.end(),0);
                for(int j:order)scheduled[j]=1;
                for(int j=0;j<count;j++){
                    if(scheduled[j])continue;
                    for(int k:paths[j].use)if(hot[k%n]){order.push_back(j);break;}
                }
            }
            if(detailed && (epoch+1)%cycle==0){
                // Only negotiated resources can decay. Drop zeros so a
                // later surcharge cannot cause a double decay.
                erase_if(priced,[&](int k){
                    if(grid.price[k]<10000000)grid.price[k]=grid.price[k]*4/5;
                    return grid.price[k]==0;
                });
                // Let local repairs finish the price cycle. Only the first
                // complete cycle without progress reopens settled paths.
                // Reorder the affected subset even while it is converging.
                if(stall>=cycle&&stall<2*cycle){
                    order.clear();
                    for(int j=0;j<count;j++)order.push_back(j);
                }
                stable_sort(order.begin(),order.end(),[&](int a,int b){
                    return ((epoch/cycle)%2!=0)?length(a)>length(b):length(a)<length(b);});
            }
            if(epoch%2==0)reverse(order.begin(),order.end());
        }
        if(feedback)feedback->roundLimited=true;
        return -2;
    // A failed installation audit or cancellation belongs to its caller.
    // Only failure to allocate space is a channel resource error here.
    }catch(const std::bad_alloc&){return -3;}
}
