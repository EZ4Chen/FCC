#pragma once
#include "routing/transit.hpp"

namespace physical {
// A projection of the load polytope. Holding the operation total fixed
// leaves interchangeable machines free. Other constraints (handoffs,
// availability of output sockets, etc.) can only narrow this interval.
struct LoadRange {
    double demand=0,capacity=0;
    pair<double,double> subset(double installed)const{
        return {max(0.,demand-(capacity-installed)),min(demand,installed)};
    }
};

// This witness assumes the contracted stream is actually offered and an
// unblocked, work-conserving path. It proves no arbitration or liveness.
struct ServicePressure {
    set<string> burst,competition;
    set<int> consumers;
    // A bounded, lossless intermediate store cannot absorb positive drift.
    // Use only nameplate sink capacities, never the assumed success of a
    // consumer. The bound applies to ALL producers together.
    struct Draw {
        double planned=0,peak=0,limited=0;
        set<int> machines;
    };
    static ServicePressure inspect(const Problem& p,const FactoryState& s,J* evidence=nullptr){
        ServicePressure result;
        if(p.stochastic||!p.perish.empty()||!p.retention.empty()||!s.deposits.empty()||
           !s.sorters.empty()||p.inventory)return result;
        map<string,double> sink;
        for(int i=0;i<int(s.machines.size());++i){
            auto& m=p.module(i);
            for(auto& pin:m.pins)if(pin.amount<0&&!pin.fluid)
                sink[pin.key]-=pin.amount*s.machines[i].capacity(m);
        }
        for(auto& c:s.circuits){
            if(c.fluid||c.through||c.output)continue;
            double total=0,peak=0;
            map<int,Draw> groups;
            for(int id:c.tracks)for(auto& u:s.tracks[id].taps)if(u.machine>=0&&u.amount<0){
                auto& g=groups[p.owner[u.machine]];
                total-=u.amount;g.planned-=u.amount;
                peak+=peakRate(p,s,u);
                // One machine may be reached by several arms or other
                // inlets. Give this inlet its entire possible draw once.
                if(g.machines.insert(u.machine).second){
                    auto& m=p.module(u.machine);
                    for(auto& pin:m.pins)if(pin.key==c.key&&pin.amount<0)
                        g.peak-=pin.amount*s.machines[u.machine].capacity(m);
                }
            }
            if(groups.empty()||total<=eps)continue;
            // A network with local deposits has no single inlet capacity.
            // Analyse its aggregate conditional budget and report local cuts
            // separately. Never use an assumed upstream rate for pruning.
            bool inlet=c.input>0&&abs(total-c.input)<=eps;
            double cap=inlet?p.hw.capacity(c.key,c.tier,s.tracks[c.tracks.front()].inletLane<0):total;
            if(inlet&&peak>cap+eps)result.burst.insert(c.key);
            double joint=0;
            for(auto& [id,g]:groups){
                g.limited=g.peak;
                auto& m=p.modules[id];
                double amount=0;
                for(auto& pin:m.pins)if(pin.key==c.key&&pin.amount<0)amount-=pin.amount;
                for(auto& out:m.pins)if(!out.fluid&&out.amount>0&&p.boundary.contains(out.key)&&p.boundary.at(out.key)>=0)
                    g.limited=min(g.limited,sink[out.key]*amount/out.amount);
                joint+=g.limited;
            }
            // This is a residual of the common source budget, not a
            // guarantee that a particular downstream tap will be served.
            for(auto& [id,g]:groups){
                double rival=max(0.,joint-g.limited);
                double remaining=max(0.,min(total,cap)-rival);
                if(evidence)evidence->push_back({{"material",c.key},{"operation",p.modules[id].key},
                    {"assigned",g.planned},{"offered",total},{"external",inlet},{"consumer_ceiling",g.limited},
                    {"rival_ceiling",rival},{"residual_if_admitted",remaining},
                    {"exposed",remaining+eps<g.planned}});
                if(groups.size()>1&&remaining+eps<g.planned)result.competition.insert(c.key);
            }
            if(result.competition.contains(c.key))for(auto& [id,g]:groups)if(g.limited>g.planned+eps)
                for(int machine:g.machines){
                    auto& a=s.machines[machine];
                    if(a.load+eps<a.capacity(p.module(machine)))result.consumers.insert(machine);
                }
        }
        return result;
    }
};

// Analyse the final signed installation, outside the search score and the
// choice cache. A missing service certificate cannot invalidate a design.
inline J serviceAnalysis(const Problem& p,const FactoryState& s){
    using namespace fcc::assessment::timing;
    if(p.stochastic||!p.perish.empty()||!p.retention.empty()||!s.sorters.empty()||
       !s.deposits.empty()||ranges::any_of(s.circuits,[](auto& c){return c.fluid;}))
        return {{"status","unresolved"},{"scope","unsupported_dynamics"}};
    vector<LoadRange> bounds(p.modules.size());
    for(int i=0;i<int(s.machines.size());++i){
        auto& row=bounds[p.owner[i]];
        row.capacity+=s.machines[i].capacity(p.module(i));
        row.demand+=s.machines[i].load;
    }
    J report={{"scope","conditional_service"},{"status","unresolved"}};
    bool fractional=false;
    for(int i=0;i<int(s.machines.size());++i){
        auto& m=p.module(i);
        double cap=s.machines[i].capacity(m);
        auto& group=bounds[p.owner[i]];
        if(group.capacity<=group.demand+eps)continue;
        fractional=true;
        auto [lo,hi]=group.subset(cap);
        report["loads"].push_back({{"machine",i+1},{"operation",m.key},{"capacity",cap},
            {"assigned",s.machines[i].load},{"minimum",lo},{"maximum",hi},{"clocked",s.paced(i)}});
    }
    if(!fractional&&!p.mixedInputs&&!p.competingItems)return {};
    report["goals"]=J::array();
    auto pressure=ServicePressure::inspect(p,s,&report["goals"]);
    report["peak_exposure"]=pressure.burst;
    report["competing_goals"]=pressure.competition;
    ProductionTiming model(p,s);
    if(!model.covered)return report;
    for(auto& d:s.direct)model.direct(p,s,d.flow,d.arm);
    for(auto& c:s.circuits){
        BeltSpan span(p,s,c);
        auto net=span.graph(p,s,c,model.readers);
        model.passage(p,s,c.key,net);
        // In a tree, subtree net demand is the unique signed cut flow.
        // A merge can admit many flow witnesses; do not charge the whole
        // downstream load to each predecessor.
        if(net.joined||net.stops.empty()||c.through){
            report["unresolved_paths"].push_back(c.key);
            continue;
        }
        struct Cut {
            double flow=0,draw=0,batch=0,peak=0,local=0,added=0;
        };
        vector<Cut> cuts(net.stops.size());
        for(auto& u:net.draws){
            auto& cut=cuts[u.node];
            cut.flow+=u.rate;
            if(u.source<0)continue;
            auto& device=s.machines[u.source];
            if(device.load<=0)continue;
            // Per-contact burst for the selected transfer shares only.
            double lot=u.rate/device.load;
            cut.batch+=lot;
            cut.draw+=u.rate;
            cut.local+=lot*device.capacity(p.module(u.source));
            cut.peak=cut.local;
        }
        for(auto& u:net.deposits)if(u.source>=0){
            cuts[u.node].flow-=u.rate;cuts[u.node].added+=u.rate;
        }
        for(int i=int(cuts.size())-1;i>=0;--i){
            int parent=net.stops[i].parent;
            if(parent<0)continue;
            auto& up=cuts[parent];auto& below=cuts[i];
            up.flow+=below.flow;up.peak+=below.peak;
            up.draw+=below.draw;up.batch+=below.batch;
        }
        bool external=c.input>0&&net.deposits.size()==1&&net.deposits.front().source<0;
        vector<int> children(cuts.size());
        for(auto& node:net.stops)if(node.parent>=0)++children[node.parent];
        vector<double> remainder(cuts.size(),-1.);
        for(int i=0;i<int(cuts.size());++i){
            auto& node=net.stops[i];auto& cut=cuts[i];
            double incoming=cut.flow+cut.added;
            J row={{"material",c.key},{"asset",node.asset+1+int(s.machines.size())},
                   {"assigned_in",cut.flow},{"assigned_with_deposits",incoming},{"service",node.service},
                   {"storage_slots",node.slots},{"travel_seconds",node.seconds}};
            if(external){
                row["peak_draw"]=cut.peak;
                row["synchronous_batch"]=cut.batch;
                row["transport_slack"]=node.service-cut.draw;
                // Scenario only: batch b plus r*T, T is free-flow time,
                // not a guaranteed delay in a congested installation.
                if(node.service+eps>=cut.draw)row["free_flow_stock_scenario"]=cut.batch+cut.draw*node.seconds;
                int parent=node.parent;
                double offered=parent<0?c.input:children[parent]==1?remainder[parent]:-1.;
                if(offered>=0){
                    offered=min(offered,node.service);
                    row["remaining_under_peak"]=offered;
                    remainder[i]=max(0.,offered-cut.local);
                }
            }
            report["cuts"].push_back(move(row));
        }
    }
    if(!model.covered)return report;
    auto& plant=model.plant;
    map<int,int> contacts;
    for(auto& stop:plant.stops)for(auto& pin:stop.take)if(pin.arm>=0)++contacts[pin.arm];
    for(auto [arm,n]:contacts)if(n>1)report["shared_hands"].push_back(arm+1+int(s.machines.size()));
    if(!report.contains("shared_hands"))return report;
    // Two explicit deterministic policies bracket no other policies.
    // These passive observations never enter the search budget or cache.
    Window w;
    for(auto policy:{Arbitration::First,Arbitration::Last}){
        auto trace=plant.run({{w.warmup,1.},{w.warmup+w.seconds,1.}},w.events/2,{}, {},nullptr,nullptr,{},policy);
        J probe={{"priority",policy==Arbitration::First?"first":"last"},{"events",trace.events},
                 {"truncated",trace.truncated},{"seconds",w.seconds}};
        if(!trace.truncated&&trace.samples.size()==2){
            auto& a=trace.samples.front();auto& b=trace.samples.back();
            for(auto& stop:plant.stops)for(auto& port:stop.take)if(port.external())
                probe["delivered"][stop.key]=(b.delivered[stop.key]-a.delivered[stop.key])/w.seconds;
        }
        report["priority_probes"].push_back(move(probe));
    }
    return report;
}
}
