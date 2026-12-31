#pragma once
#include "routing/routing.hpp"
#include "routing/inventory.hpp"
#include "routing/signal_domain.hpp"
namespace physical {

// A single threshold goes straight to the machine. Combined predicates
// consume the same readings at the decider's input, never at its output.
inline int reserveTarget(const FactoryState& s,int id){
    int gate=s.controls.at(id).gate;
    return gate<0?id+1:int(s.machines.size())+1+gate;
}

inline map<int,ReservePin> reservePins(const Problem& p,const FactoryState& s,const Stores& stores){
    map<int,ReservePin> pins;
    auto& t=p.hw.tank;
    for(auto& r:p.reserves)for(int id:r.consumers){
        auto& v=p.module(id);
        pins[id+1]={s.machines[id].origin*2+v.extent(s.machines[id].turn),v.wire};
    }
    int first=int(s.machines.size())+1;
    for(auto& [_,control]:s.controls)if(control.gate>=0){
        auto& a=s.assets.at(control.gate);
        pins[first+control.gate]={a.p+secondCell(a.p,a.dir)+Point{1,1},p.hw.controlWire};
    }
    for(auto& [_,v]:stores)for(int id:v.readersAndControls()){
        auto& a=s.assets.at(id-first);
        pins[id]={a.p*2+Point{1,1},v.boxes.contains(id)?p.buffer.wire:p.hw.at(a.name).wire};
    }
    for(auto& [_,v]:stores)for(int id:v.loopPins())if(!v.boxes.contains(id)){
        if(id<first){
            auto& m=p.module(id-1);
            pins[id]={s.machines[id-1].origin*2+m.extent(s.machines[id-1].turn),m.wire};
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
inline set<int> connectedPins(const SignalGraph& graph,int start){
    set<int> result{start};
    vector<int> stack{start};
    while(!stack.empty()){
        int id=stack.back();stack.pop_back();
        auto it=graph.find(id);
        if(it!=graph.end())for(int j:it->second)if(result.insert(j).second)stack.push_back(j);
    }
    return result;
}

// Each connected component can carry one independent value of a given
// signal. Use the same physical equivalence classes for allocation and
// verification, including indirect links through relays.
struct SignalComponents {
    using Channel=pair<int,int>;
    map<Channel,int> roots;
    explicit SignalComponents(const array<SignalGraph,2>& networks){
        for(int color:{1,2})for(auto& [id,_]:networks[color-1])if(!roots.contains({color,id}))
            for(int pin:connectedPins(networks[color-1],id))roots[{color,pin}]=id;
    }
    Channel channel(int id,int color)const{
        auto it=roots.find({color,id});
        return {color,it==roots.end()?id:it->second};
    }
    void checkReaders(const Problem& p,const FactoryState& s)const{
        set<pair<Channel,string>> seen;
        int first=int(s.machines.size())+1;
        for(int tank:s.tanks)for(int color:{1,2}){
            auto& key=s.assets.at(tank).net;
            if(!seen.emplace(channel(first+tank,color),p.prototype(key)).second)
                throw Blocked(Conflict::Controls,"ambiguous reserve signal",-1,key);
        }
    }
};

// A gated clock may broadcast T on either input color. Match clocks to
// components by augmenting paths so an early choice cannot block a later one.
inline void assignCredits(FactoryState& s,const SignalComponents& bus){
    map<SignalComponents::Channel,int> owner;
    auto match=[&](auto&& self,int id,set<int>& visited)->bool{
        if(!visited.insert(id).second)return false;
        auto& control=s.controls.at(id);
        for(int color:{1,2}){
            auto wire=bus.channel(reserveTarget(s,id),color);
            auto [it,available]=owner.try_emplace(wire,id);
            if(available||self(self,it->second,visited)){
                it->second=id;
                control.creditWire=color;
                return true;
            }
        }
        return false;
    };
    for(auto& [id,control]:s.controls)if(control.clock&&control.gate>=0){
        set<int> visited;
        if(!match(match,id,visited))throw Blocked(Conflict::Controls,"shared clock credit");
    }
}

inline bool independentLoop(const Inventory& v){
    return v.pilot&&v.boxes.size()==1&&v.readersAndControls()==v.boxes;
}
inline void connectReserves(const Problem& p,FactoryState& s,bool deferLoops=false){
    if(p.reserves.empty()&&p.retention.empty())return;
    auto stores=inventories(p,s);
    auto pins=reservePins(p,s,stores);
    int first=int(s.machines.size())+1;
    set<int> privateGreen;
    for(auto& [_,v]:stores)privateGreen.insert(v.finish.begin(),v.finish.end());
    array<SignalGraph,2> networks;
    map<pair<int,int>,pair<string,int>> reserved;
    int pool=0;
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
                    // A consumer can still bridge a distant green tank to
                    // its own gate if green isn't its private pulse line.
                    bool bridge=color==2&&b<first&&!privateGreen.contains(b)&&
                        s.controls.contains(b-1)&&pending.contains(reserveTarget(s,b-1));
                    auto owner=reserved.find({color,b});
                    if(owner!=reserved.end()&&owner->second.first==key&&owner->second.second!=pool)continue;
                    if(bridge||(b>=first&&p.hw.pole(s.assets[b-first].name))){
                        visit(a,b);
                    }
                }
            }
            if(!target){
                auto tile=[&](int id){auto q=pins.at(id).center2;return Point{q.x/2,q.y/2};};
                throw controlObstruction("reserve signal reach",key,{tile(start),tile(*pending.begin())});
            }
            for(int node=target;parent.at(node)[0];){
                auto [a,b]=parent.at(node);
                node=a;
                if(!s.pools.empty())for(int id:{a,b})reserved[{color,id}]={key,pool};
                graph[a].insert(b);graph[b].insert(a);
                s.signals.push_back({a,b,color});
            }
            pending.erase(target);
        }
    };
    for(size_t i=0;i<p.reserves.size();++i){
        auto& r=p.reserves[i];
        array<set<int>,2> pending;
        for(int id:r.consumers)
            pending[s.controls.at(id).reserves.at(int(i))-1].insert(reserveTarget(s,id));
        if(r.release)pending[1].insert(first+ranges::find(s.circuits,r.fluid,&Circuit::key)->outletPump);
        for(int color:{2,1})connect(first+s.tanks.at(i),move(pending[color-1]),r.fluid,color);
    }
    for(auto& [identity,v]:stores){
        auto& [key,id]=identity;
        pool=id;
        if(deferLoops&&independentLoop(v))continue;
        connect(*v.boxes.begin(),v.readersAndControls(),key);
        if(v.belt||v.pilot)connect(*v.boxes.begin(),v.loopPins(),key,1);
    }
    if(!s.tanks.empty()){
        SignalComponents bus(networks);
        bus.checkReaders(p,s);
        assignCredits(s,bus);
    }
}

