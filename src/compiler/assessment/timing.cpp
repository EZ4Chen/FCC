#include "assessment/timing.hpp"
#include "assessment/components.hpp"
#include <cmath>
#include <limits>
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

J Plant::evaluate(Window w,stop_token cancel,double upper,ComponentCache* cache)const{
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
        if(parts.empty())return run(schedule,budget,cancel);
        return compose(*this,parts,schedule,budget,cancel,*cache);
    };
    auto nominal=observe(phases,w.events);
    J result={{"scope","contact_events"},{"warmup_seconds",w.warmup},{"window_seconds",w.seconds},
              {"supply_fraction",w.fraction},{"events",nominal.events},{"truncated",nominal.truncated}};
    // Never score the prefix of an unfinished observation.
    if(nominal.truncated)return result;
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
    // Only a strict loss after the entire nominal period certifies a cut.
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
        for(auto& [k,rate]:orders){
            double goal=rate*w.seconds;
            double left=get(middle.delivered,k)-get(first.delivered,k);
            double right=get(last.delivered,k)-get(middle.delivered,k);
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
        Outflows(*this).diagnose(*this,first,middle,last,full["adjacent"]);
    }
    auto stress=observe({{w.warmup,w.fraction},{end,w.fraction},{end+w.seconds,1},{end+2*w.seconds,1}},
                        w.events-nominal.events);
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
    for(auto& [prior,evidence]:completed)if(plant==prior){
        ++hits;
        return evidence;
    }
    Window window;
    window.events=work.next();
    if(!window.events)return {};
    auto start=Clock::now();
    auto prior=components.saved;
    auto result=plant.evaluate(window,cancel,upper,&components);
    milliseconds+=elapsed(start);
    if(result.is_null())return {};
    ++runs;
    bool full=result.at("truncated")==false&&!result.contains("nominal_loss_bound");
    work.account(result.at("events").get<size_t>()-(components.saved-prior),full);
    if(full)completed.emplace_back(move(plant),result);
    return result;
}
}
