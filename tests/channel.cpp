#include "routing/channel.hpp"
#include "search/parallel.hpp"
#include <fcc/cancellation.hpp>
#include "routing/conflicts.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace std;
constexpr int width=40,n=width*width,a=width*18+18,b=a+1;
void cancelledRouting(){
    array<unsigned char,n> wall{};
    Request job{a,1,b,1,1,1,-1,0,0};
    array<Step,8> steps{};
    int end=0,stats[4]{};
    stop_source source;
    ChannelMemo memo;
    memo.work.stop=source.get_token();
    source.request_stop();
    Congestion feedback;
    try{
        routeChannels(width,n,wall.data(),nullptr,0,&job,1,1,1,steps.data(),int(steps.size()),
                      &end,stats,&feedback,nullptr,&memo);
    }catch(const fcc::Cancelled&){
        if(!memo.work.expanded&&feedback.forcedResource<0)return;
    }
    throw runtime_error("cancelled work became a routing result");
}
void check(vector<int> cells,int excess,int resources,int peak,int hits,vector<Crossing> crossings={},vector<int> locks={}){
    vector<Request> jobs;
    for(int cell:cells)jobs.push_back({cell,1,cell,1,1,1,-1,0,0});
    array<unsigned char,n> wall{};
    int stats[4]{};
    vector<int> ends(jobs.size());
    vector<Step> steps(jobs.size());
    Congestion feedback;
    int rc=routeChannels(width,n,wall.data(),locks.data(),int(locks.size()),jobs.data(),int(jobs.size()),1,1,steps.data(),int(steps.size()),
                         ends.data(),stats,&feedback,&crossings);
    if(rc!=(excess?-2:int(jobs.size()))||stats[2]!=excess||feedback.excess!=excess||feedback.initialExcess!=excess||
       int(feedback.resources.size())!=resources||feedback.peak!=peak||feedback.hits!=hits||
       feedback.overloaded!=resources||feedback.worst!=peak)
        throw runtime_error("resource excess and path incidence disagree");
}
void routingDepth(int count,int rounds,int expected,bool extended,bool stalled=false){
    // A blocked corridor with distinct endpoints exercises the negotiated
    // round limit without triggering the mandatory-endpoint proof.
    array<unsigned char,n> wall;
    wall.fill(1);
    vector<Request> jobs{{a-1,1,a+count-1,1,1,1,-1,0,0}};
    for(int i=0;i<count-1;++i)jobs.push_back({a+i,1,a+i,1,1,1,-1,0,0});
    for(int i=a-1;i<=a+count-1;++i)wall[i]=0;
    vector<int> ends(count);
    vector<Step> steps(count);
    int stats[4]{};
    Congestion feedback;
    int rc=routeChannels(width,n,wall.data(),nullptr,0,jobs.data(),count,rounds,45,
                         steps.data(),count,ends.data(),stats,&feedback,nullptr,nullptr,nullptr,ChannelRules(1));
    if(rc!=-2||stats[0]!=expected||feedback.rounds!=expected||feedback.extended!=extended||
       feedback.stalled!=stalled||feedback.jobs.size()!=jobs.size()||int(feedback.resources.size())!=count-1||
       !feedback.roundLimited||feedback.workLimited||feedback.forcedResource!=-1)
        throw runtime_error("routing extension ignored residual congestion");
}
void epochPrices(){
    // One blocked interval and a neighbouring but independent corridor.
    // Reopening the neighbour must not pin the contested route.
    array<unsigned char,n> wall;
    wall.fill(1);
    for(int x=-2;x<=2;++x)wall[a+x]=0;
    for(int y=1;y<=4;++y)wall[a+y*width]=0;
    Request jobs[]={{a-2,1,a+2,1,1,1,-1,0,0},{a,1,a,1,1,1,-1,0,0},
                    {a+width,2,a+4*width,2,1,1,-1,0,0}};
    auto run=[&](ChannelMemo* memo,ChannelWork* work){
        int stats[4]{},ends[3]{};
        Step steps[16];
        Congestion failure;
        int rc=routeChannels(width,n,wall.data(),nullptr,0,jobs,3,16,5,steps,16,ends,stats,
                             &failure,nullptr,memo,nullptr,ChannelRules(1),nullptr,{},nullptr,work);
        return tuple{rc,stats[0],stats[1],stats[2],failure.resources,failure.contention};
    };
    ChannelMemo warm;
    ChannelWork cold;
    auto expected=run(nullptr,&cold);
    if(run(&warm,nullptr)!=expected||!warm.work.epochReplayed||warm.work.logical()!=cold.expanded||
       warm.work.expanded>=cold.expanded||get<1>(expected)!=16)
        throw runtime_error("price replay changed negotiation, lost a charge or missed an independent leg");
}
void prefixResources(){
    // Both prefixes arrive at M facing east. S-Q-X-W-M consumes the only
    // possible tunnel entrance Q. Opening X must not lose the longer prefix.
    // ##T##  #####  #XQS.  .WM#.  .###.  .....
    constexpr int m=a,q=m-width,s=q+1,x=q-1,t=m-3*width;
    for(int depth:{5,45})for(int grades:{1,3})for(bool open:{false,true}){
        array<unsigned char,n> wall;wall.fill(1);
        for(int k:{t,q,s,m-1,m,m-2,s+1,m+2,m+2+width,m-2+width})wall[k]=0;
        for(int dx=-2;dx<=2;++dx)wall[m+2*width+dx]=0;
        if(open)wall[x]=0;
        Request job{s,2,t,0,1,grades,-1,0,0};
        int stats[4]{},end=0;
        array<Step,32> steps;
        ChannelMemo memo;
        for(int repeat=0;repeat<2;++repeat){
            int rc=routeChannels(width,n,wall.data(),nullptr,0,&job,1,52,depth,steps.data(),
                                 int(steps.size()),&end,stats,nullptr,nullptr,&memo);
            if(rc!=15||end!=rc||steps[1].cell!=s+1||steps[13].cell!=q||steps[13].kind!=1||
               steps[14].cell!=t||steps[14].kind!=2||memo.reused!=repeat)
                throw runtime_error("lost the unoccupied continuation at a merged heading");
            // The first route is cached. Each polish is a separate query
            // with hard reservations, independent of the number of grades.
            if(memo.work.splits!=(open?1+memo.polished:0))
                throw runtime_error("duplicate splits on the same surface resource");
        }
    }
}
void mandatoryEndpoints(){
    array<unsigned char,n> wall{};
    Request jobs[]={{a,1,b,1,1,1,-1,0,0},{b,1,b,1,1,1,-1,0,0}};
    int stats[4]{};
    Congestion feedback;
    int rc=routeChannels(width,n,wall.data(),nullptr,0,jobs,2,52,45,nullptr,0,nullptr,stats,&feedback);
    if(rc!=-2||feedback.forcedResource!=b||feedback.roundLimited||feedback.workLimited||
       feedback.rounds!=1||feedback.jobs.size()!=2||feedback.excess!=1||
       feedback.claims!=vector<vector<int>>{{0,1}})
        throw runtime_error("missing fixed-endpoint conflict proof");
    Request pairs[]={{a,1,a,1,1,1,-1,0,0},{b,1,b,1,1,1,-1,0,0},
                     {a,1,a,1,1,1,-1,0,0},{b,1,b,1,1,1,-1,0,0}};
    rc=routeChannels(width,n,wall.data(),nullptr,0,pairs,4,52,45,nullptr,0,nullptr,stats,&feedback);
    if(rc!=-2||feedback.resources!=vector<int>{a,b}||feedback.claims!=vector<vector<int>>{{0,2},{1,3}})
        throw runtime_error("independent conflicts lost their participants");
}
void collectiveCut(){
    for(bool vertical:{false,true}){
        auto cell=[&](int x,int y){return a+(vertical?x*width+y:y*width+x);};
        array<unsigned char,n> wall;
        wall.fill(1);
        for(int x=-5;x<=5;++x)for(int y=-1;y<=1;++y)if(x||y)wall[cell(x,y)]=0;
        int dir=vertical?2:1,back=(dir+2)%4;
        Request jobs[]={{cell(-5,-1),dir,cell(5,-1),dir,1,1,-1,0,0},
                        {cell(5,0),back,cell(-5,0),back,1,1,-1,0,0},
                        {cell(-5,1),dir,cell(5,1),dir,1,1,-1,0,0}};
        physical::RouteFacts facts{width,wall,jobs,{},{}};
        ChannelRules surface(1);
        Congestion failure;
        auto run=[&](const ChannelRules& rules){
            int stats[4]{},ends[3]{};
            array<Step,128> steps;
            return routeChannels(width,n,wall.data(),nullptr,0,jobs,3,52,45,steps.data(),
                                 int(steps.size()),ends,stats,&failure,nullptr,nullptr,nullptr,rules);
        };
        auto& cut=failure.cut;
        if(run(surface)!=-2||!cut.violated()||cut.axis!=int(vertical)||cut.required!=3||cut.available!=2||
           cut.jobs!=vector<int>{0,1,2}||failure.forcedResource>=0||failure.rounds!=1||
           failure.workLimited||failure.roundLimited||failure.resources.empty())
            throw runtime_error("missing collective capacity proof");
        physical::RouteConflicts learned;
        if(learned.remember(surface,facts,failure,false))throw runtime_error("collective cut learned as a pair");
        RouteAccess openings{{cell(0,0)},{}};
        if(physical::channelCut(surface,facts,&openings).violated())throw runtime_error("ignored possible passage");
        jobs[1]={cell(-5,0),dir,cell(-2,0),dir,1,1,-1,0,0};
        if(physical::channelCut(surface,facts).violated()||run(surface)<0)
            throw runtime_error("changed endpoints retained old deficit");
        jobs[1]={cell(5,0),back,cell(-5,0),back,1,2,-1,0,0};
        ChannelRules under(2);
        under.span[2]=under.reach=2;
        if(physical::channelCut(under,facts).violated()||run(under)<0||cut.violated())
            throw runtime_error("a legal underground crossing was lost");
        wall[cell(0,-1)]=1;
        auto subset=physical::channelCut(under,facts);
        if(!subset.violated()||subset.jobs!=vector<int>{0,2}||subset.required!=2||subset.available!=1)
            throw runtime_error("grade-restricted subset missed");
        jobs[0].maxLevel=2;
        if(physical::channelCut(under,facts).violated())throw runtime_error("old permission cut reused");
        jobs[0].maxLevel=1;
        wall[cell(0,-1)]=0;
        if(physical::channelCut(under,facts).violated())throw runtime_error("old aperture cut reused");
        jobs[1].maxLevel=1;
        if(!physical::channelCut(under,facts).violated())throw runtime_error("unavailable grade counted");
        wall[cell(0,0)]=0;
        if(physical::channelCut(surface,facts).violated()||run(surface)!=33||cut.violated())
            throw runtime_error("capacity equality was pruned");
    }
}

