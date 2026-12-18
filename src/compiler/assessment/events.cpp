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
enum Kind { arrival, completion, expiry, supply, dispatch, resume };
struct Event {
    double at;
    Kind kind;
    int id;
    double amount=0,expires=unlimited;
    bool operator>(const Event& b)const{return tie(at,kind,id)>tie(b.at,b.kind,b.id);}
};
struct Lot {double amount,expires;};
struct Sample {
    int stops=0,blocks=0,recoveries=0,controls=0;
    double longest=0,peak=0,expired=0,sent=0;
};
struct Withdrawal {
    double above=-1;
    bool stage=false,pilot=false;
};
struct Channel {
    string key;
    double life=0,entry=1,lag=0,capacity=unlimited;
    double feed=0,order=0,lot=unlimited,charge=0;
    double stop=unlimited,floor=0,cycle=0,period=0;
    // On a staged recycle loop, the measured box inventory excludes
    // committed circulating stock. It still includes any excess.
    double pipeline=0,credit=0,held=0,earlyAbove=0;
    double stock=0,flying=0,serviceWait=-1;
    bool automatic=false,seen=false,maturation=false,served=false,hatches=false;
    bool enabled(const Withdrawal& gate)const{
        return stock+(gate.stage?held:0)>gate.above+eps||
               (gate.pilot&&period&&credit>=period&&stock>earlyAbove+eps);
    }
    bool primed()const{
        if(order>0&&!seen)return false;
        // A single completed wave can precede sustained operation by
        // hours. Require real material for the working and transit lots.
        return !period||stock+flying+held+eps>=cycle+pipeline+floor;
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
struct Intake {int id;double quantity,ingredient;Withdrawal gate;};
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
    double interval=0,craft=0,nextStart=0,bonus=0,progress=0;
    bool aging=false,busy=false,finished=false,controlled=false;
    vector<Intake> inputs;
    vector<Product> products;
    vector<pair<int,double>> gates;
    vector<int> growth;
    vector<Output> batch;
    int lane=-1;
    double travel=0;
    int waiting=-1;
    bool jam=false;
    double since=0;
    mt19937_64 rng,qualityRng;
};
struct Model {
    vector<Channel> nets;
    vector<SortLane> lanes;
    vector<Worker> workers;
    double coldLimit=3600,settle=0,longestLife=0;
    int horizon,seed,runs;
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
        map<int,map<int,double>> gates,work;
        map<int,vector<int>> growth;
        for(auto& rule:layout.at("retention")){
            int k=ids.at(str(rule.at("material")));
            auto& f=nets[k];
            f.floor=rule.value("open_above",0.);
            if(!rule.contains("boxes"))continue; // A belt or tank can guard an outlet too.
            f.cycle=rule.value("working",0.);
            for(auto& step:rule.value("stages",J::array()))
                withdrawals[armMachine.at(step.at("arm"))][k]={step.at("above"),true,false};
            for(int arm:rule.value("upstream",J::array()))gates[armMachine.at(arm)][k]=f.stop;
            int pilot=0;
            if(rule.contains("growth")){
                auto& g=rule.at("growth");f.period=g.at("period");
                pilot=g.at("arm");f.earlyAbove=g.value("early_above",0.);
                for(int id:g.at("machines"))growth[id].push_back(k);
            }
            for(int arm:rule.value("consumers",J::array()))for(int id:downstream.at(arm)){
                auto& gate=withdrawals[id][k];
                gate.above=rule.at("consume_above");
                gate.pilot|=arm==pilot;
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
        map<int,double> upstream,draw;
        int pos=0;
        for(auto& machine:layout.at("machines")){
            ++pos;
            string name=machine.at(0);
            if(!active.contains(name))continue;
            auto& m=*rows.at(name);
            auto& w=workers.emplace_back();
            if(auto it=beltEntry.find(pos);it!=beltEntry.end())tie(w.lane,w.travel)=it->second;
            double load=machine.at(2);
            w.interval=1./load;w.bonus=m.value("bonus",0.);
            w.aging=m.value("machine_type","")=="container";
            w.craft=work[pos].empty()?w.interval:work[pos].begin()->second;
            w.gates.assign(gates[pos].begin(),gates[pos].end());w.growth=growth[pos];
            auto use=[&](const J& p,bool ingredient){
                int id=ids.at(str(p.at("net")));
                double q=p.at("amount");
                auto& f=nets[id];
                // Ingredients and fuel can share the same stock. Check the
                // complete debit before starting, and inherit freshness only
                // from the ingredient part of the pickup.
                auto it=ranges::find(w.inputs,id,&Intake::id);
                if(it==w.inputs.end())w.inputs.push_back({id,q,ingredient?q:0.,withdrawals[pos][id]});
                else{it->quantity+=q;if(ingredient)it->ingredient+=q;}
                f.lot=min(f.lot,q);
                f.maturation|=w.aging;
                draw[id]+=q*load;
                // One batch can wait at each receiving machine even when
                // there is no belt. Dedicated buffer capacity stays exact.
                if(!routes.at(f.key).boxes)f.capacity+=q;
            };
            for(auto& p:m.at("ports")){
                if(p.at("side")=="in"){use(p,true);continue;}
                int id=ids.at(str(p.at("net")));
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
            settle=max(settle,w.interval);
        }
        for(auto& entry:layout.at("startup")){
            auto& f=nets[ids.at(str(entry.at("material")))];
            if(!relevant.contains(f.key))continue;
            f.charge+=entry.at("kind")=="item"?entry.at("count").get<double>():entry.at("threshold").get<double>();
            hasCharges=true;
        }
        for(int id=0;id<int(nets.size());++id){
            auto& f=nets[id];
            if(!relevant.contains(f.key)){f.feed=f.order=0;continue;}
            if(f.feed>0)f.feed=min(f.feed,max(0.,draw[id]-upstream[id]));
            if(!isfinite(f.lot))f.lot=1;
            f.pipeline=draw[id]*f.lag;
            settle=max(settle,f.lag+f.lot/max(1.e-9,f.feed+upstream[id]));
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
    int events=0,remaining;
    bool steady=false,truncated=false,paused=false;
    Trial(const Model& m,int run,stop_token cancel):nets(m.nets),lanes(m.lanes),workers(m.workers),stop(cancel),remaining(int(workers.size())){
        // Separate streams keep each machine's first, second, ... drops
        // identical when only transport time or another machine changes.
        int id=0;
        for(auto& w:workers){
            seed_seq seq{m.seed,run,++id};
            w.rng.seed(seq);
            if(w.lane>=0)w.qualityRng.seed(uint64_t(m.seed)^uint64_t(run)<<32^uint64_t(id)*0x9e3779b97f4a7c15ULL);
        }
        for(int i=0;i<int(nets.size());++i){
            auto& f=nets[i];
            if(f.feed>0)pending.push({f.lag+f.lot/f.feed,supply,i});
            if(f.charge>0){f.flying+=f.charge;pending.push({f.lag,arrival,i,f.charge,f.life?f.life:unlimited});}
            if(f.order>0)pending.push({f.lag+1./f.order,dispatch,i});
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
                if((b.amount-=q)>eps)lane.line.push(packet);
            }
        }
    }
    bool release(Worker& w){
        int blocked=-1;
        for(auto& b:w.batch){
            auto& f=nets[b.id];
            if(b.amount<=eps)continue;
            if(b.expires<=now+eps){
                f.stats.expired+=b.amount;b.amount=0;continue;
            }
            if(w.lane>=0){
                b.amount-=enqueue(w.lane,now+w.travel,b);
                if(b.amount>eps){blocked=b.id;break;}
                continue;
            }
            // A large craft can unload over several pickups. A blocked
            // sibling holds the worker, not the already delivered items.
            double q=clamp(f.capacity-f.stock-f.flying,0.,b.amount);
            if(q>eps){
                f.flying+=q;b.amount-=q;
                pending.push({now+f.lag,arrival,b.id,q,b.expires});
            }
            if(b.amount>eps)blocked=b.id;
        }
        if(blocked>=0){wait(w,blocked,true);return false;}
        recovered(w);
        w.batch.clear();
        return true;
    }
    void begin(Worker& w){
        if(w.busy||(!w.batch.empty()&&!release(w)))return;
        if(now+eps<w.nextStart)return;
        if(paused&&!w.aging&&ranges::any_of(w.inputs,[&](auto& u){return nets[u.id].life>0;}))return;
        for(auto [key,limit]:w.gates){
            auto& f=nets[key];
            if(f.stock+(f.life?f.flying:0)>=limit-eps){
                if(steady&&!w.controlled)++f.stats.controls;
                w.controlled=true;
                return;
            }
        }
        w.controlled=false;
        for(auto& input:w.inputs){
            auto& f=nets[input.id];
            if(f.stock+eps<input.quantity||!f.enabled(input.gate)){
                wait(w,input.id,false);return;
            }
        }
        recovered(w);
        double weight=0,fresh=0,mature=0;
        for(auto& input:w.inputs){
            auto& f=nets[input.id];
            double share=input.ingredient?f.take(input.ingredient,now):1.;
            if(input.quantity>input.ingredient)f.take(input.quantity-input.ingredient,now);
            if(input.gate.pilot)f.credit=0;
            if(f.cycle)f.held+=input.quantity;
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
        if(w.nextStart>finish+eps)pending.push({w.nextStart,resume,0});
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
        pending.push({now+quantum/f.order,dispatch,k});
        if(paused&&f.life)return;
        double protectedStock=f.floor;
        // An outlet cannot spend circulating catalyst. The early hand is
        // paid for by real completion pulses, never by an initial balance.
        if(f.period)protectedStock+=f.cycle+f.pipeline-f.held-f.flying;
        if(f.stock+eps>=quantum&&f.enabled({protectedStock,false,true})){
            f.take(quantum,now);f.stats.sent+=quantum;f.seen=true;
            if(f.period)f.credit=0;
            if(f.serviceWait>=0){
                f.stats.longest=max(f.stats.longest,now-f.serviceWait);
                ++f.stats.recoveries;f.serviceWait=-1;
            }
        }else if(steady&&f.serviceWait<0){++f.stats.stops;f.serviceWait=now;}
    }
    void handle(const Event& e){
        if(e.kind==completion){
            auto& w=workers.at(e.id);w.busy=false;
            if(!w.finished){w.finished=true;--remaining;}
            for(auto& p:w.inputs)if(nets[p.id].cycle)nets[p.id].held-=p.quantity;
            for(int k:w.growth)nets[k].credit+=1;
            release(w);
        }else if(e.kind==dispatch)deliver(e.id);
        else if(e.kind!=resume){
            auto& f=nets.at(e.id);
            if(e.kind==expiry){f.purge(now);return;}
            double q=e.amount,expires=e.expires;
            if(e.kind==supply){
                q=f.lot;
                pending.push({now+q/f.feed,supply,e.id});
                if(f.stock+q>min(f.capacity,f.stop)+eps)return;
                if(f.life)expires=now+f.life*f.entry-f.lag;
            }else f.flying=max(0.,f.flying-q);
            if(expires<=now+eps&&!f.maturation){f.stats.expired+=q;return;}
            f.add(q,expires);
            if(f.life&&!f.maturation&&e.kind==supply)pending.push({expires,expiry,e.id});
            f.stats.peak=max(f.stats.peak,f.stock);
        }
    }
    void advance(const Model& m,int budget,double until=0){
        double end=until>0?until:m.coldLimit;
        while(!pending.empty()&&pending.top().at<=end+eps){
            now=pending.top().at;
            // Consume simultaneous arrivals before issuing new recipes.
            do{
                if(++events>budget){truncated=true;return;}
                if(!(events%4096)&&stop.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
                auto e=pending.top();pending.pop();handle(e);
            }while(!pending.empty()&&pending.top().at<=now+eps);
            if(!lanes.empty())sort();
            for(auto& w:workers)begin(w);
            if(isfinite(nextSort)&&nextSort>now+eps&&(pending.empty()||pending.top().at>nextSort+eps))
                pending.push({nextSort,resume,0});
            if(ready<0&&remaining==0&&ranges::all_of(nets,&Channel::primed)){
                ready=now;window=now+m.settle;
                end=window;
                pending.push({window,resume,0});
            }
            if(!steady&&ready>=0&&now>=window-eps){
                steady=true;end=window+m.horizon;
                for(auto& f:nets){f.stats={};f.stats.peak=f.stock;}
            }
        }
        now=end;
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
    J restart(const Model& m){
        int start=events;
        double lifetime=0;
        for(auto& f:nets){
            f.stats={};
            if(!f.maturation)lifetime=max(lifetime,f.life);
        }
        if(lifetime<=0)return nullptr;
        paused=true;
        pending.push({now+lifetime+m.settle,resume,0});
        advance(m,start+150000,now+lifetime+m.settle);
        paused=false;
        for(auto& f:nets)f.served=false;
        if(!truncated){
            for(auto& w:workers)begin(w);
            advance(m,start+150000,now+4*m.settle+1.);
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
J simulate(const J& ir,const J& layout,const Routes& routes,stop_token stop){
    Model m(ir,layout,routes);
    vector<Summary> stats(m.nets.size());
    int events=0,count=0,ready=0,first=0,unresolved=0,dry=0,blocked=0,spoiled=0,recovered=0;
    int jams=0,cleared=0;
    double longestJam=0;
    double startup=0,ramp=0;
    bool truncated=false;
    J restart;
    // The finite budget is deterministic. Never count a truncated sample
    // as a pass, failure, or completed observation of the chosen horizon.
    for(int i=0;i<m.runs;++i){
        if(stop.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
        Trial t(m,i,stop);
        t.advance(m,3000000-events);
        events+=t.events;
        if(t.truncated){truncated=true;break;}
        ++count;
        if(t.first>=0){++first;startup+=t.first;}
        if(!t.steady)continue;
        ++ready;ramp+=t.ready;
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
        if(ready==1&&m.longestLife>0)restart=t.restart(m);
    }
    J report={{"seed",m.seed},{"requested",m.runs},{"trials",count},{"steady",ready},{"truncated",truncated},
              {"events",events},{"machines",m.workers.size()},{"seconds",m.horizon},{"cold_limit",m.coldLimit},
              {"requires_charge",m.hasCharges},{"shortage",dry},{"blocked",blocked},{"spoiled",spoiled},
              {"recovered",recovered},{"pending",unresolved},{"materials",J::object()}};
    if(first)report["first_batch_seconds"]=startup/first;
    if(!m.lanes.empty())report["sorting"]={{"blocked",jams},{"recovered",cleared},
        {"pending",jams-cleared},{"longest_seconds",longestJam}};
    if(!restart.is_null())report["restart"]=move(restart);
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
            report["materials"][f.key]=move(row);
        }
    }
    return report;
}
}
