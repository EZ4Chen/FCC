#include "assessment/signals.hpp"
#include "assessment/program.hpp"
#include <fcc/model/rates.hpp>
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

struct Audit {
    const J& ir;
    const J& layout;
    Program p;
    map<int,set<Signal>> readers;
    map<int,const J*> constants;
    set<int> actualLogic,actualActuators;
    map<int,const J*> machines;
    int clocks=0,predicates=0;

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
            }
        }
        for(auto& r:rows(layout,"startup")){
            auto signal=material(str(r.at("material")));
            if(r.at("kind")=="fluid")reader(r.at("tank"),signal);
            else if(r.at("mode")=="request")hand(r.at("arm"),signal,1);
        }
        for(auto& r:rows(layout,"feed_shares")){
            auto signal=material(str(r.at("item")));
            belt(r.at("arrivals"),signal,0);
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
            set<int> targets;
            for(auto& [id,m]:machines)if(consumers.contains(str(m->at("id"))))targets.insert(id);
            check(r.at("minimum")==rule.at("minimum")&&targets==r.at("consumers").get<set<int>>(),r.at("reader"),"reserve contract");
        }
        set<int> paced;
        for(auto key:{"competing","protected"})for(int id:rows(inputs,key))paced.insert(id);
        bool quota=ir.value("regulation","off")=="quota";
        for(auto& [id,m]:machines){
            if(quota)for(auto& pin:m->at("ports"))if(pin.at("side")=="out"){
                auto& net=ir.at("nets").at(str(pin.at("net")));
                if(net.at("demand")>net.at("supply"))paced.insert(id);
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
        map<int,const J*> byArrival;
        if(!actual.empty())for(auto& path:layout.at("paths"))
            for(int id:path.at("assets"))byArrival[id]=&path;
        for(size_t i=0;i<actual.size();++i){
            auto& r=actual[i];
            auto& goal=expected[i];
            int incoming=r.at("arrivals"),stock=r.at("stock"),a=r.at("credit"),b=r.at("debit"),g=r.at("gate");
            for(auto key:{"arrivals","stock","item","part","total","watermark","pickups"})
                check(goal.at(key)==r.at(key),g,"pickup contract");
            auto& path=*byArrival.at(incoming);
            check(byArrival.at(stock)==&path&&path.at("key")==r.at("item"),g,"belt identity");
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
                v.memory=g;
                v.amount=total;
                v.increment=part;
                v.levels.push_back({{stock},item,r.at("watermark"),false});
            }
            check(arithmetic(a,item,"*",balance,{incoming})==part&&arithmetic(b,item,"*",balance,arms)==-total,g,"pickup balance");
            auto& c=gate(g,2,balance,true,{a,b,g});
            test(g,c.at(0),item,"<",r.at("watermark"),{stock});
            test(g,c.at(1),balance,"<",2*hands*total,{a,b,g});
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
        auto& tests=gate(b,2+int(r.contains("early_above")),on);
        test(b,tests.at(0),ev,">",r.at("period").get<int>()-1,producers);
        if(r.contains("early_above"))test(b,tests.at(1),item,">",r.at("early_above"),boxes);
        test(b,tests.back(),item,">",row.at(row.contains("open_above")?"open_above":"consume_above"),boxes,"or");
        test(arm,actuator(arm),on,">",0,{b});
        auto& v=p.probes[arm];
        v.kind=Probe::Growth;
        v.pulse=item;
        v.levels.push_back({boxes,item,row.at(row.contains("open_above")?"open_above":"consume_above"),true});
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
            group("outlets",">","open_above");
            group("consumers",">","consume_above");
            group("intake","<","stop_at");
            group("upstream","<","stop_at");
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
        inventory();
        startup();
        check(actualLogic==p.logic&&actualActuators==p.actuators,0,"unclaimed control");
        if(p.actuators.empty()&&p.wires.net.empty())return {};
        return {{"audit",{{"actuators",p.actuators.size()},{"predicates",predicates},{"clocks",clocks},
                          {"networks",p.wires.components.size()},{"combinators",p.logic.size()}}},
                {"feedback",feedback(p,layout)}};
    }
};
}

J assess(const J& ir,const J& layout,const J& entities,const J& links){
    if(!layout.contains("signal_inputs")&&rows(ir,"reserves").empty()&&ir.value("regulation","off")!="quota"&&
       rows(layout,"startup").empty()&&rows(layout,"retention").empty()&&rows(layout,"reserves").empty()&&
       !layout.contains("feed_shares")&&!layout.contains("freshness")&&
       ranges::none_of(links,[](auto& w){return w.at(1)!=5||w.at(3)!=5;})&&
       ranges::none_of(entities,[](auto& e){return e.contains("control_behavior")&&!e.at("control_behavior").contains("sections");}))
        return {};
    return Audit{ir,layout}.run(entities,links);
}
}
