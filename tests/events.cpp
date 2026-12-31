#include "assessment/events.hpp"
#include "assessment/timing.hpp"
#include "assessment/components.hpp"
#include "assessment/delivery_order.hpp"
#include "routing/directed_supply.hpp"
#include <iostream>

namespace {
using namespace fcc;
using namespace fcc::assessment;
void check(bool ok,const char* message){if(!ok)throw runtime_error(message);}
// Audit a cumulative frame from the empty state. Ingredients leave
// inventory at launch and products enter it at completion, even if a
// window cuts through a job or a hand is blocked partway through a load.
void ledger(const timing::Plant& p,const timing::Frame& f){
    map<string,double> net=f.supplied;
    for(size_t i=0;i<p.tasks.size();++i){
        double busy=f.started[i]-f.finished[i];
        check(busy==0||busy==1,"a machine has overlapping production");
        for(auto& [key,q]:p.tasks[i].inputs)net[key]-=q*f.started[i];
        for(auto& [key,q]:p.tasks[i].outputs)net[key]+=q*f.finished[i];
    }
    for(auto* counts:{&f.delivered,&f.in_hand,&f.in_machine,&f.stored,&f.on_belt})
        for(auto& [key,q]:*counts){
            check(q>=-1.e-8,"negative physical inventory");
            net[key]-=q;
        }
    for(auto& [_,q]:net)check(abs(q)<1.e-8,"material conservation violated");
}
void beltService(){
    // Independent grid check of the polar velocity envelope. Every
    // extremum occurs on this grid for integral contact offsets.
    for(int dx=-3;dx<=3;++dx)for(int dy=-3;dy<=3;++dy)if(dx||dy){
        double angular=0,radial=0;
        for(int i=-5;i<=5;++i)for(int j=-5;j<=5;++j){
            double x=dx+i*.1,y=dy+j*.1,r=hypot(x,y);
            angular=max(angular,abs(y)/(r*r*2*acos(-1.)));
            radial=max(radial,abs(x)/r);
        }
        auto demand=transfer::Tracking::tile(dx,dy,.08);
        check(abs(demand.rotation-.08*angular)<1.e-10&&abs(demand.extension-.08*radial)<1.e-10,
              "tracking bound changed with pickup orientation");
    }
    transfer::Belt one{7.5},two{15,1,true},stacks{30,4};
    check(one.wait(1)==0&&one.wait(3)==16./60&&two.wait(3)==12./60,
          "belt stack clearances lost the contact's lane assignment");
    check(abs(one.throughput(3,60./72)-180./88)<1.e-10&&
          abs(one.throughput(1,60./72)-60./72)<1.e-10,"service capacity and physical stroke disagree");
    check(stacks.wait(4)==0&&stacks.wait(12)==16./60&&
          transfer::Belt{0}.throughput(3,1)==0,"stacking or a saturated inlet was ignored");
    check(transfer::Belt{11}.wait(3)==11./60,"rounded each clearance separately");
}
void passageTimers(){
    for(bool outlet:{false,true})for(double delay:{.25,.25+1.e-11,.4}){
        timing::Plant p;
        p.stores.push_back({"x",4});
        int a=p.add("x",-1,0,2,4);
        p.stops[a].put.push_back({-1,2});
        p.stops[a].take.emplace_back(-1,2,delay).store=0;
        if(outlet){
            int b=p.add("x",a,0,2,4);
            p.stops[b].take.push_back({-1,2});
        }
        // The second packet arrives at 1.0. Only a ready arm can intercept
        // it. A bypass needs two arrivals and one drop. A blocked packet
        // must wake again even when the deadline is less than 1e-8 away.
        bool bypass=outlet&&delay>.25;
        auto trace=p.run({{1.45,1}},bypass?3:10);
        check(!trace.truncated,"an empty belt woke up for an arm that had missed its packet");
        auto& f=trace.samples.back();
        ledger(p,f);
        check(f.stored.at("x")==1+(!bypass&&.5+3*delay<=1.45)&&f.delivered["x"]==int(bypass),
              "a contact moved before it was ready or lost its pending pickup");
        if(!outlet)check(f.stored.at("x")+f.in_hand.at("x")==2,"lost a blocked pickup timer");
    }
    for(bool clocked:{false,true}){
        timing::Plant p;
        p.tasks={{1,.5,{},{{"x",1}},clocked}};
        auto& s=p.stops[p.add("x",-1,0,2,2)];
        s.put.push_back({0,1,.1});
        s.take.push_back({-1,1});
        auto trace=p.run({{1.5,1}},3);
        check(!trace.truncated&&trace.samples.back().started[0]==(clocked?1:2),
              "an immediate restart used a second timer or bypassed the machine clock");
    }
    for(bool outlet:{false,true}){
        timing::Plant p;
        p.tasks={{.125,8,{},{{"x",1}},false}};
        auto& s=p.stops[p.add("x",-1,0,8,8)];
        s.put.push_back({0,8,.01});
        s.take.push_back({-1,8});
        (outlet?s.take:s.put).front().secondsPerUnit=1;
        auto trace=p.run({{4,1},{8,1}},512);
        check(!trace.truncated,"metered contact loop");
        for(auto& f:trace.samples)ledger(p,f);
        auto& a=trace.samples.front();
        auto& b=trace.samples.back();
        check(a.delivered.at("x")==4&&b.delivered.at("x")==8,
              "metered flow ignored its clock or lost service");
        check((b.withdrawn[0][0]>8)==outlet,"outlet pacing leaked upstream to the deposit");
    }
    // One ingress and one arrival per quarter-second. The same stop
    // repeatedly discovers a later residence deadline, then an earlier
    // inlet pulse. A superseded deadline is not another transfer.
    for(int ticks:{1,2,3})for(bool delayed:{false,true}){
        timing::Plant p;
        auto& s=p.stops[p.add("x",-1,0,4,8)];
        s.put.push_back({-1,4,delayed?.125:0.});
        s.take.push_back({-1,4});
        s.access=ticks/4.;
        // 20 inlet pulses. Only positive flight has a separate arrival,
        // with the last item still in transit at the measurement boundary.
        size_t budget=delayed?39:20;
        auto run=p.run({{5,1}},budget);
        check(!run.truncated&&run.events==budget,"superseded retries consumed physical events");
        auto& f=run.samples.front();
        ledger(p,f);
        check(f.supplied.at("x")==20&&f.delivered.at("x")==20-ticks-delayed&&f.on_belt.at("x")==ticks+delayed,
              "residence time or an actual arrival was cancelled");
        check(p.run({{5,1}},budget-1).truncated,"temporal budget was enlarged");
    }
}
void passageCuts(){
    // A slow approach may precede a faster deposit, or a faster lane
    // may split into branches with independent service constraints.
    for(int stacks:{1,2,4})for(int n:{1,2,3}){
        double r=n*stacks;
        auto sample=[](const timing::Plant& p){
            auto run=p.run({{60,1},{80,1}},20000);
            check(!run.truncated,"passage comparison was censored");
            for(auto& f:run.samples)ledger(p,f);
            return run.samples.back().delivered.at("x")-run.samples.front().delivered.at("x");
        };
        timing::Plant p;
        auto add=[&](int from,double service){
            int id=p.add("x",from,from<0?0:.25,service,12*stacks);
            p.stops[id].layers=stacks;
            return id;
        };
        int root=add(-1,3*r),slow=add(root,r),tap=add(slow,3*r);
        p.stops[root].put.push_back({-1,3*r});
        p.stops[tap].take.push_back({-1,3*r});
        check(sample(p)==20*r,"fast endpoints bypassed a slow passage");
        p.stops[tap].put.push_back({-1,2*r});
        check(sample(p)==60*r,"the incoming cut also constrained a downstream deposit");
        p.stops[tap].put.clear();
        int other=add(add(root,2*r),3*r);
        p.stops[other].take.push_back({-1,2*r});
        check(sample(p)==60*r,"a busy branch blocked an available sibling");
        p.stops[slow].capacity=3*r;
        p.stops[root].capacity=2*r;
        check(sample(p)==40*r,"independent outgoing clocks bypassed the common trunk");
    }
}
void joinedPassages(){
    // The first packet takes the short leg. The long leg is the primary
    // parent at the merge, so following only that parent gives a wrong ETA.
    physical::DirectedSupply g;
    int root=g.add(-1,10,4,0),fast=g.add(root,11,2,.25),slow=g.add(root,12,2,1);
    int join=g.add(slow,13,2,2),tail=g.add(join,14,2,2.5);
    g.join(join,fast,.25,2);
    g.stops[join].service=4;
    g.deposits={{root,0,20,4}};g.draws={{tail,1,21,4}};
    check(g.travel(root,tail)==1&&g.travel(fast,slow)<0&&g.travel(join,fast)<0&&
          g.outstanding({20},{21})==10,"shortest flight or longest credit window lost at merge");
    vector<double> work;
    check(g.unmet(1,-1,work)==2,"two legs paid for a shared tail twice");
    g.stops[tail].capacity=g.stops[tail].service=4;
    g.stops[join].service=3;
    check(g.unmet(1,-1,work)==1,"merge service counted per parent");
    g.stops[join].service=4;
    check(g.unmet(1,-1,work)==0,"one inlet of a feasible merge was discarded");

    timing::Plant p;
    int source=p.add("x",-1,0,4,2);
    int a=p.add("x",source,.25,2,2),b=p.add("x",source,1,2,2);
    int hub=p.add("x",b,1,4,8),end=p.add("x",hub,.5,2,4);
    p.join(hub,a,.25);
    p.stops[source].put.push_back({-1,4});
    p.stops[end].take.push_back({-1,2});
    auto trace=p.run({{1,1},{1.25,1},{16,1},{24,1},{48,0}},1024);
    check(!trace.truncated,"diamond did not settle");
    for(auto& frame:trace.samples)ledger(p,frame);
    auto& f=trace.samples;
    check(f[0].supplied.at("x")==4&&f[0].on_belt.at("x")==4&&f[0].delivered.empty()&&
          f[1].first.at("x")==1.25&&p.forecast().at("first_seconds").at("x")==1.25,
          "first packet bypassed transit or missed the short leg");
    check(f[3].delivered.at("x")-f[2].delivered.at("x")==16&&
          f[4].delivered==f[3].supplied&&f[4].on_belt.at("x")==0,"shared tail lost stock or exceeded service");

    // Each parent has a real intermittent pickup. A full local input bin
    // leaves the next packet available to the merge, even with a hand here.
    for(int primary:{0,1}){
        timing::Plant two;
        for(int i:{0,1}){
            two.tasks.push_back({.25,4,{},{{"x",1}}});
            int id=two.add("x",-1,0,4,2);
            two.stops[id].put.push_back({i,4,.0625});
            two.stops[id].take.push_back({i+2,.25,.125});
        }
        for(int i=0;i<2;++i)two.tasks.push_back({4,.25,{{"x",1}},{}});
        int outlet=two.add("x",primary,0,1,1);
        two.join(outlet,1-primary,0);
        two.stops[outlet].take.push_back({-1,1});
        auto log=two.run({{16,1},{48,1}},2048);
        check(!log.truncated,"symmetric merge did not settle");
        for(auto& frame:log.samples)ledger(two,frame);
        auto& x=log.samples.front();auto& y=log.samples.back();
        check(y.delivered.at("x")-x.delivered.at("x")==32,"ready inlets left the common outlet idle");
        for(int i:{0,1}){
            double local=y.taken[i+2].at("x")-x.taken[i+2].at("x");
            double sent=y.withdrawn[i][0]-x.withdrawn[i][0]-local;
            // Half of 32, allowing two parent slots, one loading hand,
            // one outlet slot and a single alternating turn at the boundary.
            check(local==8&&abs(sent-16)<=5,"a ready parent starved behind a lower stop id");
        }
    }
}
void localSpace(){
    for(int h:{1,2,4}){
        timing::Plant p;
        p.tasks={{1,1,{},{{"x",double(h)}}}};
        int a=p.add("x",-1,0,h,4*h),b=p.add("x",a,4,h,4*h);
        for(auto& s:p.stops){s.layers=h;s.access=4;}
        p.stops[a].put.push_back({-1,double(h)});
        p.stops[b].put.push_back({0,double(h),.25,h});
        p.stops[b].take.push_back({-1,double(h)});
        auto run=p.run({{40,1},{80,1},{110,0}},2000);
        check(!run.truncated,"simultaneous merge did not settle");
        for(auto& f:run.samples)ledger(p,f);
        auto& x=run.samples[0];auto& y=run.samples[1];auto& z=run.samples[2];
        check(y.supplied.at("x")-x.supplied.at("x")==40*h&&x.finished==y.finished,
              "a waiting deposit displaced upstream traffic on a full lane");
        check(z.finished[0]>y.finished[0],"a free lane did not accept the blocked hand");

        auto& tap=p.stops[b];
        tap.take.clear();
        for(int n:{1,3,13}){
            tap.transit=4*n;
            tap.slots=4*n*h;
            auto hold=p.run({{100,0}},1000);
            check(!hold.truncated,"blocked deposit did not settle");
            auto& f=hold.samples.front();
            ledger(p,f);
            check(f.on_belt.at("x")==4*h&&f.in_hand.at("x")==h,
                  "an arm reached into unused upstream storage");
        }
    }
}
void unloadBatch(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"x",3}}}};
    int s=p.add("x",-1,0,7.5,1);
    auto& tap=p.stops[s].put.emplace_back(0,3,.6,3);
    tap.contact={7.5};
    p.stops[s].take.push_back({-1,3});
    auto trace=p.run({{1.59,1},{1.6,1},{1.74,1},{1.87,1},{3.06,1},{3.07,1}},200);
    check(!trace.truncated&&trace.samples.size()==6,"unload model did not settle");
    double expected[]{0,1,2,3,3,4};
    for(int i=0;i<6;++i)check(trace.samples[i].delivered["x"]==expected[i],
                              "unloaded early or charged a round trip per item");
    // The saturated stream is periodic. Count complete periods, not a rounded rate.
    auto cap=tap.contact.throughput(3,1./(2*tap.delay));
    auto pair=p.run({{30,1},{30+300/cap,1}},20000);
    check(!pair.truncated&&pair.samples.back().delivered.at("x")-pair.samples.front().delivered.at("x")==300,
          "static and event hand capacity disagree");
    // A stack is a single transfer at a single position. The second stack
    // cannot land until the belt advances, even when the hand is full.
    p.tasks[0].outputs["x"]=6;
    p.stops[s].layers=3;p.stops[s].slots=3;p.stops[s].capacity=22.5;
    tap.contact={22.5,3};tap.hand=6;tap.full=true;
    auto stacks=p.run({{1.6,1},{1.73,1},{1.74,1}},200);
    check(stacks.samples[0].delivered.at("x")==3&&stacks.samples[1].delivered.at("x")==3&&
          stacks.samples[2].delivered.at("x")==6,"stack height was treated as a whole hand");
    p.tasks[0].outputs["x"]=2;
    auto partial=p.run({{3.59,1},{3.61,1}},200);
    check(partial.samples[0].delivered.empty()&&partial.samples[1].delivered.at("x")==3,
          "a full-hand inserter dispatched an incomplete load");
    auto accumulating=p.run({{1.1,1},{2.1,1},{3.1,1}},200);
    for(int i=0;i<3;++i){
        auto& f=accumulating.samples[i];
        ledger(p,f);
        check(f.in_hand.at("x")==2*(i+1)&&f.in_machine.at("x")==0,
              "completed lots did not accumulate in the waiting hand");
    }
}
void sparsePickup(){
    // The belt can never contain a complete hand. A full-hand inserter
    // still collects the arrivals and leaves only after the last stack.
    for(int h:{1,3}){
        timing::Plant p;
        p.tasks={{.5,2,{{"x",double(3*h)}},{}}};
        int s=p.add("x",-1,0,10*h,h);
        auto& feed=p.stops[s];feed.layers=h;
        feed.put.emplace_back(-1,h);
        auto& arm=feed.take.emplace_back(0,1,.25,3*h);
        arm.full=true;arm.contact={feed.capacity,h};
        auto trace=p.run({{1.1,1},{2.1,1},{3.1,1},{3.26,1},{6.26,1}},500);
        check(!trace.truncated,"full-hand pickup stalled");
        for(auto& f:trace.samples)ledger(p,f);
        for(int i=0;i<3;++i){
            auto& f=trace.samples[i];
            check(f.in_hand.at("x")==h*(i+1)&&f.on_belt.at("x")==0&&f.started[0]==0,
                  "sparse arrivals bypassed the waiting pickup or left without a full batch");
        }
        check(trace.samples[3].started[0]==1&&trace.samples[4].started[0]==2,
              "the hand did not resume after sparse arrivals");
    }
}
void serviceFamily(){
    // Keep the source saturated. Across whole periods the dynamic service
    // must equal its static value, also when stacks need fractional ticks.
    for(int height:{1,2,4})for(int stacks:{1,2,3,4})for(double speed:{7.5,11.,22.5})
        for(int ticks:{10,35}){
            int n=height*stacks;
            timing::Plant p;
            p.tasks={{.1,10,{},{{"x",double(n)}}}};
            int id=p.add("x",-1,0,speed*height,4*height);
            auto& s=p.stops[id];
            s.layers=height;
            s.access=4/speed;
            auto& hand=s.put.emplace_back(0,1,ticks/60.,n);
            hand.contact={s.capacity,height};
            s.take.push_back({-1,1});
            auto rate=hand.contact.throughput(n,30./ticks);
            auto period=n/rate;
            auto trace=p.run({{10.01,1},{10.01+20*period,1}},10000);
            check(!trace.truncated,"unfinished periodic service");
            for(auto& f:trace.samples)ledger(p,f);
            check(trace.samples.back().delivered.at("x")-trace.samples[0].delivered.at("x")==20*n,
                  "batch service changed with pickup size, layer count or belt speed");
            for(bool both:{false,true}){
                timing::Plant inlet;
                inlet.tasks={{.1,10,{{"x",double(n)}},{}}};
                auto intake=inlet.add("x",-1,0,speed*height,16*height);
                auto& tap=inlet.stops[intake];
                tap.layers=height;
                tap.put.push_back({-1,tap.capacity});
                auto& arm=tap.take.emplace_back(0,1,ticks/60.,n);
                arm.contact={tap.capacity,height,both};
                arm.full=true;
                double span=n/arm.contact.throughput(n,30./ticks);
                auto stream=inlet.run({{10.01,1},{10.01+20*span,1}},10000);
                check(!stream.truncated,"unfinished inlet service");
                for(auto& f:stream.samples)ledger(inlet,f);
                check(stream.samples[1].taken[0].at("x")-stream.samples[0].taken[0].at("x")==20*n,
                      "saturated pickup service disagrees with static capacity");
            }
        }
}
void blockedHand(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"x",3}}},{.5,2,{{"x",1},{"y",1}},{{"part",1}}}};
    int x=p.add("x",-1,0,6,1);
    p.stops[x].put.emplace_back(0,3,.5,3).contact={6};
    p.stops[x].take.emplace_back(1,2,.25,1).contact={6};
    int y=p.add("y",-1,0,6,1);
    p.stops[y].put.push_back({-1,2});
    p.stops[y].take.push_back({1,2});
    int end=p.add("part",-1,0,2,2);
    p.stops[end].put.push_back({1,2});
    p.stops[end].take.push_back({-1,2});
    auto t=p.run({{6,0},{9,0},{15,1}},2000);
    check(!t.truncated,"blocked hand did not settle");
    for(auto& f:t.samples)ledger(p,f);
    auto& a=t.samples[0];auto& b=t.samples[1];
    check(a.on_belt.at("x")==1&&a.in_hand.at("x")==3&&a.in_hand==b.in_hand&&
          a.finished==b.finished&&b.finished[1]==0,"blocked output released a load or fetched another one");
    check(t.samples[2].finished[0]>b.finished[0]&&t.samples[2].delivered.at("part")>0,
          "a blocked hand failed to resume");
}
void movingPickup(){
    timing::Plant p;
    p.tasks={{1,1,{{"x",1}},{{"part",1}}}};
    auto source=p.add("x",-1,0,10,1);
    p.stops[source].put.push_back({-1,3});
    int tap=p.add("x",source,1,10,15),end=p.add("x",tap,2,10,15);
    p.stops[tap].access=.5;
    p.stops[end].take.push_back({-1,2});
    auto& hand=p.stops[tap].take.emplace_back(0,1,.7,3);
    hand.contact={10,1,true};
    p.meters.push_back({1,1,1000,10});
    hand.pulse={0};
    // A return at 4/3 + 1.4 sees the fourth and fifth packets. The
    // second and third have already left this tile, not the whole path.
    auto t=p.run({{2.74,1},{2.94,1},{3,1},{4,1},{20,1},{30,0}},2000);
    check(!t.truncated&&t.samples[0].taken[0].at("x")==2&&t.samples[1].taken[0].at("x")==3,
          "an arm returning during a tile crossing could not pick up its reachable batch");
    check(t.samples[0].in_hand.at("x")==1&&t.samples[1].in_hand.at("x")==2,
          "a reservation was reported as a physical pickup");
    check(t.samples[0].credits[0]==1&&t.samples[1].credits[0]==2&&t.samples[2].credits[0]==3,
          "the meter charged a reserved stack before pickup");
    check(abs(t.samples[3].first.at("x")-(3+2./3))<1.e-9,"counted pickup travel twice");
    for(auto& f:t.samples)ledger(p,f);

    timing::Plant mixed;
    mixed.tasks={{1,1,{{"a",1},{"b",1}},{{"end",1}}}};
    for(auto k:{"a","b"}){
        int inlet=mixed.add(k,-1,0,10,1);
        mixed.stops[inlet].put.push_back({-1,10});
        mixed.stops[inlet].take.push_back({0,1,.5,1,7});
    }
    auto log=mixed.run({{1,1},{2,1}},200);
    auto& before=log.samples[0].taken[0];auto& after=log.samples[1].taken[0];
    check(before["a"]+before["b"]==1&&after["a"]==1&&after["b"]==1,
          "two materials received two simultaneous swings or one was starved");
}
void sharedHands(){
    // All contacts stay eligible. One common actuator can complete
    // exactly one pickup per second regardless of how many ports use it.
    for(int n=2;n<=6;++n){
        timing::Plant p;
        for(int i=0;i<n;++i){
            string key="m"+to_string(i);
            p.tasks.push_back({.5,2,{{key,1}},{}});
            int id=p.add(key,-1,0,10,2);
            p.stops[id].put.push_back({-1,10});
            p.stops[id].take.emplace_back(i,1,.5,1,7);
        }
        auto trace=p.run({{double(5*n),1}},2000);
        check(!trace.truncated,"shared pickup did not settle");
        auto& f=trace.samples[0];
        ledger(p,f);
        for(int i=0;i<n;++i)check(f.taken[i].at("m"+to_string(i))==5,
                                    "eligible contact starved or hand overlapping");
        for(auto order:{timing::Arbitration::First,timing::Arbitration::Last}){
            auto biased=p.run({{double(5*n),1}},2000,{}, {},nullptr,nullptr,{},order);
            check(!biased.truncated,"priority probe truncated");
            auto& last=biased.samples.back();
            ledger(p,last);
            int preferred=order==timing::Arbitration::First?0:n-1;
            check(last.taken[preferred].at("m"+to_string(preferred))>5,"priority silently assumed fairness");
        }
    }
}
void staging(){
    // Two physical mouths, one two-item chest, one inner hand per
    // second. Count the stock before and after external supply stops.
    timing::Plant p;
    p.tasks={{.5,1,{{"x",1}},{{"part",1}}}};
    p.stores.push_back({"x",2});
    for(int arm:{2,3}){
        int id=p.add("x",-1,0,10,1);
        p.stops[id].put.push_back({-1,1});
        p.stops[id].take.emplace_back(-1,1,.1,1,arm).store=0;
    }
    int link=p.add("x",-1,0,1,0);
    p.stops[link].direct=true;
    p.stops[link].put.emplace_back(-1,2).store=0;
    p.stops[link].take.push_back({0,2,.5,1,4});
    int out=p.add("part",-1,0,2,1);
    p.stops[out].put.push_back({0,1});
    p.stops[out].take.push_back({-1,1});
    auto trace=p.run({{1,1},{1.2,1},{2.1,1},{8,1},{30,0}},2000);
    check(!trace.truncated&&trace.samples.size()==5,"staging path stalled");
    auto& early=trace.samples[1];
    check(early.stored["x"]==1&&early.in_hand["x"]==1&&early.started[0]==0,
          "staged arrivals bypassed the common hand");
    auto& peak=trace.samples[3];
    check(peak.finished[0]==6&&peak.on_belt["x"]>0,"an extra mouth bypassed the relay bottleneck");
    auto& last=trace.samples.back();
    check(last.supplied.at("x")==last.finished[0]&&last.delivered.at("part")==last.finished[0]&&
          !last.delivered.contains("x"),"the chest created a source, a sink or a deadlock");
    for(auto& f:trace.samples)
        check(f.stored["x"]<=2&&f.supplied["x"]==f.stored["x"]+f.on_belt["x"]+
              f.in_machine["x"]+f.in_hand["x"]+f.started[0],"unaccounted staged material");
    auto forecast=p.forecast().at("first_seconds");
    check(forecast.size()==1&&abs(forecast.at("part").get<double>()-last.first.at("part"))<1.e-8,
          "first wave missed the intermediate arm");
}
void signalTicks(){
    timing::Plant p;
    p.tasks={{1,1,{{"x",1}},{{"part",1}}}};
    p.meters.push_back({1,2,3,4});
    // Three arrivals would reset the account if examined alone. In
    // the same tick one pickup is debited, so 3 - 2 = 1 must survive.
    for(int i=0;i<3;++i){
        int id=p.add("x",-1,0,5,1);
        auto& s=p.stops[id];
        s.put.push_back({-1,1});
        s.readers={0};
        if(i==0)s.take.emplace_back(0,1,.3,1,i).debit=0;
        else s.take.push_back({-1,1});
    }
    auto sum=p.run({{1+1./60,1},{1+2./60,1}},200);
    check(sum.samples.at(0).credits.at(0)==0&&sum.samples.at(1).credits.at(0)==1,
          "same-tick arrival and pickup pulses did not reach the decider together");
    check(sum.samples[1].arrivals.at(0)==3&&sum.samples[1].pickups.at(0)==1,
          "account balance was used as absolute service");
    // A stock level goes straight to the decider, one stage shorter
    // than a pulse. A passing unit that exits this tick is not stock.
    int tile=p.add("y",-1,0,5,1);
    p.stops[tile].put.push_back({-1,.5});
    p.stops[tile].stock={0};
    p.meters[0].watermark=1;
    auto high=p.run({{2,1},{2+1./60,1},{2+2./60,1}},200);
    check(high.samples[0].credits[0]==1&&high.samples[1].credits[0]==0&&high.samples[2].credits[0]==0,
          "the stock sensor ignored the logic stage or did not hold the gate reset");
    p.stops[tile].take.push_back({-1,.5});
    auto passing=p.run({{2+2./60,1}},200);
    check(passing.samples[0].credits[0]==2,"a transient level reset a same-tick balance");
}
void outletClosure(){
    timing::Plant p;
    for(auto key:{"a","b"}){
        int stop=p.add(key,-1,0,5,2);
        p.stops[stop].put.push_back({-1,1});
        p.stops[stop].take.push_back({-1,1});
    }
    vector<pair<double,double>> phases{{5,1},{11,1},{18,1}};
    auto base=p.run(phases,200);
    auto open=p.run(phases,200,{},{{},{},{}});
    check(!open.truncated&&base.samples==open.samples&&base.events==open.events,
          "observing outlets changed event order or work");
    auto shut=p.run(phases,200,{},{{},{"a"},{}});
    check(!shut.truncated&&shut.samples.size()==3&&shut.service.size()==3,"incomplete outlet experiment");
    for(auto& f:shut.samples)ledger(p,f);
    auto& hold=shut.samples[1];
    check(hold.delivered["a"]==shut.samples[0].delivered["a"]&&hold.on_belt["a"]==2&&
          hold.delivered["b"]==base.samples[1].delivered["b"]&&shut.service[1].at("a").gap==6,
          "closed outlet lost stock, accepted goods or stopped its independent peer");
    check(shut.service.back().at("a").first==11&&shut.samples.back().delivered["a"]>hold.delivered["a"],
          "opening the outlet did not release its waiting inventory");
    auto shortRun=p.run(phases,1,{},{{},{"a"},{}});
    check(shortRun.truncated&&shortRun.service.empty()&&shortRun.samples.empty()&&shortRun.events==1,
          "an incomplete measurement was reported as a delivery");
}
void adjacentWindows(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"x",1}}}};
    int stop=p.add("x",-1,0,5,1);
    auto& arm=p.stops[stop].put.emplace_back(0,1,.5,2);
    arm.full=true;arm.contact={5};
    p.stops[stop].take.push_back({-1,1});
    auto counts=p.run({{3,1},{4,1}},1000);
    auto paired=p.run({{2,1},{3,1},{4,1}},1000);
    check(counts.events==paired.events&&counts.samples.back().delivered==paired.samples.back().delivered,
          "reading the earlier window rescheduled events");
    auto row=p.evaluate({3,1}).at("nominal");
    auto& x=row.at("deliveries").at("x");
    check(row.at("minimum_fulfillment")==0&&x.at("window_delivered")==0&&
          x.at("unshipped_change")==1&&x.at("hand_change")==2&&x.at("machine_change")==-1&&
          row.at("adjacent").at("persistent_service")==1&&row.at("adjacent").at("status")=="window_shift"&&row.at("adjacent").at("minimum_fulfillment")==1,
          "a closing inventory was counted as a sale, or an adjacent delivery was missed");
    check(!p.evaluate({1,3}).at("nominal").contains("adjacent"),"invented a preceding full window");
    arm.hand=1;arm.delay=1;
    check(p.evaluate({20,6}).at("nominal").at("adjacent").at("status")=="below_both",
          "repeated underdelivery was hidden by a window edge");
    arm.delay=.25;
    check(p.evaluate({20,6}).at("nominal").at("adjacent").at("status")=="balanced",
          "constant output with closed inventory was not identified");
}
void deliveryBounds(){
    // C is too expensive and D misses nominal service. Their early first
    // deliveries used to change the winner between A and B when observed
    // before another attempt had established the pruning bound.
    using timing::DeliveryScore;
    const vector<DeliveryScore> rows{
        {{.02,.02,1,0},30,1,1,1},{{.17,.17,1,0},20,1,1,1},
        {{.9,.9,1,0},1,1,1,1},{{0,0,1,0},2,.99,1,1},
        {{0,0,1,0},3,1,.5,1}};
    check(rows[0].rank(1,100)>rows[1].rank(1,100),"missing reference shift counterexample");
    vector<int> order{0,1,2,3,4};
    do{
        for(bool prune:{false,true}){
            optional<economy::Rank> upper;
            vector<int> seen;
            for(int i:order){
                auto& row=rows[i];
                if(prune&&upper&&(row.base>*upper||1.-row.full>get<0>(*upper)))continue;
                seen.push_back(i);
                if(row.full<1)continue;
                auto limit=row.rank(0.,100.);
                if(!upper||limit<*upper)upper=limit;
            }
            double reference=100;
            for(int i:seen)if(rows[i].contends(1,*upper))reference=min(reference,rows[i].first);
            check(reference==20&&rows[0].rank(reference,100)<rows[1].rank(reference,100),
                  "a proven loser changed another candidate's startup score");
        }
    }while(next_permutation(order.begin(),order.end()));
    check(rows[1].contends(1,rows[1].rank(20,100)),"delivery lower bound excluded a tie");
}
void deliveryOrder(){
    auto row=[](double start,double join,int forks){
        return J{{"placement",J::object()},{"topology",{{"direct",0},{"internal_belts",1},
            {"trunks",forks>0?1:0},{"takeoffs",forks},{"timing",{{"complete",true},
            {"max_first_seconds",start},{"max_join_wait_seconds",join}}}}}};
    };
    auto a=row(12,7,0),b=row(10,6,0),c=row(9,5,0),d=row(12,6,1),e=row(11,4,1),f=row(6,8,0);
    f["placement"]["internal_stations"]={{"material",{{1,2},{3,4}}}};
    const vector<const J*> rows{&a,&b,&c,&d,&e,&f};
    const vector<size_t> ids{0,1,2,3,4,5};
    timing::DeliveryOrder order(rows,ids);
    for(size_t id:{0,1,4,2,5,3}){
        check(order.next(true)==id,"lost a competitive cost or a distinct supply structure");
        order.record(id);
    }
    check(!order.next(true),"evaluated a scheduled candidate twice");
    e["topology"]["timing"]["complete"]=false;
    timing::DeliveryOrder incomplete(rows,ids);
    for(size_t id:{0,1,5,2,3,4}){
        check(incomplete.next(true)==id,"an unknown forecast was treated as a gain or an exclusion");
        incomplete.record(id);
    }
    timing::DeliveryScore score{{},0,.95,1.,.75};
    check(score.recoveryBinds(),"missed an observed recovery bottleneck");
    score.limited=.75;
    check(!score.recoveryBinds(),"misdiagnosed a tie as a recovery bottleneck");
    score.limited=1.;
    get<0>(score.base)=.3;
    check(!score.recoveryBinds(),"ignored binding installation cost");
    a["topology"]["holding_items"]=12.;
    b["topology"]["holding_items"]=12.;
    d["topology"]["holding_items"]=8.;
    e["topology"]["holding_items"]=1.; // incomplete
    f["topology"]["holding_items"]=6.;
    timing::DeliveryOrder recovery(rows,ids);
    check(recovery.next(true)==0,"replaced the economic baseline");
    recovery.record(0,true);
    check(recovery.next(true)==5&&recovery.next(true)==3&&recovery.recoveryProbe(3),
          "a skipped proposal consumed the refill comparison or an unknown was treated as free");
    recovery.record(3);
    set<size_t> rest;
    while(auto id=recovery.next(true)){
        check(rest.insert(*id).second&&!recovery.recoveryProbe(*id),"duplicated a refill probe");
        recovery.record(*id);
    }
    check(rest==set<size_t>{1,2,4},"a refill estimate eliminated a supply structure");
    a["topology"]["timing"]["shared_output_per_second"]={{"x",2.},{"y",1.}};
    b["topology"]["timing"]["shared_output_per_second"]={{"y",0.}};
    d["topology"]["timing"]["shared_output_per_second"]={{"x",0.},{"y",5.}};
    f["topology"]["timing"]["shared_output_per_second"]={{"x",1.}};
    timing::DeliveryOrder conflict(rows,ids);
    check(conflict.next(true)==0,"lost baseline before diagnosing a shortage");
    conflict.record(0,false,"x");
    check(conflict.next(true)==1,"an unconfirmed inventory conflict displaced the economic challenger");
    conflict.record(1);
    check(conflict.next(true)==3&&conflict.outputProbe(3)=="x"&&!conflict.recoveryProbe(3),
          "an unknown or unrelated output displaced the measured bottleneck");
    a["topology"]["timing"]["deposit_pressure_per_second"]={{"x",3.}};
    f["topology"]["timing"]["deposit_pressure_per_second"]={{"x",1.}};
    timing::DeliveryOrder injection(rows,ids);
    check(injection.next(true)==0,"lost baseline before the deposit probe");
    injection.record(0,false,"x",true);
    check(injection.next(true)==5&&injection.outputProbe(5)=="x","measured diversion lost the order comparison");
    injection.record(5);
    set<size_t> pending;
    while(auto id=injection.next(true)){
        check(pending.insert(*id).second,"duplicate injection challenger");
        injection.record(*id);
    }
    check(pending==set<size_t>{1,2,3,4},"a deposit estimate removed economic alternatives");
    d["placement"]["service_grades"]["restore"]=J::array({"z"});
    timing::DeliveryOrder hardware(rows,ids);
    check(hardware.next(true)==0,"capacity probe lost baseline");
    hardware.record(0,false,"z",false,"capacity");
    check(hardware.next(true)==3&&hardware.serviceProbe(3)=="z","starved material did not reopen its device choice");
    a["topology"]["timing"]["joint_input_per_second"]["z"]=1.;
    b["topology"]["timing"]["joint_input_per_second"]["z"]=1.;
    timing::DeliveryOrder inputs(rows,ids);
    check(inputs.next(true)==0,"mixed probe lost baseline");
    inputs.record(0,false,"z",false,"joint_input");
    check(inputs.next(true)==2&&inputs.serviceProbe(2)=="z","failed to diversify receiving structure");
    inputs.record(2);
    set<size_t> remaining;
    while(auto id=inputs.next(true)){remaining.insert(*id);inputs.record(*id);}
    check(remaining==set<size_t>{1,3,4,5},"probe pruned a feasible candidate");
    a["topology"]["timing"]["metered_per_second"]["z"]=1.;
    c["topology"]["timing"]["shared_output_per_second"]["z"]=2.;
    timing::DeliveryOrder upstream(rows,ids);
    check(upstream.next(true)==0,"meter probe lost baseline");
    upstream.record(0,false,"z",false,"meter_supply");
    check(upstream.next(true)==3,"eliminating a meter silently moved competition to a shared source");
    timing::DeliveryOrder joint(rows,ids);
    check(joint.next(true)==0,"lost baseline before competing observations");
    joint.record(0,true,"x",true);
    check(joint.next(true)==5&&joint.outputProbe(5)=="x","hypothetical refill displaced a repeated diversion");
    joint.record(5);
    check(joint.next(true)==3&&joint.recoveryProbe(3),"a measured diversion erased the refill comparison");
}
void sharedInventory(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"x",7},{"y",1}}},{1,1,{{"x",4}},{}}};
    int belt=p.add("x",-1,0,10,4),branch=p.add("x",belt,1,10,4);
    p.stops[belt].put.push_back({0,1});
    p.stops[branch].put.push_back({0,2});
    p.stops[branch].take.push_back({-1,3});
    int byproduct=p.add("y",-1,0,10,4);
    p.stops[byproduct].put.push_back({0,1});
    p.stops[byproduct].take.push_back({-1,1});
    for(int arm:{1,2}){
        auto& s=p.stops[p.add("x",-1,0,5,0)];
        s.direct=true;
        s.put.push_back({0,2});
        s.take.push_back({1,2,.2,2,arm});
    }
    auto exposure=p.forecast().at("shared_output_per_second");
    check(exposure.at("x")==3&&exposure.at("y")==0,
          "parallel deliveries, a common passage or a co-product were counted as different bins");
    // The same root does not give a late deposit access to an earlier
    // withdrawal. Without the direct hands the two exits now split 1:2.
    p.stops.resize(3);
    p.stops[belt].take.push_back({-1,1});
    check(p.forecast().at("shared_output_per_second").at("x")==1,"merged distinct injection cuts");
    p.stops[belt].take.clear();
    p.add("x",belt,1,10,4);
    check(p.forecast().at("shared_output_per_second").at("x")==1,"merged a trunk and its child");
}
void outletDrift(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"x",1}}},{2,.5,{{"x",1}},{{"y",1}}}};
    for(int i=0;i<2;++i){
        auto& s=p.stops[p.add("x",-1,0,10,4)];
        s.put.push_back({0,.5});
        s.take.push_back({i?1:-1,.5});
    }
    auto& out=p.stops[p.add("y",-1,0,10,4)];
    out.put.push_back({1,.5});out.take.push_back({-1,.5});
    auto diagnose=[&](double window){
        return p.evaluate({20,window}).at("nominal").at("adjacent");
    };
    auto a=diagnose(8);
    check(a.at("split_drift_per_window").at("x")==4&&a.at("split_wait_material")=="x"&&
          a.at("status")=="below_both","missed persistent diversion to an outlet");
    // One withdrawal every other second. Odd windows have opposite signs.
    p.stops[0].put[0].delay=.75;
    check(!diagnose(5).contains("split_drift_per_window"),"opposite bursts became a persistent diversion");
    // Identical aggregate counts, but two independent output inventories.
    p.stops[0].put[0].delay=0;
    p.tasks.push_back({1,1,{{"absent",1}},{{"x",1}}});
    p.stops[1].put[0].machine=2;
    check(!diagnose(8).contains("split_drift_per_window"),"crossed independent output inventories");
}
void firstWave(){
    {
        timing::EventBudget small(40,128),standard(128,128);
        check(small.limit<standard.limit&&small.next()==timing::Window{}.events,"lost the full first observation");
        small.account(720000);
        check(small.next()==small.limit-small.used,"unaccounted second observation");
        small.account(300000,false);
        check(small.estimate==720000,"a bounded prefix underestimated a full evaluation");
        check(small.next()==small.limit-small.used&&small.next()>0,"estimate froze the remaining event budget");
        standard.account(200000);
        check(standard.next()==timing::Window{}.events,"cheap observation consumed another full window");
    }
    timing::Plant p;
    p.tasks={{2,0.5,{{"a",1}},{{"b",1}}},{4,.25,{{"b",1},{"c",1}},{{"d",1}}}};
    auto link=[&](string k,int from,int to,double lag){
        int source=p.add(k,-1,0,1,1);
        p.stops[source].put.push_back({from,1});
        int sink=p.add(k,source,lag,1,lag);
        p.stops[sink].take.push_back({to,1});
    };
    link("a",-1,0,3);link("b",0,1,7);link("c",-1,1,2);link("d",1,-1,1);
    auto f=p.forecast();
    check(f.at("first_seconds").at("d")==18&&f.at("max_join_wait_seconds")==10&&
          f.at("critical_material")=="b","series travel or batch join missing");
    p.stops[0].put.clear();
    check(p.forecast().at("complete")==false,"unseeded input invented stock");
    link("b",-1,1,1);
    check(p.forecast().at("max_first_seconds")==8,"earlier parallel supply ignored");
    for(int layers:{1,2,3,4}){
        timing::Plant stacked;
        stacked.tasks={{1,1,{{"parts",double(layers)}},{{"bundle",1}}}};
        int input=stacked.add("parts",-1,0,12,layers);
        stacked.stops[input].layers=layers;
        stacked.stops[input].put.push_back({-1,double(layers)});
        stacked.stops[input].take.push_back({0,double(layers),.25,layers});
        int output=stacked.add("bundle",-1,0,1,1);
        stacked.stops[output].put.push_back({0,1});
        stacked.stops[output].take.push_back({-1,1});
        auto measured=stacked.run({{3,1}},100);
        check(stacked.forecast().at("max_first_seconds")==2.25&&
              measured.samples.at(0).first.at("bundle")==2.25,"first stack was charged twice");
    }
}
void simultaneousFlow(){
    timing::Plant p;
    p.tasks={{1,1,{{"a",1}},{{"b",2}}},{1,1,{{"b",1},{"c",1}},{{"d",1}}}};
    auto inlet=[&](string k,int machine,double travel){
        int s=p.add(k,-1,0,4,1);
        p.stops[s].put.push_back({-1,1});
        int end=p.add(k,s,travel,4,4*travel);
        p.stops[end].take.push_back({machine,1});
    };
    inlet("a",0,1);inlet("c",1,2);
    int b=p.add("b",-1,0,4,1);
    p.stops[b].put.push_back({0,2});
    int left=p.add("b",b,2,4,8),right=p.add("b",b,1,4,4);
    p.stops[left].take.push_back({1,1});
    p.stops[right].take.push_back({-1,1});
    int d=p.add("d",-1,0,4,1);
    p.stops[d].put.push_back({1,1});
    p.stops[d].take.push_back({-1,1});
    auto trace=p.run({{12,1},{22,0},{32,1}},5000);
    check(!trace.truncated&&trace.samples.size()==3,"event cycle did not settle");
    auto& first=trace.samples[0];auto& pause=trace.samples[1];auto& last=trace.samples[2];
    check(first.first.at("d")==6&&first.first.at("b")==4.25,"belt delay or batch timing lost");
    check(pause.supplied==first.supplied&&pause.finished[0]==12&&pause.finished[1]==12,"unfunded production");
    check(pause.delivered.at("b")+pause.taken[1].at("b")==2*pause.finished[0],"duplicated a fork packet");
    check(last.delivered.at("d")>pause.delivered.at("d")&&p.run({{100,1}},10).truncated,
          "missing restart or ignored event budget");
    auto report=p.evaluate({20,12,.5,20000});
    auto& full=report.at("nominal");
    check(full.at("minimum_fulfillment")==1&&full.at("deliveries").at("d").at("cumulative_deficit")>0,
          "cold deficit confused with sustained loss");
    check(full.at("inventory_change").at("b")==0&&report.at("limited").at("minimum_fulfillment")==1,
          "material ledger or proportional reference drifted");
    check(report.at("recovered_by_seconds")==24&&!p.evaluate({20,12,.5,10}).contains("nominal"),
          "unobserved recovery or partial samples received a score");
    p.stops[2].put.clear();
    auto starved=p.evaluate({20,12,.5,20000}).at("nominal");
    check(starved.at("limiting_input")=="c","full sibling bin blamed for a missing input");
}
void pairedWindows(){
    using namespace timing;
    Plant p;
    int id=p.add("part",-1,0,15,32);
    p.stops[id].put.push_back({-1,10});
    p.stops[id].take.push_back({-1,15});
    Window w{12,6,.5,10000};
    auto total=p.evaluate(w).at("events").get<size_t>();
    for(auto n:{size_t(0),size_t(1),total/2,total-1,total,total+1,total*2}){
        w.events=n;
        ComponentCache memo;
        auto expected=p.evaluate(w);
        auto actual=p.evaluate(w,{},1.,&memo,SIZE_MAX,true);
        size_t charged=0;
        for(int k=0;k<7;++k)charged+=memo.stats.kinds[k].count;
        check(actual==expected&&memo.stats.paired==1&&charged==min(n,total),
              "parallel windows changed events, truncation or delivery evidence");
    }
    ComponentCache guarded;
    check(p.evaluate(w,{},.1,&guarded,SIZE_MAX,true)==p.evaluate(w,{},.1)&&!guarded.stats.paired,
          "stress launched before nominal cut");
    stop_source source;source.request_stop();
    bool cancelled=false;
    try{p.evaluate(w,source.get_token(),1.,&guarded,SIZE_MAX,true);}
    catch(const runtime_error&){cancelled=true;}
    check(cancelled,"lost cancellation during paired observation");
}
void prefixDeliveryBound(){
    using namespace timing;
    Plant p;
    int id=p.add("part",-1,0,150,32);
    auto& s=p.stops[id];
    s.put.push_back({-1,100});
    s.take.push_back({-1,150});
    auto exact=p.evaluate();
    double loss=1.-exact.at("nominal").at("minimum_fulfillment").get<double>();
    auto cold=p.evaluate({}, {},.1);
    auto early=p.evaluate({}, {},.1,nullptr,1);
    check(loss>.1&&early.value("prefix_bound",false)&&early.at("events")<cold.at("events")&&
          early.at("nominal_loss_bound").get<double>()<=loss&&!early.contains("nominal"),
          "prefix certificate overshot the measured loss or returned a partial score");
    check(p.evaluate({}, {},loss,nullptr,1)==exact,"a tie was pruned inside the nominal interval");
    Observations book;
    book.upper=.1;
    book.work.estimate=book.work.limit;
    check(book.inspect(p)==early&&book.work.next()==book.work.limit-early.at("events").get<size_t>(),
          "last observation estimate hid remaining work or changed the nominal bound");
    Observations spare;
    spare.upper=.1;
    spare.work.estimate=1;
    check(spare.inspect(p)==cold&&spare.work.next(),"prefix changed a nonterminal budget");
    s.layers=4;
    p.stops.push_back(s);
    auto pair=p.evaluate();
    double tied=1.-pair.at("nominal").at("minimum_fulfillment").get<double>();
    check(p.evaluate({}, {},tied,nullptr,1)==pair,"shared order lost a stacked outlet");
    cout<<"nominal events="<<cold.at("events")<<" certified="<<early.at("events")<<'\n';
}
void receiptEvidence(){
    using namespace timing;
    Plant p;
    p.tasks={{1,1,{},{{"x",2}}},{1,1,{{"x",3}},{{"y",1}}}};
    auto& d=p.stops[p.add("x",-1,0,2,0)];
    d.direct=true;d.put.push_back({0,2});d.take.push_back({1,2,.1,2});
    p.meters.push_back({1,2,10,4});
    auto& tap=p.stops[p.add("x",-1,0,4,4)];
    tap.put.push_back({-1,2});tap.readers={0};
    tap.take.emplace_back(1,1,.1,1).debit=0;
    auto& out=p.stops[p.add("y",-1,0,2,2)];
    out.put.push_back({1,1});out.take.push_back({-1,1});
    auto f=p.forecast();
    check(f.at("joint_input_per_second").at("x")==1,"lost the indirect share of a mixed input");
    auto frame=[](double t){
        Frame v;v.at=t;
        v.taken.resize(2);v.direct.resize(2);
        v.direct[1]["x"]=t*1.5;v.taken[1]["x"]=t*3;
        v.arrivals={t};v.pickups={t/2};
        return v;
    };
    J evidence;
    p.service(frame(0),frame(10),frame(20),evidence);
    check(evidence.at("joint_inputs")[0].at("displacement")==.5&&
          evidence.at("meter_service")[0].at("joint_shortfall")==.5,
          "lost mixed receipt displacement or proportionally correct starvation");
    auto middle=frame(10);
    middle.direct[1]["x"]=20;
    J burst;
    p.service(frame(0),middle,frame(20),burst);
    check(burst.at("joint_inputs")[0].at("displacement")==0,"single-window burst became sustained diversion");
    Observations book;
    book.nominalOnly=true;
    auto first=book.inspect(p);
    auto cost=first.at("events").get<size_t>();
    book.nominalOnly=false;
    auto full=book.inspect(p);
    check(first.at("nominal")==full.at("nominal")&&!first.contains("limited")&&full.contains("limited"),
          "full supply evidence leaked into unobserved stress");
    book.work.limit=book.work.used+cost-1;
    book.nominalOnly=true;
    auto censored=book.inspect(p);
    check(censored.at("truncated")==true&&!censored.contains("nominal")&&book.work.used==book.work.limit,
          "censored observation became a delivery score");
}
void directBatch(){
    timing::Plant p;
    p.tasks={{1,1,{},{{"batch",3}}},{1,1,{{"batch",3}},{{"part",1}}}};
    int hand=p.add("batch",-1,0,3,0);
    p.stops[hand].direct=true;
    p.stops[hand].put.push_back({0,3});
    p.stops[hand].take.push_back({1,3,.5,3});
    int out=p.add("part",-1,0,1,1);
    p.stops[out].put.push_back({1,1});
    p.stops[out].take.push_back({-1,1});
    auto log=p.run({{1.5,1},{2.5,1}},100);
    check(p.forecast().at("max_first_seconds")==2.5,"one direct hand became three separate arrivals");
    check(!log.truncated&&log.samples[0].taken[1].at("batch")==3&&
          log.samples[1].delivered.at("part")==1,"direct hand lost a batch or its travel time");
    p.stops[hand].take[0].hand=1;
    auto small=p.run({{2.5,1}},100);
    check(small.samples[0].taken[1].at("batch")==2&&small.samples[0].started[1]==0,
          "direct supply exceeded the installed hand capacity");
    timing::Window window{5,10};
    auto complete=p.evaluate(window);
    double gap=1.-complete.at("nominal").at("minimum_fulfillment").get<double>();
    auto cut=p.evaluate(window,{},gap/2.);
    check(gap>0&&cut.at("nominal_loss_bound")==gap&&cut.at("events")<complete.at("events")&&
          !cut.contains("recovery")&&p.evaluate(window,{},gap)==complete,"nominal cut lost a tie or invented recovery");
    timing::Observations observations{{},{128,128}};
    auto baseline=observations.inspect(p);
    auto work=observations.work.used;
    check(observations.inspect(p)==baseline&&observations.work.used==2*work&&observations.executed==work&&observations.hits==1,
          "repeated the same contact evaluation");
    p.stops[hand].take[0].hand=3;
    check(observations.inspect(p)!=baseline&&observations.runs==2,"a different hand reused stale timing");
    p.tasks[0].rate=.5;
    observations.inspect(p);
    check(observations.runs==3,"identical entities with a different load reused stale timing");
}
void independentService(){
    using namespace timing;
    Plant p;
    // Interleaved global ids. Two identical components contribute to
    // the same order. The third has a different service law.
    for(int i=0;i<3;++i){
        p.tasks.push_back({1,1,{{"in",1}},{{"part",1}}});
        p.meters.push_back({1,1,20,4});
        int id=p.add("in",-1,0,2,4);
        p.stops[id].put.push_back({-1,1});
        p.stops[id].readers={i};
    }
    for(int i=0;i<3;++i){
        int id=p.add("in",i,1,2,4);
        p.stops[id].take.emplace_back(i,1,i==2?.75:.25,1,8+i).debit=i;
    }
    for(int i=0;i<3;++i){
        int id=p.add("part",-1,0,4,4);
        p.stops[id].put.emplace_back(i,1,.25,1);
        p.stops[id].take.push_back({-1,1});
    }
    auto parts=separate(p);
    check(parts.size()==3,"pooled inventories by material name");
    ComponentCache memo;
    auto compare=[&](ComponentCache::Phases phases){
        auto expected=p.run(phases,50000);
        auto split=compose(p,parts,phases,50000,{},memo);
        check(!expected.truncated&&!split.truncated&&split.events==expected.events&&
              split.samples==expected.samples,"component trace differs from joint dispatch");
        for(auto& f:split.samples)ledger(p,f);
    };
    compare({{10,1},{20,0},{40,1}});
    check(memo.hits==1,"isomorphic independent lines were not reused");
    compare({{10,0},{20,1},{40,1}});
    check(memo.hits==2,"reused the wrong supply history with the same total input");
    {
        Plant two;
        for(double dt:{1.+1.e-10,2.}){
            auto& s=two.stops[two.add(dt>1.5?"b":"a",-1,0,10,1)];
            s.put.push_back({-1,1./dt});
            s.take.push_back({-1,1./dt});
        }
        ComponentCache local;
        ComponentCache::Phases edge{{1.,1.},{2.,2.}};
        auto joint=two.run(edge,100);
        auto split=compose(two,separate(two),edge,100,{},local);
        check(joint.samples==split.samples&&joint.samples.front().supplied.empty()&&
              joint.samples.back().first.at("b")==1.5,
              "a nearly coincident pulse shifted the supply clock of another component");
    }
    Window window{30,12,.5,50000};
    auto full=p.evaluate(window);
    check(p.evaluate(window,{},1,&memo)==full,"minimum ratios computed before combining output counts");
    auto all=full.at("events").get<size_t>();
    window.events=all-1;
    check(p.evaluate(window,{},1,&memo).at("truncated")==true,
          "memoization bypassed the independent replay budget");
    Observations book{{},{128,128}};
    auto initial=book.inspect(p);
    check(initial==p.evaluate()&&book.executed+book.components.saved==book.work.used&&book.work.used==initial.at("events").get<size_t>(),
          "shared traces distorted the event budget");
    auto charged=book.work.used,executed=book.executed;
    p.stops[4].take[0].delay=.625;
    auto changed=book.inspect(p);
    check(changed==p.evaluate()&&book.components.hits==6&&book.work.used>charged&&
          book.executed-executed<book.work.used-charged&&book.work.used-charged==changed.at("events").get<size_t>(),"changed component not isolated");
    cout<<"component events="<<initial.at("events")<<" + "<<changed.at("events")
        <<" charged="<<book.work.used<<" reused="<<book.components.saved<<'\n';
    // Each of these resources alone couples otherwise independent ports.
    for(int edge=0;edge<5;++edge){
        Plant linked=p;
        auto& pin=linked.stops[4].take[0];
        if(edge==0)pin.arm=8;
        if(edge==1)pin.pulse={0};
        if(edge==2)linked.stops[1].stock={0};
        if(edge==3)pin.debit=0;
        if(edge==4){
            linked.stores.push_back({"in",4});
            for(int i:{0,1})linked.stops[i].take.emplace_back(-1,1,.5).store=0;
        }
        auto pieces=separate(linked);
        check(pieces.size()==2,"ignored a shared arm, store, signal or reader");
        ComponentCache local;
        auto trace=compose(linked,pieces,{{30,1}},5000,{},local);
        check(!trace.truncated&&trace.samples==linked.run({{30,1}},5000).samples,
              "coupled service changed on renumbering the boundary");
    }
}
void compareRisks(){
    J a={{"seed",1},{"seconds",60},{"trials",3},{"steady",2},{"truncated",false},{"blocked",0},
         {"shortage",1},{"spoiled",0},{"pending",0},{"restart",{{"truncated",false},{"restarted",false}}}};
    auto b=a;
    b["steady"]=3;
    check(safer(b,a)&&!safer(a,b)&&!safer(a,a),"lost a strict improvement or broke an economic tie");
    b["blocked"]=1;
    check(!safer(b,a)&&!safer(a,b),"extra starts masked blockage");
    b["steady"]=2;b["restart"]["restarted"]=true;
    check(!safer(b,a),"restart masked blockage");
    b["blocked"]=0;
    check(safer(b,a),"ignored an unambiguous recovery");
    b["restart"]["truncated"]=true;
    check(!safer(b,a),"compared partial recovery observations");
    b.erase("restart");
    b["shortage"]=0;
    check(!safer(b,a),"compared missing restart evidence");
    a.erase("restart");
    b["seconds"]=30;
    check(!safer(b,a),"a shorter run hid a shortage");
}
void exercise(){
    auto item=[](double in,double out)->J{return {{"kind","item"},{"supply",in},{"demand",out}};};
    J ir={{"optimization",{{"seed",17},{"intensity","quick"}}},{"risk_horizon",200},
          {"nets",{{"ore",item(1.,0.)},{"a",item(0.,.5)},{"b",item(0.,.5)}}}};
    J line={{"id","split"},{"crafts",1.},{"bonus",0.}};
    line["ports"]=J::array({J{{"side","in"},{"net","ore"},{"amount",1}}});
    for(int i=0;i<2;i++){
        auto draw=probability::Draw{1,1,0,0,1,.5*i,.5*(i+1)};
        line["ports"].push_back({{"side","out"},{"net",i?"b":"a"},{"amount",.5},{"probability",.5},
                                 {"draws",J::array({draw.encode()})}});
    }
    ir["modules"]=J::array({line});
    J layout={{"machines",J::array({J::array({"split",0,1.})})},{"paths",J::array()},
              {"stock",J::array()},{"retention",J::array()},{"startup",J::array()}};
    Routes routes={{"ore",{8,0,0,1}},{"a",{1,0,0,.25}},{"b",{1,0,0,.25}}};
    auto tiny=simulate(ir,layout,routes);
    check(tiny==simulate(ir,layout,routes),"same seed changed the event trace");
    check(tiny.at("trials")==4&&tiny.at("steady")==4&&tiny.at("blocked")>0&&tiny.at("shortage")>0&&
          tiny.at("recovered")>0&&tiny.at("events")<10000,"finite co-product buffer did not block and recover");
    for(auto& row:tiny.at("materials"))check(row.at("peak")<=1,"inventory overflow");
    auto sorter=layout;
    sorter["sorting"]["stages"]=J::array({
        J{{"id",7},{"item","a"},{"speed",15},{"from",J::array({J{{"machine",1},{"lane",0},{"tiles",2}}})}},
        J{{"id",9},{"speed",15},{"from",J::array({J{{"stage",7},{"tiles",2}}})}}});
    auto shared=simulate(ir,sorter,routes);
    auto& jam=shared.at("sorting");
    check(shared.at("steady")==4&&jam.at("blocked")>0&&jam.at("recovered")>0&&
          jam.at("blocked").get<int>()==jam.at("recovered").get<int>()+jam.at("pending").get<int>(),
          "a full filter must block the shared lane until it can drain");
    routes.at("a").belt=routes.at("b").belt=1000;
    auto roomy=simulate(ir,layout,routes);
    check(roomy.at("blocked")==0&&roomy.at("shortage")>0,"room hid balanced production risk");
    auto delayed=routes;delayed.at("ore").seconds+=10;
    auto slow=simulate(ir,layout,delayed);
    check(slow.at("ramp_seconds")>roomy.at("ramp_seconds"),"ignored installed transfer delay");
    // A returned catalyst with no external source cannot bootstrap itself.
    auto& row=ir["modules"][0];
    ir["nets"]["ore"]["supply"]=0.;
    row["ports"].push_back({{"side","out"},{"net","ore"},{"amount",1}});
    check(simulate(ir,layout,routes).at("steady")==0,"invented initial catalyst");
    layout["startup"].push_back({{"kind","item"},{"material","ore"},{"count",2}});
    auto charged=simulate(ir,layout,routes);
    check(charged.at("requires_charge")==true&&charged.at("steady")==4,"ignored explicit startup charge");
}
void protectedSeed(){
    auto net=[](double in,double out)->J{return {{"kind","item"},{"supply",in},{"demand",out}};};
    auto pin=[](string name,int q)->J{return {{"net",name},{"side",q<0?"in":"out"},{"amount",abs(q)}};};
    J ir={{"optimization",J::object()},{"nets",{{"feed",net(1,0)},{"seed",net(0,0)},{"pack",net(0,1)}}}};
    ir["nets"]["seed"]["spoil"]={{"ticks",36000}};
    ir["modules"]={J{{"id","grow"},{"ports",{pin("feed",-1),pin("seed",-1),pin("seed",2)}}},
                   J{{"id","use"},{"ports",{pin("seed",-1),pin("pack",1)}}}};
    J layout={{"machines",{{"grow",0,1.},{"use",0,1.}}},{"retention",J::array()},
              {"paths",J::array({J{{"taps",{{0,7,3,1.},{2,8,4,-1.}}}}})},
              {"startup",J::array({J{{"kind","item"},{"material","seed"},{"machine",1},{"count",1}}})}};
    Routes routes={{"feed",{8,0,0,3}},{"seed",{8,20,0,.1}},{"pack",{8,0,0,.1}}};
    // The first seed arrives before the grower's feed. The stock arm is
    // on a box, not on the downstream machine. Only its branch is gated.
    check(simulate(ir,layout,routes).at("steady")==0,"unprotected consumer did not spend the only seed");
    layout["retention"].push_back({{"material","seed"},{"boxes",{5}},{"working",1},{"consumers",{3}},
        {"consume_above",1},{"growth",{{"arm",3},{"period",2},{"machines",{1}}}}});
    auto safe=simulate(ir,layout,routes);
    check(safe.at("steady")==1&&!safe.at("truncated").get<bool>()&&
          safe.at("materials").at("pack").at("delivered_per_second")>.95,"retention did not protect the initial seed");
    ir["modules"][0]["fuel"]={{"net","seed"},{"amount",.25}};
    check(simulate(ir,layout,routes).at("steady")==0,"spent the same seed as both fuel and ingredient");
}
void partialReturns(){
    // The first arm transfers a strict fraction of one recipe. A private
    // reorder limit must leave the next lot in the box, without deleting it.
    J ir={{"optimization",J::object()},{"nets",{
        {"seed",{{"kind","item"},{"supply",0},{"demand",0}}}}}};
    ir["modules"]=J::array({J{{"id","grow"},{"ports",{
        {{"net","seed"},{"side","in"},{"amount",6}},
        {{"net","seed"},{"side","out"},{"amount",7}}}},
        {"refill",{{"factor",1.},{"minimum",2},{"maximum",4},{"extra",false},{"multiplier",0}}},
        {"input_inventory",{{"items",{{"seed",24}}}}}}});
    J layout={{"machines",{{"grow",0,.01}}},{"paths",J::array()},{"installed_crafts",{.01}},
        {"startup",J::array({J{{"kind","item"},{"material","seed"},{"count",12}}})}};
    layout["retention"].push_back({{"material","seed"},{"reader",2},{"boxes",{2}},
        {"working",6},{"capacity",64},{"transit_items",0.},
        {"return_seconds",J::array({J::array({1,1.,1.})})},
        {"growth",{{"arm",3},{"period",2},{"machines",{1}}}},
        {"pickup_service",J::array({J{{"machine",1},{"hand",2},{"rate",2.}}})}});
    Routes routes={{"seed",{8,64,0,0}}};
    auto observe=[&](double time){
        return startupWindow(ir,layout,routes,time,250,{}).at("startup_observation").at("pools").at("2");
    };
    auto partial=observe(.5);
    check(partial.at("inventory")==10&&partial.at("in_transit")==2&&partial.at("processing")==0,
          "pickup invented an indivisible recipe transfer");
    // Keep the machine waiting for its other ingredient.
    ir["nets"]["other"]={{"kind","item"},{"supply",0},{"demand",0}};
    ir["modules"][0]["ports"].push_back({{"net","other"},{"side","in"},{"amount",1}});
    routes["other"]={8,0,0,1};
    auto free=observe(10);
    layout["retention"][0]["pickup_limits"].push_back({{"machine",1},{"arm",4},{"below",6}});
    auto limited=observe(10);
    check(free.at("waiting_input")==12&&limited.at("waiting_input")==6&&limited.at("inventory")==6,
          "machine prefetch and liquid stock were conflated");
}
void independentSupply(){
    // One unit has reached either the internal branch or the shared
    // reserve at t=2. It cannot appear on both sides of the cut.
    auto net=[](double out)->J{return {{"kind","item"},{"supply",0},{"demand",out}};};
    auto pin=[](string name,int q)->J{return {{"net",name},{"side",q<0?"in":"out"},{"amount",abs(q)}};};
    J ir={{"optimization",J::object()},{"nets",{{"seed",net(0)},{"pack",net(1)}}}};
    ir["modules"]=J::array({J{{"id","source"},{"ports",{pin("seed",1)}}},
        J{{"id","grow"},{"ports",{pin("seed",-6),pin("seed",7)}}},
        J{{"id","use"},{"ports",{pin("seed",-1),pin("pack",1)}}}});
    J layout={{"machines",{{"source",0,1.},{"grow",0,.1},{"use",0,1.}}},
        {"installed_crafts",{1.,.1,1.}},{"startup",J::array()}};
    layout["paths"].push_back({{"key","seed"},{"transport",{{"slots",4},{"seconds",1.}}},
        {"taps",{{1,10,6,1.},{0,11,7,.1},{3,12,8,-1.1}}}});
    layout["retention"].push_back({{"material","seed"},{"reader",4},{"boxes",{4}},
        {"working",6},{"capacity",64},{"transit_items",0.},{"consumers",{7}},{"consume_above",6},
        {"return_seconds",J::array({J::array({2,1.,1.})})},
        {"growth",{{"arm",7},{"period",2},{"machines",{2}}}}});
    Routes r={{"seed",{4,64,0,1}},{"pack",{8,0,0,.1}}};
    auto sample=[&](){return startupWindow(ir,layout,r,3.5,100,{}).at("startup_observation");};
    auto shared=sample();
    layout["retention"][0]["direct_fresh"]={1};
    auto split=sample();
    check(shared.at("machines_finished")==1&&shared.at("pools").at("4").at("inventory")==2&&
          split.at("machines_finished")==2&&split.at("pools").at("4").at("inventory")==0,
          "fresh supply must reach the consumer without duplicating a deposit");
    // The demanded rate is a contract, not a physical drain. An accepting
    // sink can take at most the lesser of arm service and port capacity.
    ir["nets"]["residue"]=net(.1);
    ir["nets"]["residue"]["surplus"]=.1;
    ir["modules"][0]["ports"].push_back(pin("residue",1));
    for(size_t i=0;i<ir["modules"].size();++i)
        ir["modules"][i]["crafts"]=layout["machines"][i][2];
    layout["ir"]=ir;
    layout["stock"]=J::array();
    layout["paths"][0]["transport"]["rate"]=1.;
    layout["paths"].push_back({{"key","pack"},{"transport",{{"slots",8},{"seconds",.1},{"rate",1.}}},
                               {"taps",J::array()}});
    layout["ports"].push_back({{"role","output"},{"item","residue"},{"capacity",.5}});
    layout["retention"].push_back({{"material","residue"},{"boxes",{5}},{"capacity",8},
                                  {"outlet_service",.7},{"open_above",0}});
    layout["retention"][0]["growth"]["pilot_rate"]=1.;
    auto capped=allocationWindow(layout,"seed",1,{});
    check(capped.at("truncated")==true&&!capped.contains("pool"),"partial expansion promoted");
    auto open=allocationWindow(layout,"seed",100000,{});
    auto& sink=open.at("outlets").at("residue");
    check(sink.at("target")==.1&&sink.at("acceptance")==.5&&
          open.at("delivered").at("residue").get<double>()<=.5*open.at("seconds").get<double>()&&
          open.at("delivered").at("residue").get<double>()>.1*open.at("seconds").get<double>()&&
          layout.at("ir")==ir,"surplus acceptance changed the contract or exceeded its port");
    layout["retention"][1]["outlet_service"]=.3;
    auto slower=allocationWindow(layout,"seed",100000,{});
    check(slower.at("outlets").at("residue").at("acceptance")==.3&&
          slower.at("delivered").at("pack")<open.at("delivered").at("pack"),"coproduct backpressure ignored");
}
void linkedStocks(){
    // Same material, two physical stores. Only the first intake has a
    // charge. The other cannot take it by matching the material name.
    J ir={{"optimization",J::object()},{"nets",{{"seed",{{"kind","item"},{"supply",0},{"demand",0}}}}}};
    ir["modules"]=J::array({J{{"id","grow"},{"ports",{
        {{"net","seed"},{"side","in"},{"amount",1}},
        {{"net","seed"},{"side","out"},{"amount",3}}}}}});
    J layout={{"machines",{{"grow",0,1.},{"grow",0,1.}}},{"paths",J::array()},
              {"startup",J::array({J{{"kind","item"},{"machine",1},{"material","seed"},{"count",1}}})}};
    for(int i:{1,2}){
        layout["retention"].push_back({{"material","seed"},{"pool",i==1?3:0},{"reader",i+2},
            {"working",1},{"boxes",{i+2}},{"capacity",128},{"transit_items",0.},
            {"return_seconds",J::array({J::array({i,2.,2.})})},{"consume_above",1},
            {"growth",{{"arm",i+4},{"period",2},{"machines",{i}}}}});
    }
    Routes r={{"seed",{0,256,0,99}}};
    check(simulate(ir,layout,r).at("steady")==0,"disconnected pool borrowed a charge");
    auto& link=layout["retention"][0]["transfer"];
    link={{"to",4},{"rate",1.},{"seconds",5.}};
    auto joined=simulate(ir,layout,r);
    check(joined.at("pools").size()==2&&joined.at("ramp_seconds")==11.,
          "startup did not follow finish, deposit, transfer and withdrawal");
    link["seconds"]=12.;
    check(simulate(ir,layout,r).at("ramp_seconds")==18.,"link travel did not delay downstream start");
    // The return arm keeps loading even if no machine has requested a
    // batch. A dedicated belt reader must free the next real pool sooner.
    auto conveyor=layout;
    conveyor["paths"].push_back({{"key","seed"},{"transport",{{"slots",96},{"seconds",2.}}},
                                  {"taps",{{0,10,15,1.}}}});
    auto& arm=conveyor["retention"][0]["refill_service"];
    arm={{"arm",15},{"hand",3},{"rate",3.}};
    auto unbounded=simulate(ir,conveyor,r);
    arm["below"]=3;
    auto metered=simulate(ir,conveyor,r);
    check(metered.at("ramp_seconds")<unbounded.at("ramp_seconds")&&
          metered.at("ramp_seconds")>18.,"loose belt stock was consumed twice or failed to reserve a transfer");
    conveyor["startup"]=J::array();
    check(simulate(ir,conveyor,r).at("steady")==0,"metering invented an initial lot");
    layout["startup"]=J::array();
    check(simulate(ir,layout,r).at("steady")==0,"empty loop started itself");
}
void installedService(){
    J ir={{"optimization",J::object()},{"nets",{
        {"seed",{{"kind","item"},{"supply",0},{"demand",0}}},
        {"out",{{"kind","item"},{"supply",0},{"demand",1}}}}}};
    ir["modules"]=J::array({J{{"id","grow"},{"ports",{
        {{"net","seed"},{"side","in"},{"amount",1}},
        {{"net","seed"},{"side","out"},{"amount",1}},
        {{"net","out"},{"side","out"},{"amount",1}}}}}});
    J layout={{"machines",{{"grow",0,.5},{"grow",0,.5}}},{"paths",J::array()},
              {"installed_crafts",{1.,1.}},
              {"startup",J::array({J{{"kind","item"},{"machine",1},{"material","seed"},{"count",1}}})}};
    for(int i:{1,2})layout["retention"].push_back({{"material","seed"},{"pool",i==1?3:0},{"reader",i+2},
        {"working",1},{"boxes",{i+2}},{"capacity",128},{"transit_items",40.},
        {"return_seconds",J::array({J::array({i,2.,2.})})},
        {"growth",{{"arm",i+4},{"period",2},{"machines",{i}}}}});
    Routes r={{"seed",{0,256,0,99}},{"out",{10,0,0,0}}};
    auto open=simulate(ir,layout,r);
    auto& row=open.at("phases").at(0);
    check(row.at("first_finish_seconds")==1.&&!row.contains("all_machines_seconds")&&
          open.at("steady")==1&&open.at("steady_loss_seconds")>0,
          "installed speed, idle spare and actual service must be distinct");
    check(row.at("windows").size()==3&&open.at("minimum_window_delivery")<1&&
          open.at("service_capacity").at("grow").at("minimum_active")==1,"missing service evidence");
    auto projected=returnWindow(ir,layout,r,20000);
    check(projected.at("circulation").at("3").at("first_reuse_seconds")==5.&&
          !projected.contains("all_machines_seconds")&&!projected.contains("steady"),
          "local circulation must not certify plant delivery");
    auto belt=layout;
    for(auto& pool:belt["retention"]){
        pool.erase("boxes");pool["capacity"]=1;pool["belt_reader"]=pool.at("reader");
    }
    auto paths=r;paths.at("seed")={2,0,0,0};
    auto recycled=simulate(ir,belt,paths);
    check(recycled.at("phases").at(0).at("circulation").at("3").at("first_reuse_seconds")==5.,
          "a finite belt can hold a returning lot without a storage chest");
    check(returnWindow(ir,belt,paths,1).at("truncated")==true,"local event allowance was exceeded");
    auto key=observationKey(ir,layout,r);
    layout["paced_machines"]={1};
    check(key!=observationKey(ir,layout,r)&&simulate(ir,layout,r).at("steady")==0,
          "a real pulse limit must change available capacity");
    layout["startup"]=J::array();
    check(!simulate(ir,layout,r).at("phases").at(0).contains("first_finish_seconds"),
          "a cyclic route is not a seed");
}
void calendars(){
    // Compare with individual clock events. An unrelated empty sorter
    // retains the explicit clocks but never takes part in this path.
    J ir={{"optimization",J::object()},{"nets",{
        {"in",{{"kind","item"},{"supply",40},{"demand",0}}},
        {"out",{{"kind","item"},{"supply",0},{"demand",100}}}}}};
    ir["modules"]=J::array({J{{"id","a"},{"ports",{
        {{"net","in"},{"side","in"},{"amount",40}},
        {{"net","out"},{"side","out"},{"amount",80},{"probability",1.}}}}}});
    J layout={{"machines",{{"a",0,1.}}},{"startup",J::array()},{"paths",J::array()},{"retention",J::array()}};
    Routes r={{"in",{80}},{"out",{200}}};
    auto explicitClock=layout;
    explicitClock["sorting"]["stages"]=J::array({J{{"id",1},{"speed",30},{"from",J::array()}}});
    auto sparse=simulate(ir,layout,r),dense=simulate(ir,explicitClock,r);
    check(sparse.at("ramp_seconds")==dense.at("ramp_seconds")&&sparse.at("steady")==1&&
          nearly(sparse.at("effective_loss_seconds"),dense.at("effective_loss_seconds"))&&
          sparse.at("materials").at("out").at("delivered_per_second")==dense.at("materials").at("out").at("delivered_per_second"),
          "calendar created demand credit or lost a simultaneous arrival");
    check(sparse.at("events").get<int>()*10<dense.at("events").get<int>()&&
          sparse.at("work").at("boundary_slots")>50000,"external slots still cause periodic work");
    for(auto [capacity,lag]:{pair{8.,.25},pair{45.,1.75},pair{200.,1.75}}){
        auto delayed=r;
        delayed.at("out")={capacity,0,0,lag};
        auto compressed=simulate(ir,layout,delayed),explicitRun=simulate(ir,explicitClock,delayed);
        for(auto k:{"pending","steady","ramp_seconds","effective_loss_seconds","blocked","shortage"})
            check(compressed.at(k)==explicitRun.at(k),"blocked outlet changed with calendar compression");
    }
    check(sparse==simulate(ir,layout,r,{},sparse.at("events").get<int>()),
          "unused challenger allowance leaked into independent replay");
    auto large=ir;
    large["risk_horizon"]=100000;
    auto measured=simulate(large,explicitClock,r,{},30);
    check(measured.at("work").at("automatic_events")>3000000&&measured.at("events")==30&&
          measured.at("work").at("stop")=="event_limit","adaptive event budget ignored the user cap");
    auto cut=simulate(ir,layout,r,{},30);
    check(cut.at("truncated")==true&&cut.at("events")==30&&cut.at("trials")==0&&
          cut.at("phases")[0].contains("startup_observation")&&!cut.contains("effective_loss_seconds")&&
          cut.at("phases")[0].at("steady")=="incomplete","partial observation became a complete risk score");
    const auto& probe=cut.at("phases")[0].at("startup_observation");
    auto fixed=startupWindow(ir,layout,r,probe.at("seconds").get<double>(),30,{});
    check(fixed.at("truncated")==false&&fixed.at("startup_observation")==probe&&!fixed.contains("steady"),
          "short replay changed the cold prefix or granted steady evidence");
    auto key=observationKey(ir,layout,r);
    r.at("in").seconds+=.25;
    check(key!=observationKey(ir,layout,r),"stale service key after a route change");
    check(simulate(ir,layout,r).at("ramp_seconds")>sparse.at("ramp_seconds"),"supply ignored startup lag");
}
void unloadDuringIdle(){
    // One job every ten seconds, one second of work. Only half the batch
    // fits on the belt, but demand drains the rest before the next start.
    J ir={{"optimization",J::object()},{"nets",{
        {"feed",{{"kind","item"},{"supply",.1},{"demand",0}}},
        {"food",{{"kind","item"},{"supply",0},{"demand",1},{"spoil",{{"ticks",36000}}}}}}}};
    ir["modules"]=J::array({J{{"id","cook"},{"ports",{
        {{"net","feed"},{"side","in"},{"amount",1}},
        {{"net","food"},{"side","out"},{"amount",10}}}}}});
    J layout={{"machines",{{"cook",0,.1}}},{"startup",J::array()},{"paths",J::array()},{"retention",J::array()}};
    layout["freshness"]["food"]["production"].push_back({{"machine",1},{"craft_seconds",1}});
    auto sample=simulate(ir,layout,{{"feed",{1}},{"food",{5}}});
    check(sample.at("ramp_seconds")==11&&sample.at("materials").at("food").at("delivered_per_second")==1.,
          "unloading and planned idle time were counted twice");
}
}
int main(){
    try{
        beltService();passageCuts();joinedPassages();localSpace();unloadBatch();sparsePickup();serviceFamily();blockedHand();movingPickup();sharedHands();staging();signalTicks();
        passageTimers();outletClosure();adjacentWindows();deliveryBounds();deliveryOrder();sharedInventory();outletDrift();firstWave();simultaneousFlow();receiptEvidence();directBatch();pairedWindows();prefixDeliveryBound();
        independentService();compareRisks();exercise();protectedSeed();partialReturns();independentSupply();linkedStocks();installedService();calendars();unloadDuringIdle();
        return 0;
    }
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
