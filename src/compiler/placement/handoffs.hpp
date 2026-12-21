#pragma once
#include "search/state.hpp"
#include "placement/transport.hpp"

namespace physical {
// Stable IDs are sufficient for replay. Derive amounts from the untouched
// process rates, never from a quantity supplied by a saved placement.
using Handoff=tuple<string,int,int>;
struct HandComponent {
    vector<int> devices;
    vector<Shipment> flows;

    // Removing a contact releases volume at both ends. The residual
    // network can redirect it through the surviving contacts, including
    // paths that have to decrease one old edge first. Only the slack of
    // each original pin enters the network. Keep the mixed belt plan as
    // a separate choice, since a larger direct load may need more space.
    template<class PinRate>
    void extend(SiteDomain& sites,PinRate rate){
        map<string,vector<size_t>> byItem;
        for(size_t i=0;i<flows.size();++i)byItem[flows[i].key].push_back(i);
        for(auto& [key,edges]:byItem){
            map<int,int> rows,cols;
            map<int,double> slack;
            for(auto i:edges){
                auto& f=flows[i];
                rows.try_emplace(f.from,int(rows.size()));
                cols.try_emplace(f.to,int(cols.size()));
                for(int id:{f.from,f.to})slack.try_emplace(id,rate(id,key)).first->second-=f.rate;
            }
            auto room=[&](const auto& v){return slack.at(v.first)>eps;};
            if(!ranges::any_of(rows,room)||!ranges::any_of(cols,room))continue;
            Transport network(int(rows.size()),int(cols.size()));
            for(auto [id,k]:rows)network.supply(k,max(0.,slack.at(id)));
            for(auto [id,k]:cols)network.demand(k,max(0.,slack.at(id)));
            for(auto i:edges){
                auto& f=flows[i];
                network.contact(rows.at(f.from),cols.at(f.to),min(rate(f.from,key),rate(f.to,key)),f.rate);
            }
            if(network.solve(eps)<=eps)continue;
            if(!ranges::all_of(edges,[&](size_t i){
                auto& f=flows[i];
                return network.activate(rows.at(f.from),cols.at(f.to));
            }))continue;
            if(!sites.choose({"balance:"+key,rows.begin()->first,cols.begin()->first},2))continue;
            for(auto i:edges){
                auto& f=flows[i];
                f.rate=network.flow(rows.at(f.from),cols.at(f.to));
            }
        }
    }

