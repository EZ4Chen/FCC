#include <fcc/compiler.hpp>
#include <fcc/model/retention.hpp>
#include <iostream>

namespace {
using fcc::J;
void check(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}

// Synthetic batches. The material names, rates, and machine counts must
// not matter to the reachability test.
J item(double supply=0.,double demand=0.){
    return {{"kind","item"},{"supply",supply},{"demand",demand},{"stack_size",50}};
}
J pin(const char* name,double rate,double chance=1.){
    J p={{"net",name},{"side",rate<0?"in":"out"},{"amount",std::abs(rate)}};
    if(chance<1)p["probability"]=chance;
    return p;
}
J row(const char* id,int count,J ports){
    return {{"id",id},{"count",count},{"crafts",1.},{"ports",std::move(ports)}};
}
J circuit(){
    return {{"schema","factorycc.production.v1"},
            {"nets",{{"ore",item(1.)},{"A",item(0,1.1)},{"B",item()}}},
            {"modules",J::array({
                row("refine",2,{pin("ore",-1),pin("A",.1,.1),pin("B",.9,.9)}),
                row("grow",7,{pin("A",-6),pin("A",7),pin("B",-1),pin("B",.1)})})}};
}
void run(){
    auto s=circuit();
    auto ir=fcc::lower(s);
    auto& fill=ir.at("accumulation").at("B");
    check(!ir.contains("startup")&&fill.at("material")=="A"&&fill.at("batch")==6&&
          fill.at("required")==217,"a positive return needs only one statistically sized starter lot");
    check(ir.at("nets")==s.at("nets")&&fcc::lower(ir)==ir,"steady contract");
    ir["accumulation"]["B"]["required"]=1;
    bool rejected=false;
    try{fcc::lower(ir);}catch(const std::exception&){rejected=true;}
    check(rejected,"tampered buffer");
    auto ore=s;
    ore["modules"][0]["ports"]={pin("ore",-1),pin("A",.007,.007),pin("B",.993,.993)};
    ore["modules"][1]["ports"]={pin("A",-40),pin("A",41),pin("B",-5),pin("B",2)};
    check(fcc::lower(ore).at("accumulation").at("B").at("required")==10395,"rare 40-unit lot");
    auto boosted=ore;
    boosted["modules"][0]["bonus"]=.2;
    boosted["modules"][0]["ports"]={pin("ore",-1),pin("A",.0084,.007),pin("B",1.1916,.993)};
    auto cold=fcc::lower(boosted);
    check(!cold.contains("startup")&&cold.at("accumulation").at("B").at("required")==10395,
          "productivity gives more trials, not bigger individual drops");
    ore["modules"][0]["ports"][2]=pin("B",1.986,.993);
    check(fcc::lower(ore).at("accumulation").at("B").at("required")==20790,"two units per common roll");
    auto manual=s;
    manual["modules"][0]["ports"][1]["variable_amount"]=true;
    auto first=fcc::lower(manual).at("startup").at(0);
    check(first.at("line")=="grow"&&first.at("shared")==true&&first.at("count")==6,"unknown yield requires a seed");
    check(first.at("blocked_sources")==J::array({{{"line","refine"},{"stock","B"}}}),"source held by stock");
    auto loose=s;
    loose["nets"]["B"]["demand"]=.1;
    check(!fcc::lower(loose).contains("startup")&&!fcc::lower(loose).contains("accumulation"),"outlet can drain the co-product");
    loose=s;
    loose["modules"].push_back(row("drain",1,J::array({pin("B",-.1)})));
    check(!fcc::lower(loose).contains("startup"),"independent drain");
    loose["modules"].back()["ports"].push_back(pin("A",-.1));
    check(fcc::lower(loose).contains("accumulation"),"drain needs the seed");
    // Turning the common output into an intermediate buys storage
    // only. It cannot remove the start dependency of its final sink.
    loose=s;
    loose["nets"]["C"]=item();
    loose["modules"][1]["ports"][2]=pin("C",-1);
    loose["modules"][1]["ports"][3]=pin("C",.1);
    loose["modules"].push_back(row("convert",1,{pin("B",-.9),pin("C",.9)}));
    check(fcc::lower(loose).contains("startup"),"a blocked downstream sink cannot drain the sibling");
    loose["nets"]["C"]["demand"]=.1;
    check(!fcc::lower(loose).contains("startup"),"a reachable outlet can drain the chain");
    loose["nets"]["C"]["demand"]=0.;
    loose["modules"].push_back(row("consume",1,J::array({pin("C",-.1)})));
    check(!fcc::lower(loose).contains("startup"),"reachable disposal can drain the chain");
    // The rare product can itself be a precursor. Once A has been
    // supplied, the running loop consumes B and unblocks refining.
    loose=s;
    loose["nets"]["precursor"]=item();
    loose["modules"][0]["ports"][1]=pin("precursor",.1,.1);
    loose["modules"].push_back(row("finish",1,{pin("precursor",-.1),pin("A",.1)}));
    auto indirect=fcc::lower(loose);
    check(indirect.contains("startup"),"a rare precursor must reach the first lot");
    auto& primer=indirect.at("startup");
    check(primer.size()==1&&primer[0].at("material")=="A"&&primer[0].at("count")==6&&
          primer[0].at("blocked_sources")==first.at("blocked_sources"),"trace a blocked precursor to its source");
    loose["nets"]["B"]["demand"]=.1;
    check(!fcc::lower(loose).contains("startup"),"an independent outlet frees the precursor");
    loose=s;
    loose["modules"].push_back(row("second",1,{pin("ore",-1),pin("A",.05,.05)}));
    check(!fcc::lower(loose).contains("startup"),"ungated source");
    loose=s;
    loose["nets"]["A"]["supply"]=.1;
    check(!fcc::lower(loose).contains("startup"),"external feed");
    loose=s;
    loose["modules"][0]["ports"][2]=pin("B",.9);
    check(fcc::lower(loose).at("startup")[0].at("blocked_sources")[0].at("capacity")==true,
          "sibling can fill without a stop signal");
    loose=s;
    loose["modules"][1]["ports"][1]=pin("A",6);
    check(!fcc::lower(loose).at("startup").at(0).contains("shared"),"equal return");
    loose["modules"][1]["ports"][1]=pin("A",7,.5);
    check(!fcc::lower(loose).at("startup").at(0).contains("shared"),"random return");
    loose["modules"][1]["ports"][1]=pin("A",7);
    loose["modules"][1]["bonus"]=.25;
    check(!fcc::lower(loose).at("startup").at(0).contains("shared"),"productivity is not a first craft");
    loose["modules"][1]["ports"][1]["exempt"]=6;
    check(fcc::lower(loose).contains("accumulation"),"exempt catalyst");
    loose=s;
    loose["modules"].erase(0);
    loose["nets"]["B"]["supply"]=.9;
    loose["nets"]["A"]={{"kind","fluid"},{"temperature",35.},{"supply",0.},{"demand",1.}};
    first=fcc::lower(loose).at("startup")[0];
    check(first.at("temperature")==35.&&first.at("material")=="A"&&first.at("working")==42&&first.at("margin")==6,
          "liquid primer");
    loose=s;
    loose["modules"].erase(0);
    auto dual=fcc::lower(loose).at("startup");
    check(dual.size()==2&&!dual[0].contains("shared")&&!dual[1].contains("shared"),"both inputs needed");
    J fluid={{"kind","fluid"},{"temperature",25.},{"supply",0.},{"demand",0.}};
    loose["nets"]={{"C",fluid},{"D",fluid},{"M",item()}};
    loose["modules"]={row("first",2,{pin("C",-20),pin("D",20)}),
                      row("middle",4,{pin("D",-5),pin("M",1)}),
                      row("last",6,{pin("M",-1),pin("C",5)})};
    loose["modules"][1]["crafts"]=4.;
    loose["modules"][2]["crafts"]=4.;
    auto starts=fcc::lower(loose).at("startup");
    auto& v=starts[0];
    check(starts.size()==1&&v.at("material")=="C"&&v.at("working")==90&&v.at("margin")==20&&
          v.at("steps")==3&&v.at("wave")==40,"multi-step liquid cycle");
    auto loops=retention::circulation(loose);
    check(retention::cutoff("C",loops.at("C"),25000,20,{})==6270,"one additional batch");
    loose["nets"]["C"]["demand"]=.1;
    auto rules=retention::derive(loose);
    check(retention::cutoff("C",loops.at("C"),25000,20,rules)==110&&rules.at("C").minimum==110,
          "protect shared output before first release");
    rules.at("C").minimum=89;
    rejected=false;
    try{retention::cutoff("C",loops.at("C"),25000,20,rules);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"valve cannot release the seed");
    loose["nets"]={{"A",item()},{"B",item()}};
    loose["modules"]={row("make",1,{pin("A",-1),pin("B",1)}),row("return",1,{pin("B",-5),pin("A",5)})};
    loose["modules"][0]["crafts"]=5.;
    starts=fcc::lower(loose).at("startup");
    check(starts.size()==1&&starts[0].at("count")==7,"multi-batch solid return");
    loose["nets"]["R"]=item(1.);
    loose["nets"]["X"]=item();
    loose["modules"].push_back(row("split",1,{pin("R",-1),pin("X",.9,.9),pin("A",.1,.1)}));
    loose["modules"].push_back(row("sink",1,{pin("A",-1),pin("X",-1)}));
    starts=fcc::lower(loose).at("startup");
    check(starts.size()==1&&starts[0].at("line")=="make"&&starts[0].at("blocked_sources")[0].at("stock")=="X",
          "an unrelated consumer must not receive the starting lot");
}
}
int main(){
    try{run();}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
