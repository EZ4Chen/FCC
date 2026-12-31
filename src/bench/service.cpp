#include "installed.hpp"
#include <limits>
#include <optional>

namespace fcc::service {
namespace {
struct Counts {
    Count pickups{},capacity{},outside{},inputChange{},initialStock{},made{},otherPicks{};
};
void add(Count& dst,Count value){
    // Leave space for the endpoint and in-process terms without signed overflow.
    ensure(value>=0&&value<=numeric_limits<Count>::max()/8-dst,"counter_overflow");
    dst+=value;
}
Count difference(Count last, Count first){
    ensure(last>=first,"counter_reset");
    return last-first;
}
Count floorRatio(Count n,Count k){return n/k-(n%k<0);}
Count ceilRatio(Count n,Count k){return n/k+(n%k>0);}

struct Interval {
    const J& start;
    const J& end;
    const string& key;
    const J& machine(Id i,bool after)const{return sample(after?end:start,"machines",i);}
    const J& arm(Id i,bool after)const{
        auto& row=sample(after?end:start,"arms",i);
        ensure(!row.value("unknown",false),"unidentified_item");
        return row;
    }
    Count stock(Id i,bool after,const string& kind)const{return amount(machine(i,after),kind,key);}
    Count crafts(Id i)const{
        return difference(countOf(machine(i,true).at("finished")),countOf(machine(i,false).at("finished")));
    }
    Count transfer(Id h,const string& field)const{
        return difference(amount(arm(h,true),field,key),amount(arm(h,false),field,key));
    }
};

// Eliminate the unobserved direct pickups with one balance per real output
// inventory. Do not inspect target hands or the receiver's completed batches.
Counts ledger(const Installed& g,const Cut& c,const Interval& w,J& row){
    Counts x;
    const auto start=w.stock(c.receiver,false,"input");
    x.inputChange=w.stock(c.receiver,true,"input")-start;
    row["input_initial"]=start;
    x.initialStock=start;
    for(auto h:c.monitored){
        add(x.capacity,g.arms.at(h).hand);
        if(c.sources.empty())add(x.pickups,w.transfer(h,"picked"));
    }
    for(auto h:c.other)add(x.outside,w.transfer(h,"released"));
    for(auto u:c.sources){
        auto& source=g.machines.at(u);
        const auto produced=source.output.at(c.material)*w.crafts(u);
        const auto initial=w.stock(u,false,"output"), final=w.stock(u,true,"output");
        Count other=0;
        J competitors=J::array();
        for(auto h:source.outgoing){
            if(g.arms.at(h).to==c.receiver)continue;
            const auto taken=w.transfer(h,"picked");
            add(other,taken);
            competitors.push_back({{"arm",h},{"picked",taken}});
        }
        add(x.made,produced);
        add(x.initialStock,initial);
        add(x.otherPicks,other);
        ensure(produced+initial>=other+final,"source_balance");
        add(x.pickups,produced+initial-other-final);
        row["sources"].push_back({{"entity",u},{"produced",produced},{"output_initial",initial},{"output_delta",final-initial},
                                  {"competitors",move(competitors)}});
    }
    return x;
}

// Held-out counters check the certificate only after its interval was built.
optional<J> compare(const Installed& g,const Cut& c,const Interval& w,const Counts& x,
                    Count k,Count least,Count most){
    const auto u=c.receiver;
    if(!w.machine(u,false).contains("finished")||!w.machine(u,true).contains("finished"))return nullopt;
    const auto completed=w.crafts(u);
    ensure(least<=completed&&completed<=most,"completion_bounds");
    if(!w.machine(u,false).contains("active")||!w.machine(u,true).contains("active"))return nullopt;
    Count picked=0,dropped=0,handChange=0;
    for(auto h:c.monitored){
        for(const auto* endpoint:{&w.start,&w.end}){
            if(!endpoint->contains("arms")||!endpoint->at("arms").contains(to_string(h)))return nullopt;
            const auto& a=sample(*endpoint,"arms",h);
            if(!a.contains("held")||!a.contains("picked")||!a.contains("released"))return nullopt;
        }
        const auto before=amount(w.arm(h,false),"held",c.material);
        const auto after=amount(w.arm(h,true),"held",c.material);
        auto p=w.transfer(h,"picked"),d=w.transfer(h,"released");
        ensure(before<=g.arms.at(h).hand&&after<=g.arms.at(h).hand&&p-d==after-before,"hand_balance");
        add(picked,p);add(dropped,d);
        handChange+=after-before;
    }
    const auto active=int(w.machine(u,true).at("active").get<bool>())-
                      int(w.machine(u,false).at("active").get<bool>());
    ensure(picked==x.pickups&&dropped+x.outside-x.inputChange-k*active==k*completed,
           "inventory_balance");
    return J{{"picked",picked},{"released",dropped},{"hand_delta",handChange},
             {"completed",completed},{"work_delta",active}};
}
J explain(const Installed& g,const Cut& c,const Interval& w){
    J row={{"receiver",c.receiver},{"material",c.material},{"arms",c.monitored},
           {"basis",c.sources.empty()?"pickup":"production"},{"other_inputs",c.other}};
    try{
        const auto k=g.machines.at(c.receiver).input.at(c.material);
        const auto x=ledger(g,c,w,row);
        const auto low=max<Count>(0,x.pickups-x.capacity),high=x.pickups+x.capacity;
        const auto available=x.outside-x.inputChange;
        ensure(high+available>=0,"negative_batch_starts");
        const auto least=max<Count>(0,ceilRatio(low+available,k)-1);
        const auto most=floorRatio(high+available,k)+1;
        ensure(most>=least,"endpoint_bounds");
        row["batch"]=k;
        row["input_delta"]=x.inputChange;
        row["other_released"]=x.outside;
        row["hand_limit"]=x.capacity;
        if(auto obs=compare(g,c,w,x,k,least,most))row["observed"]=move(*obs);
        row["verification"]=row.contains("observed")?"matched":"not_observed";
        row["released"]=J::array({low,high});
        row["completed"]=J::array({least,most});
        // A fractional installed load is only a comparison, never a premise.
        const auto elapsed=countOf(w.end.at("tick"))-countOf(w.start.at("tick"));
        const double plan=g.machines.at(c.receiver).load*double(elapsed)/60.;
        row["planned"]=plan;
        if(!c.sources.empty()){
            row["competing_pickups"]=x.otherPicks;
            if(plan==floor(plan)&&plan>=0&&plan<=numeric_limits<uint32_t>::max()){
                const auto need=static_cast<Count>(plan)*k;
                row["competing_ceiling_at_plan"]=x.made+x.initialStock+x.capacity+x.outside+k-need;
            }
        }
    }catch(const exception& e){
        row["unresolved"]=e.what();
    }
    return row;
}
J window(const Installed& g,const J& a,const J& b){
    ensure(countOf(b.at("tick"))>countOf(a.at("tick")),"interval_order");
    J rows=J::array();
    for(auto& c:g.cuts)rows.push_back(explain(g,c,{a,b,c.material}));
    return {{"start_tick",a.at("tick")},{"end_tick",b.at("tick")},{"cuts",move(rows)}};
}
} // namespace

J diagnose(const J& contract,const J& report){
    J result={{"schema","factorycc.service.v1"},{"scope","observed"}};
    try{
        ensure(report.contains("service_trace"),"missing_observation");
        const auto& trace=report.at("service_trace");
        ensure(!trace.contains("unavailable"),"observer_failed");
        const Installed g(contract,trace);
        result["unresolved"]=g.unknown;
        // Startup needs an initial marking. The steady windows only need
        // their own endpoints, and remain usable without that marking.
        try{result["startup"]=startup(g,trace,report);}
        catch(const exception& e){result["startup"]={{"unavailable",e.what()}};}
        auto& snapshots=trace.at("samples");
        if(!snapshots.is_array()||snapshots.size()!=4){
            result["unavailable"]="incomplete_windows";
            return result;
        }
        ensure(snapshots.front().at("tick")==report.at("warmup").at("end_tick")&&
               snapshots.back().at("tick")==report.at("end_tick"),"window_alignment");
        J windows=J::array();
        for(size_t i=1;i<snapshots.size();++i){
            const auto& a=snapshots.at(i-1);
            const auto& b=snapshots.at(i);
            ensure(countOf(b.at("tick"))-countOf(a.at("tick"))==contract.at("assessment").at("window_ticks"),
                   "window_length");
            windows.push_back(window(g,a,b));
        }
        result["total"]=window(g,snapshots.front(),snapshots.back());
        result["windows"]=move(windows);
        try{result["competition"]=outletSchedule(g,trace);}
        catch(const exception& e){result["competition"]={{"unavailable",e.what()}};}
    }catch(const exception& e){
        // Diagnostic evidence never changes the FB verdict.
        result["unavailable"]=e.what();
    }
    return result;
}
} // namespace fcc::service
