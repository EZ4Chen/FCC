#include "assessment/signals.hpp"
#include "assessment/program.hpp"
#include "routing/directed_supply.hpp"
#include "routing/service.hpp"
#include <fcc/model/rates.hpp>
#include <fcc/model/sharing.hpp>
#include <cstdint>

namespace fcc::signals {
namespace {
const J& rows(const J& object,const char* key){
    static const J empty=J::array();
    return object.contains(key)?object.at(key):empty;
}
const Signal credit{"virtual","signal-T"},enable{"virtual","signal-C"},balance{"virtual","signal-X"};
const Signal latch{"virtual","signal-A"},limit{"virtual","signal-B"};
using IDs=vector<int>;

void check(bool valid,int id,string_view why){
    if(!valid)throw invalid_argument(tr("蓝图信号复核失败，实体 #","Blueprint circuit check failed at entity #")+
                                    to_string(id)+" ("+string(why)+")");
}

// A second socket identifies the physical junction even if the two legs
// meet again or carry different materials. Passive routing policies still
// apply without a control network or a pair of competing consumers.
void junctionPolicies(const J& layout,const J& entities){
    set<int> junctions;
    for(auto& path:rows(layout,"paths"))for(auto& edge:rows(path,"segments")){
        if(edge.at(2)==1)junctions.insert(edge.at(0).get<int>());
        if(edge.at(3)==1)junctions.insert(edge.at(1).get<int>());
    }
    if(junctions.empty())return;
    set<int> seen;
    for(auto& e:entities){
        int id=e.at("entity_number");
        if(!junctions.contains(id))continue;
        auto& expected=layout.at("entities").at(id-1);
        check(seen.insert(id).second&&e.at("name")==expected.at("name")&&
              e.value("quality","normal")==expected.value("quality","normal")&&
              e.value("direction",0)==expected.value("direction",0)&&!e.contains("input_priority"),
              id,"junction identity or input policy");
        if(expected.contains("filter"))
            check(e.contains("filter")&&e.at("filter")==expected.at("filter")&&
                  e.contains("output_priority")&&e.at("output_priority")==expected.at("output_priority"),
                  id,"junction separator");
        else check(!e.contains("output_priority")&&!e.contains("filter"),id,"junction output policy");
    }
    check(seen.size()==junctions.size(),0,"missing junction");
}

struct Audit {
    const J& ir;
    const J& layout;
    Program p;
    map<int,set<Signal>> readers;
    map<int,const J*> constants;
    set<int> actualLogic,actualActuators;
    map<int,const J*> machines;
    int clocks=0,predicates=0;
    int targets=0,passive=0,balanced=0,ratedDirect=0;

