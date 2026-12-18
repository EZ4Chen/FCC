#include "assessment/variability.hpp"

namespace fcc::assessment {
Routes measuredRoutes(const J& ir,const J& layout){
    Routes routes;
    map<string,double> flow;
    for(auto& [k,n]:ir.at("nets").items()){
        routes[k]={};
        flow[k]=n.at("supply");
    }
    for(auto& m:ir.at("modules"))for(auto& pin:m.at("ports"))if(pin.at("side")=="out")
        flow.at(str(pin.at("net"))) += m.at("crafts").get<double>()*pin.at("amount").get<double>();
    for(auto& path:layout.at("paths"))if(path.contains("transport")){
        string key=path.at("key");
        auto& r=routes.at(key);
        auto& t=path.at("transport");
        r.belt+=t.at("slots").get<double>();
        // Two serial belts with a reader chest each carry the material
        // once. Parallel belts divide the same quantity between them.
        if(flow.at(key)>0)r.seconds+=t.at("seconds").get<double>()*t.at("rate").get<double>()/flow.at(key);
    }
    for(auto& row:layout.at("retention"))if(row.contains("boxes")){
        auto& route=routes.at(str(row.at("material")));
        route.boxes=row.at("capacity");
        route.stop=row.value("stop_at",0.);
    }
    // Finished goods chests are barred at the first slot in the blueprint.
    for(auto& box:layout.at("stock")){
        auto k=str(box.at("item"));
        auto& entity=layout.at("entities").at(box.at("entity_id").get<int>()-1);
        routes.at(k).boxes+=entity.at("bar").get<double>()*ir.at("nets").at(k).at("stack_size").get<double>();
    }
    return routes;
}

namespace {
using probability::Draw;
struct Totals {
    double mean=0,variance=0,low=0,high=0;
};
// Extremes must be possible on a single shared roll. Disjoint intervals
// cannot be added together, even for two entries of the same product.
pair<double,double> limits(const vector<Draw>& draws,bool bonus){
    set<double> cuts={0.};
    for(auto& d:draws){cuts.insert(d.begin);if(d.end<1.)cuts.insert(d.end);}
    double minimum=numeric_limits<double>::infinity(),maximum=0;
    for(auto point:cuts){
        double lo=0,hi=0;
        for(auto& d:draws)if(point>=d.begin&&point<d.end){
            double exempt=bonus?d.ignored:0;
            if(d.independent==1.)lo+=max(0.,d.low-exempt);
            hi+=max(0.,d.high-exempt)+(d.extra>0);
        }
        minimum=min(minimum,lo);
        maximum=max(maximum,hi);
    }
    return {minimum,maximum};
}
}
J variability(const J& ir,const Routes& routes){
    int horizon=ir.at("risk_horizon");
    J report={{"seconds",horizon},{"materials",J::object()},{"covariance",J::array()}};
    map<string,Totals> totals;
    for(auto& m:ir.at("modules")){
        double bonus=m.value("bonus",0.),crafts=m.at("crafts");
        map<string,vector<Draw>> byKey;
        for(auto& pin:m.at("ports"))if(probability::randomPin(pin))
            byKey.emplace(str(pin.at("net")),probability::distribution(pin,bonus));
        for(auto& [key,draws]:byKey){
            auto& row=totals[key];
            for(bool productive:{false,true}){
                double rate=crafts*(productive?bonus:1);
                if(!rate)continue;
                auto [lo,hi]=limits(draws,productive);
                row.low+=lo*rate;row.high+=hi*rate;
                for(size_t i=0;i<draws.size();++i){
                    auto moments=draws[i].moments(productive);
                    row.mean+=moments.mean*rate;row.variance+=moments.variance()*rate;
                    for(size_t j=0;j<i;++j)row.variance+=2*rate*draws[i].covariance(draws[j],productive);
                }
            }
            if(draws.size()==1&&draws[0].low>0&&draws[0].chance()<1){
                double p=draws[0].chance();
                report["materials"][key]["sources"].push_back({{"line",m.at("id")},{"chance",p},
                    {"empty_in_100",exp(100*log1p(-p))}});
            }
            for(auto& [sibling,other]:byKey)if(sibling>key){
                double base=0,extra=0;
                for(auto& d:draws)for(auto& b:other){
                    base+=d.covariance(b,false);
                    extra+=d.covariance(b,true);
                }
                if(base||extra)report["covariance"].push_back({{"line",m.at("id")},{"a",key},{"b",sibling},
                    {"normal",base},{"productivity",extra},{"per_second",(base+bonus*extra)*crafts}});
            }
        }
    }
    for(auto& [key,r]:totals){
        auto& path=routes.at(key);
        auto& row=report["materials"][key];
        double variance=max(0.,r.variance);
        double room=path.stop>0?path.stop:path.capacity();
        row["random_mean_per_second"]=r.mean;
        row["variance_per_second"]=variance;
        row["deviation"]=sqrt(horizon*variance);
        row["belt_slots"]=path.belt;row["box_capacity"]=path.boxes;
        row["buffer"]=room;row["travel_seconds"]=path.seconds;
        // The plan is balanced in expectation. These are stress scenarios
        // starting at a boundary, never a claim about actual initial stock.
        if(room>0&&r.mean>r.low)row["empty_from_full_seconds"]=room/(r.mean-r.low);
        if(room>0&&r.high>r.mean)row["full_from_empty_seconds"]=room/(r.high-r.mean);
        row["balanced_risk"]=variance>0;
    }
    return report;
}
}
