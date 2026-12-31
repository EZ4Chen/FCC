#pragma once
#include "placement/power.hpp"

namespace physical {
// The initial installation and each negotiated net are separate witnesses.
// Retries never share partial wires, reader selections or virtual credits.
inline void routeStockLoops(PowerGrid grid,vector<array<int,2>>& copper){
    auto& p=grid.p;
    auto& s=grid.s;
    if(s.pools.empty()){connectReserves(p,s);return;}
    const auto before=s.signals.size();
    try{
        connectReserves(p,s);
        return;
    }catch(const Blocked& e){
        if(e.controlSites.empty())throw;
        s.signals.resize(before);
    }
    connectReserves(p,s,true);
    auto stores=inventories(p,s);
    int first=int(s.machines.size())+1;
    vector<const Inventory*> order;
    for(auto& [id,v]:stores)if(independentLoop(v))order.push_back(&v);
    if(order.empty())throw Blocked(Conflict::Controls,"missing stock terminals");
    array<set<int>,2> fixed;
    for(auto [a,b,c]:s.signals){
        fixed[c-1].insert(a);fixed[c-1].insert(b);
    }
    // A bridge consumes a free footprint and a real copper degree.
    // This is a local work limit, not a connectivity certificate.
    size_t added=0;
    auto budget=max<size_t>(1,order.size()*2);
    for(;;){
        auto pins=reservePins(p,s,stores);
        set<int> poles;
        for(auto& [id,_]:pins)if(id>=first&&p.hw.pole(s.assets[id-first].name))poles.insert(id);
        for(auto v:order)for(int reader:v->readers){
            auto& a=s.assets[reader-first];
            pins[reader]={a.p*2+Point{1,1},p.hw.circuitReach.at(a.name)};
        }
        SignalDomain domain(move(pins),move(poles));
        array<map<int,int>,2> price;
        optional<pair<int,int>> gap;
        int missing=0;
        string material;
        // First negotiate same-colour detours, then permit an entire
        // private counter/reader circuit to change colour atomically.
        for(bool exchange:{false,true})for(size_t pass=0;pass<order.size()+1;++pass){
            ++s.signalRepairs;
            auto taken=fixed;
            vector<array<int,3>> wires;
            set<int> green;
            map<int,int> readers;
            const Inventory* failed=nullptr;
            for(auto v:order){
                int root=*v->boxes.begin();
                auto terminals=v->loopPins();
                // Other controls can already use green on a machine.
                bool privatePins=ranges::none_of(v->finish,[&](int id){return s.controls.contains(id-1);});
                bool done=false;
                for(int color:{1,2}){
                    if(color==2&&(!exchange||!privatePins))break;
                    int k=color-1;
                    auto ends=terminals;
                    if(v->belt)ends.erase(v->belt);
                    if(ranges::any_of(ends,[&](int i){return taken[k].contains(i);}))continue;
                    auto tree=domain.route(root,ends,taken[k],price[k]);
                    int reader=0;
                    if(!tree.missing&&v->belt){
                        // Only read an equivalent position on the same line.
                        // A reader can also join two components as a terminal.
                        for(int i:v->readers){
                            if(taken[k].contains(i))continue;
                            if(ranges::any_of(domain.adj.at(i),[&](int j){return tree.reachable.contains(j);})){
                                reader=i;break;
                            }
                        }
                        ends.insert(reader?reader:v->belt);
                        tree=domain.route(root,ends,taken[k],price[k]);
                    }else if(v->belt){
                        reader=v->belt;
                        ends.insert(reader);
                        tree=domain.route(root,ends,taken[k],price[k]);
                    }
                    if(tree.missing){
                        missing=tree.missing;
                        material=s.assets[root-first].net;
                        for(int a:tree.reachable)for(int b:domain.adj.at(a))
                            if(taken[k].contains(b))++price[k][b];
                        if(exchange)gap=domain.gap(tree,ends,taken[k]);
                        continue;
                    }
                    if(reader)readers[root-first]=reader-first;
                    if(color==2)green.insert(root-first);
                    for(auto [a,b]:tree.edges)wires.push_back({a,b,color});
                    taken[k].insert(tree.used.begin(),tree.used.end());
                    done=true;break;
                }
                if(!done){failed=v;break;}
            }
            if(!failed){
                s.greenLoops=move(green);
                s.loopReaders=move(readers);
                s.signals.insert(s.signals.end(),wires.begin(),wires.end());
                return;
            }
            auto it=ranges::find(order,failed);
            if(it==order.begin())break;
            rotate(order.begin(),it,it+1);
        }
        if(!gap)throw Blocked(Conflict::Controls,"stock connector occupied",-1,material);
        auto& a=domain.pins.at(gap->first);auto& b=domain.pins.at(gap->second);
        if(added++>=budget||grid.bridge(a,b,copper)<0){
            auto tile=[](const ReservePin& pin){return Point{pin.center2.x/2,pin.center2.y/2};};
            auto e=controlObstruction("disconnected stock circuit",material,{tile(a),tile(b)});
            e.first=missing;
            throw e;
        }
    }
}
} // namespace physical
