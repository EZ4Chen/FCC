#include "assessment/timing.hpp"
#include <fcc/language.hpp>
#include <cmath>
#include <bit>
#include <cstdint>
#include <limits>
#include <queue>

namespace fcc::assessment::timing {
namespace {
constexpr double inf=numeric_limits<double>::infinity(),eps=1.e-8;
// Contact-level event model. Time advances on real releases, arrivals
// and actuator availability. Transit occupies capacity even before the
// packet arrives. No free inventory connects independent belt passages.
enum Kind { Finish, Drop, Land, Control, Begin, Move };
struct Event {
    double at;
    Kind kind;
    int id;
    double count=0;
    int pin=0;
    bool operator>(const Event& b)const{
        return tie(at,kind,id,pin)>tie(b.at,b.kind,b.id,b.pin);
    }
};
struct Bin {
    double here=0,incoming=0,room=0,lot=0;
    double waiting=-1;
    vector<int> contacts;
};
struct Worker {
    map<string,Bin> inputs,outputs;
    bool busy=false;
    double available=0;
};
struct Passage {
    vector<double> put,take;
    vector<Bin*> sources,sinks;
    double present=0,flying=0,limit=0,next=0,wake=inf;
    size_t turn=0;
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
    double x=0;
    int sensor=-1;
    vector<int> stops;
};
struct Run {
    const Plant& p;
    vector<Worker> machines;
    vector<Passage> lines;
    vector<Balance> meters;
    priority_queue<Event,vector<Event>,greater<>> pending;
    // Zero-delay notifications are work at the current event, not a
    // separate trip through the future-event heap for every neighbour.
    Ready ready;
    Frame frame;
    double now=0,scale=0;
    Run(const Plant& plant):p(plant),machines(p.tasks.size()),lines(p.stops.size()),meters(p.meters.size()),ready(lines.size()){
        frame.started.resize(machines.size());
        frame.finished.resize(machines.size());
        frame.taken.resize(machines.size());
        frame.starved.resize(machines.size());
        for(int id=0;id<int(machines.size());++id){
            auto& m=machines[id];
            auto& t=p.tasks[id];
            for(auto& [k,n]:t.inputs)m.inputs[k].room=m.inputs[k].lot=n;
            for(auto& [k,n]:t.outputs)m.outputs[k].room=m.outputs[k].lot=n;
            pending.push({0,Begin,id});
        }
        for(int id=0;id<int(lines.size());++id){
            auto& s=p.stops[id];auto& l=lines[id];
            l.limit=max(1.,ceil(s.transit*s.capacity-eps));
            l.put.resize(s.put.size());l.take.resize(s.take.size());
            for(int i:s.stock)meters[i].sensor=id;
            // Bins are allocated once for the run. A physical pin never
            // changes which machine inventory it addresses.
            auto bind=[&](const Port& pin,bool input)->Bin*{
                if(pin.debit>=0)meters[pin.debit].stops.push_back(id);
                if(pin.machine<0)return nullptr;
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
            for(auto& pin:s.take)l.sinks.push_back(bind(pin,true));
        }
    }
    void wake(int id,double at){
        if(id<0||!isfinite(at))return;
        auto& l=lines[id];
        at=max({now,at,l.next});
        if(at+eps<l.wake){
            l.wake=at;
            if(at==now)ready.insert(id);
            else pending.push({at,Move,id});
        }
    }
    void notify(const Bin& bin){for(int id:bin.contacts)wake(id,now);}
    void supply(double factor){
        if(scale==factor)return;
        for(int id=0;id<int(lines.size());++id){
            auto& s=p.stops[id];auto& l=lines[id];
            for(size_t i=0;i<s.put.size();++i)if(s.put[i].machine<0){
                double remaining=scale>0?clamp((l.put[i]-now)*s.put[i].rate*scale,0.,1.):1;
                l.put[i]=factor>0?now+remaining/(factor*s.put[i].rate):inf;
                wake(id,l.put[i]);
            }
        }
        scale=factor;
    }
    void start(int id){
        auto& m=machines[id];auto& t=p.tasks[id];
        if(m.busy||m.available>now+eps)return;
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
        pending.push({max(now,m.available),Begin,id});
    }
    void pulse(const vector<int>& readers,double amount){
        for(int g:readers)pending.push({now+2./60,Control,g,amount*p.meters[g].part});
    }
    void control(int g,double change){
        auto& b=meters[g];auto& m=p.meters[g];
        bool closed=b.x<0;
        b.x+=change;
        if(b.x>=m.ceiling||(b.sensor>=0&&lines[b.sensor].present>=m.watermark))b.x=0;
        if(closed&&b.x>=0)for(int id:b.stops)wake(id,now);
    }
    double room(int id)const{
        auto& l=lines[id];
        return max(0.,l.limit-l.present-l.flying);
    }
    void launch(int id,double quantity,double delay){
        lines[id].flying+=quantity;
        pending.push({now+delay,Land,id,quantity});
    }
    double take(int id,int i,double available){
        auto& s=p.stops[id];auto& pin=s.take[i];
        auto& l=lines[id];
        if(pin.machine<0){
            frame.delivered[s.key]+=available;
            frame.first.try_emplace(s.key,now);
            return available;
        }
        if(l.take[i]>now+eps){wake(id,l.take[i]);return 0;}
        if(pin.debit>=0&&meters[pin.debit].x<0)return 0;
        auto& bin=*l.sinks[i];
        double q=min({double(pin.hand),available,bin.room-bin.here-bin.incoming});
        if(q<=eps)return 0;
        bin.incoming+=q;
        l.take[i]=now+2*pin.delay;
        pending.push({now+pin.delay,Drop,id,q,i});
        frame.taken[pin.machine][s.key]+=q;
        pulse(pin.pulse,q);
        if(pin.debit>=0)pending.push({now+2./60,Control,pin.debit,-q*p.meters[pin.debit].total});
        return q;
    }
    void move(int id){
        auto& l=lines[id];auto& s=p.stops[id];
        if(l.wake>now+eps)return;
        l.wake=inf;
        if(l.next>now+eps){wake(id,l.next);return;}
        // Give a packet already on the belt precedence over a new deposit.
        if(l.present>eps){
            double q=0;
            for(int i=0;i<int(s.take.size())&&q<=eps;++i)q=take(id,i,l.present);
            if(q<=eps&&!s.next.empty()){
                bool priority=ranges::any_of(s.next,[&](int n){return p.stops[n].overflow;});
                for(size_t k=0;k<s.next.size();++k){
                    size_t j=(l.turn+k)%s.next.size();
                    int child=priority?s.next[s.next.size()-k-1]:s.next[j];
                    q=min({room(child),1.,l.present});
                    if(q<=eps)continue;
                    launch(child,q,p.stops[child].transit);
                    l.turn=(j+1)%s.next.size();
                    break;
                }
            }
            if(q>eps){
                l.present-=q;
                l.next=now+min(q,1.)/s.capacity;
                if(s.parent>=0&&lines[s.parent].present>eps)wake(s.parent,now);
                if(l.present>eps)wake(id,l.next);
            }
        }
        for(int i=0;i<int(s.put.size());++i){
            auto& pin=s.put[i];
            if(l.put[i]>now+eps){wake(id,l.put[i]);continue;}
            double q=min(1.,room(id));
            if(pin.machine>=0){
                auto& bin=*l.sources[i];
                if(bin.here<=eps)continue;
                q=s.direct?take(id,0,bin.here):min({bin.here,double(pin.hand),room(id)});
                if(q<=eps)continue;
                bin.here-=q;
                pulse(pin.pulse,q);
                l.put[i]=now+2*pin.delay;
                if(bin.here>eps)wake(id,l.put[i]);
                start(pin.machine);
            }else{
                if(q<=eps||scale<=0)continue;
                frame.supplied[s.key]+=q;
                l.put[i]=now+q/(scale*pin.rate);
                wake(id,l.put[i]);
            }
            if(!s.direct)launch(id,q,pin.delay);
        }
    }
    void handle(Event e){
        now=e.at;
        int id=e.id;
        switch(e.kind){
        case Finish:finish(id);break;
        case Begin:start(id);break;
        case Move:if(lines[id].wake<=now+eps)ready.insert(id);break;
        case Control:control(id,e.count);break;
        case Land:{
            auto& l=lines[id];auto& s=p.stops[id];
            l.flying-=e.count;l.present+=e.count;
            pulse(s.readers,e.count);
            for(int g:s.stock)if(l.present>=p.meters[g].watermark)control(g,0);
            wake(id,now);
            break;
        }
        case Drop:{
            auto& s=p.stops[id];
            int machine=s.take[e.pin].machine;
            auto& b=*lines[id].sinks[e.pin];
            b.incoming-=e.count;b.here+=e.count;
            start(machine);
            break;
        }
        }
    }
};
}
Trace Plant::run(const vector<pair<double,double>>& phases,size_t budget,stop_token cancel)const{
    Run state(*this);
    Trace result;
    for(auto [end,scale]:phases){
        state.supply(scale);
        while(!state.ready.empty()||(!state.pending.empty()&&state.pending.top().at<=end+eps)){
            if(!state.ready.empty()&&(state.pending.empty()||state.pending.top().at>state.now)){
                state.move(state.ready.pop());
                continue;
            }
            if(result.events>=budget){result.truncated=true;return result;}
            if(!(result.events++%4096)&&cancel.stop_requested())throw runtime_error(fcc::tr("编译已取消","Compilation cancelled"));
            auto e=state.pending.top();state.pending.pop();
            state.handle(e);
        }
        state.now=end;state.frame.at=end;
        for(size_t i=0;i<state.machines.size();++i)
            for(auto& [key,bin]:state.machines[i].inputs)if(bin.waiting>=0){
                state.frame.starved[i][key]+=max(0.,end-bin.waiting);
                bin.waiting=end;
            }
        result.samples.push_back(state.frame);
    }
    return result;
}
}
