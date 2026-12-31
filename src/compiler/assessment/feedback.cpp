#include "assessment/program.hpp"
#include <array>
#include <bit>
#include <cstdint>

namespace fcc::signals {
namespace {
using Graph=map<int,set<int>>;
using IDs=vector<int>;
constexpr int shortageArrivals=60;

// Electrical edges point from a writer to the instructions reading its
// signal. Close the loop through physical effects and installed shipments.
// Two supplies with the same key need not reach the same machines.
Graph causal(const Program& p,const J& layout){
    Graph graph=p.edges;
    for(auto& [id,v]:p.probes)
        for(auto& level:v.levels)for(int reader:level.readers)graph[id].insert(reader);
    for(auto& flow:layout.at("shipments")){
        int a=flow.at(1),b=flow.at(2);
        if(a>0&&b>0&&flow.at(3)>0)graph[a].insert(b);
    }
    for(auto& path:layout.at("paths"))for(auto& tap:path.at("taps")){
        int machine=tap.at(0),arm=tap.at(2);
        if(machine<=0||!p.actuators.contains(arm))continue;
        if(tap.at(3)<0)graph[arm].insert(machine);
        else graph[machine].insert(arm);
    }
    return graph;
}

// Iterative Kosaraju traversal. Passive relays were collapsed into nets
// before this step. A material-only cycle does not trigger a signal run.
vector<IDs> loops(const Program& p,const J& layout){
    Graph g=causal(p,layout),back;
    set<int> handMeters;
    if(layout.contains("transfer_limits"))for(auto& r:layout.at("transfer_limits"))
        if(r.contains("source"))handMeters.insert(r.at("actuator").get<int>());
    for(auto& [i,next]:g)for(int j:next)back[j].insert(i);
    IDs order;
    set<int> seen;
    for(auto& [root,_]:g)if(seen.insert(root).second){
        vector<pair<int,set<int>::iterator>> stack{{root,g.at(root).begin()}};
        while(!stack.empty()){
            auto& [u,it]=stack.back();
            if(it==g.at(u).end()){
                order.push_back(u);
                stack.pop_back();
                continue;
            }
            int v=*it++;
            if(seen.insert(v).second)stack.emplace_back(v,g[v].begin());
        }
    }
    vector<IDs> result;
    while(!order.empty()){
        int start=order.back();order.pop_back();
        if(!seen.erase(start))continue;
        IDs members{start};
        for(size_t k=0;k<members.size();++k)for(int v:back[members[k]])
            if(seen.erase(v))members.push_back(v);
        if(members.size()==1&&!g[start].contains(start))continue;
        set<int> inside(members.begin(),members.end());
        IDs targets;
        // A hand meter needs a held-stack waveform, not a belt pulse.
        // Leave it static-only until that stimulus can be represented.
        for(int id:members)if(p.actuators.contains(id)&&!handMeters.contains(id)&&ranges::any_of(back[id],[&](int src){
            return inside.contains(src)&&p.edges.contains(src)&&p.edges.at(src).contains(id);
        }))targets.push_back(id);
        if(!targets.empty()){
            ranges::sort(targets);
            result.push_back(move(targets));
        }
    }
    return result;
}

// Signal words wrap modulo 2^32. Inputs are sampled together. No result
// from a combinator is visible to another device until the next tick.
using Word=int32_t;
using State=vector<Word>;
Word wrap(int64_t v){return bit_cast<Word>(uint32_t(v));}
struct Input {
    IDs slots;
    Word constant=0;
    Word operator()(const State& x)const{
        int64_t sum=constant;
        for(int slot:slots)sum+=x[slot];
        return wrap(sum);
    }
};
struct Predicate {
    Input left,right;
    string op;
    bool either;
    bool holds(const State& x)const{
        auto a=left(x),b=right(x);
        if(op==">")return a>b;
        if(op=="<")return a<b;
        if(op=="≤")return a<=b;
        if(op=="=")return a==b;
        throw logic_error("unsupported circuit comparison");
    }
};
struct Instruction {
    vector<Predicate> tests;
    struct Output {int slot;Input value;};
    vector<Output> yes,no;
    Input argument;
    int target=-1;
    Word factor=0;
    bool multiply=false;
    bool enabled(const State& x)const{
        bool ok=true;
        for(auto& t:tests)ok=t.either?ok||t.holds(x):ok&&t.holds(x);
        return ok;
    }
    void step(const State& x,State& next)const{
        if(target>=0){
            auto a=argument(x);
            next[target]=multiply?wrap(int64_t(a)*factor):a%factor;
        }else for(auto& y:enabled(x)?yes:no)
            next[y.slot]=wrap(int64_t(next[y.slot])+y.value(x));
    }
};
// Compile only the combinators feeding this component, including acyclic
// inputs at its boundary. Bind every read to the audited wire components.
struct Local {
    const Program& p;
    map<pair<int,Signal>,int> slots;
    map<int,Instruction> commands;
    vector<Instruction> steps;
    map<int,Word> constants,high;
    int length=6; // pulse, two pipeline stages, response and settled samples
    int slot(int id,const Signal& signal){
        return slots.try_emplace({id,signal},int(slots.size())).first->second;
    }
    int address(int id,const Signal& signal)const{return slots.at({id,signal});}
    Input read(int id,const J& field,const char* key,const char* mask){
        auto signal=signalOf(field.at(key));
        Input v;
        for(int source:p.sources(id,signal,colors(field,mask))){
            int i=slot(source,signal);
            v.slots.push_back(i);
            auto& cb=p.behavior(source);
            if(cb.contains("sections"))
                constants[i]=cb.at("sections").at("sections").at(0).at("filters").at(0).at("count");
        }
        return v;
    }
    Predicate predicate(int id,const J& c){
        Input right;
        if(c.contains("second_signal"))right=read(id,c,"second_signal","second_signal_networks");
        else right.constant=c.at("constant");
        return {read(id,c,"first_signal","first_signal_networks"),move(right),str(c.at("comparator")),
                c.value("compare_type","and")=="or"};
    }
    Instruction compile(int id){
        auto& cb=p.behavior(id);
        Instruction i;
        if(cb.contains("arithmetic_conditions")){
            auto& op=cb.at("arithmetic_conditions");
            i.argument=read(id,op,"first_signal","first_signal_networks");
            i.target=slot(id,signalOf(op.at("output_signal")));
            i.factor=op.at("second_constant");
            i.multiply=op.at("operation")=="*";
        }else{
            auto& d=cb.at("decider_conditions");
            for(auto& c:d.at("conditions"))i.tests.push_back(predicate(id,c));
            for(bool on:{true,false}){
                auto key=on?"outputs":"else_outputs";
                if(!d.contains(key))continue;
                for(auto& o:d.at(key)){
                    Input v;
                    if(o.value("copy_count_from_input",true))v=read(id,o,"signal","networks");
                    else v.constant=o.at("constant");
                    (on?i.yes:i.no).push_back({slot(id,signalOf(o.at("signal"))),move(v)});
                }
            }
        }
        return i;
    }
    Local(const Program& program,const IDs& ids,const Graph& incoming):p(program){
        IDs work=ids;
        set<int> seen;
        for(size_t i=0;i<work.size();++i){
            auto it=incoming.find(work[i]);
            if(it!=incoming.end())for(int j:it->second)if(p.logic.contains(j)&&seen.insert(j).second){
                work.push_back(j);
                steps.push_back(compile(j));
            }
        }
        for(int id:ids){
            commands[id].tests.push_back(predicate(id,p.behavior(id).at("circuit_condition")));
            auto& v=p.probes.at(id);
            for(auto& l:v.levels){
                // A shared stock is a sum. Cross the largest threshold once,
                // without fabricating the same inventory in every box.
                int i=slot(l.readers.at(0),l.signal);
                high[i]=max(high[i],int(min<int64_t>(INT32_MAX,int64_t(l.threshold)+1)));
            }
            if(v.pulse)slot(id,*v.pulse);
            if(v.arrival)slot(v.arrival,*v.pulse);
            if(v.kind==Probe::Clock||v.kind==Probe::Outlet){
                int ticks=1+(v.amount-1)/v.increment;
                length=max(length,min(54,ticks)+6); // at most one second per phase
            }
        }
    }
    struct Observation {
        bool fired=false,recovered=false,violation=false,permit=false;
        int pulse=-1;
        int64_t credit=0;
    };
    // Send isolated unit pulses in source-rate order. Advance the real
    // circuit between physically reachable pickups. After a fixed point
    // the rest of an empty transit interval has exactly the same state.
    double shortage(const FeedProbe& feed,int& stranded,int& longest)const{
        State x(slots.size()),next(x);
        vector<int> counts(feed.fractions.size());
        vector<double> owing(feed.inputs.size());
        map<int,bool> alternate;
        double supply=0,worst=0;
        for(auto& input:feed.inputs)supply+=input.rate;
        auto advance=[&](int ticks){
            while(ticks-->0){
                ranges::fill(next,0);
                for(auto& step:steps)step.step(x,next);
                if(next==x)break;
                x.swap(next);
            }
        };
        for(int n=0;n<shortageArrivals;++n){
            for(size_t i=0;i<owing.size();++i)owing[i]+=feed.inputs[i].rate;
            auto selected=ranges::max_element(owing);
            auto& source=feed.inputs[selected-owing.begin()];
            *selected-=supply;
            if(source.reader)x[address(source.reader,feed.item)]=1;
            int elapsed=0;
            bool taken=false;
            map<int,bool> chosen;
            for(auto& pickup:source.visits){
                bool reachable=true;
                for(auto [id,side]:pickup.forks){
                    auto [turn,first]=chosen.emplace(id,alternate[id]);
                    if(first)alternate[id]=!turn->second;
                    if(turn->second!=side){reachable=false;break;}
                }
                if(!reachable)continue;
                advance(pickup.ticks-elapsed);elapsed=pickup.ticks;
                if(pickup.arm&&!commands.at(pickup.arm).enabled(x))continue;
                if(pickup.pulse)x[address(pickup.pulse,feed.item)]=1;
                ++counts[pickup.group];taken=true;
                break;
            }
            longest=max(longest,elapsed);
            if(!taken)++stranded;
            for(size_t k=0;k<counts.size();++k)
                worst=max(worst,abs(counts[k]-(n+1)*feed.fractions[k]));
            advance(2);
        }
        return worst;
    }
    J run(){
        State x(slots.size()),next(x);
        map<int,Observation> results;
        int ticks=4*length;
        for(int t=0;t<ticks;++t){
            int phase=t/length,k=t%length;
            for(auto [i,q]:constants)x[i]=q;
            if(phase%2)for(auto [i,q]:high)x[i]=q;
            for(auto& [id,cmd]:commands){
                auto& v=p.probes.at(id);
                auto& obs=results[id];
                // A single acknowledged action. Held hands stay high for
                // two ticks, which must not buy a second startup charge.
                if(v.pulse&&!v.local&&obs.pulse>=0&&(t==obs.pulse||(t==obs.pulse+1&&
                    (v.kind==Probe::Counter||v.kind==Probe::Growth))))x[address(id,*v.pulse)]=1;
                if(v.arrival&&(phase==2||(v.local&&phase==0))&&k==0)x[address(v.arrival,*v.pulse)]=1;
            }
            for(auto& [id,cmd]:commands){
                auto& v=p.probes.at(id);
                auto& obs=results[id];
                bool on=cmd.enabled(x);
                if(on){
                    obs.fired=true;
                    if(v.pulse&&obs.pulse<0)obs.pulse=t+1;
                    if(phase>=2&&k>=2&&((v.kind!=Probe::Clock&&v.kind!=Probe::Outlet)||t>obs.pulse+2))obs.recovered=true;
                }
                if(v.kind==Probe::Outlet){
                    // One item crosses on the first permitted tick. Its
                    // multiplier takes one tick, then the saturating
                    // balance becomes visible to the gate one tick later.
                    obs.violation|=x[address(v.memory,{"virtual","signal-Z"})]!=obs.credit||
                                   on!=(obs.credit>0);
                    bool charged=obs.pulse>=0&&t==obs.pulse+1;
                    obs.credit=min(v.amount,wrap(obs.credit+v.increment-int64_t(charged)*v.amount));
                }
                if(v.kind==Probe::Clock){
                    // Independently compare against the accounting law.
                    // A completion first traverses the debit multiplier.
                    // A joint threshold consumes one additional gate tick.
                    bool enough=obs.credit>v.phase;
                    obs.violation|=x[address(v.memory,{"virtual","signal-T"})]!=obs.credit||
                                   on!=(v.levels.empty()?enough:obs.permit);
                    obs.permit=enough&&phase%2;
                    bool charged=obs.pulse>=0&&t==obs.pulse+1;
                    obs.credit=(obs.credit+v.increment-int64_t(charged)*v.amount)%(4LL*v.amount);
                }
                if(k!=length-1)continue;
                switch(v.kind){
                case Probe::Share:
                    if(v.local){
                        // A withdrawal emits one common credit and only
                        // its own group's debit, even on a through belt.
                        int expected=phase%2?0:v.increment-(v.debited?v.amount:0);
                        obs.violation|=on!=(expected>=0)||x[address(v.memory,{"virtual","signal-X"})]!=expected;
                        break;
                    }
                    // No arrival before the first pick. A full tail clears
                    // debt, then exactly one new arrival credits the counter.
                    obs.violation|=on!=(phase!=0);
                    if(phase==2)obs.violation|=x[address(v.memory,{"virtual","signal-X"})]!=v.increment;
                    break;
                case Probe::Outlet:break; // compared on every tick above
                case Probe::Clock:
                    if(!v.levels.empty()&&phase%2==0)obs.violation|=on;
                    break;
                case Probe::Counter:
                    obs.violation|=x[address(v.memory,{"virtual","signal-A"})]!=1||on!=(v.amount>1);
                    break;
                case Probe::Latch:
                    obs.violation|=on!=(phase==0);
                    break;
                case Probe::Stock:
                case Probe::Growth:
                    obs.violation|=on!=((phase%2!=0)==v.levels.at(0).above);
                    break;
                }
            }
            ranges::fill(next,0);
            for(auto& i:steps)i.step(x,next);
            x.swap(next);
        }
        J out={{"ticks",ticks},{"actuators",commands.size()}};
        int observed=0,pending=0,violations=0;
        for(auto& [id,v]:results){
            auto kind=p.probes.at(id).kind;
            if(v.violation){++violations;out["mismatch"].push_back(id);}
            else if(!v.fired||((kind!=Probe::Latch&&kind!=Probe::Counter)&&!v.recovered)){
                ++pending;out["unresolved"].push_back(id);
            }else ++observed;
        }
        out["observed"]=observed;out["inconclusive"]=pending;out["violations"]=violations;
        return out;
    }
};
}

J feedback(const Program& p,const J& layout){
    if(p.actuators.empty())return {};
    Graph incoming;
    for(auto& [src,dest]:p.edges)for(int target:dest)incoming[target].insert(src);
    auto components=loops(p,layout);
    int active=0,observed=0,unresolved=0,mismatch=0,maxTicks=0;
    J issues=J::array();
    for(auto& ids:components){
        auto sample=Local(p,ids,incoming).run();
        active+=int(ids.size());
        maxTicks=max(maxTicks,sample.at("ticks").get<int>());
        observed+=sample.at("observed").get<int>();
        unresolved+=sample.at("inconclusive").get<int>();
        mismatch+=sample.at("violations").get<int>();
        if(sample.contains("unresolved")||sample.contains("mismatch"))issues.push_back(move(sample));
    }
    J result={{"scope","local_response"},{"components",components.size()},{"actuators",active},
            {"static_only",p.actuators.size()-active},{"max_ticks",maxTicks},{"observed",observed},
            {"inconclusive",unresolved},{"violations",mismatch},{"details",move(issues)}};
    if(!p.feeds.empty()){
        double worst=0;
        int outside=0,stranded=0,longest=0;
        for(auto& feed:p.feeds){
            auto error=Local(p,feed.gates,incoming).shortage(feed,stranded,longest);
            worst=max(worst,error);
            // Each open meter can lead by one settled item. By flow
            // conservation the opposing group can lag by their sum.
            if(error>double(feed.fractions.size()-1)+1e-8)++outside;
        }
        result["shortage"]={{"scope","directed_unit_pulses"},{"feeds",p.feeds.size()},
            {"unclaimed",stranded},{"longest_transit_ticks",longest},
            {"arrivals",shortageArrivals},{"max_deviation",worst},{"outside_envelope",outside}};
    }
    return result;
}
}
