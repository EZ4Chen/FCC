#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace fcc::economy {
using Json=nlohmann::json;
using Micros=std::int64_t;
struct Part {
    std::string name,quality;
    bool entity=false;
    auto operator<=>(const Part&) const=default;
};
using Bill=std::map<Part,std::int64_t>;
void addModules(Bill&,const Json& requests);
Bill purchases(const Json& entities,size_t first=0);

// Money has no cross-mod unit. Compare acquisition and processing work, with
// identical unknown lines cancelling on both sides of a comparison.
struct Effort {
    Micros us=0;
    std::string unknown;
    using Purchases=std::vector<std::tuple<std::string,int,std::int64_t>>;
    Purchases purchases;
    Bill missing;
    Effort()=default;
    Effort(Micros work,std::string key,Purchases parts={});
    bool noMoreMissing(const Effort&)const;
    bool atMost(const Effort& other)const{return us<=other.us&&noMoreMissing(other);}
    void record(const Bill&,const std::map<std::string,int>& levels);
    bool fewerPremium(const Effort& other)const;
    bool comparable(const Effort& other)const{return unknown==other.unknown;}
    bool cheaper(const Effort& other)const{return noMoreMissing(other)&&us<other.us;}
    bool operator==(const Effort& other)const{
        return us==other.us&&comparable(other)&&(us||purchases==other.purchases);
    }
};
class Book {
    struct Catalog;
    std::shared_ptr<const Catalog> data;
public:
    explicit Book(const Json& production);
    bool captured()const;
    Effort evaluate(const Bill&)const;
    Effort inventory(const Bill& milliItems)const;
    Json describe(const Json& entities,size_t fixed,const Json& changes=Json::array())const;
};