inline void reviewReserves(const Problem& p,const FactoryState& s,const Board& b,set<int>& used){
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
    SignalComponents bus(networks);
    bus.checkReaders(p,s);
    set<SignalComponents::Channel> credits;
    for(auto& [id,v]:s.controls)if(v.clock&&v.gate>=0)
        require((v.creditWire==1||v.creditWire==2)&&credits.insert(bus.channel(reserveTarget(s,id),v.creditWire)).second,
                "overlapping completion credits");
    const auto& graph=networks[1];
    map<pair<string,int>,set<int>> visited;
    for(auto& [identity,v]:stores){
        auto& key=identity.first;
        if(!s.pools.empty())for(int color:{1,2})
            for(int pin:connectedPins(networks.at(color-1),*v.boxes.begin()))
                if(!visited[{key,color}].insert(pin).second)throw Blocked(Conflict::Controls,"merged stock signals",-1,key);
        auto joined=connectedPins(graph,*v.boxes.begin());
        for(int id:v.readersAndControls())require(joined.contains(id),"disconnected inventory signal "+key);
        if(v.belt||v.pilot){
            if(v.greenLoop)require(independentLoop(v),"stock colour has other readers");
            auto loop=connectedPins(networks[v.greenLoop?1:0],*v.boxes.begin());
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
        for(int k:r.consumers){
            int color=s.controls.at(k).reserves.at(int(i));
            require(bus.channel(id+first,color)==bus.channel(reserveTarget(s,k),color),"disconnected reserve consumer");
        }
        if(r.release){
            auto it=ranges::find(s.circuits,r.fluid,&Circuit::key);
            require(it!=s.circuits.end()&&it->outletPump>=0&&
                    bus.channel(id+first,2)==bus.channel(first+it->outletPump,2),
                    "disconnected outlet pump");
            tankPorts(p.hw.tank,a.p,a.dir,[&](Point q,int){
                if(q==it->boundary)throw Blocked("outlet bypass",-1,r.fluid);
            });
        }
    }
}

struct FuelGate {
    int reader=-1,refill=-1,machine=-1,burner=-1;
    set<int> outlets;
};
inline map<string,FuelGate> fuelGates(const Problem& p,const FactoryState& s){
    map<string,FuelGate> gates;
    for(auto& [key,rule]:p.localFuel){
        auto& gate=gates[key];
        for(auto& c:s.circuits)if(c.key==key)for(int id:c.tracks){
            auto& t=s.tracks[id];
            if(t.ordered){
                require(gate.reader<0&&c.input==0&&c.output==0&&c.tracks.size()==1&&c.path.size()==2&&
                        abs(t.rate())<=eps&&abs(t.taps.front().amount-rule.feed)<=eps,"invalid local fuel circuit");
                gate.reader=c.path.front();
                gate.refill=t.taps.front().arm;
                auto& tap=t.taps.back();
                auto& m=p.module(tap.machine);
                if(m.wire>0){
                    auto& at=s.machines[tap.machine];
                    auto reachable=[&](int id){
                        auto& arm=s.assets.at(id);
                        auto d=at.origin*2+m.extent(at.turn)-arm.p*2-Point{1,1};
                        return .5*hypot(double(d.x),double(d.y))<=min(m.wire,p.hw.at(arm.name).wire)+eps;
                    };
                    if(reachable(tap.arm)){
                        if(!reachable(gate.refill))throw Blocked("reserve signal reach",-1,key);
                        gate.machine=tap.machine;
                        gate.burner=tap.arm;
                    }
                }
            }else for(auto& u:t.taps)if(u.amount>0)gate.outlets.insert(u.arm);
        }
        for(auto& u:s.deposits)if(s.assets.at(u.chest).net==key)gate.outlets.insert(u.arm);
        require(gate.reader>=0&&!gate.outlets.empty(),"missing fuel return or delivery");
        auto& reader=s.assets.at(gate.reader);
        if(reader.kind||!p.hw.circuitReach.contains(reader.name))throw Blocked("missing readable return belt",-1,key);
        auto controlled=gate.outlets;
        controlled.insert(gate.refill);
        for(int id:controlled){
            auto& hand=s.assets.at(id);
            Point d=reader.p-hand.p;
            if(hypot(double(d.x),double(d.y))>min(p.hw.circuitReach.at(reader.name),p.hw.at(hand.name).wire)+eps)
                throw Blocked("reserve signal reach",-1,key);
        }
    }
    return gates;
}

inline J emitReserves(const Problem& p,const FactoryState& s,J& entities,J& wires,J& controls){
    for(auto [a,b,color]:s.signals)wires.push_back({a,color,b,color});
    J rules=J::array();
    for(size_t i=0;i<p.reserves.size();++i){
        auto& r=p.reserves[i];
        J ids=J::array(),meters=J::array();
        int first=int(s.machines.size())+1;
        for(int id:r.consumers){
            ids.push_back(id+1);
            auto& control=s.controls.at(id);
            if(auto& meter=control.clock)
                meters.push_back({{"machine",id+1},{"gate",first+control.gate},{"clock",first+meter->credit},
                                  {"debit",first+meter->debit},{"supply",first+meter->constant}});
        }
        if(!ids.empty())rules.push_back({{"fluid",r.fluid},{"minimum",r.minimum},
                                         {"reader",first+s.tanks[i]},{"consumers",move(ids)}});
        if(!meters.empty())rules.back()["meters"]=move(meters);
        if(r.release){
            auto& c=*ranges::find(s.circuits,r.fluid,&Circuit::key);
            auto& pump=entities.at(first+c.outletPump-1);
            pump["filter"]=p.prototype(r.fluid);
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
    for(auto& [key,gate]:fuelGates(p,s)){
        int first=int(s.machines.size())+1;
        auto& rule=p.localFuel.at(key);
        auto& reader=entities.at(first+gate.reader-1);
        require(!reader.contains("control_behavior"),"competing fuel belt controls");
        reader["control_behavior"]={{"circuit_read_hand_contents",true},{"circuit_contents_read_mode",2}};
        // Once the measured fuel reserve is full, leave the remaining
        // batch for delivery. A full belt of slow-moving fuel can expire.
        auto& fill=entities.at(first+gate.refill-1);
        require(!fill.contains("control_behavior"),"competing fuel pickup controls");
        fill["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
            {"first_signal",{{"type","item"},{"name",key},{"quality",p.itemQuality(key)}}},
            {"constant",rule.minimum},{"comparator","≤"}}}};
        wires.push_back({first+gate.reader,1,first+gate.refill,1});
        if(gate.burner>=0){
            auto& cb=entities.at(gate.machine)["control_behavior"];
            require(!cb.contains("read_contents"),"fuel and contents signals would overlap");
            cb["read_fuel"]=true;
            auto& inlet=entities.at(first+gate.burner-1);
            require(!inlet.contains("control_behavior"),"competing burner controls");
            // Start refuelling before the last unit is exhausted. Waiting
            // for zero costs a full pickup at every fuel change.
            inlet["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                {"first_signal",{{"type","item"},{"name",key},{"quality",p.itemQuality(key)}}},
                {"constant",1},{"comparator","≤"}}}};
            wires.push_back({gate.machine+1,2,first+gate.burner,2});
            // The fuel slot and the belt hold the same reserve. Reading
            // both on red lets the belt drain between deliveries instead
            // of repeatedly topping up in front of a stranded tail.
            wires.push_back({gate.machine+1,1,first+gate.refill,1});
        }
        J outlets=J::array();
        for(int id:gate.outlets){
            auto& hand=entities.at(first+id-1);
            require(!hand.contains("control_behavior"),"competing fuel outlet controls");
            hand["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                {"first_signal",{{"type","item"},{"name",key},{"quality",p.itemQuality(key)}}},
                {"constant",rule.minimum},{"comparator",">"}}}};
            wires.push_back({first+gate.reader,1,first+id,1});
            outlets.push_back(first+id);
        }
        controls.push_back({{"material",key},{"kind","item"},{"minimum",rule.minimum},{"first",rule.first},
                            {"reader",first+gate.reader},{"open_above",rule.minimum},{"outlets",move(outlets)},
                            {"cycle",rule.cycle},{"working",rule.working},{"margin",rule.margin}});
        controls.back()["refill"]=first+gate.refill;
        if(gate.burner>=0){
            controls.back()["burner"]=first+gate.burner;
            controls.back()["machine"]=gate.machine+1;
        }
    }
    return rules;
}
}