    Signal material(const string& key)const{
        auto& n=ir.at("nets").at(key);
        if(n.at("kind")=="fluid")return {"fluid",n.value("prototype",key)};
        return {"item",key,n.value("quality","normal")};
    }
    void reader(int id,const Signal& signal){
        readers[id].insert(signal);
    }
    void belt(int id,const Signal& signal,int mode){
        auto& cb=p.behavior(id);
        check(cb.value("circuit_read_hand_contents",false)&&cb.value("circuit_contents_read_mode",-1)==mode,id,"belt mode");
        reader(id,signal);
    }
    void hand(int id,const Signal& signal,int mode){
        auto& cb=p.behavior(id);
        check(cb.value("circuit_read_hand_contents",false)&&cb.value("circuit_hand_read_mode",-1)==mode,id,"hand mode");
        reader(id,signal);
    }
    void index(const J& entities,const J& links){
        set<pair<Port,Port>> unique;
        for(auto& w:links){
            int a=w.at(0),i=w.at(1),b=w.at(2),j=w.at(3);
            if(i==5&&j==5)continue; // copper
            Port x{a,i},y{b,j};
            check(w.size()==4&&i>=1&&i<=4&&j>=1&&j<=4&&i%2==j%2&&x!=y&&
                  unique.insert(minmax(x,y)).second,a,"connector");
            p.wires.join(a,i,b,j);
        }
        p.wires.resolve();
        set<int> known;
        for(auto& e:entities){
            int id=e.at("entity_number");
            check(id>0&&id<=int(layout.at("entities").size())&&known.insert(id).second,id,"entity identity");
            auto& installed=layout.at("entities").at(id-1);
            check(e.at("name")==installed.at("name")&&e.value("quality","normal")==installed.value("quality","normal"),
                  id,"device identity");
            if(!e.contains("control_behavior"))continue;
            auto& cb=e.at("control_behavior");
            p.behaviors[id]=&cb;
            if(cb.contains("arithmetic_conditions")||cb.contains("decider_conditions"))actualLogic.insert(id);
            if(cb.contains("circuit_condition")||cb.value("circuit_enabled",false)||cb.value("circuit_condition_enabled",false))
                actualActuators.insert(id);
            if(cb.value("read_recipe_finished",false))reader(id,signalOf(cb.at("recipe_finished_signal")));
        }
        check(known.size()==layout.at("entities").size(),0,"missing physical terminal");
        for(auto& [port,_]:p.wires.net){
            auto [id,k]=port;
            check(known.contains(id),id,"wire entity");
            check(k<=2||actualLogic.contains(id),id,"output connector");
        }
        map<string,const J*> modules;
        for(auto& m:ir.at("modules"))modules[str(m.at("id"))]=&m;
        int id=0;
        for(auto& m:layout.at("machines"))machines[++id]=modules.at(str(m.at(0)));
    }
    // Identify observations by physical terminal. No command, program
    // intent or result signature is used to infer electrical continuity.
    void sensors(){
        for(auto& r:rows(layout,"transfer_limits")){
            auto signal=material(str(r.at("item")));
            if(r.contains("source"))hand(r.at("actuator"),signal,1);
            else belt(r.at("actuator"),signal,0);
        }
        for(auto& r:rows(layout,"reserves"))reader(r.at("reader"),material(str(r.at("fluid"))));
        for(auto& r:rows(layout,"retention")){
            auto signal=material(str(r.at("material")));
            if(r.at("kind")=="fluid")reader(r.at("reader"),signal);
            else if(r.contains("refill")){
                belt(r.at("reader"),signal,2);
                if(r.contains("burner")){
                    check(p.behavior(r.at("machine")).value("read_fuel",false),r.at("machine"),"fuel reader");
                    reader(r.at("machine"),signal);
                }
            }else{
                for(int id:r.at("boxes"))reader(id,signal);
                if(r.contains("belt_reader"))belt(r.at("belt_reader"),signal,2);
                if(r.contains("growth"))hand(r.at("growth").at("arm"),signal,1);
                for(auto& cap:rows(r,"pickup_limits")){
                    int machine=cap.at("machine");
                    auto& cb=p.behavior(machine);
                    check(cb.value("read_contents",false)&&!cb.value("include_in_crafting",true),machine,"return inventory");
                    reader(machine,signal);
                }
            }
        }
        for(auto& r:rows(layout,"startup")){
            auto signal=material(str(r.at("material")));
            if(r.at("kind")=="fluid")reader(r.at("tank"),signal);
            else if(r.at("mode")=="request")hand(r.at("arm"),signal,1);
        }
        for(auto& r:rows(layout,"feed_shares")){
            auto signal=material(str(r.at("item")));
            int first=r.at("arrivals");
            auto& producers=rows(r,r.contains("withdrawals")?"withdrawals":"deposits");
            if(ranges::none_of(producers,[&](int id){return id==first;}))belt(first,signal,0);
            for(int id:producers)hand(id,signal,0);
            belt(r.at("stock"),signal,1);
            for(int id:r.at("pickups"))hand(id,signal,0);
        }
        if(layout.contains("freshness"))for(auto& [key,r]:layout.at("freshness").items()){
            for(auto& g:rows(r,"controls"))belt(g.at("reader"),material(key),2);
            if(r.contains("hatch"))for(auto& g:rows(r.at("hatch"),"intakes")){
                int id=g.at("machine");
                auto& cb=p.behavior(id);
                check(cb.value("read_contents",false)&&!cb.value("include_in_crafting",true),id,"ingredients");
                reader(id,material(key));
            }
        }
        for(auto& [id,cb]:p.behaviors){
            if(cb->value("circuit_read_hand_contents",false)||cb->value("read_fuel",false)||cb->value("read_contents",false))
                check(readers.contains(id),id,"unexpected sensor");
        }
        for(auto& [port,net]:p.wires.net){
            auto [id,k]=port;
            auto& cb=p.behavior(id);
            set<Signal> out;
            if(k<=2){
                if(readers.contains(id))out=readers.at(id);
                if(cb.contains("sections")){
                    auto& sections=cb.at("sections").at("sections");
                    check(cb.value("is_on",true)&&sections.size()==1&&sections[0].value("active",true)&&
                          sections[0].at("filters").size()==1,id,"supply");
                    auto& f=sections[0].at("filters")[0];
                    constants[id]=&f;
                    out.insert(signalOf(f));
                }
            }else if(cb.contains("arithmetic_conditions"))out.insert(signalOf(cb.at("arithmetic_conditions").at("output_signal")));
            else for(auto branch:{"outputs","else_outputs"})
                for(auto& o:rows(cb.at("decider_conditions"),branch))out.insert(signalOf(o.at("signal")));
            for(auto& signal:out)p.writers[{net,signal}].push_back(id);
        }
    }
    void expect(int id,const Signal& signal,int mask,IDs wanted){
        ranges::sort(wanted);
        check(p.sources(id,signal,mask)==wanted,id,"signal sources "+signal.name);
        for(int source:wanted)p.edges[source].insert(id);
    }
    void test(int id,const J& c,const Signal& signal,const string& op,int value,IDs from,string join="and"){
        check(signalOf(c.at("first_signal"))==signal&&c.at("comparator")==op&&
              c.at("constant")==value&&!c.contains("second_signal")&&c.value("compare_type","and")==join,id,"predicate");
        if(p.actuators.contains(id)&&signal.type!="virtual")
            p.probes[id].levels.push_back({from,signal,value,op==">"});
        expect(id,signal,colors(c,"first_signal_networks"),move(from));
        ++predicates;
    }
    const J& actuator(int id,bool requester=false){
        auto& cb=p.behavior(id);
        check(p.actuators.insert(id).second&&cb.value(requester?"circuit_condition_enabled":"circuit_enabled",false)&&
              !cb.value("connect_to_logistic_network",false),id,"enable");
        return cb.at("circuit_condition");
    }
    const J& logic(int id,const char* field){
        check(p.logic.insert(id).second,id,"shared control device");
        auto& cb=p.behavior(id);
        check(cb.contains(field)&&!(cb.contains("arithmetic_conditions")&&cb.contains("decider_conditions")),id,"logic type");
        return cb.at(field);
    }
    const J& gate(int id,int n,const Signal& signal,bool copy=false,IDs from={}){
        auto& d=logic(id,"decider_conditions");
        auto& outs=d.at("outputs");
        check(d.at("conditions").size()==size_t(n)&&outs.size()==1&&rows(d,"else_outputs").empty(),id,"gate arity");
        auto& o=outs.at(0);
        check(signalOf(o.at("signal"))==signal&&o.value("copy_count_from_input",true)==copy,id,"gate output");
        if(copy)expect(id,signal,colors(o,"networks"),move(from));
        else check(o.at("constant")==1,id,"gate level");
        return d.at("conditions");
    }
    int arithmetic(int id,Signal input,string op,Signal output,IDs from){
        auto& v=logic(id,"arithmetic_conditions");
        check(v.at("operation")==op&&signalOf(v.at("first_signal"))==input&&
              signalOf(v.at("output_signal"))==output&&!v.contains("second_signal"),id,"arithmetic");
        expect(id,input,colors(v,"first_signal_networks"),move(from));
        return v.at("second_constant");
    }
    void pace(int id,int target,const J& predicate){
        auto& cb=p.behavior(id);
        auto source=p.sources(target,credit,colors(predicate,"first_signal_networks"));
        check(source.size()==1&&cb.value("read_recipe_finished",false),id,"clock receiver");
        int clock=source.front(),supply=0,debit=0;
        auto& counter=p.behavior(clock).at("arithmetic_conditions");
        auto pins=p.sources(clock,credit,colors(counter,"first_signal_networks"));
        for(int v:pins)if(v!=clock){
            if(constants.contains(v))supply=v;
            else debit=v;
        }
        check(supply&&debit,id,"clock feedback");
        int inc=constants.at(supply)->at("count");
        auto event=signalOf(cb.at("recipe_finished_signal"));
        int64_t cost=-int64_t(arithmetic(debit,event,"*",credit,{id}));
        int period=arithmetic(clock,credit,"%",credit,{clock,supply,debit});
        check(cost>0&&inc>0&&inc<=cost&&period==4*cost,id,"credit conservation");
        auto& row=layout.at("machines").at(id-1);
        auto& m=*machines.at(id);
        double desired=row.at(2).get<double>()*(1+m.at("bonus").get<double>());
        double actual=60.*inc/cost;
        check(rates::atMost(actual,desired)&&desired-actual<desired*.0001,id,"completion rate");
        int phase=int(cost*row.at(1).get<int>()/m.at("count").get<int>());
        test(target,predicate,credit,">",phase,{clock});
        auto& probe=p.probes[id];
        probe.kind=Probe::Clock;
        probe.pulse=event;
        probe.memory=clock;
        probe.amount=int(cost);
        probe.increment=inc;
        probe.phase=phase;
        ++clocks;
    }
    void transfers(){
        const Signal z{"virtual","signal-Z"};
        for(auto& r:rows(layout,"transfer_limits")){
            int id=r.at("actuator"),cost=r.at("cost"),cap=r.at("balance"),clock=r.at("clock");
            int inc=r.at("increment"),debit=r.at("debit");
            auto key=str(r.at("item"));
            auto signal=material(key);
            check(inc>0&&debit>0&&constants.contains(clock)&&constants.at(clock)->at("count")==inc&&
                  constants.at(clock)->value("quality","")=="normal",id,"transfer increment");
            auto& d=logic(cap,"decider_conditions");
            auto& pass=d.at("outputs");
            auto& stop=d.at("else_outputs");
            check(d.at("conditions").size()==1&&pass.size()==1&&signalOf(pass[0].at("signal"))==z&&
                  pass[0].value("copy_count_from_input",true)&&stop.size()==1,cap,"transfer saturation");
            check(signalOf(stop[0].at("signal"))==z&&!stop[0].value("copy_count_from_input",true)&&
                  stop[0].at("constant")==debit,cap,"transfer cap");
            test(cap,d.at("conditions")[0],z,"<",debit,{cost,cap,clock});
            if(r.contains("source")){
                int src=r.at("source"),prev=r.at("previous"),pulse=r.at("pickup"),permit=r.at("gate");
                const Signal g{"virtual","signal-G"};
                check(arithmetic(prev,signal,"*",signal,{id})==-1,prev,"previous hand");
                auto& cond=gate(pulse,1,signal,true,{id,prev});
                test(pulse,cond[0],signal,">",0,{id,prev});
                check(arithmetic(cost,signal,"*",z,{pulse})==-debit,cost,"pickup debit");
                auto& rule=logic(permit,"decider_conditions");
                auto& out=rule.at("outputs");
                check(rule.at("conditions").size()==1&&out.size()==1&&rows(rule,"else_outputs").empty()&&
                      signalOf(out[0].at("signal"))==g&&!out[0].value("copy_count_from_input",true)&&
                      out[0].at("constant")==-1,permit,"pickup permission");
                test(permit,rule.at("conditions")[0],z,">",0,{cost,cap,clock});
                auto& arm=actuator(id);
                check(signalOf(arm.at("first_signal"))==signal&&arm.at("comparator")==">"&&
                      signalOf(arm.at("second_signal"))==g,id,"finish current swing");
                expect(id,g,3,{permit});
                ++predicates;
                bool direct=false;
                int drops=0;
                for(auto& path:layout.at("paths"))if(path.at("key")==key){
                    if(path.contains("direct")&&path.at("direct")[0]==src)direct=true;
                    for(auto& tap:path.at("taps"))if(tap[0]==src&&tap[3]>0){
                        double expected=tap[3],actual=60.*inc/debit;
                        check(tap[2]==id&&rates::atMost(actual,expected)&&expected-actual<expected*.0001,
                              id,"spill allocation");
                        ++drops;
                    }
                }
                check(direct&&drops==1,id,"ambiguous spill");
                continue;
            }
            check(arithmetic(cost,signal,"*",z,{id})==-debit,cost,"outlet pulse");
            test(id,actuator(id),z,">",0,{cap});
            auto& probe=p.probes[id];
            probe.kind=Probe::Outlet;
            probe.memory=cap;
            probe.pulse=signal;
            probe.increment=inc;
            probe.amount=debit;
            auto port=ranges::find_if(layout.at("ports"),[&](auto& v){
                return v.at("role")=="output"&&v.at("item")==key&&v.at("entity_id")==to_string(id);
            });
            check(port!=layout.at("ports").end(),id,"missing metered outlet");
            double expected=port->at("required_rate"),actual=60.*inc/debit;
            check(rates::atMost(actual,expected)&&expected-actual<expected*.0001,id,"net outlet rate");
        }
    }
    void machinesAndTanks(const J& inputs){
        map<int,map<int,pair<Signal,int>>> thresholds;
        map<string,const J*> rules;
        for(auto& r:rows(layout,"reserves")){
            string key=str(r.at("fluid"));
            int tank=r.at("reader");
            check(rules.emplace(key,&r).second,tank,"duplicate reserve");
            for(int id:r.at("consumers"))check(thresholds[id].emplace(tank,pair{material(key),r.at("minimum").get<int>()}).second,id,"duplicate threshold");
        }
        for(auto& rule:rows(ir,"reserves")){
            auto& r=*rules.at(str(rule.at("fluid")));
            set<string> consumers=rule.at("consumers");
            set<int> recipients;
            for(auto& [id,m]:machines)if(consumers.contains(str(m->at("id"))))recipients.insert(id);
            check(r.at("minimum")==rule.at("minimum")&&recipients==r.at("consumers").get<set<int>>(),r.at("reader"),"reserve contract");
        }
        set<int> paced;
        for(auto key:{"competing","protected"})for(int id:rows(inputs,key))paced.insert(id);
        bool quota=ir.value("regulation","off")=="quota";
        for(auto& [id,m]:machines){
            if(quota)for(auto& pin:m->at("ports"))if(pin.at("side")=="out"){
                auto& net=ir.at("nets").at(str(pin.at("net")));
                if(net.at("demand")<=net.at("supply"))continue;
                ++targets;
                if(rates::atMost(inputs.at("capacity").at(id-1),layout.at("machines").at(id-1).at(2)))++passive;
                paced.insert(id);
                break;
            }
            if(paced.contains(id)&&rates::atMost(inputs.at("capacity").at(id-1),layout.at("machines").at(id-1).at(2)))paced.erase(id);
            if(!thresholds.contains(id)&&!paced.contains(id))continue;
            auto& todo=thresholds[id];
            auto& direct=actuator(id);
            int receiver=id;
            bool clock=paced.contains(id);
            int n=int(todo.size())+int(clock);
            auto inspect=[&](const J& c){
                auto signal=signalOf(c.at("first_signal"));
                if(signal==credit&&clock){
                    pace(id,receiver,c);
                    clock=false;
                    return;
                }
                auto src=p.sources(receiver,signal,colors(c,"first_signal_networks"));
                check(src.size()==1&&todo.contains(src[0]),receiver,"tank identity");
                auto [expected,q]=todo.at(src[0]);
                test(receiver,c,expected,">",q,src);
                if(receiver!=id)p.probes[id].levels.push_back({src,expected,q,true});
                todo.erase(src[0]);
            };
            if(n==1)inspect(direct);
            else{
                auto src=p.sources(id,enable,colors(direct,"first_signal_networks"));
                check(src.size()==1,id,"enable source");
                receiver=src[0];
                test(id,direct,enable,">",0,src);
                for(auto& c:gate(receiver,n,enable))inspect(c);
            }
            check(!clock&&todo.empty(),id,"missing predicate");
        }
    }
    void shares(const J& inputs){
        auto& expected=rows(inputs,"picks");
        auto& actual=rows(layout,"feed_shares");
        check(expected.size()==actual.size(),0,"pickup coverage");
        map<pair<int,string>,const J*> byArrival;
        if(!actual.empty())for(auto& path:layout.at("paths"))
            for(int id:path.at("assets"))byArrival[{id,str(path.at("key"))}]=&path;
        for(size_t i=0;i<actual.size();++i){
            auto& r=actual[i];
            auto& goal=expected[i];
            int incoming=r.at("arrivals"),stock=r.at("stock"),a=r.at("credit"),b=r.at("debit"),g=r.at("gate");
            for(auto key:{"arrivals","stock","item","part","total","watermark","pickups"})
                check(goal.at(key)==r.at(key),g,"pickup contract");
            auto& path=*byArrival.at({stock,str(r.at("item"))});
            bool local=r.contains("withdrawals");
            auto& producers=rows(r,local?"withdrawals":"deposits");
            check(rows(goal,"deposits")==rows(r,"deposits")&&rows(goal,"withdrawals")==rows(r,"withdrawals")&&
                  !(local&&r.contains("deposits")),g,"belt identity");
            IDs arrivals;
            for(int id:producers){
                check(ranges::any_of(path.at("taps"),[&](auto& t){return t.at(2)==id&&
                    (local?t.at(3)<0:t.at(3)>0);}),id,"measurement identity");
                arrivals.push_back(id);
            }
            if(ranges::find(arrivals,incoming)==arrivals.end()){
                check(!local&&byArrival.at({incoming,str(r.at("item"))})==&path,g,"arrival identity");
                arrivals.push_back(incoming);
            }
            auto item=material(str(r.at("item")));
            int part=r.at("part"),total=r.at("total"),hands=goal.at("hands");
            IDs arms=r.at("pickups");
            for(int arm:arms){
                check(ranges::any_of(path.at("taps"),[&](auto& t){return t.at(2)==arm&&t.at(3)<0;}),arm,"pickup identity");
                test(arm,actuator(arm),balance,">",-1,{g});
                auto& v=p.probes[arm];
                v.kind=Probe::Share;
                v.pulse=item;
                v.arrival=incoming;
                v.local=local;
                v.debited=local&&ranges::find(arms,incoming)!=arms.end();
                v.memory=g;
                v.amount=total;
                v.increment=part;
                v.levels.push_back({{stock},item,r.at("watermark"),false});
            }
            check(arithmetic(a,item,"*",balance,arrivals)==part&&arithmetic(b,item,"*",balance,arms)==-total,g,"pickup balance");
            auto& c=gate(g,2,balance,true,{a,b,g});
            test(g,c.at(0),item,"<",r.at("watermark"),{stock});
            // Reconstruct the measured passage independently of the
            // controller. A branch on the other side of a fork cannot
            // enlarge the credit window of this group.
            physical::DirectedSupply span;
            map<int,int> nodes;
            if(!local){
                for(auto& step:path.at("passage")){
                    int asset=step.at(0),parent=step.at(1);
                    check(!nodes.contains(asset)&&(!parent||nodes.contains(parent)),asset,"credit passage");
                    nodes[asset]=span.add(parent?nodes.at(parent):-1,asset,step.at(3),step.at(2));
                }
                for(auto& t:path.at("taps")){
                    double rate=t.at(3);
                    (rate>0?span.deposits:span.draws).push_back({nodes.at(t.at(1)),t.at(0),t.at(2),abs(rate)});
                }
            }
            double flight=span.outstanding({arrivals.begin(),arrivals.end()},{arms.begin(),arms.end()});
            int ceiling=physical::DirectedSupply::creditLimit(hands,total,flight);
            check(r.at("ceiling")==ceiling,g,"pickup transit window");
            test(g,c.at(1),balance,"<",ceiling,{a,b,g});
        }
    }
    // Rebuild each claim from the installed withdrawals, independently
    // of the proposed control list. A correct circuit for the wrong set
    // of users, or a priority output on an equal fork, is not a proof.
    void distribution(const J& entities){
        auto mode=ir.value("signals","auto");
        if(mode!="strong"&&!layout.contains("signal_inputs"))return;
        auto stock=retention::derive(ir);
        sharing::Destinations destinations;
        auto feeds=sharing::feeds(ir,stock,destinations);
        if(feeds.empty())return;
        map<int,const J*> actual,meters;
        for(auto& e:entities)actual[e.at("entity_number")]=&e;
        for(auto& m:rows(layout,"feed_shares"))for(int id:m.at("pickups"))meters[id]=&m;
        map<string,int> index;
        int i=0;
        for(auto& m:ir.at("modules"))index[str(m.at("id"))]=i++;
        using Goal=sharing::Claim;
        auto networkOf=[&](const J& path){
            sharing::Passage graph;
            auto order=path.at("assets").get<IDs>();
            map<int,size_t> rank;
            for(int id:order)rank.emplace(id,rank.size());
            for(auto& e:path.at("segments")){
                int a=e.at(0),b=e.at(1);
                check(rank.at(a)<rank.at(b)&&e.at(4)>=0,a,"invalid network arc");
                graph.connect(a,b,e.at(4));
            }
            for(auto& t:path.at("taps"))if(t.at(3)>0)graph.inject(t.at(1),t.at(2));
            graph.propagate(order);
            return graph;
        };
        // Reconstruct the physical consumer sets from exported contacts.
        // A meter cannot validate itself by declaring its own customers.
        sharing::Consumers bound;
        if(!destinations.split.empty()){
            vector<int> owners(machines.size()+1);
            for(auto& [id,row]:machines)owners.at(id)=index.at(str(row->at("id")));
            vector<sharing::Destinations::Leg> legs;
            map<int,string> outlets;
            for(auto& port:layout.at("ports"))if(port.at("role")=="output"){
                auto key=str(port.at("item"));
                auto& net=ir.at("nets").at(key);
                if(net.at("demand")>net.value("surplus",0.))outlets.emplace(stoi(str(port.at("entity_id"))),key);
            }
            for(auto& path:layout.at("paths")){
                auto key=str(path.at("key"));
                if(stock.contains(key)||ir.at("nets").at(key).at("kind")=="fluid")continue;
                if(path.contains("segments")){
                    auto graph=networkOf(path);
                    map<int,int> ownersByArm;
                    for(auto& t:path.at("taps"))if(t.at(3)>0)ownersByArm[t.at(2)]=t.at(0);
                    for(auto& t:path.at("taps"))if(t.at(3)<0){
                        auto& leg=legs.emplace_back(sharing::Destinations::Leg{key,{},{t.at(0).get<int>()}});
                        for(int arm:graph.origins.at(t.at(1)))leg.from.insert(ownersByArm.at(arm));
                    }
                    continue;
                }
                sharing::Destinations::Stream stream{legs,key};
                if(path.contains("direct")){
                    stream.put(path.at("direct").at(0));
                    stream.take(path.at("direct").at(1));
                }else for(auto& t:path.at("taps"))if(int id=t.at(0);id>0){
                    if(t.at(3)>0)stream.put(id);
                    else stream.take(id);
                }
                // Branches only contain pickups. All preceding trunk
                // injections can reach an outlet on that same trunk.
                for(int id:path.at("assets"))if(auto it=outlets.find(id);it!=outlets.end()&&it->second==key){
                    stream.take(sharing::Destinations::outlet);
                    break;
                }
            }
            bound=destinations.bind(owners,legs);
        }
        struct Draw {double rate=0;set<int> arms;set<int> outputs;};
        // A material key alone does not imply contention. Only outlets
        // drawing on the same producer inventory can bypass one another.
        using Source=pair<string,int>;
        map<Source,set<Goal>> served;
        set<Source> direct;
        map<Source,sharing::Entitlement> outlets;
        for(auto& path:layout.at("paths")){
            auto key=str(path.at("key"));
            if(!feeds.contains(key)||(stock.contains(key)&&!path.value("released",false))||
               ir.at("nets").at(key).at("kind")=="fluid")continue;
            if(path.contains("direct")){
                auto& link=path.at("direct");
                auto& users=feeds.at(key);
                auto it=users.find(index.at(str(machines.at(link.at(1))->at("id"))));
                if(it!=users.end()){
                    Source src{key,link.at(0)};
                    direct.insert(src);
                    served[src].emplace(it->second,bound,link.at(1).get<int>());
                }
                continue;
            }
            map<Goal,Draw> demand;
            map<int,int> rank,leaf;
            for(int id:path.at("assets"))rank.emplace(id,int(rank.size()));
            bool through=false,inlet=false;
            int outlet=0;
            double total=0;
            for(auto& port:layout.at("ports"))if(port.at("item")==key&&rank.contains(stoi(str(port.at("entity_id"))))){
                through|=port.contains("continuation");
                if(port.at("role")=="input")inlet=true;
                else{
                    outlet=stoi(str(port.at("entity_id")));
                    double q=port.at("required_rate");
                    demand[{key}].rate+=q;
                    total+=q;
                }
            }
            bool local=through||path.value("released",false);
            for(auto& b:rows(path,"branches"))for(int id:b.at("assets"))leaf[id]=b.at("splitter");
            vector<Goal> order;
            set<int> deposits;
            int lastSource=-1,firstPickup=int(rank.size());
            sharing::SupplyCuts cuts;
            bool routed=path.contains("segments");
            sharing::Passage graph;
            if(routed)graph=networkOf(path);
            for(auto& t:path.at("taps")){
                int id=t.at(0),arm=t.at(2),pos=t.at(1);
                double q=t.at(3);
                int cut=leaf.contains(pos)?leaf.at(pos):pos;
                if(q>0){
                    if(mode=="strong"&&!stock.contains(key))cuts.inject();
                    lastSource=max(lastSource,rank.at(cut));
                    deposits.insert(arm);
                    continue;
                }
                firstPickup=min(firstPickup,rank.at(cut));
                total-=q;
                Goal goal{key};
                if(id>0){
                    auto it=feeds.at(key).find(index.at(str(machines.at(id)->at("id"))));
                    if(it==feeds.at(key).end())continue;
                    goal=Goal(it->second,bound,id);
                    goal=routed?graph.claim(goal,pos,-q,mode=="strong"):cuts.draw(goal);
                }
                auto& d=demand[goal];
                if(d.arms.empty())order.push_back(goal);
                d.rate-=q;
                d.arms.insert(arm);
                d.outputs.insert(leaf.contains(pos)?leaf.at(pos):0);
            }
            if(routed)graph.attribute(path.at("assets").get<IDs>(),graph.obligations);
            for(auto& tap:path.at("taps"))if(tap.at(3)>0&&tap.at(0)>0){
                Source src{key,tap.at(0)};
                auto& goals=served[src];
                sharing::Entitlement reached;
                if(routed)reached=graph.obligations[tap.at(1)];
                else for(auto& [goal,d]:demand)reached.add(goal,d.rate);
                for(auto& [goal,q]:reached.rates)goals.insert(goal);
                auto [it,fresh]=outlets.try_emplace(src,move(reached));
                check(mode!="strong"||fresh||it->second.equivalent(reached),src.second,"uncontrolled shared inventory");
            }
            if(demand.size()<2)continue;
            int common=0;
            if(routed){
                auto ids=path.at("assets").get<IDs>();
                if(graph.separated(ids)){
                    balanced+=int(graph.forks.size());
                    for(auto& [_,d]:demand)for(int id:d.arms)check(!meters.contains(id),id,"duplicate allocation");
                    continue;
                }
                common=max(graph.commonSuffix(ids),lastSource+1);
            }
            auto& branches=rows(path,"branches");
            if(ranges::any_of(branches,[](auto& b){return b.value("balanced",false);})){
                // A boundary withdrawal has no pickup arm. It owns the
                // remaining trunk only if the exported path ends there.
                if(outlet){
                    check(!leaf.contains(outlet)&&path.at("assets").back()==outlet,outlet,"split outlet");
                    demand.at(Goal{key}).outputs.insert(0);
                }
                map<int,double> loads;
                for(auto& [_,d]:demand){
                    check(d.outputs.size()==1,0,"split delivery");
                    loads[*d.outputs.begin()]+=d.rate;
                }
                map<int,int> first;
                for(auto& tap:path.at("taps"))if(tap.at(3)<0){
                    int pos=tap.at(1);
                    first.try_emplace(leaf.contains(pos)?leaf.at(pos):0,rank.at(pos));
                }
                map<int,double> rest{{0,total}};
                for(auto& b:branches){
                    int id=b.at("splitter");
                    auto& e=*actual.at(id);
                    check(b.value("balanced",false)&&!e.contains("output_priority")&&!e.contains("filter")&&
                          e.value("direction",0)==layout.at("entities").at(id-1).value("direction",0),id,"splitter policy");
                    int owner=leaf.contains(id)?leaf.at(id):0;
                    check(lastSource<rank.at(id)&&rest.contains(owner)&&!rest.contains(id)&&
                          (!first.contains(owner)||rank.at(id)<first.at(owner)),id,"splitter ancestry");
                    rest[owner]*=.5;
                    rest[id]=rest.at(owner);
                    ++balanced;
                }
                check(loads.size()==rest.size(),0,"trunk share");
                for(auto [id,share]:rest)check(loads.contains(id)&&rates::atMost(share,loads.at(id))&&
                    rates::atMost(loads.at(id),share),id,"splitter ratio");
                if(demand.size()==loads.size()){
                    for(auto& [_,d]:demand)for(int id:d.arms)check(!meters.contains(id),id,"duplicate allocation");
                    continue;
                }
            }
            FeedProbe probe{material(key)};
            IDs arrivals;
            map<int,size_t> group;
            set<int> withdrawals;
            for(auto& [_,d]:demand)withdrawals.insert(d.arms.begin(),d.arms.end());
            unsigned residual=0;
            for(auto& goal:order){
                auto& d=demand.at(goal);
                int arm=*d.arms.begin();
                if(!meters.contains(arm)){
                    check(mode!="strong"&&(mode!="auto"||goal==order.back()),arm,"uncontrolled upstream withdrawal");
                    ++residual;
                    continue;
                }
                auto& m=*meters.at(arm);
                int gate=m.at("gate"),incoming=m.at("arrivals");
                check(m.at("pickups").get<set<int>>()==d.arms,gate,"delivery membership");
                check(rank.at(m.at("stock"))<=firstPickup,gate,"downstream stock bypasses upstream quota");
                if(routed)check(rank.at(m.at("stock"))>=common,gate,"stock outside common suffix");
                double fraction=d.rate/total;
                check(abs(m.at("part").get<double>()/m.at("total").get<double>()-fraction)<=1.e-10,gate,"delivery share");
                IDs sensors=rows(m,local?"withdrawals":"deposits");
                if(local)
                    check(withdrawals==set<int>(sensors.begin(),sensors.end())&&withdrawals.contains(incoming),
                          gate,"local withdrawal cut");
                else if(sensors.empty())
                    check(lastSource<rank.at(incoming)&&rank.at(incoming)<=firstPickup&&
                          rank.at(incoming)>=common,gate,"common input cut");
                else check(set<int>(sensors.begin(),sensors.end())==deposits&&
                           (inlet?rank.contains(incoming):deposits.contains(incoming)),gate,"complete deposit cut");
                if(!local&&!deposits.contains(incoming))sensors.push_back(incoming);
                check(arrivals.empty()||arrivals==sensors,gate,"different arrival cuts");
                arrivals=move(sensors);
                for(int id:d.arms){
                    group[id]=probe.fractions.size();
                    probe.gates.push_back(id);
                }
                probe.fractions.push_back(fraction);
            }
            if(probe.fractions.empty()||mode=="minimal")continue;
            if(order.size()<demand.size())++residual;
            if(residual){
                double left=1;
                for(auto fraction:probe.fractions)left-=fraction;
                probe.fractions.push_back(left);
            }
            if(probe.fractions.size()<2)continue;
            // Reconstruct a directed graph over the observed belt cut,
            // deposits, junctions and taps. Entity order alone would
            // incorrectly connect sibling branches to one another.
            physical::DirectedSupply network;
            map<int,int> node;
            map<int,int> priority,alternating;
            for(auto& b:branches)(b.value("balanced",false)?alternating:priority)[b.at("splitter")]=b.at("assets").front();
            for(auto& row:rows(path,"passage")){
                int asset=row.at(0),parent=row.at(1);
                check(rank.contains(asset)&&!node.contains(asset)&&(!parent||node.contains(parent)),asset,"passage order");
                int before=parent?node.at(parent):-1;
                check(row.at(3)>0&&row.at(2)>=0&&(!parent||row.at(2)>=network.stops.at(before).seconds),
                      asset,"passage timing");
                // No blocking in this isolated pulse experiment. A priority
                // takeoff is open, so this pulse cannot also visit onward.
                if(priority.contains(parent)&&priority.at(parent)!=asset)before=-1;
                node[asset]=network.add(before,asset,row.at(3),row.at(2));
                if(row.size()>4)for(auto& edge:row.at(4)){
                    int other=edge.at(0);
                    check(routed&&node.contains(other)&&other!=parent&&edge.at(1)>=0&&edge.at(2)>0,
                          asset,"invalid additional inlet");
                    network.join(node.at(asset),node.at(other),edge.at(1),edge.at(2));
                }
            }
            map<int,pair<int,double>> injections;
            double unmeasured=total;
            for(auto& tap:path.at("taps"))if(tap.at(3)>0&&(local||ranges::find(arrivals,tap.at(2).get<int>())!=arrivals.end())){
                double amount=tap.at(3);
                injections[tap.at(2)]={tap.at(1),amount};
                unmeasured-=amount;
            }
            if(local){
                arrivals.clear();
                for(auto& [id,_]:injections)arrivals.push_back(id);
                if(inlet)arrivals.push_back(path.at("assets").front());
            }
            for(int reader:arrivals){
                auto [start,rate]=injections.contains(reader)?injections.at(reader):pair{reader,unmeasured};
                check(rate>0&&node.contains(start),reader,"unbound arrival reader");
                auto& input=probe.inputs.emplace_back(FeedProbe::Input{local?0:reader,rate});
                auto visit=[&](int stop,int arm){
                    check(node.contains(stop),stop,"unbound withdrawal");
                    auto delay=network.travel(node.at(start),node.at(stop));
                    if(delay<0)return;
                    bool metered=group.contains(arm);
                    if(!metered&&!residual)return;
                    input.visits.push_back({int(ceil(60*delay-1.e-9)),metered?arm:0,
                                            metered?group.at(arm):probe.fractions.size()-1,
                                            metered||(local&&withdrawals.contains(arm))?arm:0});
                    if(!alternating.empty()){
                        auto& forks=input.visits.back().forks;
                        for(int n=node.at(stop);n!=node.at(start);n=network.stops[n].parent){
                            auto& child=network.stops[n];
                            int id=network.stops[child.parent].asset;
                            if(alternating.contains(id))forks.emplace_back(id,child.asset==alternating.at(id));
                        }
                        ranges::reverse(forks);
                    }
                };
                for(auto& tap:path.at("taps"))if(tap.at(3)<0)visit(tap.at(1),tap.at(2));
                if(outlet)visit(outlet,0);
                ranges::stable_sort(input.visits,{},&FeedProbe::Visit::ticks);
            }
            p.feeds.push_back(move(probe));
        }
        for(auto& src:direct)if(served.at(src).size()>1){
            if(ranges::any_of(rows(layout,"transfer_limits"),[&](auto& r){
                return r.value("source",0)==src.second&&r.at("item")==src.first;
            }))continue;
            check(mode!="strong",src.second,"uncontrolled shared direct output");
            ++ratedDirect;
        }
    }
    void growth(const J& row,const Signal& item,IDs boxes){
        auto& r=row.at("growth");
        int a=r.at("counter"),b=r.at("gate"),arm=r.at("arm");
        IDs producers=r.at("machines");
        auto ev=signalOf(p.behavior(producers.at(0)).at("recipe_finished_signal"));
        producers.push_back(a);
        auto& count=gate(a,1,ev,true,producers);
        test(a,count.at(0),item,"=",0,{arm});
        const Signal on{"virtual","signal-check"};
        bool reserve=r.contains("free_reserve");
        auto& tests=gate(b,2+int(r.contains("early_above"))+int(reserve),on);
        test(b,tests.at(0),ev,">",r.at("period").get<int>()-1,producers);
        if(reserve){
            auto visible=boxes;
            for(int machine:r.at("machines"))visible.push_back(machine);
            check(r.at("free_reserve")>0&&row.contains("direct_fresh"),b,"unfunded expansion");
            test(b,tests.at(1),item,">",r.at("free_reserve").get<int>()+r.at("period").get<int>()/2-1,visible);
        }
        if(r.contains("early_above"))test(b,tests.at(1+int(reserve)),item,">",r.at("early_above"),boxes);
        auto& outlets=rows(row,"outlets");
        bool external=std::find(outlets.begin(),outlets.end(),arm)!=outlets.end();
        int threshold=row.at(external?"open_above":"consume_above");
        if(external)check(r.contains("early_above")&&r.at("early_above")>=threshold,b,"unguarded growth export");
        test(b,tests.back(),item,">",threshold,boxes,"or");
        test(arm,actuator(arm),on,">",0,{b});
        auto& v=p.probes[arm];
        v.kind=Probe::Growth;
        v.pulse=item;
        v.levels.push_back({boxes,item,threshold,true});
    }
    void inventory(){
        for(auto& r:rows(layout,"retention")){
            auto item=material(str(r.at("material")));
            int sensor=r.at("reader");
            if(r.at("kind")=="fluid"){
                int id=r.at("pump");
                test(id,actuator(id),item,">",r.at("open_above"),{sensor});
                continue;
            }
            IDs boxes;
            int pilot=0;
            if(r.contains("refill")){
                boxes={sensor};
                if(r.contains("burner")){
                    boxes.push_back(r.at("machine"));
                    int burner=r.at("burner");
                    test(burner,actuator(burner),item,"≤",1,{r.at("machine")});
                }
                int arm=r.at("refill");
                test(arm,actuator(arm),item,"≤",r.at("minimum"),boxes);
            }else boxes=r.at("boxes").get<IDs>();
            if(r.contains("growth")){
                growth(r,item,boxes);
                pilot=r.at("growth").at("arm");
            }
            auto group=[&](const char* key,string op,const char* value){
                for(int id:rows(r,key))if(id!=pilot)test(id,actuator(id),item,op,r.at(value),boxes);
            };
            for(auto& cap:rows(r,"pickup_limits")){
                int id=cap.at("arm");
                test(id,actuator(id),item,"<",cap.at("below"),{cap.at("machine")});
            }
            if(r.contains("withdrawal_bound"))check(r.at("open_above").get<int>()+1>=
                r.at("minimum").get<int>()+r.at("withdrawal_bound").get<int>(),sensor,"unsafe concurrent release");
            group("outlets",">","open_above");
            group("consumers",">","consume_above");
            group("intake","<","stop_at");
            group("upstream","<","stop_at");
            if(r.contains("refill_service")&&r.at("refill_service").contains("below")){
                auto& refill=r.at("refill_service");
                int id=refill.at("arm");
                test(id,actuator(id),item,"<",refill.at("below"),{r.at("belt_reader")});
            }
            if(r.contains("belt_reader"))boxes.push_back(r.at("belt_reader"));
            for(auto& v:rows(r,"stages")){
                int id=v.at("arm");
                test(id,actuator(id),item,">",v.at("above"),boxes);
            }
        }
        if(layout.contains("freshness"))for(auto& [key,r]:layout.at("freshness").items()){
            for(auto& v:rows(r,"controls")){
                int id=v.at("machine");
                test(id,actuator(id),material(key),"<",v.at("below"),{v.at("reader")});
            }
            if(r.contains("hatch"))for(auto& v:rows(r.at("hatch"),"intakes")){
                int id=v.at("arm");
                test(id,actuator(id),material(key),"<",v.at("below"),{v.at("machine")});
            }
        }
    }
    void startup(){
        for(auto& r:rows(layout,"startup")){
            if(r.value("mode","")=="manual")continue;
            int id=r.at("indicator");
            auto item=material(str(r.at("material")));
            auto& d=logic(id,"decider_conditions");
            auto& c=d.at("conditions");
            check(c.size()==2,id,"startup predicates");
            auto level=[&](const J& output,const Signal& signal,int q){
                check(signalOf(output.at("signal"))==signal&&!output.value("copy_count_from_input",true)&&
                      output.at("constant")==q,id,"startup level");
            };
            if(r.at("kind")=="fluid"){
                test(id,c[0],item,">",r.at("threshold").get<int>()-1,{r.at("tank")});
                test(id,c[1],latch,">",0,{id},"or");
                for(bool on:{true,false}){
                    auto& out=d.at(on?"outputs":"else_outputs");
                    check(out.size()==1,id,"latch");
                    level(out[0],on?latch:limit,1);
                }
                int pump=r.at("pump");
                test(pump,actuator(pump),limit,">",0,{id});
                auto& v=p.probes[pump];
                v.kind=Probe::Latch;
                v.levels.push_back({{r.at("tank")},item,r.at("threshold").get<int>()-1,true});
                continue;
            }
            int arm=r.at("arm"),box=r.at("box");
            p.edges[box].insert(arm);
            for(int target:{arm,box}){
                auto& v=p.probes[target];
                v.kind=Probe::Counter;
                v.amount=r.at("count");
                v.memory=id;
                if(target==arm)v.pulse=item;
            }
            test(id,c[0],item,">",0,{arm});
            test(id,c[1],item,"=",1,{arm,id});
            for(auto target:{arm,box}){
                auto& condition=actuator(target,target==box);
                check(signalOf(condition.at("first_signal"))==latch&&signalOf(condition.at("second_signal"))==limit&&
                      condition.at("comparator")=="<",target,"startup count");
                expect(target,latch,colors(condition,"first_signal_networks"),{id});
                expect(target,limit,colors(condition,"second_signal_networks"),{id});
                ++predicates;
            }
            for(bool bump:{true,false}){
                auto& out=d.at(bump?"outputs":"else_outputs");
                check(out.size()==3+size_t(bump),id,"counter outputs");
                for(int i:{0,1}){
                    auto& signal=i?item:latch;
                    check(signalOf(out[i].at("signal"))==signal&&out[i].value("copy_count_from_input",true),id,"counter memory");
                    expect(id,signal,colors(out[i],"networks"),{i?arm:id});
                }
                level(out[2],limit,r.at("count"));
                if(bump)level(out[3],latch,1);
            }
        }
    }
    J run(const J& entities,const J& wires){
        index(entities,wires);
        sensors();
        auto& inputs=rows(layout,"signal_inputs");
        machinesAndTanks(inputs);
        shares(inputs);
        distribution(entities);
        transfers();
        inventory();
        startup();
        check(actualLogic==p.logic&&actualActuators==p.actuators,0,"unclaimed control");
        if(p.actuators.empty()&&p.wires.net.empty()&&!targets&&!balanced&&!ratedDirect)return {};
        J report={{"audit",{{"actuators",p.actuators.size()},{"predicates",predicates},{"clocks",clocks},
                          {"rated_direct_sources",ratedDirect},
                          {"quota_targets",targets},{"capacity_limited",passive},{"balanced_forks",balanced},
                          {"networks",p.wires.components.size()},{"combinators",p.logic.size()}}}};
        if(!p.actuators.empty())report["feedback"]=feedback(p,layout);
        return report;
    }
};
}

J assess(const J& ir,const J& layout,const J& entities,const J& links){
    junctionPolicies(layout,entities);
    if(ir.value("signals","auto")!="strong"&&!layout.contains("signal_inputs")&&
       rows(ir,"reserves").empty()&&ir.value("regulation","off")!="quota"&&
       rows(layout,"startup").empty()&&rows(layout,"retention").empty()&&rows(layout,"reserves").empty()&&
       !layout.contains("feed_shares")&&!layout.contains("freshness")&&
       ranges::none_of(links,[](auto& w){return w.at(1)!=5||w.at(3)!=5;})&&
       ranges::none_of(entities,[](auto& e){return e.contains("control_behavior")&&!e.at("control_behavior").contains("sections");}))
        return {};
    return Audit{ir,layout}.run(entities,links);
}
}