void stackedCrossings(){
    // Generate legal combinations independently: surface edges or a
    // complete underground interval. Their mouths may be wall terminals.
    ChannelRules rules(2);
    rules.reach=5;rules.span={0,5,3};
    array<unsigned char,n> wall;
    wall.fill(1);
    vector<Request> jobs;
    int checked=0;
    auto enumerate=[&](auto& self,int origin,unsigned cells,array<unsigned,3> occupied)->void{
        if(jobs.size()>=2){
            if(physical::channelCut(rules,{width,wall,jobs,{},{}}).violated())
                throw runtime_error("rejected an explicit disjoint crossing witness");
            ++checked;
        }
        for(int from=origin;from<7;++from)for(int to=from+1;to<=7;++to){
            unsigned mouths=(1u<<from)|(1u<<to);
            if(cells&mouths)continue;
            unsigned interval=(2u<<to)-(1u<<from);
            for(int level=0;level<=2;++level){
                if(level?(to-from<2||to-from>rules.span[level]):to-from!=1)continue;
                if(occupied[level]&interval)continue;
                int tier=max(1,level);
                jobs.push_back({a+from,1,a+to,1,tier,tier,-1,0,0});
                auto used=occupied;
                used[level]|=interval;
                self(self,from+1,cells|mouths,used);
                jobs.pop_back();
            }
        }
    };
    enumerate(enumerate,0,0,{});
    if(!checked)throw runtime_error("no disjoint crossings checked");
    cout<<"channel cut disjoint witnesses="<<checked<<'\n';
}

