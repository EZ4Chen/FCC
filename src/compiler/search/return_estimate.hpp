#pragma once
#include "emit/review.hpp"

namespace physical {
// Fluid approximation for scheduling observations only. Grow circulating
// stock at min(lambda*N, installed net production). The logarithmic part
// is limited by seed, the linear part by machine throughput.
inline double fillTime(double seed,double target,double lambda,double rate){
    if(seed>=target)return 0;
    if(seed<=0||rate<=0||lambda<=0)return numeric_limits<double>::infinity();
    double knee=clamp(rate/lambda,seed,target);
    return log(knee/seed)/lambda+(target-knee)/rate;
}
inline J returnEstimate(const Problem& p,const FactoryState& s){
    struct Pool {
        double draw=0,gain=0,delay=0,seed=0,first=0,lot=0,lambda=0;
        double entry=numeric_limits<double>::infinity();
        int next=0;
    };
    map<int,Pool> pools;
    J rows=J::array();
    for(auto& [id,v]:inventories(p,s))if(v.pilot&&v.boxes.size()==1){
        int box=*v.boxes.begin();
        auto& r=p.retention.at(id.first);
        rows.push_back({{"reader",box},{"boxes",v.boxes},{"material",id.first},{"growth",true},
                        {"working",v.cycle&&v.cycle!=r.cycle?v.cycle:r.working},{"threshold",v.threshold}});
        pools[box]={};
    }
    if(rows.empty())return {};
    measureReturns(p,s,rows);
    double transit=0,throughput=0,roundTrip=0,withdrawn=0,carrier=0,processing=0;
    for(auto& row:rows){
        if(!row.contains("return_seconds"))return {};
        string key=row.at("material");
        auto& a=pools.at(row.at("reader"));
        // Each station can carry at most its installed service. Relax
        // shared belt contention to price the best possible redistribution
        // on these trips. This is a diagnostic, never a flow witness.
        vector<pair<double,double>> service;
        double work=0,circulating=0,fastest=numeric_limits<double>::infinity();
        bool uniform=true;
        double drawLot=0,grossLot=0;
        for(auto& leg:row.at("return_seconds")){
            int i=leg.at(0).get<int>()-1;
            auto& m=p.module(i);
            if(!m.draw.contains(key))continue;
            auto pin=ranges::find(m.pins,key,&Pin::key);
            if(pin==m.pins.end())continue;
            double rate=s.machines.at(i).load,q=m.draw.at(key);
            double installed=s.machines.at(i).capacity(m);
            if(!(installed>0&&rate>0))return {};
            double cap=s.paced(i)?min(rate,installed):installed;
            double lag=leg.at(1).get<double>()+1./installed;
            double cycle=lag+leg.at(2).get<double>();
            service.emplace_back(cycle,cap*q);
            work+=rate*q/installed;
            circulating+=rate*q*(cycle-1./installed);
            fastest=min(fastest,cycle);
            double gross=q+pin->amount;
            if(drawLot==0){drawLot=q;grossLot=gross;}
            uniform&=m.bonus==0&&!m.stochastic.contains(key)&&q==drawLot&&gross==grossLot&&
                     q==floor(q)&&gross==floor(gross)&&gross>q;
            a.lot=max(a.lot,q);
            a.draw+=rate*q;
            a.delay+=rate*q*(lag+leg.at(2).get<double>());
            a.gain+=rate*pin->amount;
            for(auto& c:s.charges)if(c.machine==i&&c.key==key&&c.count+eps>=q){
                a.seed+=c.count;
                a.first=max(a.first,lag);
            }
        }
        if(a.gain<=eps||a.draw<=eps||a.delay<=eps)return {};
        carrier+=circulating;processing+=work;
        ranges::sort(service);
        double remaining=a.draw,minimum=0;
        for(auto [cycle,cap]:service){
            double flow=min(remaining,cap);
            minimum+=flow*cycle;
            remaining-=flow;
        }
        if(remaining<=eps)row["relaxed_cycle_items"]=minimum;
        row["processing_items"]=work;
        row["carrier_transit_items"]=circulating;
        row["surplus_transit_items"]=max(0.,row.at("transit_items").get<double>()-circulating);
        row["quickest_cycle_seconds"]=fastest;
        // One funded batch, identical deterministic returns. Each wave
        // reuses all complete lots, retaining the remainder. Unlimited
        // parallelism, no leakage and the fastest route are optimistic.
        if(uniform&&a.seed==drawLot&&rows.size()==1&&fastest>0){
            double stock=grossLot;
            int waves=0;
            while(stock+eps<a.delay){
                double next=stock+(grossLot-drawLot)*floor(stock/drawLot);
                if(!(next>stock))break;
                stock=next;++waves;
            }
            row["ideal_waves"]=waves;
            row["ideal_hub_seconds"]=a.first+waves*fastest;
        }
        a.lambda=log1p(a.gain/a.draw)*a.draw/a.delay;
        if(a.seed>0)a.entry=a.first;
        if(row.contains("transfer"))a.next=row.at("transfer").at("to");
        transit+=row.at("transit_items").get<double>();
        // Gross deposits (draw + net) and withdrawals (draw). The
        // steady service axis uses only installed leg times, not the
        // exponential growth approximation or an incomplete trial.
        throughput+=2*a.draw+a.gain;
        roundTrip+=a.delay;
        withdrawn+=a.draw;
        row.erase("return_seconds");row.erase("growth");row.erase("boxes");
        row.update(J{{"seed",a.seed},{"net_per_second",a.gain},{"growth_per_second",a.lambda},
                      {"mean_cycle_seconds",a.delay/a.draw}});
    }
    // A store without an assigned charge has to receive a complete lot
    // through a directed link. Circular references cannot create a seed.
    map<int,size_t> index;
    set<pair<double,int>> queue;
    for(size_t i=0;i<rows.size();++i){
        int id=rows[i].at("reader");index[id]=i;
        if(isfinite(pools.at(id).entry))queue.emplace(pools.at(id).entry,id);
    }
    double latest=0;
    while(!queue.empty()){
        auto [time,id]=*queue.begin();queue.erase(queue.begin());
        auto& a=pools.at(id);
        if(time!=a.entry)continue;
        auto& row=rows[index.at(id)];
        double seed=a.seed>0?a.seed:a.lot;
        double need=row.at("working").get<double>()+row.at("transit_items").get<double>();
        double ready=time+fillTime(seed,need,a.lambda,a.gain);
        row["entry_seconds"]=time;row["fill_seconds"]=ready;
        latest=max(latest,ready);
        if(!a.next||!pools.contains(a.next))continue;
        auto& b=pools.at(a.next);
        auto& link=row.at("transfer");
        double rate=min(a.gain,link.at("rate").get<double>());
        if(rate<=eps||b.seed>0)continue;
        double threshold=row.at("threshold").get<double>()+1;
        double arrival=time+fillTime(seed,threshold,a.lambda,a.gain)+b.lot/rate+link.at("seconds").get<double>();
        if(arrival<b.entry){b.entry=arrival;queue.emplace(arrival,a.next);}
    }
    J result={{"scope","estimate"},{"pools",move(rows)},{"transit_items",transit},{"mean_leg_seconds",transit/throughput}};
    result["carrier_transit_items"]=carrier;
    result["surplus_transit_items"]=max(0.,transit-carrier);
    result["processing_items"]=processing;
    result["mean_cycle_seconds"]=roundTrip/withdrawn;
    result["production_horizon"]=p.productionHorizon;
    if(auto lost=fcc::economy::startupLoss(result.at("pools"),p.productionHorizon)){
        result["estimated_startup_loss_seconds"]=*lost;
        result["estimated_startup_loss_fraction"]=*lost/p.productionHorizon;
    }
    if(ranges::all_of(pools,[](auto& kv){return isfinite(kv.second.entry);}))result["fill_seconds"]=latest;
    return result;
}
}
