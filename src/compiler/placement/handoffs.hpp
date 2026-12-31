#pragma once
#include "search/state.hpp"
#include "placement/transport.hpp"

namespace physical {
// Stable IDs are sufficient for replay. Derive amounts from the untouched
// process rates, never from a quantity supplied by a saved placement.
using Handoff=tuple<string,int,int>;
struct HandPort {double margin=0;bool belt=false;};
// A production pin and a consumption pin are distinct even on one machine.
using HandPorts=map<string,map<pair<int,bool>,HandPort>>;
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

    // Select the belt incidences, not an amount per direct edge. The
    // paired move releases a share of the current direct margins. For a
    // multi-contact component the two ends can instead move independently
    // against the original gross margins, closing any unselected taps.
    template<class Gross>
    HandPorts ports(const Problem& p,SiteDomain& sites,Gross gross)const{
        HandPorts result;
        for(auto& f:flows)if(!p.competingDraw(f.key)){
            auto& pins=result[f.key];
            auto& send=pins[{f.from,true}];auto& take=pins[{f.to,false}];
            send.margin+=f.rate;take.margin+=f.rate;
            if(sites.choose({"belt:"+f.key,f.from,f.to},2))send.belt=take.belt=true;
        }
        for(auto& [key,pins]:result){
            if(pins.size()<=2||ranges::any_of(pins,[](auto& v){return v.second.belt;}))continue;
            for(auto& [pin,port]:pins){
                auto [id,send]=pin;
                port.belt=sites.choose({"belt-pin:"+key,id,int(send)},2)!=0;
                port.margin=gross(id,key);
            }
        }
        erase_if(result,[](auto& item){
            return ranges::none_of(item.second,[](auto& v){return v.second.belt;});
        });
        return result;
    }

    // The balance vertex is a relaxation until actual belt paths and
    // inserters are installed. Its net flow is fixed, never its fanout.
    template<class Capacity>
    optional<vector<Shipment>> project(Capacity capacity,const HandPorts& ports={})const{
        auto result=flows;
        map<string,vector<size_t>> affected;
        vector<double> upper;
        for(auto& f:flows){
            double cap=capacity(f);
            if(cap<=eps)return {};
            upper.push_back(cap);
            if(f.rate>cap+eps||ports.contains(f.key))affected.try_emplace(f.key);
        }
        for(size_t i=0;i<flows.size();++i)
            if(auto it=affected.find(flows[i].key);it!=affected.end())it->second.push_back(i);
        for(auto& [key,edges]:affected){
            map<int,int> rows,cols;
            for(auto i:edges){
                auto& f=flows[i];
                rows.try_emplace(f.from,int(rows.size()));
                cols.try_emplace(f.to,int(cols.size()));
            }
            Transport network(int(rows.size()),int(cols.size()));
            vector<CapacityFlow::Edge> taps;
            auto selected=ports.find(key);
            if(selected!=ports.end()){
                int belt=network.node();
                double balance=0;
                for(auto& [pin,port]:selected->second){
                    auto [id,send]=pin;
                    if(send){
                        int row=rows.at(id);
                        network.supply(row,port.margin);
                        balance+=port.margin;
                        if(port.belt)taps.push_back(network.link(row,belt,port.margin));
                    }else{
                        int col=cols.at(id);
                        network.demand(col,port.margin);
                        balance-=port.margin;
                        if(port.belt)taps.push_back(network.link(belt,network.rows+col,port.margin));
                    }
                }
                if(balance>0)network.link(belt,network.sink,balance);
                if(balance<0)network.link(network.source,belt,-balance);
            }
            for(auto i:edges){
                auto& f=flows[i];
                int a=rows.at(f.from),b=cols.at(f.to);
                if(selected==ports.end()){
                    network.supply(a,f.rate);network.demand(b,f.rate);
                }
                network.contact(a,b,upper[i]);
            }
            if(!network.realize(taps))return {};
            for(auto i:edges){
                auto& f=result[i];
                f.rate=network.flow(rows.at(f.from),cols.at(f.to));
            }
        }
        return result;
    }
};

// A group need not contain the same ratio of suppliers to receivers as
// its neighbor. Order both lists by connected component, then mark the
// end of each component on each list. Unused endpoints go at the end.
// Pairing the resulting intervals can expose any bounded component
// without building a whole-plant Cartesian product of contacts.
struct ContactBlocks {
    vector<int> sources,sinks;
    bool open(SiteDomain& order,const string& key,int a,int b,int n,int m,int limit){
        if(limit<2||n+m<=2)return false;
        if(n+m<=limit){
            if(!order.choose({"window-support:"+key,a,b},2))return false;
        }else{
            for(int i=1;i<n;++i)
                if(order.choose({"window-source:"+key,a,i},2))sources.push_back(i);
            for(int j=1;j<m;++j)
                if(order.choose({"window-demand:"+key,b,j},2))sinks.push_back(j);
            if(sources.empty()&&sinks.empty())return false;
        }
        sources.push_back(n);sinks.push_back(m);
        return true;
    }
    template<class Visit>
    void each(int limit,Visit visit)const{
        int a=0,b=0;
        for(size_t k=0;k<min(sources.size(),sinks.size());++k){
            if((sources[k]-a)+(sinks[k]-b)<=limit)
                for(int i=a;i<sources[k];++i)for(int j=b;j<sinks[k];++j)visit(i,j);
            a=sources[k];b=sinks[k];
        }
    }
};

