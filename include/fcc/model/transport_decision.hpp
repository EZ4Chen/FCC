#pragma once
#include <fcc/model/logistics.hpp>
#include <set>
#include <tuple>

namespace fcc::logistics {

// This is the topology of one resolved contract. The serialized references
// are local to the decision, never indexes into a bank, track or asset list.
// The only external names are material keys, operation ids and physical
// bindings. Changing an array in the production index cannot move a contact.
struct Decision {
    using Json=nlohmann::json;
    using Address=std::tuple<std::string,std::string,int,int>; // net, operation, role, slot

    static Address address(const production::Graph& g,const production::Port& p){
        return {g.materials.at(p.material).key,p.external()?"":g.steps.at(p.step).id,int(p.role),p.slot};
    }
    static void check(bool ok){
        if(!ok)throw std::invalid_argument("invalid transport decision");
    }
    // Open subgraphs may have cut edges or spare active sockets. Requiring
    // closure does not require a flow witness or a placement on every unit.
    static void validate(const Transport& t,bool closed){
        auto valid=[&](int i){return i>=0&&size_t(i)<t.resources.size();};
        std::set<std::pair<int,int>> mounts;
        for(auto& v:t.resources){
            check(unsigned(v.function)<=unsigned(Function::Continuation));
            if(v.function==Function::Distributor){
                check(v.inputs>0&&v.outputs>0&&v.priority>=(closed?-1:Resource::undecided)&&v.priority<v.outputs);
                check(v.filter.empty()?v.quality.empty():v.priority>=0);
            }else if(v.function==Function::Selector){
                // Filtered collection can carry different materials through
                // the same face. Their transitions stay separate in T.
                check(!v.inputs&&!v.outputs&&v.priority==1&&!v.filter.empty());
            }else check(!v.inputs&&!v.outputs&&v.priority==-1&&v.filter.empty()&&v.quality.empty());
            if(!v.excluded.empty()){
                check(v.function==Function::Hand);
                for(auto& k:v.excluded)check(t.contract.index.contains(k));
            }
            if(v.mount){
                const auto& m=*v.mount;
                check(!m.prototype.empty()&&m.heading>=0&&m.heading<4&&m.side>=-1&&m.side<=1);
                check(mounts.emplace(m.x,m.y).second);
            }
        }
        for(auto& n:t.nodes){
            check(n.material>=0&&size_t(n.material)<t.contract.materials.size());
            if(n.port>=0){
                check(n.device==-1&&n.inventory==-1&&t.binding(n.port,n.machine).material==n.material);
            }else check(n.port==-1&&n.machine==-1);
            check(n.device==-1||valid(n.device));
            check(n.inventory==-1||(valid(n.inventory)&&t.resources[n.inventory].function==Function::Inventory));
        }
        // A socket can face one physical belt. Two channels on that
        // belt must name the same resource and distinct physical sides.
        struct Socket {int resource;Lane lane;bool paired=false;};
        std::map<std::tuple<int,bool,int>,Socket> sockets;
        auto bind=[&](int node,int port,bool out,const Channel& channel){
            auto& n=t.nodes.at(node);
            int id=n.device;
            if(n.machine>=0&&t.contract.materials.at(n.material).fluid){check(port>=-1);return;}
            if(id<0){check(port==-1);return;}
            auto& v=t.resources[id];
            if(out&&!v.filter.empty()){
                bool matches=v.filter==t.contract.materials.at(n.material).key;
                // A quality-specific split can send the same material key
                // to both exits. The installation checks the product roll.
                if(!matches||v.quality.empty())check((port==v.priority)==matches);
            }
            if(v.function==Function::Selector){check(port==0||port==1);return;}
            if(v.function!=Function::Distributor){check(port==-1);return;}
            check(port>=0&&port<(out?v.outputs:v.inputs));
            auto [it,fresh]=sockets.try_emplace({id,out,port},Socket{channel.resource,channel.lane});
            if(!fresh){
                auto& first=it->second;
                check(!first.paired&&first.resource>=0&&first.resource==channel.resource&&
                      first.lane!=Lane::Unbound&&channel.lane!=Lane::Unbound&&first.lane!=channel.lane);
                first.paired=true;
            }
        };
        std::map<std::pair<int,Lane>,int> sides;
        std::vector<size_t> counts(t.nodes.size());
        for(int i=0;i<int(t.arcs.size());++i){
            auto& a=t.arcs[i];
            check(!closed||a.linked);
            auto& c=a.channel;
            check(unsigned(c.medium)<=unsigned(Medium::Pipe)&&unsigned(c.lane)<=unsigned(Lane::B));
            t.endpoints(a.from,a.to,c);
            check(t.nodes[a.from].exits.at(counts[a.from]++)==i);
            bind(a.from,c.outlet,true,c);
            bind(a.to,c.inlet,false,c);
            if(c.resource==-1){check(c.lane==Lane::Unbound);continue;}
            check(valid(c.resource));
            auto kind=t.resources[c.resource].function;
            // A collection face carries several products on the same lane.
            // Its selector controls the transition for each of them. This
            // permission is local to that face, never to an ordinary belt.
            if(kind==Function::Selector){
                check(c.medium==Medium::Belt&&t.nodes[a.to].device==c.resource&&c.lane!=Lane::Unbound);
                continue;
            }
            if(c.medium==Medium::Belt)check(kind==Function::Conveyor);
            if(c.medium==Medium::Pipe)check(kind==Function::Pipe);
            if(c.medium==Medium::Direct||c.medium==Medium::Handling)check(kind==Function::Hand);
            if(c.medium==Medium::Belt){
                int material=t.nodes.at(a.from).material;
                auto [it,fresh]=sides.emplace(std::pair{c.resource,c.lane},material);
                check(fresh||it->second==material);
                if(c.lane==Lane::Unbound)check(!sides.contains({c.resource,Lane::A})&&!sides.contains({c.resource,Lane::B}));
                else check(!sides.contains({c.resource,Lane::Unbound}));
            }
        }
        for(size_t i=0;i<counts.size();++i)check(counts[i]==t.nodes[i].exits.size());
        if(closed){
            size_t active=0;
            for(const auto& v:t.resources)active+=size_t(v.inputs)+size_t(v.outputs);
            check(active==sockets.size());
        }
        std::map<std::string,int> machines;
        for(auto& step:t.contract.steps)machines.emplace(step.id,step.count);
        auto contact=[&](const Station::Contact& c){
            const auto& [operation,local,x,y]=c;
            check(local==-1?operation.empty():local>=0&&local<machines.at(operation));
        };
        std::set<int> seen;
        for(auto& row:t.service)for(auto& visit:row){
            check(t.nodes.at(visit.node).port<0&&seen.insert(visit.node).second);
            contact(visit.station.first);
            contact(visit.station.last);
            check(visit.station.first<=visit.station.last);
        }
    }

