#pragma once
#include <fcc/common.hpp>
#include <fcc/economy.hpp>
#include "assessment/timing.hpp"
#include <deque>
#include <limits>
#include <optional>

namespace fcc::assessment::timing {
// The startup reference is shared by the contenders. For any reference
// >= 0 the final rank lies between rank(first) and rank(0). An observation
// outside that interval of competition must not become the reference just
// because it happened to arrive before a tighter upper bound.
struct DeliveryScore {
    economy::Rank base;
    double first,full,limited,recovery;
    double persistent=1.;
    // The 5% tolerance is for prioritising sustained deficits only.
    // Never change the order or mark a candidate infeasible.
    double risk()const{return max(0.,serviceThreshold-persistent);}
    economy::Rank rank(double reference,double horizon)const{
        return economy::withDelivery(base,max(0.,first-reference)/horizon,min({full,limited,recovery}));
    }
    bool contends(double nominal,const economy::Rank& upper)const{
        return full>=nominal&&economy::withDelivery(base,0,min({full,limited,recovery}))<=upper;
    }
    bool recoveryBinds()const{
        return recovery<min({1.,full,limited})&&1.-recovery>get<0>(base);
    }
};

inline auto forecastOrder(const J& row){
    const auto& topology=row.at("topology");
    if(!topology.contains("timing"))return tuple{true,0.,0.};
    auto& t=topology.at("timing");
    return tuple{t.at("complete")!=true,t.at("max_first_seconds").get<double>(),
                 t.at("max_join_wait_seconds").get<double>()};
}

// The economic recommendation already has a full observation. Alternate
// challengers in cost order with previously unobserved supply structures
// that improve at least one forecast. No prediction discards a candidate.
class DeliveryOrder {
    const vector<const J*>& rows;
    const vector<size_t>& ranked;
    vector<bool> visited;
    set<J> observed;
    size_t cheapest=0,alternative=0,complete=0;
    enum class Test { Order, Refill, Sharing, Joint, Meter, Capacity };
    struct Probe {
        Test test;
        vector<pair<double,size_t>> candidates;
        size_t cursor=0;
    };
    deque<Probe> probes;
    map<size_t,Test> scheduled;
    string sharedMaterial;
    double first=numeric_limits<double>::infinity(),wait=first;
    // Ignore coordinates and cable routing. This projection only schedules
    // observations. It cannot prove equivalent service or justify reuse.
    static J structure(const J& row){
        const auto& t=row.at("topology");
        J key=J::array({t.at("direct"),t.at("internal_belts"),t.at("trunks"),t.at("takeoffs")});
        const auto& p=row.at("placement");
        for(auto k:{"internal_stations","external_stations"})key.push_back(p.contains(k)?p.at(k):J(nullptr));
        return key;
    }
    bool improves(const J& row)const{
        auto [unknown,start,join]=forecastOrder(row);
        return !unknown&&(start<first||join<wait)&&!observed.contains(structure(row));
    }
    optional<double> burden(const J& row,Test test)const{
        const auto& t=row.at("topology");
        if(!t.contains("timing")||t.at("timing").at("complete")!=true)return nullopt;
        double work=-1.;
        if(test==Test::Refill)work=t.value("holding_items",-1.);
        else if(test==Test::Joint||test==Test::Meter){
            auto key=test==Test::Joint?"joint_input_per_second":"metered_per_second";
            auto& forecast=t.at("timing");
            work=forecast.contains(key)?forecast.at(key).value(sharedMaterial,0.):0.;
        }else{
            const char* key=test==Test::Order?"deposit_pressure_per_second":"shared_output_per_second";
            if(t.at("timing").contains(key))work=t.at("timing").at(key).value(sharedMaterial,-1.);
        }
        if(work<0||!isfinite(work))return nullopt;
        return work;
    }
    // The previous nominal bottleneck can be a transfer contact even
    // when there is no split. Test a reviewed restoration on that exact
    // material before another placement with identical service hardware.
    void capacity(){
        if(sharedMaterial.empty())return;
        Probe probe{Test::Capacity,{}};
        for(auto i:ranked)if(!visited[i]){
            auto& pose=rows[i]->at("placement");
            if(!pose.contains("service_grades"))continue;
            auto& grades=pose.at("service_grades");
            if(!grades.is_object()||!grades.contains("restore"))continue;
            auto& keys=grades.at("restore");
            if(std::find(keys.begin(),keys.end(),sharedMaterial)!=keys.end())probe.candidates.emplace_back(0.,i);
        }
        if(!probe.candidates.empty())probes.push_back(move(probe));
    }
    void propose(Test test,const J& row){
        auto initial=burden(*rows[ranked.front()],test);
        if(!initial||*initial<=0.)return;
        if(auto current=burden(row,test))initial=min(*initial,*current);
        Probe probe{test,{}};
        for(auto i:ranked)if(!visited[i]){
            auto work=burden(*rows[i],test);
            if(work&&*work<*initial)probe.candidates.emplace_back(*work,i);
        }
        if(probe.candidates.empty())return;
        // Unmetering a receiver may simply move competition to the
        // producing bin. Among equal improvements prefer the smallest
        // worst exposed rate along this material, without adding the
        // same items at several cuts. This is queue order only.
        auto exposure=[&](size_t id){
            if(test!=Test::Meter&&test!=Test::Joint)return 0.;
            auto& timing=rows[id]->at("topology").at("timing");
            double peak=0;
            for(auto key:{"joint_input_per_second","shared_output_per_second",
                          "metered_per_second","deposit_pressure_per_second"})
                if(timing.contains(key))peak=max(peak,timing.at(key).value(sharedMaterial,0.));
            return peak;
        };
        stable_sort(probe.candidates.begin(),probe.candidates.end(),[&](auto& a,auto& b){
            if(a.first!=b.first)return a.first<b.first;
            return exposure(a.second)<exposure(b.second);
        });
        probes.push_back(move(probe));
    }
public:
    DeliveryOrder(const vector<const J*>& candidates,const vector<size_t>& order):
        rows(candidates),ranked(order),visited(rows.size()){}
    void record(size_t id,bool recoveryBinds=false,const string& repeatedShortage={},bool splitWait=false,const string& cause={}){
        const auto& row=*rows[id];
        observed.insert(structure(row));
        ++complete;
        auto [unknown,start,join]=forecastOrder(row);
        if(!unknown){first=min(first,start);wait=min(wait,join);}
        if(scheduled.contains(id))probes.pop_front();
        if(complete==1){
            sharedMaterial=repeatedShortage;
            if(cause=="joint_input")propose(Test::Joint,row);
            if(cause=="meter_supply")propose(Test::Meter,row);
            if(!cause.empty())capacity();
            // Preserving nominal service is mandatory for replacements.
            // Probe a repeated, localized imbalance before a hypothetical
            // refill, but retain both when both mechanisms are present.
            if(splitWait&&!sharedMaterial.empty())propose(Test::Order,row);
            // For fixed delays a ramp from a*q to q adds (1-a)*sum(q*tau)
            // items in transit. This hypothesis never supplies a bound.
            if(recoveryBinds)propose(Test::Refill,row);
        }else if(complete==2&&!sharedMaterial.empty()&&probes.empty()&&scheduled.empty()){
            // A shortage alone does not identify competing exits. Preserve
            // the economic challenger before testing that hypothesis.
            propose(Test::Sharing,row);
        }
    }
    bool recoveryProbe(size_t id)const{return scheduled.contains(id)&&scheduled.at(id)==Test::Refill;}
    string outputProbe(size_t id)const{
        if(!scheduled.contains(id))return {};
        auto t=scheduled.at(id);
        return t==Test::Sharing||t==Test::Order?sharedMaterial:string{};
    }
    string serviceProbe(size_t id)const{
        if(!scheduled.contains(id))return {};
        auto t=scheduled.at(id);
        return t==Test::Joint||t==Test::Meter||t==Test::Capacity?sharedMaterial:string{};
    }
    optional<size_t> next(bool available){
        while(cheapest<ranked.size()&&visited[ranked[cheapest]])++cheapest;
        if(cheapest==ranked.size())return nullopt;
        while(available&&!probes.empty()){
            auto& q=probes.front();
            while(q.cursor<q.candidates.size()&&visited[q.candidates[q.cursor].second])++q.cursor;
            if(q.cursor==q.candidates.size()){probes.pop_front();continue;}
            // Skipped duplicates and proven bounds cost no observation.
            auto id=q.candidates[q.cursor++].second;
            visited[id]=true;
            scheduled.emplace(id,q.test);
            return id;
        }
        size_t pos=cheapest;
        if(available&&complete&&complete%2==0){
            // Forecast minima can only decrease and coverage only grows.
            // Both cursors advance monotonically through the same archive.
            alternative=max(alternative,cheapest);
            while(alternative<ranked.size()&&(visited[ranked[alternative]]||
                  !improves(*rows[ranked[alternative]])))++alternative;
            if(alternative<ranked.size())pos=alternative++;
        }
        visited[ranked[pos]]=true;
        return ranked[pos];
    }
};
}
