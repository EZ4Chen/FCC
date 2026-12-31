#pragma once
#include "routing/sharing.hpp"

namespace physical {
// Each independent counter has its own feedback net. Place the dependency
// graph inside the existing powered footprint, without changing any route.
inline bool installCounter(const Problem& p,FactoryState& s,Board& board,const set<Point>& powered,
                           int actuator,const string& key,int source,double rate,int burst,
                           vector<string> devices,vector<array<int,4>> links){
    if(!(rate>0&&rate<=60)||burst<=0)return false;
    int increment,debit;
    try {tie(increment,debit)=clockRatio(rate);}
    catch(const Blocked&){return false;}
    if(1LL*debit*(1+4LL*burst)+increment>INT_MAX)return false;
    const auto& hw=p.hw;
    if(auto arm=hw.arm(s.assets[actuator].name)){
        if(arm->wire<=0||arm->full)return false;
    }else if(!hw.circuitReach.contains(s.assets[actuator].name))return false;
    RateControl control{key,source,increment,debit,{actuator},move(links)};
    vector<ReservePin> pins{meterPin(p,s,actuator)};
    struct Site {Point a,b;int dir;};
    vector<Site> sites;
    auto body=Footprint(p,s).body;
    auto free=[&](Point q){
        return q.x>=0&&q.y>=0&&q.x<s.width&&q.y<s.height&&!board.wall[board.index(q)]&&
            ranges::none_of(sites,[&](auto& slot){return slot.a==q||slot.b==q;});
    };
    for(auto& name:devices){
        bool single=name==hw.constant;
        double reach=single?hw.constantWire:name==hw.arithmetic?hw.arithmeticWire:hw.controlWire;
        if(name.empty()||reach<=0)return false;
        vector<int> adjacent;
        for(auto [a,i,b,j]:control.links){
            if(a==int(pins.size())&&b<a)adjacent.push_back(b);
            if(b==int(pins.size())&&a<b)adjacent.push_back(a);
        }
        require(!adjacent.empty(),"floating transfer counter");
        optional<Site> best;
        Point chosen{};
        pair<int,int64_t> score{INT_MAX,INT64_MAX};
        auto origin=s.assets[actuator].p;
        auto span=int(ceil(reach))+2;
        auto center=adjacent.front()?sites.at(adjacent.front()-1).a:origin;
        for(int y=max(0,center.y-span);y<=min(s.height-1,center.y+span);++y)
            for(int x=max(0,center.x-span);x<=min(s.width-1,center.x+span);++x){
                Point a{x,y};
                if(!free(a))continue;
                for(int d=0;d<(single?1:2);++d){
                    Point b=single?a:secondCell(a,d);
                    if(!free(b)||(!single&&!powered.contains(a)&&!powered.contains(b)))continue;
                    Point c=a+b+Point{1,1};
                    ReservePin pin{c,reach};
                    if(!ranges::all_of(adjacent,[&](int i){return pin.reaches(pins[i]);}))continue;
                    int64_t cost=length2(c,origin*2+Point{1,1});
                    for(int i:adjacent)cost+=length2(c,i?sites[i-1].a*2+Point{1,1}:origin*2+Point{1,1});
                    auto box=body;box.include(a,1);box.include(b,1);
                    if(box.area()>p.maxArea)continue;
                    auto placement=pair{box.area(),cost};
                    if(placement<score){best=Site{a,b,d};chosen=c;score=placement;}
                }
            }
        if(!best)return false;
        sites.push_back(*best);
        body.include(best->a,1);body.include(best->b,1);
        pins.push_back({chosen,reach});
    }
    for(size_t i=0;i<sites.size();++i){
        auto [a,b,d]=sites[i];
        board.claim(a);
        if(a!=b)board.claim(b);
        control.nodes.push_back(s.add(a,devices[i],d));
    }
    s.transferLimits.push_back(move(control));
    return true;
}

inline void limitTransfers(const Problem& p,FactoryState& s,Board& board,auto preparePower){
    if((p.signalMode!="auto"&&p.signalMode!="strong")||p.inventory)return;
    auto& hw=p.hw;
    if(hw.controlWire<=0||hw.arithmeticWire<=0||hw.constantWire<=0)return;
    optional<set<Point>> available;
    auto powerSites=[&]() -> const set<Point>& {
        if(!available){
            preparePower();
            available=controlSpace(p,s,board);
        }
        return *available;
    };
    auto freePin=[&](int id){
        return ranges::none_of(s.meterWires,[&](auto& w){return w[0]==id||w[2]==id;});
    };
    // The terminal carries only the net order. A proportional permission
    // on an upstream arm cannot reserve anything when its receiver stalls.
    for(auto& c:s.circuits){
        if(c.fluid||c.through||c.output<=0||c.input>0||c.path.empty()||p.retention.contains(c.key)||
           p.perish.contains(c.key)||!ranges::any_of(c.tracks,[&](int t){
               return ranges::any_of(s.tracks[t].taps,[](auto& u){return u.machine>=0&&u.amount<0;});
           }))continue;
        auto it=ranges::find_if(c.path,[&](int i){return s.assets[i].p==c.boundary;});
        if(it==c.path.end())continue;
        int id=*it;
        if(s.assets[id].kind||s.assets[id].branchSide||!freePin(id)||!hw.circuitReach.contains(s.assets[id].name))continue;
        if(ranges::any_of(c.tracks,[&](int t){return ranges::any_of(s.tracks[t].taps,[&](auto& u){return u.p==c.boundary;});}))continue;
        if(c.output+eps>=hw.capacity(c.key,c.tier))continue;
        // With no spare production a second clock in series can only
        // suppress recovery after a missed pickup. Leave the existing
        // proportional withdrawal controller in charge of that split.
        bool spare=false;
        for(int t:c.tracks)for(auto& u:s.tracks[t].taps)if(u.machine>=0&&u.amount>0){
            auto& machine=s.machines[u.machine];
            if(!s.paced(u.machine)&&machine.capacity(p.module(u.machine))>machine.load+eps)spare=true;
        }
        if(!spare&&ranges::any_of(s.meters,[&](auto& m){return m.share.key==c.key;}))continue;
        installCounter(p,s,board,powerSites(),id,c.key,-1,c.output,2*hw.layers(c.key),
            {hw.arithmetic,hw.decider,hw.constant},
            {{0,1,1,1},{1,3,2,1},{2,3,2,1},{2,4,0,2},{3,2,2,2}});
    }
    // Project the group's load constraint onto each machine. Only regulate a
    // unique spill if a mandatory direct cycle can lose more than the largest
    // feasible surplus. This is a risk witness, never an infeasibility cut.
    if(s.direct.empty())return;
    using Stock=pair<int,string>;
    map<Stock,set<int>> receivers,inputs;
    map<Stock,vector<const Tap*>> spills;
    for(auto& hand:s.direct){
        auto& f=hand.flow;
        receivers[{f.from,f.key}].insert(f.to);
        inputs[{f.to,f.key}].insert(f.from);
    }
    for(auto& t:s.tracks)for(auto& u:t.taps)if(u.machine>=0){
        if(u.amount<0)inputs[{u.machine,t.key}].insert(-1);
        if(u.amount>0)spills[{u.machine,t.key}].push_back(&u);
    }
    auto capacity=[&](int i){return s.machines[i].capacity(p.module(i));};
    auto demand=[&](int j,const string& key){
        double units=0;
        for(auto& pin:p.module(j).pins)if(pin.key==key&&pin.amount<0)units-=pin.amount;
        return units;
    };
    // A sibling feeding only direct receivers cannot dispose of more
    // than those receivers can consume. Count a receiver once, even
    // with parallel hands. The resulting slack is an outer bound.
    map<pair<int,string>,double> slack;
    auto spare=[&](const Module& m,const string& key,double batch){
        auto [it,fresh]=slack.try_emplace({m.first,key},-batch*m.crafts);
        if(fresh)for(int k=m.first;k<m.first+m.count;++k){
            double cap=batch*capacity(k);
            auto direct=receivers.find({k,key});
            if(direct!=receivers.end()&&!spills.contains({k,key})){
                double use=0;
                for(int j:direct->second)use+=demand(j,key)*min(capacity(j),p.module(j).crafts);
                cap=min(cap,use);
            }
            it->second+=cap;
        }
        return it->second;
    };
    for(auto& [stock,targets]:receivers){
        auto& [i,key]=stock;
        auto& m=p.module(i);
        if(!spills.contains(stock)||spills.at(stock).size()!=1||p.perish.contains(key)||p.retention.contains(key)||
           m.bonus||m.filtered.contains(key)||m.stochastic.contains(key)||m.grades.contains(key)||
           ranges::count_if(m.pins,[](auto& pin){return pin.amount>0;})!=1)continue;
        auto& tap=*spills.at(stock).front();
        int id=tap.arm;
        if(id<0||tap.chest>=0||tap.buffer>=0||!freePin(id)||!hw.arm(s.assets[id].name))continue;
        auto& a=s.assets[id];
        double batch=0;
        for(auto& pin:m.pins)if(pin.key==key&&pin.amount>0)batch=pin.amount;
        if(batch<=0||batch!=floor(batch))continue;
        double high=batch*min(capacity(i),m.crafts),rate=batch*s.machines[i].load,frequency=0;
        double low=batch*capacity(i)-spare(m,key,batch);
        bool exclusive=true;
        for(int j:targets){
            auto& dest=p.module(j);
            double units=demand(j,key);
            if(inputs.at({j,key}).size()!=1||units<=0||units!=floor(units)){exclusive=false;break;}
            double forced=dest.crafts;
            for(int k=dest.first;k<dest.first+dest.count;++k)if(k!=j)forced-=capacity(k);
            frequency=max(frequency,forced);
            high-=units*max(0.,forced);
            low-=units*min(capacity(j),dest.crafts);
            rate-=units*s.machines[j].load;
        }
        int hand=a.handSize(hw,key);
        double pressure=min(batch,double(hand))*min({frequency,capacity(i),a.stroke.swings(hw.at(a.name))});
        // A single static assignment within a nontrivial feasible interval
        // does not authorize freezing the split across interchangeable sources.
        if(!exclusive||rate<=eps||abs(rate-tap.amount)>eps||pressure<=high+eps||
           abs(low-rate)>eps||abs(high-rate)>eps)continue;
        installCounter(p,s,board,powerSites(),id,key,i,rate,hand,
            {hw.arithmetic,hw.decider,hw.arithmetic,hw.decider,hw.decider,hw.constant},
            {{0,1,1,1},{0,1,2,1},{5,3,0,1},{1,4,2,2},{2,3,3,1},{3,3,4,1},{4,3,4,1},{4,1,5,1},{6,2,4,2},{6,2,5,2}});
    }
}

inline void reviewTransfers(const Problem& p,const FactoryState& s,set<int>& used){
    for(auto& v:s.transferLimits){
        for(size_t i=1;i<v.nodes.size();++i){
            int id=v.nodes[i];
            auto& a=s.assets.at(id);
            require(used.insert(id).second,"shared transfer counter");
            if(a.name!=p.hw.constant)require(ranges::any_of(s.assets,[&](const Asset& e){
                auto pole=p.hw.pole(e.name);
                return pole&&(covers(a.p,e.p,*pole)||covers(secondCell(a.p,a.dir),e.p,*pole));
            }),"unpowered transfer counter");
        }
        for(auto [i,k,j,l]:v.links)require(meterPin(p,s,v.nodes.at(i)).reaches(meterPin(p,s,v.nodes.at(j))),
                                              "transfer counter wire span");
    }
}
inline void emitTransfers(const Problem& p,const FactoryState& s,int first,J& layout){
    for(auto& v:s.transferLimits){
        auto id=[&](int n){return v.nodes.at(n)+first;};
        auto control=[&](int n)->J&{
            auto& e=layout.at("entities").at(id(n)-1);
            require(!e.contains("control_behavior"),"transfer control conflict");
            return e["control_behavior"];
        };
        J z={{"type","virtual"},{"name","signal-Z"}};
        J item={{"type","item"},{"name",v.key},{"quality",p.itemQuality(v.key)}};
        J pulse=z;
        pulse.update({{"index",1},{"quality","normal"},{"comparator","="},{"count",v.increment}});
        J section={{"index",1},{"filters",J::array({pulse})}};
        control(int(v.nodes.size())-1)["sections"]["sections"]=J::array({section});
        auto multiply=[&](int n,int factor,const J& out){
            control(n)["arithmetic_conditions"]={{"first_signal",item},{"operation","*"},
                {"second_constant",factor},{"output_signal",out}};
        };
        auto decide=[&](int n,const J& in,const char* op,int threshold,const J& out){
            control(n)["decider_conditions"]={{"conditions",J::array({J{{"first_signal",in},{"comparator",op},{"constant",threshold}}})},
                {"outputs",J::array({out})}};
        };
        auto clamp=[&](int n){
            decide(n,z,"<",v.debit,J{{"signal",z},{"copy_count_from_input",true}});
            layout.at("entities").at(id(n)-1)["control_behavior"]["decider_conditions"]["else_outputs"]=
                J::array({J{{"signal",z},{"copy_count_from_input",false},{"constant",v.debit}}});
        };
        J row={{"item",v.key},{"actuator",id(0)},{"increment",v.increment},{"debit",v.debit}};
        if(v.source>=0){
            J g={{"type","virtual"},{"name","signal-G"}};
            control(0)={{"circuit_enabled",true},{"circuit_read_hand_contents",true},{"circuit_hand_read_mode",1},
                        {"circuit_condition",{{"first_signal",item},{"comparator",">"},{"second_signal",g}}}};
            multiply(1,-1,item);
            decide(2,item,">",0,J{{"signal",item},{"copy_count_from_input",true}});
            multiply(3,-v.debit,z);
            clamp(4);
            decide(5,z,">",0,J{{"signal",g},{"copy_count_from_input",false},{"constant",-1}});
            row.update({{"source",v.source+1},{"previous",id(1)},{"pickup",id(2)},{"cost",id(3)},
                        {"balance",id(4)},{"gate",id(5)},{"clock",id(6)}});
        }else{
            control(0)={{"circuit_enabled",true},{"circuit_read_hand_contents",true},{"circuit_contents_read_mode",0},
                        {"circuit_condition",{{"first_signal",z},{"comparator",">"},{"constant",0}}}};
            multiply(1,-v.debit,z);
            clamp(2);
            row.update({{"cost",id(1)},{"balance",id(2)},{"clock",id(3)}});
        }
        for(auto [i,k,j,l]:v.links)layout["feed_wires"].push_back({id(i),k,id(j),l});
        layout["transfer_limits"].push_back(move(row));
    }
}
}
