#include "assessment/timing.hpp"
#include <fcc/language.hpp>
#include <cmath>
#include <bit>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <queue>
#include <set>

namespace fcc::assessment::timing {
namespace {
constexpr double inf=numeric_limits<double>::infinity(),eps=1.e-8;
// Contact-level event model. Time advances on real releases, arrivals
// and actuator availability. Transit occupies capacity even before the
// packet arrives. No free inventory connects independent belt passages.
// Calendar order and actuator readiness use the same strict clock. A
// redundant retry just before a real event must never advance that event.
// Quantity, geometric and observation tolerances do not grant service.
enum Kind { Finish, Grip, Drop, Land, Control, Begin, Move };
struct Event {
    double at;
    Kind kind;
    int id;
    double count=0;
    int pin=0;
    bool operator>(const Event& b)const{
        return tie(at,kind,id,pin,count)>tie(b.at,b.kind,b.id,b.pin,b.count);
    }
};
// Real transfers can coincide and each must be processed. A passage
// retry only asks the stop to reconsider its entire state. An earlier
// notification replaces that timer: move() will arm the next one.
// One cancellable timer per stop. Lexicographic (time, stop) order is
// unchanged, including a timer replaced at its own deadline.
struct Timers {
    using Key=pair<double,int>;
    vector<Key> heap;
    vector<int> slot;
    explicit Timers(size_t n):slot(n,-1){heap.reserve(n);}
    bool empty()const{return heap.empty();}
    auto begin()const{return heap.begin();}
    void place(int i,Key k){heap[i]=k;slot[k.second]=i;}
    void adjust(int i,Key k){
        if(i&&k<heap[(i-1)/2]){
            do{int parent=(i-1)/2;place(i,heap[parent]);i=parent;}
            while(i&&k<heap[(i-1)/2]);
        }else{
            for(int child=2*i+1;child<int(heap.size());child=2*i+1){
                if(child+1<int(heap.size())&&heap[child+1]<heap[child])++child;
                if(!(heap[child]<k))break;
                place(i,heap[child]);i=child;
            }
        }
        place(i,k);
    }
    void schedule(double at,int id){
        int i=slot[id];
        if(i<0){i=int(heap.size());heap.emplace_back();}
        adjust(i,{at,id});
    }
    void cancel(int id){
        int i=slot[id];
        if(i<0)return;
        auto tail=heap.back();
        heap.pop_back();slot[id]=-1;
        if(i<int(heap.size()))adjust(i,tail);
    }
};
struct Calendar {
    priority_queue<Event,vector<Event>,greater<>> events;
    Timers retries;
    explicit Calendar(size_t n):retries(n){}
    void push(Event e){events.push(e);}
    double next()const{
        return min(events.empty()?inf:events.top().at,retries.empty()?inf:retries.begin()->first);
    }
    Event pop(){
        // Transfers and control at a given instant precede all moves.
        if(!events.empty()&&(retries.empty()||events.top().at<=retries.begin()->first)){
            auto e=events.top();events.pop();
            return e;
        }
        auto [at,id]=*retries.begin();
        retries.cancel(id);
        return {at,Move,id};
    }
};
struct Bin {
    double here=0,incoming=0,booked=0,room=0,lot=0;
    double waiting=-1;
    vector<int> contacts;
};
struct Worker {
    map<string,Bin> inputs,outputs;
    bool busy=false;
    double available=0;
};
// The hand owns the whole load between pickup and the last successful
// placement. A blocked belt cannot take it back or start the return trip.
struct Load {
    double ready=0,held=0,placed=0,withdrawn=0;
    double nextPickup=0;
};
struct Pickup {
    double ready=0,began=0,goal=0,gripped=0;
    // A hand that must fill before moving stays at this contact even
    // across a gap in supply. Its future load is not belt inventory.
    pair<int,int> filling{-1,-1};
    size_t turn=0;
    vector<pair<int,int>> contacts;
};
struct Passage {
    double nextDelivery=0;
    vector<Load> put;
    vector<int> take;
    vector<Bin*> sources,sinks;
    // (earliest onward time, remaining quantity), oldest first.
    deque<pair<double,double>> crossing;
    double present=0,flying=0,reserved=0,limit=0,next=0,wake=inf,travel=0;
    size_t turn=0;
    int lastInlet=-1,deferred=-1;
};
// A dense set of stop ids. Preserve the ordering of simultaneous moves,
// including newly awakened lower ids, without allocating a tree node per item.
struct Ready {
    vector<uint64_t> words;
    size_t first;
    explicit Ready(size_t stops):words((stops+63)/64),first(words.size()){}
    bool empty()const{return first==words.size();}
    void insert(int id){
        size_t i=size_t(id)/64;
        words[i]|=uint64_t{1}<<(id%64);
        first=min(first,i);
    }
    int pop(){
        auto& word=words[first];
        int id=int(first*64)+countr_zero(word);
        word&=word-1;
        while(first<words.size()&&!words[first])++first;
        return id;
    }
};
struct Balance {
    struct Update {
        double delta=0;
        optional<bool> high;
    };
    double x=0;
    bool sensed=false,high=false;
    map<double,Update> updates;
    vector<int> stops;
};
struct Run {
    const Plant& p;
    Arbitration policy=Arbitration::Rotate;
    vector<Worker> machines;
    vector<Bin> stores;
    vector<Passage> lines;
    vector<Pickup> hands;
    vector<Balance> meters;
    Calendar pending;
    // Zero-delay notifications are work at the current event, not a
    // separate trip through the future-event heap for every neighbour.
    Ready ready;
    vector<int> restarts;
    Frame frame;
    const set<string>* blocked=nullptr;
    map<string,Trace::Service>* service=nullptr;
    double opened=0;
    void outlets(const set<string>& closed,map<string,Trace::Service>& readings){
        opened=now;
        service=&readings;
        for(int i=0;i<int(p.stops.size());++i){
            auto& stop=p.stops[i];
            if(!ranges::any_of(stop.take,[](auto& port){return port.external();}))continue;
            readings.try_emplace(stop.key);
            // A closed outlet has no timer. Release its existing inventory
            // at the boundary without resetting the belt or control state.
            if(blocked&&blocked->contains(stop.key)&&!closed.contains(stop.key))wake(i,now);
        }
        for(auto& key:closed)if(!readings.contains(key))throw invalid_argument("unknown blocked delivery");
        blocked=&closed;
    }
    double now=0,scale=0;
    Run(const Plant& plant):p(plant),machines(p.tasks.size()),stores(p.stores.size()),
        lines(p.stops.size()),meters(p.meters.size()),pending(lines.size()),ready(lines.size()){
        frame.started.resize(machines.size());
        frame.finished.resize(machines.size());
        frame.taken.resize(machines.size());
        frame.direct.resize(machines.size());
        frame.arrivals.resize(meters.size());
        frame.pickups.resize(meters.size());
        frame.starved.resize(machines.size());
        for(size_t i=0;i<stores.size();++i)stores[i].room=p.stores[i].room;
        for(int id=0;id<int(machines.size());++id){
            auto& m=machines[id];
            auto& t=p.tasks[id];
            for(auto& [k,n]:t.inputs)m.inputs[k].room=m.inputs[k].lot=n;
            for(auto& [k,n]:t.outputs)m.outputs[k].room=m.outputs[k].lot=n;
            pending.push({0,Begin,id});
        }
        map<int,int> installed;
        for(int id=0;id<int(lines.size());++id){
            auto& s=p.stops[id];auto& l=lines[id];
            l.travel=s.transit-(s.parent<0?0.:p.stops[s.parent].access);
            if(l.travel<-eps)throw logic_error("pickup tile exceeds measured travel");
            if(l.travel<eps)l.travel=0; // adjacent tiles after prefix subtraction
            // A slow cell bounds throughput but cannot shrink the number
            // of physical positions on the faster part of this passage.
            l.limit=s.slots;
            l.put.resize(s.put.size());
            // Bins are allocated once for the run. A physical pin never
            // changes which machine inventory it addresses.
            auto bind=[&](const Port& pin,bool input)->Bin*{
                if(pin.debit>=0)meters[pin.debit].stops.push_back(id);
                if(pin.external())return nullptr;
                if(pin.store>=0){
                    if(pin.machine>=0||p.stores.at(pin.store).key!=s.key)throw logic_error("invalid staging contact");
                    auto& bin=stores.at(pin.store);
                    bin.contacts.push_back(id);
                    return &bin;
                }
                auto& w=machines[pin.machine];auto& t=p.tasks[pin.machine];
                auto& bin=(input?w.inputs:w.outputs).at(s.key);
                bin.contacts.push_back(id);
                // A working lot plus the lots needed during one round
                // trip. This is a staging estimate, never starting stock.
                double lot=(input?t.inputs:t.outputs).at(s.key);
                // A direct link has a single physical hand, represented on
                // the take side. The put port identifies its source only.
                const auto& hand=s.direct?s.take.at(0):pin;
                bin.room=max(bin.room,lot+max(double(hand.hand),lot*ceil(2*hand.delay/t.cycle)));
                return &bin;
            };
            for(auto& pin:s.put)l.sources.push_back(bind(pin,false));
            for(auto& pin:s.take){
                int hand=int(hands.size());
                if(pin.arm>=0)hand=installed.emplace(pin.arm,hand).first->second;
                if(hand==int(hands.size()))hands.emplace_back();
                hands[hand].contacts.emplace_back(id,int(l.take.size()));
                l.take.push_back(hand);
                l.sinks.push_back(bind(pin,true));
            }
        }
    }
    void wake(int id,double at){
        if(id<0||!isfinite(at))return;
        auto& l=lines[id];
        at=max(now,at);
        // A real transfer can itself reach the scheduled retry instant.
        // That stop is now ready. There is no second action at this time.
        if(at<l.wake||(at==now&&at==l.wake)){
            l.wake=at;
            if(at==now){pending.retries.cancel(id);ready.insert(id);}
            else pending.retries.schedule(at,id);
        }
    }
    void notify(const Bin& bin){for(int id:bin.contacts)wake(id,now);}
    void supply(double factor){
        if(scale==factor)return;
        for(int id=0;id<int(lines.size());++id){
            auto& s=p.stops[id];auto& l=lines[id];
            for(size_t i=0;i<s.put.size();++i)if(s.put[i].external()){
                double& readyAt=l.put[i].ready;
                double remaining=scale>0?clamp((readyAt-now)*s.put[i].rate*scale,0.,double(s.layers)):s.layers;
                readyAt=factor>0?now+remaining/(factor*s.put[i].rate):inf;
                wake(id,readyAt);
            }
        }
        scale=factor;
    }
    void start(int id){
        auto& m=machines[id];auto& t=p.tasks[id];
        if(m.busy||m.available>now)return;
        for(auto& [k,bin]:m.outputs){
            if(bin.here+bin.lot>bin.room+eps)return;
        }
        // Count ingredient stalls only when the clock, the machine and
        // all output bins would allow another batch to start.
        bool missing=false;
        for(auto& [k,bin]:m.inputs){
            if(bin.here+eps<bin.lot){
                missing=true;
                if(bin.waiting<0)bin.waiting=now;
            }else if(bin.waiting>=0){
                frame.starved[id][k]+=now-bin.waiting;
                bin.waiting=-1;
            }
        }
        if(missing)return;
        for(auto& [k,bin]:m.inputs){
            bin.here-=bin.lot;
            notify(bin);
        }
        ++frame.started[id];
        m.busy=true;
        m.available=now+(t.clocked?max(t.cycle,1/t.rate):t.cycle);
        pending.push({now+t.cycle,Finish,id});
    }
    void finish(int id){
        auto& m=machines[id];
        ++frame.finished[id];
        m.busy=false;
        for(auto& [k,bin]:m.outputs){
            bin.here+=bin.lot;
            notify(bin);
        }
        // A delayed clock is a future event. An immediate restart belongs
        // to this instant, after all concurrent drops and before any move.
        if(m.available<=now)restarts.push_back(id);
        else pending.push({m.available,Begin,id});
    }
    // The arithmetic units add on the same tick. Only then does the
    // decider apply its threshold to the sum and the stock signal.
    Balance::Update& signal(int id,int stages){
        double at=(ceil(now*60.-eps)+stages)/60.;
        auto [it,fresh]=meters[id].updates.try_emplace(at);
        if(fresh)pending.push({at,Control,id});
        return it->second;
    }
    void pulse(const vector<int>& readers,double amount){
        for(int g:readers){
            frame.arrivals[g]+=amount;
            signal(g,2).delta+=amount*p.meters[g].part;
        }
    }
    void sense(int id){
        for(int g:p.stops[id].stock){
            bool high=lines[id].present+lines[id].reserved>=p.meters[g].watermark;
            if(high==meters[g].sensed)continue;
            meters[g].sensed=high;
            signal(g,1).high=high;
        }
    }
    void control(int g){
        auto& b=meters[g];auto& m=p.meters[g];
        auto change=b.updates.at(now);
        b.updates.erase(now);
        bool closed=b.x<0;
        b.x+=change.delta;
        if(change.high)b.high=*change.high;
        if(b.x>=m.ceiling||b.high)b.x=0;
        if(closed&&b.x>=0)for(int id:b.stops)wake(id,now);
    }
    double room(int id)const{
        auto& l=lines[id];
        return max(0.,l.limit-l.present-l.flying-l.reserved);
    }
    void launch(int id,double quantity,double delay){
        // A contiguous crossing has no in-flight state or intervening
        // decision. land() only marks the next contact ready, so a long
        // chain remains iterative and every crossing still pulses once.
        if(delay==0){land(id,quantity);return;}
        lines[id].flying+=quantity;
        pending.push({now+delay,Land,id,quantity});
    }
    void land(int id,double quantity){
        auto& l=lines[id];auto& s=p.stops[id];
        l.present+=quantity;
        if(s.access>0)l.crossing.emplace_back(now+s.access,quantity);
        pulse(s.readers,quantity);
        sense(id);
        wake(id,now);
    }
    double reachable(int id,int i,double available)const{
        auto& pin=p.stops[id].take[i];auto& l=lines[id];
        auto& hand=hands[l.take[i]];
        if(pin.debit>=0&&meters[pin.debit].x<0)return 0;
        if(hand.filling.first>=0)
            return hand.filling==pair{id,i}?min(available,pin.hand-hand.goal):0.;
        auto& bin=*l.sinks[i];
        double space=bin.room-bin.here-bin.incoming-bin.booked;
        if(pin.full&&space+eps<pin.hand)return 0.;
        return min({double(pin.hand),available,space});
    }
    // Reserve only material already in reach. Later stacks remain on the
    // belt and occupy their positions until the hand actually grips them.
    // Emit a separate pickup pulse then, not one speculative aggregate.
    void spaceAvailable(int id){
        auto& stop=p.stops[id];
        auto notify=[&](int u){
            if(u>=0&&lines[u].present>eps)wake(u,now);
        };
        notify(stop.parent);
        for(auto& e:stop.extra)notify(e.parent);
    }
    void grip(int id,int i,bool delayed){
        auto& pin=p.stops[id].take[i];
        auto& l=lines[id];
        auto& hand=hands[l.take[i]];
        auto& bin=*l.sinks[i];
        double remaining=hand.goal-hand.gripped;
        double q=pin.contact.rate>0?min(double(pin.contact.layers),remaining):remaining;
        if(remaining-q<eps)q=remaining;
        if(delayed){
            l.reserved-=q;
            sense(id);
            if(!l.put.empty())wake(id,now);
            spaceAvailable(id);
        }else l.reserved+=remaining-q;
        bin.booked-=q;
        hand.gripped+=q;
        bin.incoming+=q;
        if(pin.machine>=0)frame.taken[pin.machine][p.stops[id].key]+=q;
        pulse(pin.pulse,q);
        auto& stop=p.stops[id];
        if(pin.machine>=0&&stop.direct&&stop.put.front().machine>=0)
            frame.direct[pin.machine][stop.key]+=q;
        if(pin.debit>=0){
            frame.pickups[pin.debit]+=q;
            signal(pin.debit,2).delta-=q*p.meters[pin.debit].total;
        }
        if(remaining>q+eps){
            double next=min(hand.goal,hand.gripped+pin.contact.layers);
            pending.push({hand.began+pin.contact.wait(next),Grip,id,0,i});
        }
    }
    double take(int id,int i,double available,double& retry){
        auto& s=p.stops[id];auto& pin=s.take[i];
        auto& l=lines[id];
        if(pin.external()){
            if(blocked&&blocked->contains(s.key))return 0;
            if(!l.crossing.empty()&&l.crossing.front().first>now)return 0;
            if(l.nextDelivery>now){retry=min(retry,l.nextDelivery);return 0;}
            double q=min(double(s.layers),l.crossing.empty()?available:l.crossing.front().second);
            if(pin.secondsPerUnit>0)l.nextDelivery=now+q*pin.secondsPerUnit;
            if(service){
                auto& span=service->at(s.key);
                if(span.first<0)span.first=now;
                span.gap=max(span.gap,now-(span.last<0?opened:span.last));
                span.last=now;
            }
            frame.delivered[s.key]+=q;
            frame.first.try_emplace(s.key,now);
            return q;
        }
        auto& hand=hands[l.take[i]];
        if(hand.ready>now){retry=min(retry,hand.ready);return 0;}
        double q=reachable(id,i,available);
        if(q<=eps)return 0;
        // A grip in progress cannot be preempted. For a free hand, also
        // allow persistent priority in either direction. Rotation remains
        // the baseline estimate, not a lower bound on game service.
        bool filling=hand.filling.first>=0;
        if(!filling&&hand.contacts.size()>1)for(size_t n=0;n<hand.contacts.size();++n){
            size_t at=policy==Arbitration::First?n:policy==Arbitration::Last?hand.contacts.size()-1-n:
                      (hand.turn+n)%hand.contacts.size();
            auto [peer,j]=hand.contacts[at];
            if(peer==id&&j==i){hand.turn=(at+1)%hand.contacts.size();break;}
            auto& other=lines[peer];
            double stock=p.stops[peer].direct?other.sources.at(0)->here:other.present;
            if(other.next>now||reachable(peer,j,stock)<=eps)continue;
            wake(peer,now);
            return 0;
        }
        if(!filling){
            hand.goal=hand.gripped=0;
            l.sinks[i]->booked+=pin.full?pin.hand:q;
        }
        // Reset the time origin after a supply gap. Charge only the
        // remaining clearance, never the waiting already paid.
        hand.began=now-pin.contact.wait(hand.goal+min(q,double(pin.contact.layers)));
        hand.goal+=q;
        grip(id,i,false);
        if(pin.full&&hand.goal+eps<pin.hand){
            hand.filling={id,i};
            hand.ready=hand.began+pin.contact.wait(min(double(pin.hand),hand.goal+pin.contact.layers));
            return q;
        }
        hand.filling={-1,-1};
        double drop=hand.began+pin.contact.wait(hand.goal)+pin.delay;
        hand.ready=drop+pin.delay;
        pending.push({drop,Drop,id,hand.goal,i});
        for(auto [peer,j]:hand.contacts)if(peer!=id&&lines[peer].present>eps)wake(peer,hand.ready);
        return q;
    }
    void put(int id,int i){
        auto& s=p.stops[id];auto& pin=s.put[i];
        auto& l=lines[id];auto& load=l.put[i];
        if(load.ready>now){
            // An empty source notifies its contacts on the next deposit.
            if(pin.external()||load.held>eps||l.sources[i]->here>eps)wake(id,load.ready);
            return;
        }
        if(pin.external()){
            if(scale<=0||room(id)+eps<s.layers)return;
            frame.supplied[s.key]+=s.layers;
            load.ready=now+s.layers/(scale*pin.rate);
            wake(id,load.ready);
            launch(id,s.layers,pin.delay);
            return;
        }
        auto& bin=*l.sources[i];
        bool filling=pin.full&&load.placed==0&&load.held+eps<pin.hand;
        if(load.held>eps&&!filling){
            double q=min(load.held,double(s.layers));
            if(room(id)+eps<q)return;
            // An arm reaches only the last cell, not empty space farther
            // back along the compressed passage. A queue behind this tile
            // must drain before a new local stack can be inserted.
            if(s.access>0&&l.present+l.reserved+q>s.capacity*s.access+eps)return;
            // At contiguous cells a departure can wake a blocked upstream
            // belt at this very instant. Settle its crossing before this
            // deposit. Parents precede children in the ready set.
            if(s.parent>=0&&l.travel==0&&lines[s.parent].wake<=now){
                wake(id,now);
                return;
            }
            land(id,q);
            load.held-=q;load.placed+=q;
            if(load.held>eps){
                double after=load.placed+min(load.held,double(s.layers));
                load.ready=now+pin.contact.wait(after)-pin.contact.wait(load.placed);
            }else load.ready=now+pin.delay;
            if(load.held>eps||bin.here>eps)wake(id,load.ready);
            return;
        }
        if(bin.here<=eps)return;
        if(load.nextPickup>now){wake(id,load.nextPickup);return;}
        double retry=inf;
        double q=s.direct?take(id,0,bin.here,retry):min(bin.here,pin.hand-load.held);
        if(q<=eps){wake(id,retry);return;}
        bin.here-=q;
        load.withdrawn+=q;
        // A transfer clock delays only the next withdrawal. It cannot
        // interrupt a swing or reserve output that has not been made.
        if(pin.secondsPerUnit>0)load.nextPickup=now+q*pin.secondsPerUnit;
        pulse(pin.pulse,q);
        if(!s.direct){
            load.held+=q;
            load.placed=0;
            if(!pin.full||load.held+eps>=pin.hand){
                load.ready=now+pin.delay;
                wake(id,load.ready);
            }
        }else if(bin.here>eps)wake(id,now);
        if(pin.store>=0)notify(bin);
        else start(pin.machine);
    }
    void move(int id){
        auto& l=lines[id];auto& s=p.stops[id];
        if(l.wake>now)return;
        l.wake=inf;
        // The other inlet yielded this opening. Let it retry in the same
        // event if our pickup takes the packet or we cannot advance.
        if(l.deferred>=0){wake(l.deferred,now);l.deferred=-1;}
        // Give a packet already on the belt precedence over a new deposit.
        if(l.present>eps&&l.next>now)wake(id,l.next);
        else if(l.present>eps){
            double q=0,retry=inf;
            for(int i=0;i<int(s.take.size())&&q<=eps;++i)q=take(id,i,l.present,retry);
            if(q<=eps&&!l.crossing.empty()&&l.crossing.front().first>now){
                wake(id,l.crossing.front().first);
            }else if(q<=eps&&!s.next.empty()){
                bool priority=ranges::any_of(s.next,[&](int n){return p.stops[n].overflow;});
                for(size_t k=0;k<s.next.size();++k){
                    size_t j=(l.turn+k)%s.next.size();
                    int child=priority?s.next[s.next.size()-k-1]:s.next[j];
                    double packet=min(double(s.layers),l.crossing.empty()?l.present:l.crossing.front().second);
                    if(room(child)+eps<packet)continue;
                    auto& dest=p.stops[child];
                    double flight=lines[child].travel;
                    if(!dest.extra.empty()){
                        // Distribute a shared opening between ready inlets.
                        // Never reserve stock for a parent that is idle.
                        auto& target=lines[child];
                        if(target.lastInlet==id){
                            int peer=dest.parent==id?dest.extra.front().parent:dest.parent;
                            if(room(child)+eps<2*packet&&p.stops[peer].next.size()==1&&
                               lines[peer].present>=packet&&lines[peer].wake<=now&&lines[peer].next<=now&&
                               (lines[peer].crossing.empty()||lines[peer].crossing.front().first<=now)){
                                lines[peer].deferred=id;
                                continue;
                            }
                        }
                        target.lastInlet=id;
                        flight=max(0.,dest.delay(id)-s.access);
                    }
                    q=packet;
                    launch(child,q,flight);
                    l.turn=(j+1)%s.next.size();
                    break;
                }
            }
            // A busy arm only needs a wake-up if the packet stayed here.
            // After any departure the next pickup is gated by l.next,
            // or by a new arrival if this contact has just emptied.
            if(q<=eps)wake(id,retry);
            if(q>eps){
                double consumed=q;
                while(consumed>eps&&!l.crossing.empty()){
                    auto& head=l.crossing.front().second;
                    double n=min(head,consumed);
                    head-=n;consumed-=n;
                    if(head<=eps)l.crossing.pop_front();
                }
                l.present-=q;
                sense(id);
                l.next=now+q/s.capacity;
                spaceAvailable(id);
                if(l.present>eps)wake(id,l.next);
            }
        }
        for(int i=0;i<int(s.put.size());++i)put(id,i);
    }
    // External departures from each belt share l.next. All except the
    // final packet pay q/capacity before another departure. Inventory,
    // arrivals and upstream production cannot improve this service cap.
    double lossBound(const DeliveryLimit& bound,const Frame& begin,double end,size_t left)const{
        const double horizon=end+eps;
        if(!(end>begin.at&&now>=begin.at&&now<=horizon))return 0;
        constexpr double u=numeric_limits<double>::epsilon();
        const double tickError=4*u*max(1.,horizon);
        // Each positive departure advances that stop's clock. Thus at
        // most one per remaining calendar event plus one pending move.
        // Inflate both clock and accumulator errors outwards. If a tiny
        // packet could round to zero time, decline the proof.
        double moves=double(left)+1;
        double slack=8*u*(moves+1)*(double(lines.size())+1);
        if(!(slack<.01))return 0;
        map<string,double> ceiling=frame.delivered;
        for(size_t i=0;i<lines.size();++i){
            auto& s=p.stops[i];
            if(!ranges::any_of(s.take,&Port::external))continue;
            if(s.direct||!(s.capacity>0&&eps/s.capacity>tickError)||s.layers<1)return 0;
            double remaining=max(0.,horizon-max(now,lines[i].next));
            ceiling[s.key]+=s.layers+s.capacity*(remaining+moves*tickError);
        }
        for(auto& [key,rate]:bound.orders){
            auto start=begin.delivered.find(key);
            double prior=start==begin.delivered.end()?0.:start->second;
            double delivered=ceiling[key]*(1.+slack)-prior;
            double loss=1.-delivered/((end-begin.at)*rate);
            if(rate>0&&delivered>=0&&loss>bound.upper)return loss;
        }
        return 0;
    }
    Frame snapshot()const{
        Frame result=frame;
        result.withdrawn.resize(machines.size());
        for(auto& b:meters)result.credits.push_back(b.x);
        for(size_t id=0;id<lines.size();++id){
            auto& l=lines[id];auto& key=p.stops[id].key;
            result.on_belt[key]+=l.present+l.flying+l.reserved;
            for(size_t i=0;i<l.put.size();++i){
                result.in_hand[key]+=l.put[i].held;
                int machine=p.stops[id].put[i].machine;
                if(machine>=0)result.withdrawn[machine].push_back(l.put[i].withdrawn);
            }
        }
        for(auto& m:machines){
            for(auto& [key,bin]:m.inputs){
                result.in_machine[key]+=bin.here;
                result.in_hand[key]+=bin.incoming;
            }
            for(auto& [key,bin]:m.outputs)result.in_machine[key]+=bin.here;
        }
        for(size_t i=0;i<stores.size();++i){
            auto& key=p.stores[i].key;
            result.stored[key]+=stores[i].here;
            result.in_hand[key]+=stores[i].incoming;
        }
        return result;
    }
    void handle(Event e){
        now=e.at;
        int id=e.id;
        switch(e.kind){
        case Finish:finish(id);break;
        case Grip:grip(id,e.pin,true);break;
        case Begin:start(id);break;
        case Move:if(lines[id].wake<=now)ready.insert(id);break;
        case Control:control(id);break;
        case Land:lines[id].flying-=e.count;land(id,e.count);break;
        case Drop:{
            auto& s=p.stops[id];
            int machine=s.take[e.pin].machine;
            auto& b=*lines[id].sinks[e.pin];
            b.incoming-=e.count;b.here+=e.count;
            if(machine<0)notify(b);
            else start(machine);
            break;
        }
        }
    }
};
}
Trace Plant::run(const vector<pair<double,double>>& phases,size_t budget,stop_token cancel,
                 const vector<set<string>>& blocked,const DeliveryLimit* limit,DispatchStats* stats,const function<size_t()>& extend,Arbitration policy)const{
    if(!blocked.empty()&&blocked.size()!=phases.size())throw invalid_argument("incomplete delivery schedule");
    auto action=[&](int kind,auto f){
        if(!stats||(++stats->kinds[kind].count%257)){f();return;}
        auto& bin=stats->kinds[kind];
        auto start=Clock::now();
        f();
        bin.sampled+=Clock::now()-start;
        ++bin.samples;
    };
    Run state(*this);
    state.policy=policy;
    Trace result;
    for(size_t phase=0;phase<phases.size();++phase){
        auto [end,scale]=phases[phase];
        // A change of supply is a common clock edge for all components.
        // Only passive observations may absorb a rounding error. Applying
        // that tolerance to a control edge lets a late arrival in another
        // component move the intervention time of an unrelated inlet.
        bool change=phase+1<phases.size()&&(phases[phase+1].second!=scale||
                    (!blocked.empty()&&blocked[phase]!=blocked[phase+1]));
        double horizon=change?end:end+eps;
        map<string,Trace::Service> readings;
        if(!blocked.empty())state.outlets(blocked[phase],readings);
        state.supply(scale);
        while(!state.restarts.empty()||!state.ready.empty()||state.pending.next()<=horizon){
            if(!state.restarts.empty()&&state.pending.next()>state.now){
                // Starts touch only their own machine until the move phase.
                // Independent components must pay exactly the same work
                // whether or not their finish times happen to coincide.
                action(Move+2,[&]{for(int id:state.restarts)state.start(id);});
                state.restarts.clear();
                continue;
            }
            if(!state.ready.empty()&&state.pending.next()>state.now){
                action(Move+1,[&]{state.move(state.ready.pop());});
                continue;
            }
            if(result.events>=budget){
                if(extend)budget+=extend();
                if(result.events>=budget){result.truncated=true;return result;}
            }
            if(!(result.events++%4096)&&cancel.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
            auto event=state.pending.pop();
            action(event.kind,[&]{state.handle(event);});
            if(limit&&phase>0&&phase+1==phases.size()&&result.events>=limit->after&&
               result.events%2048==0&&blocked.empty()){
                result.lossBound=state.lossBound(*limit,result.samples.back(),end,budget-result.events);
                if(result.lossBound>0)return result;
            }
        }
        state.now=end;state.frame.at=end;
        for(size_t i=0;i<state.machines.size();++i)
            for(auto& [key,bin]:state.machines[i].inputs)if(bin.waiting>=0){
                state.frame.starved[i][key]+=max(0.,end-bin.waiting);
                bin.waiting=end;
            }
        if(!blocked.empty()){
            for(auto& [_,s]:readings)s.gap=max(s.gap,end-(s.last<0?state.opened:s.last));
            result.service.push_back(move(readings));
            state.service=nullptr;
        }
        result.samples.push_back(state.snapshot());
    }
    return result;
}
}
