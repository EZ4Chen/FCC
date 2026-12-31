#pragma once
#include "search/state.hpp"

namespace physical {
// One physical stock signal per independently controlled pool, measured only in the storage
// boxes. Belts and inserters in flight never count towards the floor.
struct Inventory {
    set<int> boxes,intake,upstream,external,local,recycle,returns;
    int belt=0,tail=0,cycle=0;
    bool greenLoop=false;
    vector<int> readers;
    set<int> members;
    int pilot=0,source=0,period=0;
    set<int> finish;
    map<int,int> stages;
    map<int,pair<int,int>> caps; // pickup -> (local reader, one craft)
    int simultaneous=0;
    int threshold=0,release=0,high=0;
    int activationStock=0;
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

using Stores=map<pair<string,int>,Inventory>;
inline Stores inventories(const Problem& p,const FactoryState& s){
    using Port=retention::Port;
    Stores result;
    if(!retention::uses(p.retention,false))return result;
    int first=int(s.machines.size())+1;
    for(auto& t:s.tracks)for(auto& u:t.taps){
        if(u.buffer>=0){
            auto& r=p.retention.at(t.key);
            auto& v=result[{t.key,s.pool(u.buffer)}];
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
                    result[{key,0}].upstream.insert(first+u.arm);
            }
        }
    }
    // Launch one machine at a time, from the dead end back upstream.
    // A second machine taking even one item from a single startup lot
    // could leave both consumers waiting forever. Read the entire dedicated
    // belt plus the boxes on red, independently of green outlet inventory.
    for(auto& c:s.circuits)if(p.retention.contains(c.key)&&ranges::any_of(c.tracks,[&](int id){
        return s.tracks.at(id).port==Port::recycle;
    })){
        int box=-1;
        for(int id:c.tracks)for(auto& u:s.tracks.at(id).taps)if(u.buffer>=0)box=u.buffer;
        auto& v=result.at({c.key,s.pool(box)});
        int reserved=0;
        vector<int> order;
        map<int,vector<int>> pickups;
        for(int id:c.tracks|views::reverse)for(auto& u:s.tracks.at(id).taps|views::reverse){
            if(u.machine<0||u.amount>=0)continue;
            if(!pickups.contains(u.machine))order.push_back(u.machine);
            pickups[u.machine].push_back(u.arm);
        }
        if(auto it=s.pickupPriority.find(c.key);it!=s.pickupPriority.end()){
            auto& priority=it->second;
            require(!order.empty()&&order.size()==priority.size()&&priority.front()==order.front()&&
                    ranges::is_permutation(priority,order),"invalid protected pickup order");
            order=priority;
        }
        for(int id:order){
            if(!reserved)v.tail=id+1;
            else{
                int simultaneous=0;
                for(int k:pickups.at(id)){
                    auto& arm=s.assets.at(k);
                    simultaneous+=arm.handSize(p.hw,c.key);
                }
                for(int k:pickups.at(id))v.stages.emplace(first+k,reserved+simultaneous-1);
            }
            reserved+=p.loops.at(c.key).withdrawals.at(p.module(id).key);
        }
        v.cycle=reserved;
        if(s.localCaps.contains(c.key)){
            // Private machine-to-pickup links replace the shared staged
            // predicate. Never short a local contents reader to the box.
            auto& rule=p.retention.at(c.key);
            if(rule.grower.empty()||rule.local<=eps||rule.fresh<=eps||p.perish.contains(c.key))
                throw Blocked("no local return reader",-1,c.key);
            for(auto& [machine,arms]:pickups){
                auto& m=p.module(machine);
                auto& at=s.machines.at(machine);
                if(m.laboratory||m.maturation||s.controls.contains(machine)||m.key!=rule.grower)
                    throw Blocked("occupied return reader",-1,c.key);
                for(int k:arms){
                    auto& arm=s.assets.at(k);
                    Point d=at.origin*2+m.extent(at.turn)-arm.p*2-Point{1,1};
                    if(.5*hypot(double(d.x),double(d.y))>min(m.wire,p.hw.at(arm.name).wire)+eps)
                        throw Blocked("local return signal reach",-1,c.key);
                    v.caps.emplace(first+k,pair{machine+1,p.loops.at(c.key).withdrawals.at(m.key)});
                }
            }
            v.stages.clear();
        }
        // With short transit the belt may contain very little stock. A
        // release at the seed margin alone can starve a later stage forever.
        // Preserve enough local stock to open every actual strict ">" gate.
        // This is a release condition, never an initial supply.
        if(c.expedited&&!p.retention.at(c.key).grower.empty()&&!v.stages.empty()){
            v.activationStock=reserved;
            for(auto [_,above]:v.stages)v.activationStock=max(v.activationStock,above+1);
        }
        v.members.insert(order.begin(),order.end());
        if(!v.stages.empty()){
            for(int id:c.path){
                auto& a=s.assets.at(id);
                if(!a.kind&&p.hw.circuitReach.contains(a.name)&&p.hw.circuitReach.at(a.name)>0){
                    v.readers.push_back(first+id);
                    if(!v.belt)v.belt=first+id;
                    if(s.pools.empty()||c.network||!c.branches.empty())break;
                }
            }
            if(auto it=s.loopReaders.find(box);it!=s.loopReaders.end()){
                require(ranges::find(v.readers,first+it->second)!=v.readers.end(),"foreign return reader");
                v.belt=first+it->second;
            }
            if(!v.belt)throw Blocked("missing readable return belt",-1,c.key);
        }
    }
    auto hands=[&](const set<int>& arms){
        int count=0;
        for(int id:arms){
            auto& a=s.assets.at(id-first);
            count+=a.handSize(p.hw,a.net);
        }
        return count;
    };
    for(auto& [key,r]:p.retention)if(!r.fluid){
        require(result.contains({key,0}),"missing stock "+key);
        if(r.returned&&!r.deficit){
            int total=0;
            set<int> visited;
            for(auto& [pool,store]:result)if(pool.first==key){
                total+=store.cycle;
                for(int id:store.members)require(visited.insert(id).second,"duplicate recycle pickup "+key);
            }
            require(total==r.cycle,"missing recycle pickup "+key);
        }
    }
    for(auto& [pool,v]:result){
        auto& key=pool.first;
        auto& r=p.retention.at(key);
        if(!v.boxes.empty())v.greenLoop=s.greenLoops.contains(*v.boxes.begin()-first);
        require(!v.boxes.empty()&&r.exported==!v.external.empty(),"missing stock reader or outlet "+key);
        int64_t capacity=int64_t(v.boxes.size())*p.buffer.slots*p.hw.slotSizes.at(key);
        int protectedStock=r.grower.empty()?r.protectedCycle():r.margin;
        if(!r.grower.empty()){
            for(int i=0;i<int(s.machines.size());++i)if(p.module(i).key==r.grower&&v.members.contains(i)){
                if(!p.module(i).finished)throw Blocked(Conflict::Controls,"missing completion signal or circuit device",-1,r.grower);
                v.finish.insert(i+1);
            }
            // The first deposit receives the initial trickle even when all
            // other boxes are empty. Debit a full hand, even for partial picks.
            for(auto& c:s.circuits)if(c.key==key)for(int id:c.tracks){
                auto& t=s.tracks[id];
                if(t.port==Port::incoming&&!v.source&&v.boxes.contains(first+t.taps.front().buffer))v.source=first+t.taps.front().buffer;
            }
            // A completion finances a downstream withdrawal before an
            // export. The credit belongs to one actual hand, never both.
            auto& pilots=v.local.empty()?v.external:v.local;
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
            if(!r.grower.empty()){
                v.simultaneous=hands(v.recycle)+hands(v.local)+hands(v.external);
                floor=max(floor,max(r.minimum,v.activationStock)+hands(v.local)+hands(v.recycle));
            }
            v.release=floor+hands(v.external)-1;
            require(v.release<capacity,"insufficient output reserve space "+key);
        }
        if(!v.local.empty()){
            v.threshold=max(protectedStock,v.activationStock)+hands(v.local)-1;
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
    for(auto& [pool,v]:inventories(p,s))if(v.pilot){
        const auto& key=pool.first;
        Point origin=s.assets[v.source-first].p;
        Point hand=s.assets[v.pilot-first].p;
        double armWire=p.hw.at(s.assets[v.pilot-first].name).wire;
        int radius=1+int(ceil(min({double(max(s.width,s.height)),p.buffer.wire,p.hw.controlWire})));
        auto free=[&](Point x){return x.x>=0&&x.y>=0&&x.x<s.width&&x.y<s.height&&
            !board.wall.at(board.index(x))&&distance(x,s.anchor)>1;};
        // On the joint pass look for a disjoint pair. A greedy nearest
        // decider can straddle the only two remaining footprints.
        using Site=tuple<int,int,int,int>;
        vector<Site> sites;
        for(int& id:s.growth[pool]){
            int score=INT_MAX,direction=0;
            Point chosen{};
            for(int dy=-radius;dy<=radius;++dy)for(int dx=-radius;dx<=radius;++dx)for(int dir:{0,1}){
                Point q=origin+Point{dx,dy},end=secondCell(q,dir);
                if(!free(q)||!free(end))continue;
                if(!powered.empty()&&!powered.contains(q)&&!powered.contains(end))continue;
                Point a=q+end-origin*2,b=q+end-hand*2;
                int cost=max(a.x*a.x+a.y*a.y,b.x*b.x+b.y*b.y);
                if((s.routeSignals||cost<score)&&circuitFits(a.x*a.x+a.y*a.y,p.buffer.wire,p.hw.controlWire)&&
                   circuitFits(b.x*b.x+b.y*b.y,armWire,p.hw.controlWire)){
                    if(s.routeSignals)sites.emplace_back(cost,q.y,q.x,dir);
                    else {score=cost;direction=dir;chosen=q;}
                }
            }
            if(s.routeSignals){
                ranges::sort(sites);
                bool firstSite=&id==&s.growth.at(pool).front();
                for(auto [weight,y,x,d]:sites){
                    Point pos{x,y},other=secondCell(pos,d);
                    if(firstSite&&ranges::none_of(sites,[&](auto& site){
                        auto [w,ty,tx,td]=site;
                        Point u{tx,ty},v=secondCell(u,td);
                        return u!=pos&&v!=pos&&u!=other&&v!=other;
                    }))continue;
                    score=weight;direction=d;chosen=pos;break;
                }
                sites.clear();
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
    for(auto& [pool,v]:inventories(p,s)){
        const auto& key=pool.first;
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
        if(v.cycle&&v.cycle!=r.cycle){
            rule.update(J{{"cycle",v.cycle},{"working",v.cycle},{"pool",pool.second},
                          {"first",v.cycle+(pool.second?0:r.first-r.cycle)},{"local_return",true}});
        }
        rule["chest"]={{"name",p.hw.prototype(p.buffer.name)},{"quality",p.hw.quality(p.buffer.name)},
                       {"slots",p.buffer.slots},{"per_slot",p.hw.slotSizes.at(key)}};
        rule["capacity"]=int64_t(v.boxes.size())*p.buffer.slots*p.hw.slotSizes.at(key);
        if(!v.external.empty())rule.update(J{{"open_above",v.release},{"outlets",v.external}});
        if(r.deficit&&!v.external.empty()){
            double rate=0;
            set<int> seen;
            for(auto& c:s.circuits)if(c.key==key)for(int track:c.tracks)
                for(auto& tap:s.tracks[track].taps)
                    if(tap.arm>=0&&v.external.contains(first+tap.arm)&&seen.insert(tap.arm).second)
                        rate+=s.assets.at(tap.arm).movingRate(p.hw,key,c.tier,false);
            if(rate>eps)rule["outlet_service"]=rate;
        }
        if(!v.local.empty())rule.update(J{{"consume_above",v.threshold},{"consumers",v.local}});
        if(!v.recycle.empty())rule["recycle"]=v.recycle;
        if(v.simultaneous)rule["withdrawal_bound"]=v.simultaneous;
        // Resolve the actual post-sizing hands. The event projection uses
        // their service interval rather than moving a whole recipe at once.
        if(v.pilot&&r.fresh>eps&&r.local>eps)for(auto& c:s.circuits)if(c.key==key)
            for(int track:c.tracks)for(auto& tap:s.tracks[track].taps)
                if(tap.arm>=0&&tap.amount!=0&&v.members.contains(tap.machine)){
                    auto& a=s.assets[tap.arm];
                    bool pickup=tap.amount<0;
                    rule[pickup?"pickup_service":"return_service"].push_back({{"machine",tap.machine+1},
                        {"hand",a.handSize(p.hw,key)},{"rate",a.movingRate(p.hw,key,c.tier,pickup)}});
                }
        if(auto it=s.freshConsumers.find(key);it!=s.freshConsumers.end())rule["direct_fresh"]=it->second;
        // The completion wire also carries free machine contents. In-flight
        // items and committed crafts do not finance a discretionary release.
        // Size the next lots from the planned net gain, never the gross flow.
        int reserve=0,lead=0;
        if(auto policy=s.expansion.find(key);policy!=s.expansion.end()){
            require(!v.caps.empty()&&!v.greenLoop&&v.local.contains(v.pilot)&&
                    r.back>r.feed+eps&&rule.contains("direct_fresh"),"unsupported expansion reader");
            int n=int(v.finish.size()),batch=v.cycle/n;
            double gap=max(0.,r.local-r.fresh);
            int target=int(clamp(ceil(gap*n/(r.back-r.feed)-eps),1.,double(n)));
            require(batch>0&&batch*n==v.cycle,"nonuniform expansion batch");
            reserve=max(1,target-1)*batch;
            if(policy->second)lead=rule.at("pickup_service").front().at("machine");
        }
        for(auto& [arm,pair]:v.caps){
            auto [machine,limit]=pair;
            // A second lot can refill the head during its return delay.
            // This changes no actual inventory or machine slot count.
            if(machine==lead)limit*=2;
            auto& cb=entities.at(machine-1)["control_behavior"];
            cb["read_contents"]=true;
            cb["include_in_crafting"]=false;
            gate({arm},"<",limit);
            wires.push_back({machine,2,arm,2});
            rule["pickup_limits"].push_back({{"machine",machine},{"arm",arm},{"below",limit}});
        }
        if(v.pilot){
            auto [a,b]=s.growth.at(pool);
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
            J stockWire={{"red",v.greenLoop},{"green",!v.greenLoop}}, item={{"type","item"},{"name",key},{"quality",p.itemQuality(key)}};
            J enable={{"type","virtual"},{"name","signal-check"}};
            auto stock=[&](int q){
                return J{{"first_signal",item},{"first_signal_networks",stockWire},{"comparator",">"},{"constant",q}};
            };
            J empty=stock(0);empty["comparator"]="=";
            entities.at(a-1)["control_behavior"]["decider_conditions"]={
                {"conditions",J::array({empty})},
                {"outputs",J::array({J{{"signal",event},{"copy_count_from_input",true}}})}};
            J conditions=J::array({J{{"first_signal",event},{"comparator",">"},{"constant",v.period-1}}});
            auto& growth=rule["growth"];
            growth={{"arm",v.pilot},{"period",v.period},{"machines",v.finish},{"counter",a},{"gate",b}};
            if(rule.contains("direct_fresh")&&v.local.size()==1)
                growth["pilot_rate"]=s.assets.at(v.pilot-first).armRate(p.hw,key);
            bool exportCredit=v.external.contains(v.pilot);
            if(reserve){
                growth["free_reserve"]=reserve;
                if(lead)growth["prefetch_machine"]=lead;
                J available=stock(reserve+v.period/2-1);
                available["first_signal_networks"]={{"red",true},{"green",false}};
                available["compare_type"]="and";
                conditions.push_back(move(available));
            }
            if(exportCredit||r.requested||v.activationStock){
                int minimum=exportCredit?v.release:max(r.requested,v.activationStock)+v.period/2-1;
                growth["early_above"]=minimum;
                J above=stock(minimum);above["compare_type"]="and";conditions.push_back(above);
            }
            J full=stock(exportCredit?v.release:v.threshold);
            full["compare_type"]="or";conditions.push_back(full);
            entities.at(b-1)["control_behavior"]["decider_conditions"]={
                {"conditions",conditions},{"outputs",J::array({J{{"signal",enable},{"copy_count_from_input",false},{"constant",1}}})}};
            entities.at(v.pilot-1)["control_behavior"]={{"circuit_enabled",true},{"circuit_read_hand_contents",true},
                {"circuit_hand_read_mode",1},{"circuit_condition",{{"first_signal",enable},{"comparator",">"},{"constant",0}}}};
            if(v.greenLoop)growth["loop_wire"]="green";
            for(auto wire:vector<array<int,4>>{{v.source,1,b,1},{v.source,2,b,2},{a,1,v.source,1},
                {a,3,a,1},{a,2,v.pilot,2},{b,4,v.pilot,2}}){
                // Relabel the complete circuit, including both sides of
                // each decider, the feedback wire and the pilot pulse.
                if(v.greenLoop)for(int i:{1,3})wire[i]+=wire[i]%2?1:-1;
                wires.push_back(wire);
            }
        }
        if(v.tail&&s.seedDestinations.contains(key)){
            rule["seed_machine"]=1+s.seedDestinations.at(key);
        }
        // Without stage gates, no specific tail is entitled to the first lot.
        if(v.tail&&v.pilot&&v.caps.empty())rule["first_machine"]=v.tail;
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