// Orders choose a contact window. The sparse interval intersection, a
// capacitated transport and an interior (proportional) flow are distinct
// proposals. The last exposes cycles even when no arc is saturated.
template<class Eligible>
inline map<Handoff,double> handoffFlows(const Problem& p,Eligible eligible,SiteDomain& order,
                                       const set<Handoff>* selected=nullptr){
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
        // Automatic completion clocks bound long-run consumption only.
        // Do not substitute them for a strong proportional allocation,
        // an external drain, or a receiver without a delivery obligation.
        // Placement and replay still have to realize the actual clocks.
        if(competing&&p.quota&&p.signalMode=="auto"&&p.boundary.at(key)==0&&
           ranges::all_of(p.production.material(key).sinks,[&](int i){
               auto& port=p.production.ports.at(i);
               if(port.external())return false;
               auto& m=p.modules.at(port.step);
               for(int id=m.first;id<m.first+m.count;++id)if(!p.deliveryLimits.contains(id))return false;
               return m.finished&&!m.thermal&&!m.launch&&!m.landing&&!m.laboratory;
           })&&order.choose({"paced:"+key,stream.sources.front().id,stream.sinks.front().id},2))
            competing=false;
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
        ContactBlocks blocks;
        if(blocks.open(order,key,supplier,consumer,n,m,p.limit)){
            // Discovery exposes possible edges. Bind rates only after
            // the subset is known. Dividing each margin by its selected
            // degree leaves a positive share at both ends of every edge.
            // The unassigned difference remains available to the belt.
            vector<int> send(n),take(m);
            vector<double> reserved(m);
            auto contains=[&](int i,int j){
                return !selected||selected->contains({key,sources[i].id,sinks[j].id});
            };
            if(selected)blocks.each(p.limit,[&](int i,int j){
                if(!contains(i,j))return;
                ++send[i];++take[j];reserved[j]+=sources[i].amount;
                if(competing&&(send[i]>1||!fcc::rates::atMost(reserved[j],sinks[j].amount)))
                    throw Blocked(Conflict::Controls,"incompatible dedicated sources",-1,key);
            });
            blocks.each(p.limit,[&](int i,int j){
                if(!contains(i,j))return;
                auto& a=sources[i];auto& b=sinks[j];
                if(competing&&!fcc::rates::atMost(a.amount,b.amount))return;
                double amount=competing?a.amount:min({a.amount/max(1,send[i]),b.amount/max(1,take[j]),a.peak});
                if(selected&&amount<=eps)throw Blocked(Conflict::Capacity,"direct share below resolution",-1,key);
                propose(a,b,amount);
            });
            continue;
        }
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

// A component is a single bank in this embedding. Test that particular
// opening before spending a layout trial. Subsets have their own domains.
struct HandGroups {
    vector<int> parent;
    int largest=0;
    explicit HandGroups(size_t machines):parent(machines,-1){}
    int root(int id){
        while(parent[id]>=0){
            if(parent[parent[id]]>=0)parent[id]=parent[parent[id]];
            id=parent[id];
        }
        return id;
    }
    void join(const Handoff& edge){
        int a=root(get<1>(edge)),b=root(get<2>(edge));
        if(a==b)return;
        if(parent[a]>parent[b])swap(a,b);
        parent[a]+=parent[b];parent[b]=a;
        largest=max(largest,-parent[a]);
    }
};
inline vector<HandComponent> handoffComponents(const Problem& p,const map<Handoff,double>& flows,
                                        const set<Handoff>& chosen,vector<bool>& mapped){
    HandGroups groups(mapped.size());
    for(auto& edge:chosen){
        require(flows.contains(edge),"invalid direct edge");
        auto& [key,a,b]=edge;
        groups.join(edge);
        if(groups.largest>p.limit)throw Blocked(Conflict::Interface,"direct component exceeds group limit");
        mapped[a]=mapped[b]=true;
    }
    map<int,size_t> ids;
    vector<HandComponent> components;
    for(int i=0;i<int(mapped.size());++i)if(mapped[i]){
        auto [it,added]=ids.try_emplace(groups.root(i),ids.size());
        if(added)components.emplace_back();
        auto& group=components[it->second];
        group.devices.push_back(i);
    }
    for(auto& edge:chosen){
        auto& [key,a,b]=edge;
        components[ids.at(groups.root(a))].flows.push_back({key,a,b,flows.at(edge)});
    }
    return components;
}
}
