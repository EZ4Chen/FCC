#pragma once
#include "placement/power.hpp"
#include "placement/place.hpp"
#include "routing/fluids.hpp"
#include "routing/supply_plan.hpp"

namespace physical {

// The clock issues increment/cost completion credits per tick. Blocked
// time can retain a bounded credit, never increase the long-run rate.
inline constexpr int maxClockPeriod=100000000;
inline constexpr double clockTolerance=.0001;
inline pair<int,int> clockRatio(double pulses){
    if(!(pulses>0&&pulses<=60))throw Blocked("unsupported delivery pulse rate");
    for(int events=1;events<=4096;++events){
        double ticks=60.*events/pulses;
        if(ticks>maxClockPeriod)break;
        if(abs(ticks-round(ticks))<=1e-7&&fcc::rates::atMost(60.*events/round(ticks),pulses))
            return {events,int(round(ticks))};
    }
    // Use the largest representable event count and round its period up.
    // Rounding the event count to nearest could exceed a tight input cap.
    int inc=int(floor(pulses*maxClockPeriod/60));
    if(inc<=0)throw Blocked("delivery clock resolution");
    int cost=min(maxClockPeriod,int(ceil(60.*inc/pulses)));
    if(pulses-60.*inc/cost>=pulses*clockTolerance)throw Blocked("delivery clock resolution");
    return {inc,cost};
}

// Gather obligations before choosing devices. A tank threshold constrains
// stock, while competition and delivery constrain the same completion rate.
inline map<int,MachineControl> machineControls(const Problem& p,const FactoryState& s){
    map<int,MachineControl> result;
    auto shared=FluidGraph::competing(p,s);
    for(int i=0;i<int(p.reserves.size());++i){
        auto& r=p.reserves[i];
        for(int id:r.consumers){
            // Temperature distinguishes fluid ports but is absent from
            // circuit signals. Two readings of the same prototype must use
            // different inputs of the decider, never their sum.
            auto& inputs=result[id].reserves;
            int wire=2;
            for(auto [other,color]:inputs)if(p.prototype(p.reserves[other].fluid)==p.prototype(r.fluid)){
                if(color==1)throw Blocked(Conflict::Controls,"ambiguous reserve signal",-1,r.fluid);
                wire=1;
            }
            inputs.emplace(i,wire);
            // A spare-capacity consumer can drain an exported fluid below
            // the pump's opening level even while its own threshold holds.
            if(r.release)shared.insert(id);
        }
    }
    shared.insert(p.deliveryLimits.begin(),p.deliveryLimits.end());
    shared.insert(s.pacedConsumers.begin(),s.pacedConsumers.end());
    for(int id:shared){
        auto& m=p.module(id);
        auto& machine=s.machines[id];
        DeliveryLimit ceiling{machine.load,machine.capacity(m)};
        if(ceiling.needsClock())result[id].pulses=ceiling.rate*(1+m.bonus);
    }
    return result;
}

inline int length2(Point a,Point b){Point q=a-b;return q.x*q.x+q.y*q.y;}
inline Point meterCenter2(Point a,int dir){return a+secondCell(a,dir)+Point{1,1};}

inline set<Point> controlSpace(const Problem& p,const FactoryState& s,Board& occupied){
    // A belt tail must stay clear of the added two-tile control devices.
    for(auto& c:s.circuits)if(!c.fluid){
        auto keep=[&](int id){
            auto& t=s.assets.at(id);
            occupied.wall[occupied.index(t.p+delta[t.dir])]=1;
        };
        if(c.network){for(int id:c.terminals)keep(id);}
        else keep(c.path.back());
        for(auto& b:c.branches)keep(b.path.back());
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

inline void placeMachineControls(const Problem& p,FactoryState& s,Board& occupied,bool planPower){
    if(ranges::none_of(s.controls,[](auto& e){return e.second.gated()||e.second.pulses>0;}))return;
    auto powered=controlSpace(p,s,occupied);
    struct Slot {int cost;Point a;int dir;};
    using Entry=pair<int,vector<Slot>>;
    vector<Entry> needs;
    const auto& hw=p.hw;
    const double arithmetic=hw.arithmeticWire,decider=hw.controlWire;
    auto free=[&](Point q){
        return q.x>=0&&q.y>=0&&q.x<s.width&&q.y<s.height&&!occupied.wall[occupied.index(q)];
    };
    auto radius=[&](double span){return 1+int(ceil(min(span,double(max(s.width,s.height)))));};
    array<vector<Point>,2> markers;
    int supplyRange=radius(min(hw.constantWire,arithmetic));
    for(int dir:{0,1}){
        Point a=meterCenter2({},dir);
        auto distance2=[&](Point v){return length2(a,v*2+Point{1,1});};
        for(int y=-supplyRange;y<=supplyRange;++y)for(int x=-supplyRange;x<=supplyRange;++x)
            if(circuitFits(distance2({x,y}),hw.constantWire,arithmetic))markers[dir].push_back({x,y});
        ranges::stable_sort(markers[dir],{},distance2);
    }
    for(auto& [i,control]:s.controls){
        bool gated=control.gated(),timed=control.pulses>0;
        if(!timed&&!gated)continue;
        auto& m=p.module(i);
        if(gated&&decider<=0)throw Blocked(Conflict::Controls,"missing reserve gate",-1,m.key);
        if(m.wire<=0||(timed&&(!m.finished||markers[0].empty())))
            throw Blocked(Conflict::Controls,"missing completion signal or circuit device",-1,m.key);
        double extentLimit=gated?min(m.wire,decider)+(timed?min(arithmetic,decider):0.):min(arithmetic,m.wire);
        int range=radius(max(extentLimit,min(arithmetic,m.wire)));
        auto& machine=s.machines[i];
        auto extent=m.extent(machine.turn);
        Point center=machine.origin*2+extent;
        vector<Slot> slots;
        for(int y=-range;y<=range;y++)for(int x=-range;x<=range;x++){
            Point q=machine.origin+Point{x+extent.x/2,y+extent.y/2};
            if(!free(q))continue;
            for(int dir:{0,1}){
                Point b=secondCell(q,dir);
                int d=length2(center,meterCenter2(q,dir));
                if(free(b)&&d<=4*extentLimit*extentLimit+eps&&(planPower||powered.contains(q)||powered.contains(b)))
                    slots.push_back({d,q,dir});
            }
        }
        ranges::stable_sort(slots,{},&Slot::cost);
        needs.emplace_back(i,move(slots));
    }
    ranges::stable_sort(needs,{},[](const Entry& e){return e.second.size();});
    auto open=[&](const Slot& v){return free(v.a)&&free(secondCell(v.a,v.dir));};
    auto put=[&](const Slot& slot,const string& name){
        occupied.claim(slot.a);occupied.claim(secondCell(slot.a,slot.dir));
        return s.add(slot.a,name,slot.dir);
    };
    auto install=[&](int id,const vector<Slot>& slots){
        auto& control=s.controls.at(id);
        auto& m=p.module(id);
        if(control.pulses==0){
            for(auto& g:slots)if(open(g)&&circuitFits(g.cost,m.wire,decider)){
                control.gate=put(g,hw.decider);
                return;
            }
            throw controlObstruction("no powered reserve gate site",m.key,{s.machines[id].origin});
        }
        for(auto& a:slots)if(open(a)&&(control.gated()||circuitFits(a.cost,m.wire,arithmetic))){
            auto ca=meterCenter2(a.a,a.dir);
            for(auto& b:slots)if(open(b)){
                if(!circuitFits(b.cost,m.wire,arithmetic))break;
                auto cb=meterCenter2(b.a,b.dir);
                Point u=secondCell(a.a,a.dir),v=secondCell(b.a,b.dir);
                if(!circuitFits(length2(ca,cb),arithmetic,arithmetic)||a.a==b.a||a.a==v||u==b.a||u==v)continue;
                for(auto offset:markers[a.dir]){
                    Point c=a.a+offset;
                    if(!free(c)||c==a.a||c==u||c==b.a||c==v)continue;
                    const Slot* gate=nullptr;
                    if(control.gated()){
                        for(auto& g:slots){
                            if(!circuitFits(g.cost,m.wire,decider))break;
                            if(!open(g)||!circuitFits(length2(ca,meterCenter2(g.a,g.dir)),arithmetic,decider))continue;
                            auto used=[&](Point q){return q==a.a||q==u||q==b.a||q==v||q==c;};
                            if(!used(g.a)&&!used(secondCell(g.a,g.dir))){gate=&g;break;}
                        }
                        if(!gate)continue;
                    }
                    int clock=put(a,hw.arithmetic),debit=put(b,hw.arithmetic);
                    occupied.claim(c);
                    int supply=s.add(c,hw.constant);
                    auto [inc,cost]=clockRatio(control.pulses);
                    int phase=int(int64_t(cost)*(id-m.first)/m.count);
                    if(gate)control.gate=put(*gate,hw.decider);
                    control.clock=Quota{clock,debit,supply,inc,cost,phase};
                    return;
                }
            }
        }
        throw controlObstruction("no powered clock site",m.key,{s.machines[id].origin});
    };
    for(auto& [id,slots]:needs)install(id,slots);
}

inline void reviewMachineControls(const Problem& p,const FactoryState& s,set<int>& used){
    auto expected=machineControls(p,s);
    require(expected.size()==s.controls.size(),"wrong machine control count");
    auto check=[&](int id,const string& expectedName){
        auto& a=s.assets.at(id);
        Point b=secondCell(a.p,a.dir);
        require(a.name==expectedName&&(a.dir==0||a.dir==1)&&used.insert(id).second,"bad control combinator");
        require(ranges::any_of(s.assets,[&](auto& e){
            auto pole=p.hw.pole(e.name);
            return pole&&(covers(a.p,e.p,*pole)||covers(b,e.p,*pole));
        }),"unpowered machine control");
        return meterCenter2(a.p,a.dir);
    };
    for(auto& [id,goal]:expected){
        auto& v=s.controls.at(id);
        require(v.reserves==goal.reserves&&v.pulses==goal.pulses&&
                v.clock.has_value()==(goal.pulses>0)&&(v.gate>=0)==goal.gated(),"wrong machine predicates");
        auto& m=p.module(id);
        auto& hw=p.hw;
        Point center=s.machines[id].origin*2+m.extent(s.machines[id].turn);
        Point enable=center;
        if(v.gate>=0){
            enable=check(v.gate,hw.decider);
            require(circuitFits(length2(enable,center),m.wire,hw.controlWire),"invalid machine gate reach");
        }
        if(!v.clock)continue;
        auto& q=*v.clock;
        // Check the installed ratio against the allocated production load
        // independently of the integer approximation used to build it.
        double target=s.machines[id].load*(1+m.bonus);
        require(q.cost>0&&q.cost<=maxClockPeriod&&q.increment>0&&q.increment<=q.cost,"invalid clock period");
        double nominal=60.*q.increment/q.cost;
        require(fcc::rates::atMost(nominal,target)&&target-nominal<target*clockTolerance,
                "delivery clock exceeds or misses planned load");
        auto a=check(q.credit,hw.arithmetic),b=check(q.debit,hw.arithmetic);
        auto& c=s.assets.at(q.constant);
        require(circuitFits(length2(a,enable),v.gate>=0?hw.controlWire:m.wire,hw.arithmeticWire),"invalid enable wire");
        require(m.finished&&c.name==hw.constant&&used.insert(q.constant).second&&
                circuitFits(length2(a,b),hw.arithmeticWire,hw.arithmeticWire)&&
                circuitFits(length2(a,c.p*2+Point{1,1}),hw.constantWire,hw.arithmeticWire)&&
                circuitFits(length2(b,center),m.wire,hw.arithmeticWire)&&
                q.phase==int64_t(q.cost)*(id-m.first)/m.count,"invalid delivery clock");
    }
}

// Lower each actuator once. Reads used by growth and fuel accounting are
// independent of enablement and must survive adding a condition.
inline J emitMachineControls(const Problem& p,const FactoryState& s,J& entities,int first,J& reserveWires){
    J wires=J::array();
    J credit={{"type","virtual"},{"name","signal-T"}},done={{"type","virtual"},{"name","signal-F"}};
    for(auto& [id,v]:s.controls){
        int mid=id+1;
        auto& cb=entities.at(id)["control_behavior"];
        bool growth=cb.contains("read_recipe_finished")&&cb.at("read_recipe_finished")==true;
        int local=growth?2:1; // red is shared by growth counters
        J conditions=J::array();
        auto above=[&](J signal,int limit,int wire){
            J condition={{"first_signal",move(signal)},{"constant",limit},{"comparator",">"}};
            if(v.gated())condition["first_signal_networks"]={{"red",wire==1},{"green",wire==2}};
            if(!conditions.empty())condition["compare_type"]="and";
            conditions.push_back(move(condition));
        };
        if(v.clock){
            auto& q=*v.clock;
            int clock=first+q.credit,debit=first+q.debit,supply=first+q.constant;
            if(!growth){
                cb["read_recipe_finished"]=true;
                cb["recipe_finished_signal"]=done;
            }
            auto program=[&](int i,const J& signal,const string& op,int value){
                entities.at(i-1)["control_behavior"]["arithmetic_conditions"]={{"first_signal",signal},{"operation",op},
                    {"second_constant",value},{"output_signal",credit}};
            };
            program(clock,credit,"%",q.cost*4);
            program(debit,cb.at("recipe_finished_signal"),"*",-q.cost);
            J signal=credit;
            signal.update({{"index",1},{"quality","normal"},{"comparator","="},{"count",q.increment}});
            J section={{"index",1},{"filters",J::array({signal})}};
            entities.at(supply-1)["control_behavior"]["sections"]["sections"]=J::array({section});
            wires.push_back({mid,local,debit,local});
            int pin=v.gate<0?1:3-v.creditWire;
            wires.push_back({debit,pin+2,clock,pin});
            wires.push_back({clock,pin+2,clock,pin});
            if(v.gate<0)wires.push_back({clock,4,mid,2});
            else wires.push_back({clock,v.creditWire+2,first+v.gate,v.creditWire});
            wires.push_back({supply,pin,clock,pin});
            above(credit,q.phase,v.creditWire);
        }
        for(auto [index,color]:v.reserves){
            auto& rule=p.reserves.at(index);
            above({{"type","fluid"},{"name",p.prototype(rule.fluid)}},rule.minimum,color);
        }
        require(!cb.contains("circuit_condition"),"machine enable already assigned");
        cb["circuit_enabled"]=true;
        if(v.gate<0){
            cb["circuit_condition"]=conditions.at(0);
            continue;
        }
        J enable={{"type","virtual"},{"name","signal-C"}};
        J on=J::array({J{{"signal",enable},{"copy_count_from_input",false},{"constant",1}}});
        entities.at(first+v.gate-1)["control_behavior"]["decider_conditions"]={
            {"conditions",move(conditions)},{"outputs",move(on)}};
        cb["circuit_condition"]={{"first_signal",enable},{"constant",0},{"comparator",">"}};
        // The enable output and completion pulse use a private lead.
        (v.clock?wires:reserveWires).push_back({first+v.gate,local+2,mid,local});
    }
    return wires;
}
}
