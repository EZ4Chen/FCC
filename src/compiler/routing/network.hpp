#pragma once
#include "search/state.hpp"
#include "routing/transfer.hpp"
#include "routing/port_graph.hpp"

namespace physical {
// A port rewrite owns whole, directed service intervals. Eligibility is
// local to one station. Only obligations spanning the material stay global.
struct StationDomain {
    static bool accepts(const Problem& p,const Track& t){
        auto margin=p.boundary.find(t.key);
        return t.dir>=0&&!t.ordered&&!t.intakeOrder&&t.mate<0&&t.bus<0&&t.inletGroup<0&&
               !t.separateInlet&&!t.separateOutlet&&t.port==retention::Port::none&&!t.taps.empty()&&
               margin!=p.boundary.end()&&margin->second<=0&&!p.retention.contains(t.key)&&
               !p.perish.contains(t.key)&&ranges::all_of(t.taps,[&](auto& u){
                   return u.arm>=0&&u.machine>=0&&u.relay<0&&u.buffer<0&&u.chest<0&&
                          u.sorted<0&&u.amount*t.taps.front().amount>0;
               });
    }
    // A serial circuit is one ownership unit until it is repartitioned.
    // Never detach an ordinary stop from a mixed tail or a delivery.
    static vector<bool> movable(const Problem& p,const FactoryState& s,const set<string>& keys){
        vector<bool> keep(s.tracks.size());
        for(size_t i=0;i<keep.size();++i){
            auto& t=s.tracks[i];
            keep[i]=keys.contains(t.key)&&accepts(p,t);
        }
        for(auto& c:s.circuits){
            if(c.network)continue;
            if(c.fluid||c.through||c.input>0||c.output>0||
               ranges::any_of(c.tracks,[&](int i){return !keep.at(i);}))
                for(int i:c.tracks)keep.at(i)=false;
        }
        return keep;
    }
};
// Nonnegative node IDs identify whole stations in one physical mapping.
// Device i is ~i. Socket 0 is the anchor. Socket 1 is on the declared
// side. Two arcs with the same nodes are still distinct physical links.
struct PortPlan {
    struct Device {
        Point p;
        int dir,side;
        string name;
        int priority=-1;
        string filter;
        bool equalLoad=false;
        bool operator==(const Device&)const=default;
        bool join()const{return !side;}
        Point cell(int port)const{return port&&side?p+delta[(dir+side+4)%4]:p;}
        int facing(int port,bool output)const{return join()&&!output?(dir+(port?3:1))%4:dir;}
        Point mouth(int port,bool output)const{
            return cell(port)+delta[facing(port,output)]*(output?1:-1);
        }
    };
    struct Link {
        int from,out,to,in,tier=0;
        bool operator==(const Link&)const=default;
    };
    vector<Device> devices;
    vector<Link> links;
    // With a pooled inventory the graph owns the per-arm rates. A
    // frozen projection remains a separate, reproducible decision.
    set<string> pooled;
    bool empty()const{return devices.empty()&&links.empty()&&pooled.empty();}
    bool operator==(const PortPlan&)const=default;
    J encode()const{
        J sites=J::array(),edges=J::array();
        for(auto& d:devices){
            sites.push_back({d.p.x,d.p.y,d.dir,d.side,d.name,d.priority,d.filter});
            if(d.equalLoad)sites.back().push_back(true);
        }
        for(auto& e:links)edges.push_back({e.from,e.out,e.to,e.in,e.tier});
        J result={{"devices",move(sites)},{"links",move(edges)}};
        if(!pooled.empty())result["pooled"]=pooled;
        return result;
    }
    static PortPlan read(const J& row,size_t cells){
        const auto& sites=row.at("devices");
        const auto& edges=row.at("links");
        require(sites.is_array()&&edges.is_array()&&sites.size()<=cells&&edges.size()<=2*cells,
                "invalid port network size");
        PortPlan plan;
        if(row.contains("pooled")){
            auto& keys=row.at("pooled");
            require(keys.is_array()&&!keys.empty()&&keys.size()<=edges.size(),"invalid shared port inventories");
            for(auto& key:keys)require(plan.pooled.insert(key.get<string>()).second,"duplicate shared inventory");
        }
        for(auto& v:sites){
            require(v.is_array()&&(v.size()==7||(v.size()==8&&v.at(7)==true)),"invalid junction service");
            plan.devices.push_back({{v.at(0),v.at(1)},v.at(2),v.at(3),v.at(4),v.at(5),v.at(6),v.size()==8});
        }
        for(auto& v:edges)plan.links.push_back({v.at(0),v.at(1),v.at(2),v.at(3),v.at(4)});
        return plan;
    }
};

struct InstalledNetwork {
    // A path segment is owned by either a station, a device or a physical
    // link. Two material channels on one link never install it twice.
    map<int,vector<int>> nodes;
    vector<vector<int>> links;
    struct Segment {int from,to,out,in;double rate;int link;};
    struct Passage {
        vector<Segment> segments;
        map<int,int> devices; // installed asset -> node
        map<int,int> lanes;
    };
    map<string,Passage> passages;
};

struct BeltNetwork {
    struct Channel {int lane=-1;double rate=0;};
    using Stream=map<string,Channel>;
    struct Node {
        array<int,2> in{-1,-1},out{-1,-1};
        int tier=0;
        Stream items;
        int inputs()const{return int(in[0]>=0)+int(in[1]>=0);}
        int outputs()const{return int(out[0]>=0)+int(out[1]>=0);}
    };
    PortPlan plan;
    map<int,Node> nodes;
    vector<int> order;
    vector<Stream> streams;
    vector<int> tiers;
    map<string,vector<int>> stations;
    map<string,vector<Shipment>> shipments;
    CapacityFlow::Work projection;
    const PortPlan::Device& device(int node)const{return plan.devices.at(~node);}
    static void admit(bool condition,string_view reason){
        if(!condition)throw Blocked(Conflict::Interface,string(reason));
    }
    static int grade(const Problem& p,const PortPlan::Device& d){
        auto& types=d.join()?p.hw.grades:p.hw.splitters;
        auto i=types.find(d.name);
        admit(i!=types.end()&&(!d.join()||p.hw.belts.at(i->second).name==d.name),"unavailable junction");
        return i->second;
    }
    // Typing and socket ownership precede any capacity solve. A proposal
    // can be opened or reconnected without fixing a single tap quantity.
    struct Topology {};
    BeltNetwork(const Problem& p,const FactoryState& s,const PortPlan& proposal,Topology):plan(proposal){
        streams.resize(plan.links.size());tiers.resize(streams.size());
        for(int i=0;i<int(plan.devices.size());++i){
            auto& d=plan.devices[i];
            admit(d.dir>=0&&d.dir<4&&d.side>=-1&&d.side<=1&&
                  d.p.x>=0&&d.p.x<s.width&&d.p.y>=0&&d.p.y<s.height,"invalid junction pose");
            auto other=d.cell(1);
            admit(other.x>=0&&other.x<s.width&&other.y>=0&&other.y<s.height,"outside junction footprint");
            nodes[~i].tier=grade(p,d);
        }
        auto bind=[&](int node,int socket,bool output,int id){
            admit((node>=0?node<int(s.tracks.size()):nodes.contains(node))&&
                  socket>=0&&socket<=(node<0?1:0),"invalid belt socket");
            auto& v=nodes[node];
            auto& occupied=(output?v.out:v.in)[socket];
            admit(occupied<0,"belt socket used twice");
            occupied=id;
        };
        for(int i=0;i<int(plan.links.size());++i){
            auto& e=plan.links[i];
            admit(e.from!=e.to&&e.tier>=0&&e.tier<=p.hw.count(),"invalid port link");
            bind(e.from,e.out,true,i);bind(e.to,e.in,false,i);
        }
        map<int,int> waiting;
        for(auto& [id,v]:nodes){
            if(id>=0){
                auto& t=s.tracks[id];
                admit(StationDomain::accepts(p,t),"invalid internal belt station");
                admit((v.inputs()||t.rate()>0)&&(v.outputs()||t.rate()<0),"missing belt station connection");
            }else{
                auto& d=device(id);
                admit(v.in[0]>=0&&v.out[0]>=0,"missing junction socket");
                if(d.join())admit(v.inputs()==2&&v.outputs()==1&&d.priority<0&&d.filter.empty(),"invalid lane join");
                else if(!d.filter.empty())admit(v.inputs()==1&&v.outputs()==2&&d.priority==1,"invalid filter mode");
                else admit(v.inputs()+v.outputs()>=3&&d.priority==-1,"invalid distributor mode");
                admit(d.priority>=-1,"unknown junction priority");
            }
            if((waiting[id]=v.inputs())==0)order.push_back(id);
        }
        for(size_t i=0;i<order.size();++i){
            int id=order[i];auto& v=nodes.at(id);
            auto input=[&](int j)->const Stream&{return streams.at(v.in[j]);};
            if(id>=0){
                auto& t=s.tracks[id];
                if(v.inputs()){
                    auto& feed=input(0);
                    admit(feed.contains(t.key),"station material mismatch");
                    // A tap changes only its own balance. The other lane
                    // must have a real continuation, even at zero net demand.
                    if(feed.size()>1){
                        admit(v.outputs()==1&&t.rate()<0,"unseparated station lanes");
                        v.items=feed;
                    }
                }
                v.items.emplace(t.key,Channel{});
                stations[t.key].push_back(id);
            }else if(device(id).join()){
                for(int j:{0,1}){
                    admit(input(j).size()==1,"overlapping side load");
                    auto& key=input(j).begin()->first;
                    admit(v.items.emplace(key,Channel{j}).second,"duplicate material lane");
                }
            }else if(!device(id).filter.empty()){
                admit(input(0).size()==2&&input(0).contains(device(id).filter),"filter does not separate lanes");
                auto& a=input(0).begin()->first;
                auto& b=input(0).rbegin()->first;
                admit(p.prototype(a)!=p.prototype(b)||p.itemQuality(a)!=p.itemQuality(b),
                      "indistinguishable filter materials");
                v.items=input(0);
            }else{
                if(input(0).size()>1){
                    admit(v.inputs()==1&&v.outputs()==2,"overlapping mixed distributor inputs");
                }
                if(v.inputs()==2)admit(input(1).size()==1&&input(1).contains(input(0).begin()->first),
                                       "mixed distributor input");
                v.items=input(0);
            }
            if(id<0&&device(id).equalLoad)
                admit(v.outputs()==2&&v.items.size()==1,"equal service requires a single-material fork");
            for(int j:{0,1})if(int e=v.out[j];e>=0){
                auto& output=streams[e];
                if(id<0&&!device(id).filter.empty()){
                    for(auto& [key,_]:v.items)if((key==device(id).filter)==bool(j))output.emplace(key,Channel{});
                }else output=v.items;
                if(!--waiting.at(plan.links[e].to))order.push_back(plan.links[e].to);
            }
        }
        admit(order.size()==nodes.size(),"open or cyclic belt network");
        for(auto& key:plan.pooled)admit(stations.contains(key),"unknown shared inventory");
    }
    explicit BeltNetwork(const Problem& p,FactoryState& s,const PortPlan& proposal)
        :BeltNetwork(p,s,proposal,Topology{}){
        for(auto& [key,tracks]:stations)assign(p,s,key,tracks);
    }
    // Close all selected physical arcs before checking a cut. A spanning
    // forest alone need not carry the demand. Arc quantities are witnesses,
    // never a binding of one particular producer to a splitter outlet.
    void assign(const Problem& p,FactoryState& s,const string& key,const vector<int>& tracks){
        ContactFlow contacts{p,s,key};
        auto& model=contacts.transport;
        bool shared=plan.pooled.contains(key);
        if(shared)contacts.directHands();
        map<int,int> point;
        for(int id:order)if(nodes.at(id).items.contains(key))point[id]=model.flow.node();
        for(int id:tracks){
            auto& station=s.tracks[id];
            int at=point.at(id);
            if(!shared)model.fixed(at,station.rate());
            else for(auto& tap:station.taps){
                // Keep a contested receiver's original withdrawal when
                // its spare speed could consume a different goal's share.
                if(!contacts.attach(at,tap))model.fixed(at,tap.amount);
            }
        }
        vector<pair<int,CapacityFlow::Edge>> used;
        map<int,CapacityFlow::Edge> arcs;
        for(int j=0;j<int(plan.links.size());++j)if(streams[j].contains(key)){
            auto& link=plan.links[j];
            int upper=link.tier?link.tier:p.hw.count();
            for(int id:{link.from,link.to})if(id<0)upper=min(upper,nodes.at(id).tier);
            auto e=model.flow.link(point.at(link.from),point.at(link.to),p.hw.capacity(key,upper));
            used.emplace_back(j,e);arcs.emplace(j,e);
        }
        bool unresolved=false;
        bool feasible=contacts.assign([&](TransferFlow& t){
            auto& f=t.flow;
            for(auto [_,e]:used)if(!f.open(e))return false;
            vector<CapacityFlow::Limit> cuts;
            // Prefer equal service where the other outlets can actually donate
            // flow on a residual cycle. A constrained downstream cut may instead
            // require backpressure. Do not prescribe half before solving the cut.
            for(int id:order){
                auto& v=nodes.at(id);
                if(v.outputs()!=2||!arcs.contains(v.out[0])||!arcs.contains(v.out[1]))continue;
                auto a=arcs.at(v.out[0]),b=arcs.at(v.out[1]);
                if(id<0&&device(id).equalLoad){
                    cuts.push_back({{{a,1.},{b,-1.}},0.,true});
                    continue;
                }
                double gap=f.amount(b)-f.amount(a);
                if(abs(gap)<=eps)continue;
                auto before=f;
                f.pivot(gap>0?a:b,0.,abs(gap)*.5);
                if(ranges::any_of(used,[&](auto& item){return f.amount(item.second)<=0;})||
                   ranges::any_of(t.loads,[&](auto& load){return f.amount(load.edge)<=0;}))f=move(before);
            }
            if(!cuts.empty()){
                vector<CapacityFlow::Edge> active;
                for(auto& slot:t.loads)active.push_back(slot.edge);
                for(auto [_,e]:used)active.push_back(e);
                auto status=f.project(cuts,active,&projection);
                unresolved|=status==CapacityFlow::Projection::Unresolved;
                if(status!=CapacityFlow::Projection::Feasible)return false;
            }
            for(auto [j,e]:used){
                double q=streams[j].at(key).rate=f.amount(e);
                int grade=plan.links[j].tier?plan.links[j].tier:p.hw.tier(key,q);
                tiers[j]=max(tiers[j],grade);
            }
            return true;
        });
        if(!feasible){
            Blocked failure(Conflict::Capacity,unresolved?"joint flow unresolved":"junction capacity or material balance",-1,key);
            failure.flow=unresolved?Blocked::Flow::Unresolved:Blocked::Flow::FixedConflict;
            throw failure;
        }
        using Origins=map<int,double>;
        map<int,Origins> available;
        auto& deliveries=shipments[key];
        for(int id:order)if(point.contains(id)){
            auto& v=nodes.at(id);
            auto& contributions=available[id];
            double total=0;
            for(auto [_,q]:contributions)total+=q;
            double peak=total,arrived=total,change=0.;
            if(id>=0&&s.tracks[id].key==key)for(auto& tap:s.tracks[id].taps){
                if(tap.amount>0)contributions[tap.machine]+=tap.amount;
                else{
                    if(total<=0||!fcc::rates::atMost(-tap.amount-change,arrived))
                        throw Blocked("unsupplied graph tap",-1,key);
                    for(auto& [machine,q]:contributions)if(q>0){
                        double take=min(q,q*(-tap.amount/total));
                        deliveries.push_back({key,machine,tap.machine,take});q-=take;
                    }
                }
                total+=tap.amount;
                change+=tap.amount;
                peak=max(peak,total);
            }
            if(id>=0){
                v.tier=max(v.tier,p.hw.tier(key,peak));
                if(v.tier>p.hw.count())throw Blocked(Conflict::Capacity,"station lane capacity",-1,key);
            }
            double distributed=0;
            for(int edge:v.out)if(edge>=0&&streams[edge].contains(key)){
                double amount=streams[edge].at(key).rate;
                if(!(total>0&&amount>0))throw Blocked("empty junction link",-1,key);
                distributed+=amount;
                auto& next=available[plan.links[edge].to];
                for(auto [machine,q]:contributions)if(q>0)next[machine]+=q*(amount/total);
            }
            if(!fcc::rates::balanced(arrived,change,distributed))throw Blocked("unbalanced junction",-1,key);
            v.items.at(key).rate=peak;
            available.erase(id);
        }
    }

};
} // namespace physical
