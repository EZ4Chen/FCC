#include "assessment/natural.hpp"
#include <numbers>
#include <tuple>
#include <numeric>

namespace fcc::assessment {
namespace {
// A finite, deterministic contact model, conditional on free output, full
// power and the specified inlet clocks. Positions are in 1/256 tiles. No
// measured game trace is a parameter of this model.
constexpr int tile=256, pitch=tile/4, never=1000000000;
constexpr double turn=2*numbers::pi;
void expect(bool ok,const char* why){if(!ok)throw invalid_argument(why);}
int ticks(double x){
    expect(isfinite(x)&&x>=0&&x<never/4,"time domain");
    return int(ceil(x-1.e-9));
}
struct Point {int x=0,y=0;};
Point at(const J& e){
    auto& v=e.at("position");
    return {int(round(tile*v.at("x").get<double>())),int(round(tile*v.at("y").get<double>()))};
}
struct Part {int pos,claim=-1;};
struct Lane {
    string key;
    int speed=0,end=0,side=0,spacing=0,batch=1,left=0,due=0,phase=0,number=1;
    double period=0;
    vector<Part> parts;
    // The immobilised prefix is derived from positions. Removing an item
    // releases only that slot and its successors.
    int packed=0;
    bool ready()const{return parts.empty()||parts.back().pos>=pitch;}
    // A held-up item stays at the source. No stockpile of missed batches.
    bool feed(int now){
        if(now<due||!ready())return false;
        parts.push_back({0});
        if(--left>0)due=now+spacing;
        else if(period==floor(period)){
            left=batch;due=now+int(period)-(batch-1)*spacing;
        }else{
            left=batch;
            due=max(now+spacing,phase+ticks(++number*period));
            if(due==now+spacing&&phase+ticks(number*period)<due){
                phase=now;number=1;due=now+ticks(period);
            }
        }
        return true;
    }
    void advance(int dt){
        int front=end-packed*pitch;
        for(int i=packed;i<int(parts.size());++i){
            auto& p=parts[i];
            p.pos=int(min<int64_t>(front,p.pos+int64_t(dt)*speed));
            if(i==packed&&p.pos==front)++packed;
            front=p.pos-pitch;
        }
    }
};
struct Bin {
    int lot,trigger,capacity,stock=0,booked=0;
    int request(int hand)const{
        if(stock+booked>=trigger)return 0;
        return min(hand,capacity-stock-booked);
    }
};
struct Machine {
    int id=0,cycle=0,finish=never;
    map<string,Bin> bins;
    void start(int now){
        if(finish!=never)return;
        for(auto& [_,b]:bins)if(b.stock<b.lot)return;
        for(auto& [_,b]:bins)b.stock-=b.lot;
        finish=now+cycle;
    }
};
struct Contact {
    int lane,center;
    Point origin,along;
    Point point(int x,int side)const{
        // Straight belt lane offset; the game uses a fixed point lattice.
        int across=side*tile/4; // geometric approximation
        return {origin.x+along.x*x-along.y*across,origin.y+along.y*x+along.x*across};
    }
};
enum Phase { Empty,Tracking,Collecting,Delivering,Returning };
struct Hand {
    int id=0,machine=0,limit=0;
    bool full=false,chase=false;
    double rotation=0,extension=0;
    Point home,drop,pose;
    vector<Contact> contacts;
    Phase state=Empty;
    int lane=-1,held=0,goal=0,due=never;
    int motion(Point a,Point b)const{
        double d=abs(remainder(atan2(double(b.y),b.x)-atan2(double(a.y),a.x),turn));
        double dr=abs(hypot(a.x,a.y)-hypot(b.x,b.y));
        return ticks(max(d/(turn*rotation),dr/(tile*extension)));
    }
};
struct Event {int tick,id,lane,count,prior;}; // lane < 0 for a craft
struct Cell {
    vector<Machine> machines;
    vector<Hand> hands;
    vector<Lane> lanes;
    vector<Event> log;
    int now=0,period=0,skipped=0;
    int64_t ambiguous=0;
    size_t work=0;
    bool periodic=true;
    using Key=vector<int>;
    // Relative timers, not a digest or an observed sequence. Constants,
    // geometry and contact ordering are immutable inside one cell.
    Key state()const{
        Key k;
        auto time=[&](int x){return x==never?never:max(0,x-now);};
        for(auto& l:lanes){
            k.insert(k.end(),{time(l.due),l.left,int(l.parts.size())});
            for(auto& item:l.parts)k.insert(k.end(),{item.pos,item.claim});
        }
        for(auto& h:hands)
            k.insert(k.end(),{int(h.state),h.lane,h.held,h.goal,time(h.due),h.pose.x,h.pose.y});
        for(auto& m:machines){
            k.push_back(time(m.finish));
            for(auto& [_,b]:m.bins)k.insert(k.end(),{b.stock,b.booked});
        }
        return k;
    }
    void service(Hand& h){
        auto& m=machines[h.machine];
        if(h.state==Returning){
            h.state=Empty;h.due=never;h.pose=h.home;return;
        }
        auto& l=lanes[h.lane];auto& b=m.bins.at(l.key);
        if(h.state==Delivering){
            log.push_back({now,h.id,h.lane,0,h.held});
            b.booked-=h.goal;b.stock+=h.held;
            expect(b.booked>=0&&b.stock+b.booked<=b.capacity,"inventory conservation");
            h.due=now+max(1,h.motion(h.drop,h.home));
            h.held=h.goal=0;h.lane=-1;h.pose=h.drop;h.state=Returning;
            return;
        }
        auto it=ranges::find(l.parts,h.id,&Part::claim);
        expect(it!=l.parts.end(),"contact reservation");
        auto& c=*ranges::find(h.contacts,h.lane,&Contact::lane);
        if(it->pos>=c.center+tile/2){
            it->claim=-1;h.due=never;
            if(!h.held){b.booked-=h.goal;h.goal=0;h.lane=-1;h.state=Empty;}
            else h.state=Collecting;
            return;
        }
        h.pose=c.point(it->pos-c.center,l.side);
        log.push_back({now,h.id,h.lane,h.held+1,h.held});
        l.packed=min(l.packed,int(it-l.parts.begin()));
        l.parts.erase(it);++h.held;h.due=never;h.state=Collecting;
    }
    // Enumerate actual local intercept opportunities. Scan only the finite
    // passage across this one tile, never the intervening factory ticks.
    void choose(Hand& h,int& wake,int order,size_t budget){
        if(h.state!=Empty&&h.state!=Collecting)return;
        auto& m=machines[h.machine];
        using Rank=tuple<double,int,int,int>;
        optional<Rank> best;
        int lane=-1,index=-1,goal=0,delay=0,choices=0;
        int arriving=never;
        if(h.state==Empty||h.held<h.goal)for(auto& c:h.contacts){
            auto& l=lanes[c.lane];
            if(h.held&&l.key!=lanes[h.lane].key)continue;
            auto& b=m.bins.at(l.key);
            int q=h.held?h.goal:b.request(h.limit);
            if(!q||(h.full&&q<h.limit))continue;
            int wall=l.end,low=c.center-tile/2,high=c.center+tile/2;
            bool possible=false;
            for(int j=0;j<int(l.parts.size());++j,wall-=pitch){
                expect(++work<=budget,"work limit");
                auto& part=l.parts[j];
                if(part.pos>=high||part.claim>=0)continue;
                if(part.pos<low){
                    if(wall>=low)arriving=min(arriving,ticks(double(low-part.pos)/l.speed));
                    break;
                }
                int span=ticks(double(tile)/l.speed);
                int limit=max(span,h.motion(h.home,h.drop));
                expect(limit<=1024,"local motion horizon");
                for(int t=1;t<=limit;++t){
                    ++work;
                    int pos=min(wall,part.pos+t*l.speed);
                    if(pos>=high)break;
                    Point target=h.chase?c.point(pos-c.center,l.side):h.home;
                    if(!h.chase&&abs(pos-c.center)>pitch/2)continue;
                    if(h.motion(h.pose,target)>t)continue;
                    // Least remaining batches first, then earliest intercept.
                    // Other admissible arbitration scenarios can be replayed
                    // without changing geometry or the accepted design.
                    double priority=order?double(order*l.side):double(b.stock+b.booked)/b.lot;
                    Rank rank{priority,t,l.side,j};
                    if(!best||rank<*best){best=rank;lane=c.lane;index=j;delay=t;goal=q;}
                    possible=true;break;
                }
            }
            choices+=possible;
        }
        if(choices>1)++ambiguous;
        if(best){
            if(!h.held)m.bins.at(lanes[lane].key).booked+=goal;
            h.goal=goal;h.lane=lane;h.state=Tracking;
            lanes[lane].parts[index].claim=h.id;h.due=now+delay;
        }else if(h.held){
            // Non-forced hands may collect later arrivals. The lookahead
            // is a motion estimate, not a game-defined timeout.
            if(h.held<h.goal&&(h.full||arriving<=h.motion(h.pose,h.drop))){
                if(arriving<never)wake=min(wake,now+arriving);
            }else{
                h.state=Delivering;
                h.due=now+max(1,h.motion(h.pose,h.drop));
            }
        }else if(arriving<never)wake=min(wake,now+arriving);
    }
    void run(int end,int order,bool reuse,size_t budget){
        struct Mark {int at;size_t events;int64_t ties;};
        map<Key,Mark> seen;
        size_t words=0;
        while(now<=end){
            work+=machines.size()+hands.size();
            for(auto& l:lanes)work+=1+l.parts.size()-l.packed;
            expect(work<=budget&&log.size()<=100000,"work limit");
            for(auto& h:hands)if(h.due==now)service(h);
            for(auto& m:machines){
                if(m.finish==now){
                    log.push_back({now,m.id,-1,0,0});m.finish=never;
                }
                m.start(now);
            }
            int next=never;
            bool feed=false;
            for(auto& l:lanes){
                feed|=l.feed(now);
                if(l.due>now)next=min(next,l.due);
                else if(!l.ready()&&l.end>=int(l.parts.size())*pitch)
                    next=min(next,now+ticks(double(pitch-l.parts.back().pos)/l.speed));
            }
            for(auto& m:machines)next=min(next,m.finish);
            for(auto& h:hands){choose(h,next,order,budget);next=min(next,h.due);}
            expect(work<=budget,"work limit");
            if(next>end)break;
            expect(next>now,"calendar");
            if(feed&&reuse&&periodic&&!period&&words<256*1024){
                auto key=state();
                // Include the next wake even if it is a contact entry.
                key.push_back(next-now);
                words+=key.size();
                auto [it,fresh]=seen.emplace(move(key),Mark{now,log.size(),ambiguous});
                if(!fresh){
                    auto mark=it->second;
                    period=now-mark.at;
                    int n=(end-now)/period;
                    if(n>0){
                        size_t stop=log.size();
                        expect(stop+n*(stop-mark.events)<=100000,"trace limit");
                        for(int j=1;j<=n;++j)for(size_t i=mark.events;i<stop;++i){
                            auto copy=log[i];copy.tick+=j*period;log.push_back(copy);
                        }
                        skipped=n*period;
                        ambiguous+=n*(ambiguous-mark.ties);
                        auto shift=[&](int& x){if(x!=never)x+=skipped;};
                        for(auto& h:hands)shift(h.due);
                        for(auto& m:machines)shift(m.finish);
                        for(auto& l:lanes)shift(l.due);
                        next+=skipped;now+=skipped;
                    }
                }
            }
            if(next>end)break;
            for(auto& l:lanes)l.advance(next-now);
            now=next;
        }
    }
};

struct Network {
    const J& layout;
    const J& ir;
    const J& items;
    vector<Machine> machines;
    vector<Hand> hands;
    vector<Lane> lanes;
    map<int,int> arms;
    map<string,int> connected;
    const J& entity(int id)const{return layout.at("entities").at(id-1);}
    const J& device(int id)const{
        auto& e=entity(id);
        auto& v=items.at(str(e.at("name")));
        if(e.value("quality","normal")!="normal")return v.at("qualities").at(str(e.at("quality")));
        return v;
    }
    void addMachine(int id,const J& module){
        expect(module.contains("refill"),"missing refill attributes");
        expect(!module.contains("burner")&&!module.contains("stochastic"),"unsupported machine");
        auto& r=module.at("refill");
        double rate=layout.at("installed_crafts").at(id-1);
        expect(rate>0,"missing installed rate");
        Machine m{id,ticks(60./rate)};
        int low=r.at("minimum"),high=r.at("maximum");
        expect(low>0&&high>=low&&high<65536,"overload range");
        int factor=r.at("multiplier");
        if(!factor)factor=clamp(ticks(r.at("factor").get<double>()*rate),low,high);
        expect(factor>0&&factor<65536,"overload range");
        expect(module.contains("input_inventory"),"missing measured input inventory");
        const auto& inventory=module.at("input_inventory");
        set<string> owners;
        for(auto& port:module.at("ports"))if(port.at("side")=="in"){
            string key=str(port.at("net"));
            double lot=port.at("amount");
            expect(lot>=1&&lot==floor(lot)&&lot*(factor+1)<1.e8,"nonintegral input");
            // Estimated reorder level in recipe lots. Crossing this level
            // does not truncate a swing already admitted. The actual slot
            // is an independent limit, not the reorder trigger.
            auto& net=ir.at("nets").at(key);
            auto name=net.value("prototype",key);
            expect(owners.insert(name).second&&inventory.at("items").contains(name),
                   "unresolved input allocation");
            auto limit=inventory.at("items").at(name).get<int64_t>();
            expect(limit>=lot&&limit<1.e9,"invalid measured input capacity");
            int trigger=int(lot)*(factor+(r.at("extra").get<bool>()?1:0));
            m.bins.emplace(key,Bin{int(lot),trigger,int(limit)});
        }
        expect(inventory.at("slots").get<int>()>=int(m.bins.size()),"unresolved shared input slots");
        machines.push_back(move(m));
    }
    void addContact(int arm,int machine,int lane,int belt,int center){
        auto& e=entity(arm);
        auto& raw=items.at(str(e.at("name")));
        auto& hw=device(arm);
        auto& m=machines.at(machine-1);
        expect(m.bins.contains(lanes[lane].key)&&!e.contains("pickup_position")&&
               !e.contains("drop_position")&&!e.contains("control_behavior"),"adjustable or controlled hand");
        auto [it,fresh]=arms.emplace(arm,int(hands.size()));
        auto source=at(entity(belt)),origin=at(e);
        Point home{source.x-origin.x,source.y-origin.y};
        if(fresh){
            Hand h;h.id=arm;h.machine=machine-1;
            h.home=h.pose=home;
            double ratio=abs(raw.at("drop").at(1).get<double>()/raw.at("pickup").at(1).get<double>());
            h.drop={int(round(-home.x*ratio)),int(round(-home.y*ratio))};
            h.rotation=hw.at("rotation");h.extension=hw.at("extension");
            expect(raw.contains("chase"),"missing tracking attributes");
            h.chase=raw.at("chase");h.full=raw.at("full");
            h.limit=e.value("override_stack_size",raw.at("hand").get<int>());
            expect(h.rotation>0&&h.extension>0&&h.limit>0&&h.limit<=65536,"invalid motion");
            hands.push_back(move(h));
        }
        auto& h=hands.at(it->second);
        expect(h.machine==machine-1&&h.home.x==home.x&&h.home.y==home.y,"inconsistent physical contact");
        static constexpr Point axis[]={{0,-1},{1,0},{0,1},{-1,0}};
        int dir=entity(belt).value("direction",0);
        expect(dir>=0&&dir<16&&dir%4==0,"belt direction");
        h.contacts.push_back({lane,center,home,axis[dir/4]});
        ++connected[to_string(machine)+"/"+lanes[lane].key];
    }
    void addLane(const J& port,const J& path,const J& scenario,int side){
        int head=stoi(str(port.at("entity_id")));
        Lane l;l.key=str(port.at("item"));l.side=side;
        bool dedicated=!port.contains("lane");
        double capacity=port.at("rate"),rate=port.at("required_rate");
        if(dedicated){
            // One inlet, two sides. A saturated external loader is an
            // explicit experiment condition, never an extra planned supply.
            capacity/=2;
            rate=scenario.value("full_loaders",false)?capacity:rate/2;
        }
        double velocity=capacity*pitch/60;
        expect(rate>0&&capacity>=rate-1.e-8&&velocity>=1&&velocity<=pitch&&
               abs(round(velocity)-velocity)<1.e-7,"belt lattice");
        l.speed=int(round(velocity));l.spacing=ticks(60/capacity);
        if(!dedicated&&scenario.contains("inputs")){
            auto& spec=scenario.at("inputs");
            auto k=to_string(head)+"/"+str(port.at("lane"));
            if(spec.contains(k)){
                l.batch=spec.at(k).value("batch",1);l.phase=spec.at(k).value("phase",0);
            }
        }
        expect(l.batch>=1&&l.batch<=256&&l.phase>=0&&l.phase<=432000,"inlet clock");
        l.period=60.*l.batch/rate;
        expect(l.period+1.e-8>=l.spacing*l.batch,"overlapping bursts");
        l.left=l.batch;l.due=l.phase+ticks(l.period);
        // Include the upstream emitter tile. Between contacts the stream
        // advances in one jump, including the hidden underground distance.
        map<int,int> centers;
        int x=(dedicated&&scenario.value("full_loaders",false)?2:1)*tile+tile/2,prev=-1;
        for(int id:path.at("assets")){
            auto& e=entity(id);
            auto& hw=device(id);
            expect((hw.at("kind")=="belt"||hw.at("kind")=="tunnel")&&
                   abs(hw.at("speed").get<double>()-2*capacity)<1.e-7,"nonuniform or branching passage");
            if(prev>=0){
                auto a=at(entity(prev)),b=at(e);
                int length=abs(a.x-b.x)+abs(a.y-b.y);
                int bend=(e.value("direction",0)-entity(prev).value("direction",0)+16)%16;
                expect(length>=tile&&length<=tile*65536&&bend!=8,"nonserial belt");
                if(bend)length-=((bend==4)==(l.side>0))?tile/2:0;
                expect(x<never/2-length,"passage length");
                x+=length;
            }else expect(head==id,"inlet direction");
            centers.emplace(id,x);prev=id;
        }
        l.end=x+tile/2-1;
        int index=int(lanes.size());
        lanes.push_back(move(l));
        for(auto& t:path.at("taps")){
            expect(t.at(3)<0&&t.at(0)>0&&t.at(2)>0,"internal deposit");
            addContact(t.at(2),t.at(0),index,t.at(1),centers.at(t.at(1)));
        }
    }
    Network(const J& layout,const J& opts):layout(layout),ir(layout.at("ir")),items(ir.at("hardware").at("items")){
        expect(layout.at("machines").size()<=4096,"diagnostic size");
        for(auto& edge:layout.at("shipments"))
            expect(edge.at(1)==0||edge.at(2)==0,"internal production dependency");
        expect(layout.at("quota_wires").empty()&&layout.at("reserves").empty()&&
               layout.at("startup").empty()&&!layout.contains("feed_shares")&&!layout.contains("freshness")&&
               !layout.contains("sorting")&&layout.at("retention").empty(),"nonlocal dynamics");
        map<string,const J*> ops;
        for(auto& m:ir.at("modules"))ops.emplace(str(m.at("id")),&m);
        for(auto& m:layout.at("machines"))
            addMachine(int(machines.size())+1,*ops.at(str(m.at(0))));
        map<pair<int,string>,const J*> paths;
        for(auto& a:layout.at("paths"))if(!a.at("assets").empty())
            paths.emplace(make_pair(a.at("assets").front().get<int>(),str(a.at("key"))),&a);
        for(auto& port:layout.at("ports"))if(port.at("role")=="input"){
            expect(port.at("rate")==port.at("capacity"),"stacked feed");
            auto path=paths.find({stoi(str(port.at("entity_id"))),str(port.at("item"))});
            expect(path!=paths.end()&&!path->second->contains("branches"),"unresolved passage");
            if(port.contains("lane")){
                expect(port.at("lane")=="left"||port.at("lane")=="right","invalid lane");
                addLane(port,*path->second,opts,port.at("lane")=="left"?-1:1);
            }else for(int side:{-1,1})addLane(port,*path->second,opts,side);
        }
        for(auto& m:machines)for(auto& [key,b]:m.bins)
            expect(connected.contains(to_string(m.id)+"/"+key),"missing contact");
        expect(!lanes.empty()&&!hands.empty(),"no external contact");
    }
    vector<Cell> split(){
        // Split only at independent boundaries. Arms, inventories and both
        // contacts of the same hand belong to the same dependency component.
        vector<int> parent(lanes.size()+machines.size());
        iota(parent.begin(),parent.end(),0);
        auto root=[&](int i){while(parent[i]!=i)i=parent[i]=parent[parent[i]];return i;};
        int offset=int(lanes.size());
        for(auto& h:hands)for(auto& c:h.contacts)parent[root(c.lane)]=root(h.machine+offset);
        vector<Cell> cells;
        map<int,int> ids;
        auto cell=[&](int i)->Cell&{
            auto [it,fresh]=ids.emplace(root(i),int(ids.size()));
            if(fresh)cells.emplace_back();
            return cells.at(it->second);
        };
        vector<int> remap(parent.size());
        for(int i=0;i<offset;++i){
            auto& g=cell(i);remap[i]=int(g.lanes.size());
            g.periodic&=lanes[i].period==floor(lanes[i].period);
            g.lanes.push_back(lanes[i]);
        }
        for(int i=0;i<int(machines.size());++i){
            auto& g=cell(offset+i);remap[offset+i]=int(g.machines.size());
            g.machines.push_back(machines[i]);
        }
        for(auto h:hands){
            auto& g=cell(offset+h.machine);h.machine=remap[offset+h.machine];
            for(auto& c:h.contacts)c.lane=remap[c.lane];
            g.hands.push_back(move(h));
        }
        return cells;
    }
};
J simulate(const vector<Cell>& cells,int end,int order,bool reuse,bool trace){
    J out={{"ticks",end},{"cycles",J::array()},{"changes",J::array()},{"crafts",J::array()}};
    map<string,int> finished;
    size_t work=0;
    int64_t ties=0;
    size_t events=0;
    for(auto cell:cells){
        cell.run(end,order,reuse,4000000-work);
        work+=cell.work;ties+=cell.ambiguous;
        events+=cell.log.size();
        expect(events<=200000,"trace limit");
        out["cycles"].push_back({{"period",cell.period},{"skipped",cell.skipped}});
        for(auto& m:cell.machines)finished[to_string(m.id)]=0;
        for(auto& e:cell.log){
            if(e.lane<0){
                int n=++finished[to_string(e.id)];
                if(trace)out["crafts"].push_back({e.tick,e.id,n});
            }else if(trace)out["changes"].push_back({e.tick,e.id,cell.lanes[e.lane].key,e.count,e.prior});
        }
    }
    out["events"]=events;out["work"]=work;out["choices"]=ties;out["finished"]=finished;
    if(!trace){out.erase("changes");out.erase("crafts");}
    else for(auto k:{"changes","crafts"})std::sort(out[k].begin(),out[k].end(),[](const J& a,const J& b){
        return tie(a.at(0),a.at(1))<tie(b.at(0),b.at(1));
    });
    return out;
}
}
J natural(const J& layout,const J& scenario,bool trace){
    try{
        int end=scenario.value("ticks",3600);
        expect(end>0&&end<=432000,"horizon");
        auto cells=Network(layout,scenario).split();
        bool reuse=scenario.value("reuse",true);
        auto out=simulate(cells,end,0,reuse,trace);
        out["status"]="estimate";
        out["full_loaders"]=scenario.value("full_loaders",false);
        for(auto& c:cells)for(auto& m:c.machines)for(auto& [key,b]:m.bins)
            out["inventory"][to_string(m.id)][key]={{"capacity",b.capacity},{"lot",b.lot},{"trigger",b.trigger}};
        out["scope"]="external_lanes_free_output_full_power";
        out["assumptions"]={"estimated_reorder_level","kinematic_interception","finite_grip_lookahead"};
        if(out.at("choices")>0){
            for(int order:{-1,1}){
                auto key=order<0?"right_first":"left_first";
                try{
                    out["alternative"][key]=simulate(cells,end,order,reuse,false).at("finished");
                }catch(const invalid_argument& e){
                    out["alternative"][key]={{"status","unresolved"},{"reason",e.what()}};
                }
            }
        }
        return out;
    }catch(const exception& e){
        return {{"status","unresolved"},{"reason",e.what()}};
    }
}
}
