#include <fcc/compiler.hpp>
#include <fcc/economy.hpp>
#include <fcc/bench.hpp>
#include "physical_fixture.hpp"
#include <iostream>
#include <limits>
#include <numeric>

namespace {
using namespace fcc;
using test::Physical;
Result run(const J& ir){
    Compiler compiler({});
    auto plan=compiler.prepare(ir);
    Progress progress{[](auto){},[](bool,int){},{}};
    auto result=compiler.compile(plan,plan.form.at("settings"),"static",progress);
    if(result.summary.contains("delivery_selection")){
        auto& comparison=result.summary.at("delivery_selection");
        auto& baseline=comparison.at("compared").front().at("nominal");
        auto& full=result.summary.at("delivery_timing").at("nominal").at("minimum_fulfillment");
        ensure(baseline==comparison.at("baseline_nominal")&&full>=baseline,
               "a supply perturbation displaced a better nominal delivery");
        bool selected=false;
        double reference=numeric_limits<double>::infinity();
        for(auto& row:comparison.at("compared")){
            ensure(row.at("preserves_nominal")==bool(row.at("nominal")>=baseline),
                   "reported nominal qualification disagrees with the observation");
            if(!row.at("competitive").get<bool>())continue;
            ensure(row.at("preserves_nominal").get<bool>(),"ineligible candidate set the startup reference");
            reference=min(reference,row.at("last_first_seconds").get<double>());
            selected|=row.at("sig")==result.summary.at("sig")&&row.at("nominal")==full;
        }
        ensure(selected&&comparison.at("startup_reference_seconds")==reference,
               "delivery selection or reference came from a dominated observation");
    }
    for(auto key:{"attempts","feasible_seen","unique_layouts","valid","paired_attempts","paired_valid","local_variants",
                  "branches","equipment_limited","route_splits","route_cut_checks","route_cut_expansions","diagnostics"})
        ensure(result.summary.at("profile").at(key)==result.profile.at(key),"service lost search evidence");
    auto replay=compiler.verify(result.design,"static",progress);
    ensure(result.layout==replay.layout&&result.code==replay.code,"layout or blueprint changed on replay");
    return result;
}
J item(double in=0.,double out=0.){
    return {{"kind","item"},{"supply",in},{"demand",out},{"stack_size",100}};
}
J pin(const char* key,double amount){
    return {{"net",key},{"amount",abs(amount)},{"side",amount>0?"out":"in"}};
}
J plant(const J& hw){
    return {{"schema","factorycc.production.v1"},{"hardware",hw},{"mods",hw.at("mods")},{"name","test"},
            {"planet","nauvis"},{"delivery","belt"},{"fixed_machines",false},
            {"optimization",{{"seed",0},{"islands",2},{"rounds",1},{"samples",2},{"workers",2},{"passes",32},{"guide","off"}}}};
}
J device(int tier,double speed,double bonus,int watts,J upgrades=J::array()){
    return {{"machine","assembling-machine-"+to_string(tier)},{"speed",speed},{"bonus",bonus},
            {"watts",watts},{"electric",true},{"recipe_finished",true},{"inventory",4},{"size",{3,3}},{"module_slots",tier==3?4:2},
            {"machine_type","assembling-machine"},{"fluid_ports",J::array()},{"upgrades",move(upgrades)}};
}
J upgrade(const char* name,int n){
    return J::array({{{"name",name},{"quality","normal"},{"count",n}}});
}
// Electric furnace without internal upgrades, measured with two speed 3s
// per beacon. Reuse the same curve for count and site constraints.
J steelPlant(const J& example,int count,int hits,double rate){
    auto ir=plant(example.at("hardware"));
    ir["construction"]=example.at("construction");
    ir["limit"]=12;
    ir["optimize_beacons"]=true;
    J curve=J::array();
    for(auto [speed,watts]:vector<pair<double,int>>{{2,186000},{5,564000},{6.2426,720564},{7.1958,840660},
            {8,942000},{8.708,1031208},{9.3476,1111794},{9.936,1185918},{10.484,1254984},
            {10.9992,1319892},{11.486,1381236},{11.9496,1439646},{12.3896,1495086}})
        curve.push_back({{"count",curve.size()},{"speed",speed},{"watts",watts}});
    auto row=device(2,curve[hits].at("speed"),0,curve[hits].at("watts"));
    row.update(J{{"id","steel"},{"machine","electric-furnace"},{"machine_type","furnace"},
                  {"recipe","steel-plate"},{"count",count},{"crafts",rate},{"cycle",16.},
                  {"ports",{pin("iron-plate",-5),pin("steel-plate",1)}}});
    row["beacon"]={{"name","beacon"},{"quality","normal"},{"size",{3,3}},{"count",hits},{"radius",3},
                   {"watts",480000},{"inventory",1},{"module_slots",2},{"upgrades",upgrade("speed-module-3",2)},
                   {"profile",move(curve)}};
    ir["modules"]=J::array({row});
    ir["nets"]={{"iron-plate",item(5*rate)},{"steel-plate",item(0,rate)}};
    return ir;
}
void checkSharedPickup(const Result& result,int part,int total){
    auto& layout=result.layout;
    auto& shares=layout.at("feed_shares");
    ensure(!shares.empty()&&shares.size()<=2&&shares==result.summary.at("feed_shares"),"missing shared belt evidence");
    auto bp=J::parse(decode(result.code.substr(1))).at("blueprint");
    auto entity=[&](int id)->const J&{return bp.at("entities").at(id-1);};
    set<int> metered;
    auto verify=[&](const J& q){
        // When steel withdrawals straddle the gear bank they also compete
        // at reduced supply. Check both physical groups, including the tail.
        int weight=q.at("part");
        ensure(metered.insert(weight).second&&q.at("item")=="iron-plate"&&(weight==part||weight==total-part)&&
               q.at("total")==total&&!q.at("pickups").empty(),"wrong share of physical input");
        // The common sensor sees two single-layer lanes. A moving belt
        // with a vacant position on either lane must not clear credit.
        ensure(q.at("watermark")==8,"released the common input before both lanes filled");
        set<int> expected;
        for(auto& path:layout.at("paths"))if(path.at("key")=="iron-plate"&&ranges::count(path.at("assets"),q.at("arrivals"))){
            ensure(ranges::count(path.at("assets"),q.at("stock"))==1,"stock sensor on a different path");
            for(auto& t:path.at("taps"))if((layout.at("machines").at(t.at(0).get<int>()-1).at(0)=="gear")==(weight==part))
                expected.insert(t.at(2).get<int>());
        }
        ensure(q.at("pickups").get<set<int>>()==expected,"wrong group of controlled hands");
        auto control=[&](const char* key)->const J&{return entity(q.at(key)).at("control_behavior");};
        ensure(control("arrivals").at("circuit_contents_read_mode")==0&&
               control("stock").at("circuit_contents_read_mode")==1,"mixed up pulses and inventory");
        ensure(control("credit").at("arithmetic_conditions").at("second_constant")==weight&&
               control("debit").at("arithmetic_conditions").at("second_constant")==-total,"wrong pickup accounting");
        auto& reset=control("gate").at("decider_conditions").at("conditions");
        ensure(reset.at(0).at("constant")==q.at("watermark")&&reset.at(0).at("comparator")=="<"&&
               reset.at(1).at("constant")==q.at("ceiling")&&reset.at(1).at("compare_type")=="and",
               "backpressure must clear pickup debt");
        for(int id:q.at("pickups")){
            auto& e=entity(id);
            auto& arm=e.at("control_behavior");
            auto& gate=arm.at("circuit_condition");
            ensure(!e.contains("override_stack_size")&&arm.at("circuit_read_hand_contents")==true&&
                   arm.at("circuit_hand_read_mode")==0&&arm.at("circuit_enabled")==true&&
                   gate.at("first_signal").at("name")=="signal-X"&&gate.at("constant")==-1&&
                   gate.at("comparator")==">","uncontested pickup must be fully open");
        }
    };
    for(auto& q:shares)verify(q);
    ensure(metered.contains(part),"missing gear reservation");
    auto& wires=bp.at("wires");
    for(auto& w:layout.at("feed_wires"))ensure(ranges::count(wires,w)==1,"missing or duplicate pickup wire");
}
// A separate gear feed is legal only when no steel pickup can draw
// from that same path. A shared feed must still carry the exact counter.
void checkIronPickup(const Result& result,double steelRate,double limit=0){
    const auto& layout=result.layout;
    // An intake limit constrains total flow, not the number of inlets.
    // Derive the exact ratio from the chosen productivity and fixed targets.
    int choice=result.design.at("placement").at("physical").at("equipment").back();
    ensure(choice==0||choice==1,"unlisted gear equipment");
    double need=2*1.5/(choice?1.2:1.),iron=steelRate*5+need;
    if(limit>0)
        ensure(nearly(result.summary.at("input_limits").at("iron-plate"),limit)&&iron<=limit,"changed iron intake limit");
    else ensure(!result.summary.contains("input_limits"),"added an unrequested iron limit");
    ensure(nearly(result.summary.at("inputs").at("iron-plate"),iron)&&
           nearly(result.summary.at("targets").at("iron-gear-wheel"),1.5)&&
           nearly(result.summary.at("targets").at("steel-plate"),steelRate),"changed the iron supply contract");
    bool served=false;
    double delivered=0;
    for(auto& path:layout.at("paths"))if(path.at("key")=="iron-plate"){
        bool gear=false,other=false;
        double rate=0,flow=0;
        set<int> pickups;
        for(auto& tap:path.at("taps")){
            int id=tap.at(0);
            double q=-tap.at(3).get<double>();
            ensure(id>0&&q>0,"unexpected storage or deposit on an iron supply");
            flow+=q;
            if(layout.at("machines").at(id-1).at(0)=="gear"){
                gear=true;rate+=q;pickups.insert(tap.at(2).get<int>());
            }else other=true;
        }
        delivered+=flow;
        if(!gear)continue;
        ensure(!served&&nearly(rate,need),"repeated or incomplete gear supply");
        served=true;
        if(!other){
            ensure(!layout.contains("feed_wires")&&!layout.contains("feed_shares"),"metered independent supply");
            continue;
        }
        // Count only material crossing THIS sensor. Another inlet can
        // feed some furnaces independently of the metered belt.
        auto& share=layout.at("feed_shares").at(0);
        auto& assets=path.at("assets");
        ensure(ranges::count(assets,share.at("arrivals"))==1&&ranges::count(assets,share.at("stock"))==1&&
               share.at("pickups").get<set<int>>()==pickups,"meter attached to a different belt or consumer");
        int part=share.at("part"),total=share.at("total");
        ensure(part>0&&part<total&&gcd(part,total)==1&&abs(double(part)/total-need/flow)<1.e-10,
               "wrong pickup ratio for local belt flow");
        checkSharedPickup(result,part,total);
    }
    ensure(served&&nearly(delivered,iron),"missing physical iron supply");
}
void limitedEquipment(const J& example){
    // 8 x 8 or 4 x 4 x 4 furnace allocations previously spent all 64
    // examinations rejecting the same gear recipe before the first trial.
    for(auto [n,count]:vector<pair<int,int>>{{2,12},{3,6}}){
        double rate=count*5./16*.96,iron=n*rate*5+3;
        auto ir=steelPlant(example,count,1,rate);
        auto& rows=ir["modules"];
        for(int i=1;i<n;i++){
            auto copy=rows[0];copy["id"]="steel"+to_string(i);
            rows.push_back(move(copy));
        }
        auto gear=device(3,3.75,0,1437500,upgrade("speed-module-3",4));
        gear.update(J{{"id","gear"},{"recipe","iron-gear-wheel"},{"count",1},{"crafts",1.5},{"cycle",.5},
                       {"ports",{pin("iron-plate",-2),pin("iron-gear-wheel",1)}},
                       {"equipment",J::array({device(2,.525,.2,395000,upgrade("productivity-module-3",2))})}});
        rows.push_back(move(gear));
        ir["nets"]={{"iron-plate",item(iron)},{"steel-plate",item(0,n*rate)},{"iron-gear-wheel",item(0,1.5)}};
        ir["input_limits"]={{"iron-plate",iron-.25}};
        auto result=run(ir);
        ensure(result.design.at("placement").at("physical").at("equipment").back()==1&&
               nearly(result.summary.at("inputs").at("iron-plate"),iron-.5),"lost a productive gear alternative");
        auto search=Physical(ir).search();
        ensure(search.at("attempts")>0&&search.at("attempts")<=128&&
               ranges::count_if(search.at("trace"),[](const J& e){return e.value("error","")=="input limit";})==1,
               "charged one input violation for each furnace count");
        checkIronPickup(result,n*rate,iron-.25);
        ir.erase("input_limits");
        ir["input_speed"]=n==3?30:45;
        auto open=run(ir);
        checkIronPickup(open,n*rate);
        Physical branch(ir);
        auto details=branch.search();
        ensure(details.at("attempts")<=128,"control search exceeded the original budget");
        auto& rowsChecked=details.at("archive");
        auto joint=ranges::find_if(rowsChecked,[](auto& a){
            return a.at("generation")>0&&a.at("placement").value("grid","")=="cover";
        });
        ensure(joint!=rowsChecked.end(),"the equipment budget starved control and power placement");
        checkIronPickup(branch.replay(joint->at("placement")),n*rate);
        auto serial=ir;
        serial["optimization"]["workers"]=1;
        auto repeat=Physical(serial).search();
        ensure(repeat.at("archive")==rowsChecked&&repeat.at("trace")==details.at("trace")&&
               repeat.at("frontier")==details.at("frontier"),
               "equipment allocation depended on worker completion order");
        if(n==3){
            ir["input_speed"]=45;
            checkIronPickup(run(ir),n*rate);
        }
    }
}
J inserters(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["nets"]={{"copper-plate",item(4.5)},{"copper-cable",item()},{"iron-plate",item(12)},
                {"iron-gear-wheel",item()},{"electronic-circuit",item()},{"inserter",item(0,3)}};
    ir["input_limits"]={{"iron-plate",12},{"copper-plate",4.5}};
    auto line=[&](const char* name,int count,J ports){
        auto row=device(2,.75,0,300000);
        row.update(J{{"id",name},{"recipe",name},{"cycle",.5},{"count",count},{"crafts",count*1.5},{"ports",ports}});
        ir["modules"].push_back(move(row));
    };
    line("copper-cable",3,{pin("copper-plate",-1),pin("copper-cable",2)});
    line("iron-gear-wheel",2,{pin("iron-plate",-2),pin("iron-gear-wheel",1)});
    line("electronic-circuit",2,{pin("iron-plate",-1),pin("copper-cable",-3),pin("electronic-circuit",1)});
    line("inserter",2,{pin("iron-plate",-1),pin("iron-gear-wheel",-1),pin("electronic-circuit",-1),pin("inserter",1)});
    return ir;
}
void supplies(const J& hw){
    auto ir=inserters(hw);
    ir.erase("input_limits");
    auto plan=Compiler({}).prepare(ir);
    auto settings=plan.form.at("settings");
    ensure(!settings.contains("input_limits")&&!plan.source.contains("input_limits"),"plan rates became limits");
    auto free=run(ir);
    ensure(!free.layout.at("ir").contains("input_limits")&&!free.summary.contains("input_limits"),
           "installed a limit without a request");
    settings["input_limits"]={{"copper-plate",4.75}};
    auto partial=fcc::apply(plan.source,settings);
    auto restricted=run(partial);
    ensure(restricted.code==free.code&&restricted.summary.at("input_limits")==settings.at("input_limits")&&
           restricted.design.at("production").at("input_limits")==settings.at("input_limits"),
           "limits changed physical pickup sizing or spread to other materials");
    settings["input_limits"]=J::object();
    ensure(!fcc::apply(partial,settings).contains("input_limits"),"could not clear a declared limit");
    for(auto bad:{J{{"iron-plate",11.9}},J{{"copper-plate",0}},J{{"inserter",3}},J{{"unknown",4}}}){
        settings["input_limits"]=bad;
        bool rejected=false;
        try{fcc::apply(plan.source,settings);}catch(const exception&){rejected=true;}
        ensure(rejected,"accepted an impossible or invalid fixed input limit");
    }
}
void sampling(const J& example){
    auto ir=inserters(example.at("hardware"));
    ir["optimization"]["seed"]=17;
    auto first=run(ir);
    ir["optimization"]["rounds"]=2;
    auto extended=run(ir);
    ensure(first.summary.at("body_area")<=270&&extended.summary.at("body_area")<=first.summary.at("body_area"),
           "more generations lost an earlier layout");
    auto demo=Compiler({}).prepare(example).source;
    demo["optimization"]={{"seed",1},{"rounds",0},{"islands",1},{"workers",1},{"samples",19},{"passes",32},{"guide","off"}};
    auto full=run(demo);
    auto& profile=full.profile;
    // A cheaper device can close a branch earlier. Count reviews and
    // distinct placements independently across all reported branches.
    auto raw=Physical(demo).search();
    int seen=0,unique=0;
    for(auto& e:raw.at("trace")){
        seen+=e.at("phase")=="screened";
        if(e.at("phase")=="closed"||e.at("phase")=="incomplete")unique+=e.at("unique_layouts").get<int>();
    }
    ensure(profile.at("attempts")==32&&seen>=19&&unique>=14&&seen>unique&&
           profile.at("feasible_seen")==seen&&profile.at("unique_layouts")==unique,
           "confused attempts, successful reviews and distinct layouts");
    // Requiring every attempt to succeed leaves no budget for a conflict.
    demo["optimization"]["samples"]=32;
    auto partial=Physical(demo).search();
    ensure(!partial.at("frontier").empty()&&partial.at("attempts")==32&&
           partial.at("feasible_seen")>=19&&partial.at("unique_layouts")>=14&&
           ranges::any_of(partial.at("trace"),[](auto& e){
               return e.value("phase","")=="incomplete"&&e.at("required")==32&&
                      e.at("feasible_seen")>0&&!e.at("samples_met").template get<bool>();
           }),"lost a reviewed layout or fabricated sample completion");
    ensure(!run(demo).code.empty(),"partial search failed to deliver a blueprint");
}
void blockedExit(const J& hw){
    auto ir=inserters(hw);
    ir["delivery"]="chest";
    ir.erase("input_limits");
    for(auto& row:ir.at("modules")){
        row["count"]=1;
        row["crafts"]=row.at("crafts").get<double>()/4;
    }
    for(auto& net:ir.at("nets"))for(auto key:{"supply","demand"})net[key]=net.at(key).get<double>()/4;
    ir["optimization"].update(J{{"seed",11},{"rounds",0},{"islands",1},{"workers",1}});
    run(ir);
    // With two direct handoffs the square receiver already clears the exit.
    // A narrower end machine makes the exit meet the neighboring row.
    ir["modules"].back().update(J{{"size",{2,3}},{"machine","test-assembler"}});
    Physical p(ir);
    auto search=p.search();
    auto& trace=search.at("trace");
    auto& failed=trace.at(0);
    auto& repair=trace.at(1);
    ensure(failed.at("error")=="occupied exit"&&failed.at("exit_conflict").at("queued")==true&&
           repair.at("repair_of")==failed.at("version")&&repair.at("sample")==0&&repair.at("verified")==true,
           "an occupied exit could not trigger a repair before the first feasible layout");
    auto& first=search.at("archive").at(0);
    ensure(first.at("version")==repair.at("version"),"lost the first repaired layout");
    p.replay(first.at("placement"));
}
void inheritedForks(J ir){
    // Continuing the supply past the last tap exercises an actual fork.
    ir["input_rules"]={{"iron-plate",{{"edge","left"},{"through",true}}}};
    auto search=Physical(ir).search();
    map<tuple<int,int,int>,const J*> layouts;
    for(auto& point:search.at("archive"))if(!point.contains("local_variant"))
        layouts[{point.at("generation"),point.at("island"),point.at("version")}]=&point.at("placement");
    Physical plant(ir);
    bool inherited=false,retained=false;
    for(auto& e:search.at("trace")){
        if(!e.contains("origin")||!e.contains("moved"))continue;
        auto& source=e.at("origin");
        auto from=layouts.find({source.at(0),e.at("island"),source.at(1)});
        auto to=layouts.find({e.at("generation"),e.at("island"),e.at("version")});
        if(from==layouts.end())continue;
        auto& parent=*from->second;
        if(parent.contains("forks")){
            ensure(e.at("inherited_forks")==parent.at("forks"),"bank motion discarded the parent's fork");
            inherited=true;
            // A sampled shift can collide with its splitter. Independently
            // replay a one-tile neighbor of the same bank with all supply
            // decisions fixed. This adds no candidate to the search.
            for(auto [axis,step]:{pair{0,-1},pair{0,1},pair{1,-1},pair{1,1}}){
                if(retained)break;
                auto neighbor=parent;
                auto& coord=neighbor["poses"].at(e.at("moved").get<int>()).at(axis);
                coord=coord.get<int>()+step;
                try{
                    auto saved=plant.replay(neighbor);
                    ensure(saved.design.at("placement").at("physical")==neighbor,"neighbor silently rebuilt");
                    retained=true;
                }catch(const invalid_argument&){ /* occupied or outside the site */ }
            }
        }
        if(to==layouts.end())continue;
        for(auto key:{"forks","supply_fork","supply_bus"}){
            ensure(from->second->value(key,J{})==to->second->value(key,J{}),
                   "bank movement silently changed the supply topology");
        }
    }
    ensure(inherited&&retained,"missing neighbor of a branched layout");
}
void boundedSites(const J& example){
    for(int area:{323,342}){
        auto ir=area==323?steelPlant(example,11,2,3.952346125):steelPlant(example,9,3,3.67885275);
        auto free=run(ir);
        ir["optimization"]["max_area"]=area;
        auto bounded=run(ir);
        ensure(bounded.summary.at("body_area")<=area&&bounded.profile.at("attempts")<=128,
               "could not deliver under an attainable area bound");
        Physical limited(ir);
        if(area==323){
            auto open=ir;
            open["optimization"].erase("max_area");
            Physical towers(open);
            auto experiment=towers.search();
            auto& archive=experiment.at("archive");
            auto changed=ranges::find_if(archive,[](const J& a){return a.at("placement").contains("avoid_beacons");});
            ensure(changed!=archive.end()&&experiment.at("attempts")<=128&&
                   ranges::any_of(experiment.at("trace"),[](const J& e){
                       return e.contains("cover_change")&&e.contains("blocked_beacon")&&e.contains("tile_conflict");
                   }),
                   "blocked route did not reopen local beacon coverage");
            J plan=changed->at("placement");
            towers.replay(plan);
            plan["avoid_beacons"][0][0]=-1;
            bool invalid=false;
            try{towers.replay(plan);}catch(const invalid_argument&){invalid=true;}
            ensure(invalid,"replay accepted an unknown beacon receiver");
        }
        auto& witness=free.design.at("placement").at("physical");
        const int required=free.summary.at("body_area");
        // A cost-optimal unrestricted layout can be larger than the
        // historical site. Replay both witnesses against their actual limits.
        auto fit=limited.replay(bounded.design.at("placement").at("physical"));
        ensure(fit.code==bounded.code&&fit.summary.at("body_area")==bounded.summary.at("body_area"),
               "site-constrained layout changed on replay");
        for(int bound:set<int>{area-1,area,required-1,required}){
            ir["optimization"]["max_area"]=bound;
            bool rejected=false;
            try{
                auto result=Physical(ir).replay(witness);
                ensure(result.summary.at("body_area")==required&&result.code==free.code,
                       "replay silently changed a saved layout");
            }catch(const invalid_argument&){rejected=true;}
            ensure(rejected==(bound<required),"replay did not apply the body limit");
        }
    }
    auto ir=inserters(example.at("hardware"));
    ir["construction"]=example.at("construction");
    ir["optimization"].update(J{{"seed",4},{"max_area",255}});
    Physical p(ir);
    auto raw=p.search();
    ensure(!raw.at("frontier").empty()&&raw.at("attempts")<=128,"failed to reopen a blocked mapping");
    bool beforeFirst=false;
    for(auto& e:raw.at("trace")){
        if(e.at("phase")=="validated")break;
        if(e.value("request","")=="release direct"&&e.at("sample")==0)beforeFirst=true;
    }
    ensure(beforeFirst,"structural exploration required a closed parent");
    // The released parent must remain a real, replayable competitor.
    // A complete set of direct contacts may beat it on purchase cost.
    auto& front=raw.at("frontier");
    auto released=ranges::find_if(front,[](const J& v){return v.at("placement").contains("released");});
    ensure(released!=front.end()&&released->at("verified")&&released->at("body_area")<=255,
           "lost the independently sampled direct release");
    p.replay(released->at("placement"));
    auto result=run(ir);
    ensure(result.summary.at("body_area")<=255&&result.design.at("placement").at("physical").contains("released")&&ranges::any_of(front,[&](const J& v){
               return v.at("placement")==result.design.at("placement").at("physical");
           }),"selected a different or oversized layout outside the reviewed frontier");
}
void localAlternatives(J ir){
    ir.erase("input_limits");
    ir["input_rules"]={{"iron-plate",{{"edge","left"},{"through",true}}}};
    ir["optimization"]["seed"]=0;
    Physical p(ir);
    auto search=p.search();
    auto& archive=search.at("archive");
    auto id=[](const J& v){
        return tuple<int,int,int,int>{v.at("generation"),v.at("island"),v.at("branch"),v.at("version")};
    };
    map<tuple<int,int,int,int>,const J*> samples;
    for(auto& row:archive)if(!row.contains("local_variant"))samples[id(row)]=&row;
    ensure(samples.size()==search.at("valid")&&archive.size()==samples.size()+search.at("local_variants").get<size_t>()&&
           samples.size()<=search.at("feasible_seen")&&search.at("attempts")<=128,"local rewrites inflated sample counts");
    set<string> checked;
    for(auto& row:archive)if(row.contains("local_variant")){
        auto& base=*samples.at(id(row));
        bool joint=row.at("local_variant")=="service_joint";
        if(joint||row.at("local_variant")=="service_route"||row.at("local_variant")=="independent_route"){
            const auto& plan=row.at("placement");
            bool frozen=joint||row.at("local_variant")=="service_route";
            auto key=frozen?"service_leg":"route_leg";
            ensure(row.at("partition")==base.at("partition")&&
                   (frozen?plan.at(key)>=0:plan.at(key)<-2),"invalid route exchange identity");
            auto verified=p.replay(plan);
            for(auto field:{"body_area","variable_us","power","sizing","topology"})
                ensure(verified.metrics.at(field)==row.at(field),"facility route changed during verification");
            auto invalid=plan;
            invalid[key]=INT_MAX;
            bool blocked=false;
            try{p.replay(invalid);}catch(const invalid_argument&){blocked=true;}
            ensure(blocked,"unknown alternative route accepted");
            if(joint){
                invalid=plan;
                invalid["service_release"]["jobs"]=J::array();
                blocked=false;
                try{p.replay(invalid);}catch(const invalid_argument&){blocked=true;}
                ensure(blocked,"invalid release accepted");
            }
            continue;
        }
        bool services=row.at("local_variant")=="services";
        if(services){
            // A service exchange strictly reduces the electrical installation
            // on this non-thermal site. Its parent may itself be a route edit.
            auto plan=row.at("placement");
            ensure(plan.erase("services")==1,"missing service edit");
            auto parent=ranges::find_if(archive,[&](const J& r){return id(r)==id(row)&&r.at("placement")==plan;});
            ensure(parent!=archive.end()&&parent->at("partition")==row.at("partition")&&
                   parent->at("power").at("poles")>row.at("power").at("poles")&&
                   parent->at("variable_us")>=row.at("variable_us")&&parent->at("body_area")>=row.at("body_area"),
                   "unrelated or non-improving electrical exchange");
        }else ensure(base.at("partition")==row.at("partition")&&base.at("unpriced_key")==row.at("unpriced_key")&&
               ((base.at("body_area")<row.at("body_area")&&base.at("variable_us")>row.at("variable_us"))||
                (base.at("body_area")>row.at("body_area")&&base.at("variable_us")<row.at("variable_us"))),
               "archived a redundant or unrelated local option");
        auto& plan=row.at("placement");
        auto metrics=invokePhysical(p.ir,p.hardware,plan,true).at("metrics");
        for(auto key:{"body_area","bill","variable_us","unpriced_key"})
            ensure(metrics.at(key)==row.at(key),"local alternative changed during replay");
        if(services){
            p.replay(plan);
            auto invalid=plan;
            invalid["services"]["poles"][0][0]=INT_MAX;
            bool blocked=false;
            try{p.replay(invalid);}catch(const invalid_argument&){blocked=true;}
            ensure(blocked,"unknown pole accepted during service replay");
            invalid=plan;
            invalid["services"]["poles"][0][1][0]=INT_MAX;
            blocked=false;
            try{p.replay(invalid);}catch(const invalid_argument&){blocked=true;}
            ensure(blocked,"off-board pole accepted during service replay");
            continue;
        }
        if(!checked.insert(str(row.at("local_variant"))).second)continue;
        p.replay(plan);
        if(plan.contains("route_leg")){
            auto invalid=plan;invalid["route_leg"]=INT_MAX;
            bool blocked=false;
            try{p.replay(invalid);}catch(const invalid_argument&){blocked=true;}
            ensure(blocked,"missing route decision silently used a different path");
        }
    }
    ensure(checked==set<string>{"route","splitter"},"local area/work tradeoffs disappeared");
}
void jointPower(const J& example){
    auto ir=inserters(example.at("hardware"));
    ir["construction"]=example.at("construction");
    Physical p(ir);
    // Hold the real bank poses and the branch constant. Moving the incoming
    // connection into the loads saves a pole without expanding the envelope.
    auto local=J::parse(R"({
        "balanced":true,"batch_inputs":true,"chains":[[0],[2,6],[8],[4,7],[1,3,5]],
        "depth":10,"effort":5,"exchange":true,
        "forks":[{"dir":1,"release":1,"reverse":true,"side":-1,"track":1,"x":12,"y":10}],
        "gap":1,"height":12,"opposed":true,"poses":[[3,1,0,[]],[16,2,3,[]],[22,1,3,[]]],
        "released":[7],"variant":0,"width":30
    })");
    auto separate=p.replay(local);
    local["grid"]="cover";
    auto joint=p.replay(local);
    ensure(joint.layout.at("copper").size()<separate.layout.at("copper").size()&&
           joint.summary.at("body_area")<=separate.summary.at("body_area"),
           "shared power entry no longer benefits the same machine poses");

