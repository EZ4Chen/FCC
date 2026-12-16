#pragma once
#include "search/state.hpp"

namespace physical {
// One physical stock signal per material, measured only in the storage
// boxes. Belts and inserters in flight never count towards the floor.
struct Inventory {
    set<int> boxes,intake,upstream,external,local,recycle,returns;
    int belt=0,tail=0;
    map<int,int> stages;
    int threshold=0,release=0,high=0;
    set<int> readersAndControls()const{
        auto ids=boxes;
        for(auto* v:{&intake,&upstream,&external,&local})ids.insert(v->begin(),v->end());
        return ids;
    }
    set<int> loopPins()const{
        if(!belt)return {};
        auto ids=boxes;
        ids.insert(belt);
        for(auto [arm,_]:stages)ids.insert(arm);
        return ids;
    }
};

map<string,Inventory> inventories(const Problem& p,const FactoryState& s){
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
        int64_t capacity=int64_t(v.boxes.size())*p.hw.bufferSlots*r.stack;
        // All enabled hands can pick on the same tick, before the circuit
        // sees the lower count. A strict > comparison adds one item.
        if(!v.external.empty()){
            // When ordinary consumers are also admitted, a simultaneous
            // pick by those hands must still leave the protected seed.
            int floor=r.returned&&!r.deficit?max(r.minimum,r.protectedCycle()+hands(v.local)):r.minimum;
            v.release=floor+hands(v.external)-1;
            require(v.release<capacity,"insufficient output reserve space "+key);
        }
        if(!v.local.empty()){
            v.threshold=r.protectedCycle()+hands(v.local)-1;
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

void emitInventories(const Problem& p,const FactoryState& s,J& entities,J& controls){
    for(auto& [key,v]:inventories(p,s)){
        auto& r=p.retention.at(key);
        auto gate=[&](const set<int>& ids,const char* cmp,int value){
            for(int id:ids){
                auto& arm=entities.at(id-1);
                require(!arm.contains("control_behavior"),"competing stock controls "+key);
                arm["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                    {"first_signal",{{"type","item"},{"name",key},{"quality","normal"}}},
                    {"constant",value},{"comparator",cmp}}}};
            }
        };
        gate(v.intake,"<",v.high);
        gate(v.upstream,"<",v.high);
        gate(v.local,">",v.threshold);
        gate(v.external,">",v.release);
        J rule={{"material",key},{"kind","item"},{"first",r.first},{"minimum",r.minimum},
                {"cycle",r.cycle},{"working",r.working},{"margin",r.margin},{"reader",*v.boxes.begin()},{"boxes",v.boxes}};
        if(!v.external.empty())rule.update(J{{"open_above",v.release},{"outlets",v.external}});
        if(!v.local.empty())rule.update(J{{"consume_above",v.threshold},{"consumers",v.local}});
        if(!v.recycle.empty())rule["recycle"]=v.recycle;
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
