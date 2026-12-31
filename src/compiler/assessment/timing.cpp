#include "assessment/timing.hpp"
#include "assessment/components.hpp"
#include <cmath>
#include <limits>
#include <future>
#include <latch>
#include <queue>

namespace fcc::assessment::timing {
namespace {
constexpr double inf=numeric_limits<double>::infinity();
struct Arrival {
    double at=inf;
    int origin=-1;
    double released=0,units=1;
};
// One account per physical output inventory. Parallel hands feeding
// the same receiver share an exit. Two deposits on a belt are equivalent
// only up to a withdrawal or a fork, even with a common upstream root.
struct Outflows {
    enum Kind { Passage, Machine, Store };
    struct Exit {double rate=0;vector<pair<int,size_t>> ports;};
    map<pair<int,string>,map<pair<Kind,int>,Exit>> bins;
    explicit Outflows(const Plant& plant){
        const auto& stops=plant.stops;
        vector<int> section(stops.size());
        vector<size_t> ordinal(plant.tasks.size());
        for(int i=0;i<int(stops.size());++i){
            const auto& s=stops[i];
            int parent=s.parent;
            section[i]=parent>=0&&s.extra.empty()&&stops[parent].take.empty()&&stops[parent].next.size()==1?section[parent]:i;
            for(auto& source:s.put)if(source.machine>=0){
                pair<Kind,int> path{Passage,section[i]};
                if(s.direct){
                    auto& to=s.take.at(0);
                    path=to.store<0?pair{Machine,to.machine}:pair{Store,to.store};
                }
                auto& exit=bins[{source.machine,s.key}][path];
                exit.rate+=source.rate;
                exit.ports.emplace_back(i,ordinal.at(source.machine)++);
            }
        }
    }
    // Least reassignment needed to concentrate each bin on one exit.
    // This is structural exposure, never a prediction of lost throughput.
    map<string,double> exposure()const{
        map<string,double> shared;
        for(auto& [bin,exits]:bins){
            double total=0,largest=0;
            for(auto& [_,x]:exits){total+=x.rate;largest=max(largest,x.rate);}
            shared[bin.second]+=total-largest;
        }
        return shared;
    }
    // Match only persistent excesses and deficits at the SAME inventory.
    // A short producer, alternating bursts or two independent bins cannot
    // create a positive match by themselves. No extra replay is needed.
    void diagnose(const Plant& plant,const Frame& a,const Frame& b,const Frame& c,J& report)const{
        // Trace observed ingredient waits up the actual directed passages.
        // Do not jump from a machine to an unrelated belt of the same item.
        vector<bool> waiting(plant.stops.size());
        for(int i=int(waiting.size())-1;i>=0;--i){
            auto& s=plant.stops[i];
            for(auto& sink:s.take)if(sink.machine>=0){
                auto wait=[&](const Frame& f){
                    auto& values=f.starved[sink.machine];
                    auto it=values.find(s.key);
                    return it==values.end()?0.:it->second;
                };
                if(wait(c)>wait(b)&&wait(b)>wait(a))waiting[i]=true;
            }
            if(waiting[i]&&s.parent>=0)waiting[s.parent]=true;
            if(waiting[i])for(auto& e:s.extra)waiting[e.parent]=true;
        }
        map<string,double> drift;
        double largest=0;
        for(auto& [bin,exits]:bins)if(exits.size()>1){
            double excess=0,missing=0,starved=0,planned=0;
            for(auto& [_,x]:exits){
                double left=-x.rate*(b.at-a.at),right=-x.rate*(c.at-b.at);
                planned+=x.rate*(b.at-a.at);
                bool wait=false;
                for(auto [stop,i]:x.ports){
                    wait|=waiting[stop];
                    auto sent=[&](const Frame& f){return f.withdrawn[bin.first][i];};
                    left+=sent(b)-sent(a);
                    right+=sent(c)-sent(b);
                }
                excess+=max(0.,min(left,right));
                double shortfall=max(0.,min(-left,-right));
                missing+=shortfall;
                if(wait)starved+=shortfall;
            }
            double matched=min(excess,missing);
            if(matched<=1.e-8)continue;
            drift[bin.second]+=matched;
            // Compare dimensionless shares, never raw rates of different
            // products. A coincident wait prioritizes a probe, not a cut.
            if(planned>0&&min(excess,starved)/planned>largest){
                largest=min(excess,starved)/planned;
                report["split_wait_material"]=bin.second;
            }
        }
        if(!drift.empty())report["split_drift_per_window"]=move(drift);
    }
};
}
// Resolve competition at the receiving inventory, before aggregating
// identical recipes. A buffer transfer still counts as indirect supply.
namespace {
struct Receivers {
    struct Rates { double direct=0,other=0; };
    map<pair<int,string>,Rates> loads;
    vector<pair<string,double>> metered;
    explicit Receivers(const Plant& plant):metered(plant.meters.size()){
        for(auto& s:plant.stops)for(auto& pin:s.take){
            if(pin.machine>=0){
                auto& r=loads[{pin.machine,s.key}];
                if(s.direct&&!s.put.empty()&&s.put.front().machine>=0)r.direct+=pin.rate;
                else r.other+=pin.rate;
            }
            if(pin.debit>=0){
                auto& [key,rate]=metered.at(pin.debit);
                key=s.key;rate+=pin.rate;
            }
        }
    }
    void forecast(J& out)const{
        map<string,double> mix,controlled;
        for(auto& [id,r]:loads)mix[id.second]+=min(r.direct,r.other);
        for(auto& [key,rate]:metered)controlled[key]+=rate;
        for(auto& [key,rate]:mix)if(rate>0)out["joint_input_per_second"][key]=rate;
        for(auto& [key,rate]:controlled)if(rate>0)out["metered_per_second"][key]=rate;
    }
};
}
void Plant::service(const Frame& a,const Frame& b,const Frame& c,J& report)const{
    Receivers receivers(*this);
    double worst=0;
    auto risk=[&](const string& key,double loss,const char* kind){
        if(loss<=worst+1.e-8)return;
        worst=loss;
        report["service_material"]=key;
        report["service_kind"]=kind;
    };
    for(auto& [id,r]:receivers.loads)if(r.direct>0&&r.other>0){
        auto& [i,key]=id;
        auto count=[&](auto& m){return m[i].contains(key)?m[i].at(key):0.;};
        auto read=[&](const Frame& x,const Frame& y){
            double direct=(count(y.direct)-count(x.direct))/(y.at-x.at);
            return pair{direct,(count(y.taken)-count(x.taken))/(y.at-x.at)-direct};
        };
        auto [d0,s0]=read(a,b);
        auto [d1,s1]=read(b,c);
        // Keep the sign of displacement. Two alternating batches or a
        // shortage of both sources cannot witness a substitution.
        double shift=max({0.,min({r.direct-d0,r.direct-d1,s0-r.other,s1-r.other}),
                             min({d0-r.direct,d1-r.direct,r.other-s0,r.other-s1})});
        double shortage=max(0.,r.direct+r.other-max(d0+s0,d1+s1));
        report["joint_inputs"].push_back({{"machine",i+1},{"material",key},
            {"direct_target",r.direct},{"other_target",r.other},{"direct_rates",{d0,d1}},
            {"other_rates",{s0,s1}},{"displacement",shift},{"shortfall",shortage}});
        risk(key,max(shift,shortage)/(r.direct+r.other),"joint_input");
    }
    for(size_t i=0;i<meters.size();++i){
        auto& [key,target]=receivers.metered[i];
        if(target<=0)continue;
        auto& m=meters[i];
        auto read=[&](const Frame& x,const Frame& y){
            return pair{(y.arrivals[i]-x.arrivals[i])/(y.at-x.at)*m.part/m.total,
                        (y.pickups[i]-x.pickups[i])/(y.at-x.at)};
        };
        auto [credit0,take0]=read(a,b);
        auto [credit1,take1]=read(b,c);
        // The reset and hand lag break equality between pulses and grips.
        // Report both, without treating credit as guaranteed throughput.
        double missing=max(0.,target-max({credit0,credit1,take0,take1}));
        report["meter_service"].push_back({{"meter",i+1},{"material",key},{"target",target},
            {"required_arrivals",target*m.total/m.part},{"proportional_rates",{credit0,credit1}},
            {"pickup_rates",{take0,take1}},{"joint_shortfall",missing}});
        risk(key,missing/target,"meter_supply");
    }
}
// First wave on an empty installation. Follow the earliest source at a
// merge, the latest ingredient at a recipe, then the installed cycle.
// Competing hands and finite stores are resolved in the event pass.
// A closed dependency without a seed stays unknown, not infeasible.
J Plant::forecast()const{
    struct Release {int to;const Port* port;};
    struct Batch {
        map<string,Arrival> met;
        vector<Release> sends;
        double first=inf,ready=0;
        bool started=false;
        string last;
    };
    vector<Batch> batch(tasks.size());
    vector<vector<Release>> releases(stores.size());
    vector<double> reached(stops.size(),inf);
    using Event=pair<double,int>;
    priority_queue<Event,vector<Event>,greater<>> queue;
    vector<Arrival> flow(stops.size());
    map<string,Arrival> delivered;
    auto send=[&](int at,Arrival x){
        if(x.at<flow[at].at){
            flow[at]=x;
            queue.emplace(x.at,at);
        }
    };
    // Carry the size of the first packet. A direct hand can move the
    // available batch at once. A belt can present at most one stack.
    auto release=[&](Release leg,Arrival x){
        auto& s=stops[leg.to];
        if(!s.direct)x.units=min(x.units,double(min(s.layers,leg.port->hand)));
        x.at+=leg.port->delay;
        send(leg.to,x);
    };
    for(int i=0;i<int(stops.size());++i){
        auto& s=stops[i];
        for(auto& p:s.put){
            if(p.store>=0)releases.at(p.store).push_back({i,&p});
            else if(p.external())send(i,{s.layers/p.rate+p.delay,-1,0,double(s.layers)});
            else batch.at(p.machine).sends.push_back({i,&p});
        }
        for(auto& p:s.take)if(p.external())delivered.try_emplace(s.key);
    }
    auto finish=[&](int id){
        auto& b=batch[id];
        if(b.started)return;
        b.started=true;
        double at=b.ready+tasks[id].cycle;
        for(auto leg:b.sends){
            auto& outputs=tasks[id].outputs;
            auto lot=outputs.find(stops[leg.to].key);
            if(lot!=outputs.end())release(leg,{at,id,at,lot->second});
        }
    };
    for(int i=0;i<int(tasks.size());++i)if(tasks[i].inputs.empty())finish(i);
    while(!queue.empty()){
        auto [at,node]=queue.top();queue.pop();
        if(node<0){
            int id=~node;
            auto& b=batch[id];
            if(at==b.ready)finish(id);
            continue;
        }
        if(at>=reached[node])continue;
        reached[node]=at;
        auto& s=stops[node];
        auto wave=flow[node];
        for(int child:s.next){
            auto x=wave;
            x.at+=stops[child].delay(node);
            send(child,x);
        }
        for(auto& p:s.take){
            auto x=wave;
            x.at+=p.delay;
            if(!p.external())x.units=min(x.units,double(p.hand));
            if(p.store>=0){
                for(auto leg:releases.at(p.store))release(leg,x);
                continue;
            }
            if(p.external()){
                x.at+=s.access;
                auto& best=delivered.at(s.key);
                if(x.at<best.at)best=x;
                continue;
            }
            // Delay the recipe event itself. A second input mouth can
            // still offer an earlier batch before the first one is ready.
            auto& task=tasks.at(p.machine);
            auto q=task.inputs.find(s.key);
            if(q==task.inputs.end())continue;
            x.at+=max(0.,q->second-x.units)/s.capacity;
            auto& b=batch[p.machine];
            auto& input=b.met[s.key];
            if(b.started||input.at<=x.at)continue;
            input=x;
            if(b.met.size()!=task.inputs.size())continue;
            b.first=inf;b.ready=0;
            for(auto& [key,t]:b.met){
                b.first=min(b.first,t.at);
                if(t.at>=b.ready){b.ready=t.at;b.last=key;}
            }
            queue.emplace(b.ready,~p.machine);
        }
    }
    J out={{"scope","first_wave"},{"complete",true}};
    double worst=0,wait=0;
    for(auto& b:batch)if(isfinite(b.first))wait=max(wait,b.ready-b.first);
    Receivers(*this).forecast(out);
    auto shared=Outflows(*this).exposure();
    if(!shared.empty())out["shared_output_per_second"]=shared;
    for(auto& [key,t]:delivered){
        if(!isfinite(t.at)){out["complete"]=false;continue;}
        out["first_seconds"][key]=t.at;
        if(t.at<=worst)continue;
        worst=t.at;
        auto x=t;
        string cause=key;
        double longest=x.at-x.released;
        while(x.origin>=0){
            auto& b=batch[x.origin];
            x=b.met.empty()?Arrival{0}:b.met.at(b.last);
            if(x.at-x.released>longest){
                longest=x.at-x.released;
                cause=b.last;
            }
        }
        out["critical_delivery"]=key;
        out["critical_material"]=cause;
    }
    out["max_join_wait_seconds"]=wait;
    out["max_first_seconds"]=worst;
    return out;
}

J DispatchStats::report()const{
    auto us=[](Clock::duration d){return chrono::duration_cast<chrono::microseconds>(d).count();};
    constexpr array names={"finish","grip","drop","land","control","begin","wake","move","restart_batches"};
    J result={{"paired_windows",paired},{"nominal_us",us(nominal)},{"stress_us",us(stress)}};
    for(size_t i=0;i<kinds.size();++i){
        auto& b=kinds[i];
        result["actions"][names[i]]={{"count",b.count},{"samples",b.samples},
            {"sampled_ns",chrono::duration_cast<chrono::nanoseconds>(b.sampled).count()}};
    }
    return result;
}

// Both schedules start empty. With no possible nominal cut, their combined
// event count is min(budget, N + S) regardless of execution order. Give each
// a disjoint allowance, then transfer unused credit exactly once. Truncated
// traces never supply partial scores or component histories.
static pair<Trace,Trace> parallelWindows(const Plant& plant,const ComponentCache::Phases& full,
        const ComponentCache::Phases& reduced,size_t budget,stop_token cancel,DispatchStats& stats){
    latch joined(2);
    size_t spare[2]{};
    DispatchStats other;
    auto evaluate=[&,lang=fcc::language](int i){
        fcc::LanguageScope locale(lang);
        const size_t quota=i?budget/2:budget-budget/2;
        bool sent=false;
        auto publish=[&](size_t n){
            spare[i]=n;
            sent=true;
            joined.count_down();
        };
        auto borrow=[&](){
            if(sent)return size_t{0};
            publish(0);
            joined.wait();
            return spare[1-i];
        };
        try{
            auto start=Clock::now();
            auto trace=plant.run(i?reduced:full,quota,cancel,{},nullptr,i?&other:&stats,borrow);
            if(!sent)publish(quota-trace.events);
            if(i)other.stress=Clock::now()-start;
            else stats.nominal+=Clock::now()-start;
            return trace;
        }catch(...){
            if(!sent)publish(0);
            throw;
        }
    };
    auto task=async(launch::async,evaluate,1);
    auto nominal=evaluate(0);
    auto stress=task.get();
    ++stats.paired;
    stats.stress+=other.stress;
    for(size_t i=0;i<stats.kinds.size();++i){
        auto& a=stats.kinds[i];auto& b=other.kinds[i];
        a.count+=b.count;a.samples+=b.samples;a.sampled+=b.sampled;
    }
    if(nominal.truncated||stress.truncated){
        if(nominal.events+stress.events!=budget)throw logic_error("incomplete window accounting");
        nominal.truncated=true;
        nominal.events=budget;
    }
    return {move(nominal),move(stress)};
}

J Plant::evaluate(Window w,stop_token cancel,double upper,ComponentCache* cache,size_t after,bool parallel)const{
    map<string,double> orders;
    for(auto& s:stops)for(auto& p:s.take)if(p.external())orders[s.key]+=p.rate;
    if(orders.empty())return {};
    double end=w.warmup+w.seconds;
    // A second equal interval can be read inside the existing warmup.
    // The extra sample is passive: no restart, new supply or extra events.
    vector<pair<double,double>> phases;
    if(w.warmup>=w.seconds)phases.emplace_back(w.warmup-w.seconds,1.);
    phases.emplace_back(w.warmup,1.);
    phases.emplace_back(end,1.);
    auto parts=cache?separate(*this):vector<Component>{};
    auto observe=[&](const ComponentCache::Phases& schedule,size_t budget){
        if(parts.empty())return run(schedule,budget,cancel,{},nullptr,cache?&cache->stats:nullptr);
        return compose(*this,parts,schedule,budget,cancel,*cache);
    };
    DeliveryLimit limit{orders,upper,after};
    // Component traces may share an output. Never compare partial sums.
    ComponentCache::Phases reduced{{w.warmup,w.fraction},{end,w.fraction},{end+w.seconds,1},{end+2*w.seconds,1}};
    // A challenger subject to a strict cut must finish nominal first.
    // Independent-component caching has its own ordered budget ledger.
    bool paired=!w.nominalOnly&&!w.prioritizeNominal&&parallel&&cache&&parts.empty()&&upper>=1.;
    Trace nominal,stress;
    if(paired)tie(nominal,stress)=parallelWindows(*this,phases,reduced,w.events,cancel,cache->stats);
    else{
        auto started=Clock::now();
        nominal=parts.empty()&&upper<1.&&after<w.events?
            run(phases,w.events,cancel,{},&limit,cache?&cache->stats:nullptr):observe(phases,w.events);
        if(cache)cache->stats.nominal+=Clock::now()-started;
    }
    J result={{"scope","contact_events"},{"warmup_seconds",w.warmup},{"window_seconds",w.seconds},
              {"supply_fraction",w.fraction},{"events",nominal.events},{"truncated",nominal.truncated}};
    // Never score the prefix of an unfinished observation.
    if(nominal.truncated)return result;
    if(nominal.lossBound>0){
        result["nominal_loss_bound"]=nominal.lossBound;
        result["prefix_bound"]=true;
        return result;
    }
    auto get=[](const auto& values,const string& key){
        auto it=values.find(key);
        return it==values.end()?0.:it->second;
    };
    auto measure=[&](const Frame& a,const Frame& b,double scale){
        J stats;
        double dt=b.at-a.at;
        map<string,double> net,loss,demand;
        for(size_t i=0;i<tasks.size();++i){
            auto& t=tasks[i];
            double starts=b.started[i]-a.started[i],expected=t.rate*dt*scale;
            for(auto& [k,q]:t.outputs)net[k]+=q*(b.finished[i]-a.finished[i]);
            for(auto& [k,q]:t.inputs){
                net[k]-=q*starts;
                demand[k]+=expected*q;
                double wait=get(b.starved[i],k)-get(a.starved[i],k);
                // A full bin waiting on a sibling can also see very few
                // withdrawals. Attribute only lost cycles spent waiting on k.
                loss[k]+=q*max(0.,min(expected-starts,wait/t.cycle));
            }
        }
        double worst=1,largest=0;
        for(auto& [k,rate]:orders){
            auto& d=stats["deliveries"][k];
            double n=get(b.delivered,k)-get(a.delivered,k);
            double fraction=n/(dt*scale*rate);
            worst=min(worst,fraction);
            if(b.first.contains(k))d["first_seconds"]=b.first.at(k);
            d["delivered_per_second"]=n/dt;
            d["window_delivered"]=n;
            d["net_produced"]=net[k];
            d["net_fraction"]=net[k]/(dt*scale*rate);
            d["reference_per_second"]=rate*scale;
            d["fulfilled_fraction"]=fraction;
            d["window_deficit"]=rate*scale*dt-n;
            d["unshipped_change"]=net[k]+get(b.supplied,k)-get(a.supplied,k)-n;
            d["hand_change"]=get(b.in_hand,k)-get(a.in_hand,k);
            d["belt_change"]=get(b.on_belt,k)-get(a.on_belt,k);
            d["machine_change"]=get(b.in_machine,k)-get(a.in_machine,k);
            d["store_change"]=get(b.stored,k)-get(a.stored,k);
            if(a.at==w.warmup)d["cumulative_deficit"]=rate*scale*b.at-get(b.delivered,k);
        }
        for(auto& [k,count]:demand)if(count>0){
            double delta=net[k]+get(b.supplied,k)-get(a.supplied,k)-get(b.delivered,k)+get(a.delivered,k);
            stats["inventory_change"][k]=delta;
            if(loss[k]/count>largest){
                largest=loss[k]/count;
                stats["limiting_input"]=k;
            }
        }
        stats["minimum_fulfillment"]=worst;
        return stats;
    };
    auto& samples=nominal.samples;
    auto& middle=samples[samples.size()-2];
    auto& last=samples.back();
    auto full=measure(middle,last,1);
    // Stress and recovery cannot improve the minimum across windows.
    // On a completed window use the exact loss, retaining every tie.
    double loss=1.-full.at("minimum_fulfillment").get<double>();
    if(loss>upper){
        result["nominal_loss_bound"]=loss;
        return result;
    }
    // A balanced pair is finite evidence, not a claim of periodic state.
    // Require closed inventories for every material, unchanged work in
    // progress, and no missed net output concealed by an earlier surplus.
    if(samples.size()==3){
        auto& first=samples.front();
        auto stock=[&](const Frame& f,const string& k){
            return get(f.in_hand,k)+get(f.on_belt,k)+get(f.in_machine,k)+get(f.stored,k);
        };
        bool closed=true,repeat=false,covered=true;
        for(auto& [key,_]:last.on_belt)
            if(abs(stock(last,key)-stock(first,key))>1.e-8)closed=false;
        for(auto& [key,_]:last.in_machine)
            if(abs(stock(last,key)-stock(first,key))>1.e-8)closed=false;
        for(size_t i=0;i<tasks.size();++i)
            if(last.started[i]-last.finished[i]!=first.started[i]-first.finished[i])closed=false;
        double prior=1,both=1;
        auto previous=measure(first,middle,1);
        double sustained=1;
        for(auto& [k,rate]:orders){
            double goal=rate*w.seconds;
            double left=get(middle.delivered,k)-get(first.delivered,k);
            double right=get(last.delivered,k)-get(middle.delivered,k);
            auto& d=full["deliveries"][k];
            auto& prev=previous.at("deliveries").at(k);
            d["previous_fraction"]=left/goal;
            d["previous_net_fraction"]=prev.at("net_fraction");
            // Persistent deficit requires both shipment windows AND net
            // production to fall short for the same SKU. A boundary batch
            // or a stock increase alone is weak evidence.
            double production=(prev.at("net_produced").get<double>()+d.at("net_produced").get<double>())/(2*goal);
            double service=max({left/goal,right/goal,production});
            sustained=min(sustained,service);
            prior=min(prior,left/goal);
            both=min(both,(left+right)/(2*goal));
            repeat|=left<goal&&right<goal;
            covered&=left+stock(middle,k)-stock(first,k)>=goal&&
                      right+stock(last,k)-stock(middle,k)>=goal;
        }
        bool met=prior>=1&&loss==0;
        const char* status=closed&&covered&&both>=1?(met?"balanced":"window_shift"):
                           repeat?"below_both":"unsettled";
        full["adjacent"]={{"status",status},{"start_seconds",first.at},{"duration_seconds",last.at-first.at},
                          {"inventory_closed",closed},{"previous_minimum",prior},{"minimum_fulfillment",both}};
        auto& adjacent=full["adjacent"];
        adjacent["persistent_service"]=sustained;
        Outflows(*this).diagnose(*this,first,middle,last,adjacent);
        service(first,middle,last,adjacent);
    }
    // Spend scarce work on a second independent installation before
    // hypothetical faults. The nominal schedule itself never changes.
    if(w.nominalOnly||(w.prioritizeNominal&&(nominal.events>w.events/2||
        (full.contains("adjacent")&&full.at("adjacent").at("persistent_service")<serviceThreshold)))){
        result["nominal"]=move(full);
        result["nominal_only"]=true;
        return result;
    }
    if(!paired){
        auto started=Clock::now();
        stress=observe(reduced,w.events-nominal.events);
        if(cache)cache->stats.stress+=Clock::now()-started;
    }
    result["events"]=nominal.events+stress.events;
    if(stress.truncated){result["truncated"]=true;return result;}
    result["nominal"]=move(full);
    result["limited"]=measure(stress.samples[0],stress.samples[1],w.fraction);
    for(size_t i=2;i<stress.samples.size();++i){
        auto row=measure(stress.samples[i-1],stress.samples[i],1);
        if(row["minimum_fulfillment"]>=1.&&!result.contains("recovered_by_seconds"))
            result["recovered_by_seconds"]=stress.samples[i].at-end;
        result["recovery"].push_back(move(row));
    }
    return result;
}
J Observations::inspect(Plant plant){
    Window window;
    window.events=work.next();
    window.nominalOnly=nominalOnly;
    window.prioritizeNominal=prioritizeNominal;
    if(!window.events)return {};
    if(fcc::reuseEnabled())for(auto& [prior,evidence]:completed)if(plant==prior){
        if(prioritizeNominal||evidence.value("nominal_only",false)!=nominalOnly)continue;
        auto count=evidence.at("events").get<size_t>();
        // A tighter incumbent may stop at nominal instead of running stress.
        if(count>window.events||1.-evidence.at("nominal").at("minimum_fulfillment").get<double>()>upper)break;
        ++hits;
        work.account(count);
        return evidence;
    }
    auto start=Clock::now();
    auto prior=components.saved;
    // Bound the prefix only on the final expected observation. No
    // estimated cost can veto a less expensive subsequent installation.
    auto after=work.estimate&&work.estimate>=window.events?size_t{1}:SIZE_MAX;
    auto result=plant.evaluate(window,cancel,upper,&components,after,parallel);
    milliseconds+=elapsed(start);
    if(result.is_null())return {};
    ++runs;
    bool full=result.at("truncated")==false&&!result.contains("nominal_loss_bound");
    auto count=result.at("events").get<size_t>();
    work.account(count,full);
    executed+=count-(components.saved-prior);
    if(full)completed.emplace_back(move(plant),result);
    return result;
}
}
