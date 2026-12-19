#pragma once
#include "routing/transit.hpp"
#include <fcc/model/freshness.hpp>

namespace physical {
// A time estimate is conditional on steady supply and an open outlet.
// Measure installed routes, including the distance crossed underground.
// Inventory at a blocked exit has a separate, finite lifetime.
struct FreshRoute {
    double seconds=0,queued=0,slots=0;
    double margin=numeric_limits<double>::infinity();
    double labRate=0;
    int direct=0;
};
// A recipe can inherit age from a different material. Only speed up
// routes which contribute to the failing product's remaining lifetime.
set<string> ageSources(const Problem& p,const string& key){
    set<string> keys{key};
    vector<string> pending{key};
    while(!pending.empty()){
        auto output=move(pending.back());
        pending.pop_back();
        for(auto& m:p.modules)if(m.freshness.contains(output)){
            auto& rule=m.freshness.at(output);
            if(rule.value("always_fresh",false))continue;
            for(auto& pin:m.pins)if((pin.amount<0||m.draw.contains(pin.key))&&pin.key!=m.fuel&&
                    p.perish.contains(pin.key)&&keys.insert(pin.key).second)pending.push_back(pin.key);
        }
    }
    return keys;
}
void evaluateFreshness(const Problem& p,FactoryState& s){
    if(p.perish.empty())return;
    map<string,FreshRoute> routes;
    for(auto& [key,_]:p.perish)routes[key]={};
    auto armSeconds=[&](int id){return halfSwing(p,s,id);};
    for(auto& link:s.direct)if(p.perish.contains(link.flow.key)){
        auto& r=routes.at(link.flow.key);++r.direct;
        r.seconds=max(r.seconds,armSeconds(link.arm));
        if(p.module(link.flow.to).laboratory){
            r.labRate+=link.flow.rate;
            r.margin=min(r.margin,s.assets.at(link.arm).armRate(p.hw,true)/link.flow.rate);
        }
    }
    for(auto& drop:s.deposits){
        auto& key=s.assets.at(drop.arm).net;
        if(p.perish.contains(key))routes.at(key).seconds=max(routes.at(key).seconds,armSeconds(drop.arm));
    }
    for(auto& c:s.circuits)if(p.perish.contains(c.key)){
        auto& r=routes.at(c.key);
        BeltSpan span(p,s,c);
        auto& positions=span.positions;
        auto end=span.end;
        double belt=span.speed,lab=0;
        double first=c.input?0:end.seconds,sourceArm=0;
        for(int id:c.tracks)for(auto& u:s.tracks[id].taps)if(u.amount>0){
            first=min(first,positions.at(u.p).seconds);
            sourceArm=max(sourceArm,armSeconds(u.arm));
        }
        if(c.output){
            r.seconds=max(r.seconds,end.seconds-first+sourceArm);
            r.slots=max(r.slots,end.slots);
        }
        for(int id:c.tracks)for(auto& u:s.tracks[id].taps)if(u.amount<0){
            auto point=positions.at(u.p);
            auto& a=s.assets.at(u.arm);
            auto& type=p.hw.at(a.name);
            if(u.machine>=0&&!type.full&&s.tracks[id].mate<0&&!s.tracks[id].ordered&&!a.stack){
                // Limit fill inventory where a single swing can serve the
                // actual peak. Never reduce an existing minimum batch.
                double need=peakRate(p,s,u);
                for(int hand=max(1,int(ceil(need/a.stroke.swings(type))));hand<p.hw.hand(type,c.key);++hand){
                    if(a.stroke.rate(type,hand)+eps<need)continue;
                    if(!a.stroke.active()&&p.hw.movingRate(type,c.key,point.tier,c.input>0,hand)+eps<need)continue;
                    a.stack=hand;break;
                }
            }
            double hand=a.stack?a.stack:p.hw.hand(type,c.key);
            double lot=u.machine>=0?-u.amount/s.machines[u.machine].load:1.;
            bool research=u.machine>=0&&p.module(u.machine).laboratory;
            double waiting=(max(0.,hand-1)+(research?0:max(0.,lot-1)))*.5;
            r.queued=max(r.queued,waiting);
            r.seconds=max(r.seconds,max(0.,point.seconds-first)+sourceArm+armSeconds(u.arm));
            r.slots=max(r.slots,point.slots);
            if(research){
                lab-=u.amount;
                r.margin=min(r.margin,a.armRate(p.hw,false,c.key)/(-u.amount));
            }
        }
        if(lab>0){
            r.labRate+=lab;
            r.margin=min(r.margin,1+(belt-c.input)/lab);
        }
    }
    map<string,double> delivered;
    map<string,bool> conditional;
    struct Batch {
        int machine;
        double seconds,known,share,spoiled;
        bool fixed,reset;
        double result(double returned,double life)const{
            return fcc::freshness::product(known+share*returned,seconds,life,spoiled,fixed,reset);
        }
    };
    set<string> pending;
    J info=J::object();
    for(auto& [key,_]:p.perish)pending.insert(key);
    while(!pending.empty()){
        int before=int(pending.size());
        for(auto& [key,life]:p.perish)if(pending.contains(key)){
            auto& r=routes.at(key);
            double entry=life.entry.value_or(1.);
            bool assumed=life.supply>0&&!life.entry;
            double incoming=life.supply,total=incoming*entry,carried=0;
            bool ready=true;
            vector<Batch> batches;
            for(int i=0;i<int(s.machines.size());++i){
                auto& m=p.module(i);
                if(!m.freshness.contains(key))continue;
                auto& rule=m.freshness.at(key);
                auto& machine=s.machines[i];
                double work=1/machine.capacity(m);
                bool fixed=rule.value("always_fresh",false),reset=rule.value("reset_freshness_on_craft",false);
                double weight=0,combined=0,own=0,rate=0;
                for(auto& pin:m.pins){
                    // Pins describe net balance. A returned ingredient is
                    // both consumed and produced, even for a net deficit.
                    double draw=m.draw.contains(pin.key)?m.draw.at(pin.key):max(0.,-pin.amount);
                    if(pin.key==key)rate=(pin.amount+draw)*machine.load;
                    if(fixed||!draw||pin.key==m.fuel||!p.perish.contains(pin.key))continue;
                    weight+=draw;
                    if(pin.key==key){own+=draw;continue;}
                    if(!delivered.contains(pin.key)){ready=false;break;}
                    combined+=draw*delivered.at(pin.key);
                    assumed|=conditional.at(pin.key);
                }
                if(!ready)break;
                auto& batch=batches.emplace_back(Batch{i+1,work,weight?combined/weight:1.,weight?own/weight:0.,
                    rule.value("percent_spoiled",0.),fixed,reset});
                total+=batch.result(1.,life.seconds)*rate;
                incoming+=rate;
                if(!reset)carried+=rate*batch.share*(1-batch.spoiled);
            }
            if(!ready)continue;
            if(incoming<=eps)throw Blocked("missing perishable source",-1,key);
            fcc::freshness::Exposure exposure{life.seconds,r.seconds,r.queued};
            if(incoming-carried<=eps)throw Blocked("unresolved freshness cycle",-1,key);
            // Solve the steady mixture. A recycled fraction inherits its
            // previous arrival age, including transport on every pass.
            double initial=total/incoming;
            initial-=carried*(1.-exposure.arrival(initial,incoming))/(incoming-carried);
            double rate=incoming;
            auto& row=info[key];
            if(r.labRate>0){
                double equivalent=r.labRate*entry;
                double capacity=min(r.margin*r.labRate,life.limit-(life.supply-equivalent));
                double needed=exposure.required(equivalent,initial);
                if(!isfinite(needed))throw Blocked(Conflict::Freshness,"spoils before research",-1,key);
                // Internally assigned supply cannot be multiplied by changing
                // a shipment. The source must actually produce that amount.
                if(!batches.empty()&&needed>r.labRate+eps){
                    Blocked e(Conflict::Freshness,"fresh science production deficit",-1,key);
                    e.requiredRate=needed;e.availableRate=r.labRate;throw e;
                }
                if(needed>capacity+eps){
                    Blocked e(needed>life.limit-(life.supply-equivalent)+eps?"fresh science input limit":"fresh science logistics",-1,key);
                    // No amount of transport optimization can beat zero
                    // travel at the specified inlet freshness.
                    if(!batches.empty()||life.limit-(life.supply-equivalent)>equivalent/entry+eps)
                        e.conflict=Conflict::Freshness;
                    e.requiredRate=needed;e.availableRate=capacity;throw e;
                }
                rate+=needed-equivalent;
                s.researchScale[key]=needed/r.labRate;
                J curve=J::array();
                for(double f:{1.,.75,.5,.25,.1}){
                    double q=exposure.required(equivalent,f);
                    J sample={{"entry",f},{"feasible",q<=capacity+eps}};
                    if(isfinite(q))sample["required_rate"]=q;
                    curve.push_back(move(sample));
                }
                row["research"]={{"equivalent_rate",equivalent},{"required_rate",needed},
                    {"capacity",capacity},{"minimum_entry",exposure.minimum(equivalent,capacity)},
                    {"curve",move(curve)},{"factor",needed/equivalent}};
            }
            double usable=exposure.arrival(initial,rate);
            J production=J::array();
            for(auto& batch:batches){
                double fresh=batch.result(usable,life.seconds);
                if(fresh<=0)throw Blocked(Conflict::Freshness,"spoils during craft",-1,key);
                production.push_back({{"machine",batch.machine},{"craft_seconds",batch.seconds},
                    {"freshness",fresh},{"remaining_seconds",fresh*life.seconds}});
            }
            if(usable<=0)throw Blocked(Conflict::Freshness,"spoils in transit",-1,key);
            delivered[key]=usable;conditional[key]=assumed;
            row.update(J{{"lifetime_seconds",life.seconds},{"result",life.result},{"conditional",assumed},
                {"production",move(production)},{"start",initial},{"arrival",usable},{"remaining_seconds",usable*life.seconds},
                {"travel_seconds",r.seconds},{"waiting_seconds",r.queued/rate},{"queued_items",r.queued},
                {"full_belt_seconds",r.slots/rate},{"direct",r.direct}});
            if(!life.hatch.is_null()){
                row["hatch"]=life.hatch;
                row["hatch"]["minimum_start"]=exposure.minimum(0,rate);
                row["hatch"]["backlog_seconds"]=initial*life.seconds-r.seconds-r.slots/rate;
            }
            pending.erase(key);
        }
        if(before==int(pending.size()))throw Blocked("unresolved freshness cycle",-1,*pending.begin());
    }
    s.freshness=move(info);
}

// A stopped consumer should not fill the whole line. Read the complete
// dedicated output belt, and cap work in transit at lead-time demand plus
// a replenishment batch. Direct insertion already follows downstream demand.
void regulateFreshness(const Problem& p,const FactoryState& s,int first,J& layout){
    if(s.freshness.empty()||p.signalMode=="minimal"||p.signalMode=="none")return;
    auto& entities=layout.at("entities");
    // A hatching item has no waste to extract. Request the next lot only
    // while the free ingredients fall below one craft. Do not combine the
    // reader with catalyst, fuel or other existing control networks.
    for(auto& c:s.circuits)if(c.input&&p.perish.contains(c.key)&&!p.perish.at(c.key).hatch.is_null()){
        for(int id:c.tracks)if(s.tracks[id].mate<0)for(auto& u:s.tracks[id].taps){
            if(u.amount>=0||u.machine<0||u.arm<0)continue;
            auto& m=p.module(u.machine);
            auto& box=entities.at(u.machine);
            auto& inlet=entities.at(first+u.arm-1);
            if(m.draw.contains(c.key)||m.laboratory||m.maturation||!p.hw.circuitReach.contains(m.name)||
               box.contains("control_behavior")||inlet.contains("control_behavior"))continue;
            auto& at=s.machines[u.machine];
            auto& arm=s.assets[u.arm];
            auto d=at.origin*2+m.extent(at.turn)-arm.p*2-Point{1,1};
            if(.5*hypot(double(d.x),double(d.y))>min(p.hw.circuitReach.at(m.name),p.hw.at(arm.name).wire)+eps)continue;
            int target=max(1,int(ceil(-u.amount/at.load-eps)));
            box["control_behavior"]={{"read_contents",true},{"include_in_crafting",false}};
            inlet["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                {"first_signal",{{"type","item"},{"name",c.key},{"quality",p.itemQuality(c.key)}}},
                {"constant",target},{"comparator","<"}}}};
            layout["freshness_wires"].push_back({first+u.arm,1,u.machine+1,1});
            layout["freshness"][c.key]["hatch"]["intakes"].push_back(
                {{"machine",u.machine+1},{"arm",first+u.arm},{"below",target}});
        }
    }
    for(auto& c:s.circuits)if(!c.input&&s.freshness.contains(c.key)&&c.branches.empty()&&!p.retention.contains(c.key)){
        auto& info=layout.at("freshness").at(c.key);
        double rate=0,batch=0;
        map<int,int> readers;
        set<int> producers;
        bool dedicated=true;
        for(int id:c.tracks){
            auto& t=s.tracks[id];
            if(t.mate>=0)dedicated=false;
            for(auto& u:t.taps)if(u.amount>0&&u.machine>=0){
                auto& m=p.module(u.machine);
                rate+=u.amount;
                // The belt sees a completion pulse, not a fractional average
                // productivity bonus. Count each machine once across its arms.
                if(producers.insert(u.machine).second)batch+=m.peakBatch.at(c.key);
                if(m.maturation||m.freshness.empty()||!p.hw.circuitReach.contains(m.name)||
                   entities.at(u.machine).contains("control_behavior")||
                   ranges::count_if(m.pins,[](auto& pin){return pin.amount>0;})!=1)continue;
                auto it=ranges::find_if(c.path,[&](int i){return s.assets[i].p==u.p;});
                if(it==c.path.end())continue;
                auto& reader=s.assets[*it];
                if(reader.kind||reader.branchSide||!p.hw.circuitReach.contains(reader.name)||
                   entities.at(first+*it-1).contains("control_behavior"))continue;
                auto& machine=s.machines[u.machine];
                auto dim=m.extent(machine.turn);
                auto diff=reader.p-machine.origin;
                double reach=min(p.hw.circuitReach.at(reader.name),p.hw.circuitReach.at(m.name));
                if(hypot(diff.x-(dim.x-1)*.5,diff.y-(dim.y-1)*.5)<=reach+eps)readers[u.machine]=*it;
            }
        }
        if(!dedicated)continue;
        int target=max(1,int(ceil(rate*info.at("travel_seconds").get<double>()+batch)));
        for(auto [machine,reader]:readers){
            auto& box=entities.at(machine);
            if(box.contains("control_behavior"))continue;
            entities.at(first+reader-1)["control_behavior"]={{"circuit_read_hand_contents",true},{"circuit_contents_read_mode",2}};
            box["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                {"first_signal",{{"type","item"},{"name",c.key},{"quality",p.itemQuality(c.key)}}},{"constant",target},{"comparator","<"}}}};
            layout["freshness_wires"].push_back({first+reader,2,machine+1,2});
            info["controls"].push_back({{"machine",machine+1},{"reader",first+reader},{"below",target}});
        }
    }
}
}