    // With no open taps the direct margins are fixed. When a pin can
    // exchange with the belt, connect it to the material balance node.
    // This is a relaxation until the belt order and bases are installed.
    // Outside shares and other materials remain unchanged.
    template<class Capacity>
    optional<vector<Shipment>> project(Capacity capacity,const set<Handoff>& mixed={})const{
        auto result=flows;
        map<string,vector<size_t>> affected;
        vector<double> upper;
        for(auto& f:flows){
            double cap=capacity(f);
            if(cap<=eps)return {};
            upper.push_back(cap);
            if(f.rate>cap+eps||mixed.contains({f.key,f.from,f.to}))affected.try_emplace(f.key);
        }
        for(size_t i=0;i<flows.size();++i)
            if(auto it=affected.find(flows[i].key);it!=affected.end())it->second.push_back(i);
        for(auto& [_,edges]:affected){
            map<int,int> rows,cols;
            double total=0;
            for(auto i:edges){
                auto& f=flows[i];
                rows.try_emplace(f.from,int(rows.size()));
                cols.try_emplace(f.to,int(cols.size()));
                total+=f.rate;
            }
            Transport network(int(rows.size()),int(cols.size()));
            for(auto i:edges){
                auto& f=flows[i];
                int a=rows.at(f.from),b=cols.at(f.to);
                network.supply(a,f.rate);network.demand(b,f.rate);
                network.contact(a,b,min(upper[i],total));
            }
            set<int> deposits,withdrawals;
            for(auto i:edges){
                auto& f=flows[i];
                if(!mixed.contains({f.key,f.from,f.to}))continue;
                deposits.insert(rows.at(f.from));withdrawals.insert(cols.at(f.to));
            }
            vector<CapacityFlow::Edge> taps;
            if(!deposits.empty()){
                int belt=network.node();
                for(int id:deposits)taps.push_back(network.link(id,belt,total));
                for(int id:withdrawals)taps.push_back(network.link(belt,network.rows+id,total));
            }
            if(!fcc::rates::atMost(total,network.solve(0)))return {};
            for(auto e:taps)if(!network.open(e))return {};
            for(auto i:edges){
                auto& f=flows[i];
                if(!network.activate(rows.at(f.from),cols.at(f.to)))return {};
            }
            for(auto i:edges){
                auto& f=result[i];
                f.rate=network.flow(rows.at(f.from),cols.at(f.to));
            }
        }
        return result;
    }
};

// Orders choose a contact window. The sparse interval intersection, a
// capacitated transport and an interior (proportional) flow are distinct
// proposals. The last exposes cycles even when no arc is saturated.
template<class Eligible>
inline map<Handoff,double> handoffFlows(const Problem& p,Eligible eligible,SiteDomain& order){
    struct PinRate {int id;double amount;double peak;};
    struct Flow {vector<PinRate> sources,sinks;};
    map<string,Flow> streams;
    for(auto& m:p.modules)if(eligible(p,m))for(auto& pin:m.pins){
        if(pin.fluid||!p.directMaterial(pin.key))continue;
        auto& flow=streams[pin.key];
        auto& ends=pin.amount>0?flow.sources:flow.sinks;
        double rate=abs(pin.amount)*m.crafts/m.count;
        double peak=pin.amount>0?p.moves.peak(p.hw.stackCap(pin.key),m.filtered.contains(pin.key)):0.;
        for(int i=0;i<m.count;++i)ends.push_back({m.first+i,rate,peak});
    }
    map<Handoff,double> contacts;
    for(auto& [key,stream]:streams){
        if(stream.sources.empty()||stream.sinks.empty())continue;
        bool competing=p.competingDraw(key);
        if(competing&&!fcc::rates::atMost(ranges::min(stream.sources,{},&PinRate::amount).amount,
                                           ranges::max(stream.sinks,{},&PinRate::amount).amount))continue;
        auto propose=[&](const PinRate& a,const PinRate& b,double rate){
            if(a.id==b.id||a.peak<=eps||rate<=eps)return;
            // A dedicated source cannot starve a second delivery. Check
            // its original supply, not the residual after another match.
            if(competing&&!fcc::rates::atMost(a.amount,rate))return;
            contacts.emplace(Handoff{key,a.id,b.id},rate);
        };
        // Prefix intersections depend on both endpoint orders. Under
        // unequal rates even the number of contacts can change.
        int supplier=stream.sources.front().id,consumer=stream.sinks.front().id;
        order.order("supply:"+key,supplier,stream.sources);
        order.order("demand:"+key,consumer,stream.sinks);
        auto& sources=stream.sources;
        auto& sinks=stream.sinks;
        int n=int(sources.size()),m=int(sinks.size());
        // One group bounds the dense subproblem. Endpoint permutations let
        // any devices enter the window. Outside it the belt residual is
        // conserved, including a partially satisfied source or sink.
        bool possible=p.limit>=3&&n+m>2;
        bool tight=possible&&ranges::any_of(sources,[](const PinRate& v){return v.amount>v.peak+eps;});
        enum class Mode { Intervals, Capacity, Spread };
        array modes{Mode::Intervals,Mode::Capacity,Mode::Spread};
        if(tight)swap(modes[0],modes[1]);
        auto mode=possible?modes[order.choose({"transport:"+key,supplier,consumer},int(modes.size()))]:Mode::Intervals;
        int width=0;
        if(possible&&n+m>p.limit){
            int lo=max(1,p.limit-m),hi=min(n,p.limit-1);
            int preferred=clamp(int(lround(double(p.limit)*n/(n+m))),lo,hi);
            SiteKey axis{"window:"+key,supplier,consumer};
            int rank=order.choose(axis,hi-lo+1);
            // Expose the axis to future modes. A window width is not a
            // distinct decision, or a sample, under prefix intersection.
            if(mode==Mode::Intervals)order.used.erase(axis);
            width=lo+(preferred-lo+rank)%(hi-lo+1);
        }
        auto distribute=[&](int from,int to,int rows,int cols){
            Transport network(rows,cols);
            double supply=0,demand=0;
            for(int i=0;i<rows;++i){
                supply+=sources[from+i].amount;network.supply(i,sources[from+i].amount);
            }
            for(int j=0;j<cols;++j){
                demand+=sinks[to+j].amount;network.demand(j,sinks[to+j].amount);
            }
            for(int i=0;i<rows;++i)for(int j=0;j<cols;++j){
                auto& a=sources[from+i];auto& b=sinks[to+j];
                if(a.id==b.id||a.peak<=eps)continue;
                double spread=a.amount*b.amount/max(supply,demand);
                network.contact(i,j,mode==Mode::Capacity?a.peak:spread);
            }
            network.solve(eps);
            network.eachContact([&](int i,int j,double q){
                propose(sources[from+i],sinks[to+j],q);
            });
        };
        if(mode!=Mode::Intervals){
            for(int from=0,to=0;from<n&&to<m;){
                int rows=width?min(n-from,width):n;
                int cols=min(m-to,p.limit-rows);
                distribute(from,to,rows,cols);
                from+=rows;to+=cols;
            }
            continue;
        }
        int i=0,j=0;
        double supply=sources.front().amount,demand=sinks.front().amount;
        while(i<n&&j<m){
            double rate=min(supply,demand);
            propose(sources[i],sinks[j],rate);
            supply-=rate;demand-=rate;
            if(supply<=eps){
                ++i;
                if(i<n)supply=sources[i].amount;
            }
            if(demand<=eps){
                ++j;
                if(j<m)demand=sinks[j].amount;
            }
        }
    }
    return contacts;
}

inline vector<HandComponent> handoffComponents(const Problem& p,const map<Handoff,double>& flows,
                                        const set<Handoff>& chosen,vector<bool>& mapped){
    vector<int> parent(mapped.size());
    iota(parent.begin(),parent.end(),0);
    auto root=[&](int id){
        while(parent[id]!=id){parent[id]=parent[parent[id]];id=parent[id];}
        return id;
    };
    for(auto& edge:chosen){
        require(flows.contains(edge),"invalid direct edge");
        auto& [key,a,b]=edge;
        parent[root(a)]=root(b);
        mapped[a]=mapped[b]=true;
    }
    map<int,size_t> ids;
    vector<HandComponent> components;
    for(int i=0;i<int(mapped.size());++i)if(mapped[i]){
        auto [it,added]=ids.try_emplace(root(i),ids.size());
        if(added)components.emplace_back();
        auto& group=components[it->second];
        group.devices.push_back(i);
        if(group.devices.size()>size_t(p.limit))throw Blocked(Conflict::Interface,"direct component exceeds group limit");
    }
    for(auto& edge:chosen){
        auto& [key,a,b]=edge;
        components[ids.at(root(a))].flows.push_back({key,a,b,flows.at(edge)});
    }
    return components;
}
}
