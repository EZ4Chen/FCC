#pragma once
#include "search/state.hpp"

namespace physical {
// One physical stock signal per material, measured only in the storage
// boxes. Belts and inserters in flight never count towards the floor.
struct Inventory {
    set<int> boxes,intake,upstream,external,local,recycle,returns;
    int belt=0,tail=0;
    int pilot=0,source=0,period=0;
    set<int> finish;
    map<int,int> stages;
    int threshold=0,release=0,high=0;
    set<int> readersAndControls()const{
        auto ids=boxes;
        for(auto* v:{&intake,&upstream,&external,&local})ids.insert(v->begin(),v->end());
        ids.erase(pilot);
        return ids;
    }
    set<int> loopPins()const{
        if(!belt&&finish.empty())return {};
        auto ids=boxes;
        if(belt)ids.insert(belt);
        ids.insert(finish.begin(),finish.end());
        for(auto [arm,_]:stages)ids.insert(arm);
        return ids;
    }
};

inline map<string,Inventory> inventories(const Problem& p,const FactoryState& s){
    using Port=retention::Port;
    map<string,Inventory> result;
    if(!retention::uses(p.retention,false))return result;
    int first=int(s.machines.size())+1;
    for(auto& t:s.tracks)for(auto& u:t.taps){
        if(u.buffer>=0){
            auto& r=p.retention.at(t.key);
            auto& v=result[t.key];
            v.boxes.insert(first+u.buffer);
            int arm=first+u.arm;
            switch(t.port){
                case Port::incoming: if(r.deficit)v.intake.insert(arm);break;
                case Port::returned: v.returns.insert(arm);break;
                case Port::recycle: v.recycle.insert(arm);break;
                case Port::internal: if(r.returned&&!r.deficit)v.local.insert(arm);break;
                case Port::dispatch: v.external.insert(arm);break;
                default: throw runtime_error("unknown inventory port");
            }
        }else if(u.machine>=0&&u.arm>=0&&u.amount<0){
            auto& m=p.module(u.machine);
            for(auto& key:m.stochastic){
                auto r=p.retention.find(key);
                if(r!=p.retention.end()&&r->second.deficit&&!p.loops.at(key).producers.contains(m.key))
                    result[key].upstream.insert(first+u.arm);
            }
        }
    }
    // Launch one machine at a time, from the dead end back upstream.
    // A second machine taking even one item from a single startup lot
    // could leave both consumers waiting forever. Read the entire dedicated
    // belt plus the boxes on red, independently of green outlet inventory.
    for(auto& c:s.circuits)if(result.contains(c.key)&&ranges::any_of(c.tracks,[&](int id){
        return s.tracks.at(id).port==Port::recycle;
    })){
        auto& v=result.at(c.key);
        int reserved=0;
        vector<int> order;
        map<int,vector<int>> pickups;
        for(int id:c.tracks|views::reverse)for(auto& u:s.tracks.at(id).taps|views::reverse){
            if(u.machine<0||u.amount>=0)continue;
            if(!pickups.contains(u.machine))order.push_back(u.machine);
            pickups[u.machine].push_back(u.arm);
        }
        for(int id:order){
            if(!reserved)v.tail=id+1;
            else{
                int simultaneous=0;
                for(int k:pickups.at(id)){
                    auto& arm=s.assets.at(k);
                    simultaneous+=arm.stack?arm.stack:p.hw.hand(p.hw.at(arm.name),c.key);
                }
                for(int k:pickups.at(id))v.stages.emplace(first+k,reserved+simultaneous-1);
            }
            reserved+=p.loops.at(c.key).withdrawals.at(p.module(id).key);
        }
        require(reserved==p.retention.at(c.key).cycle,"missing recycle pickup "+c.key);
        if(!v.stages.empty()){
            for(int id:c.path){
                auto& a=s.assets.at(id);
                if(!a.kind&&p.hw.circuitReach.contains(a.name)&&p.hw.circuitReach.at(a.name)>0){
                    v.belt=first+id;break;
                }
            }
            if(!v.belt)throw Blocked("missing readable return belt",-1,c.key);
        }
    }
    auto hands=[&](const set<int>& arms){
        int count=0;
        for(int id:arms){
            auto& a=s.assets.at(id-first);
            count+=a.stack?a.stack:p.hw.hand(p.hw.at(a.name),a.net);
        }
        return count;
    };
    for(auto& [key,r]:p.retention)if(!r.fluid){
        auto& v=result.at(key);
        require(!v.boxes.empty()&&r.exported==!v.external.empty(),"missing stock reader or outlet "+key);
        int64_t capacity=int64_t(v.boxes.size())*p.buffer.slots*p.hw.slotSizes.at(key);
        int protectedStock=r.grower.empty()?r.protectedCycle():r.margin;
        if(!r.grower.empty()){
            for(int i=0;i<int(s.machines.size());++i)if(p.module(i).key==r.grower){
                if(!p.module(i).finished)throw Blocked(Conflict::Controls,"missing completion signal or circuit device",-1,r.grower);
                v.finish.insert(i+1);
            }
            // The first deposit receives the initial trickle even when all
            // other boxes are empty. Debit a full hand, even for partial picks.
            for(auto& c:s.circuits)if(c.key==key)for(int id:c.tracks){
                auto& t=s.tracks[id];
                if(t.port==Port::incoming&&!v.source)v.source=first+t.taps.front().buffer;
            }
            auto& pilots=v.external.empty()?v.local:v.external;
            for(int id:pilots)if(s.assets[id-first].pickup(p.hw)==s.assets.at(v.source-first).p){
                v.pilot=id;v.period=2*hands({id});break;
            }
            require(v.pilot&&!v.finish.empty(),"missing growth tap");
        }
        // All enabled hands can pick on the same tick, before the circuit
        // sees the lower count. A strict > comparison adds one item.
        if(!v.external.empty()){
            // When ordinary consumers are also admitted, a simultaneous
            // pick by those hands must still leave the protected seed.
            int floor=r.returned&&!r.deficit?max(r.minimum,protectedStock+hands(v.local)):r.minimum;
            v.release=floor+hands(v.external)-1;
            require(v.release<capacity,"insufficient output reserve space "+key);
        }
        if(!v.local.empty()){
            v.threshold=protectedStock+hands(v.local)-1;
            require(v.threshold<capacity,"insufficient catalyst reserve space "+key);
        }
        if(r.deficit){
            // Returning material always has a path. Close only new supply,
            // including the input arms of stochastic co-producers.
            require(!v.returns.empty()&&(!v.intake.empty()||r.fresh<=eps),"missing return route "+key);
            int64_t high=capacity-max(r.working,r.cycle)-hands(v.intake);
            require(high>v.release&&high<=INT_MAX,"insufficient return space "+key);
            require(high>=r.fill&&(!r.fill||!v.upstream.empty()),"insufficient probability buffer "+key);
            v.high=int(high);
        }
    }
    return result;
}

// The pulse counter and release gate sit next to the first deposit box.
// Reserve their footprints before placing the grid, not after checking power.
inline void placeGrowth(const Problem& p,FactoryState& s,Board& board,const set<Point>& powered){
    int first=int(s.machines.size())+1;
    for(auto& [key,v]:inventories(p,s))if(v.pilot){
        Point origin=s.assets[v.source-first].p;
        Point hand=s.assets[v.pilot-first].p;
        double armWire=p.hw.at(s.assets[v.pilot-first].name).wire;
        int radius=1+int(ceil(min({double(max(s.width,s.height)),p.buffer.wire,p.hw.controlWire})));
        auto free=[&](Point x){return x.x>=0&&x.y>=0&&x.x<s.width&&x.y<s.height&&
            !board.wall.at(board.index(x))&&distance(x,s.anchor)>1;};
        for(int& id:s.growth[key]){
            int score=INT_MAX,direction=0;
            Point chosen{};
            for(int dy=-radius;dy<=radius;++dy)for(int dx=-radius;dx<=radius;++dx)for(int dir:{0,1}){
                Point q=origin+Point{dx,dy},end=secondCell(q,dir);
                if(!free(q)||!free(end))continue;
                if(!powered.empty()&&!powered.contains(q)&&!powered.contains(end))continue;
                Point a=q+end-origin*2,b=q+end-hand*2;
                int cost=max(a.x*a.x+a.y*a.y,b.x*b.x+b.y*b.y);
                if(cost<score&&circuitFits(a.x*a.x+a.y*a.y,p.buffer.wire,p.hw.controlWire)&&
                   circuitFits(b.x*b.x+b.y*b.y,armWire,p.hw.controlWire)){score=cost;direction=dir;chosen=q;}
            }
            if(score==INT_MAX)throw controlObstruction("growth control reach",key,{origin,hand});
            id=s.add(chosen,p.hw.decider,direction);
            board.claim(chosen,id);board.claim(secondCell(chosen,direction),id);
        }
    }
}

inline void emitInventories(const Problem& p,const FactoryState& s,J& entities,J& controls,J& wires){
    int first=int(s.machines.size())+1;
    map<set<int>,J> events;
    for(auto& [key,v]:inventories(p,s)){
        auto& r=p.retention.at(key);
        auto gate=[&](const set<int>& ids,const char* cmp,int value){
            for(int id:ids){
                if(id==v.pilot)continue;
                auto& arm=entities.at(id-1);
                require(!arm.contains("control_behavior"),"competing stock controls "+key);
                arm["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                    {"first_signal",{{"type","item"},{"name",key},{"quality",p.itemQuality(key)}}},
                    {"constant",value},{"comparator",cmp}}}};
            }
        };
        gate(v.intake,"<",v.high);
        gate(v.upstream,"<",v.high);
        gate(v.local,">",v.threshold);
        gate(v.external,">",v.release);
        J rule={{"material",key},{"kind","item"},{"first",r.first},{"minimum",r.minimum},
                {"cycle",r.cycle},{"working",r.working},{"margin",r.margin},{"reader",*v.boxes.begin()},{"boxes",v.boxes}};
        rule["chest"]={{"name",p.hw.prototype(p.buffer.name)},{"quality",p.hw.quality(p.buffer.name)},
                       {"slots",p.buffer.slots},{"per_slot",p.hw.slotSizes.at(key)}};
        rule["capacity"]=int64_t(v.boxes.size())*p.buffer.slots*p.hw.slotSizes.at(key);
        if(!v.external.empty())rule.update(J{{"open_above",v.release},{"outlets",v.external}});
        if(!v.local.empty())rule.update(J{{"consume_above",v.threshold},{"consumers",v.local}});
        if(!v.recycle.empty())rule["recycle"]=v.recycle;
        if(v.pilot){
            auto [a,b]=s.growth.at(key);
            a+=first;b+=first;
            // Each finished self-return contributes at least one extra item.
            // Allocate at most one hand per two hands' worth of completions.
            // The first pickup clears the credit, even if it was a partial hand.
            auto& event=events[v.finish];
            if(event.is_null()){
                const string names="0123456789ABDEGHIJKLMNOPQRSUVWYZ";
                require(events.size()<=names.size(),"too many independent growth signals");
                event={{"type","virtual"},{"name","signal-"+names.substr(events.size()-1,1)}};
                for(int id:v.finish){
                    auto& cb=entities.at(id-1)["control_behavior"];
                    require(!cb.contains("read_recipe_finished"),"duplicate finish signal");
                    cb["read_recipe_finished"]=true;cb["recipe_finished_signal"]=event;
                }
            }
            J green={{"red",false},{"green",true}}, item={{"type","item"},{"name",key},{"quality",p.itemQuality(key)}};
            J enable={{"type","virtual"},{"name","signal-check"}};
            auto stock=[&](int q){
                return J{{"first_signal",item},{"first_signal_networks",green},{"comparator",">"},{"constant",q}};
            };
            J empty=stock(0);empty["comparator"]="=";
            entities.at(a-1)["control_behavior"]["decider_conditions"]={
                {"conditions",J::array({empty})},
                {"outputs",J::array({J{{"signal",event},{"copy_count_from_input",true}}})}};
            J conditions=J::array({J{{"first_signal",event},{"comparator",">"},{"constant",v.period-1}}});
            auto& growth=rule["growth"];
            growth={{"arm",v.pilot},{"period",v.period},{"machines",v.finish},{"counter",a},{"gate",b}};
            if(r.requested){
                int minimum=r.requested+v.period/2-1;
                growth["early_above"]=minimum;
                J above=stock(minimum);above["compare_type"]="and";conditions.push_back(above);
            }
            J full=stock(v.external.empty()?v.threshold:v.release);
            full["compare_type"]="or";conditions.push_back(full);
            entities.at(b-1)["control_behavior"]["decider_conditions"]={
                {"conditions",conditions},{"outputs",J::array({J{{"signal",enable},{"copy_count_from_input",false},{"constant",1}}})}};
            entities.at(v.pilot-1)["control_behavior"]={{"circuit_enabled",true},{"circuit_read_hand_contents",true},
                {"circuit_hand_read_mode",1},{"circuit_condition",{{"first_signal",enable},{"comparator",">"},{"constant",0}}}};
            for(auto wire:vector<array<int,4>>{{v.source,1,b,1},{v.source,2,b,2},{a,1,v.source,1},
                {a,3,a,1},{a,2,v.pilot,2},{b,4,v.pilot,2}})wires.push_back(wire);
        }
        if(v.belt){
            auto& reader=entities.at(v.belt-1);
            require(!reader.contains("control_behavior"),"competing belt controls "+key);
            reader["control_behavior"]={{"circuit_read_hand_contents",true},{"circuit_contents_read_mode",2}};
            rule["belt_reader"]=v.belt;
            rule["first_machine"]=v.tail;
            for(auto [arm,q]:v.stages){
                gate({arm},">",q);
                rule["stages"].push_back({{"arm",arm},{"above",q}});
            }
        }
        if(v.high)rule.update(J{{"stop_at",v.high},{"upstream",v.upstream},{"intake",v.intake},{"returns",v.returns}});
        controls.push_back(move(rule));
    }
}
}
