#include <fcc/service.hpp>
#include <iostream>

namespace {
using namespace fcc;
void check(bool pass,const char* what){if(!pass)throw runtime_error(what);}

// Two hands share one source and one destination. A third competes for stock.
// The arbitrary planned workload must not participate in either inventory law.
pair<J,J> fixture(){
    J contract=J::parse(R"({
      "materials":[{"id":"m","kind":"item","prototype":"parts","quality":"fine"}],
      "equipment":{"installed":[{"entity":21,"group":"arms"},{"entity":22,"group":"arms"},{"entity":23,"group":"arms"}]},
      "boundary":{"ports":[]},"assessment":{"window_ticks":60},
      "production":{"operations":[
        {"recipe":"make","recipe_quality":"fine","machines":[{"entity":10,"load":3}],"ports":[{"side":"out","net":"m"}]},
        {"recipe":"use","recipe_quality":"fine","machines":[{"entity":20,"load":4}],"ports":[{"side":"in","net":"m"}]}
      ]}
    })");
    J report=J::parse(R"({
      "warmup":{"end_tick":120},"end_tick":300,
      "service_trace":{"schema":"factorybench.service.v1","perishable":{},
       "arms":[{"id":21,"pick":10,"drop":20,"hand":2,"variable":false},
               {"id":22,"pick":10,"drop":20,"hand":1,"variable":false},
               {"id":23,"pick":10,"drop":30,"hand":3,"variable":false}],
       "belts":[{"id":30,"outputs":[],"edges":[]}],
       "machines":[
         {"id":10,"recipe":"make","quality":"fine","products":[{"type":"item","name":"parts","amount":4}],
           "ready":{},"productivity":0,"quality_effect":0},
         {"id":20,"recipe":"use","quality":"fine","ingredients":[{"type":"item","name":"parts","amount":3}],"ready":{"m":12}}
       ]}})");
    auto& tr=report["service_trace"];
    for(int i=0;i<=3;++i){
        J s={{"tick",120+i*60}};
        for(auto name:{"10","20"})
            s["machines"][name]={{"input",J::object()},{"output",J::object()},{"active",false},{"finished",3*i}};
        for(auto [name,n]:map<string,int>{{"21",6},{"22",3},{"23",3}})
            s["arms"][name]={{"picked",{{"m",i*n}}},{"released",{{"m",i*n}}},{"held",J::object()}};
        tr["samples"].push_back(s);
    }
    tr["initial"]=tr["samples"].front();
    tr["initial"]["tick"]=1;
    return {contract,report};
}
J firstCut(const J& d){return d.at("total").at("cuts").at(0);}
void ledgerTests(){
    auto [c,r]=fixture();
    const auto d=service::diagnose(c,r);
    auto cut=firstCut(d);
    check(d.at("windows").size()==3&&cut.at("sources").size()==1,"shared source counted twice");
    check(cut.at("released")==J::array({24,30})&&cut.at("completed")==J::array({7,11}),"wrong endpoint bound");
    check(cut.at("competing_ceiling_at_plan")==6&&cut.at("competing_pickups")==9,"wrong competing ceiling");
    auto hidden=r;
    for(auto& end:hidden["service_trace"]["samples"]){
        end["machines"]["20"].erase("finished");
        end["machines"]["20"].erase("active");
        for(auto h:{"21","22"})end["arms"].erase(h);
    }
    const auto blind=firstCut(service::diagnose(c,hidden));
    check(blind.at("verification")=="not_observed"&&!blind.contains("observed")&&
          blind.at("completed")==cut.at("completed")&&blind.at("released")==cut.at("released"),
          "hidden target leaked into a bound");
    c["production"]["operations"][1]["machines"][0]["load"]=0.1;
    check(firstCut(service::diagnose(c,r)).at("completed")==cut.at("completed"),"circular production assumption");
    auto wrong=r;
    wrong["service_trace"]["samples"][3]["machines"]["20"]["finished"]=12;
    auto conflict=firstCut(service::diagnose(c,wrong));
    check(conflict.contains("unresolved")&&!conflict.contains("completed"),"unverified stock published");
    auto prob=r;
    prob["service_trace"]["machines"][0]["products"][0]["independent_probability"]=0.5;
    auto unknown=service::diagnose(c,prob);
    check(unknown.at("total").at("cuts").empty()&&!unknown.at("unresolved").empty(),"probability treated as fixed");
    auto noEvidence=r;
    noEvidence["service_trace"]["samples"][1]["arms"].erase("23");
    const auto partial=service::diagnose(c,noEvidence);
    check(partial.at("windows").at(0).at("cuts").at(0).contains("unresolved")&&
          firstCut(partial).at("completed")==cut.at("completed"),"missing window not isolated");
    auto missing=r;
    missing["service_trace"].erase("initial");
    const auto steady=service::diagnose(c,missing);
    check(steady.at("startup").contains("unavailable")&&firstCut(steady).at("completed")==cut.at("completed"),
          "missing cold evidence masked steady windows");
    missing["service_trace"]["samples"][0]["machines"]["20"].erase("input");
    check(firstCut(service::diagnose(c,missing)).contains("unresolved"),"missing inventory treated as empty");
    auto variable=r;
    variable["service_trace"]["arms"][0]["variable"]=true;
    check(service::diagnose(c,variable).at("unresolved")[0].at("reason")=="variable_hand_limit","variable hand");
    auto impossible=hidden;
    impossible["service_trace"]["samples"][3]["machines"]["20"]["input"]["m"]=31;
    check(firstCut(service::diagnose(c,impossible)).contains("unresolved"),"negative batch starts");
    check(service::diagnose(c,J::object()).contains("unavailable"),"absent readings");
}

