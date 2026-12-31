#pragma once
#include "placement/place.hpp"

namespace physical {
// Startup is not a recurring shipment. Charge boxes and the isolated side
// of a check pump have no edge in the steady-state material balance.
// An ordered positive return releases its surplus past its own withdrawal.
// A consumer, another line or a new belt starts a different segment. Equal
// returns, probabilistic returns and general cycles require separate charges.
inline set<pair<int,string>> chargeHeads(const Problem& p,const FactoryState& s){
    set<pair<int,string>> heads;
    for(auto& m:p.modules)for(auto& [key,_]:m.charge)
        for(int i=m.first;i<m.first+m.count;++i)heads.emplace(i,key);
    if(heads.empty())return heads;
    for(auto& c:s.circuits){
        int prior=-1;
        // The final pickup on a buffered return path is always open.
        if(p.retention.contains(c.key)&&!p.retention.at(c.key).deficit){
            set<int> primed;
            for(int id:c.tracks|views::reverse)for(auto& u:s.tracks.at(id).taps|views::reverse)
                if(u.machine>=0&&u.amount<0){
                    auto& m=p.module(u.machine);
                    if(m.sharedCharge.contains(c.key)&&!primed.insert(m.first).second)
                        heads.erase({u.machine,c.key});
                }
            continue;
        }
        for(int id:c.tracks){
            auto& t=s.tracks.at(id);
            if(!t.ordered||t.rate()<=eps){prior=-1;continue;}
            int machine=t.taps.front().machine;
            auto& m=p.module(machine);
            if(m.first==prior&&m.sharedCharge.contains(c.key))heads.erase({machine,c.key});
            prior=m.first;
        }
    }
    for(auto& supplied:s.suppliedByReturn)heads.erase(supplied);
    for(auto& [key,id]:s.seedDestinations){
        int first=p.module(id).first;
        auto match=[&](const auto& h){return h.second==key&&p.module(h.first).first==first;};
        require(ranges::count_if(heads,match)==1&&p.module(id).sharedCharge.contains(key)&&
                !s.suppliedByReturn.contains({id,key}),"unfunded or ambiguous shared charge");
        heads.erase(ranges::find_if(heads,match));
        heads.emplace(id,key);
    }
    return heads;
}

template<class Supply,class Inside>
inline void reviewStartup(const Problem& p,const FactoryState& s,set<int>& used,Supply supply,Inside inside){
    auto pending=chargeHeads(p,s);
    auto use=[&](int id,const string& name,const string& key)->const Asset&{
        auto& a=s.assets.at(id);
        require(a.name==name&&a.net==key&&used.insert(id).second,"invalid or shared startup device");
        if(p.hw.poweredPort(name))supply(a.p,p.hw.side(name));
        return a;
    };
    for(auto& c:s.charges){
        require(pending.erase({c.machine,c.key})==1&&p.module(c.machine).charge.at(c.key)==c.count,
                "invalid initial charge");
        auto& box=use(c.box,p.starterBox(),c.key);
        auto& arm=use(c.arm,s.assets.at(c.arm).name,c.key);
        auto& tag=use(c.indicator,p.requester?p.hw.decider:p.hw.marker,c.key);
        if(p.requester)require(min({p.hw.at(arm.name).wire,p.hw.boxWire,p.hw.controlWire})>=sqrt(1.25),
                                "priming chest circuit wire reach");
        require(p.hw.at(arm.name).filters>0&&arm.stack==1&&arm.pickup(p.hw)==box.p&&
                inside(arm.drop(p.hw),c.machine)&&distance(box.p,tag.p)<=2,"disconnected startup box");
    }
    require(pending.empty(),"missing startup box");
    if(p.requester&&!s.charges.empty()){
        Point source=use(s.provider,p.hw.provider,"").p;
        Point marker=use(s.providerMark,p.hw.marker,"").p;
        require(distance(marker,source)==1&&(source.x==0||source.y==0||
                source.x==s.width-1||source.y==s.height-1),"inaccessible startup provider");
        vector<Point> linked;
        for(int id:s.roboports){
            Point q=use(id,p.hw.hub,"").p;
            require(linked.empty()?hubCovers(p.hw,q,source):ranges::any_of(linked,[&](Point a){
                return hubLink(p.hw,q,a);
            }),"disconnected startup roboport");
            linked.push_back(q);
        }
        map<string,int64_t> materials;
        for(auto& c:s.charges){
            materials[c.key]+=c.count;
            require(ranges::any_of(linked,[&](Point q){
                return hubCovers(p.hw,q,s.assets.at(c.box).p);
            }),"uncovered startup requester");
        }
        int64_t slots=0;
        for(auto& [k,n]:materials){
            if(!p.hw.slotSizes.contains(k))throw Blocked("missing stack size",-1,k);
            slots+=1+(n-1)/p.hw.slotSizes.at(k);
        }
        if(slots>p.hw.providerSlots)throw Blocked(Conflict::Capacity,"storage bank capacity");
    }else require(s.provider<0&&s.providerMark<0&&s.roboports.empty(),"unexpected startup network");
    set<int> fluids;
    for(auto& [key,_]:p.primingFluids){
        require(s.primingCount(key)>0,"missing priming network");
        for(int i=0;i<int(s.circuits.size());++i)if(s.circuits[i].key==key)fluids.insert(i);
    }
    for(auto& c:s.fills){
        require(fluids.erase(c.circuit)==1&&s.circuits[c.circuit].key==c.key,"unknown or duplicate priming inlet");
        auto& port=use(c.port,p.hw.pipe,c.key);
        auto& pump=use(c.pump,p.hw.pump,c.key);
        bool metered=ranges::find(s.tanks,c.tank)!=s.tanks.end();
        auto& tank=metered?s.assets.at(c.tank):use(c.tank,p.hw.tank.name,c.key);
        require(!metered||(used.contains(c.tank)&&tank.net==c.key&&tank.name==p.hw.tank.name),
                "invalid shared startup tank");
        if(p.retention.contains(c.key))
            require(metered&&c.threshold<=p.retention.at(c.key).minimum,"priming threshold above protected stock");
        use(c.marker,p.hw.marker,c.key);
        auto& latch=use(c.indicator,p.hw.decider,c.key);
        auto& vessel=p.hw.tank;
        double wire=hypot(tank.p.x+vessel.size*.5-latch.p.x-.5,tank.p.y+vessel.size*.5-latch.p.y-1.);
        require(wire<=min(vessel.wire,p.hw.controlWire)+eps&&p.hw.pumpWire>=1,"priming circuit wire reach");
        auto it=s.circuits.begin()+c.circuit;
        require(port.p.y==0&&pump.p==port.p+Point{0,1}&&pump.dir==2&&tank.p==port.p+Point{-vessel.socketX(0),3}&&
                c.tap==tank.p+Point{vessel.socketX(8),vessel.size}&&c.threshold==s.primingLevel(p,c.circuit)&&
                it!=s.circuits.end()&&it->fluid&&ranges::any_of(it->path,[&](int id){return s.assets[id].p==c.tap;}),
                "disconnected priming valve");
    }
    require(fluids.empty(),"missing priming valve");
}

inline J emitNetwork(const Problem& p,const FactoryState& s,J& entities,int first){
    if(s.roboports.empty())return nullptr;
    J ports=J::array(),filters=J::array();
    for(int id:s.roboports)ports.push_back(first+id);
    map<string,int> required;
    for(auto& c:s.charges)required[c.key]+=c.count;
    for(auto& [key,n]:required)filters.push_back({{"index",filters.size()+1},{"name",key},
        {"count",n},{"quality",p.itemQuality(key)},{"comparator","="}});
    auto& tag=entities.at(first+s.providerMark-1);
    tag["control_behavior"]["sections"]["sections"]=J::array({J{{"index",1},{"filters",move(filters)}}});
    return {{"provider",s.provider+first},{"marker",s.providerMark+first},
            {"roboports",move(ports)},{"robots",1},{"robot",p.hw.robot}};
}

inline J emitStartup(const Problem& p,const FactoryState& s,J& entities,int first,J& wires){
    J startup=J::array();
    auto mark=[&](int id,J item,int count){
        item.update(J{{"index",1},{"count",count},{"comparator","="}});
        auto& tag=entities.at(first+id-1);
        tag["control_behavior"]["sections"]["sections"]=J::array({J{{"index",1},{"filters",J::array({item})}}});
    };
    auto connect=[&](int a,int x,int b,int y){wires.push_back({a+first,x,b+first,y});};
    const J a={{"type","virtual"},{"name","signal-A"}},b={{"type","virtual"},{"name","signal-B"}};
    const J red={{"red",true},{"green",false}},green={{"red",false},{"green",true}};
    for(auto& c:s.charges){
        auto& arm=entities.at(first+c.arm-1);
        auto& box=entities.at(first+c.box-1);
        J item={{"name",c.key},{"quality",p.itemQuality(c.key)}};
        J filter={{"index",1},{"name",c.key},{"quality",p.itemQuality(c.key)},{"comparator","="}};
        arm["use_filters"]=true;arm["filters"]=J::array({filter});
        if(!p.requester){
            mark(c.indicator,item,c.count);
        }else{
            // A is the number of rising edges of the held item. Hold mode
            // retains a pickup across loss of power. B is present only once
            // the counter exists, so a half-built arm cannot draw early.
            filter["count"]=1;
            box["request_filters"]["sections"]=J::array({J{{"index",1},{"filters",J::array({filter})}}});
            J enable={{"first_signal",a},{"comparator","<"},{"second_signal",b}};
            box["control_behavior"]={{"circuit_condition_enabled",true},{"read_contents",false},{"circuit_condition",enable}};
            arm["control_behavior"]={{"circuit_read_hand_contents",true},{"circuit_hand_read_mode",1},
                {"circuit_enabled",true},{"circuit_condition",enable}};
            J conditions=J::array({
                J{{"first_signal",item},{"first_signal_networks",red},{"comparator",">"},{"constant",0}},
                J{{"first_signal",item},{"first_signal_networks",green},{"comparator","="},{"constant",1},{"compare_type","and"}}});
            J keep=J::array({J{{"signal",a},{"networks",green}},J{{"signal",item},{"networks",red}},
                             J{{"signal",b},{"constant",c.count},{"copy_count_from_input",false}}});
            J bump=keep;bump.push_back({{"signal",a},{"constant",1},{"copy_count_from_input",false}});
            entities.at(first+c.indicator-1)["control_behavior"]["decider_conditions"]={
                {"conditions",conditions},{"outputs",bump},{"else_outputs",keep}};
            connect(c.arm,1,c.indicator,1);connect(c.indicator,2,c.indicator,4);
            connect(c.arm,2,c.indicator,2);connect(c.box,1,c.indicator,3);
        }
        startup.push_back({{"kind","item"},{"material",c.key},{"count",c.count},{"machine",c.machine+1},
            {"arm",first+c.arm},{"box",first+c.box},{"indicator",first+c.indicator},{"mode",p.requester?"request":"manual"}});
    }
    for(auto& c:s.fills){
        J fluid={{"type","fluid"},{"name",p.prototype(c.key)}};
        mark(c.marker,fluid,c.threshold);
        // A latches after the tank crosses the threshold. B enables the
        // pump only after the controller is present and before it latches.
        J conditions=J::array({
            J{{"first_signal",fluid},{"comparator",">"},{"constant",c.threshold-1}},
            J{{"first_signal",a},{"comparator",">"},{"constant",0},{"compare_type","or"}}});
        auto bit=[](const J& signal){return J::array({J{{"signal",signal},{"copy_count_from_input",false},{"constant",1}}});};
        entities.at(first+c.indicator-1)["control_behavior"]["decider_conditions"]={
            {"conditions",conditions},{"outputs",bit(a)},{"else_outputs",bit(b)}};
        auto& pump=entities.at(first+c.pump-1);
        pump["filter"]=c.key;
        pump["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{{"first_signal",b},{"comparator",">"},{"constant",0}}}};
        connect(c.tank,1,c.indicator,1);connect(c.indicator,2,c.indicator,4);connect(c.pump,1,c.indicator,3);
        const auto& loop=p.loops.at(c.key);
        int n=s.primingCount(c.key);
        startup.push_back({{"kind","fluid"},{"material",c.key},{"temperature",p.primingFluids.at(c.key)},
            {"working",1+(loop.working-1)/n},{"margin",loop.lot},{"steps",loop.steps},{"wave",1+(loop.wave-1)/n},
            {"port",first+c.port},{"direction",8},{"pump",first+c.pump},{"tank",first+c.tank},
            {"indicator",first+c.indicator},{"marker",first+c.marker},{"threshold",c.threshold}});
    }
    return startup;
}
}