    static Json write(const Transport& t,bool closed=false){
        validate(t,closed);
        Json devices=Json::array(),nodes=Json::array(),links=Json::array(),order=Json::array();
        for(auto& v:t.resources){
            Json filters=v.function==Function::Hand?Json(v.excluded):Json(v.filter);
            Json d=Json::array({int(v.function),v.inputs,v.outputs,v.priority,std::move(filters),v.quality});
            if(v.mount){
                auto& m=*v.mount;
                d.push_back({m.prototype,m.quality,m.x,m.y,m.heading,m.side});
            }
            devices.push_back(std::move(d));
        }
        for(auto& n:t.nodes){
            auto& k=t.contract.materials.at(n.material).key;
            if(n.port<0)nodes.push_back({k,n.device,n.inventory});
            else{
                const auto& p=t.contract.ports.at(n.port);
                int local=n.machine<0?-1:n.machine-t.contract.steps.at(p.step).first;
                nodes.push_back({address(t.contract,p),local});
            }
        }
        for(auto& a:t.arcs){
            auto& c=a.channel;
            links.push_back({a.from,a.to,int(c.medium),c.resource,int(c.lane),c.outlet,c.inlet,a.linked});
        }
        for(auto& row:t.service){
            Json seq=Json::array();
            for(auto& [node,key]:row)seq.push_back({node,key.first,key.last,key.role});
            order.push_back(std::move(seq));
        }
        return {{"resources",std::move(devices)},{"nodes",std::move(nodes)},
                {"links",std::move(links)},{"service",std::move(order)}};
    }

    static Transport read(const production::Graph& contract,const Json& j,bool closed=false){
        Transport t(contract);
        for(auto key:{"resources","nodes","links","service"})check(j.at(key).is_array());
        for(auto& d:j.at("resources")){
            Resource v{Function(d.at(0).get<int>()),d.at(1),d.at(2),d.at(3),{},d.at(5)};
            if(v.function==Function::Hand)d.at(4).get_to(v.excluded);
            else d.at(4).get_to(v.filter);
            if(d.size()==7){
                auto& a=d.at(6);
                v.mount=Mount{a.at(0),a.at(1),a.at(2),a.at(3),a.at(4),a.at(5)};
            }
            t.resource(std::move(v));
        }
        std::map<Address,int> ports;
        for(int i=0;i<int(contract.ports.size());++i)
            check(ports.emplace(address(contract,contract.ports[i]),i).second);
        for(auto& n:j.at("nodes")){
            if(n.at(0).is_string()){
                t.junction(contract.index.at(n.at(0).get<std::string>()),n.at(1),n.at(2));
            }else{
                int id=ports.at(n.at(0).get<Address>()),local=n.at(1);
                auto& pin=contract.ports[id];
                check(local==-1||(local>=0&&!pin.external()&&local<contract.steps.at(pin.step).count));
                t.terminal(id,local<0?-1:contract.steps[pin.step].first+local);
            }
        }
        for(auto& a:j.at("links")){
            Channel c{Medium(a.at(2).get<int>()),a.at(3),Lane(a.at(4).get<int>()),a.at(5),a.at(6)};
            t.connect(a.at(0),a.at(1),c,a.at(7));
        }
        for(auto& entries:j.at("service")){
            auto& row=t.service.emplace_back();
            for(auto& a:entries)
                row.push_back({a.at(0),{a.at(1).get<Station::Contact>(),a.at(2).get<Station::Contact>(),a.at(3)}});
        }
        // Canonical round-trip also rejects unknown fields and narrowing.
        check(write(t,closed)==j);
        return t;
    }
};
} // namespace fcc::logistics