void mandatoryInterior(){
    // Two straight aisles with distinct endpoints. Their sole shared
    // surface tile is internal to both routes. Removing the other belt
    // entirely still cannot give either request a way around it.
    constexpr int w=7,cells=w*w,center=3*w+3;
    array<unsigned char,cells> wall;
    wall.fill(1);
    for(int i=-2;i<=2;++i)wall[center+i]=wall[center+i*w]=0;
    Request jobs[]={{center-2,1,center+2,1,1,1,-1,0,0},{center-2*w,2,center+2*w,2,1,1,-1,0,0}};
    int stats[4]{};
    ChannelMemo memo;
    physical::RouteConflicts learned;
    ChannelRules surface(1);
    int rounds=0;
    for(int repeat=0;repeat<2;++repeat){
        Congestion feedback;
        int rc=routeChannels(w,cells,wall.data(),nullptr,0,jobs,2,52,45,nullptr,0,nullptr,stats,
                             &feedback,nullptr,&memo,nullptr,ChannelRules(1));
        if(!repeat)rounds=feedback.rounds;
        // The two witnesses fit in a single check window. Waiting for
        // another full board of failed reroutes cannot teach us more.
        if(!repeat&&memo.work.expanded-memo.work.cutExpansions>=2*4*cells)
            throw runtime_error("the second mandatory owner waited for another board sweep");
        if(rc!=-2||feedback.forcedResource!=center||feedback.workLimited||feedback.roundLimited||
           feedback.resources!=vector<int>{center}||feedback.claims.size()!=1||feedback.claims[0].size()!=2||
           feedback.rounds!=rounds||rounds>=104||memo.reused!=repeat*2||
           memo.work.cutChecks!=2*(repeat+1)||!memo.work.cutExpansions||memo.work.cutExpansions>=memo.work.expanded)
            throw runtime_error("missing mandatory interior cut or cache changed its proof");
        if(!repeat&&!learned.remember(surface,{w,wall,jobs,{},{}},feedback,false))
            throw runtime_error("fixed cut lost its two witnesses");
    }
    // The same two requests can be numbered differently and include an
    // unrelated third connection. Neither a removed premise nor mere
    // congestion permits rejection.
    Congestion rejected;
    Request more[]={jobs[1],{center-1,0,center-1,0,1,1,-1,0,0},jobs[0]};
    if(!learned.rejects(surface,{w,wall,more,{},{}},rejected)||rejected.forcedResource!=center||
       rejected.witness.size()!=2||rejected.witness[0]+rejected.witness[1]!=2)
        throw runtime_error("reordered jobs lost the conditional cut or blamed another request");
    wall[center-w-1]=0;
    if(learned.rejects(surface,{w,wall,jobs,{},{}},rejected))throw runtime_error("cut survived a removed blocker");
    wall[center-w-1]=1;
    if(learned.rejects(ChannelRules(),{w,wall,jobs,{},{}},rejected))
        throw runtime_error("changed reach reused an incompatible proof");
    jobs[0].a++;
    if(learned.rejects(surface,{w,wall,jobs,{},{}},rejected))throw runtime_error("changed endpoint reused cut");
    jobs[0].a--;
    for(int reason:{0,1,2}){
        Congestion stalled;
        stalled.stalled=true;
        stalled.jobs={0,1};stalled.resources={center};stalled.claims={{0,1}};
        stalled.workLimited=reason==1;stalled.roundLimited=reason==2;
        if(learned.remember(surface,{w,wall,jobs,{},{}},stalled,false))
            throw runtime_error("a negotiating epoch became an exclusion");
    }
}
void disconnectedProof(){
    constexpr int w=7,cells=w*w,mid=3*w+3;
    array<unsigned char,cells> wall;
    wall.fill(1);
    for(int i=-2;i<=2;++i)wall[mid+i]=i==0;
    Request job{mid-2,1,mid+2,1,1,1,-1,0,0};
    ChannelRules surface(1);
    physical::RouteConflicts learned;
    physical::RouteFacts facts{w,wall,{&job,1},{},{}};
    Congestion failure;
    failure.job=0;
    if(!learned.remember(surface,facts,failure,true)||!learned.rejects(surface,facts,failure))
        throw runtime_error("missing unreachable request");
    wall[mid]=0;
    if(learned.rejects(surface,facts,failure))throw runtime_error("new corridor still blocked by stale proof");
    Step steps[cells];int ends[1]{},stats[4]{};
    if(routeChannels(w,cells,wall.data(),nullptr,0,&job,1,52,45,steps,cells,ends,stats,
            &failure,nullptr,nullptr,nullptr,surface)!=5)throw runtime_error("restored corridor cannot route");
}
void lateDetour(){
    // Only two corridors. The direct route keeps crossing a stationary
    // handoff until the evolving congestion price pays for a 90-tile detour.
    constexpr int w=13,h=49,cells=w*h,top=w+1,bottom=top+45*w,right=top+w-3;
    array<unsigned char,cells> wall;
    wall.fill(1);
    for(int i=top;i<=right;++i)wall[i]=wall[i+bottom-top]=0;
    for(int i=top;i<=bottom;i+=w)wall[i]=wall[i+right-top]=0;
    Request jobs[]={{top+5,1,top+5,1,1,1,-1,0,0},{top,1,right,1,1,1,-1,0,0}};
    Step steps[cells];
    int ends[2]{},stats[4]{};
    Congestion feedback;
    ChannelRules surface(1);
    int rc=routeChannels(w,cells,wall.data(),nullptr,0,jobs,2,52,45,steps,cells,
                         ends,stats,&feedback,nullptr,nullptr,nullptr,surface);
    if(rc!=right-top+92||feedback.rounds<=25||feedback.rounds>52||feedback.excess!=0||
       feedback.forcedResource!=-1||feedback.roundLimited||feedback.workLimited)
        throw runtime_error("repeated conflict hid a reachable detour");
}
void countRoutingWork(){
    array<unsigned char,n> wall{};
    Request job{a,1,b,1,1,1,-1,0,0};
    ChannelMemo memo;
    auto run=[&](){
        int end=0,stats[4]{};
        array<Step,8> steps;
        int rc=routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,1,steps.data(),int(steps.size()),
                             &end,stats,nullptr,nullptr,&memo);
        if(rc!=2)throw runtime_error("short test connection failed");
    };
    run();
    auto first=memo.work.expanded;
    run();
    if(!first||memo.work.logical()!=2*first||memo.work.expanded!=first||memo.work.searches!=1||memo.lookups!=2||memo.reused!=1)
        throw runtime_error("cached connection was charged as a graph search");
}
void channelContext(){
    array<unsigned char,n> wall;
    wall.fill(1);wall[a]=wall[a+4]=0;
    Request job{a,1,a+4,1,1,1,-1,0,0};
    ChannelRules rules;
    ChannelMemo memo;
    auto run=[&](int mode){
        int end=0,stats[4]{};
        Step steps[4];
        return routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,mode,steps,4,&end,stats,
                             nullptr,nullptr,&memo,nullptr,rules);
    };
    if(run(5)!=2||run(1)!=-1)throw runtime_error("stale tunnel after changing endpoint policy");
    if(run(5)!=2)throw runtime_error("valid tunnel lost");
    rules.span[1]=3;
    if(run(5)!=-1)throw runtime_error("stale tunnel after changing underground reach");
}
void localLockChange(){
    array<unsigned char,n> wall{};
    constexpr int offset=3*width+3;
    array<Request,2> jobs{{{a,1,b,1,1,1,-1,0,0},{a+offset,1,b+offset,1,1,1,-1,0,0}}};
    array<int,2> locks{{2*n+a,2*n+a+offset}};
    ChannelMemo memo;
    auto run=[&](){
        int ends[2]{},stats[4]{};
        array<Step,8> steps;
        int rc=routeChannels(width,n,wall.data(),locks.data(),2,jobs.data(),2,4,1,steps.data(),
                             int(steps.size()),ends,stats,nullptr,nullptr,&memo);
        if(rc!=4||ends[0]!=2||ends[1]!=4||steps[3].dir!=jobs[1].end)
            throw runtime_error("stale channel after a local edit");
    };
    run();
    swap(locks[0],locks[1]);run();
    if(memo.reused!=2)throw runtime_error("lock order changed identical occupancy");
    swap(locks[0],locks[1]);
    // Only the second connection can inspect the changed tunnel.
    ++locks[1];run();
    if(memo.reused!=3||memo.work.searches!=3)throw runtime_error("unaffected tunnel lost its route");
    jobs[1].end=2;run();
    if(memo.reused!=4||memo.work.searches!=4)throw runtime_error("terminal direction not in route key");
}
void reopenShortcut(){
    array<unsigned char,n> wall{};
    Request job{a,1,a+4,1,1,1,-1,0,0};
    ChannelMemo memo;
    ChannelRules surface(1);
    auto run=[&](){
        int end=0,stats[4]{};
        Step steps[32];
        return routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,1,steps,32,&end,stats,
                             nullptr,nullptr,&memo,nullptr,surface);
    };
    wall[a+2]=1;
    if(run()<=5)throw runtime_error("missing detour");
    wall[a+2]=0;
    if(run()!=5||memo.reused)throw runtime_error("an unopened alternative kept a stale detour");
}
void limitUnresolvedWork(){
    // Distinct endpoints, overlapping routes. Every first-sweep search
    // crosses its interval, so the sum exceeds four headings per cell
    // times the number of rounds without any duplicate endpoint.
    constexpr int w=160,cells=w*3,rounds=2,count=70;
    array<unsigned char,cells> wall;
    wall.fill(1);
    for(int i=w+1;i<2*w-1;++i)wall[i]=0;
    vector<Request> jobs;
    for(int i=0;i<count;++i)jobs.push_back({w+1+i,1,2*w-2-i,1,1,1,-1,0,0});
    ChannelMemo memo;
    Congestion feedback;
    int stats[4]{};
    int rc=routeChannels(w,cells,wall.data(),nullptr,0,jobs.data(),count,rounds,5+8*5,
                         nullptr,0,nullptr,stats,&feedback,nullptr,&memo,nullptr,ChannelRules(1));
    if(rc!=-2||!feedback.workLimited||feedback.roundLimited||feedback.forcedResource!=-1||
       feedback.rounds!=1||feedback.excess!=(count-1)*(w-2-count)||memo.work.expanded<4*cells*rounds||
       feedback.jobs.size()!=count||feedback.job!=-1)throw runtime_error("lost costly routing conflict");
}
void parallelPolish(){
    // The guide favours a staircase. The tariff pass prefers one
    // bend and must still commit in exactly the original route order.
    constexpr int jobs=24,w=48,cells=w*200;
    vector<unsigned char> wall(cells,1);
    vector<int> guide(4*cells*jobs,10000);
    vector<Request> lines;
    for(int id=0;id<jobs;++id){
        int start=(id*8+2)*w+5;
        for(int y=0;y<=4;++y)for(int x=0;x<=4;++x){
            int cell=start+y*w+x;
            wall[cell]=0;
            if(x==y||x==y+1)for(int h=0;h<4;++h)guide[id*4*cells+cell*4+h]=0;
        }
        lines.push_back({start,1,start+4+4*w,2,1,1,-1,0,0});
    }
    auto run=[&](int workers,bool detour){
        physical::Team team(workers);
        physical::ParallelWork counters;
        physical::ParallelWork::Scope scope(counters,team);
        ChannelRules rules(1);
        rules.quoted=true;rules.reach=1;
        rules.belt[1]=rules.bound[1]=100;
        ChannelMemo memo;
        int stats[4]{},ends[jobs]{};
        vector<Step> steps(cells);
        int size=routeChannels(w,cells,wall.data(),nullptr,0,lines.data(),jobs,4,57,
            steps.data(),cells,ends,stats,nullptr,nullptr,&memo,guide.data(),rules);
        if(size!=9*jobs||(workers>1&&(!counters.committed||!counters.negUsed)))
            throw runtime_error("missing parallel polish work");
        if(detour&&fcc::reuseEnabled()&&
           (counters.reused!=jobs-1||!counters.reusedExpansions||
            counters.reusedExpansions!=memo.work.replayed))
            throw runtime_error("unrelated edits invalidated reverse sweep");
        vector<long long> signature{memo.polished,memo.skipped,memo.work.logical(),memo.work.searches,memo.work.splits};
        signature.insert(signature.end(),ends,ends+jobs);
        for(int i=0;i<size;++i){
            auto s=steps[i];
            signature.insert(signature.end(),{s.cell,s.dir,s.kind,s.level});
        }
        return signature;
    };
    if(run(1,false)!=run(4,false))throw runtime_error("parallel polish changed the serial trace");
    // Force at least two turns even after simplification, so the geometric
    // lower bound does not skip the reverse sweep. Only the final leg can
    // use the old revision shortcut. Every other leg needs a certificate.
    for(auto& line:lines)wall[line.a+4]=wall[line.a+4*w]=1;
    if(run(1,true)!=run(4,true))throw runtime_error("parallel replay changed the serial trace");
}
void negotiationReplay(){
    // One congested corridor per pair. The exact reference includes
    // accumulated prices, order changes, the prefix cache and failure job.
    constexpr int w=128,cells=w*120;
    vector<unsigned char> walls(cells,1);
    vector<Request> requests;
    for(int i=0;i<12;i++){
        int p=(44+2*i)*w+46;
        for(int x=0;x<=20;x++)walls[p+x]=0;
        requests.push_back({p,1,p+20,1,1,1,-1,0,0});
        requests.push_back({p+10,1,p+10,1,1,1,-1,0,0});
    }
    auto run=[&](int workers){
        physical::Team team(workers);
        physical::ParallelWork metrics;
        physical::ParallelWork::Scope scope(metrics,team);
        ChannelRules rules(1);
        rules.reach=40;rules.span[1]=1;
        ChannelMemo memo;
        vector<long long> signature;
        for(int pass=0;pass<2;pass++){
            Congestion feedback;
            int stats[4]{};
            int rc=routeChannels(w,cells,walls.data(),nullptr,0,requests.data(),int(requests.size()),6,5,
                nullptr,0,nullptr,stats,&feedback,nullptr,&memo,nullptr,rules);
            if(rc!=-2||feedback.rounds!=6||!feedback.roundLimited)
                throw runtime_error("negotiation did not reach expected round boundary");
            signature.insert(signature.end(),stats,stats+4);
            signature.insert(signature.end(),{memo.work.logical(),memo.work.searches,memo.work.splits,
                memo.reused,feedback.excess,feedback.job});
            signature.insert(signature.end(),feedback.contention.begin(),feedback.contention.end());
            signature.insert(signature.end(),feedback.resources.begin(),feedback.resources.end());
        }
        if(!metrics.boardHits||(workers>1&&!metrics.negUsed))
            throw runtime_error("missing repeated negotiation");
        return signature;
    };
    if(run(1)!=run(4))throw runtime_error("negotiation changed the serial trace");
}
void terminalMasks(){
    // The ordinary mask has no exits. A final mouth may still occupy the
    // socket itself, or the previous cell with a step onto the socket.
    constexpr int w=132,cells=w*110,count=16;
    vector<unsigned char> walls(cells,1);
    ChannelRules rules(1);
    rules.reach=rules.span[1]=40;
    vector<Request> requests;
    for(int j=0;j<count;j++){
        int p=(46+j)*w+45;
        walls[p]=0;
        if(j%2)walls[p+40]=0;
        requests.push_back({p,1,p+40+j%2,1,1,1,-1,0,0});
    }
    physical::Team team(4);
    physical::ParallelWork metrics;
    physical::ParallelWork::Scope scope(metrics,team);
    int stats[4]{},ends[count]{};
    Step steps[4*count]{};
    int rc=routeChannels(w,cells,walls.data(),nullptr,0,requests.data(),count,4,5,
        steps,4*count,ends,stats,nullptr,nullptr,nullptr,nullptr,rules);
    if(rc!=count*5/2||metrics.boards!=1)throw runtime_error("masked terminal jump lost");
    for(int j=0,i=0;j<count;++j){
        if(steps[i].kind!=1||steps[i+1].kind!=2||steps[i+1].cell!=requests[j].a+40||
           steps[i+1+j%2].cell!=requests[j].b)throw runtime_error("incorrect terminal jump");
        i+=2+j%2;
    }
}
void equalCostTurns(){
    // Start with a valid staircase. With the congestion guide removed,
    // the same nine installed tiles can make the trip in a single bend.
    array<unsigned char,n> wall;
    wall.fill(1);
    array<int,4*n> guide;
    guide.fill(10000);
    for(int i=0;i<=4;++i)for(int j=0;j<=4;++j){
        int at=a+i+j*width;
        wall[at]=0;
        if(i==j||i==j+1)for(int h=0;h<4;++h)guide[at*4+h]=0;
    }
    Request job{a,1,a+4+4*width,2,1,1,-1,0,0};
    ChannelRules rules;
    rules.quoted=true;rules.reach=1;rules.layers=1;
    rules.belt[1]=rules.bound[1]=100;
    int stats[4]{},end=0;
    array<Step,32> steps;
    int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,57,steps.data(),int(steps.size()),
        &end,stats,nullptr,nullptr,nullptr,guide.data(),rules);
    int turns=0;
    for(int i=1;i<size;++i)turns+=steps[i-1].dir!=steps[i].dir;
    if(size!=9||turns!=1)throw runtime_error("equal-price path kept unnecessary turns");
}
void provenMinimum(){
    ChannelRules rules(1);
    rules.quoted=true;rules.span[1]=rules.reach=5;rules.padding=8;
    rules.belt[1]=10;rules.mouth[1]=21;rules.bound[1]=7;
    for(int length:{1,5}){
        array<unsigned char,n> wall;
        wall.fill(1);wall[a]=wall[a+length]=0;
        Request job{a,1,a+length,1,1,1,-1,0,0};
        ChannelMemo memo;
        int stats[4]{},end=0;
        array<Step,16> steps;
        int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,45,steps.data(),int(steps.size()),
            &end,stats,nullptr,nullptr,&memo,nullptr,rules);
        // Two adjacent belts cost 20. Two portals cost 42 for six cells.
        // Both require a real initial search but no second pass.
        if(size!=2||bool(steps[0].kind)!=(length==5)||memo.work.searches!=1||memo.skipped!=1||memo.polished)
            throw runtime_error("minimum-cost path was discarded or needlessly searched twice");
    }
}
void pricedSpans(){
    array<unsigned char,n> wall;
    wall.fill(1);
    for(int i=0;i<=9;++i)wall[a+i]=0;
    ChannelRules rules;
    rules.quoted=true;rules.layers=3;rules.reach=9;
    for(int i=1;i<=3;++i){
        rules.belt[i]=100;
        rules.mouth[i]=i==1?120:800;
        rules.bound[i]=i==1?40:100;
    }
    for(int grade:{1,2}){
        Request job{a,1,a+9,1,grade,3,-1,0,0};
        int stats[4]{},end=0;
        array<Step,20> steps;
        int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,45,steps.data(),int(steps.size()),
            &end,stats,nullptr,nullptr,nullptr,nullptr,rules);
        if(size!=(grade==1?4:10))throw runtime_error("incorrect span/price tradeoff");
        for(int i=0;i<size;++i)
            if(steps[i].level!=grade||bool(steps[i].kind)!=(grade==1))
                throw runtime_error("priced path violated the cut throughput");
    }
}
void manyGrades(){
    array<unsigned char,n> wall;
    wall.fill(1);
    wall[a]=wall[a+5]=0;
    ChannelRules rules(33);
    rules.span.back()=rules.reach=5;
    Request job{a,1,a+5,1,1,rules.layers,-1,0,0};
    int stats[4]{},end=0;
    array<Step,8> steps;
    int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,4,45,steps.data(),int(steps.size()),
        &end,stats,nullptr,nullptr,nullptr,nullptr,rules);
    if(size!=2||steps[0].level!=rules.layers||steps[1].level!=rules.layers)
        throw runtime_error("did not route through the last available underground layer");
}
void facilityExchange(bool priced){
    // The direct route is individually optimal. An optional detour frees
    // the only shared pole position. Quoting it must not mutate the parent.
    array<unsigned char,n> wall;
    wall.fill(1);
    for(int y=-2;y<=2;++y)for(int x=0;x<=6;++x)wall[a+x+y*width]=0;
    Request job{a,1,a+6,1,1,1,-1,0,0};
    ChannelRules rules;
    rules.quoted=priced;rules.reach=1;rules.layers=1;
    rules.belt[1]=rules.bound[1]=100;
    int quotes=0;
    QuoteRoutes assess=[&](const auto& paths,const auto&,int id){
        ChannelQuote result;
        if(id<0)result.pressure={{{a+3,12}}};
        else{
            ++quotes;
            auto& path=paths.at(0).tiles;
            if(path.size()<=7||id!=0)throw runtime_error("higher leg cost was not evaluated");
            for(auto step:path)if(step.cell==a+3)throw runtime_error("critical site still occupied");
        }
        return result;
    };
    int stats[4]{},end=0;
    array<Step,64> steps;
    ChannelWork work;
    int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,5,45,steps.data(),int(steps.size()),
        &end,stats,nullptr,nullptr,nullptr,nullptr,rules,nullptr,{},nullptr,&work,assess);
    if(size!=7||end!=size||quotes!=1||!work.serviceSearches)throw runtime_error("lost optional facility bid");
    for(int i=0;i<size;++i)if(steps[i].cell!=a+i)throw runtime_error("changed incumbent while pricing facilities");
}
void jointServiceExchange(bool blocked){
    array<unsigned char,n> wall;
    wall.fill(1);
    array<Request,2> jobs;
    for(int j=0;j<2;++j){
        int x=a+4*j*width;
        for(int i=0;i<=6;++i){
            wall[x+i]=0;
            if(!blocked||!j)wall[x+i+width]=0;
        }
        jobs[j]={x,1,x+6,1,1,1,-1,0,0};
    }
    ChannelRules rules;rules.reach=1;rules.layers=1;
    ChannelWork work;
    int bids=0;
    ChannelRelease opening{{0,1},{a+3,a+4*width+3}};
    QuoteRoutes assess=[&](const auto& paths,const auto&,int key){
        ChannelQuote q;
        if(key<0){q.pressure.resize(2);q.releases.push_back(opening);}
        else{
            ++bids;
            if(key!=2||work.active!=opening)throw runtime_error("missing joint certificate");
            for(auto& path:paths)for(auto step:path.tiles)for(int cell:opening.cells)
                if(step.cell==cell)throw runtime_error("incomplete release quoted");
        }
        return q;
    };
    int stats[4]{},ends[2]{};
    array<Step,64> steps;
    int size=routeChannels(width,n,wall.data(),nullptr,0,jobs.data(),2,5,45,steps.data(),int(steps.size()),
        ends,stats,nullptr,nullptr,nullptr,nullptr,rules,nullptr,{},nullptr,&work,assess);
    if(size!=14||ends[0]!=7||ends[1]!=14||bids!=int(!blocked)||!work.active.jobs.empty()||
       work.groups!=1||work.jointSearches<2)throw runtime_error("joint negotiation changed the parent");
    for(int i=0;i<size;++i)if(steps[i].cell!=jobs[i/7].a+i%7)throw runtime_error("partial reroute leaked");
}
void jointPassage(bool allow){
    // A single producer faces away from the sink. A straight pipe cuts
    // the entire direct corridor. Only the intervening tile can be freed.
    array<unsigned char,n> wall;
    wall.fill(1);
    for(int y=-2;y<=2;++y)for(int x=-2;x<=8;++x)wall[a+x+y*width]=0;
    for(int y=-1;y<=1;++y)wall[a+3+y*width]=1;
    Request job{a,3,a+6,1,1,1,-1,0,0};
    RouteAccess access{{a+3},{1}};
    ChannelRules rules;
    rules.quoted=true;rules.reach=1;rules.layers=1;rules.padding=12;
    rules.belt[1]=rules.bound[1]=100;
    RouteExchange exchange;
    auto quote=[&](const auto& paths,const auto&,int leg){
        ChannelQuote result;
        result.bill=int(paths.at(0).tiles.size());result.legs.push_back(result.bill);
        result.work=result.bill+(!allow&&leg>=0?100:0);
        return result;
    };
    int stats[4]{},end=0;
    array<Step,64> steps;
    int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,5,45,steps.data(),int(steps.size()),
        &end,stats,nullptr,nullptr,nullptr,nullptr,rules,&exchange,quote,&access);
    if(size<7||size!=end||exchange.probes!=1||exchange.accepted!=int(allow)||(size==7)!=allow)
        throw runtime_error("joint crossing must use the installed quote");
    for(int i=0;i<size;++i)if(allow?(steps[i].cell!=a+i||steps[i].dir!=1):steps[i].cell==a+3)
        throw runtime_error("pipe or source orientation leaked across proposals");
    struct AuditFailure : logic_error {AuditFailure():logic_error("installation audit"){}};
    try{
        auto fail=[](const auto&,const auto&,int)->ChannelQuote{throw AuditFailure{};};
        routeChannels(width,n,wall.data(),nullptr,0,&job,1,5,45,steps.data(),int(steps.size()),
                      &end,stats,nullptr,nullptr,nullptr,nullptr,rules,&exchange,fail,&access);
    }catch(const AuditFailure&){return;}
    throw runtime_error("channel solver obscured an installation error");
}
}
int main(){
    try{
        cancelledRouting();
        channelContext();
        prefixResources();
        check({a,b},0,0,0,0);
        mandatoryEndpoints();
        collectiveCut();
        stackedCrossings();
        mandatoryInterior();
        disconnectedProof();
        lateDetour();
        countRoutingWork();
        localLockChange();
        reopenShortcut();
        epochPrices();
        limitUnresolvedWork();
        equalCostTurns();
        parallelPolish();
        negotiationReplay();
        terminalMasks();
        provenMinimum();
        pricedSpans();
        manyGrades();
        routingDepth(2,4,8,true);
        routingDepth(4,4,4,false);
        routingDepth(4,52,52,false,true);
        routingDepth(2,52,104,true,true);
        jointPassage(true);jointPassage(false);
        facilityExchange(true);facilityExchange(false);
        jointServiceExchange(false);jointServiceExchange(true);
        check({a,a},1,1,1,2);
        check({a,a,a,a},3,1,3,4);
        check({a,a,b,b},2,2,1,4);
        check({a},1,1,1,1,{{a-1,1,2,1,0,true}});
        check({},1,1,1,0,{}, {n+a,n+a});
        check({},1,1,1,0,{{a-width,2,2,1,1,true}},{n+a});
        check({b},1,1,1,0,{{a-1,1,2,1,0,true},{a-width,2,2,1,0,true}});
    }catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
}
