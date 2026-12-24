#pragma once
#include <fcc/common.hpp>
#include <limits>
#include <optional>

namespace fcc::assessment::timing {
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
public:
    DeliveryOrder(const vector<const J*>& candidates,const vector<size_t>& order):
        rows(candidates),ranked(order),visited(rows.size()){}
    void record(size_t id){
        const auto& row=*rows[id];
        observed.insert(structure(row));
        ++complete;
        auto [unknown,start,join]=forecastOrder(row);
        if(!unknown){first=min(first,start);wait=min(wait,join);}
    }
    optional<size_t> next(bool available){
        while(cheapest<ranked.size()&&visited[ranked[cheapest]])++cheapest;
        if(cheapest==ranked.size())return nullopt;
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
