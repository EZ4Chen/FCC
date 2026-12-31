#pragma once
#include "emit/collection.hpp"
#include "routing/flow.hpp"
#include "routing/fluids.hpp"
#include <fcc/model/transport_decision.hpp>

namespace physical {

// Record only transfer points. Intermediate tiles, tunnel spans and the
// full physical bill are reconstructed and checked by the ordinary replay.
struct InstalledSupply : SupplyGraph {
    explicit InstalledSupply(const Problem& input,const FactoryState& state):SupplyGraph(input,state,true){}

    // Collapse precisely bidirectional fluid volumes. Directed valves, box
    // contacts and parallel mouths survive. No serial order is inferred from
    // the balance ledger, including on a row with no external pipes at all.
    void fluids(){
        FluidGraph fluid(p,s);
        map<int,int> volumes,assets;
        auto volume=[&](int id){
            int root=fluid.root(id);
            auto [it,first]=volumes.try_emplace(root);
            if(first)it->second=graph.junction(p.production.index.at(fluid.keys.at(root)));
            return it->second;
        };
        for(auto [id,node]:fluid.pipes)assets[node]=id;
        // Node IDs are part of the signed decision. Intern the receiver
        // before the sender on first contact, independently of the order
        // in which a compiler evaluates function arguments.
        for(auto [from,to]:fluid.valves){
            int receiver=volume(to);
            int sender=volume(from);
            graph.connect(sender,receiver,{Medium::Pipe});
        }
        for(auto& terminal:fluid.terminals){
            int at=volume(terminal.node);
            if(terminal.machine<0){
                int port=device(assets.at(terminal.node),Function::Pipe);
                outside(at,terminal.rate>0,{Medium::Pipe,port});
            }else{
                Channel contact{Medium::Pipe};
                (terminal.emitting?contact.outlet:contact.inlet)=terminal.socket;
                attach(at,terminal.machine,terminal.emitting,contact);
            }
        }
    }

    // A sorted tap is fed through the real selector sequence. A shared
    // filter has one binding but separate transitions per product. Do not
    // infer a full crossbar from its footprint or its number of inlets.
    map<int,Collection::Source> sources;
    map<Point,int> mixed;
    void collection(){
        for(auto& origin:s.collection.sources)sources.emplace(origin.machine,origin);
        for(int id:s.collection.belts){
            auto& a=s.assets.at(id);
            mixed.emplace(a.p,id);
            if(a.branchSide)mixed.emplace(a.other(),id);
        }
    }
    void sorted(int at,const Tap& tap){
        auto& grid=s.collection;
        auto& output=grid.outlets.at(tap.sorted);
        int material=graph.nodes.at(at).material;
        auto lookup=[&](Point pt){auto it=mixed.find(pt);return it==mixed.end()?-1:it->second;};
        for(auto& [machine,_]:output.producers){
            auto& origin=sources.at(machine);
            int id=origin.belt;
            Point from=origin.arm<0?s.machines.at(machine).origin:s.assets.at(origin.arm).pickup(p.hw);
            Lane lane=collectionLane(s.assets.at(id),from,origin.arm>=0)?Lane::B:Lane::A;
            int prev=graph.junction(material,device(id,Function::Conveyor));
            attach(prev,machine,true,{Medium::Handling,device(origin.arm,Function::Hand)});
            int socket=-1;
            for(size_t step=0;id!=tap.sorted;++step){
                require(step<grid.belts.size(),"unreachable filter outlet");
                auto hop=followMixed(p,s,lookup,id,s.assets.at(id).branchSide&&socket==1);
                id=hop.id;
                auto& part=s.assets.at(id);
                if(!part.branchSide)continue;
                int filter=device(id,Function::Selector);
                auto& mode=graph.resources.at(filter);
                auto& key=grid.filters.at(id);
                mode.filter=key.item;mode.quality=key.quality;mode.priority=1;
                int next=graph.junction(material,filter);
                graph.connect(prev,next,{Medium::Belt,filter,lane,socket,hop.face==part.p?0:1});
                prev=next;
                socket=key.accepts(output.key)?1:0;
            }
            graph.connect(prev,at,{Medium::Belt,device(tap.sorted,Function::Conveyor),lane,socket});
        }
    }
};

inline fcc::logistics::Transport installedTransport(const Problem& p,const FactoryState& s){
    InstalledSupply view(p,s);
    using Medium=SupplyGraph::Medium;
    for(auto& link:s.direct)view.direct(link);
    for(auto& tap:s.deposits){
        auto& key=s.assets.at(tap.chest).net;
        int box=view.stock(tap.chest,p.production.index.at(key));
        view.withdraw(box,tap.machine,tap.arm);
        view.outside(box,false,{Medium::Handling},true);
    }
    view.collection();
    for(auto& c:s.circuits){
        view.graph.service.emplace_back();
        if(!c.fluid)view.belt(c,equalTakeoffs(p,s,c),[&](int at,const Tap& tap){view.sorted(at,tap);});
    }
    view.fluids();
    return move(view.graph);
}
} // namespace physical
