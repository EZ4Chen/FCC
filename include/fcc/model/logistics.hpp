#pragma once
#include <fcc/model/production.hpp>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace fcc::logistics {
// X is a witness of shipment amounts. Machine IDs refer to this workload,
// -1 to the corresponding external side. Physical arms and belts belong
// to T/R, so several shipments can use one resource or vice versa.
struct Shipment {std::string key;int from,to;double rate;};
struct Margins {
    struct Amounts {double sent=0,taken=0;};
    std::map<std::pair<int,std::string>,Amounts> totals;

    void adjust(const Shipment& f,double change){
        totals[{f.from,f.key}].sent+=change;
        totals[{f.to,f.key}].taken+=change;
    }
    double residual(int machine,const std::string& key,double gross,double tolerance)const{
        if(totals.empty())return gross;
        auto i=totals.find({machine,key});
        if(i==totals.end())return gross;
        double q=gross>0?gross-i->second.sent:gross+i->second.taken;
        return std::abs(q)<=tolerance*std::abs(gross)?0.:q;
    }
};

// A partial topology over the logical ports of G. An absent connection
// leaves a decision open. In particular, do not enumerate or commit the
// source x sink product, and do not infer reachability from shipment rates.
enum class Medium { Handling, Direct, Belt, Pipe };
enum class Lane { Unbound, A, B };
// A physical resource can serve several material-specific junctions. Only
// arcs through the SAME junction imply transfer. Sharing a device does not.
enum class Function { Conveyor, Hand, Inventory, Distributor, Pipe, Selector, Continuation };
struct Mount {
    std::string prototype,quality;
    int x,y,heading,side=0;
    bool operator==(const Mount&)const=default;
};
struct Resource {
    Function function;
    // Active sockets on an explicit distributor. Socket ids are local to
    // this device. -1 denotes no priority, including an unfiltered balance.
    static constexpr int undecided=-2;
    int inputs=0,outputs=0,priority=-1;
    std::string filter,quality;
    std::optional<Mount> mount;
    std::vector<std::string> excluded; // items retained before a sorting relay
    bool operator==(const Resource&)const=default;
};
struct Channel {
    Medium medium;
    int resource=-1;
    Lane lane=Lane::Unbound;
    int outlet=-1,inlet=-1;
    bool operator==(const Channel&)const=default;
};
// A station's end contacts survive route reversal and a renumbering of
// the mapping. Interior contacts can move to admit power poles. Their
// final order and hardware are represented separately in the graph.
struct Station {
    using Contact=std::tuple<std::string,int,int,int>; // operation, local machine, x, y
    Contact first,last;
    int role=0;
    auto operator<=>(const Station&)const=default;
};
struct Visit {
    int node;
    Station station;
    bool operator==(const Visit&)const=default;
};
struct Transport {
    struct Node {
        int material;
        int port=-1;       // no production port at a transit junction
        int machine=-1;    // optional refinement of a logical port
        std::vector<int> exits;
        int device=-1;
        int inventory=-1;
    };
    struct Arc {
        int from,to;
        Channel channel;
        // A cut retains BOTH socket identities. There is one unresolved
        // connection, never two independent supplies of the same item.
        bool linked=true;
    };
    const production::Graph& contract;
    std::vector<Node> nodes;
    std::vector<Arc> arcs;
    std::vector<Resource> resources;
    std::vector<std::vector<Visit>> service;
    explicit Transport(const production::Graph& g):contract(g){}
    Transport(production::Graph&&)=delete;