// In-flight inventory is a latency estimate. It breaks ties only after
// construction, footprint, shape and service have been compared.
using Rank=std::tuple<double,double,int,double>;
// Both penalties are nonnegative. For any common first-delivery reference
// in [0, first], the static score bounds the result from below and the
// score with a zero reference bounds it from above, including tie breaks.
inline Rank withDelivery(Rank score,double lag,double fulfillment){
    const double loss=std::max(0.,1.-fulfillment);
    std::get<0>(score)=std::max({std::get<0>(score),lag,loss});
    std::get<1>(score)+=lag+loss;
    return score;
}
// Compare closed layouts with the same hard logistics obligations.
// Shape loss is a dimensionless fraction of the preferred outline.
// Static and measured startup estimates describe the same loss. Never sum them.
std::optional<double> startupLoss(const Json& pools,double horizon);
std::optional<double> measuredLoss(const Json& simulation,double horizon);
// One flow-weighted delay per consuming stage and input. Time is
// continuous. Curves change only at a release, split or join event.
struct Stage {
    double cycle=0;
    std::map<std::string,double> inputs,outputs;
};
struct ServiceGraph {
    std::vector<Stage> stages;
    std::map<std::string,double> supply,outlets;
    Json estimate(const Json& pools,double horizon)const;
};
// Largest empty rectangle accessible along a full edge of the site.
Json spaceUse(int width,int height,const std::vector<unsigned char>& occupied);
// A run pays for one installed factory. Work is measured in machine
// seconds, delivery in seconds of the requested product bundle.
struct Run {
    double horizon=0,work=0,land=0,stock=0,loss=0;
    std::string residual;
    double investment()const{return work+land+stock;}
    double unit(double deficit)const{
        return deficit>=1?std::numeric_limits<double>::max():investment()/(horizon*(1-std::max(0.,deficit)));
    }
    static Run read(const Json&);
};
struct Candidate;
struct Balance {
    int area=0;
    // A common residual bill cancels in work differences. Its price is
    // unknown, so a relative difference refers only to the known work.
    std::map<std::string,Micros> references;
    Micros reference(const Effort& work)const{
        auto it=references.find(work.unknown);
        return it==references.end()?0:it->second;
    }
    double holding=0,exposure=0;
    double returnDelay=0;
    void include(int a,const Effort& work,double items=0,double lost=0,double delay=0){
        if(delay>0&&(!returnDelay||delay<returnDelay))returnDelay=delay;
        auto [it,added]=references.emplace(work.unknown,work.us);
        if(!added)it->second=std::min(it->second,work.us);
        if(!area){area=a;holding=items;exposure=lost;return;}
        area=std::min(area,a);
        holding=std::min(holding,items);
        exposure=std::min(exposure,lost);
    }
    bool priced()const{return references.size()==1&&references.begin()->first.empty()&&references.begin()->second>0;}
    // One item is the smallest meaningful reference when direct
    // transfer reduces the in-flight ideal below a single unit.
    double delayLoss(double items)const{return (items-holding)/std::max(1.,holding);}
    Rank rank(const Candidate&,bool measured=false,bool includeWork=true)const;
    Rank observed(const Candidate&,const Candidate& initial,double loss,bool includeWork=true)const;
    Rank deliveryBase(const Candidate&,const Candidate& initial)const;
    Json report(const Candidate&)const;
};
// Only used between equal economic, operating and shape scores. Measure the routes
// on the installed grid, independent of how the search constructed them.
using RouteOrder=std::tuple<int,int,int,int>;
inline double holding(const Json& metrics){
    return metrics.at("topology").value("holding_items",0.);
}
inline double exposure(const Json& metrics){
    const auto& t=metrics.at("topology");
    return std::max(t.value("outage_fraction",0.),t.value("unprimed_fraction",0.));
}
inline double returnDelay(const Json& row){
    return row.contains("return_model")?row.at("return_model").value("estimated_startup_loss_fraction",0.):0.;
}
inline RouteOrder routeOrder(const Json& metrics){
    const auto& r=metrics.at("topology");
    return {r.at("steps"),r.at("turns"),r.at("underground_pairs"),r.at("single_beacons")};
}
struct Candidate {
    int body;
    Effort effort;
    int occupied,towers;
    int machines=0;
    double shape=0;
    RouteOrder routes{};
    int infrastructure=0;
    double holding=0,exposure=0,returnDelay=0;
    Run run;
    const std::string& residual()const{return run.horizon?run.residual:effort.unknown;}
    // Fixed production machines are common to all layouts. Include them
    // when their count is itself a decision.
    int installations()const{return infrastructure+towers+machines;}
    // The search already holds the bill. Independent selection recovers
    // the same axes from the checked archive, including unpriced devices.
    static Candidate installed(const Json& row,Effort effort,double shape){
        return {row.at("body_area"),std::move(effort),row.at("area"),row.value("tower_count",0),
                row.value("machine_count",0),shape,routeOrder(row),row.at("topology").at("infrastructure"),
                economy::holding(row),economy::exposure(row),economy::returnDelay(row),Run::read(row)};
    }
    static Candidate installed(const Json& row){
        return installed(row,{row.at("variable_us"),row.at("unpriced_key"),row.at("purchases")},row.at("shape_loss"));
    }
    bool serviceAtMost(const Candidate& v)const{
        return shape<=v.shape&&holding<=v.holding&&exposure<=v.exposure&&
               ((returnDelay==0)==(v.returnDelay==0))&&returnDelay<=v.returnDelay;
    }
    bool atMost(const Candidate& v)const{
        if(run.horizon||v.run.horizon){
            if(run.horizon!=v.run.horizon||residual()!=v.residual()||
               run.investment()>v.run.investment()||run.loss>v.run.loss)return false;
        }
        return body<=v.body&&serviceAtMost(v)&&effort.atMost(v.effort);
    }
    auto tieBreak()const{return std::tuple{routes,towers,machines,occupied};}
};
inline Rank Balance::rank(const Candidate& v,bool measured,bool includeWork)const{
    if(v.run.horizon){
        double loss=measured?0.:v.run.loss;
        // No minimum over the archive enters this objective. Among
        // unmatched residual bills compare service and space only.
        if(!includeWork||!v.run.investment())return {loss,v.shape+v.exposure,v.body,v.holding};
        return {v.run.unit(loss),v.shape+v.exposure,v.body,v.holding};
    }
    const double space=double(v.body-area)/area;
    const auto cost=reference(v.effort);
    const double build=includeWork&&cost?double(v.effort.us-cost)/cost:0.;
    const double risk=measured?0.:v.exposure-exposure;
    const double circulation=measured?0.:v.returnDelay;
    return {std::max({space,build,v.shape,risk,circulation}),space+build+v.shape+risk+circulation,v.body,delayLoss(v.holding)};
}
// Delivery compares the extra work of improving on an already selected
// installation. Unpriced devices have no exchange rate against land.
// Measure the incremental placements here, never in layout generation.
inline Rank Balance::deliveryBase(const Candidate& v,const Candidate& initial)const{
    auto score=rank(v,true);
    if(!v.run.horizon&&!reference(v.effort)&&!v.effort.us&&v.effort.unknown.empty()){
        const int ref=initial.installations();
        const double extra=double(std::max(0,v.installations()-ref))/std::max(1,ref);
        std::get<0>(score)=std::max(std::get<0>(score),extra);
        std::get<1>(score)+=extra;
    }
    return score;
}
inline Rank Balance::observed(const Candidate& v,const Candidate& initial,double loss,bool includeWork)const{
    auto base=includeWork?deliveryBase(v,initial):rank(v,true,false);
    if(!v.run.horizon)return withDelivery(base,loss,1.);
    std::get<0>(base)=includeWork&&v.run.investment()?v.run.unit(loss):loss;
    return base;
}
struct Selection {
    Balance balance;
    size_t winner=0;
    std::vector<size_t> frontier;
    // Recorded only for the final admissibility audit. A static
    // preference is not a certificate of dynamic dominance.
    std::map<size_t,std::pair<size_t,const char*>> excluded;
};
Selection select(const std::vector<Candidate>&,std::vector<size_t>* admissible=nullptr);
// A local rewrite has no knowledge of the two global minima. Only a
// dominating installation can replace the reference without keeping both.
inline bool dominates(int a,const Effort& work,int prior,const Effort& previous){
    return a<=prior&&work.atMost(previous)&&(a<prior||work.us<previous.us||!previous.noMoreMissing(work));
}
// Called within one feasible inlet and machine allocation. The
// projection lets the solver retain the actual replayable installations.
template<class T,class Project,class Shape=double(*)(const T&),class Delay=double(*)(const T&),class Risk=double(*)(const T&)>
bool admit(std::vector<T>& points,const T& next,Project costs,bool preferTie=false,
           Shape shape=[](const T&){return 0.;},Delay delay=[](const T&){return 0.;},Risk risk=[](const T&){return 0.;}){
    auto [area,work]=costs(next);
    for(auto& v:points){
        auto [a,w]=costs(v);
        if(shape(v)<=shape(next)&&delay(v)<=delay(next)&&risk(v)<=risk(next)&&(dominates(a,w,area,work)||
           (a==area&&w==work&&(!preferTie||shape(v)<shape(next)||delay(v)<delay(next)||risk(v)<risk(next)))))return false;
    }
    std::erase_if(points,[&](const T& v){
        auto [a,w]=costs(v);
        return shape(next)<=shape(v)&&delay(next)<=delay(v)&&risk(next)<=risk(v)&&(dominates(area,work,a,w)||(area==a&&w==work));
    });
    return true;
}
} // namespace fcc::economy
