#pragma once
#include "routing/transit.hpp"
#include "emit/review.hpp"

namespace physical {
// Little's law for a closed simple circuit. A liquid system has no
// per-tile transport clock here. Report the measurable part separately
// from fluid residence, tank fill, starvation and queueing.
inline J cycleReport(const Problem& p,const FactoryState& s){
    J result=J::array();
    optional<TransitCost> transit;
    // The ordinary startup estimator needs a one-time charge to compute
    // growth. A continuously supplied catalyst still has physical legs.
    J trips=J::array();
    if(!s.growth.empty())for(auto& [id,pool]:inventories(p,s))
        if(pool.pilot&&pool.boxes.size()==1)
            trips.push_back({{"material",id.first},{"boxes",pool.boxes},{"growth",true}});
    measureReturns(p,s,trips,true);
    for(auto& [component,d]:p.cycles){
        J rows=J::array(),materials=J::object();
        double service=0,travel=0;
        bool measured=d.simple;
        for(int row:d.rows){
            auto& op=p.production.steps[row];
            if(!p.modules.at(row).stochastic.empty())measured=false;
            rows.push_back(op.id);
            double work=0,rate=0;
            for(int i=op.first;i<op.first+op.count;++i){
                auto& m=s.machines.at(i);
                work+=m.load/m.capacity(p.module(i));
                rate+=m.load;
            }
            if(rate>eps)service+=work/rate;
            else measured=false;
        }
        bool liquid=false;
        for(auto& [key,b]:d.materials){
            double net=b.generated-b.used;
            auto& entry=materials[key];
            entry={{"generated",b.generated},{"used",b.used},{"incoming",b.incoming},{"outgoing",b.outgoing},
                   {"net",net},{"balance",net>eps?"growth":net< -eps?"makeup":"conserved"},
                   {"closed",b.closed()},{"fluid",b.fluid},{"circuits",ranges::count(s.circuits,key,&Circuit::key)}};
            measured&=b.closed();
            liquid|=b.fluid;
            double seconds=0,weight=0;
            for(auto& pool:trips)if(pool.at("material")==key&&pool.contains("return_seconds")){
                for(auto& path:pool.at("return_seconds")){
                    int id=path.at(0).get<int>()-1;
                    auto& op=p.module(id);
                    if(!op.draw.contains(key)||path.at(1)<=0||path.at(2)<=0)continue;
                    auto& machine=s.machines.at(id);
                    double q=machine.load*op.draw.at(key);
                    seconds+=q*(path.at(1).get<double>()+path.at(2).get<double>()+1/machine.capacity(op));
                    weight+=q;
                }
            }
            if(weight>eps){
                entry["pool_cycle_seconds"]=seconds/weight;
                entry["measured_draw"]=weight;
            }
            if(b.fluid){
                for(auto& f:s.fills)if(f.key==key)
                    entry["priming"].push_back({{"circuit",f.circuit},{"threshold",f.threshold},
                        {"working",1+(p.loops.at(key).working-1)/s.primingCount(key)}});
            }else if(b.closed()&&d.simple&&!p.retention.contains(key)){
                if(!transit)transit.emplace(p,s);
                double prior=transit->moving,rate=0;
                for(auto& c:s.circuits)if(c.key==key){
                    transit->measure(p,s,c);
                    for(int id:c.tracks)for(auto& t:s.tracks[id].taps)if(t.amount<0)rate-=t.amount;
                }
                for(auto& hand:s.direct)if(hand.flow.key==key){
                    transit->direct(p,s,hand.flow,hand.arm);
                    rate+=hand.flow.rate;
                }
                if(abs(rate-b.used)>eps||rate<=eps){measured=false;continue;}
                double items=transit->moving-prior;
                entry["transit_items"]=items;
                entry["travel_seconds"]=items/rate;
                travel+=items/rate;
            }else measured=false;
        }
        J report={{"operations",move(rows)},{"simple",d.simple},{"replica_divisor",d.divisor},
                  {"materials",move(materials)},{"fluid_residence_unknown",liquid}};
        if(!s.region.anchor.empty()&&p.loops.at(s.region.anchor).component==component)
            report["proposal"]={{"parts",s.region.parts},{"local",s.region.local}};
        if(measured){
            report["planned_work_seconds"]=d.seconds;
            report["service_seconds"]=service;
            report["solid_travel_seconds"]=travel;
            report["uncongested_seconds"]=service+travel;
            for(auto& [key,b]:d.materials)
                report["materials"][key]["equivalent_wip"]=b.used*(service+travel);
        }
        result.push_back(move(report));
    }
    return result;
}
}
