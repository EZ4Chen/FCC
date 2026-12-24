#include "assessment/timing.hpp"
#include <cmath>
#include <limits>
#include <queue>

namespace fcc::assessment::timing {
namespace {
constexpr double inf=numeric_limits<double>::infinity();
struct Arrival {
    double at=inf;
    int origin=-1;
    double released=0;
};
}
// First wave on an empty installation. Follow the earliest source at a
// merge, the latest ingredient at a recipe, then the installed cycle.
// Competing hands and finite stores are resolved in the event pass.
// A closed dependency without a seed stays unknown, not infeasible.
J Plant::forecast()const{
    struct Batch {
        map<string,Arrival> met;
        vector<pair<int,double>> sends;
        double first=inf,ready=0;
        bool started=false;
        string last;
    };
    vector<Batch> batch(tasks.size());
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
    for(int i=0;i<int(stops.size());++i){
        auto& s=stops[i];
        for(auto& p:s.put){
            if(p.machine<0)send(i,{1/p.rate+p.delay});
            else batch.at(p.machine).sends.emplace_back(i,p.delay);
        }
        for(auto& p:s.take)if(p.machine<0)delivered.try_emplace(s.key);
    }
    auto finish=[&](int id){
        auto& b=batch[id];
        if(b.started)return;
        b.started=true;
        double at=b.ready+tasks[id].cycle;
        for(auto [to,delay]:b.sends)send(to,{at+delay,id,at});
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
            x.at+=stops[child].transit;
            send(child,x);
        }
        for(auto& p:s.take){
            auto x=wave;
            x.at+=p.delay;
            if(p.machine<0){
                auto& best=delivered.at(s.key);
                if(x.at<best.at)best=x;
                continue;
            }
            // Delay the recipe event itself. A second input mouth can
            // still offer an earlier batch before the first one is ready.
            auto& task=tasks.at(p.machine);
            auto q=task.inputs.find(s.key);
            if(q==task.inputs.end())continue;
            x.at+=max(0.,q->second-1.)/s.capacity;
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

J Plant::evaluate(Window w,stop_token cancel,double upper)const{
    map<string,double> orders;
    for(auto& s:stops)for(auto& p:s.take)if(p.machine<0)orders[s.key]+=p.rate;
    if(orders.empty())return {};
    double end=w.warmup+w.seconds;
    auto nominal=run({{w.warmup,1},{end,1}},w.events,cancel);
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
            d["reference_per_second"]=rate*scale;
            d["fulfilled_fraction"]=fraction;
            d["window_deficit"]=rate*scale*dt-n;
            d["unshipped_change"]=net[k]+get(b.supplied,k)-get(a.supplied,k)-n;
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
    auto full=measure(nominal.samples[0],nominal.samples[1],1);
    // Stress and recovery cannot improve the minimum across windows.
    // Only a strict loss after the entire nominal period certifies a cut.
    double loss=1.-full.at("minimum_fulfillment").get<double>();
    if(loss>upper){
        result["nominal_loss_bound"]=loss;
        return result;
    }
    auto stress=run({{w.warmup,w.fraction},{end,w.fraction},{end+w.seconds,1},{end+2*w.seconds,1}},
                    w.events-nominal.events,cancel);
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
    auto result=plant.evaluate(window,cancel,upper);
    milliseconds+=elapsed(start);
    if(result.is_null())return {};
    ++runs;
    bool full=result.at("truncated")==false&&!result.contains("nominal_loss_bound");
    work.account(result.at("events").get<size_t>(),full);
    if(full)completed.emplace_back(move(plant),result);
    return result;
}
}
