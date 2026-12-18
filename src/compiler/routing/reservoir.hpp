#pragma once
#include "routing/routing.hpp"
#include "routing/inventory.hpp"
namespace physical {

// Green measures stored quantities, red also counts the dedicated return
// belt. Pole relays can carry multiple materials on each network.
struct ReservePin {
    Point center2;
    double reach;
    bool reaches(const ReservePin& b)const{
        Point d=center2-b.center2;
        return hypot(double(d.x),double(d.y))<=2*min(reach,b.reach)+eps;
    }
};

map<int,ReservePin> reservePins(const Problem& p,const FactoryState& s,const map<string,Inventory>& stores){
    map<int,ReservePin> pins;
    auto& t=p.hw.tank;
    for(auto& r:p.reserves)for(int id:r.consumers){
        auto& v=p.module(id);
        pins[id+1]={s.machines[id].origin*2+Point{v.size,v.size},p.hw.circuitReach.at(v.name)};
    }
    int first=int(s.machines.size())+1;
    for(auto& [_,v]:stores)for(int id:v.readersAndControls()){
        auto& a=s.assets.at(id-first);
        pins[id]={a.p*2+Point{1,1},v.boxes.contains(id)?p.hw.bufferWire:p.hw.at(a.name).wire};
    }
    for(auto& [_,v]:stores)for(int id:v.loopPins())if(!v.boxes.contains(id)){
        if(id<first){
            auto& m=p.module(id-1);
            pins[id]={s.machines[id-1].origin*2+m.extent(s.machines[id-1].turn),p.hw.circuitReach.at(m.name)};
            continue;
        }
        auto& a=s.assets.at(id-first);
        pins[id]={a.p*2+Point{1,1},id==v.belt?p.hw.circuitReach.at(a.name):p.hw.at(a.name).wire};
    }
    for(auto& c:s.circuits)if(c.outletPump>=0){
        auto& a=s.assets.at(c.outletPump);
        pins[first+c.outletPump]={a.p+secondCell(a.p,a.dir)+Point{1,1},p.hw.pumpWire};
    }
    for(int i=0;i<int(s.assets.size());i++){
        auto& a=s.assets[i];
        if(a.name!=t.name&&!p.hw.pole(a.name))continue;
        int side=p.hw.side(a.name);
        pins[first+i]={a.p*2+Point{side,side},a.name==t.name?t.wire:p.hw.circuitReach.at(a.name)};
    }
    return pins;
}

using SignalGraph=map<int,set<int>>;
set<int> connectedPins(const SignalGraph& graph,int start){
    set<int> result{start};
    vector<int> stack{start};
    while(!stack.empty()){
        int id=stack.back();stack.pop_back();
        auto it=graph.find(id);
        if(it!=graph.end())for(int j:it->second)if(result.insert(j).second)stack.push_back(j);
    }
    return result;
}

void connectReserves(const Problem& p,FactoryState& s){
    if(p.reserves.empty()&&p.retention.empty())return;
    auto stores=inventories(p,s);
    auto pins=reservePins(p,s,stores);
    int first=int(s.machines.size())+1;
    array<SignalGraph,2> networks;
    auto connect=[&](int start,set<int> pending,const string& key,int color=2){
        auto& graph=networks.at(color-1);
        while(!pending.empty()){
            // Grow from the entire connected circuit to the next reachable
            // consumer. Addressing distant machine IDs first wastes relays.
            map<int,array<int,2>> parent;
            queue<int> q;
            // Existing links of this color carry all signals at zero added cost.
            // One new edge gives access to an entire relay component.
            auto visit=[&](int a,int b){
                for(int j:connectedPins(graph,b)){
                    parent[j]={a,b};
                    q.push(j);
                    if(!a)pending.erase(j);
                }
            };
            visit(0,start);
            if(pending.empty())break;
            int target=0;
            while(!q.empty()&&!target){
                int a=q.front();q.pop();
                for(auto& [b,pin]:pins){
                    if(parent.contains(b)||!pins.at(a).reaches(pin))continue;
                    if(pending.contains(b)){parent[b]={a,b};target=b;break;}
                    if(b>=first&&p.hw.pole(s.assets[b-first].name)){
                        visit(a,b);
                    }
                }
            }
            if(!target)throw Blocked("reserve signal reach",-1,key);
            for(int node=target;parent.at(node)[0];){
                auto [a,b]=parent.at(node);
                node=a;
                graph[a].insert(b);graph[b].insert(a);
                s.signals.push_back({a,b,color});
            }
            pending.erase(target);
        }
    };
    for(size_t i=0;i<p.reserves.size();++i){
        auto& r=p.reserves[i];
        set<int> pending;
        for(int id:r.consumers)pending.insert(id+1);
        if(r.release)pending.insert(first+ranges::find(s.circuits,r.fluid,&Circuit::key)->outletPump);
        connect(first+s.tanks.at(i),move(pending),r.fluid);
    }
    for(auto& [key,v]:stores){
        connect(*v.boxes.begin(),v.readersAndControls(),key);
        if(v.belt||v.pilot)connect(*v.boxes.begin(),v.loopPins(),key,1);
    }
}

void reviewReserves(const Problem& p,const FactoryState& s,const Board& b,set<int>& used){
    require(s.tanks.size()==p.reserves.size(),"wrong reserve reader count");
    if(p.reserves.empty()&&p.retention.empty()){require(s.signals.empty(),"unexpected reserve signal");return;}
    auto stores=inventories(p,s);
    auto pins=reservePins(p,s,stores);
    array<SignalGraph,2> networks;
    for(auto [a,z,color]:s.signals){
        auto& graph=networks.at(color-1);
        require(a!=z&&pins.at(a).reaches(pins.at(z))&&graph[a].insert(z).second&&
                graph[z].insert(a).second,
                "invalid signal wire");
    }
    const auto& graph=networks[1];
    for(auto& [key,v]:stores){
        auto joined=connectedPins(graph,*v.boxes.begin());
        for(int id:v.readersAndControls())require(joined.contains(id),"disconnected inventory signal "+key);
        if(v.belt||v.pilot){
            auto loop=connectedPins(networks[0],*v.boxes.begin());
            for(int id:v.loopPins())require(loop.contains(id),"disconnected return belt signal "+key);
        }
    }
    int first=int(s.machines.size())+1;
    for(size_t i=0;i<p.reserves.size();++i){
        auto& r=p.reserves[i];
        int id=s.tanks[i];
        auto& a=s.assets.at(id);
        require(a.name==p.hw.tank.name&&a.net==r.fluid&&used.insert(id).second,"invalid reserve tank");
        bool linked=false;
        tankPorts(p.hw.tank,a.p,a.dir,[&](Point q,int face){
            int j=b.surface.at(b.index(q));
            if(j<0)return;
            auto& pipe=s.assets.at(j);
            if(pipe.name==p.hw.pipe||(pipe.name==p.hw.buried&&pipe.dir==(face+2)%4)){
                require(pipe.net==r.fluid,"foreign fluid in reserve tank");
                linked=true;
            }
            require(pipe.name!=p.hw.tank.name,"unverified tank contact");
        });
        require(linked,"disconnected reserve tank");
        auto joined=connectedPins(graph,id+first);
        for(int k:r.consumers)require(joined.contains(k+1),"disconnected reserve consumer");
        if(r.release){
            auto it=ranges::find(s.circuits,r.fluid,&Circuit::key);
            require(it!=s.circuits.end()&&it->outletPump>=0&&joined.contains(first+it->outletPump),
                    "disconnected outlet pump");
            tankPorts(p.hw.tank,a.p,a.dir,[&](Point q,int){
                if(q==it->boundary)throw Blocked("outlet bypass",-1,r.fluid);
            });
        }
    }
}

J emitReserves(const Problem& p,const FactoryState& s,J& entities,J& wires,J& controls){
    for(auto [a,b,color]:s.signals)wires.push_back({a,color,b,color});
    J rules=J::array();
    for(size_t i=0;i<p.reserves.size();++i){
        auto& r=p.reserves[i];
        J ids=J::array(),meters=J::array();
        int first=int(s.machines.size())+1;
        for(int id:r.consumers){
            ids.push_back(id+1);
            auto meter=ranges::find(s.quotas,id,&Quota::id);
            if(meter!=s.quotas.end()){
                require(meter->reserve==int(i)&&meter->gate>=0,"competing machine controls");
                meters.push_back({{"machine",id+1},{"gate",first+meter->gate},{"clock",first+meter->credit},
                                  {"debit",first+meter->debit},{"supply",first+meter->constant}});
                continue;
            }
            require(!entities.at(id).contains("control_behavior"),"competing machine controls");
            entities.at(id)["control_behavior"]={
                {"circuit_enabled",true},
                {"circuit_condition",{{"first_signal",{{"type","fluid"},{"name",p.prototype(r.fluid)}}},
                                      {"constant",r.minimum},{"comparator",">"}}}};
        }
        if(!ids.empty())rules.push_back({{"fluid",r.fluid},{"minimum",r.minimum},
                                         {"reader",first+s.tanks[i]},{"consumers",move(ids)}});
        if(!meters.empty())rules.back()["meters"]=move(meters);
        if(r.release){
            auto& c=*ranges::find(s.circuits,r.fluid,&Circuit::key);
            auto& pump=entities.at(first+c.outletPump-1);
            pump["filter"]=r.fluid;
            pump["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                {"first_signal",{{"type","fluid"},{"name",p.prototype(r.fluid)}}},{"constant",r.release},{"comparator",">"}}}};
            auto& rule=p.retention.at(r.fluid);
            controls.push_back({{"material",r.fluid},{"kind","fluid"},{"first",rule.first},
                {"minimum",max(r.minimum,rule.minimum)},{"working",rule.working},{"margin",rule.margin},
                {"open_above",r.release},{"reader",first+s.tanks[i]},
                {"pump",first+c.outletPump},{"outlet",first+c.path.front()}});
        }
    }
    emitInventories(p,s,entities,controls,wires);
    return rules;
}
}