    const production::Port& binding(int port,int machine)const{
        const auto& pin=contract.ports.at(port);
        if(machine!=-1){
            if(pin.external())throw std::invalid_argument("external machine binding");
            auto& step=contract.steps.at(pin.step);
            if(machine<step.first||machine>=step.first+step.count)
                throw std::invalid_argument("machine outside operation");
        }
        return pin;
    }
    int terminal(int port,int machine=-1){
        nodes.push_back({binding(port,machine).material,port,machine});
        return int(nodes.size())-1;
    }
    int resource(Resource r){
        resources.push_back(std::move(r));
        return int(resources.size())-1;
    }
    int junction(int material,int device=-1,int inventory=-1){
        if(material<0||material>=int(contract.materials.size()))throw std::out_of_range("unknown material");
        nodes.push_back({material,-1,-1,{},device,inventory});
        return int(nodes.size())-1;
    }
    // The arc ID distinguishes parallel resources. A common resource or a
    // common origin does not imply that the two arcs carry equal flow.
    void endpoints(int from,int to,const Channel& channel)const{
        const auto& a=nodes.at(from);
        const auto& b=nodes.at(to);
        bool fluid=contract.materials.at(a.material).fluid;
        if(a.material!=b.material||(channel.medium==Medium::Pipe&&!fluid)||
           (channel.medium!=Medium::Pipe&&fluid)||(channel.medium!=Medium::Belt&&channel.lane!=Lane::Unbound)||
           (a.port>=0&&!contract.ports.at(a.port).source())||
           (b.port>=0&&contract.ports.at(b.port).source()))
            throw std::invalid_argument("incompatible transport endpoints");
    }
    int connect(int from,int to,Channel channel,bool linked=true){
        endpoints(from,to,channel);
        int id=int(arcs.size());
        arcs.push_back({from,to,channel,linked});
        nodes[from].exits.push_back(id);
        return id;
    }
    // Cut edges still own their two sockets. Only this simultaneous
    // permutation changes ownership; the inverse restores the same slots.
    // Validate the entire replacement before touching the graph.
    void reconnect(const std::vector<int>& cut,const std::vector<int>& mate){
        if(cut.size()!=mate.size())throw std::invalid_argument("unpaired cut");
        std::vector<bool> taken(cut.size());
        std::vector<std::pair<int,int>> destinations;
        std::map<int,bool> ids;
        for(size_t i=0;i<cut.size();++i){
            const auto& a=arcs.at(cut[i]);
            int j=mate[i];
            if(a.linked||!ids.emplace(cut[i],true).second||unsigned(j)>=cut.size()||taken[j])
                throw std::invalid_argument("invalid open socket");
            taken[j]=true;
            const auto& b=arcs.at(cut[j]);
            if(a.channel.medium!=b.channel.medium||a.channel.lane!=b.channel.lane||
               (a.channel.lane!=Lane::Unbound&&a.channel.resource!=b.channel.resource))
                throw std::invalid_argument("incompatible open channels");
            endpoints(a.from,b.to,a.channel);
            destinations.emplace_back(b.to,b.channel.inlet);
        }
        for(size_t i=0;i<cut.size();++i){
            auto& a=arcs[cut[i]];
            std::tie(a.to,a.channel.inlet)=destinations[i];
            a.linked=true;
        }
    }
    // Only commits to directed reachability in the supplied subgraph.
    // Each terminal occurrence can have its own position in the order.
    // Visit a reachable node once even after merges, parallel arcs or loops.
    template<class Select,class Visit>
    void trace(Select select,Visit visit)const{
        // A transit point with exactly one exit reaches precisely the same
        // sinks as its successor. Cache forward chains for all sources. A
        // back edge still goes through the visited set, even on a pure ring.
        std::vector<int> jump(nodes.size()),seen(nodes.size(),-1),stack;
        for(int i=int(nodes.size())-1;i>=0;--i){
            jump[i]=i;
            const auto& u=nodes[i];
            if(u.port>=0||u.exits.size()!=1||!arcs[u.exits.front()].linked)continue;
            int to=arcs[u.exits.front()].to;
            if(to>i)jump[i]=jump[to];
        }
        for(int i=0;i<int(nodes.size());++i){
            auto& root=nodes[i];
            if(root.port<0||!contract.ports[root.port].source()||!select(root))continue;
            stack.push_back(i);
            seen[i]=i;
            while(!stack.empty()){
                int u=stack.back();
                stack.pop_back();
                if(u!=i&&nodes[u].port>=0)visit(root,nodes[u]);
                for(int id:nodes[u].exits){
                    if(!arcs[id].linked)continue;
                    int v=jump[arcs[id].to];
                    if(seen[v]==i)continue;
                    seen[v]=i;
                    stack.push_back(v);
                }
            }
        }
    }
};
} // namespace fcc::logistics
