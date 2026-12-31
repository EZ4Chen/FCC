#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <limits>
#include <set>
#include <vector>
#include "placement/transport.hpp"

namespace physical {
// One directed material passage. Each additional inlet is an edge,
// never a second copy of the receiving stop or its inventory. A side
// load starts a separate passage for each material on the common belt.
// Only taps and junctions need vertices. Between them keep minimum
// capacity, absolute flight time, and the originating physical entity.
struct DirectedSupply {
    struct Stop {
        int parent,asset;
        double capacity,seconds;
        // capacity bounds the incoming cut. A tap on a faster tile can
        // add material downstream of that cut.
        double service=capacity;
        bool overflow=false;
        double slots=0,contactSeconds=0;
        struct Inlet {int parent;double seconds,capacity;};
        std::vector<Inlet> extra;
    };
    struct Port {int node,source,arm;double rate;bool both=false;int relay=-1;};
    std::vector<Stop> stops;
    std::vector<Port> deposits,draws;
    bool joined=false;
    void join(int id,int parent,double seconds,double capacity){
        if(parent<0||parent>=id||seconds<0||capacity<=0)throw std::logic_error("invalid supply inlet");
        stops.at(id).extra.push_back({parent,seconds,capacity});
        joined=true;
    }
    int add(int parent,int asset,double capacity,double seconds){
        stops.push_back({parent,asset,capacity,seconds});
        return int(stops.size())-1;
    }
    // Independent legs of the same material share the stress scenario
    // (and possibly a producer), never a fictitious edge between them.
    void append(const DirectedSupply& leg){
        int offset=int(stops.size());
        joined|=leg.joined;
        for(auto stop:leg.stops){
            if(stop.parent>=0)stop.parent+=offset;
            for(auto& v:stop.extra)v.parent+=offset;
            stops.push_back(stop);
        }
        for(auto u:leg.draws){u.node+=offset;draws.push_back(u);}
        for(auto u:leg.deposits){u.node+=offset;deposits.push_back(u);}
    }
    // A negative distance is a directed cut, never zero delivery time.
    double travel(int from,int to)const{
        if(from<0||to<from)return -1.;
        if(joined){
            std::vector<double> arrival(to+1,-1.);
            arrival[from]=0;
            for(int i=from+1;i<=to;++i){
                const auto& stop=stops.at(i);
                auto visit=[&](int u,double t){
                    if(arrival[u]<0)return;
                    double q=arrival[u]+t;
                    if(arrival[i]<0||q<arrival[i])arrival[i]=q;
                };
                if(stop.parent>=0)visit(stop.parent,stop.seconds-stops[stop.parent].seconds);
                for(auto& e:stop.extra)visit(e.parent,e.seconds);
            }
            return arrival[to];
        }
        double arrival=stops.at(to).seconds;
        while(to>from)to=stops.at(to).parent;
        return to==from?arrival-stops.at(from).seconds:-1.;
    }
    // A pulse at the measurement cut is ahead of the hand that spends
    // it. Count planned rate * travel for each withdrawal, once. Several
    // upstream sensors can serve the same tap, only the longest reachable
    // flight is reserved. Local withdrawal pulses have no forward flight.
    double outstanding(const std::set<int>& sensors,const std::set<int>& arms)const{
        std::vector<double> flight(stops.size(),-1.);
        for(auto& p:deposits)if(p.arm>=0&&sensors.contains(p.arm))flight[p.node]=0;
        for(size_t i=0;i<stops.size();++i){
            auto& s=stops[i];
            if(sensors.contains(s.asset))flight[i]=0;
            if(s.parent>=0&&flight[s.parent]>=0)
                flight[i]=flight[s.parent]+s.seconds-stops[s.parent].seconds;
            for(auto& e:s.extra)if(flight[e.parent]>=0)
                flight[i]=std::max(flight[i],flight[e.parent]+e.seconds);
        }
        double count=0;
        for(auto& p:draws)if(arms.contains(p.arm)&&flight[p.node]>0)count+=p.rate*flight[p.node];
        return count;
    }
    static int creditLimit(int hands,int denominator,double outstanding){
        // Keep headroom for two more hand pulses and circuit latency even
        // at the largest exact integer ratio emitted by shareRatio().
        double bound=std::numeric_limits<int>::max()-(2.*hands+8)*denominator;
        double units=2.*hands+std::ceil(std::max(0.,outstanding-1.e-8));
        return int(std::min(bound,units*denominator));
    }
    // Exact max flow for a divergent tree with point injections and
    // fixed tap demands. After solving children, a node can draw only
    // its outstanding amount from its single parent. Unused supply
    // below that cut has no edge back to its siblings or ancestors.
    double unmet(double scale,int missing,std::vector<double>& need,bool open=false)const{
        if(joined){
            // A reverse tree sweep would charge a shared deficit twice.
            // Split a vertex to bound the service of all its inputs jointly.
            CapacityFlow flow(2*int(stops.size()));
            double total=0;
            for(int i=0;i<int(stops.size());++i){
                auto& u=stops[i];
                flow.link(2*i,2*i+1,u.service);
                if(open&&u.overflow)continue;
                if(u.parent>=0)flow.link(2*u.parent+1,2*i,u.capacity);
                for(auto& e:u.extra)flow.link(2*e.parent+1,2*i,e.capacity);
            }
            for(auto& src:deposits)if(src.source!=missing)flow.link(flow.source,2*src.node,src.rate);
            for(auto& d:draws){
                total+=d.rate*scale;flow.link(2*d.node+1,flow.sink,d.rate*scale);
            }
            return std::max(0.,total-flow.solve(0.));
        }
        need.assign(stops.size(),0.);
        for(auto& sink:draws)need.at(sink.node)+=sink.rate*scale;
        for(auto& src:deposits)if(src.source!=missing)need.at(src.node)-=src.rate;
        double lost=0;
        for(size_t i=stops.size();i-->0;){
            auto& u=stops[i];
            double q=std::max(0.,need[i]);
            double allowed=u.parent<0||(open&&u.overflow)?0.:std::min(u.capacity,q);
            lost+=q-allowed;
            if(u.parent>=0)need.at(u.parent)+=allowed;
        }
        return lost;
    }
    struct Exposure {int source=-1; double lost=0,fraction=0;};
    // As long as the preferred output accepts every item, nothing can
    // cross the overflow edge. Later deposits still serve their own taps.
    // This diagnostic measures dependence on backing up the preferred leg.
    double unprimed()const{
        if(std::ranges::none_of(stops,&Stop::overflow))return 0.;
        double total=0;
        for(auto& v:draws)total+=v.rate;
        std::vector<double> work;
        return total>0?unmet(1.,-1,work,true)/total:0.;
    }
    // Local stress, not a feasibility condition. All outlets ask for
    // their proportional share of the remaining planned supply. One
    // machine may have multiple depositing arms, which fail together.
    template<class Evaluate>
    Exposure stress(Evaluate evaluate)const{
        Exposure best;
        if(deposits.size()<2||draws.size()<2)return best;
        std::map<int,double> bySource;
        double supply=0,demand=0;
        for(auto& u:deposits){bySource[u.source]+=u.rate;supply+=u.rate;}
        for(auto& u:draws)demand+=u.rate;
        if(bySource.size()<2||demand<=0)return best;
        for(auto [id,amount]:bySource){
            double scale=std::clamp((supply-amount)/demand,0.,1.);
            double missing=evaluate(scale,id);
            if(missing>best.lost+1.e-8)best={id,missing,missing/demand};
        }
        return best;
    }
    Exposure outage()const{
        std::vector<double> work;
        return stress([&](double scale,int id){return unmet(scale,id,work);});
    }
    // Pipe boxes form a directed graph after two-way contacts have
    // been contracted. A box can have multiple incoming valves. A tree
    // sweep would count the same deficit against several inlets.
    Exposure hydraulic(const std::vector<std::pair<int,int>>& valves)const{
        if(deposits.empty()||std::ranges::all_of(deposits,[&](auto& u){return u.node==deposits.front().node;}))return {};
        return stress([&](double scale,int missing){
            CapacityFlow flow(int(stops.size()));
            double required=0;
            for(auto& v:draws){
                required+=scale*v.rate;
                flow.link(v.node,flow.sink,scale*v.rate);
            }
            for(auto& u:deposits)if(u.source!=missing)flow.link(flow.source,u.node,u.rate);
            for(auto [a,b]:valves)if(a!=b)flow.link(a,b,required);
            return required-flow.solve(1.e-10);
        });
    }
};
}