void supplyTests(){
    auto [c,r]=fixture();
    auto& tr=r["service_trace"];
    // The second hand takes from the belt served by the competing arm.
    tr["arms"][1]["pick"]=30;
    for(int i=0;i<=3;++i){
        auto& a=tr["samples"][i]["arms"]["23"];
        a["picked"]["m"]=a["released"]["m"]=6*i;
    }
    auto mix=service::diagnose(c,r);
    auto direct=firstCut(mix);
    check(direct.at("other_released")==9&&direct.at("completed")==J::array({8,10})&&
          mix.at("startup").at("dependencies").empty(),"mixed direct and belt input");

    // Replace the belt input with an independent, smaller producer.
    tr["arms"][1]["pick"]=11;
    auto op=c["production"]["operations"][0];
    op["recipe"]="make-smaller";
    op["machines"][0]["entity"]=11;
    c["production"]["operations"].push_back(op);
    auto live=tr["machines"][0];
    live["id"]=11;
    live["recipe"]="make-smaller";
    live["products"][0]["amount"]=1;
    tr["machines"].push_back(live);
    tr["initial"]["machines"]["11"]=tr["initial"]["machines"]["10"];
    for(auto& s:tr["samples"])s["machines"]["11"]=s["machines"]["10"];
    auto multi=service::diagnose(c,r);
    auto both=firstCut(multi);
    check(both.at("sources").size()==2&&both.at("completed")==J::array({7,11})&&
          both.at("observed").at("picked")==27&&multi.at("startup").at("dependencies").empty(),
          "multiple writers counted incorrectly");
}

J firstPool(const J& contract,const J& report){
    return service::diagnose(contract,report).at("competition").at("total").at("stores").at(0);
}
void competitionTests(){
    auto [c,r]=fixture();
    auto& trace=r["service_trace"];
    auto& log=trace["competition"]["10"];
    log["materials"]=J::array({"m"});
    for(int i=0;i<9;++i){
        log["pulses"].push_back(J::array({121+20*i,1,4}));
        log["pulses"].push_back(J::array({123+20*i,1,0,21,22,23}));
    }
    const auto expected=firstPool(c,r);
    check(expected.at("items")[0].at("total_pick")==36&&
          expected.at("items")[0].at("verification")=="within_bounds","pool accounting");
    check(expected.at("joint_receipts")=="none"&&expected.at("receivers").size()==1&&
          expected.at("receivers")[0].at("released")==J::array({18,27}),"duplicate receiver threshold");
    auto hidden=r;
    for(auto& endpoint:hidden["service_trace"]["samples"]){
        for(auto& h:endpoint["arms"]){h.erase("picked");h.erase("released");}
        endpoint["machines"]["20"].erase("finished");
    }
    const auto blind=firstPool(c,hidden);
    auto estimates=expected.at("receivers");
    estimates[0].erase("observed_release");
    estimates[0].erase("observed_completed");
    check(blind.at("items")[0].at("verification")=="not_observed"&&
          blind.at("receivers")==estimates,"read withheld pickup identities");
    auto low=c;
    low["production"]["operations"][1]["machines"][0]["load"]=1;
    const auto smaller=firstPool(low,r);
    check(smaller.at("items")==expected.at("items")&&smaller.at("joint_receipts")=="all","plan affected grants");
    auto alternate=r;
    alternate["service_trace"]["arms"][1]["pick"]=30;
    alternate["service_trace"]["competition"]["10"]["pulses"]=J::array();
    for(int i=0;i<9;++i){
        auto& pulses=alternate["service_trace"]["competition"]["10"]["pulses"];
        pulses.push_back(J::array({121+20*i,1,4}));
        pulses.push_back(J::array({123+20*i,1,0,21,23}));
    }
    for(int i=0;i<=3;++i){
        auto& a=alternate["service_trace"]["samples"][i]["arms"]["23"];
        a["picked"]["m"]=a["released"]["m"]=6*i;
    }
    check(firstPool(c,alternate).at("receivers").empty(),"assigned full demand despite alternate feed");
    auto box=r;
    auto boxContract=c;
    boxContract["production"]["operations"].erase(0);
    box["service_trace"]["machines"].erase(0);
    for(int i=0;i<=3;++i)box["service_trace"]["samples"][i]["boxes"]["10"]["m"]=36-12*i;
    check(firstPool(boxContract,box).at("items")==expected.at("items"),"shared chest lost stock");
    log["pulses"][0][2]=3;
    auto conflict=service::diagnose(c,r);
    check(firstPool(c,r).at("unresolved")=="competition_source_balance"&&
          firstCut(conflict).at("verification")=="matched","S3 conflict contaminated S1");
    log["truncated"]=true;
    check(firstPool(c,r).at("unresolved")=="pulse_limit","partial record used");
}

