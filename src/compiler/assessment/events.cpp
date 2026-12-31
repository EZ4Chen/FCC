#include <fcc/language.hpp>
#include "assessment/events.hpp"
#include <fcc/model/freshness.hpp>
#include <deque>
#include <queue>
#include <random>
#include <ranges>

namespace fcc::assessment {
namespace {
constexpr double eps=1.e-8;
constexpr double unlimited=numeric_limits<double>::infinity();
enum Kind { arrival, completion, expiry, supply, dispatch, resume, directArrival, unload };
struct Event {
    double at;
    Kind kind;
    int id;
    double amount=0,expires=unlimited;
    int channel=-1;
    bool operator>(const Event& b)const{return tie(at,kind,id)>tie(b.at,b.kind,b.id);}
};
struct Lot {double amount,expires;};
struct Sample {
    int stops=0,blocks=0,recoveries=0,controls=0;
    double longest=0,peak=0,expired=0,sent=0;
};
struct Withdrawal {
    double above=-1;
    bool stage=false,pilot=false,local=false;
};
struct Channel {
    string key;
    double life=0,entry=1,lag=0,capacity=unlimited;
    double feed=0,order=0,acceptance=0,lot=unlimited,charge=0;
    double stop=unlimited,floor=0,cycle=0,period=0;
    bool exportCredit=false;
    double directStock=0,directFlying=0,directCapacity=0,directLag=0;
    set<int> directSources;
    double freeReserve=0,pilotRate=0,nextPilot=0,localUse=0,diverted=0,atOutput=0;
    int completions=0;
    double netGrowth=0;
    // On a staged recycle loop, the measured box inventory excludes
    // committed circulating stock. It still includes any excess.
    double pipeline=0,credit=0,held=0,waitingInput=0,onBelt=0,earlyAbove=0;
    int reader=0,to=-1;
    double transferTime=0,threshold=0,hand=0,nextTransfer=0,transferRate=0;
    double refillHand=0,refillRate=0,refillBelow=unlimited,refillCapacity=0,nextRefill=0,unassigned=0;
    bool measured=false,aggregate=false;
    double deposited=-1,returned=-1,reused=-1,received=0,drawn=0;
    double stock=0,flying=0,serviceWait=-1;
    // Pure boundaries have a fixed calendar. count is the last settled
    // ordinal, including rejected supplies and missed deliveries.
    bool inlet=false,outlet=false;
    int64_t count=0,supplies=0,deliveries=0;
    double wake=unlimited;
    double quantum()const{return capacity>0?min(1.,capacity):1.;}
    double service()const{return acceptance>0?acceptance:order;}
    double periodSeconds()const{return inlet?lot/feed:quantum()/service();}
    double suppliedAt(int64_t n)const{return lag+n*(lot/feed);}
    double deliveredAt(int64_t n)const{return lag+1./service()+(n-1)*(quantum()/service());}
    double epoch()const{return inlet?suppliedAt(1):deliveredAt(1);}
    double at(int64_t n)const{return inlet?suppliedAt(n):deliveredAt(n);}
    int64_t due(double t)const{
        if(t<epoch())return 0;
        return 1+int64_t(std::floor((t-epoch())/periodSeconds()));
    }
    bool automatic=false,seen=false,maturation=false,served=false,hatches=false;
    bool enabled(const Withdrawal& gate)const{
        return stock+(gate.stage?(measured?onBelt:held):0)>gate.above+eps||
               (gate.pilot&&period&&credit>=period&&stock>earlyAbove+eps&&
                (!freeReserve||stock+waitingInput+atOutput+eps>=freeReserve+period/2));
    }
    bool primed()const{
        if(order>0&&!seen)return false;
        // A single completed wave can precede sustained operation by
        // hours. Require real material for the working and transit lots.
        return !period||stock+flying+held+waitingInput+onBelt+eps>=cycle+pipeline+floor;
    }
    deque<Lot> batches;
    Sample stats;
    void add(double q,double deadline){
        stock+=q;
        if(life)batches.push_back({q,deadline});
    }
    double take(double q,double now){
        served=true;
        stock=max(0.,stock-q);
        if(!life)return 1.;
        double fresh=0,left=q;
        while(left>eps&&!batches.empty()){
            auto& b=batches.back(); // fresh-first
            double n=min(left,b.amount);
            fresh+=n*clamp((b.expires-now)/life,0.,1.);
            left-=n;b.amount-=n;
            if(b.amount<eps)batches.pop_back();
        }
        return fresh/q;
    }
    void purge(double now){
        for(auto it=batches.begin();it!=batches.end();){
            if(it->expires>now+eps){++it;continue;}
            stats.expired+=it->amount;stock=max(0.,stock-it->amount);
            it=batches.erase(it);
        }
    }
};
struct Intake {
    int id;double quantity,ingredient;Withdrawal gate;
    double seconds=0,available=0,nextSend=0;
    int pickupOrder=0;
    double trigger=0,limit=0,hand=0,rate=0,enRoute=0;
    deque<pair<double,double>> inbound;
    bool returned=false;
};
struct Product {
    int id;
    vector<probability::Draw> draws;
    double fixedSpoil=0;
    bool fresh=false,reset=false;
    int grade=-1;
    vector<pair<double,int>> chances;
};
struct Output {int id;double amount,expires;int grade=-1;};
// A filter can hold back the other products on the same lane. The two
// lanes have independent queues, including after a two-input junction.
struct SortLane {
    int item=-1,next=-1,grade=-1;
    double capacity=0,occupied=0,speed=0,travel=0,freeAt=0,blockedAt=-1;
    struct Packet {
        double due;
        int sequence;
        Output cargo;
        bool operator>(const Packet& b)const{return tie(due,sequence)>tie(b.due,b.sequence);}
    };
    priority_queue<Packet,vector<Packet>,greater<Packet>> line;
};
struct Worker {
    int machine=0,group=0;
    int completed=0;
    double launched=-1;
    double interval=0,craft=0,nextStart=0,bonus=0,progress=0;
    bool aging=false,busy=false,finished=false,controlled=false;
    vector<Intake> inputs;
    vector<Product> products;
    vector<pair<int,double>> gates;
    vector<int> growth;
    map<int,double> travelBack;
    struct Unloader {double hand=0,rate=0,next=0,waiting=0;};
    map<int,Unloader> unloaders;
    vector<Output> batch;
    int lane=-1;
    double travel=0;
    int waiting=-1;
    bool jam=false;
    double since=0;
    mt19937_64 rng,qualityRng;
};
struct Model {
    vector<int> transfers,pumped,pilots,refills;
    vector<vector<int>> pumps;
    vector<int> boundaries,priming;
    vector<Channel> nets;
    vector<SortLane> lanes;
    vector<Worker> workers;
    double coldLimit=3600,settle=0,longestLife=0;
    int horizon,seed,runs;
    J capacities;
    vector<string> groupIds;
    vector<double> targets;
    bool physical=false,hasDemand=false;
    bool stochastic,hasCharges=false;
    Model(const J& ir,const J& layout,const Routes& routes){
        auto& opt=ir.at("optimization");
        bool separate=ir.value("sort_qualities",false)&&layout.contains("sorting");
        map<string,int> grades;
        auto gradeId=[&](const string& key){return grades.try_emplace(key,int(grades.size())).first->second;};
        seed=opt.value("seed",0);stochastic=ir.contains("risk_horizon")||separate;
        horizon=ir.value("risk_horizon",600);
        string level=opt.value("intensity","standard");
        runs=!stochastic?1:level=="quick"?4:level=="fine"?16:8;
        map<string,int> ids;
        set<string> relevant;
        for(auto& [key,n]:ir.at("nets").items()){
            ids[key]=int(nets.size());
            auto& f=nets.emplace_back();
            f.key=key;f.feed=n.at("supply");f.order=n.at("demand");
            auto& route=routes.at(key);
            f.lag=route.seconds;f.stop=route.stop?route.stop:unlimited;
            if(n.at("kind")=="item")f.capacity=route.capacity();
            if(n.contains("spoil")){
                relevant.insert(key);
                f.life=n.at("spoil").at("ticks").get<double>()/60.;
                f.hatches=n.at("spoil").contains("hatch");
                longestLife=max(longestLife,f.life);
                f.entry=ir.value("freshness",J::object()).value(key,1.);
            }
        }
        map<string,const J*> rows;
        map<string,vector<string>> users;
        for(auto& m:ir.at("modules")){
            string name=m.at("id");
            rows[name]=&m;
            for(auto& p:m.at("ports")){
                string k=p.at("net");
                users[k].push_back(name);
                if(probability::randomPin(p)||(separate&&p.contains("qualities")))relevant.insert(k);
            }
            if(m.contains("fuel"))users[str(m.at("fuel").at("net"))].push_back(name);
        }
        for(auto& row:layout.at("retention"))if(row.contains("return_seconds"))
            relevant.insert(str(row.at("material")));
        map<pair<int,int>,int> local;
        // Independent startup valves charge physically disjoint fluid
        // networks. A machine may only consume its own header's seed.
        map<int,int> primingChannel;
        set<int> firstHeader;
        if(layout.contains("fluid_networks"))for(auto& network:layout.at("fluid_networks")){
            if(!network.contains("priming_tank"))continue;
            int base=ids.at(str(network.at("key"))),k=base;
            if(!firstHeader.insert(base).second){
                k=int(nets.size());
                auto copy=nets.at(base);
                nets.push_back(move(copy));
            }
            primingChannel.emplace(network.at("priming_tank").get<int>(),k);
            for(int id:network.at("machines"))
                if(!local.emplace(pair{id,base},k).second)throw runtime_error("overlapping priming domains");
        }
        map<pair<int,int>,array<double,2>> legs;
        map<int,int> readers;
        map<string,double> claimedSlots;
        for(auto& row:layout.at("retention"))if(row.contains("return_seconds")){
            string key=row.at("material");
            int k=ids.at(key);
            if(row.value("pool",0)){
                k=int(nets.size());
                nets.emplace_back().key=key;
            }
            auto& f=nets[k];
            f.reader=row.at("reader");readers[f.reader]=k;
            // A finite belt reader can own circulating stock without a
            // chest. Only its measured slots belong to this cut.
            f.capacity=row.at("capacity");
            if(!row.contains("boxes")){
                claimedSlots[key]+=f.capacity;
                if(!row.contains("belt_reader")||!(f.capacity>0&&claimedSlots[key]<=routes.at(key).belt+eps))
                    throw runtime_error("Missing measured return slots");
            }
            f.measured=true;f.pipeline=row.at("transit_items");
            for(auto& trip:row.at("return_seconds")){
                int machine=trip.at(0);
                local[{machine,ids.at(key)}]=k;
                legs[{machine,k}]={trip.at(1),trip.at(2)};
            }
        }
        // Parallel readers can share one stock signal. They do not imply
        // that a deposit traverses the withdrawal belt as well. Preserve
        // direction using the measured, flow-weighted time of each path.
        if(layout.contains("installed_crafts"))for(auto& row:layout.at("retention")){
            if(!row.contains("growth")||row.contains("return_seconds")||!row.contains("boxes"))continue;
            string key=row.at("material");
            int k=ids.at(key);
            if(nets[k].measured||nets[k].life)continue;
            map<int,array<pair<double,double>,2>> trips;
            for(auto& path:layout.at("paths"))if(path.contains("transport")&&path.at("key")==key){
                double time=path.at("transport").at("seconds");
                for(auto& tap:path.at("taps"))if(tap.at(0)>0&&tap.at(3)!=0){
                    double q=tap.at(3);
                    auto& [work,flow]=trips[tap.at(0).get<int>()][q<0];
                    flow+=abs(q);work+=time*abs(q);
                }
            }
            auto returning=row.at("growth").at("machines").get<set<int>>();
            auto bypass=row.value("direct_fresh",set<int>{});
            if(returning.empty()||!ranges::all_of(returning,[&](int id){
                auto it=trips.find(id);
                return it!=trips.end()&&it->second[0].first>0&&it->second[1].first>0;
            }))continue;
            auto& f=nets[k];f.measured=true;f.aggregate=true;f.reader=row.at("reader");
            f.capacity=row.at("capacity");readers[f.reader]=k;
            for(auto& [id,pair]:trips)for(int side:{0,1}){
                // An ordinary downstream ingredient is released through
                // its control gate. It never enters a recycle pump.
                if(bypass.contains(id)||(side&&!returning.contains(id)))continue;
                auto [work,flow]=pair[side];
                if(flow>0)legs[{id,k}][side]=work/flow;
                f.pipeline+=work;
            }
        }
        auto channel=[&](int machine,int k){
            auto i=local.find({machine,k});
            return i==local.end()?k:i->second;
        };
        // Include the connected production chains. An ordinary line which
        // merely shares an externally supplied ingredient is independent.
        vector<string> queue(relevant.begin(),relevant.end());
        set<string> active;
        for(size_t i=0;i<queue.size();++i)for(auto& name:users.at(queue[i]))if(active.insert(name).second){
            auto& row=*rows.at(name);
            for(auto& p:row.at("ports")){
                string k=p.at("net");
                if(relevant.insert(k).second&&nets[ids.at(k)].feed==0)queue.push_back(k);
            }
            if(row.contains("fuel")){
                string k=row.at("fuel").at("net");
                if(relevant.insert(k).second&&nets[ids.at(k)].feed==0)queue.push_back(k);
            }
        }
        map<int,int> armMachine;
        map<int,set<int>> downstream;
        for(auto& path:layout.at("paths")){
            set<int> recipients;
            for(auto& tap:path.at("taps"))if(tap[0]>0){
                if(tap[2]>0)armMachine[tap[2].get<int>()]=tap[0];
                if(tap[3]<0)recipients.insert(tap[0].get<int>());
            }
            // A local outlet is on the stock box. Its arm has no machine
            // number, so follow the actual branch to its receiving machines.
            for(auto& tap:path.at("taps"))if(tap[0]==0&&tap[2]>0&&tap[3]>0)
                downstream[tap[2].get<int>()]=recipients;
        }
        map<int,map<int,Withdrawal>> withdrawals;
        struct Pickup {double hand=0,rate=0,cap=0;int order=0;};
        map<pair<int,int>,Pickup> pickups;
        map<int,map<int,double>> gates,work;
        map<int,vector<int>> growth;
        map<int,map<int,Worker::Unloader>> unloaders;
        for(auto& rule:layout.at("retention")){
            int k=ids.at(str(rule.at("material")));
            if(rule.contains("reader")&&readers.contains(rule.at("reader").get<int>()))k=readers.at(rule.at("reader"));
            auto& f=nets[k];
            if(f.measured&&rule.contains("refill_service")){
                auto& a=rule.at("refill_service");
                int arm=a.at("arm");
                for(auto& path:layout.at("paths"))if(path.at("key")==f.key&&path.contains("transport"))
                    for(auto& tap:path.at("taps"))if(tap.at(2)==arm&&tap.at(3)>0)
                        f.refillCapacity=path.at("transport").at("slots");
                if(f.refillCapacity>0&&a.at("hand")>0&&a.at("rate")>0){
                    f.refillHand=a.at("hand");f.refillRate=a.at("rate");
                    f.refillBelow=a.value("below",unlimited);
                    refills.push_back(k);
                }
            }
            if(f.measured&&rule.contains("transfer")){
                auto& link=rule.at("transfer");
                f.to=readers.at(link.at("to"));
                transfers.push_back(k);
                f.transferTime=link.at("seconds");
                f.transferRate=link.at("rate");
                f.threshold=rule.at("consume_above");
                f.hand=rule.at("growth").at("period").get<double>()/2;
            }
            f.floor=rule.value("open_above",0.);
            if(!rule.contains("boxes")&&!f.measured)continue; // A belt or tank can guard an outlet too.
            f.cycle=rule.value("working",0.);
            for(auto& step:rule.value("stages",J::array()))
                withdrawals[armMachine.at(step.at("arm"))][k]={step.at("above"),true,false};
            for(int arm:rule.value("upstream",J::array()))gates[armMachine.at(arm)][k]=f.stop;
            int pilot=0;
            if(rule.contains("growth")){
                auto& g=rule.at("growth");f.period=g.at("period");
                pilot=g.at("arm");f.earlyAbove=g.value("early_above",0.);
                f.freeReserve=g.value("free_reserve",0.);
                for(int id:g.at("machines"))growth[id].push_back(k);
                auto outlets=rule.value("outlets",vector<int>{});
                f.exportCredit=ranges::find(outlets,pilot)!=outlets.end();
                int ordinal=0;
                for(auto& u:rule.value("return_service",J::array())){
                    auto& a=unloaders[u.at("machine").get<int>()][k];
                    a.hand+=u.at("hand").get<double>();a.rate+=u.at("rate").get<double>();
                }
                for(auto& u:rule.value("pickup_service",J::array())){
                    auto& q=pickups[{u.at("machine").get<int>(),k}];
                    if(!q.order)q.order=++ordinal;
                    q.hand+=u.at("hand").get<double>();q.rate+=u.at("rate").get<double>();
                }
                for(auto& cap:rule.value("pickup_limits",J::array()))
                    pickups[{cap.at("machine").get<int>(),k}].cap=cap.at("below");
                if(rule.contains("direct_fresh")){
                    f.directSources=rule.at("direct_fresh").get<set<int>>();
                    for(auto& path:layout.at("paths"))if(path.at("key")==f.key&&path.contains("transport")){
                        for(auto& tap:path.at("taps"))if(f.directSources.contains(tap[0].get<int>())){
                            f.directCapacity=path.at("transport").at("slots");
                            f.directLag=path.at("transport").at("seconds");
                            break;
                        }
                    }
                    if(f.directCapacity<=0)throw runtime_error("Missing fresh branch capacity");
                    if(g.contains("pilot_rate")){
                        f.pilotRate=g.at("pilot_rate");
                        f.threshold=rule.at("consume_above");
                        pilots.push_back(k);
                    }
                }
            }
            for(int arm:rule.value("consumers",J::array()))for(int id:downstream.at(arm)){
                auto& gate=withdrawals[id][k];
                gate.above=rule.at("consume_above");
                gate.pilot|=arm==pilot;gate.local=true;
            }
        }
        for(auto& rule:layout.value("reserves",J::array()))for(int id:rule.at("consumers"))
            withdrawals[id][ids.at(str(rule.at("fluid")))].above=rule.at("minimum");
        if(layout.contains("freshness"))for(auto& [key,v]:layout.at("freshness").items()){
            int k=ids.at(key);
            for(auto& c:v.value("controls",J::array()))gates[c.at("machine").get<int>()][k]=c.at("below");
            for(auto& m:v.at("production"))work[m.at("machine").get<int>()][k]=m.at("craft_seconds");
        }
        map<int,pair<int,double>> beltEntry;
        if(layout.contains("sorting")){
            map<int,int> stage;
            for(auto& cut:layout.at("sorting").at("stages")){
                int base=int(lanes.size());
                stage[cut.at("id")]=base;
                lanes.resize(base+2);
                double speed=cut.at("speed").get<double>()/2;
                for(int i:{0,1}){
                    auto& lane=lanes[base+i];
                    lane.speed=speed;
                    if(cut.contains("item"))lane.item=ids.at(str(cut.at("item")));
                    if(separate&&cut.contains("quality"))lane.grade=gradeId(str(cut.at("quality")));
                    for(auto& edge:cut.at("from")){
                        double cells=edge.at("tiles").get<double>()*4;
                        lane.capacity=max(lane.capacity,cells);
                        if(edge.contains("stage")){
                            auto& before=lanes.at(stage.at(edge.at("stage"))+i);
                            before.next=base+i;before.travel=cells/speed;
                        }else if(edge.at("lane")==i)beltEntry[edge.at("machine")]={base+i,cells/speed};
                    }
                }
            }
        }
        // Assignment is a flux obligation. Only a real pulse controller
        // can turn it into a service interval on a particular machine.
        physical=!legs.empty()&&layout.contains("installed_crafts");
        set<int> paced;
        if(layout.contains("paced_machines"))for(auto& id:layout.at("paced_machines"))paced.insert(id.get<int>());
        map<string,int> groups;
        map<int,double> upstream,draw;
        int pos=0;
        for(auto& machine:layout.at("machines")){
            ++pos;
            string name=machine.at(0);
            if(!active.contains(name))continue;
            auto& m=*rows.at(name);
            auto& w=workers.emplace_back();w.machine=pos;
            if(auto it=beltEntry.find(pos);it!=beltEntry.end())tie(w.lane,w.travel)=it->second;
            double load=machine.at(2);
            w.interval=1./load;w.bonus=m.value("bonus",0.);
            w.aging=m.value("machine_type","")=="container";
            w.group=groups.try_emplace(name,int(groups.size())).first->second;
            if(w.group==int(targets.size()))targets.push_back(0);
            targets[w.group]+=load;
            double installed=physical&&!w.aging?layout.at("installed_crafts").at(pos-1).get<double>():load;
            if(!(installed>0&&isfinite(installed)))throw runtime_error("Invalid installed crafting rate");
            w.craft=work[pos].empty()?1./installed:work[pos].begin()->second;
            if(physical&&!w.aging)w.interval=paced.contains(pos)?max(w.interval,w.craft):w.craft;
            w.gates.assign(gates[pos].begin(),gates[pos].end());w.growth=growth[pos];
            if(unloaders.contains(pos))w.unloaders=move(unloaders.at(pos));
            auto use=[&](const J& p,bool ingredient){
                int id=channel(pos,ids.at(str(p.at("net"))));
                double q=p.at("amount");
                auto& f=nets[id];
                // Ingredients and fuel can share the same stock. Check the
                // complete debit before starting, and inherit freshness only
                // from the ingredient part of the pickup.
                auto it=ranges::find(w.inputs,id,&Intake::id);
                if(it==w.inputs.end()){
                    w.inputs.push_back({id,q,ingredient?q:0.,withdrawals[pos][id]});
                    if(legs.contains({pos,id}))w.inputs.back().seconds=legs.at({pos,id})[1];
                    if(auto pickup=pickups.find({pos,id});pickup!=pickups.end()&&m.contains("refill")&&m.contains("input_inventory")){
                        auto& in=w.inputs.back();
                        auto& refill=m.at("refill");
                        int factor=refill.at("multiplier");
                        int lo=refill.at("minimum"),hi=refill.at("maximum");
                        if(lo<=0||hi<lo)throw runtime_error("Invalid overload range");
                        if(!factor)factor=clamp(int(ceil(refill.at("factor").get<double>()*installed)),lo,hi);
                        auto prototype=ir.at("nets").at(f.key).value("prototype",f.key);
                        in.limit=m.at("input_inventory").at("items").at(prototype);
                        in.trigger=q*(factor+int(refill.at("extra").get<bool>()));
                        auto& service=pickup->second;
                        if(service.cap)in.trigger=min(in.trigger,service.cap);
                        in.pickupOrder=service.order;
                        in.hand=service.hand;in.rate=service.rate;
                        if(!(in.limit>=q&&in.hand>0&&in.rate>0))throw runtime_error("Invalid installed pickup capacity");
                    }
                }
                else{it->quantity+=q;if(ingredient)it->ingredient+=q;}
                f.lot=min(f.lot,q);
                f.maturation|=w.aging;
                draw[id]+=q*load;
                // One batch can wait at each receiving machine even when
                // there is no belt. Dedicated buffer capacity stays exact.
                if(!f.measured&&!routes.at(f.key).boxes)f.capacity+=q;
            };
            for(auto& p:m.at("ports")){
                if(p.at("side")=="in"){use(p,true);continue;}
                int id=channel(pos,ids.at(str(p.at("net"))));
                if(legs.contains({pos,id}))w.travelBack[id]=legs.at({pos,id})[0];
                auto rule=p.value("freshness",J::object());
                w.products.push_back({id,probability::distribution(p,w.bonus),rule.value("percent_spoiled",0.),
                    rule.value("always_fresh",false),rule.value("reset_freshness_on_craft",false)});
                if(separate&&w.lane>=0){
                    auto& product=w.products.back();
                    product.grade=gradeId(ir.at("nets").at(nets[id].key).value("quality","normal"));
                    if(p.contains("qualities")){
                        double cdf=0;
                        for(auto& [key,prob]:p.at("qualities").items()){
                            cdf+=prob.get<double>();
                            product.chances.emplace_back(cdf,gradeId(key));
                        }
                        product.chances.back().first=1.;
                    }
                }
                upstream[id]+=p.at("amount").get<double>()*load;
            }
            if(m.contains("fuel"))use(m.at("fuel"),false);
            if(ranges::any_of(w.inputs,[](auto& in){return in.seconds>0;}))pumped.push_back(int(workers.size())-1);
            settle=max(settle,w.interval);
        }
        if(physical){
            groupIds.resize(groups.size());
            vector<vector<double>> service(groups.size());
            for(auto& w:workers)service[w.group].push_back(1./w.interval);
            for(auto& [name,g]:groups){
                groupIds[g]=name;
                auto& rates=service[g];
                ranges::sort(rates,greater<double>{});
                double sum=0;
                int need=0;
                for(double rate:rates){
                    if(sum+eps<targets[g])++need;
                    sum+=rate;
                }
                auto& report=capacities[name];
                report={{"planned",targets[g]},{"available",sum},{"installed",rates.size()}};
                if(sum+eps>=targets[g])report["minimum_active"]=need;
            }
        }
        for(auto& entry:layout.at("startup")){
            int k=channel(entry.value("machine",0),ids.at(str(entry.at("material"))));
            if(auto it=primingChannel.find(entry.value("tank",-1));it!=primingChannel.end())k=it->second;
            auto& f=nets[k];
            if(!relevant.contains(f.key))continue;
            if(f.measured&&entry.contains("machine")&&legs.contains({entry.at("machine").get<int>(),k})){
                bool assigned=false;
                for(auto& w:workers)if(w.machine==entry.at("machine"))
                    for(auto& input:w.inputs)if(input.id==k&&input.seconds>0){
                        input.available+=entry.at("count").get<double>();
                        f.waitingInput+=entry.at("count").get<double>();
                        assigned=hasCharges=true;
                    }
                if(assigned)continue;
            }
            f.charge+=entry.at("kind")=="item"?entry.at("count").get<double>():entry.at("threshold").get<double>();
            hasCharges=true;
        }
        for(int id=0;id<int(nets.size());++id){
            auto& f=nets[id];
            if(!relevant.contains(f.key)){f.feed=f.order=0;continue;}
            hasDemand|=f.order>0;
            if(f.feed>0)f.feed=min(f.feed,max(0.,draw[id]-upstream[id]));
            if(!isfinite(f.lot))f.lot=1;
            if(!f.measured)f.pipeline=draw[id]*f.lag;
            settle=max(settle,f.lag+f.lot/max(1.e-9,f.feed+upstream[id]));
        }
        pumps.resize(nets.size());
        set<int> gated;
        for(int i=0;i<int(workers.size());++i){
            for(auto& input:workers[i].inputs)if(input.seconds>0)pumps[input.id].push_back(i);
            for(auto [k,_]:workers[i].gates)gated.insert(k);
        }
        for(int k=0;k<int(nets.size());++k){
            auto& f=nets[k];
            // All other channels have a constant true primed() predicate.
            if(f.order>0||f.period)priming.push_back(k);
            if(f.life||f.measured||f.cycle||f.floor||f.period||f.charge||f.automatic||
               gated.contains(k)||!pumps[k].empty()||!lanes.empty())continue;
            f.inlet=f.feed>0&&!f.order&&!upstream[k];
            f.outlet=f.order>0&&!f.feed&&!draw[k];
            if(f.inlet||f.outlet)boundaries.push_back(k);
        }
        if(ir.contains("accumulation"))for(auto& fill:ir.at("accumulation")){
            int k=ids.at(str(fill.at("material")));
            nets[k].automatic=true;
            double rate=0;
            for(auto& w:workers)for(auto& p:w.products)if(p.id==k&&
               ranges::any_of(p.draws,[](auto& d){return d.chance()<1;}))rate+=(1+w.bonus)/w.interval;
            if(rate>0)coldLimit=max(coldLimit,4.*fill.at("rolls").get<double>()/rate);
        }
        coldLimit=max(coldLimit,10*settle+longestLife);
    }
    // Count potential completions, output arrivals and separate pump
    // wakes over the requested horizon. Pure boundaries have calendars,
    // so their individual item counts are deliberately not charged.
    int allowance()const{
        double rate=0;
        for(auto& w:workers){
            double per=1.+w.products.size()+(w.interval>w.craft+eps);
            for(auto& in:w.inputs)if(in.seconds>0)per+=1.+(in.seconds>w.interval+eps);
            rate+=per/w.interval;
        }
        for(auto& f:nets){
            if(!f.inlet&&f.feed>0)rate+=f.feed/f.lot;
            if(!f.outlet&&f.order>0)rate+=f.order/f.quantum();
            rate+=2*f.transferRate;
        }
        double work=ceil(runs*(workers.size()+rate*(coldLimit+settle+horizon)));
        // Preserve the previous opportunity on small cases. This estimate
        // schedules work, it is not an upper bound on physical service.
        return int(clamp(work,3000000.,double(numeric_limits<int>::max()-150001)));
    }
};
struct Trial {
    vector<Channel> nets;
    vector<SortLane> lanes;
    int sequence=0,jams=0,cleared=0;
    double longestJam=0,nextSort=unlimited;
    vector<Worker> workers;
    priority_queue<Event,vector<Event>,greater<Event>> pending;
    stop_token stop;
    double now=0,first=-1,ready=-1,window=-1;
    vector<double> unmet;
    int groupsLeft=0;
    double firstDelivery=-1,allActive=-1,referenceStock=-1,firstFinish=-1;
    int events=0,remaining;
    int64_t boundarySlots=0,wakeups=0;
    int coldEvents=0;
    double coldLoss=0;
    vector<double> coldDelivered;
    J checkpoint,windows=J::array();
    vector<double> previous,inventory;
    double worstWindow=1;
    void sampleService(bool start){
        if(start){previous.resize(nets.size());inventory.resize(nets.size());}
        double ratio=1,span=model.horizon/3.;
        J transfers;
        for(size_t k=0;k<nets.size();++k){
            auto& f=nets[k];
            if(!start&&f.order>0)ratio=min(ratio,(f.stats.sent-previous[k])/(span*f.order));
            previous[k]=f.stats.sent;
            if(!f.measured)continue;
            double total=f.stock+f.flying+f.held+f.waitingInput+f.onBelt;
            if(!start)transfers[to_string(f.reader)]=total-inventory[k];
            inventory[k]=total;
        }
        if(!start){
            worstWindow=min(worstWindow,ratio);
            windows.push_back({{"end_seconds",now},{"minimum_delivery",ratio},{"pool_change",move(transfers)}});
        }
    }
    J circulation()const{
        J rows=J::object();
        for(auto& f:nets)if(f.measured){
            auto& r=rows[to_string(f.reader)];
            r={{"material",f.key},{"received",f.received},{"recycle_draw",f.drawn},
               {"stock",f.stock},{"inbound",f.flying},{"outbound",f.onBelt},
               {"waiting_input",f.waitingInput},{"processing",f.held}};
            if(f.aggregate)r["travel_basis"]="path_mean";
            if(f.refillHand)r["unassigned_on_belt"]=f.unassigned;
            if(!f.directSources.empty()){
                r["direct_stock"]=f.directStock;
                r["direct_in_transit"]=f.directFlying;
                r["diverted"]=f.diverted;r["local_use"]=f.localUse;
                r["completions"]=f.completions;
                r["net_growth"]=f.netGrowth;
                r["awaiting_unload"]=f.atOutput;
                r["inbound"]=f.flying-f.atOutput;
                for(auto& w:workers)for(auto& in:w.inputs)if(&nets[in.id]==&f&&in.seconds>0){
                    auto& machine=r["machines"][to_string(w.machine)];
                    machine={{"available",in.available},{"committed",in.enRoute},
                             {"processing",w.busy?in.quantity:0.},{"completed",w.completed}};
                    if(w.launched>=0)machine["first_completion"]=w.launched;
                }
            }
            if(f.deposited>=0)r["first_stock_seconds"]=f.deposited;
            if(f.returned>=0)r["first_pickup_seconds"]=f.returned;
            if(f.reused>=0)r["first_reuse_seconds"]=f.reused;
        }
        return rows;
    }
    // Outstanding order in equivalent seconds. Excess on one output
    // cannot cancel a deficit on another.
    double lost(double duration)const{
        double gap=0;
        for(auto& f:nets)if(f.order>0)gap=max(gap,duration-f.stats.sent/f.order);
        return gap;
    }
    void observeCold(double time){
        if(!checkpoint.is_null()||steady)return;
        flush(time);
        checkpoint={{"seconds",time},{"events",events},{"machines_finished",int(workers.size())-remaining},
                    {"lost_seconds",lost(time)}};
        for(auto& f:nets)if(f.measured)
            checkpoint["pools"][to_string(f.reader)]={{"material",f.key},{"inventory",f.stock},
                {"in_transit",f.onBelt+f.flying},{"processing",f.held},{"waiting_input",f.waitingInput},{"required",f.cycle+f.pipeline+f.floor}};
    }
    // Subscribe to the current blocking predicate. On a co-product jam
    // every still occupied output matters, not just the last failed one.
    const Model& model;
    vector<set<int>> waiters;
    map<int,vector<int>> laneUsers;
    set<int> awake,later,pumping;
    int cursor=-1;
    void schedule(int id){
        if(!workers[id].busy)(id<=cursor?later:awake).insert(id);
    }
    void changed(int k){
        for(int i:waiters[k])schedule(i);
        waiters[k].clear();
        for(int i:model.pumps[k])pumping.insert(i);
    }
    void alarm(int k,int64_t n){
        auto& f=nets[k];
        double due=max(now,f.at(n));
        if(due+eps<f.wake){
            f.wake=due;
            pending.push({due,f.inlet?supply:dispatch,k});
        }
    }
    void settleBoundary(int k,double time){
        auto& f=nets[k];
        int64_t end=f.due(time),slots=end-f.count;
        if(slots<=0)return;
        boundarySlots+=slots;
        double firstAt=f.at(f.count+1);
        f.count=end;
        if(f.inlet){
            double room=max(0.,min(f.capacity,f.stop)-f.stock);
            f.stock+=f.lot*min(double(slots),floor((room+eps)/f.lot));
            f.stats.peak=max(f.stats.peak,f.stock);
            return;
        }
        double q=f.quantum(),n=min(double(slots),floor((f.stock+eps)/q));
        if(n>0){
            if(firstDelivery<0||firstAt<firstDelivery)firstDelivery=firstAt;
            f.take(q*n,firstAt);f.stats.sent+=q*n;f.seen=true;
            if(f.serviceWait>=0){
                f.stats.longest=max(f.stats.longest,firstAt-f.serviceWait);
                ++f.stats.recoveries;f.serviceWait=-1;
            }
        }
        if(steady&&n<slots&&f.serviceWait<0){
            ++f.stats.stops;f.serviceWait=firstAt+n*f.periodSeconds();
        }
    }
    void flush(double time){
        for(int k:model.boundaries)settleBoundary(k,time+eps);
    }
    bool steady=false,truncated=false,paused=false;
    Trial(const Model& m,int run,stop_token cancel):nets(m.nets),lanes(m.lanes),workers(m.workers),stop(cancel),remaining(int(workers.size())),model(m),waiters(nets.size()){
        unmet=m.targets;groupsLeft=int(unmet.size());
        // Separate streams keep each machine's first, second, ... drops
        // identical when only transport time or another machine changes.
        int id=0;
        for(auto& w:workers){
            seed_seq seq{m.seed,run,++id};
            w.rng.seed(seq);
            if(w.lane>=0)laneUsers[w.lane].push_back(id-1);
            if(w.lane>=0)w.qualityRng.seed(uint64_t(m.seed)^uint64_t(run)<<32^uint64_t(id)*0x9e3779b97f4a7c15ULL);
        }
        for(int i=0;i<int(workers.size());++i)awake.insert(i);
        pumping.insert(m.pumped.begin(),m.pumped.end());
        if(!m.pumped.empty())pending.push({0,resume,-1});
        double firstBoundary=unlimited;
        for(int k:m.boundaries)firstBoundary=min(firstBoundary,nets[k].epoch());
        if(isfinite(firstBoundary))pending.push({firstBoundary,resume,-1});
        for(int i=0;i<int(nets.size());++i){
            auto& f=nets[i];
            if(f.feed>0&&!f.inlet)pending.push({f.lag+f.lot/f.feed,supply,i});
            if(f.charge>0){f.flying+=f.charge;pending.push({f.lag,arrival,i,f.charge,f.life?f.life:unlimited});}
            if(f.order>0&&!f.outlet)pending.push({f.deliveredAt(1),dispatch,i});
        }
    }
    void wait(Worker& w,int id,bool jam){
        if(!steady||w.waiting>=0)return;
        w.waiting=id;w.jam=jam;w.since=now;
        auto& stats=nets[id].stats;
        if(jam)++stats.blocks;else ++stats.stops;
    }
    void recovered(Worker& w){
        if(w.waiting<0)return;
        auto& stats=nets[w.waiting].stats;
        stats.longest=max(stats.longest,now-w.since);
        ++stats.recoveries;w.waiting=-1;
    }
    double enqueue(int index,double due,const Output& b){
        auto& lane=lanes[index];
        double q=clamp(lane.capacity-lane.occupied,0.,b.amount);
        if(q<=eps)return 0;
        lane.line.push({due,sequence++,{b.id,q,b.expires,b.grade}});
        lane.occupied+=q;
        nextSort=min(nextSort,due);
        return q;
    }
    void sort(){
        if(nextSort>now+eps)return;
        nextSort=unlimited;
        // A downstream withdrawal frees the preceding conveyor on this
        // event. Nothing can overtake a blocked head at the same splitter.
        for(auto& lane:views::reverse(lanes)){
            while(!lane.line.empty()){
                auto packet=lane.line.top();
                double releaseAt=max(lane.freeAt,packet.due);
                if(releaseAt>now+eps){nextSort=min(nextSort,releaseAt);break;}
                auto& b=packet.cargo;
                double q;
                if(lane.next>=0&&(lane.item!=b.id||(lane.grade>=0&&lane.grade!=b.grade))){
                    q=enqueue(lane.next,now+lane.travel,b);
                }else{
                    auto& f=nets[b.id];
                    q=clamp(f.capacity-f.stock-f.flying,0.,b.amount);
                    if(q>eps){
                        f.flying+=q;
                        pending.push({now+f.lag,arrival,b.id,q,b.expires});
                    }
                }
                if(q<=eps){
                    if(steady&&lane.blockedAt<0){lane.blockedAt=now;++jams;}
                    nextSort=now;break;
                }
                lane.freeAt=(lane.blockedAt>=0?now:releaseAt)+q/lane.speed;
                if(lane.blockedAt>=0){
                    longestJam=max(longestJam,now-lane.blockedAt);
                    ++cleared;lane.blockedAt=-1;
                }
                lane.line.pop();lane.occupied-=q;
                for(int id:laneUsers[int(&lane-lanes.data())])schedule(id);
                if((b.amount-=q)>eps)lane.line.push(packet);
            }
        }
    }
    bool release(Worker& w){
        int blocked=-1;
        int id=int(&w-workers.data());
        for(auto& b:w.batch){
            auto& f=nets[b.id];
            if(b.amount<=eps)continue;
            if(b.expires<=now+eps){
                f.stats.expired+=b.amount;b.amount=0;continue;
            }
            if(f.directSources.contains(w.machine)){
                double q=clamp(f.directCapacity-f.directStock-f.directFlying,0.,b.amount);
                if(q>eps){
                    f.directFlying+=q;b.amount-=q;
                    pending.push({now+f.directLag,directArrival,b.id,q});
                }
                if(b.amount>eps){blocked=b.id;waiters[b.id].insert(id);}
                continue;
            }
            if(w.lane>=0){
                b.amount-=enqueue(w.lane,now+w.travel,b);
                if(b.amount>eps){blocked=b.id;waiters[b.id].insert(id);break;}
                continue;
            }
            if(f.outlet)settleBoundary(b.id,cursor<0?now-eps:now+eps);
            // A large craft can unload over several pickups. A blocked
            // sibling holds the worker, not the already delivered items.
            double q=clamp(f.capacity-f.stock-f.flying,0.,b.amount);
            if(q>eps){
                f.flying+=q;b.amount-=q;
                double travel=w.travelBack.contains(b.id)?w.travelBack.at(b.id):f.lag;
                // A completion is not an instantaneous deposit into a shared
                // box. Serialize the actual output hands before competing
                // intakes can claim any of the returned lot.
                if(auto it=w.unloaders.find(b.id);it!=w.unloaders.end()&&f.aggregate){
                    auto& a=it->second;
                    if(!(a.hand>=1&&a.rate>0))throw runtime_error("Invalid return arm");
                    // Keep one outstanding swing per arm even for large
                    // modded batches. Homogeneous, nonperishable lots only.
                    if(a.waiting<=eps)
                        pending.push({max(now,a.next),unload,id,0,unlimited,b.id});
                    a.waiting+=q;f.atOutput+=q;
                }else pending.push({now+travel,arrival,b.id,q,b.expires});
            }
            if(b.amount>eps){
                blocked=b.id;waiters[b.id].insert(id);
                if(f.outlet&&f.stock+eps>=f.quantum())alarm(b.id,f.count+1);
            }
        }
        if(blocked>=0){wait(w,blocked,true);return false;}
        recovered(w);
        w.batch.clear();
        return true;
    }
    // A long return belt delays arrivals without changing the cycle
    // period. Read the belt only until pickup. A completed pickup is no
    // longer on the red wire, even when the recipe is still waiting.
    void receive(Worker& w){
        for(auto& in:w.inputs)if(in.seconds>0){
            auto& f=nets[in.id];
            while(!in.inbound.empty()&&in.inbound.front().first<=now+eps){
                double q=in.inbound.front().second;
                in.inbound.pop_front();in.enRoute-=q;f.onBelt-=q;
                in.returned=true;
                if(f.returned<0)f.returned=now;
                in.available+=q;f.waitingInput+=q;
            }
        }
    }
    void replenish(Worker& w,Intake& in){
        if(in.seconds>0&&in.nextSend<=now+eps){
            auto& f=nets[in.id];
            double q=in.quantity,interval=w.interval;
            if(in.hand){
                double committed=in.available+in.enRoute;
                auto it=w.unloaders.find(in.id);
                if(committed+(it==w.unloaders.end()?0.:it->second.waiting)+eps>=in.trigger)return;
                q=floor(min({in.hand,in.limit-committed,f.stock})+eps);
                if(q<1)return;
                interval=in.hand/in.rate;
            }else if(in.available+eps>=in.quantity||in.inbound.size()>=ceil(in.seconds/w.interval))return;
            if(!f.enabled(in.gate))return;
            if(f.refillHand){
                if(f.unassigned+eps<q)return;
                f.unassigned-=q;
            }else{
                if(f.stock+eps<q)return;
                f.take(q,now);changed(in.id);
                f.drawn+=q;f.onBelt+=q;
            }
            in.enRoute+=q;
            in.inbound.emplace_back(now+in.seconds,q);
            in.nextSend=now+interval;
            pending.push({in.inbound.back().first,resume,int(&w-workers.data())});
            if(in.nextSend<in.inbound.back().first-eps)pending.push({in.nextSend,resume,int(&w-workers.data())});
        }
    }
    void begin(Worker& w){
        ++wakeups;
        int id=int(&w-workers.data());
        if(w.busy||(!w.batch.empty()&&!release(w)))return;
        if(now+eps<w.nextStart)return;
        if(paused&&!w.aging&&ranges::any_of(w.inputs,[&](auto& u){return nets[u.id].life>0;}))return;
        for(auto [key,limit]:w.gates){
            auto& f=nets[key];
            if(f.stock+(f.life?f.flying:0)>=limit-eps){
                if(steady&&!w.controlled)++f.stats.controls;
                waiters[key].insert(id);w.controlled=true;
                return;
            }
        }
        w.controlled=false;
        for(auto& input:w.inputs){
            auto& f=nets[input.id];
            if(input.seconds>0){
                if(input.available+eps<input.quantity){wait(w,input.id,false);return;}
                continue;
            }
            if(f.inlet)settleBoundary(input.id,now+eps);
            double required=input.quantity-(input.gate.local?min(input.quantity,f.directStock):0.);
            if(required>eps&&input.gate.local&&f.pilotRate){
                // The local branch and the bypass feed the same physical
                // belt. A craft cannot reach back into the source chest.
                waiters[input.id].insert(id);
                wait(w,input.id,false);return;
            }
            if(required>eps&&(f.stock+eps<required||!f.enabled(input.gate))){
                waiters[input.id].insert(id);
                if(f.inlet&&f.stock+eps<input.quantity){
                    double lots=ceil((input.quantity-f.stock-eps)/f.lot);
                    if(f.stock+lots*f.lot<=min(f.capacity,f.stop)+eps)
                        alarm(input.id,f.count+int64_t(lots));
                }
                wait(w,input.id,false);return;
            }
        }
        recovered(w);
        double weight=0,fresh=0,mature=0;
        for(auto& input:w.inputs){
            auto& f=nets[input.id];
            if(input.seconds>0){
                input.available-=input.quantity;f.waitingInput-=input.quantity;
                if(input.returned&&f.reused<0)f.reused=now;
                pumping.insert(id);
                f.held+=input.quantity;
                weight+=input.ingredient;fresh+=input.ingredient;
                continue;
            }
            double direct=input.gate.local?min(input.ingredient,f.directStock):0.;
            if(input.gate.local)f.localUse+=input.quantity;
            f.directStock-=direct;
            double share=input.ingredient>direct?f.take(input.ingredient-direct,now):1.;
            if(input.quantity>input.ingredient)f.take(input.quantity-input.ingredient,now);
            if(!f.inlet)changed(input.id);
            if(input.gate.pilot&&direct+eps<input.quantity)f.credit=0;
            if(f.cycle&&(!f.measured||w.travelBack.contains(input.id)))f.held+=input.quantity;
            if(f.life&&input.ingredient){
                weight+=input.ingredient;fresh+=input.ingredient*share;
                if(w.aging)mature=share*f.life;
            }
        }
        if(first<0&&ranges::any_of(w.inputs,[&](auto& in){return nets[in.id].automatic;}))first=now;
        w.busy=true;
        // The planned load spaces starts. A lightly loaded machine can
        // unload a completed batch during the idle part of that interval.
        // A delayed start never earns credit for extra future crafts.
        double finish=now+(w.aging?w.interval:w.craft);
        w.nextStart=now+w.interval;
        if(w.nextStart>finish+eps)pending.push({w.nextStart,resume,id});
        double inherited=weight>0?fresh/weight:1.;
        auto uniform=[&](){return double(w.rng()>>11)*0x1.0p-53;};
        w.progress+=w.bonus;
        int additional=int(floor(w.progress+1.e-10));w.progress-=additional;
        vector<double> counts(w.products.size(),0.);
        for(int j=0;j<=additional;++j){
            double common=uniform();
            for(size_t i=0;i<w.products.size();++i)for(auto& d:w.products[i].draws)
                counts[i]+=d.sample(j>0,common,uniform);
        }
        for(size_t i=0;i<w.products.size();++i)if(counts[i]>eps){
            auto& p=w.products[i];auto& f=nets[p.id];
            double expires=unlimited;
            if(f.life){
                double atOutput=freshness::product(inherited,w.craft,f.life,p.fixedSpoil,p.fresh,p.reset);
                if(atOutput<=0){f.stats.expired+=counts[i];continue;}
                expires=finish+atOutput*f.life;
                pending.push({expires,expiry,p.id});
            }
            if(w.aging){
                // Concurrent stacks mature in the chest. Its aggregate
                // service interval is not a bacterium's remaining life.
                f.flying+=counts[i];
                pending.push({now+mature+f.lag,arrival,p.id,counts[i],expires});
            }else if(!p.chances.empty()){
                // A quality roll never changes the shared co-product draw.
                // Keep its identity until the correct splitter removes it.
                for(double n=counts[i];n>eps;n-=1){
                    double draw=double(w.qualityRng()>>11)*0x1.0p-53;
                    auto grade=ranges::find_if(p.chances,[&](auto v){return draw<v.first;})->second;
                    w.batch.push_back({p.id,min(1.,n),expires,grade});
                }
            }else w.batch.push_back({p.id,counts[i],expires,p.grade});
        }
        pending.push({finish,completion,int(&w-workers.data())});
    }
    void deliver(int k){
        auto& f=nets[k];
        double quantum=f.capacity>0?min(1.,f.capacity):1.;
        pending.push({f.deliveredAt(++f.deliveries+1),dispatch,k});
        if(paused&&f.life)return;
        double protectedStock=f.floor;
        // The measured controller sees its actual reader, not remote
        // machine slots or the planner's estimate of pipeline inventory.
        if(!f.measured&&f.period)protectedStock+=f.cycle+f.pipeline-f.held-f.flying-f.onBelt;
        if(f.stock+eps>=quantum&&f.enabled({protectedStock,false,f.exportCredit})){
            if(firstDelivery<0)firstDelivery=now;
            f.take(quantum,now);f.stats.sent+=quantum;f.seen=true;
            if(f.exportCredit)f.credit=0;
            if(f.serviceWait>=0){
                f.stats.longest=max(f.stats.longest,now-f.serviceWait);
                ++f.stats.recoveries;f.serviceWait=-1;
            }
        }else if(steady&&f.serviceWait<0){++f.stats.stops;f.serviceWait=now;}
    }
    void handle(const Event& e){
        if(e.kind==unload){
            int k=e.channel;
            auto& w=workers.at(e.id);
            auto& a=w.unloaders.at(k);
            double q=min(a.waiting,a.hand);
            a.waiting-=q;nets[k].atOutput-=q;
            pending.push({now+w.travelBack.at(k),arrival,k,q});
            a.next=now+a.hand/a.rate;
            if(a.waiting>eps)pending.push({a.next,unload,e.id,0,unlimited,k});
            changed(k);
            return;
        }
        if(e.kind==resume){
            if(e.id>=0){
                schedule(e.id);
                if(!model.pumped.empty())pumping.insert(e.id);
            }
            return;
        }
        if(e.kind==completion){
            auto& w=workers.at(e.id);w.busy=false;
            ++w.completed;
            if(!w.finished){
                w.launched=now;
                w.finished=true;
                if(firstFinish<0)firstFinish=now;
                if(!--remaining)allActive=now;
                double& q=unmet[w.group];
                if(q>0){
                    q-=1./w.interval;
                    if(q<=eps){q=0;--groupsLeft;}
                }
            }
            for(auto& p:w.inputs)if(nets[p.id].cycle&&(!nets[p.id].measured||w.travelBack.contains(p.id)))
                nets[p.id].held-=p.quantity;
            for(int k:w.growth){
                auto& f=nets[k];
                ++f.credit;++f.completions;
                for(auto& p:w.inputs)if(p.id==k)f.netGrowth-=p.quantity;
                for(auto& b:w.batch)if(b.id==k)f.netGrowth+=b.amount;
                changed(k);
            }
            if(release(w))schedule(e.id);
        }else if((e.kind==supply&&nets[e.id].inlet)||(e.kind==dispatch&&nets[e.id].outlet)){
            auto& f=nets[e.id];
            if(e.at!=f.wake)return;
            f.wake=unlimited;
            settleBoundary(e.id,now+eps);
            changed(e.id);
        }else if(e.kind==dispatch){deliver(e.id);changed(e.id);}
        else{
            auto& f=nets.at(e.id);
            changed(e.id);
            if(e.kind==expiry){f.purge(now);return;}
            if(e.kind==directArrival){f.directFlying-=e.amount;f.directStock+=e.amount;return;}
            if(f.outlet)settleBoundary(e.id,now-eps);
            double q=e.amount,expires=e.expires;
            if(e.kind==supply){
                q=f.lot;
                pending.push({f.suppliedAt(++f.supplies+1),supply,e.id});
                if(f.stock+q>min(f.capacity,f.stop)+eps)return;
                if(f.life)expires=now+f.life*f.entry-f.lag;
            }else f.flying=max(0.,f.flying-q);
            if(expires<=now+eps&&!f.maturation){f.stats.expired+=q;return;}
            f.add(q,expires);
            if(f.measured){
                f.received+=q;
                if(f.deposited<0)f.deposited=now;
            }
            if(f.outlet&&(!f.seen||!waiters[e.id].empty())&&f.stock+eps>=f.quantum())
                alarm(e.id,f.count+1);
            if(f.life&&!f.maturation&&e.kind==supply)pending.push({expires,expiry,e.id});
            f.stats.peak=max(f.stats.peak,f.stock);
        }
    }
    void advance(const Model& m,int budget,double until=0,bool startupOnly=false){
        double end=until>0?until:m.coldLimit;
        // An independent startup observation ends after one settling
        // interval (or earlier if primed). No extra event, no RNG replay.
        double probe=startupOnly?end:min(end,m.settle);
        auto after=[](const Event& a,const Event& b){
            return tie(a.kind,a.id,a.at)>tie(b.kind,b.id,b.at);
        };
        priority_queue<Event,vector<Event>,decltype(after)> simultaneous(after);
        while(!pending.empty()&&pending.top().at<=end+eps){
            if(checkpoint.is_null()&&pending.top().at>probe+eps)observeCold(probe);
            // Sample cumulative counts without adding any machine wakes.
            if(!previous.empty())while(windows.size()<3){
                double at=window+(windows.size()+1)*(m.horizon/3.);
                if(at>=pending.top().at-eps)break;
                now=at;flush(at);sampleService(false);
            }
            now=pending.top().at;
            // Resolve the entire timestamp in causal order. Rounding
            // differences smaller than eps cannot let the outlet clock
            // overtake a simultaneous arrival or machine completion.
            do{
                if(events>=budget){truncated=true;return;}
                ++events;
                if(!(events%4096)&&stop.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
                while(!pending.empty()&&pending.top().at<=now+eps){
                    simultaneous.push(pending.top());pending.pop();
                }
                auto e=simultaneous.top();simultaneous.pop();handle(e);
            }while(!simultaneous.empty()||(!pending.empty()&&pending.top().at<=now+eps));
            for(int i:pumping)receive(workers[i]);
            // A chest-to-belt inserter runs without a downstream request.
            // Its loose cargo belongs to the belt exactly once, even after
            // assignment. Charge the full swing for a partial pickup.
            for(int k:m.refills){
                auto& f=nets[k];
                if(f.nextRefill>now+eps||f.onBelt+eps>=f.refillBelow)continue;
                double q=floor(min({f.stock,f.refillHand,f.refillCapacity-f.onBelt})+eps);
                if(q<1)continue;
                f.take(q,now);f.onBelt+=q;f.unassigned+=q;f.drawn+=q;changed(k);
                f.nextRefill=now+f.refillHand/f.refillRate;
                pending.push({f.nextRefill,resume,-1});
            }
            // Debit at pickup. The item stays committed until it arrives,
            // even if another producer satisfies a demand in the meantime.
            for(int k:m.pilots){
                auto& f=nets[k];
                if(f.nextPilot>now+eps||!f.enabled({f.threshold,false,true}))continue;
                double q=floor(min({f.period/2,f.stock,f.directCapacity-f.directStock-f.directFlying})+eps);
                if(q<1)continue;
                f.take(q,now);f.credit=0;f.diverted+=q;f.directFlying+=q;changed(k);
                f.nextPilot=now+f.period/2/f.pilotRate;
                pending.push({f.nextPilot,resume,-1});
                pending.push({now+f.directLag,directArrival,k,q});
            }
            for(int id:m.transfers)if(auto& source=nets[id];source.nextTransfer<=now+eps&&
               source.stock>=1&&source.enabled({source.threshold,false,true})){
                auto& dest=nets.at(source.to);
                double q=floor(min({source.stock,source.hand,dest.capacity-dest.stock-dest.flying}));
                if(q<1)continue;
                source.take(q,now);source.credit=0;changed(id);
                dest.flying+=q;
                pending.push({now+source.transferTime,arrival,source.to,q,unlimited});
                source.nextTransfer=now+q/source.transferRate;
                pending.push({source.nextTransfer,resume,-1});
            }
            if(!lanes.empty())sort();
            while(!awake.empty()){
                cursor=*awake.begin();awake.erase(awake.begin());
                begin(workers[cursor]);
            }
            cursor=-1;
            auto active=move(pumping);pumping.clear();
            // Visit competing intakes in installed belt order. Independent
            // ordinary channels retain their existing deterministic order.
            vector<tuple<int,int,int,int>> ordered;
            for(int i:active){
                auto& w=workers[i];
                for(int j=0;j<int(w.inputs.size());++j){
                    auto& in=w.inputs[j];
                    if(in.pickupOrder)ordered.emplace_back(in.id,in.pickupOrder,i,j);
                    else replenish(w,in);
                }
            }
            ranges::sort(ordered);
            for(auto [net,rank,i,j]:ordered)replenish(workers[i],workers[i].inputs[j]);
            awake.merge(later);later.clear();
            if(isfinite(nextSort)&&nextSort>now+eps&&(pending.empty()||pending.top().at>nextSort+eps))
                pending.push({nextSort,resume,-1});
            if(startupOnly){
                if(groupsLeft==0&&ready<0)ready=now;
                continue;
            }
            // Enough distinct installed capacity has fired and every
            // external order has seen product. This opens an observation
            // window, it does not prove sustained service or full buffers.
            bool full=(referenceStock<0||!m.physical||!m.hasDemand)&&
                      ranges::all_of(m.priming,[&](int k){return nets[k].primed();});
            if(referenceStock<0&&full)referenceStock=now;
            bool service=m.physical&&m.hasDemand;
            if(ready<0&&(service?groupsLeft==0&&ranges::all_of(m.priming,[&](int k){
                return nets[k].order<=0||nets[k].seen;
            }):remaining==0&&full)){
                ready=now;window=now+m.settle;
                end=window;
                pending.push({window,resume,-1});
            }
            if(!steady&&ready>=0&&now>=window-eps){
                observeCold(now);
                flush(now);coldEvents=events;coldLoss=lost(now);
                for(auto& f:nets)if(f.order>0)coldDelivered.push_back(f.stats.sent/f.order);
                steady=true;end=window+m.horizon;
                for(auto& f:nets){f.stats={};f.stats.peak=f.stock;}
                if(service)sampleService(true);
            }
        }
        if(checkpoint.is_null())observeCold(probe);
        if(!previous.empty())while(windows.size()<3){
            now=window+(windows.size()+1)*(m.horizon/3.);
            flush(now);sampleService(false);
        }
        now=end;flush(now);
        if(steady){
            for(auto& w:workers)if(w.waiting>=0){
                auto& stats=nets[w.waiting].stats;
                stats.longest=max(stats.longest,now-w.since);
            }
            for(auto& f:nets)if(f.serviceWait>=0)f.stats.longest=max(f.stats.longest,now-f.serviceWait);
        }
    }
    // Separate stress window. Keep production and cleanup connected, stop
    // drawing perishable goods for a lifetime, then resume demand. Do not
    // count deliberately expired stock as loss during normal operation.
    J restart(const Model& m,int allowance){
        int start=events,limit=start+min(150000,allowance);
        double lifetime=0;
        for(auto& f:nets){
            f.stats={};
            if(!f.maturation)lifetime=max(lifetime,f.life);
        }
        if(lifetime<=0)return nullptr;
        paused=true;
        pending.push({now+lifetime+m.settle,resume,-1});
        advance(m,limit,now+lifetime+m.settle);
        paused=false;
        for(auto& f:nets)f.served=false;
        if(!truncated){
            for(auto& w:workers)begin(w);
            advance(m,limit,now+4*m.settle+1.);
        }
        bool restored=true,hazard=false;
        double expired=0;
        int controls=0;
        for(auto& f:nets)if(f.life&&!f.maturation){
            expired+=f.stats.expired;
            restored&=f.served;
            hazard|=f.hatches&&f.stats.expired>eps;
            controls+=f.stats.controls;
        }
        J test={{"pause_seconds",lifetime+m.settle},{"observation_seconds",4*m.settle+1.},
                {"events",events-start},{"truncated",truncated}};
        // This inventory simulation cannot resolve hostile entities or
        // damage. New pickups alone are not evidence of a safe restart.
        if(hazard)test["hatch_risk"]=true;
        if(!truncated)test.update(J{{"expired",expired},{"restarted",restored&&!hazard},{"controls",controls}});
        return test;
    }
};
struct Summary {
    int dry=0,blocked=0,recovered=0,unresolved=0,spoiled=0,controlled=0;
    double peak=0,longest=0,expired=0,sent=0;
    void add(const Sample& s){
        dry+=s.stops>0;blocked+=s.blocks>0;recovered+=s.recoveries>0;
        unresolved+=s.stops+s.blocks>s.recoveries;spoiled+=s.expired>0;controlled+=s.controls>0;
        peak=max(peak,s.peak);longest=max(longest,s.longest);expired+=s.expired;sent+=s.sent;
    }
};
}
J startupWindow(const J& ir,const J& layout,const Routes& routes,double seconds,int budget,stop_token stop){
    Model m(ir,layout,routes);
    Trial t(m,0,stop);
    t.advance(m,max(0,budget),seconds,true);
    J q={{"scope","startup_only"},{"truncated",t.truncated},{"events",t.events},
         {"seed",m.seed},{"requested_seconds",seconds},{"machines",m.workers.size()}};
    if(!t.truncated)q["startup_observation"]=move(t.checkpoint);
    return q;
}
J allocationWindow(const J& layout,const string& key,int budget,stop_token stop){
    auto& ir=layout.at("ir");
    Model m(ir,layout,measuredRoutes(ir,layout));
    J outlets=J::object();
    // Receiving service and requested production are different quantities.
    // Only physical coproduct outlets are open in this scenario. Keep
    // every production target, local consumer, feed and reserve intact.
    for(auto& row:layout.at("retention"))if(row.contains("outlet_service")){
        string name=row.at("material");
        if(ir.at("nets").at(name).value("surplus",0.)<=eps)continue;
        double capacity=0;
        for(auto& port:layout.at("ports"))
            if(port.at("role")=="output"&&port.at("item")==name)
                capacity+=port.at("capacity").get<double>();
        for(auto& f:m.nets)if(f.key==name&&f.order>0){
            double service=min(capacity,row.at("outlet_service").get<double>());
            if(service<=f.order)continue;
            f.acceptance=service;
            outlets[name]={{"target",f.order},{"acceptance",service}};
        }
    }
    // Observe acquisition and reinvestment on the same clock. The caller
    // charges all events, including censored trials, to the existing pool.
    double seconds=2*m.coldLimit;
    Trial t(m,0,stop);
    t.advance(m,budget,seconds,true);
    J q={{"scope","accepting_surplus"},{"outlets",move(outlets)},{"seconds",seconds},
         {"events",t.events},{"seed",m.seed},{"truncated",t.truncated}};
    if(t.truncated)return q;
    for(auto& f:t.nets){
        if(f.order>0)q["delivered"][f.key]=f.stats.sent;
        if(f.key==key&&f.pilotRate>0)
            q["pool"]=t.circulation().at(to_string(f.reader));
    }
    return q;
}
// Conditional projection of the installed net. Retain the actual seed,
// directed transfers, travel, capacity, controls and service clocks.
// Other ingredients are assumed available and other products accepted.
// Surplus stays in the finite loop. Never substitute this for a plant run.
J returnWindow(const J& ir,const J& layout,const Routes& routes,int budget,stop_token stop,bool paired){
    Model m(ir,layout,routes);
    if(paired)budget=min(budget,m.allowance())/2;
    if(!m.physical||budget<=0||ir.contains("accumulation"))return {};
    vector<Worker> kept;
    set<int> groups;
    for(auto& w:m.workers){
        auto inside=[&](auto& port){return m.nets[port.id].measured;};
        if(!ranges::any_of(w.products,inside))continue;
        if(!ranges::any_of(w.inputs,inside)||w.lane>=0||w.aging)return {};
        erase_if(w.inputs,[&](auto& port){return !inside(port);});
        erase_if(w.products,[&](auto& port){return !inside(port);});
        erase_if(w.gates,[&](auto& gate){return !m.nets[gate.first].measured;});
        erase_if(w.growth,[&](int k){return !m.nets[k].measured;});
        groups.insert(w.group);
        kept.push_back(move(w));
    }
    if(kept.empty())return {};
    m.workers=move(kept);
    m.pumped.clear();m.pumps.assign(m.nets.size(),{});
    m.lanes.clear();m.boundaries.clear();
    for(auto& f:m.nets){
        if(f.measured&&(f.life||f.feed))return {};
        if(!f.measured)f=Channel{};
        f.order=0;
    }
    map<int,int> index;
    vector<double> targets;
    for(int g:groups){index[g]=int(targets.size());targets.push_back(m.targets.at(g));}
    m.targets=move(targets);
    for(int i=0;i<int(m.workers.size());++i){
        auto& w=m.workers[i];w.group=index.at(w.group);
        for(auto& in:w.inputs)if(in.seconds>0)m.pumps[in.id].push_back(i);
        m.pumped.push_back(i);
    }
    Trial t(m,0,stop);
    t.advance(m,budget,m.coldLimit,true);
    J report={{"scope","closed_returns_only"},{"events",t.events},{"observed_seconds",t.now},
              {"truncated",t.truncated},{"machines",m.workers.size()},{"circulation",t.circulation()}};
    if(t.ready>=0)report["activated_capacity_seconds"]=t.ready;
    if(t.allActive>=0)report["all_machines_seconds"]=t.allActive;
    return report;
}
J simulate(const J& ir,const J& layout,const Routes& routes,stop_token stop,int budget){
    Model m(ir,layout,routes);
    vector<Summary> stats(m.nets.size());
    int events=0,count=0,ready=0,first=0,unresolved=0,dry=0,blocked=0,spoiled=0,recovered=0;
    int jams=0,cleared=0;
    double longestJam=0;
    double worstWindow=1;
    double startup=0,ramp=0,warmLoss=0,steadyLoss=0;
    int64_t wakes=0,slots=0;
    int coldEvents=0;
    J phases=J::array();
    int automatic=m.allowance();
    budget=budget==automaticEvents?automatic:clamp(budget,0,automatic);
    bool truncated=false;
    J restart;
    // The finite budget is deterministic. Never count a truncated sample
    // as a pass, failure, or completed observation of the chosen horizon.
    for(int i=0;i<m.runs;++i){
        if(stop.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
        Trial t(m,i,stop);
        t.advance(m,budget-events);
        events+=t.events;
        wakes+=t.wakeups;slots+=t.boundarySlots;
        coldEvents+=t.steady?t.coldEvents:t.events;
        J phase={{"sample",i},{"observed_seconds",t.now},{"events",t.events},
                 {"cold",t.steady?"primed":t.truncated?"incomplete":"limit"},
                 {"steady",!t.steady?"not_started":t.truncated?"incomplete":"complete"}};
        if(m.physical){
            phase["circulation"]=t.circulation();
            if(!t.windows.empty())phase["windows"]=move(t.windows);
            worstWindow=min(worstWindow,t.worstWindow);
        }
        if(t.firstFinish>=0)phase["first_finish_seconds"]=t.firstFinish;
        if(t.firstDelivery>=0)phase["first_delivery_seconds"]=t.firstDelivery;
        if(t.allActive>=0)phase["all_machines_seconds"]=t.allActive;
        if(t.referenceStock>=0)phase["reference_stock_seconds"]=t.referenceStock;
        phase["unobserved_groups"]=t.groupsLeft;
        if(m.physical)for(size_t g=0;g<t.unmet.size();++g)if(t.unmet[g]>eps)
            phase["unobserved_capacity"][m.groupIds[g]]=t.unmet[g];
        if(!t.checkpoint.is_null())phase["startup_observation"]=move(t.checkpoint);
        if(t.steady){
            phase["ready_seconds"]=t.ready;phase["window_start"]=t.window;
            phase["startup_loss_seconds"]=t.coldLoss;
            size_t i=0;
            for(auto& f:t.nets)if(f.order>0)
                phase["outlet_service"].push_back(J::array({t.coldDelivered.at(i++),f.stats.sent/f.order}));
        }
        phases.push_back(move(phase));
        if(t.truncated){truncated=true;break;}
        ++count;
        if(t.first>=0){++first;startup+=t.first;}
        if(!t.steady)continue;
        ++ready;ramp+=t.ready;
        double gap=t.lost(m.horizon);
        phases.back()["steady_loss_seconds"]=gap;
        warmLoss+=t.coldLoss;steadyLoss+=gap;
        jams+=t.jams;cleared+=t.cleared;
        longestJam=max(longestJam,t.longestJam);
        for(auto& lane:t.lanes)if(lane.blockedAt>=0)longestJam=max(longestJam,t.now-lane.blockedAt);
        bool anyDry=false,anyBlock=t.jams>0,stuck=t.jams>t.cleared,loss=false,restored=t.cleared>0;
        for(int k=0;k<int(t.nets.size());++k){
            auto& s=t.nets[k].stats;
            stats[k].add(s);
            anyDry|=s.stops>0;anyBlock|=s.blocks>0;loss|=s.expired>0;
            stuck|=s.recoveries<s.stops+s.blocks||(t.nets[k].hatches&&s.expired>eps);
            restored|=s.recoveries>0;
        }
        dry+=anyDry;blocked+=anyBlock;spoiled+=loss;unresolved+=stuck;recovered+=restored;
        if(ready==1&&m.longestLife>0){
            restart=t.restart(m,budget-events);
            if(!restart.is_null())events+=restart.at("events").get<int>();
        }
    }
    J report={{"seed",m.seed},{"requested",m.runs},{"trials",count},{"steady",ready},{"truncated",truncated},
              {"events",events},{"machines",m.workers.size()},{"seconds",m.horizon},{"cold_limit",m.coldLimit},
              {"requires_charge",m.hasCharges},{"shortage",dry},{"blocked",blocked},{"spoiled",spoiled},
              {"recovered",recovered},{"pending",unresolved},{"materials",J::object()}};
    if(m.physical){
        report["service_model"]="installed-return";
        report["service_capacity"]=move(m.capacities);
    }
    report["phases"]=move(phases);
    // Unspent allowance belongs to the comparison, not the observation.
    // A completed run must replay identically with a fresh allowance.
    report["work"]={{"automatic_events",automatic},{"cold_events",coldEvents},{"steady_events",events-coldEvents},
                    {"boundary_slots",slots},{"machine_wakeups",wakes}};
    if(truncated){
        report["work"]["budget"]=budget;
        report["work"]["stop"]=budget<automatic?"event_limit":"estimated_work_exhausted";
    }
    if(ready==m.runs&&!truncated){
        if(m.physical&&m.hasDemand)report["minimum_window_delivery"]=worstWindow;
        report["effective_loss_seconds"]=(warmLoss+steadyLoss)/ready;
        report["startup_loss_seconds"]=warmLoss/ready;
        report["steady_loss_seconds"]=steadyLoss/ready;
    }
    if(first)report["first_batch_seconds"]=startup/first;
    if(!m.lanes.empty())report["sorting"]={{"blocked",jams},{"recovered",cleared},
        {"pending",jams-cleared},{"longest_seconds",longestJam}};
    if(!restart.is_null()){
        report["work"]["restart_events"]=restart.at("events");
        report["work"]["steady_events"]=events-coldEvents-restart.at("events").get<int>();
        report["restart"]=move(restart);
    }
    if(ready){
        report["ramp_seconds"]=ramp/ready;
        report["shortage_fraction"]=double(dry)/ready;
        report["blocked_fraction"]=double(blocked)/ready;
        for(size_t k=0;k<stats.size();++k){
            auto& t=stats[k];auto& f=m.nets[k];
            if(!t.dry&&!t.blocked&&!t.spoiled&&!t.controlled&&!f.order&&!f.life&&!f.cycle)continue;
            J row={{"shortage",t.dry},{"blocked",t.blocked},{"pending",t.unresolved},{"recovered",t.recovered},
                   {"peak",t.peak},{"longest_seconds",t.longest},{"expired_mean",t.expired/ready},{"controlled",t.controlled}};
            if(f.order)row["delivered_per_second"]=t.sent/(double(ready)*m.horizon);
            if(f.reader)report["pools"][to_string(f.reader)]={{"material",f.key},{"stats",row}};
            if(f.to<0)report["materials"][f.key]=move(row);
        }
    }
    return report;
}
}
