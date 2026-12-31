#include "assessment/natural.hpp"
#include <iostream>
using namespace fcc;

namespace {
J fixture(){
    J layout;
    for(auto k:{"quota_wires","reserves","startup","retention","shipments"})layout[k]=J::array();
    auto& ir=layout["ir"];
    auto& items=ir["hardware"]["items"];
    items["road"]={{"kind","belt"},{"speed",15}};
    items["gripper"]={{"kind","arm"},{"pickup",{0,-1}},{"drop",{0,1.2}},{"rotation",.021},
                       {"extension",.05},{"hand",3},{"full",false},{"chase",true}};
    // Two independent clocks and two different ingredient ratios. No game
    // recipes, and no predicted service requirements in the test fixture.
    for(int i=0;i<2;++i){
        string op="op"+to_string(i);
        layout["machines"].push_back({op,0,0.5});
        layout["installed_crafts"].push_back(1.);
        J row={{"id",op},{"refill",{{"factor",1.15},{"minimum",2},{"maximum",40},
            {"extra",true},{"multiplier",0}}}};
        int belt=3+2*i,arm=belt+1;
        for(int j=0;j<2;++j){
            string net=op+to_string(j);
            int lot=1+i*j;
            ir["nets"][net]={{"stack_size",50}};
            row["input_inventory"]["slots"]=2;
            row["input_inventory"]["items"][net]=50;
            row["ports"].push_back({{"net",net},{"side","in"},{"amount",lot}});
            layout["ports"].push_back({{"entity_id",to_string(belt)},{"item",net},
                {"role","input"},{"lane",j?"right":"left"},{"rate",7.5},{"capacity",7.5},{"required_rate",lot*.5}});
            J path={{"assets",J::array({belt})},{"key",net}};
            path["taps"].push_back({i+1,belt,arm,-lot*.5});
            layout["paths"].push_back(move(path));
        }
        ir["modules"].push_back(move(row));
    }
    layout["entities"]=J::array({J::object(),J::object()});
    for(int i=0;i<2;++i){
        layout["entities"].push_back({{"name","road"},{"position",{{"x",i*4},{"y",0}}},{"direction",4}});
        layout["entities"].push_back({{"name","gripper"},{"position",{{"x",i*4},{"y",1}}}});
    }
    return layout;
}
}
int main(){
    try{
        auto l=fixture();
        J spec={{"ticks",18000}};
        auto fast=assessment::natural(l,spec,true);
        spec["reuse"]=false;
        auto plain=assessment::natural(l,spec,true);
        ensure(fast.at("cycles").size()==2&&fast.at("work")<plain.at("work"),"no independent cycle reuse");
        for(auto key:{"changes","crafts","finished","choices","events"})
            ensure(fast.at(key)==plain.at(key),"invalid period projection");
        // Conservation at every drop. Clock advances only on new inputs or finishes.
        map<int,pair<string,int>> held;
        map<string,int> counts;
        for(auto& e:fast.at("changes")){
            int id=e.at(1),now=e.at(3),before=e.at(4);
            auto& h=held[id];
            auto key=str(e.at(2));
            ensure(h.second==before&&(!before||key==h.first),"preempted grip");
            if(!now)counts[key]+=before;
            else ensure(now==before+1&&now<=3,"invalid hand");
            h={key,now};
        }
        for(auto& e:fast.at("crafts")){
            int m=e.at(1).get<int>()-1;
            for(int j:{0,1})
                ensure(counts["op"+to_string(m)+to_string(j)]>=e.at(2).get<int>()*(1+m*j),"fabricated stock");
        }
        ensure(!fast.at("crafts").empty(),"no service");
        // Each input has one physical recipe slot. Its measured capacity can
        // span many ordinary stacks and is shared by both sides of a belt.
        auto multi=l;
        auto& op=multi["ir"]["modules"][0];
        op["ports"][0]["amount"]=7;
        multi["ir"]["nets"]["op00"]["stack_size"]=2;
        op["input_inventory"]["items"]["op00"]=9;
        multi["ports"][0]["required_rate"]=3.5;
        multi["paths"][0]["taps"][0][3]=-3.5;
        auto model=assessment::natural(multi,spec,true);
        ensure(model.at("finished").at("1")>0&&model.at("inventory").at("1").at("op00").at("capacity")==9,
               "large recipe lot ignored");
        auto invalid=multi;
        invalid["ir"]["modules"][0]["input_inventory"]["items"]["op00"]=6;
        ensure(assessment::natural(invalid).at("status")=="unresolved","capacity below lot");
        invalid["ir"]["modules"][0].erase("input_inventory");
        ensure(assessment::natural(invalid).at("status")=="unresolved","guessed input inventory");
        // Replace the two half-belt contacts with dedicated two-sided belts.
        for(int i=0;i<2;++i){
            auto& port=multi["ports"][i];
            port.erase("lane");
            port["rate"]=port["capacity"]=15.;
        }
        multi["entities"].push_back(multi["entities"][2]);
        multi["entities"].push_back(multi["entities"][3]);
        multi["entities"][6]["position"]["x"]=2;
        multi["entities"][7]["position"]["x"]=2;
        multi["ports"][1]["entity_id"]="7";
        multi["paths"][1]["assets"][0]=7;
        multi["paths"][1]["taps"][0][1]=7;
        multi["paths"][1]["taps"][0][2]=8;
        auto dedicated=assessment::natural(multi,{{"ticks",6000}},true);
        ensure(dedicated.at("finished").at("1")>0&&!dedicated.at("full_loaders").get<bool>(),
               "missing dedicated contact");
        int moved=0;
        for(auto& e:dedicated.at("changes"))
            if(e[2]=="op00"&&e[3]==0)moved+=e[4].get<int>();
        ensure(moved<=350,"duplicated planned supply");
        auto unknown=l;
        unknown["ir"]["hardware"]["items"]["gripper"].erase("chase");
        ensure(assessment::natural(unknown).at("status")=="unresolved","invented tracking rule");
        l["shipments"].push_back({"product",1,2,1.});
        ensure(assessment::natural(l).at("status")=="unresolved","ignored competing supply");
        return 0;
    }catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
}