void startupTests(){
    auto [c,r]=fixture();
    auto& tr=r["service_trace"];
    tr["machines"][0]["output_slots"]=1;
    tr["machines"][1]["input_slots"]=2;
    tr["stacks"]={{"m",10}};
    auto a=service::diagnose(c,r).at("startup");
    check(!a.at("dependencies")[0].contains("capacity_upper"),"space bound despite competing outlet");
    check(a.at("first")[1].at("not_before")==12&&a.at("first")[1].at("latest").is_null(),"unproved response");

    // No other outlet. Count goods in both endpoints and in flight once.
    tr["arms"].erase(2);
    c["equipment"]["installed"].erase(2);
    tr["machines"][1]["ingredients"][0]["amount"]=7;
    tr["initial"]["machines"]["10"]["output"]["m"]=1;
    tr["initial"]["arms"]["21"]["held"]["m"]=1;
    tr["initial"]["machines"]["20"]["input"]["m"]=1;
    tr.erase("samples");
    auto edge=service::diagnose(c,r).at("startup").at("dependencies").at(0);
    check(edge.at("required_first")==1&&edge.at("initial")==3,"initial goods");
    check(edge.at("capacity_upper")==40&&edge.at("vacant_upper")==37,"space counted twice");
    auto huge=r;
    auto& large=huge["service_trace"];
    constexpr uint64_t limit=4294967295ULL;
    large["stacks"]["m"]=limit;
    large["machines"][0]["output_slots"]=limit;
    large["machines"][1]["input_slots"]=1;
    check(service::diagnose(c,huge).at("startup").at("dependencies")[0].at("capacity_upper")==
          limit*limit+limit+10,"large inventory product");
    large["machines"][1]["input_slots"]=limit;
    check(service::diagnose(c,huge).at("startup").at("unavailable")=="inventory_range","overflowing slot sum");
    tr["initial"]["arms"]["21"]["held"]=J::object();
    check(service::diagnose(c,r).at("startup").at("dependencies").at(0).at("required_first")==2,"held stock ignored");

    // A possible feed from a belt invalidates unique-source precedence.
    tr["arms"][1]["pick"]=30;
    c["boundary"]["ports"].push_back({{"role","input"},{"material","m"},{"entity",30}});
    check(service::diagnose(c,r).at("startup").at("dependencies").empty(),"alternative feed lost");
}
} // namespace

int main(int argc,char** argv){
    try{
        if(argc==2){
            // Read-only reproduction of an isolated FB run without running the game again.
            auto root=std::filesystem::path(argv[1]);
            auto raw=fcc::readFile(root/"request.json");
            auto request=fcc::parse(raw),report=fcc::parse(fcc::readFile(root/"report.json"));
            check(report.at("request_digest")==fcc::sha256(raw)&&report.at("identity")==request.at("identity"),"identity");
            std::cout<<fcc::service::diagnose(request,report).dump(2)<<'\n';
            return 0;
        }
        ledgerTests();
        supplyTests();
        competitionTests();
        startupTests();
        std::cout<<"Service bounds OK\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
