#pragma once
#include "placement/power.hpp"
#include "placement/place.hpp"
#include "routing/fluids.hpp"

namespace physical {

// Per-machine version of the recipe-finished credit counter. Its increment
// has units of completions/tick, including productivity completions.
// A fixed modulo bounds accumulated catch-up when stock is blocked.
// Keep exact integer periods when the production graph permits them.
pair<int,int> clockRatio(double pulses){
    require(pulses>0&&pulses<=60,"unsupported delivery pulse rate");
    constexpr int maximum=100000000;
    for(int events=1;events<=4096;++events){
        double ticks=60.*events/pulses;
        if(ticks>maximum)break;
        if(abs(ticks-round(ticks))<=1e-7)return {events,int(round(ticks))};
    }
    int inc=int(round(pulses*maximum/60));
    require(inc>0&&abs(inc*60./maximum-pulses)<pulses*.0001,"delivery clock resolution");
    return {inc,maximum};
}

// A stock-only switch on an underloaded branch can consume *all* arrivals
// between the lower watermark and the external pump's safe opening level.
// Only a declared surplus consumer sharing an outlet needs two conditions.
int sharedReserve(const Problem& p,const FactoryState& s,int id){
    if(s.machines[id].load>=s.machines[id].capacity(p.module(id))-eps)return -1;
    for(int i=0;i<int(p.reserves.size());++i){
        auto& r=p.reserves[i];
        if(r.release&&ranges::find(r.consumers,id)!=r.consumers.end())return i;
    }
    return -1;
}

bool paced(const Problem& p,const FactoryState& s,int id){
    if(s.fluidPaced.contains(id)||sharedReserve(p,s,id)>=0)return true;
    if(!p.quota)return false;
    auto& m=p.module(id);
    return s.machines[id].load<s.machines[id].capacity(m)-eps&&ranges::any_of(m.pins,[&](auto& pin){
        return pin.amount>0&&p.boundary.at(pin.key)<0;
    });
}

int length2(Point a,Point b){Point q=a-b;return q.x*q.x+q.y*q.y;}
Point meterCenter2(Point a,int dir){return a+secondCell(a,dir)+Point{1,1};}

set<Point> controlSpace(const Problem& p,const FactoryState& s,Board& occupied){
    // A belt tail must stay clear of the added two-tile control devices.
    for(auto& c:s.circuits)if(!c.fluid){
        auto& t=s.assets.at(c.path.back());
        occupied.wall[occupied.index(t.p+delta[t.dir])]=1;
    }
    set<Point> powered;
    for(auto& a:s.assets)if(auto pole=p.hw.pole(a.name)){
        int radius=int(ceil(pole->radius))+1;
        for(int y=-radius;y<=radius;y++)for(int x=-radius;x<=radius;x++){
            Point pos=a.p+Point{x,y};
            if(covers(pos,a.p,*pole))powered.insert(pos);
        }
    }
    return powered;
}

void placeClocks(const Problem& p,FactoryState& s,Board& occupied,bool planPower){
    if(!p.quota&&s.fluidPaced.empty()&&ranges::none_of(p.reserves,[](auto& r){return r.release&&!r.consumers.empty();}))return;
    auto powered=controlSpace(p,s,occupied);
    struct Slot {int cost;Point a;int dir;};
    using Entry=pair<int,vector<Slot>>;
    vector<Entry> needs;
    for(int i=0;i<int(s.machines.size());++i)if(paced(p,s,i)){
        auto& m=p.module(i);
        require(m.size>=3&&m.name!="electric-furnace","machine cannot be paced");
        auto& machine=s.machines[i];
        auto extent=m.extent(machine.turn);
        Point center=machine.origin*2+extent;
        vector<Slot> slots;
        for(int y=-7;y<=7;y++)for(int x=-7;x<=7;x++){
            Point q=machine.origin+Point{x+extent.x/2,y+extent.y/2};
            if(occupied.wall[occupied.index(q)])continue;
            for(int dir:{0,1}){
                Point b=secondCell(q,dir);
                int d=length2(center,meterCenter2(q,dir));
                if(!occupied.wall[occupied.index(b)]&&d<=144&&(planPower||powered.contains(q)||powered.contains(b)))
                    slots.push_back({d,q,dir});
            }
        }
        ranges::stable_sort(slots,{},&Slot::cost);
        needs.emplace_back(i,move(slots));
    }
    ranges::stable_sort(needs,{},[](const Entry& e){return e.second.size();});
    auto free=[&](Point q){return !occupied.wall[occupied.index(q)];};
    auto open=[&](const Slot& v){return free(v.a)&&free(secondCell(v.a,v.dir));};
    auto install=[&](int id,const vector<Slot>& slots){
        int reserve=sharedReserve(p,s,id);
        auto& m=p.module(id);
        double reach=reserve<0?6.:min({6.,p.hw.circuitReach.at(m.name),p.hw.controlWire});
        for(auto& a:slots)if(open(a)){
            auto ca=meterCenter2(a.a,a.dir);
            for(auto& b:slots)if(open(b)){
                if(b.cost>4*reach*reach)continue;
                auto cb=meterCenter2(b.a,b.dir);
                Point u=secondCell(a.a,a.dir),v=secondCell(b.a,b.dir);
                if(length2(ca,cb)>100||a.a==b.a||a.a==v||u==b.a||u==v)continue;
                for(int k=1;k<=4;k++)for(auto d:delta){
                    Point c=a.a+d*k;
                    if(!free(c)||c==u||c==b.a||c==v)continue;
                    const Slot* gate=nullptr;
                    if(reserve>=0){
                        for(auto& g:slots){
                            if(g.cost>4*reach*reach)break;
                            if(!open(g)||length2(ca,meterCenter2(g.a,g.dir))>4*reach*reach)continue;
                            auto used=[&](Point q){return q==a.a||q==u||q==b.a||q==v||q==c;};
                            if(!used(g.a)&&!used(secondCell(g.a,g.dir))){gate=&g;break;}
                        }
                        if(!gate)continue;
                    }
                    auto put=[&](const Slot& slot,const string& name="arithmetic-combinator"){
                        occupied.claim(slot.a);occupied.claim(secondCell(slot.a,slot.dir));
                        return s.add(slot.a,name,slot.dir);
                    };
                    int clock=put(a),debit=put(b);
                    occupied.claim(c);
                    int supply=s.add(c,"constant-combinator");
                    auto [inc,cost]=clockRatio(s.machines[id].load*(1+m.bonus)*(reserve>=0||s.fluidPaced.contains(id)?1.:p.pace));
                    int phase=int(int64_t(cost)*(id-m.first)/m.count);
                    int test=gate?put(*gate,"decider-combinator"):-1;
                    s.quotas.push_back({id,clock,debit,supply,inc,cost,phase,reserve,test});
                    return;
                }
            }
        }
        throw Blocked(Conflict::Controls,"no powered clock site",-1,p.module(id).key);
    };
    for(auto& [id,slots]:needs)install(id,slots);
}

void reviewClocks(const Problem& p,const FactoryState& s,set<int>& used){
    require(FluidGraph::competing(p,s)==s.fluidPaced,"fluid control does not match installed branches");
    set<int> expected;
    for(int i=0;i<int(s.machines.size());++i)if(paced(p,s,i))expected.insert(i);
    for(auto& q:s.quotas){
        require(expected.erase(q.id)==1,"unexpected delivery clock");
        auto check=[&](int id,const string& expectedName="arithmetic-combinator"){
            auto& a=s.assets.at(id);
            Point b=secondCell(a.p,a.dir);
            require(a.name==expectedName&&(a.dir==0||a.dir==1)&&used.insert(id).second,
                    "bad clock combinator");
            require(ranges::any_of(s.assets,[&](auto& e){
                auto pole=p.hw.pole(e.name);
                return pole&&(covers(a.p,e.p,*pole)||covers(b,e.p,*pole));
            }),"unpowered clock");
            return meterCenter2(a.p,a.dir);
        };
        auto& m=p.module(q.id);
        int rule=sharedReserve(p,s,q.id);
        require(q.reserve==rule&&(q.gate>=0)==(rule>=0),"invalid branch clock");
        auto [inc,cost]=clockRatio(s.machines[q.id].load*(1+m.bonus)*(rule>=0||s.fluidPaced.contains(q.id)?1.:p.pace));
        auto a=check(q.credit),b=check(q.debit);
        auto& c=s.assets.at(q.constant);
        Point center=s.machines[q.id].origin*2+m.extent(s.machines[q.id].turn);
        if(rule>=0){
            auto g=check(q.gate,"decider-combinator");
            double reach=min(p.hw.circuitReach.at(m.name),p.hw.controlWire);
            require(max({length2(g,center),length2(g,a),length2(b,center)})<=4*reach*reach,
                    "invalid branch clock reach");
        }
        require(c.name=="constant-combinator"&&used.insert(q.constant).second&&
                length2(a,b)<=100&&length2(a,c.p*2+Point{1,1})<=100&&
                max(length2(a,center),length2(b,center))<=144&&q.increment==inc&&q.cost==cost&&
                q.phase==int64_t(cost)*(q.id-m.first)/m.count,"invalid delivery clock");
    }
    require(expected.empty(),"missing delivery clock");
}

J emitClocks(const Problem& p,const FactoryState& s,J& entities,int first){
    J wires=J::array();
    J credit={{"type","virtual"},{"name","signal-T"}},done={{"type","virtual"},{"name","signal-F"}};
    for(auto& v:s.quotas){
        int mid=v.id+1,clock=v.credit+first,debit=v.debit+first,supply=v.constant+first;
        auto& machine=entities.at(mid-1);
        bool growth=machine.contains("control_behavior")&&machine.at("control_behavior").value("read_recipe_finished",false);
        require(!growth||v.gate<0,"competing tank, growth and quota signals");
        J pulse=growth?machine.at("control_behavior").at("recipe_finished_signal"):done;
        machine["control_behavior"]={
            {"circuit_enabled",true},{"read_recipe_finished",true},{"recipe_finished_signal",pulse},
            {"circuit_condition",{{"first_signal",credit},{"constant",v.phase},{"comparator",">"}}}};
        auto program=[&](int id,const J& signal,const string& op,int value){
            entities.at(id-1)["control_behavior"]["arithmetic_conditions"]={
                {"first_signal",signal},{"operation",op},{"second_constant",value},{"output_signal",credit}};
        };
        program(clock,credit,"%",v.cost*4);
        program(debit,pulse,"*",-v.cost);
        J signal=credit;
        signal.update({{"index",1},{"quality","normal"},{"comparator","="},{"count",v.increment}});
        J section={{"index",1},{"filters",J::array({signal})}};
        entities.at(supply-1)["control_behavior"]["sections"]["sections"]=J::array({section});
        // The shared red network sees every growth completion. Only the
        // local green lead carries this machine's own pulses to its debit.
        wires.push_back({mid,growth?2:1,debit,growth?2:1});
        int pin=v.gate<0?1:2;
        wires.push_back({debit,pin+2,clock,pin});
        wires.push_back({clock,pin+2,clock,pin});
        if(v.gate<0)wires.push_back({clock,4,mid,2});
        else{
            auto& rule=p.reserves.at(v.reserve);
            J fluid={{"type","fluid"},{"name",p.prototype(rule.fluid)}};
            J enable={{"type","virtual"},{"name","signal-C"}};
            J conditions=J::array({
                J{{"first_signal",credit},{"constant",v.phase},{"comparator",">"}},
                J{{"first_signal",fluid},{"constant",rule.minimum},{"comparator",">"},{"compare_type","and"}}});
            J on=J::array({J{{"signal",enable},{"copy_count_from_input",false},{"constant",1}}});
            entities.at(first+v.gate-1)["control_behavior"]["decider_conditions"]={
                {"conditions",conditions},{"outputs",on}};
            entities.at(mid-1)["control_behavior"]["circuit_condition"]={
                {"first_signal",enable},{"constant",0},{"comparator",">"}};
            // The shared green tank network never receives T or C. Only
            // this machine's red lead carries its enable and finish pulses.
            wires.push_back({clock,3,first+v.gate,1});
            wires.push_back({mid,2,first+v.gate,2});
            wires.push_back({first+v.gate,3,mid,1});
        }
        wires.push_back({supply,pin,clock,pin});
    }
    return wires;
}
}
