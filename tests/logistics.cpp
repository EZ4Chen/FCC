#include <fcc/model/circulation.hpp>
#include <fcc/model/cycle_regions.hpp>
#include <fcc/model/logistics.hpp>
#include <fcc/model/transport_decision.hpp>
#include <fcc/model/probability.hpp>
#include <iostream>

namespace {
using J=nlohmann::json;
using namespace fcc::production;
using namespace fcc::logistics;
void check(bool yes,const char* message){if(!yes)throw std::runtime_error(message);}
J item(double supply=0,double demand=0){
    return {{"kind","item"},{"supply",supply},{"demand",demand}};
}
J pin(const std::string& key,double amount){
    return {{"net",key},{"side",amount<0?"in":"out"},{"amount",std::abs(amount)}};
}
J step(const std::string& name,J ports){
    return {{"id",name},{"count",1},{"crafts",1.},{"ports",std::move(ports)}};
}
void grossPorts(){
    auto a=step("a",{pin("x",-2),pin("x",5),pin("c",-1),pin("c",1)});
    a["fuel"]={{"net","x"},{"amount",1}};
    a["ports"][1]["freshness"]={{"always_fresh",true}};
    a["crafts"]=2.;
    auto b=step("b",{pin("x",-1),pin("y",.25),pin("z",.75)});
    b["ports"][1]["draws"]=J::array({fcc::probability::Draw{1,1,0,0,1,0,.25}.encode()});
    b["ports"][2]["draws"]=J::array({fcc::probability::Draw{1,1,0,0,1,.25,1}.encode()});
    auto x=item(0,3);
    x["surplus"]=1.;
    J ir={{"nets",{{"x",x},{"c",item()},{"y",item(0,.25)},{"z",item(0,.75)}}},{"modules",{a,b}}};
    Graph g(ir);
    auto& n=g.material("x");
    check(n.sources.size()==1&&n.sinks.size()==5,"netting erased an obligation");
    std::map<Role,double> rates;
    for(int id:n.sinks)rates[g.ports[id].role]+=g.ports[id].rate;
    check(rates==std::map<Role,double>{{Role::Ingredient,5},{Role::Fuel,2},{Role::Delivery,2},{Role::Surplus,1}},
          "delivery, surplus, fuel or gross demand counted incorrectly");
    auto& product=g.ports[n.sources.front()];
    check(product.rate==10&&g.definition(ir,product).contains("freshness"),"lost product descriptor");
    for(int id:g.steps[1].ports){
        auto& v=g.ports[id];
        if(v.source())check(g.definition(ir,v)==b["ports"][v.slot],"lost shared draw identity");
    }
    auto loops=retention::circulation(g);
    check(loops.at("x").rate==6&&loops.at("c").rate==2&&loops.at("c").steps==1,
          "coincident fuel, input and catalyst did not retain gross rates");
}
void margins(){
    Margins xfer;
    Shipment sent{"x",0,1,.75},back{"x",1,0,.5};
    xfer.adjust(sent,sent.rate);xfer.adjust(back,back.rate);
    xfer.adjust(sent,-.25);
    check(xfer.residual(0,"x",10,0)==9.5&&xfer.residual(0,"x",-6,0)==-5.5&&
          xfer.residual(1,"x",-1,0)==-.5,"opposing transfers cancelled one another");
}
// Independent reference: transitive closure on the material projection,
// for every incidence pattern of two recipes and two materials.
void cycles(){
    for(int mask=0;mask<256;++mask){
        J ir={{"nets",{{"0",item()},{"1",item()}}}};
        bool reach[2][2]{};
        for(int s=0;s<2;++s){
            J ports=J::array();
            auto uses=[&](int k){return mask&(1<<(4*s+k));};
            auto makes=[&](int k){return mask&(1<<(4*s+2+k));};
            for(int i=0;i<2;++i){
                if(uses(i))ports.push_back(pin(std::to_string(i),-1));
                if(makes(i))ports.push_back(pin(std::to_string(i),1));
                for(int j=0;j<2;++j)if(uses(i)&&makes(j))reach[i][j]=true;
            }
            ir["modules"].push_back(step(std::to_string(s),ports));
        }
        auto loops=retention::circulation(ir);
        bool paired=reach[0][1]&&reach[1][0];
        for(int i=0;i<2;++i)check(loops.contains(std::to_string(i))==(reach[i][i]||paired),"false or missing cycle");
        if(loops.size()==2)check((loops.at("0").component==loops.at("1").component)==paired,"merged independent cycles");
    }
}
void cycleRegions(){
    auto a=step("a",{pin("x",-2),pin("y",1)});
    auto b=step("b",{pin("y",-1),pin("z",3)});
    auto c=step("c",{pin("z",-3),pin("x",2)});
    a["count"]=4;b["count"]=6;c["count"]=10;
    J ir={{"nets",{{"x",item()},{"y",item()},{"z",item()}}},{"modules",{a,b,c}}};
    ir["nets"]["x"]["kind"]="fluid";
    Graph g(ir);
    auto domains=retention::cycleDomains(g,retention::circulation(g));
    auto& d=domains.begin()->second;
    check(domains.size()==1&&d.simple&&d.divisor==2&&d.seconds==20,"mixed cycle lost a stage");
    check(d.materials.at("x").generated==2&&d.materials.at("z").used==3,"mixed material units");
    auto options=retention::regions(domains,{"x"});
    check(options.size()==4&&options[0].parts==1&&options[1].local==std::set<std::string>{"y","z"}&&
          options[2].local.size()==3&&options[3].local.empty(),"missing shared, hybrid or local return");
    for(auto& opt:options)check(d.admits(opt),"invalid partition proposal");
    for(auto& op:g.steps)for(int i=0;i<op.count;++i)
        check(d.cell(op,op.first+i,2)==int(i>=op.count/2),"unbalanced ordinal cut");
    ir["modules"][2]["count"]=9;
    ir["modules"][2]["ports"][1]["amount"]=1;
    ir["nets"]["x"]["supply"]=1;
    Graph loss(ir);
    auto coupled=retention::cycleDomains(loss,retention::circulation(loss));
    auto& feed=coupled.begin()->second.materials.at("x");
    check(feed.incoming==1&&!feed.closed()&&retention::regions(coupled,{}).size()==1,
          "coprime or externally replenished loop marked independent");
    ir["modules"][2]["ports"][1]["amount"]=3;
    ir["nets"]["x"]=item(0,1);
    Graph growth(ir);
    auto excess=retention::cycleDomains(growth,retention::circulation(growth));
    auto& product=excess.begin()->second.materials.at("x");
    check(product.generated-product.used==1&&product.outgoing==1&&!product.closed(),"ignored cycle export");
}
void connectivity(){
    J ir={{"nets",{{"a",item(2)},{"b",item(1)}}},{"modules",{
        step("p",J::array({pin("a",-1)})),step("q",J::array({pin("a",-1)})),
        step("r",J::array({pin("b",-1)}))}}};
    Graph g(ir);
    Transport t(g);
    auto& a=g.material("a");
    try{t.terminal(a.sinks.front(),2);throw std::runtime_error("bound to another operation");}
    catch(const std::invalid_argument&){}
    int src=t.terminal(a.sources.at(0)),left=t.terminal(a.sinks.at(0),0),right=t.terminal(a.sinks.at(1),1);
    int split=t.junction(g.index.at("a")),other=t.junction(g.index.at("a"));
    check(t.arcs.empty(),"production imposed a topology");
    t.connect(src,split,{Medium::Belt,0});
    t.connect(src,split,{Medium::Belt,1});
    t.connect(split,left,{Medium::Handling});
    t.connect(split,other,{Medium::Belt,2,Lane::A});
    t.connect(other,split,{Medium::Belt,3});
    t.connect(other,right,{Medium::Handling});
    auto& b=g.material("b");
    int second=t.terminal(b.sources.at(0)),end=t.terminal(b.sinks.at(0),2);
    t.connect(second,end,{Medium::Belt,2,Lane::B});
    std::map<int,int> visits;
    t.trace([](auto&){return true;},[&](auto& from,auto& to){
        check(from.material==to.material,"shared lanes leaked material");
        ++visits[to.machine];
    });
    check(visits==std::map<int,int>{{0,1},{1,1},{2,1}}&&t.arcs.size()==7,"parallel or cyclic reachability");
    for(auto [u,v]:{std::pair{left,split},std::pair{src,end},std::pair{split,src}}){
        try{t.connect(u,v,{Medium::Belt});throw std::runtime_error("wrong direction or material accepted");}
        catch(const std::invalid_argument&){}
    }
    try{t.connect(src,split,{Medium::Pipe});throw std::runtime_error("item through a pipe");}
    catch(const std::invalid_argument&){}
}
// Fixed representation witnesses from docs/logistics-design.md. Rates set
// the margins of G, not a frozen source-to-sink assignment in T.
void graphDecisions(){
    auto roundTrip=[](const Transport& graph){
        auto data=Decision::write(graph,true);
        auto copy=Decision::read(graph.contract,J::parse(data.dump()),true);
        check(copy.arcs.size()==graph.arcs.size()&&copy.resources==graph.resources&&
              copy.service==graph.service&&Decision::write(copy,true)==data,"lost topology on replay");
        return copy;
    };
    auto rejects=[](auto f){
        try{f();}catch(const std::exception&){return;}
        throw std::runtime_error("invalid topology accepted");
    };
    auto contract=[](std::initializer_list<int> rates,int delivery=0){
        J rows=J::array();
        for(int rate:rates)rows.push_back(step(std::to_string(rows.size()),J::array({pin("x",rate)})));
        return J{{"nets",{{"x",item(0,delivery)}}},{"modules",std::move(rows)}};
    };
    auto endpoint=[](Transport& t,int machine){return t.terminal(t.contract.steps.at(machine).ports.front(),machine);};
    auto junction=[](Transport& t,int in,int out){return t.junction(0,t.resource({Function::Distributor,in,out}));};
    auto edges=[](Transport& t){
        std::multiset<std::pair<int,int>> seen;
        t.trace([](auto&){return true;},[&](auto& a,auto& b){seen.emplace(a.machine,b.machine);});
        return seen;
    };
    { // An entire ring changes at once. A rejected permutation must not
      // partially wire an open cut, and its inverse restores every arc.
        auto ir=contract({1,1,1,-1,-1,-1});
        Graph g(ir);Transport t(g);
        for(int i=0;i<3;++i)t.connect(endpoint(t,i),endpoint(t,i+3),{Medium::Belt},false);
        auto open=Decision::write(t);
        rejects([&]{t.reconnect({0,1,2},{1,2,2});});
        check(open==Decision::write(t),"rejected ring mutated an open graph");
        t.reconnect({0,1,2},{0,1,2});
        auto original=Decision::write(t,true);
        for(auto& edge:t.arcs)edge.linked=false;
        t.reconnect({0,1,2},{1,2,0});
        check(edges(t)==std::multiset<std::pair<int,int>>{{0,4},{1,5},{2,3}},"lost joint reassignment");
        for(auto& edge:t.arcs)edge.linked=false;
        t.reconnect({0,1,2},{2,0,1});
        check(original==Decision::write(roundTrip(t),true),"inverse changed resource ownership");
    }
    { // A1. Two physical inputs, not a pair of one-input dividers.
        auto ir=contract({1,1,-1,-1});
        Graph g(ir);Transport t(g);
        int hub=junction(t,2,2);
        for(int i=0;i<2;++i){
            t.connect(endpoint(t,i),hub,{Medium::Belt,-1,Lane::Unbound,-1,i});
            t.connect(hub,endpoint(t,i+2),{Medium::Belt,-1,Lane::Unbound,i});
        }
        t.service.push_back({{hub,{{"0",0,1,4},{"2",0,7,4}}}});
        auto q=roundTrip(t);
        check(edges(q).size()==4&&q.resources.size()==1,"not a two-in two-out junction");
        auto saved=Decision::write(t);
        std::swap(ir["modules"][0],ir["modules"][2]);
        Graph moved(ir);
        auto rebuilt=Decision::read(moved,saved,true);
        check(rebuilt.nodes.at(1).machine==2&&rebuilt.service==t.service,
              "contact followed the old operation index");
        auto bad=saved;bad["links"][2][6]=0;
        rejects([&]{Decision::read(g,bad,true);});
        bad=saved;bad["resources"][0][3]=2;
        rejects([&]{Decision::read(g,bad,true);});
        bad=saved;bad["service"][0][0][1][1]=1;
        rejects([&]{Decision::read(g,bad,true);});
        q.resources.front().priority=Resource::undecided;
        auto unbound=Decision::write(q);
        rejects([&]{Decision::read(g,unbound,true);});
        q.resources.front().priority=1;
        check(Decision::write(q,true)!=saved,"priority conflated with equal service");
        q.nodes.at(1).device=0;
        rejects([&]{Decision::write(q,true);});
        q.nodes.at(1).device=-1;
        q.nodes.at(hub).exits.clear();
        rejects([&]{Decision::write(q,true);});
    }
    { // A2. Positive local injections on both branches.
        Graph g(contract({2,1,1,-2,-2}));Transport t(g);
        int fork=junction(t,1,2);
        t.connect(endpoint(t,0),fork,{Medium::Belt,-1,Lane::Unbound,-1,0});
        for(int i=0;i<2;++i){
            int local=t.junction(0);
            t.connect(fork,local,{Medium::Belt,-1,Lane::Unbound,i});
            t.connect(endpoint(t,i+1),local,{Medium::Handling});
            t.connect(local,endpoint(t,i+3),{Medium::Belt});
        }
        auto q=roundTrip(t);
        check(edges(q)==std::multiset<std::pair<int,int>>{{0,3},{0,4},{1,3},{2,4}},"lost local supply");
    }
    { // A3. Local withdrawals, then one common suffix.
        Graph g(contract({4,-1,-1,-2}));Transport t(g);
        int fork=junction(t,1,2),join=junction(t,2,1);
        t.connect(endpoint(t,0),fork,{Medium::Belt,-1,Lane::Unbound,-1,0});
        for(int i=0;i<2;++i){
            int local=t.junction(0);
            t.connect(fork,local,{Medium::Belt,-1,Lane::Unbound,i});
            t.connect(local,endpoint(t,i+1),{Medium::Handling});
            t.connect(local,join,{Medium::Belt,-1,Lane::Unbound,-1,i});
        }
        t.connect(join,endpoint(t,3),{Medium::Belt,-1,Lane::Unbound,0});
        auto q=roundTrip(t);
        check(q.nodes[join].exits.size()==1&&edges(q).size()==3,"duplicated the common suffix");
    }
    { // A4. Two physical outlets for one logical order, no extra combiner.
        Graph g(contract({6,6,-3},9));Transport t(g);
        int order=g.material("x").sinks.front();
        int mid=t.junction(0);
        t.connect(endpoint(t,0),mid,{Medium::Belt});
        t.connect(mid,endpoint(t,2),{Medium::Handling});
        t.connect(mid,t.terminal(order),{Medium::Belt});
        t.connect(endpoint(t,1),t.terminal(order),{Medium::Belt});
        auto q=roundTrip(t);
        check(q.resources.empty()&&edges(q).size()==3,"replaced two physical outlets by a merger");
    }
    { // A5. The incomplete forest can be paused with one edge still open.
        Graph g(contract({2,-2}));Transport t(g);
        int a=endpoint(t,0),b=endpoint(t,1);
        t.connect(a,b,{Medium::Belt,t.resource({Function::Conveyor})});
        int open=t.connect(a,b,{Medium::Belt,t.resource({Function::Conveyor})},false);
        auto partial=Decision::write(t);
        auto q=Decision::read(g,partial);
        rejects([&]{Decision::write(q,true);});
        q.arcs[0].linked=false;
        check(edges(q).empty(),"traversed an open edge");
        q.arcs[0].linked=q.arcs[open].linked=true;
        check(roundTrip(q).arcs.size()==2,"collapsed parallel edges");
    }
    { // A6. Different middle lanes, then two separate outputs.
        Graph g(J{{"nets",{{"x",item(1)},{"y",item(1)}}},{"modules",{
            step("sink",J::array({pin("x",-1),pin("y",-1)}))}}});
        Transport t(g);
        int belt=t.resource({Function::Conveyor});
        t.resources[belt].mount=Mount{"middle","normal",4,2,0};
        int split=t.resource({Function::Distributor,2,2,0,"x"});
        for(int i=0;i<2;++i){
            auto& m=g.materials[i];
            int start=t.junction(i),stop=t.junction(i,split);
            t.connect(t.terminal(m.sources[0]),start,{Medium::Belt});
            t.connect(start,stop,{Medium::Belt,belt,i?Lane::B:Lane::A,-1,i});
            t.connect(stop,t.terminal(m.sinks[0],0),{Medium::Belt,-1,Lane::Unbound,i});
        }
        auto q=roundTrip(t);
        check(q.resources.size()==2&&edges(q).size()==2,"mixed lanes leaked or duplicated equipment");
        q.resources[split].filter="y";
        rejects([&]{Decision::write(q,true);});
        q.resources[split].filter="x";
        q.arcs.at(4).channel.lane=Lane::A;
        rejects([&]{Decision::write(q,true);});
    }
}
void transit(){
    J ir={{"nets",{{"a",item(1)}}},{"modules",J::array({step("p",J::array({pin("a",-1)}))})}};
    Graph g(ir);
    Transport t(g);
    auto& a=g.material("a");
    int src=t.terminal(a.sources.front()),prev=src;
    for(int i=0;i<16;++i){
        int next=t.junction(g.index.at("a"));
        t.connect(prev,next,{Medium::Belt,i});
        prev=next;
    }
    int sink=t.terminal(a.sinks.front(),0);
    t.connect(prev,sink,{Medium::Handling});
    int u=t.junction(g.index.at("a")),v=t.junction(g.index.at("a"));
    t.connect(src,u,{Medium::Belt});
    t.connect(u,v,{Medium::Belt});
    t.connect(v,u,{Medium::Belt});
    int hits=0;
    t.trace([](auto&){return true;},[&](auto&,auto& to){if(to.machine==0)++hits;});
    check(hits==1&&t.arcs.size()==20,"chain or closed ring changed reachability or topology");
}
}
int main(){
    for(auto [label,test]:{std::pair{"gross ports",&grossPorts},{"margins",&margins},
                           {"cycles",&cycles},{"cycle regions",&cycleRegions},{"connectivity",&connectivity},{"decisions",&graphDecisions},{"transit",&transit}}){
        try{test();}
        catch(const std::exception& e){std::cerr<<label<<": "<<e.what()<<'\n';return 1;}
    }
}