    auto& pole=ir["hardware"]["items"]["medium-electric-pole"];
    pole.update(J{{"size",{3,3}},{"radius",6.5},{"wire",15}});
    ir["allowed_devices"]={{"poles",{"medium-electric-pole"}}};
    ir["optimization"].update(J{{"seed",1},{"rounds",0},{"islands",1},{"workers",1},{"passes",12}});
    Physical large(ir);
    auto result=large.search();
    ensure(!result.at("frontier").empty(),"failed to fit the measured three-tile poles");
    large.replay(result.at("frontier").at(0).at("placement"));
}
void pricedMoves(J ir){
    ir.erase("input_limits");
    ir["optimization"]["seed"]=2;
    auto result=run(ir);
    auto area=result.summary.at("body_area"),labor=result.summary.at("construction").at("variable_us");
    ensure(area<=286&&labor<=1449147863&&result.profile.at("attempts")<=128,
           "did not explore the competitive grouping within its original budget");
    Physical p(ir);
    // Independent one-step replay. Keep the recorded supply tree,
    // power entry, circuits and shape identical in every neighbor.
    auto inspect=[&](const J& original,const J& size0,const J& cost0){
        int legal=0;
        for(size_t i=0;i<original.at("poses").size();++i)for(int step=0;step<7;++step){
            auto plan=original;
            auto& pose=plan.at("poses").at(i);
            if(step<4)pose[step/2]=pose[step/2].get<int>()+(step%2?1:-1);
            else pose[2]=(pose[2].get<int>()+step-3)%4;
            J metrics;
            try{metrics=invokePhysical(p.ir,p.hardware,plan,true).at("metrics");}
            catch(const invalid_argument&){continue;}
            ++legal;
            auto size=metrics.at("body_area"),cost=metrics.at("variable_us");
            ensure(size>size0||cost>cost0||(size==size0&&cost==cost0),"strictly better one-step neighbor");
        }
        ensure(legal>0,"every independent move was rejected");
    };
    // Capture the three-bank case from 0.2.9-fac60e instead of assuming
    // the optimizer always picks it. Also inspect every current winner.
    auto saved=J::parse(R"({"balanced":true,"chains":[[0],[2,6],[8],[4,7],[1,5,3]],
        "depth":11,"effort":5,"exchange":true,"forks":[{"dir":2,"release":1,"reverse":false,
        "side":1,"track":1,"x":14,"y":2}],"gap":1,"height":12,"opposed":true,
        "poses":[[3,1,0,[]],[21,3,1,[0]],[15,2,1,[0,1,3]]],"power_entry":[4,4],
        "released":[7],"variant":0,"width":28})");
    auto prior=p.replay(saved);
    ensure(prior.summary.at("body_area")==250&&prior.summary.at("construction").at("variable_us")==1012000000,
           "the three-bank reference changed");
    inspect(saved,250,1012000000);
    auto& winner=result.design.at("placement").at("physical");
    if(winner!=saved)inspect(winner,area,labor);
}
void neighborhoods(const J& example){
    auto ir=inserters(example.at("hardware"));
    for(auto [seed,limit]:{pair{12,280},pair{18,260}}){
        ir["optimization"]["seed"]=seed;
        auto result=run(ir);
        ensure(result.summary.at("body_area")<=limit,"lost the neighboring inserter layout");
        ensure(result.profile.at("attempts")<=128,"expanded the island budget");
    }
    ir["optimization"]["seed"]=1;
    ir["construction"]=example.at("construction");
    inheritedForks(ir);
    localAlternatives(ir);
    pricedMoves(ir);
    // Keeping the parent on a bad edit must not mask broken outlet
    // approaches. Exercise the same bounded search and inspect its probes.
    auto joined=Physical(ir).search();
    int probes=0;
    for(auto& e:joined.at("trace"))if(e.value("outlet_joins",0)>0&&e.contains("branching")){
        auto& branch=e.at("branching");
        probes+=branch.at("probes").get<int>();
        ensure(!branch.contains("rejected_edits"),"local reroute violated the installed outlet contract");
    }
    ensure(probes>0&&joined.at("attempts")<=128,"missing shared-outlet reroute probes");
    auto priced=run(ir);
    ensure(priced.summary.at("body_area")<=260&&priced.summary.at("construction").at("variable_us")<=1595147863,
           "lost the priced improvement");
    auto demo=Compiler({}).prepare(example).source;
    demo["optimization"]={{"seed",0},{"rounds",1},{"islands",2},{"workers",1},{"samples",2},{"passes",32},{"guide","off"}};
    auto joint=run(demo);
    ensure(joint.summary.at("body_area")<=204&&joint.summary.at("construction").at("variable_us")<=4210466667LL,
           "over-budget congestion repairs displaced the cheaper layout");
    auto& branches=joint.profile.at("branches");
    ensure(branches.at("sampled")>=4&&joint.profile.at("partitions")>=3&&joint.profile.at("attempts")<=128,
           "changed rows did not receive an independent solve");
    ensure(joint.profile.at("valid")>=2*branches.at("sampled").get<int>()&&
           branches.at("budget_limited")>0,"reported every neighborhood as complete");
    demo["optimization"]["workers"]=2;
    ensure(run(demo).code==joint.code,"worker scheduling changed the installed factory");
    auto search=Physical(demo).search();
    set<array<int,3>> deferred;
    int resumed=0;
    for(auto& e:search.at("trace")){
        if(e.value("request","")=="reassign blocked outlets"){
            ensure(e.at("phase")!="deferred"&&
                   deferred.erase(array<int,3>{e.at("island"),e.at("repair_generation"),e.at("repair_of")})==1,
                   "outlet visit was rescheduled or lost its parent");
            ++resumed;
        }
        if(e.at("phase")=="deferred"){
            ensure(e.at("relocated_outlets")>0&&!e.contains("proposed_tree")&&!e.contains("routing_rounds"),
                   "routed a dependent choice before visiting the changed outlets");
            deferred.insert(array<int,3>{e.at("island"),e.at("generation"),e.at("version")});
        }
    }
    ensure(resumed>0,"no deferred outlet reached physical search");
    map<tuple<int,int,int>,pair<int,int>> structures;
    for(auto& a:search.at("archive")){
        auto key=tuple<int,int,int>{a.at("generation"),a.at("island"),a.at("branch")};
        auto& [partition,n]=structures[key];
        ensure(!n||partition==a.at("partition"),"mixed different machine groups in one closure");
        partition=a.at("partition");++n;
    }
    for(auto& [_,summary]:structures)ensure(summary.second>=2,"borrowed another group's samples");
    demo["optimization"]["rounds"]=2;
    auto extended=Physical(demo).search();
    for(auto field:{"trace","archive"})
        ensure(extended.at(field).size()>=search.at(field).size()&&
               equal(search.at(field).begin(),search.at(field).end(),extended.at(field).begin()),
               "changing rounds changed earlier attempts");
}
void sharedArmBudget(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    auto unit=device(2,1.,0,150000);
    unit.update(J{{"id","mix"},{"recipe","mix"},{"count",4},{"cycle",1.},{"crafts",4.},{"size",{2,2}},
                  {"ports",{pin("a",-2),pin("b",-1),pin("out",1)}}});
    ir["modules"]=J::array({unit});
    ir["nets"]={{"a",item(8)},{"b",item(4)},{"out",item(0,4)}};
    ir["allowed_devices"]={{"arms",{"fast-inserter","bulk-inserter"}}};
    ir["optimization"].update(J{{"rounds",0},{"passes",16}});
    {
        auto routed=ir;
        routed["allowed_devices"]["arms"].push_back("long-handed-inserter");
        routed["input_layout"]="centralized";
        routed["optimization"]["passes"]=8;
        auto search=Physical(routed).search();
        auto& profile=search.at("profile");
        auto& round=search.at("allocation").at("rounds").at(0);
        long long expanded=round.at("paired_route_expansions");
        ensure(expanded>0&&expanded==profile.at("paired_route_expansions")&&profile.at("paired_routes")>0&&
               profile.at("paired_routes")<=profile.at("routes")&&search.at("attempts")<=16,
               "paired routes were excluded from the measured work");
        for(auto& n:round.at("route_expansions"))expanded+=n.get<long long>();
        ensure(expanded==profile.at("route_expansions"),"counted paired work twice");
    }
    for(bool automatic:{false,true}){
        if(automatic)ir["optimization"]={{"mode","auto"},{"intensity","quick"},{"workers",1}};
        Physical p(ir);
        auto result=p.search();
        auto& allocation=result.at("allocation");
        int used=result.at("paired_attempts");
        ensure(used>0&&result.at("paired_valid")>0&&allocation.at("paired_in_budget")==true,
               "excluded a feasible mixed pickup with only short arms");
        for(auto& round:allocation.at("rounds"))used+=round.at("attempts").get<int>();
        ensure(used==result.at("attempts")&&used<=32&&allocation.at("budget")==32,
               "optional row families exceeded the trial budget");
        auto& archive=result.at("archive");
        auto it=ranges::find_if(archive,[](auto& entry){return entry.at("placement").contains("paired_rows");});
        ensure(it!=archive.end(),"missing paired layout");
        auto built=p.replay(it->at("placement"));
        map<int,set<string>> joins;
        for(auto& path:built.layout.at("paths"))if(path.contains("services"))
            for(auto& duty:path.at("services"))
                joins[duty.at("entity").get<int>()].insert(str(duty.at("kind")));
        ensure(joins.size()==2,"missing mixed pickup service");
        for(auto& [_,lanes]:joins)ensure(lanes==set<string>{"left_lane","right_lane"},
                                        "paired ingredients were assigned the same side");
    }
    // Same fixed machine contract as above. A wider catalog must not
    // make the entire topology disappear at the very same trial budget.
    ir["optimization"]={{"seed",0},{"workers",1},{"rounds",0},{"islands",2},{"samples",2},{"passes",4},{"guide","off"}};
    ir["modules"][0]["machine"]="demo-mixer";
    ir["hardware"]["circuit_reach"]["demo-mixer"]=9;
    auto& belts=ir["allowed_devices"]["belts"]=J::array({"transport-belt","fast-transport-belt"});
    auto base=Physical(ir).search();
    belts.push_back("express-transport-belt");
    auto wider=Physical(ir).search();
    ensure(base.at("paired_valid")>0&&wider.at("paired_valid")>0&&wider.at("attempts")<=8&&
           wider.at("frontier").at(0).at("body_area")<=base.at("frontier").at(0).at("body_area"),
           "adding a belt discarded a feasible lower tier");
    Physical(ir).replay(base.at("frontier").at(0).at("placement"));
    {
        auto signals=ir;
        auto& items=signals["hardware"]["items"];
        auto pole=items.at("medium-electric-pole");
        pole["circuit"]=2;
        items["short-test-pole"]=pole;
        pole["circuit"]=12;
        items["long-test-pole"]=pole;
        signals["allowed_devices"]["poles"]={"short-test-pole","long-test-pole"};
        signals["optimization"]["passes"]=16;
        Physical wired(signals);
        auto candidates=wired.search();
        set<string> tested;
        for(auto& row:candidates.at("archive"))if(row.at("placement").contains("paired_rows"))
            for(auto& [name,_]:row.at("power").at("installed").items())tested.insert(name);
        ensure(tested==set<string>{"short-test-pole","long-test-pole"}&&candidates.at("attempts")<=32,
               "merged different signal relays with identical copper reach");
    }
    ir["optimization"]["samples"]=8;
    ir["optimization"]["passes"]=16;
    auto incomplete=Physical(ir).search();
    ensure(incomplete.at("paired_valid")==0&&incomplete.at("branches").at("sampled")>0&&
           incomplete.at("branches").at("partial_delivery")==false&&ranges::any_of(incomplete.at("trace"),[](auto& e){
        return e.value("family","")=="paired rows"&&e.at("samples_met")==false&&
               e.at("feasible_seen")>0&&e.at("feasible_seen")<e.at("required");
    }),"partial rows displaced a completed search or inflated sample count");
    belts.erase(2);
    ir["optimization"]["samples"]=2;
    for(auto size:{J{1,2},J{2,1}}){
        ir["modules"][0]["size"]=size;
        for(int passes:{3,4}){
            ir["optimization"]["passes"]=passes;
            Physical p(ir);
            auto result=p.search();
            ensure(!result.at("frontier").empty()&&result.at("attempts")<=2*passes,
                   "optional collector invalidated a rectangular machine");
            p.replay(result.at("frontier").at(0).at("placement"));
        }
    }
}
void automaticSearch(const J& example){
    auto ir=Compiler({}).prepare(example).source;
    auto& o=ir["optimization"]=J{{"mode","auto"},{"workers",1}};
    auto plan=Compiler({}).prepare(ir);
    auto& graph=plan.form.at("graph");
    ensure(graph.at("freedom").contains("groupable_rows")&&graph.at("constraints").contains("max_inputs"),
           "missing structural analysis");
    for(auto [strength,cap]:vector<pair<string,int>>{{"quick",32},{"standard",128},{"fine",256}}){
        o["intensity"]=strength;
        auto a=Physical(ir).search();
        int used=a.at("paired_attempts");
        long long expanded=0;
        auto& allocation=a.at("allocation");
        ensure(allocation.at("budget")==cap&&!allocation.at("rounds").empty(),"missing automatic budget");
        for(auto& round:allocation.at("rounds")){
            int sum=0;
            for(auto& n:round.at("limits"))sum+=n.get<int>();
            int verified=0;
            for(auto& n:round.at("route_expansions"))expanded+=n.get<long long>();
            expanded+=round.value("paired_route_expansions",0LL);
            for(auto& n:round.at("verified_by_island"))verified+=n.get<int>();
            ensure(verified==round.at("verified")&&round.at("route_expansions").size()==round.at("limits").size(),
                   "inconsistent per-island search measurements");
            auto& modes=round.at("modes");
            auto& found=round.at("new_by_island");
            ensure(modes.size()==round.at("limits").size()&&found.size()==modes.size(),
                   "missing strategy or new layouts for a start");
            int discoveries=0;
            for(size_t i=0;i<modes.size();++i){
                ensure(found[i]<=round.at("verified_by_island")[i]&&
                       set<string>{"start","balance","explore","refine","repair","resume"}.contains(str(modes[i])),
                       "invalid automatic search evidence");
                discoveries+=found[i].get<int>();
            }
            ensure(discoveries>=round.at("new_layouts")&&round.at("new_layouts")<=verified,
                   "counted duplicate installations as new layouts");
            ensure(sum+used<=cap&&round.at("attempts")<=sum&&round.at("reason")!="","unaccounted automatic trial");
            used+=round.at("attempts").get<int>();
            auto& refining=round.at("refining_by_island");
            ensure(refining.size()==round.at("limits").size(),"lost local search progress");
            if(used<cap&&ranges::any_of(refining,[](auto& n){return n>0;}))
                ensure(!round.contains("stop"),"stopped while a local search was still improving");
        }
        ensure(used==a.at("attempts"),"automatic trial count includes work outside its budget");
        auto& profile=a.at("profile");
        ensure(expanded==profile.at("route_expansions")&&profile.at("route_hits")<=profile.at("route_lookups"),
               "search work disagrees with the routing profile");
        vector<economy::Candidate> eligible;
        for(auto& v:a.at("archive"))if(v.value("eligible",false))
            eligible.push_back(economy::Candidate::installed(v));
        if(!eligible.empty()){
            auto selected=economy::select(eligible);
            auto& best=eligible[selected.winner];
            auto& last=allocation.at("rounds").back();
            ensure(last.at("best_area")==best.body&&last.at("best_variable_us")==
                   (best.effort.unknown.empty()&&best.effort.us?J(best.effort.us):J(nullptr)),
                   "budget feedback and delivery used different construction objectives");
        }
        if(strength=="standard"){
            o["workers"]=2;
            auto b=Physical(ir).search();
            ensure(!a.at("frontier").empty()&&a.at("archive")==b.at("archive")&&a.at("trace")==b.at("trace"),
                   "automatic scheduling depends on wall time or worker count");
            auto& rerun=b.at("allocation").at("rounds");
            ensure(rerun.size()==allocation.at("rounds").size(),"worker count changed the round count");
            for(size_t i=0;i<rerun.size();++i)for(auto field:{"limits","modes","new_layouts","new_by_island"})
                ensure(rerun[i].at(field)==allocation.at("rounds")[i].at(field),
                       "worker count changed adaptive planning");
        }
    }
}
void sharedIntermediate(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["nets"]={{"input",item(2)},{"mid",item()},{"A",item(0,1)},{"B",item(0,1)}};
    auto line=[](const char* name,const char* in,const char* out,double rate){
        auto m=device(3,1.25,0,375000);
        m.update(J{{"id",name},{"recipe",name},{"count",1},{"cycle",.625},{"crafts",rate},
                   {"ports",{pin(in,-1),pin(out,1)}}});
        return m;
    };
    ir["modules"]={line("producer","input","mid",2),line("a","mid","A",1),line("b","mid","B",1)};
    {
        // Either withdrawal can consume the external unit. The other one
        // must then receive the entire local unit. Keep the common circuit
        // in competition and verify that the assignment is replayable.
        auto split=ir;
        split["modules"][0]["crafts"]=1.;
        split["nets"]["input"]=item(1);
        split["nets"]["mid"]=item(1);
        Physical model(split);
        auto search=model.search();
        bool shared=false,separate=false,ordered=false;
        for(auto& e:search.at("trace"))if(e.contains("station_choice")){
            auto& choice=e.at("station_choice");
            ensure(e.at("repair_of")<e.at("version")&&!choice.at("banks").empty(),"station lost its parent");
            if(choice.at("circuit")>=0&&e.value("reviewed",false))ordered=true;
        }
        for(auto& v:search.at("archive")){
            auto plan=v.at("placement");
            if(!plan.contains("external_stations"))continue;
            auto& ids=plan.at("external_stations").at("mid");
            if(ids.empty()?shared:separate)continue;
            auto replay=model.replay(plan);
            ensure(replay.summary.at("body_area")==v.at("body_area"),"station assignment changed on replay");
            if(ids.empty()){shared=true;continue;}
            separate=true;
            ensure(ids.size()==1,"wrong residual cut");
            int id=ids.at(0);
            ids.push_back(id);
            bool rejected=false;
            try{model.replay(plan);}catch(const invalid_argument&){rejected=true;}
            ensure(rejected,"replay allowed duplicate withdrawals");
        }
        ensure(shared&&separate&&ordered&&search.at("attempts")<=128,
               "external allocation or traversal alternatives never reached installation");
        // Force failure after allocation, before a successful parent exists.
        // The second generation must still have its predecessor's station
        // decisions, without borrowing earlier samples or rejecting a cut.
        split["optimization"].update(J{{"workers",1},{"islands",1},{"passes",6}});
        for(auto& item:split.at("hardware").at("items"))
            if(item.value("kind","")=="pole")item["radius"]=.5;
        auto paused=Physical(split).search();
        auto& report=paused.at("profile").at("diagnostics");
        ensure(paused.at("attempts")<=12&&paused.at("valid")==0&&
               report.at("resumed_station_trials")>0&&report.at("learned_conflicts")==0&&
               ranges::any_of(paused.at("trace"),[](const J& e){
                   return e.value("generation",-1)==1&&e.value("repair_generation",-1)==0&&
                          e.contains("station_choice")&&e.value("error","")=="power coverage";
               }),"a failed parent closed a different generation's station alternatives");
    }
    {
        auto pair=ir;
        pair["modules"]={line("producer","input","mid",1),line("a","mid","A",1)};
        pair["nets"].erase("B");
        pair["nets"]["input"]=item(1);
        pair["hardware"]["items"]["fast-inserter"]["vectors"]={{"rings",{1,2}},
            {"diagonal",true},{"free",true},{"offset",false}};
        pair["adjustable"]=true;
        pair["optimization"]["rounds"]=0;
        Physical model(pair);
        auto search=model.search();
        set<J> tried;
        for(auto& r:search.at("archive")){
            auto& placement=r.at("placement");
            if(!placement.contains("direct_offsets")||!tried.insert(placement.at("direct_offsets")).second)continue;
            auto replay=model.replay(placement);
            ensure(replay.summary.at("body_area")==r.at("body_area"),"different direct contacts on replay");
            if(tried.size()==2)break;
        }
        ensure(tried.size()==2&&search.at("attempts")<=64,"only a locally preferred contact survived");
    }
    auto internal=run(ir);
    ensure(internal.summary.at("body_area")<=88&&internal.profile.at("attempts")<=128,
           "equal-body routing grids lost the compact exploration start");
    {
        auto bounded=ir;
        bounded["optimization"]["max_area"]=90;
        auto result=run(bounded);
        ensure(result.summary.at("body_area")<=90&&result.profile.at("attempts")<=128,
               "an over-limit parent could not continue into a legal installation");
        auto search=Physical(bounded).search();
        int regions=0,parents=0;
        bool partial=false,whole=false;
        map<array<int,3>,J> proposals;
        for(auto& e:search.at("trace")){
            if(e.contains("origin")&&e.contains("repair_excess_area")){
                ensure(e.at("repair_excess_area")>0,"a feasible start was counted as over limit");
                ++parents;
            }
            if(e.contains("joint_proposals"))
                proposals[{e.at("island"),e.at("generation"),e.at("version")}]=e.at("joint_proposals");
            if(e.contains("region")){
                auto& cut=e.at("region");
                auto count=cut.at("banks").size(),groups=e.at("groups").get<size_t>();
                auto id=array<int,3>{e.at("island"),e.at("generation"),e.at("repair_of")};
                ensure(count>=2&&count<=groups&&cut.at("boundary")>0&&
                       cut.at("boundary")==cut.at("factors").size()&&
                       ranges::count(proposals.at(id),J{{"banks",cut.at("banks")},{"shift",cut.at("shift")}})==1,
                       "missing or duplicate joint move or boundary");
                partial|=count<groups&&cut.at("relief")>0;
                whole|=count==groups&&cut.at("relief")>0;
                ++regions;
            }
            if(e.value("reviewed",false)||e.at("phase")=="validated")
                ensure(e.at("body_area")<=90,"over-limit parent entered the sample set");
        }
        ensure(parents>0,"no continuation across the area boundary");
        ensure(ranges::any_of(search.at("trace"),[](const J& e){
            return e.contains("relative_motion")&&e.at("relative_motion").at("poses").size()>=2;
        }),"relative motion was only a proposal, never a physical trial");
        auto& stats=result.profile.at("diagnostics");
        ensure(partial&&whole&&stats.at("joint_moves")>=regions&&stats.at("largest_region")==3&&
               stats.at("area_parents")==parents,"service lost the repair history");
    }
    // The same geometry can have different delay. An area-only witness
    // applies to a single delivery, never to the competing version.
    for(bool competing:{false,true}){
        auto bounded=ir;
        int limit=competing?99:105;
        if(!competing){
            bounded["modules"][2]["ports"][1]["net"]="A";
            bounded["nets"].erase("B");
            bounded["nets"]["A"]=item(0,2);
        }
        bounded["optimization"]["max_area"]=limit;
        auto search=Physical(bounded).search();
        int byLimit=0,byWitness=0,ties=0;
        auto& trace=search.at("trace");
        for(auto& e:trace)if(e.contains("area_lower_bound")){
            auto lower=e.at("area_lower_bound").get<int>();
            if(e.value("reviewed",false)){
                ensure(lower<=e.at("body_area"),"area bound exceeded installed footprint");
                ties+=lower==e.at("body_area");
            }
            if(e.at("phase")!="bounded")continue;
            ensure(!e.contains("error")&&!e.contains("reviewed")&&e.at("generation")==1&&
                   e.at("sample")>=2&&e.contains("moved"),"pruned a required sample or future start");
            if(e.contains("limit")){
                ensure(lower>limit&&e.at("limit")==limit,"pruned a legal area");
                ++byLimit;
            }else{
                auto& id=e.at("witness");
                ensure(lower>e.at("witness_area")&&ranges::any_of(trace,[&](const J& w){
                    return w.value("reviewed",false)&&w.at("island")==e.at("island")&&w.at("branch")==e.at("branch")&&
                           w.at("generation")==id.at(0)&&w.at("version")==id.at(1)&&w.at("version")<e.at("version")&&
                           w.at("body_area")==e.at("witness_area");
                }),"missing strictly better checked layout");
                ++byWitness;
            }
        }
        ensure((competing?!byWitness:byWitness&&ties)&&search.at("profile").at("proven_skips")==byLimit+byWitness,
               "missing area proof or equality checks");
        if(competing){
            ensure(!search.at("archive").empty()&&ranges::all_of(search.at("archive"),[](const J& v){
                return v.at("topology").at("holding_items")>0;
            }),"missing operating objective on a contested flow");
            Physical plan(bounded);
            auto& archive=search.at("archive");
            auto id=[](const J& row){
                return array<int,4>{row.at("generation"),row.at("island"),row.at("branch"),row.at("version")};
            };
            map<array<int,4>,const J*> owners;
            for(auto& row:archive)if(!row.contains("local_variant"))owners[id(row)]=&row;
            bool distinct=false;
            for(auto& row:archive)if(row.contains("local_variant")){
                auto& from=*owners.at(id(row));
                auto installed=plan.replay(row.at("placement"));
                for(auto key:{"body_area","bill","variable_us","topology"})
                    ensure(installed.metrics.at(key)==row.at(key),"local service decision changed during replay");
                // Static area and inventory do not bound delivery times.
                distinct|=row.value("eligible",false)&&row.at("body_area")>=from.at("body_area")&&
                    row.at("topology").at("holding_items")>=from.at("topology").at("holding_items")&&
                    row.at("topology").at("timing")!=from.at("topology").at("timing");
            }
            ensure(distinct&&owners.size()==search.at("valid")&&search.at("attempts")<=128,
                   "a static local frontier hid a distinct service process or inflated the sample count");
            continue;
        }
        Physical plan(bounded);
        auto config=searchSettings(plan.ir);
        config["external_review"]=true;
        auto external=invokePhysical(plan.ir,plan.hardware,config,false);
        ensure(ranges::none_of(external.at("trace"),[](const auto& e){return e.contains("witness");})&&
               !external.at("frontier").empty(),"static ranking excluded an external review candidate");
    }
    {
        auto tight=ir;
        tight["regulation"]="quota";
        for(auto& row:tight["hardware"]["items"])if(row.value("kind","")=="pole")row["radius"]=2.5;
        run(tight);
        // The standard wire reaches a powered site directly. Constrain both
        // endpoints to force a new joint placement without expanding the site.
        tight["hardware"]["circuit_reach"]["assembling-machine-3"]=3.5;
        tight["hardware"]["items"]["arithmetic-combinator"]["wire"]=3.5;
        Physical controlled(tight);
        auto trial=controlled.search();
        auto& trace=trial.at("trace");
        auto repaired=ranges::find_if(trace,[](const J& e){
            return e.value("request","")=="place controls and power"&&e.contains("repair_of")&&
                   e.at("phase")=="screened"&&e.at("power").value("policy","")=="cover";
        });
        ensure(repaired!=trace.end()&&trial.at("attempts")<=128&&ranges::any_of(trace,[&](const J& e){
            return e.at("island")==repaired->at("island")&&e.at("generation")==repaired->at("generation")&&
                   e.at("version")==repaired->at("repair_of")&&e.value("constraint","")=="controls";
        }),"controller site did not trigger joint power placement");
        auto& archive=trial.at("archive");
        auto winner=ranges::find_if(archive,[](const J& entry){return entry.at("placement").value("grid","")=="cover";});
        ensure(winner!=archive.end(),"no checked joint placement");
        controlled.replay(winner->at("placement"));
    }
    auto balanced=[](const Result& r){
        return !r.layout.contains("feed_shares")&&r.summary.at("signals").at("links")==0&&
               r.summary.at("signals").at("audit").at("balanced_forks")==1;
    };
    auto metered=[](const Result& r){
        auto& counters=r.layout.at("feed_shares");
        return counters.size()==1&&counters[0].at("watermark")==4&&counters[0].at("item")=="mid"&&
               counters[0].at("part")==1&&counters[0].at("total")==2;
    };
    ensure(balanced(internal)||metered(internal),"missing internal distribution proof");
    // Exercise the meter and both invalid replays even when an equal
    // physical fork wins with the complete equipment catalogue.
    auto serial=ir;
    auto& items=serial["hardware"]["items"];
    for(auto i=items.begin();i!=items.end();)
        if(i->value("kind","")=="splitter")i=items.erase(i);else ++i;
    auto controlled=run(serial);
    ensure(metered(controlled),"missing internal belt share");
    auto signals=ir;
    signals["signals"]="minimal";
    auto lean=run(signals);
    ensure(lean.summary.at("signals").at("links")<=internal.summary.at("signals").at("links")&&
           (balanced(lean)||lean.layout.at("feed_shares").size()==1),"minimum wiring lost essential flow control");
    signals["signals"]="strong";
    auto full=run(signals);
    ensure((balanced(full)||full.layout.at("feed_shares").size()==2)&&full.layout.at("quota_wires").empty(),
           "strong sharing must include both branches without imposing a quota");
    signals["signals"]="none";
    bool stopped=false;
    try{Physical(signals).replay(controlled.design.at("placement").at("physical"));}
    catch(const invalid_argument& e){stopped=string_view(e.what())=="shared feed requires signals";}
    ensure(stopped,"no-wire plan accepted an uncontrolled competing branch");
    for(int i:{1,2})signals["modules"][i]["cycle"]=1.25;
    ensure(run(signals).summary.at("signals").at("links")==0,"physical balance required a signal");
    signals["regulation"]="quota";
    stopped=false;
    try{Physical wrong(signals);}catch(const invalid_argument&){stopped=true;}
    ensure(stopped,"no-wire mode accepted a quota");
    auto bare=ir;
    bare["hardware"]["items"].erase("decider-combinator");
    bare["hardware"].erase("circuit_reach");
    bool missing=false;
    try{Physical(bare).replay(controlled.design.at("placement").at("physical"));}
    catch(const invalid_argument& e){missing=string_view(e.what())=="missing pickup control";}
    ensure(missing,"accepted a competing branch without its measured decider");
    for(int i:{1,2})bare["modules"][i]["cycle"]=1.25;
    auto rated=run(bare);
    ensure(!rated.layout.contains("feed_shares"),"full-load taps required unused circuit devices");
    ensure(balanced(rated)||rated.summary.at("signals").at("audit").at("rated_direct_sources")==1,
           "shared direct supply was misreported as independent");
    bare["signals"]="strong";
    ensure(balanced(run(bare)),"unwired strict distribution lost its physical proof");
    ir["modules"].erase(0);
    ir["nets"].erase("input");
    ir["nets"]["mid"]=item(3);
    ir["nets"]["C"]=item(0,1);
    ir["modules"].push_back(line("c","mid","C",1));
    auto triple=run(ir);
    auto& shares=triple.layout.at("feed_shares");
    ensure(shares.size()==2&&shares[0].at("arrivals")==shares[1].at("arrivals")&&
           shares[0].at("stock")==shares[1].at("stock")&&shares[0].at("gate")!=shares[1].at("gate")&&
           shares[0].at("pickups")!=shares[1].at("pickups"),"only sensors may be shared");
    for(auto& q:shares)ensure(q.at("part")==1&&q.at("total")==3,"wrong competing share");
    for(auto& m:ir["modules"])m["ports"][1]["net"]="A";
    ir["nets"]={{"mid",item(3)},{"A",item(0,3)}};
    ensure(!run(ir).layout.contains("feed_shares"),"split rows serving one output competed with each other");
}
void fluidChoices(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["optimization"]={{"islands",1},{"workers",1},{"rounds",0},{"samples",2},{"passes",24}};
    J fluid={{"kind","fluid"},{"supply",1.},{"demand",0},{"temperature",25}};
    ir["nets"]={{"one",fluid},{"two",fluid},{"solid",item(1)},{"out",item(0,1)}};
    auto row=device(2,1,0,150000);
    row.update(J{{"id","combine"},{"recipe","combine"},{"count",1},{"crafts",1.},{"cycle",1.},
                  {"ports",{pin("one",-1),pin("two",-1),pin("solid",-1),pin("out",1)}}});
    // The first socket is the only inlet for "two". Of the remaining
    // choices for "one" only the opposite side leaves both belt faces free.
    auto inlet=[](int box,double x,double y){
        return J{{"direction",0},{"role","input"},{"flow_direction","input"},{"index",box},{"x",x},{"y",y}};
    };
    auto side=inlet(2,3.5,1.5),bottom=inlet(3,1.5,3.5);
    side["filter"]=bottom["filter"]="one";
    row["fluid_ports"]={inlet(1,1.5,-.5),side,bottom};
    ir["modules"]=J::array({row});
    Physical problem(ir);
    auto found=problem.search();
    auto it=ranges::find_if(found.at("archive"),[](auto& r){return r.at("placement").contains("sockets");});
    ensure(found.at("attempts")<=24&&it!=found.at("archive").end(),"lost a feasible fluid assignment");
    auto layout=it->at("placement");
    ensure(layout.at("sockets").at(0).at(1)==J::array({4,1}),"wrong fluid face binding");
    problem.replay(layout);
    layout["sockets"][0][1]={1,1};
    bool refused=false;
    try{problem.replay(layout);}catch(const exception&){refused=true;}
    ensure(refused,"accepted two fluids on one socket");
    {
        // Two solid streams exceed the combined long arm. Independent
        // near belts and a far output must cross the real fluid headers.
        auto wet=ir;
        auto& line=wet["modules"][0];
        line["count"]=line["crafts"]=2;
        line["ports"]={pin("one",-1),pin("two",-1),pin("a",-3),pin("b",-3),pin("out",1)};
        line["fluid_ports"]={inlet(1,1.5,-.5),bottom};
        fluid["supply"]=2;
        wet["nets"]={{"one",fluid},{"two",fluid},{"a",item(6)},{"b",item(6)},{"out",item(0,2)}};
        fluid["supply"]=1;
        Physical belts(wet);
        auto archive=belts.search().at("archive");
        auto separate=ranges::find_if(archive,[](auto& entry){
            auto& d=entry.at("placement");
            return d.contains("faces")&&d.at("faces")[0][1]=="separate";
        });
        ensure(separate!=archive.end(),"independent belts did not compete with the mixed terminal");
        auto result=belts.replay(separate->at("placement"));
        ensure(result.summary.at("machines")==2&&result.summary.at("targets").at("out")==2,
               "independent feeds changed production");
    }
    // Fill every outside tile. The repeated grouping must not consume
    // the 24 pose trials, and the exported error must identify its row.
    row["size"]={2,2};
    row["ports"]={pin("solid",-1),pin("out",1)};
    row["fluid_ports"]=J::array();
    ir["nets"]={{"solid",item(1)},{"out",item(0,1)}};
    for(int j=0;j<8;++j){
        string key="liquid-"+to_string(j);
        double x=.5+j%2,y=j%4<2?-.5:2.5;
        if(j>=4)swap(x,y);
        auto socket=inlet(j+1,x,y);
        socket["filter"]=key;
        row["fluid_ports"].push_back(socket);
        row["ports"].push_back(pin(key.c_str(),-1));
        ir["nets"][key]=fluid;
    }
    ir["modules"]=J::array({row});
    ir["limit"]=1;
    bool explained=false;
    try{run(ir);}catch(const Issue& e){
        explained=e.code=="NO_LAYOUT"&&e.details.at("skipped_mappings")>0&&e.details.at("attempts")<24&&
            e.details.at("mapping_failures").at("combine").at(0).at("constraint")=="interface";
    }
    ensure(explained,"repeated interface conflict lost its cause or consumed the trial budget");
}
void mixedSupply(const J& hw){
    // One cable assembler makes 3/s, the external belt adds another 1.5/s.
    // The circuit and its dedicated iron input are tied at 1.5/s.
    auto linePair=inserters(hw);
    linePair["modules"].erase(3);
    linePair["modules"].erase(1);
    for(auto& row:linePair["modules"]){
        row["watts"]=155000;row["count"]=1;row["crafts"]=1.5;
    }
    linePair["nets"]={{"copper-plate",item(1.5)},{"copper-cable",item(1.5)},{"iron-plate",item(1.5)},
                      {"electronic-circuit",item(0,1.5)}};
    linePair["nets"]["electronic-circuit"]["stack_size"]=200;
    linePair["input_limits"]={{"copper-plate",1.5},{"copper-cable",1.5},{"iron-plate",1.5}};
    auto pair=run(linePair);
    int exits=0;
    for(auto& path:pair.layout.at("paths"))if(path.at("key")=="electronic-circuit")
        for(auto& tap:path.at("taps")){
            auto& arm=pair.layout.at("entities").at(tap.at(2).get<int>()-1);
            auto& type=hw.at("items").at(str(arm.at("name")));
            ensure(type.at("rotation").get<double>()*60>=1.5,"a finished craft must wait for the next swing");
            ++exits;
        }
    ensure(exits==1,"missing circuit discharge");
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["nets"]={{"feed",item(2)},{"mid",item()},{"out-A",item(0,1)},{"out-B",item(0,1)}};
    ir["input_limits"]={{"feed",2}};
    auto line=[&](const char* name,const char* in,double use,const char* out,double supply){
        auto row=device(2,.75,0,155000);
        row.update(J{{"id",name},{"recipe",name},{"cycle",.75},{"count",1},{"crafts",1.},
                     {"ports",{pin(in,-use),pin(out,supply)}}});
        ir["modules"].push_back(move(row));
    };
    line("a","feed",1,"mid",4.5);line("b","feed",1,"mid",4.5);
    line("c","mid",5,"out-A",1);line("d","mid",4,"out-B",1);
    ir["allowed_devices"]=Compiler({}).prepare(ir).form.at("settings").at("allowed_devices");
    ir["allowed_devices"]["belts"]={"transport-belt"};
    Physical p(ir);
    auto check=[](const Result& r,bool fixed){
        if(fixed){
            auto& shares=r.layout.at("feed_shares");
            ensure(shares.size()==1&&shares[0].at("item")=="mid"&&shares[0].at("part")==4&&
                   shares[0].at("total")==9&&shares[0].at("deposits").size()==2,
                   "an interleaved supply must count both deposits even with saturated consumers");
        }else ensure(!r.layout.contains("feed_shares")&&!r.layout.contains("feed_wires"),
                     "independently supplied withdrawals acquired a shared meter");
        vector<double> net(4);
        bool belt=false;
        for(auto& path:r.layout.at("paths"))if(path.at("key")=="mid"){
            if(path.contains("direct")){
                auto& link=path.at("direct");
                ensure(!fixed&&link.at(2)>0&&link.at(2)<=path.at("capacity"),"invalid direct supply");
                net.at(link.at(0).get<int>()-1)+=link.at(2).get<double>();
                net.at(link.at(1).get<int>()-1)-=link.at(2).get<double>();
                continue;
            }
            belt=true;
            // The installed hands may divide one withdrawal. Preserve the
            // order of machine stops and check every physical cut as well.
            double flow=0;
            vector<std::pair<int,double>> transfers;
            for(auto& tap:path.at("taps")){
                int machine=tap.at(0);
                double quantity=tap.at(3);
                if(transfers.empty()||transfers.back().first!=machine)transfers.emplace_back(machine,0.);
                transfers.back().second+=quantity;
                flow+=quantity;
                net.at(machine-1)+=quantity;
                ensure(flow>=0&&flow<=7.5,"invalid single-lane cut");
            }
            ensure(flow==0&&!transfers.empty(),"incomplete supply");
            if(fixed)ensure(transfers==vector<std::pair<int,double>>{{1,4.5},{4,-4},{2,4.5},{3,-5}},"wrong supply order");
        }
        ensure(net==vector<double>{4.5,4.5,-5,-4},"wrong intermediate supply at a machine");
        return belt;
    };
    auto result=run(ir);
    ensure(!check(result,false)&&nearly(result.summary.at("direct_transfers").at("rate"),9.),
           "an asymmetric contact failed to transfer the residual unit");
    auto alternatives=p.search();
    auto& candidates=alternatives.at("archive");
    auto mixed=ranges::find_if(candidates,[](const J& row){return row.at("direct")==2;});
    ensure(mixed!=candidates.end()&&check(p.replay(mixed->at("placement")),false),
           "missing mixed direct and belt supply");
    auto strict=ir;
    strict["signals"]="strong";
    bool uncontrolled=false;
    try{Physical(strict).replay(result.design.at("placement").at("physical"));}
    catch(const invalid_argument& e){uncontrolled=string_view(e.what())=="shared output bypasses pickup control";}
    ensure(uncontrolled,"a direct arm bypassed a strict split on the same output inventory");
    auto controlled=run(strict);
    ensure(controlled.layout.contains("feed_shares")&&!controlled.layout.at("feed_shares").empty(),
           "missing shortage control on a fractional shared source");
    ensure(check(p.replay({{"batch_inputs",true},{"chains",{{3,1},{0,6,2,4},{5},{7}}},
                    {"depth",9},{"effort",2},{"gap",2},{"height",16},{"opposed",true},
                    {"poses",{{4,1,0,J::array({1})},{4,8,2,J::array({1})},{11,6,0,J::array({1})},{12,1,0,J::array()}}},
                    {"power_entry",{6,1}},{"variant",1},{"width",24}}),true),"missing ordered belt supply");
    // Replace one producer with the same flow at the boundary. The first
    // consumer must draw four before the on-site producer adds another 4.5.
    ir["modules"].erase(1);
    ir["nets"]["feed"]=item(1);
    ir["nets"]["mid"]=item(4.5);
    ir["input_limits"]={{"feed",1},{"mid",4.5}};
    auto transfers=[&](){
        auto result=run(ir);
        vector<double> amounts;
        for(auto& path:result.layout.at("paths"))if(path.at("key")=="mid")
            for(auto& tap:path.at("taps"))amounts.push_back(tap.at(3));
        return amounts;
    };
    ensure(transfers()==vector<double>{-4,4.5,-2.5,-2.5},"the inlet displaced the local producer");
    ir["input_rules"]={{"mid",{{"edge","left"},{"through",true}}}};
    // The previous sequence peaks at 5. With 10.5 reserved for other
    // copies it exceeds the full 15/s belt.
    auto blocked=Physical(ir).search();
    ensure(blocked.at("archive").empty()&&blocked.at("trace")[0].at("error")=="no capacity-feasible supply order",
           "shared supply displaced through traffic");
    ir["modules"][1]["ports"][0]["amount"]=4.5;
    ir["modules"][2]["ports"][0]["amount"]=4.5;
    ensure(transfers()==vector<double>{-4.5,4.5,-4.5},"lost a balanced through connection");
    ir.erase("input_rules");
    ir["input_speed"]=15;
    ir["optimization"]={{"workers",1},{"islands",1},{"rounds",0},{"passes",24},{"samples",2}};
    for(int inlets:{1,2}){
        // One consumer uses local output. Each pair of other consumers
        // requires 9/s: too much for a shared lane but within a whole belt.
        ir["input_layout"]=inlets==1?"distributed":"centralized";
        ir["modules"][2]["count"]=ir["modules"][2]["crafts"]=2*inlets;
        ir["nets"]["mid"]=item(9*inlets);
        ir["nets"]["out-B"]=item(0,2*inlets);
        ir["input_limits"]["mid"]=9*inlets;
        auto actual=run(ir);
        int imports=0,local=0;
        for(auto& port:actual.layout.at("ports"))if(port.at("item")=="mid"){
            ensure(port.at("required_rate")==9,"on-site production counted as an import");
            ++imports;
        }
        for(auto& path:actual.layout.at("paths"))if(path.at("key")=="mid"){
            double net=0;
            for(auto& t:path.at("taps"))net+=t.at(3).get<double>();
            if(abs(net)<1.e-6)++local;
        }
        ensure(imports==inlets&&local==1,"lost the independent internal supply");
    }
    // Reverse the cut. Two deposits can leave separately while the
    // third serves the only internal consumer.
    ir["modules"].erase(2);
    ir["modules"][0]["count"]=ir["modules"][0]["crafts"]=3;
    ir["nets"]={{"feed",item(3)},{"mid",item(0,9)},{"out-A",item(0,1)}};
    ir["input_limits"]={{"feed",3}};
    auto shipped=run(ir);
    int exitsMid=0;
    double exported=0;
    for(auto& port:shipped.layout.at("ports"))if(port.at("item")=="mid"){
        double rate=port.at("required_rate");
        ensure(rate>0&&rate<=7.5,"external deposit exceeds a lane");
        exported+=rate;
        ++exitsMid;
    }
    ensure(exitsMid==2&&nearly(exported,9)&&shipped.summary.at("retention").empty(),
           "acyclic delivery gained a stock gate or lost a release lane");
    ir["outlet_reserves"]={{"mid",9}};
    auto guarded=run(ir);
    ensure(guarded.summary.at("retention").size()==1&&
           guarded.summary.at("retention")[0].at("minimum")==9,
           "a manual discharge reserve was ignored");
}
void transferNetworks(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["optimization"]={{"seed",0},{"islands",1},{"workers",1},{"rounds",0},{"samples",2},{"passes",8},{"guide","off"}};
    auto op=[](int i,int n,int size,int rate,J pins){
        auto a=device(3,double(rate)/n,0,150000);
        string key="step-"+to_string(i);
        a.update(J{{"id",key},{"recipe",key},{"size",{size,size}},{"count",n},{"cycle",1.},{"crafts",rate},{"ports",move(pins)}});
        return a;
    };
    // Two open terminals, one machine. A premium hand is allowed, but
    // neither its rotation nor a second base is needed for these cuts.
    for(int rate:{3,6}){
        auto sized=ir;
        sized["hardware"]["items"]["bulk-inserter"]["qualities"]["rare"]=
            {{"rotation",.064},{"extension",.16},{"watts",350000},{"quality_level",2}};
        sized["allowed_devices"]={{"arms",{"bulk-inserter@rare","bulk-inserter","fast-inserter"}}};
        sized["modules"]=J::array({op(0,1,3,rate,{pin("feed",-1),pin("out",1)})});
        sized["nets"]={{"feed",item(rate)},{"out",item(0,rate)}};
        auto built=run(sized);
        int hands=0;
        for(auto& e:built.layout.at("entities"))if(str(e.at("name")).ends_with("inserter")){
            ++hands;
            ensure(e.at("name")== (rate==3?"fast-inserter":"bulk-inserter")&&e.value("quality","normal")=="normal",
                   "unnecessary grade on an open terminal");
        }
        ensure(hands==2&&built.summary.at("sizing")==built.metrics.at("sizing"),"redundant hands or missing sizing report");
    }
    // A fast hand cannot raise the capacity of an allowed inlet. One
    // station at 18/s needs two physical intakes even with a 20/s hand.
    {
        auto sized=ir;
        sized["input_layout"]="distributed";
        sized["input_speed"]=15;
        sized["hardware"]["items"]["bulk-inserter"]["qualities"]["legendary"]=
            {{"rotation",.1},{"extension",.25},{"watts",421000},{"quality_level",5}};
        sized["allowed_devices"]={{"arms",{"bulk-inserter@legendary","bulk-inserter","fast-inserter"}},
                                  {"belts",{"transport-belt"}}};
        sized["modules"]=J::array({op(0,1,3,1,{pin("feed",-18),pin("out",1)})});
        sized["nets"]={{"feed",item(18)},{"out",item(0,1)}};
        auto built=run(sized);
        int inlets=0;
        for(auto& port:built.summary.at("ports"))if(port.at("role")=="input"){
            ensure(port.at("loader")=="loader"&&nearly(port.at("required_rate"),9.),"overloaded inlet");
            ++inlets;
        }
        ensure(inlets==2,"high capacity hand hid a required input split");
    }
    // 81/s fits two express belts, or three fast belts which each serve
    // three whole machines. Both plans must reach the economic comparison.
    {
        auto grouped=ir;
        grouped["input_layout"]="centralized";
        grouped["allowed_devices"]={{"belts",{"transport-belt","fast-transport-belt","express-transport-belt"}}};
        grouped["modules"]=J::array({op(0,9,3,9,{pin("feed",-9),pin("out",1)})});
        grouped["nets"]={{"feed",item(81)},{"out",item(0,9)}};
        Physical engine(grouped);
        auto raw=engine.search();
        J choice;
        set<int> counts;
        for(auto& v:raw.at("archive"))if(v.value("eligible",false)){
            counts.insert(v.at("input_ports").get<int>());
            if(v.at("input_ports")==3)choice=v.at("placement");
        }
        ensure(counts.contains(2)&&counts.contains(3)&&raw.at("attempts")<=8,
               "inlet count was fixed before pricing or exceeded budget");
        auto check=[&](const Result& result){
            int inputs=0;
            for(auto& port:result.summary.at("ports"))if(port.at("role")=="input"){
                ensure(port.at("loader")=="fast-loader"&&nearly(port.at("required_rate"),27.),
                       "wrong inlet grade or uneven withdrawal");
                ++inputs;
            }
            ensure(inputs==3,"lost an inlet on replay");
        };
        check(engine.replay(choice));
        choice["inlet_counts"]["feed"]=1;
        bool rejected=false;
        try{engine.replay(choice);}catch(const invalid_argument&){rejected=true;}
        ensure(rejected,"undersized inlet plan was replayed");
        grouped["input_limits"]={{"feed",81}};
        grouped["allowed_devices"]["belts"]={"fast-transport-belt"};
        auto fast=run(grouped);
        check(fast);
        auto& tried=fast.profile.at("diagnostics").at("inlet_plans");
        ensure(tried.size()==1&&tried[0].at("inputs")[0].at("count")==3&&
               tried[0].at("inputs")[0].at("minimum_belt")=="fast-transport-belt"&&
               tried[0].at("passed")==fast.profile.at("feasible_seen"),"inlet report lost physical evidence");
    }
    // Different footprints and four pins. Independently replay the partial
    // transfer with one residual unit, even when a complete graph wins.
    ir["modules"]=J::array({op(0,2,3,4,{pin("feed",-1),pin("wire",1)}),
        op(1,1,4,1,{pin("wire",-3),pin("a",-1),pin("b",-1),pin("part",1)}),
        op(2,1,3,1,{pin("wire",-1),pin("arcs",1)})});
    ir["nets"]={{"feed",item(4)},{"wire",item()},{"a",item(1)},{"b",item(1)},{"part",item(0,1)},{"arcs",item(0,1)}};
    Physical contacts(ir);
    auto report=contacts.search();
    auto& archive=report.at("archive");
    auto partial=ranges::find_if(archive,[](const J& row){return row.at("direct")==2;});
    ensure(partial!=archive.end()&&report.at("attempts")<=8,"lost the partial contact candidate");
    auto mixed=contacts.replay(partial->at("placement"));
    auto& direct=mixed.summary.at("direct_transfers");
    ensure(direct.at("count")==2&&nearly(direct.at("rate"),3.)&&mixed.summary.at("topology").at("internal_belts")==1,
           "direct transfers lost the residual belt");
    auto full=run(ir);
    auto& connected=full.summary.at("direct_transfers");
    ensure(connected.at("count")==3&&nearly(connected.at("rate"),4.)&&
           full.summary.at("topology").at("internal_belts")==0,"lost a complete branched handoff");

    // A replayable trunk crosses four independent receivers. The upstream
    // label describes the entire belt, including the residual sent onward.
    ir["input_layout"]="centralized";
    ir["input_rules"]={{"feed",{{"edge","left"},{"through",true}}}};
    ir["modules"]=J::array();
    for(int i=0;i<4;++i)ir["modules"].push_back(op(i,1,3,1,{pin("feed",-2),pin("out",1)}));
    ir["nets"]={{"feed",item(8)},{"out",item(0,4)}};
    Physical p(ir);
    J decision={{"chains",J::array({{0,2,4,6},{1,3,5,7}})},{"depth",2},{"effort",2},{"gap",2},
                {"height",23},{"opposed",true},{"variant",0},{"width",44}};
    if(p.hardware.at("buffers").size()>1)decision["buffer"]=p.hardware.at("buffers").at(0).at("name");
    for(int i=0;i<4;++i){
        decision["poses"].push_back({7+8*i,i%2?16:1,0,J::array()});
        decision["supply_bus"].push_back({{"track",i*2},{"x",5+8*i},{"y",11},{"dir",1},{"side",i%2?1:-1},{"reverse",false}});
    }
    auto trunk=p.replay(decision);
    auto& info=trunk.summary.at("topology");
    ensure(info.at("trunks")==1&&info.at("takeoffs")==4,"lost trunk on replay");
    int q=15;
    for(auto& leaf:trunk.summary.at("branch_flows")){
        ensure(leaf.at("incoming")==q&&leaf.at("rate")==2&&leaf.at("onward")==q-2,"incorrect residual flow");
        q-=2;
    }
    ensure(q==7,"through capacity lost");
    decision["supply_bus"][1]["track"]=0;
    bool rejected=false;
    try{p.replay(decision);}catch(const invalid_argument&){rejected=true;}
    ensure(rejected,"the same stop was debited on two branches");
}
void directTree(J ir){
    ir["fixed_machines"]=true;
    ir["optimization"]={{"seed",7},{"islands",1},{"workers",1},{"rounds",0},{"samples",2},{"passes",32},{"guide","off"}};
    {
        auto simple=ir;
        simple.erase("input_limits");
        simple.at("modules")[0].erase("equipment");
        Physical model(simple);
        auto report=model.search();
        bool replayed=false;
        for(auto& trial:report.at("trace"))if(trial.contains("station_choice")&&trial.value("reviewed",false)){
            auto& choice=trial.at("station_choice");
            if(!choice.contains("joint"))continue;
            auto& changes=choice.at("joint");
            ensure(changes.size()==2&&changes[0].at("circuit")!=changes[1].at("circuit"),
                   "combined a station with itself");
            for(auto& v:report.at("archive"))if(v.at("version")==trial.at("version")){
                model.replay(v.at("placement"));replayed=true;break;
            }
        }
        ensure(replayed&&report.at("attempts")<=32&&
               report.at("profile").at("diagnostics").at("joint_station_trials")>0,
               "independent station changes never reached one installation");
    }
    ir["input_rules"]={{"iron-plate",{{"edge","left"},{"through",true}}}};
    Physical p(ir);
    J decision={{"batch_inputs",true},{"chains",J::array({J::array({1}),J::array({0})})},{"depth",9},
                {"effort",5},{"gap",2},{"height",6},{"opposed",true},{"poses",J::array({{3,0,2,J::array()}})},
                {"power_entry",{5,0}},{"variant",1},{"width",10}};
    bool congested=false;
    try{p.replay(decision);}catch(const invalid_argument& e){congested=string_view(e.what())=="routing congestion";}
    ensure(congested,"serial control did not reproduce congestion");
    decision["supply_fork"]={{"dir",1},{"reverse",false},{"side",1},{"track",0},{"x",7},{"y",4}};
    auto tree=p.replay(decision);
    auto& leaf=tree.layout.at("paths").at(1).at("branches").at(0);
    ensure(leaf.at("incoming")==15&&leaf.at("rate")==3&&leaf.at("onward")==12&&
           tree.layout.at("entities").at(leaf.at("splitter").get<int>()-1).at("output_priority")=="right",
           "incorrect branch flow or priority");
    auto search=p.search();
    set<int> sources;
    for(auto& event:search.at("trace")){
        if(event.contains("pending_supply_plans"))
            ensure(!event.at("neighborhood_complete").get<bool>(),"untried supply plans were reported as exhausted");
        if(!event.contains("topology_of"))continue;
        ensure(event.value("takeoffs",0)>0,"empty fork consumed a layout trial");
        sources.insert(event.at("topology_of").get<int>());
    }
    ensure(sources.size()>1&&search.at("attempts")<=32,"the first junction discarded other floorplans");
    for(auto& a:search.at("archive"))if(a.at("placement")==decision){
        int source=0;
        for(auto& event:search.at("trace"))
            if(event.contains("topology_of")&&event.at("version")==a.at("version"))source=event.at("topology_of");
        for(auto& event:search.at("trace"))
            if(event.at("version")==source&&event.value("error","")=="routing congestion"&&event.value("proposed_tree",false))
                return;
    }
    throw runtime_error("tree proposal required a successful serial routing");
}
void structuralChoices(const J& example){
    for(bool split:{false,true}){
        auto ir=plant(example.at("hardware"));
        ir["fixed_machines"]=true;
        ir["construction"]=example.at("construction");
        int count=split?5:2;
        auto gear=device(2,.75,0,300000),belt=gear,tunnel=gear;
        gear.update(J{{"id","gear"},{"recipe","iron-gear-wheel"},{"count",count},{"cycle",.5},{"crafts",1.5*count},
            {"ports",{pin("iron-plate",-2),pin("iron-gear-wheel",1)}}});
        belt.update(J{{"id","belt"},{"recipe","transport-belt"},{"count",count},{"cycle",.5},{"crafts",1.5*count},
            {"ports",{pin("iron-plate",-1),pin("iron-gear-wheel",-1),pin("transport-belt",2)}}});
        ir["modules"]={gear,belt};
        ir["nets"]={{"iron-plate",item(split?22.5:21)},{"iron-gear-wheel",item()},{"transport-belt",item(0,split?15:0)}};
        if(split){
            ir["input_layout"]="centralized";ir["input_speed"]=15;
        }else{
            tunnel.update(J{{"id","tunnel"},{"recipe","underground-belt"},{"count",2},{"cycle",1.},{"crafts",1.2},
                {"ports",{pin("iron-plate",-10),pin("transport-belt",-5),pin("underground-belt",2)}}});
            ir["modules"].push_back(tunnel);ir["nets"]["underground-belt"]=item(0,2.4);
        }
        Physical engine(ir);
        auto raw=engine.search();
        string field=split?"inlet_order":"direct_focus";
        auto& archive=raw.at("archive");
        auto found=ranges::find_if(archive,[&](auto& row){return row.at("placement").contains(field);});
        ensure(found!=archive.end()&&raw.at("attempts")<=128,"no validated structural alternative for "+field);
        auto placement=found->at("placement");
        auto alternative=engine.replay(placement);
        if(split){
            double total=0;int inlets=0;
            for(auto& port:alternative.layout.at("ports"))if(port.at("item")=="iron-plate"){
                total+=port.at("required_rate").get<double>();++inlets;
            }
            ensure(inlets==2&&nearly(total,22.5),"inlet regrouping changed the iron supply");
            auto& order=placement[field].at(1);
            order[1]=order[0];
        }else{
            ensure(placement.at(field)==J{4,"transport-belt"}&&
                   ranges::any_of(alternative.layout.at("paths"),[](auto& row){
                       return row.contains("direct")&&row.at("key")=="transport-belt";
                   }),"direct exchange did not move the handoff");
            placement[field][0]=100;
        }
        bool rejected=false;
        try{engine.replay(placement);}catch(const invalid_argument&){rejected=true;}
        ensure(rejected,"invalid structural choice was replayed");
    }
}
void intermediateCounts(const J& hw){
    // Two machines cover crafting. A single moving hand per face would
    // suggest five. Both intervening allocations must also be replayable.
    auto ir=plant(hw);
    auto m=device(2,3.5,0,155000);
    m.update(J{{"id","gear"},{"recipe","iron-gear-wheel"},{"cycle",.5},{"crafts",13.5},{"count",2},
               {"ports",{pin("iron-plate",-2),pin("iron-gear-wheel",1)}}});
    ir["modules"]=J::array({m});
    ir["nets"]={{"iron-plate",item(27)},{"iron-gear-wheel",item(0,13.5)}};
    ir["allowed_devices"]={{"arms",{"fast-inserter"}}};
    ir["optimization"].update(J{{"workers",1},{"islands",1},{"rounds",0},{"passes",16}});
    Physical p(ir);
    auto result=p.search();
    set<int> tried;
    for(auto& e:result.at("trace"))if(e.contains("request"))tried.insert(e.value("line_counts",J{2}).at(0).get<int>());
    ensure(tried==set<int>{2,3,4,5}&&result.at("attempts")<=16,"missed intermediate transfer counts");
    for(int n:{3,4}){
        auto& archive=result.at("archive");
        auto it=ranges::find_if(archive,[&](const J& row){return row.at("placement").value("line_counts",J{})==J{n};});
        ensure(it!=archive.end(),"missing intermediate plan");
        auto replay=p.replay(it->at("placement"));
        ensure(replay.summary.at("machines")==n&&nearly(replay.summary.at("inputs").at("iron-plate"),27),
               "resizing changed the external contract");
    }
}
void directCapacity(const J& hw){
    // Six dedicated sources leave 6/s for two additional machines.
    // A split output can also carry the residual on seven machines.
    auto ir=plant(hw);
    auto copper=device(3,1.25,0,300000);
    copper.update(J{{"id","wire"},{"recipe","copper-cable"},{"count",7},{"cycle",.5},{"crafts",16.5},
                     {"ports",{pin("copper-plate",-1),pin("copper-cable",2)}}});
    auto chip=device(2,.75,0,300000);
    chip.update(J{{"id","chip"},{"recipe","electronic-circuit"},{"count",6},{"cycle",.5},{"crafts",9.},
                   {"ports",{pin("iron-plate",-1),pin("copper-cable",-3),pin("electronic-circuit",1)}}});
    auto advanced=device(2,.75,0,300000);
    advanced.update(J{{"id","advanced"},{"recipe","advanced-circuit"},{"count",12},{"cycle",6.},{"crafts",1.5},
                       {"ports",{pin("electronic-circuit",-2),pin("plastic-bar",-2),pin("copper-cable",-4),
                                 pin("advanced-circuit",1)}}});
    ir["modules"]={copper,chip,advanced};
    ir["nets"]={{"copper-plate",item(16.5)},{"iron-plate",item(9)},{"plastic-bar",item(3)},
                {"copper-cable",item()},{"electronic-circuit",item(0,6)},{"advanced-circuit",item(0,1.5)}};
    ir["nets"]["electronic-circuit"]["stack_size"]=200;
    ir["optimization"].update(J{{"seed",42},{"max_area",1250},{"passes",40},{"islands",1},{"rounds",0}});
    auto fixed=ir;
    fixed["fixed_machines"]=true;
    auto installed=run(fixed);
    ensure(installed.summary.at("body_area")<=800&&installed.profile.at("attempts")<=40,
           "supply alternatives displaced the geometry moves of a fixed direct layout");
    auto result=run(ir);
    auto choice=result.design.at("placement").at("physical");
    auto counts=choice.value("line_counts",J{7,6,12});
    ensure((counts==J{8,6,12}||counts==J{7,6,12})&&result.profile.at("attempts")<=40,
           "changed a direct allocation or enlarged its budget");
    auto search=Physical(ir).search();
    ensure(ranges::any_of(search.at("trace"),[](const J& v){return v.value("line_counts",J{})==J{8,6,12};}),
           "never attempted the independent residual allocation");
    int cables=counts.at(0);
    map<int,double> load,served;
    double belt=0;
    for(auto& path:result.layout.at("paths"))if(path.at("key")=="copper-cable"){
        if(path.contains("direct")){
            auto& direct=path.at("direct");
            load[direct.at(0)]+=direct.at(2).get<double>();
            served[direct.at(1)]+=direct.at(2).get<double>();
        }
        for(auto& tap:path.at("taps"))if(tap.at(3)>0){
            load[tap.at(0)]+=tap.at(3).get<double>();
            belt+=tap.at(3).get<double>();
        }
    }
    for(int i=1;i<=6;++i)ensure(nearly(served[cables+i],4.5),"missing direct chip feed");
    double total=0;
    for(int i=1;i<=cables;++i){
        ensure(load[i]<=5.+1e-8,"split output exceeds cable machine capacity");
        total+=load[i];
    }
    ensure(nearly(total,33.)&&belt>0,"missing residual cable belt");
    choice["line_counts"]=counts;
    choice["line_counts"][0]=9;
    try{Physical(ir).replay(choice);}catch(const invalid_argument&){return;}
    throw runtime_error("accepted an unplanned machine count");
}
void rateBoundaries(J ir){
    auto& row=ir["modules"][0];
    row.erase("equipment");
    auto setRate=[&](double q){
        row["crafts"]=q;
        ir["nets"]["iron-plate"]["supply"]=2*q;
        ir["nets"]["iron-gear-wheel"]["demand"]=q;
        ir["input_limits"]["iron-plate"]=2*q;
    };
    auto fixedRejected=[&](){
        auto fixed=ir;fixed["fixed_machines"]=true;
        try{Compiler({}).prepare(fixed);}catch(const invalid_argument&){return;}
        throw runtime_error("accepted an infeasible fixed plan");
    };
    ir["optimization"]["max_area"]=180;
    setRate(7.5);
    ensure(run(ir).summary.at("machines")==1,"rounded exact capacity up");
    setRate(7.50000001);
    fixedRejected();
    auto resized=run(ir);
    ensure(resized.summary.at("machines")==2,"insufficient starting count blocked resizing");
    auto invalid=resized.design.at("placement").at("physical");
    invalid["line_counts"]={1};
    bool rejected=false;
    try{Physical(ir).replay(invalid);}catch(const invalid_argument&){rejected=true;}
    ensure(rejected,"replay admitted a count below the speed minimum");
    row["count"]=2;
    ensure(run(ir).code==resized.code,"initial count changed the feasible allocation");
    row["count"]=1;
    ir["optimization"]["max_area"]=44;
    setRate(4.5e-7);
    for(bool fixed:{false,true}){
        auto small=ir;small["fixed_machines"]=fixed;
        auto exact=run(small);
        small.erase("input_limits");
        ensure(run(small).code==exact.code&&exact.summary.at("inputs").at("iron-plate")==9.e-7,
               "lost the exact small-rate boundary");
    }
    J window={{"supplied",{{"iron-plate",9.e-7}}},{"delivered",{{"iron-gear-wheel",4.5e-7}}},
              {"net_manufactured",{{"iron-gear-wheel",4.5e-7}}}};
    J report={{"unit","per_second"},{"passed",true},{"windows",{window,window,window}}};
    auditRates(ir,report);
    ensure(report.at("passed")==true,"exact measured rate rejected");
    auto intake=ir;
    intake["nets"]["iron-plate"]["consumption_target"]=9.e-7;
    auto unchecked=report;
    auditRates(intake,unchecked);
    ensure(!unchecked.at("passed").get<bool>(),"supply alone cannot prove consumption");
    auto consumed=report;
    for(auto& w:consumed["windows"])w["net_manufactured"]["iron-plate"]=-9.e-7;
    auditRates(intake,consumed);
    ensure(consumed.at("passed")==true,"measured consumption rejected");
    auto idle=report;
    idle["windows"][1]["delivered"]["iron-gear-wheel"]=0.;
    auditRates(ir,idle);
    ensure(idle.at("passed")==false,"zero delivery passed a small positive target");
    ir["input_limits"]["iron-plate"]=1.e-8;
    fixedRejected();
    auto result=Physical(ir).search();
    ensure(result.at("attempts")==0&&result.at("trace")[0].at("error")=="input limit",
           "small explicit input ignored by search");
    auditRates(ir,report);
    ensure(report.at("passed")==false&&report.at("errors").size()==3,"small measured input cap ignored");
}
void shortFaces(const J& example){
    auto plan=Compiler({}).prepare(example);
    auto settings=plan.form.at("settings");
    settings["allowed_devices"]["arms"]={"inserter","fast-inserter","bulk-inserter"};
    settings["fixed_machines"]=true;
    settings["optimization"].update(J{{"mode","auto"},{"auto_limit",true},{"shape","wide"},{"guide","off"}});
    auto result=run(fcc::apply(plan.source,settings));
    ensure(result.profile.at("attempts")<=128&&result.summary.at("machines")==10&&
           result.summary.at("inputs").at("iron-plate")==22.5&&result.summary.at("targets").at("transport-belt")==15.,
           "short-arm grouping changed production");
    for(auto& e:result.layout.at("entities"))ensure(e.at("name")!="long-handed-inserter","used a disabled arm");
}
void transferChoices(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    auto row=device(2,1.,0,150000);
    row.update(J{{"id","recycle"},{"recipe","recycle"},{"machine_type","furnace"},{"machine","recycler"},
                 {"size",{2,4}},{"ejection",{0,-1}},{"cycle",1.},{"crafts",.5},{"count",1},
                 {"ports",{pin("feed",-1),pin("a",1),pin("b",1),pin("c",1)}}});
    ir["modules"]=J::array({row});
    ir["nets"]={{"feed",item(.5)},{"a",item(0,.5)},{"b",item(0,.5)},{"c",item(0,.5)}};
    ir["optimization"].update(J{{"islands",1},{"rounds",0}});
    Physical problem(ir);
    auto result=problem.search();
    ensure(result.at("attempts")<=32,"transfer alternatives exceeded the island budget");
    bool sorter=false,parallel=false,mixed=false;
    for(auto& entry:result.at("archive")){
        auto& placement=entry.at("placement");
        auto modes=placement.at("transfers").get<map<int,string>>();
        if(modes.at(0).starts_with("mix")){
            if(!mixed){
                auto replay=problem.replay(placement);
                auto& summary=replay.layout.at("sorting").at("summary");
                mixed=summary.at("trunks")==1&&summary.at("filters")==2&&summary.at("outlets")==3;
                ensure(mixed,"shared discharge did not separate three products");
            }
            continue;
        }
        bool separate=modes.at(0)=="parallel";
        ensure(separate||modes.at(0)=="sorter","unrecorded transfer decision");
        if(separate?parallel:sorter)continue;
        auto replay=problem.replay(placement);
        int boxes=0,relays=0,outputs=0;
        for(auto& e:replay.layout.at("entities")){
            boxes+=e.at("name")=="wooden-chest";
            if(!e.value("use_filters",false))continue;
            if(e.value("filter_mode","")=="blacklist"){
                ensure(e.at("filters").size()==2,"sorting transfer loses a product");
                ++relays;
            }else ++outputs;
        }
        if(separate)parallel=!boxes&&!relays&&outputs==3;
        else{
            sorter=boxes==2&&relays==1&&outputs==3;
            production::Graph graph(problem.ir);
            auto topology=logistics::Decision::read(graph,replay.design.at("placement").at("transport"),true);
            map<int,set<int>> storage;
            for(auto& n:topology.nodes)if(n.inventory>=0)storage[n.inventory].insert(n.material);
            ensure(storage.size()==2&&ranges::any_of(storage,[](auto& entry){return entry.second.size()==3;}),
                   "sorting bins lost the common upstream inventory");
            ensure(ranges::count_if(topology.resources,[](auto& r){return r.excluded.size()==2;})==1,
                   "lost reserved products on the sorting relay");
        }
    }
    ensure(sorter&&parallel,"automatic furnace discharge alternatives did not both survive replay");
    // Two unrelated processes must be able to change their transfer modes
    // in one branch. A choice made at the first device survives the next.
    auto second=row;
    second["id"]="second";
    second["recipe"]="another";
    for(auto& port:second["ports"]){
        auto name=str(port.at("net"));
        port["net"]="other-"+name;
        ir["nets"]["other-"+name]=ir.at("nets").at(name);
    }
    ir["modules"].push_back(second);
    ir["optimization"]["passes"]=64;
    Physical pair(ir);
    auto combined=pair.search();
    auto both=ranges::find_if(combined.at("archive"),[](const J& entry){
        auto modes=entry.at("placement").at("transfers").get<map<int,string>>();
        return modes[0]=="parallel"&&modes[1]=="parallel";
    });
    ensure(combined.at("attempts")<=64&&both!=combined.at("archive").end(),"could not combine two independent transfer choices");
    pair.replay(both->at("placement"));
}
void mixedTransfers(const J& hw){
    // The precursor is internal. The finished product needs more direct
    // drops than the remaining perimeter, even on the fastest belt.
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    ir["allowed_devices"]={{"arms",{"bulk-inserter"}},{"buffers",{"wooden-chest"}}};
    auto upstream=device(3,1.2,0,375000),press=upstream;
    upstream.update(J{{"id","up"},{"recipe","feed"},{"cycle",1},{"crafts",3.6},{"count",3},
                       {"ports",{pin("ore",-10),pin("feed",10)}}});
    press.update(J{{"id","down"},{"recipe","press"},{"cycle",1},{"crafts",1.2},{"count",1},
                    {"ports",{pin("feed",-30),pin("product",120)}}});
    ir["modules"]=J::array({upstream,press});
    ir["nets"]={{"ore",item(36)},{"feed",item()},{"product",item(0,144)}};
    auto result=run(ir);
    int boxes=0;
    for(auto& e:result.layout.at("entities"))boxes+=e.at("name")=="wooden-chest";
    ensure(boxes>0&&result.layout.at("startup").empty()&&result.summary.at("targets").at("product")==144&&
           result.summary.at("machines")==4&&result.profile.at("attempts")<=128,
           "mixed direct and staged transfers lost the internal feed or changed the plan");
    ir["allowed_devices"]["belts"]={"fast-transport-belt"};
    try{run(ir);}catch(const Issue& e){
        ensure(e.code=="NO_LAYOUT"&&e.outcome==Outcome::SearchExhausted&&
               e.details.at("failure_scope")=="interface_candidates"&&e.details.at("routes")==0&&
               e.details.at("interface_failures")==e.details.at("attempts"),
               "interface search reported a physical impossibility or a routing failure");
        return;
    }
    throw runtime_error("unexpected single-tier interface witness, revisit diagnostic fixture");
}
void transferBounds(const J& hw){
    auto ir=plant(hw);
    ir["fixed_machines"]=true;
    auto row=device(3,1.25,0,375000);
    row.update(J{{"id","heavy"},{"recipe","reactor"},{"cycle",8},{"crafts",.15625},{"count",1},
                 {"ports",{pin("copper",-500),pin("steel",-500),pin("circuit",-500),pin("concrete",-500),pin("result",1)}}});
    ir["modules"]=J::array({row});
    ir["nets"]={{"copper",item(78.125)},{"steel",item(78.125)},{"circuit",item(78.125)},
                {"concrete",item(78.125)},{"result",item(0,.15625)}};
    auto check=[&](const J& plan){
        try{run(plan);}catch(const Issue& e){
            ensure(e.outcome==Outcome::Infeasible&&e.code=="TRANSFER_CAPACITY"&&e.details.at("attempts")==0&&
                   e.details.at("failure_scope")=="physical_bound"&&
                   e.details.at("required_positions")>e.details.at("available_positions"),
                   "missing pre-search transfer proof");
            return;
        }
        throw runtime_error("accepted an overloaded machine");
    };
    check(ir);
    auto unsupported=ir;
    for(auto key:{"byproduct","waste"}){
        unsupported["modules"][0]["ports"].push_back(pin(key,1));
        unsupported["nets"][key]=item(0,.15625);
    }
    check(unsupported); // Seven ports fit on the perimeter but their gross transfer does not.
    for(int i=0;i<6;++i){
        auto name="extra-"+std::to_string(i);
        unsupported["modules"][0]["ports"].push_back(pin(name.c_str(),1));
        unsupported["nets"][name]=item(0,.15625);
    }
    try{
        run(unsupported);
        throw runtime_error("ignored unsupported port combination");
    }catch(const Issue& e){
        ensure(e.outcome==Outcome::Unsupported&&e.code=="SOLID_PORTS","misclassified unsupported ports");
    }
    auto recycling=ir;
    recycling["modules"][0].update(J{{"machine_type","furnace"},{"machine","recycler"},{"size",{2,4}},
        {"ejection",{0,-1}},{"cycle",.5},{"speed",.5},{"crafts",1.},
        {"ports",{pin("result",-1),pin("copper",125),pin("steel",125),pin("circuit",125),pin("concrete",125)}}});
    for(auto& [key,net]:recycling["nets"].items())net=key=="result"?item(1):item(0,125);
    check(recycling);
    // One non-stackable input per swing. A free discharge path still
    // leaves exactly twelve positions around the 2 x 4 furnace.
    auto inbound=recycling;
    inbound["modules"][0]["ports"]={pin("result",-40),pin("copper",1)};
    inbound["nets"]={{"result",item(40)},{"copper",item(0,1)}};
    inbound["nets"]["result"]["stack_size"]=1;
    check(inbound);
    auto rejected=Physical(inbound).search();
    auto& bound=rejected.at("trace")[0].at("capacity");
    ensure(bound.at("input_only")==true&&bound.at("available_positions")==12,
           "an empty discharge bin hid an impossible intake");
    inbound["modules"][0]["ports"]={pin("result",-28),pin("copper",100)};
    inbound["nets"]["result"]["supply"]=28;
    inbound["nets"]["copper"]["demand"]=100;
    ensure(Physical(inbound).search().at("attempts")>0,"counted automatic output against intake positions");
    auto free=ir;
    free["fixed_machines"]=false;
    free["modules"][0]["count"]=2;
    auto sized=Physical(free).search();
    ensure(sized.at("attempts")>0&&sized.at("trace")[0].at("phase")=="equipment rejected",
           "a single overloaded allocation ruled out a larger machine count");
    auto& m=ir["modules"][0];
    m.update(J{{"recipe","ramp"},{"cycle",.5},{"crafts",2.5},
               {"ports",{pin("concrete",-100),pin("steel",-10),pin("rail",-8),pin("result",1)}}});
    ir["nets"]={{"concrete",item(250)},{"steel",item(25)},{"rail",item(20)},{"result",item(0,2.5)}};
    auto explored=Physical(ir).search();
    ensure(explored.at("attempts")>0,"rejected a borderline transfer using a belt estimate");
    ir["nets"]["concrete"]["stack_size"]=1;
    check(ir);
}
void equipment(const J& hw){
    auto gear=[&](int limit,double rate,int count,J machine,J option){
        J ir=plant(hw);
        machine.update(J{{"id","gear"},{"recipe","iron-gear-wheel"},{"cycle",.5},{"crafts",rate},{"count",count},
                         {"ports",{pin("iron-plate",-2),pin("iron-gear-wheel",1)}},{"equipment",J::array({option})}});
        ir["modules"]=J::array({machine});
        ir["nets"]={{"iron-plate",item(rate*2)},{"iron-gear-wheel",item(0,rate)}};
        ir["input_limits"]={{"iron-plate",rate*2}};
        ir["optimization"]["max_area"]=limit;
        return ir;
    };
    auto original=device(2,.75,0,155000);
    auto fast=gear(44,7.5,1,device(3,3.75,0,1437500,upgrade("speed-module-3",4)),
                   device(2,.525,.2,395000,upgrade("productivity-module-3",2)));
    rateBoundaries(fast);
    auto narrow=gear(40,1.5,1,original,device(2,.675,.08,275000,upgrade("productivity-module",2)));
    directTree(narrow);
    auto pair=fast;
    auto& line=pair["modules"][0];
    line.erase("equipment");line["count"]=2;line["crafts"]=15.;
    pair["nets"]["iron-plate"]=item(30);
    pair["input_limits"]["iron-plate"]=30.;
    pair["nets"]["iron-gear-wheel"]=item(0,15);
    // Even without a catalogue there are two distinct counts to consider.
    auto limited=pair;
    limited["optimization"].update(J{{"islands",1},{"rounds",0},{"passes",1},{"max_area",90}});
    auto one=run(limited);
    ensure(one.profile.at("equipment_limited")==true&&one.profile.at("feasible_seen")==1&&
           one.profile.at("branches").at("partial_delivery")==true&&
           !one.code.empty(),"partial count search must preserve exactly one review");
    limited["optimization"]["passes"]=2;
    ensure(run(limited).profile.at("equipment_limited")==true,"silently omitted the other line count");
    limited["optimization"]["passes"]=4;
    ensure(run(limited).profile.at("equipment_limited")==false,"both line counts were visited");
    pair["optimization"]["max_area"]=57;
    auto resized=run(pair);
    pair["fixed_machines"]=true;
    ensure(resized.summary.at("body_area")<=57&&resized.summary.at("machines")==2&&
           resized.code==run(pair).code,"one arm's rate excluded a viable two-machine installation");
    for(auto& path:resized.layout.at("paths")){
        bool input=path.at("key")=="iron-plate";
        auto& taps=path.at("taps");
        ensure(taps.size()==(input?6:4),"missing shared belt pickups or drops");
        for(auto& tap:taps){
            auto& arm=resized.layout.at("entities").at(tap.at(2).get<int>()-1);
            int hand=input?6:(tap.at(0)==taps.front().at(0)?2:3);
            ensure(arm.at("override_stack_size")==hand,"shared belt lost the upstream grab or recipe lot");
        }
    }
    auto joint=narrow;
    joint["modules"][0]["recipe"]="joint";
    joint["modules"][0]["ports"].push_back(pin("test-output",1));
    joint["nets"]["test-output"]=item(0,1.5);
    auto renamed=joint;
    renamed["modules"][0]["ports"][2]["net"]="byproduct";
    renamed["nets"].erase("test-output");
    renamed["nets"]["byproduct"]=item(0,1.5);
    for(auto* test:{&fast,&narrow,&joint,&renamed}){
        auto r=run(*test);
        ensure(r.design.at("placement").at("physical").at("equipment")==J::array({0})&&
               r.summary.at("machines")==1&&r.summary.at("body_area")<=test->at("optimization").at("max_area"),
               "lost the feasible requested machine");
    }
    auto output=run(fast).layout;
    for(auto source:{fast,pair}){
        source.erase("input_limits");
        auto open=run(source);
        ensure(!open.design.at("placement").at("physical").contains("batch_inputs"),
               "uncapped intake requested fixed batches");
        for(auto& path:open.layout.at("paths"))if(path.at("key")=="iron-plate")
            for(auto& tap:path.at("taps"))
                ensure(!open.layout.at("entities").at(tap.at(2).get<int>()-1).contains("override_stack_size"),
                       "uncapped inlet unnecessarily limited an arm");
    }
    auto checkOutlet=[](const J& layout,const string& belt,const string& loader,double rate){
        for(auto& port:layout.at("ports"))if(port.at("role")=="output"){
            auto& edge=layout.at("entities").at(stoi(str(port.at("entity_id")))-1);
            ensure(port.at("loader")==loader&&edge.at("name")==belt&&port.at("rate")==rate,
                   "output loader and installed discharge belt differ");
            return;
        }
        throw runtime_error("missing discharge belt");
    };
    checkOutlet(output,"transport-belt","loader",15.);
    checkOutlet(resized.layout,"fast-transport-belt","fast-loader",30.);
    auto restricted=fast;
    restricted["allowed_devices"]=Compiler({}).prepare(fast).form.at("settings").at("allowed_devices");
    restricted["allowed_devices"]["belts"]={"fast-transport-belt"};
    checkOutlet(run(restricted).layout,"fast-transport-belt","fast-loader",30.);
    int drops=0;
    for(auto& path:output.at("paths"))if(path.at("key")=="iron-gear-wheel")
        for(auto& tap:path.at("taps")){
            ensure(output.at("entities").at(tap.at(1).get<int>()-1).at("name")=="fast-transport-belt",
                   "matching discharge speed also reduced capacity at a drop");
            auto& arm=output.at("entities").at(tap.at(2).get<int>()-1);
            ensure(arm.at("override_stack_size")==2,"parallel output arms can drain each other's work");
            ++drops;
        }
    ensure(drops==2,"missing parallel gear outputs");
    auto efficient=gear(100,2,2,original,device(3,1.0625,.1,350000,upgrade("productivity-module-3",1)));
    auto chosen=run(efficient);
    ensure(chosen.summary.at("machines")==1&&nearly(chosen.summary.at("inputs").at("iron-plate"),4/1.1),
           "productivity did not propagate to input demand");
    auto streams=Physical(efficient).search();
    set<std::pair<int,int>> compared;
    for(auto& e:streams.at("trace"))if(e.contains("request")&&e.contains("equipment"))
        compared.emplace(e.at("island").get<int>(),e.at("equipment").at(0).get<int>());
    ensure(compared==set<std::pair<int,int>>{{0,0},{0,1},{1,0},{1,1}}&&streams.at("attempts")<=128,
           "equipment position dictated the only start or exceeded the budget");
    auto capped=efficient;
    capped["input_limits"]["iron-plate"]=3.7;
    ensure(run(capped).code==chosen.code,"rejected a lower input rate achievable by resizing");
    capped["input_limits"]["iron-plate"]=3.5;
    bool rejected=false;
    try{run(capped);}catch(const Issue& e){
        rejected=e.code=="NO_LAYOUT"&&e.details.at("affected").contains("iron-plate");
    }
    ensure(rejected,"resizing exceeded a declared input limit");
    auto hungry=gear(40,1.5,2,device(2,.675,.08,275000,upgrade("productivity-module",2)),original);
    hungry["modules"][0]["ports"][1]["amount"]=1.08;
    hungry["modules"][0]["crafts"]=1.5/1.08;
    hungry["nets"]["iron-plate"]=item(3./1.08);
    hungry.erase("input_limits");
    auto higher=run(hungry);
    ensure(higher.summary.at("machines")==1&&nearly(higher.summary.at("inputs").at("iron-plate"),3.),
           "implicitly capped the raw input at its planned rate");
    hungry["input_limits"]={{"iron-plate",2.8}};
    auto denied=Physical(hungry).search();
    ensure(denied.at("frontier").empty()&&ranges::any_of(denied.at("trace"),[](const J& e){
        return e.value("error","")=="input limit"&&e.value("net","")=="iron-plate";
    }),"explicit input limit was ignored for a lower-productivity alternative");
    auto chain=efficient;
    chain["modules"][0]["ports"][0]["net"]="intermediate";
    chain["nets"]["intermediate"]=item();
    auto cut=device(2,2,0,155000);
    cut.update(J{{"id","cut"},{"recipe","cut"},{"cycle",.5},{"crafts",4.},{"count",1},
                 {"ports",{pin("iron-plate",-1),pin("intermediate",1)}}});
    chain["modules"].insert(chain["modules"].begin(),cut);
    auto upstream=run(chain);
    ensure(nearly(upstream.layout.at("ir").at("modules")[0].at("crafts"),4/1.1)&&
           nearly(upstream.summary.at("inputs").at("iron-plate"),4/1.1),"unchanged upstream load");
    chain["modules"][0]["crafts"]=2.;
    chain["nets"]["iron-plate"]=chain["nets"]["intermediate"]=item(2);
    chain["input_limits"]={{"iron-plate",2},{"intermediate",2}};
    auto shared=run(chain);
    for(auto k:{"iron-plate","intermediate"})
        ensure(nearly(shared.summary.at("inputs").at(k),2/1.1),"double-counted imported intermediate");
    ensure(nearly(shared.layout.at("ir").at("modules")[0].at("crafts"),2/1.1),
           "resizing lost the planned share of local intermediate production");
    efficient["fixed_machines"]=true;
    auto fixed=run(efficient);
    ensure(fixed.summary.at("machines")==2&&fixed.summary.at("inputs").at("iron-plate")==4&&
           !fixed.design.at("placement").at("physical").contains("equipment"),"changed a fixed line");
    auto pool=gear(40,1.4,1,original,original);
    pool["modules"][0]["crafts"]=.7;
    auto other=pool["modules"][0];other["id"]="second";
    pool["modules"].push_back(other);
    ensure(run(pool).summary.at("machines")==1,"rounding preceded pooling");
    fast["optimization"]["max_area"]=8;
    auto partial=fast;
    partial["optimization"].update(J{{"islands",1},{"passes",1},{"rounds",0}});
    try{
        run(partial);
        throw runtime_error("accepted a factory smaller than its machine");
    }catch(const Issue& e){
        ensure(e.outcome==Outcome::SearchExhausted&&e.code=="NO_LAYOUT"&&e.details.at("equipment_limited")==true,
               "one rejected catalogue entry was treated as a universal bound");
    }
    try{run(fast);}catch(const Issue& e){if(e.code=="AREA_LIMIT"&&e.details.at("machine_area")==9)return;throw;}
    throw runtime_error("universal footprint lower bound ignored");
}
}
int main(){
    try{
        auto example=J::parse(fcc::resource("FCC_EXAMPLE_JSON"));
        {
            auto mod=example;
            mod["item_stack_sizes"]["iron-plate"]=2000;
            auto plan=Compiler({}).prepare(mod);
            auto settings=plan.form.at("settings");
            ensure(plan.form.at("stacks").at("iron-plate").at("base")==100&&
                   retention::slotSize(plan.source,"iron-plate")==2000,"lost stack-size mod");
            for(double m:{20.,10.,.5}){
                settings["stack_multipliers"]={{"iron-plate",m}};
                auto revised=fcc::apply(plan.source,settings);
                ensure(retention::slotSize(revised,"iron-plate")==100*m&&
                       revised.at("nets")==plan.source.at("nets"),"multiplier changed prototype, targets or compounded");
                auto again=Compiler({}).prepare(revised);
                ensure(retention::slotSize(again.source,"iron-plate")==100*m,"stack multiplier applied twice");
            }
            settings["stack_multipliers"]["iron-plate"]=21;
            try{
                fcc::apply(plan.source,settings);
                throw runtime_error("accepted fictitious inventory capacity");
            }catch(const Issue& e){
                ensure(e.outcome==Outcome::Infeasible&&e.code=="STACK_LIMIT"&&e.details.at("measured")==2000,
                       "missing measured stack limit");
            }
        }
        auto qualityTarget=example;
        qualityTarget["planner"]["products"][0]["quality_proto"]={{"name","rare"}};
        try{
            Compiler({}).prepare(qualityTarget);
            throw runtime_error("lost a fixed quality target");
        }catch(const Issue& e){
            ensure(e.outcome==Outcome::Unsupported&&e.code=="MATERIAL_QUALITY","misclassified a quality target");
        }
        supplies(example.at("hardware"));
        transferNetworks(example.at("hardware"));
        limitedEquipment(example);
        shortFaces(example);
        transferChoices(example.at("hardware"));
        transferBounds(example.at("hardware"));
        mixedTransfers(example.at("hardware"));
        equipment(example.at("hardware"));
        intermediateCounts(example.at("hardware"));
        directCapacity(example.at("hardware"));
        structuralChoices(example);
        sampling(example);
        jointPower(example);
        sharedArmBudget(example.at("hardware"));
        automaticSearch(example);
        blockedExit(example.at("hardware"));
        boundedSites(example);
        neighborhoods(example);
        sharedIntermediate(example.at("hardware"));
        fluidChoices(example.at("hardware"));
        mixedSupply(example.at("hardware"));
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
