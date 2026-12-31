#pragma once
#include <fcc/common.hpp>
#include <fcc/model/transfer.hpp>
#include <stop_token>
#include <array>
#include <functional>

namespace fcc::assessment::timing {
// A node is a physical contact. Independent passages for the same item
// never acquire an edge merely because they have the same material key.
struct Port {
    int machine;
    double rate,delay=0;
    int hand=1,arm=-1;
    int debit=-1;
    vector<int> pulse;
    transfer::Belt contact;
    bool full=false;
    int store=-1;
    double secondsPerUnit=0; // installed transfer counter, zero when unmetered
    bool external()const{return machine<0&&store<0;}
    bool operator==(const Port&)const=default;
};
struct Stop {
    string key;
    int parent;
    double transit,capacity,slots;
    vector<Port> put,take;
    vector<int> next;
    bool overflow=false;
    vector<int> readers,stock;
    bool direct=false;
    int layers=1;
    // Residence inside this stop's tile, included in each outgoing
    // near-edge transit time. Terminal items wait until collected.
    double access=0;
    struct Inlet {
        int parent;
        double transit;
        bool operator==(const Inlet&)const=default;
    };
    vector<Inlet> extra;
    double delay(int from)const{
        if(parent==from)return transit;
        for(auto& e:extra)if(e.parent==from)return e.transit;
        throw logic_error("unconnected timing edge");
    }
    bool operator==(const Stop&)const=default;
};
struct Task {
    double cycle,rate;
    map<string,double> inputs,outputs;
    bool clocked=false;
    bool operator==(const Task&)const=default;
};
struct Meter {
    int part,total,ceiling,watermark;
    bool operator==(const Meter&)const=default;
};
// A dedicated staging chest has one physical inventory even when several
// belts connect to it. It is neither a new source nor a production task.
struct Store {
    string key;
    double room;
    bool operator==(const Store&)const=default;
};
struct Frame {
    double at=0;
    map<string,double> supplied,delivered,first;
    map<string,double> in_hand,on_belt,in_machine,stored;
    vector<double> started,finished;
    vector<double> credits,arrivals,pickups;
    // Direct grips are a subset of taken. A chest relay is not direct.
    vector<map<string,double>> direct;
    vector<map<string,double>> taken,starved;
    // Actual removals from machine outputs, in stop / port order.
    // The downstream delivery can happen many events later.
    vector<vector<double>> withdrawn;
    bool operator==(const Frame&)const=default;
};
// Compare a challenger's final, full-supply interval only. The threshold
// prevents saved work from funding a different subsequent observation.
struct DeliveryLimit {
    const map<string,double>& orders;
    double upper;
    size_t after;
};
struct Trace {
    size_t events=0;
    bool truncated=false;
    double lossBound=0;
    vector<Frame> samples;
    // Only requested by an explicit boundary experiment. Include both
    // window edges in the longest no-delivery interval.
    struct Service {
        double first=-1,last=-1,gap=0;
    };
    vector<map<string,Service>> service;
};
// Evidence threshold for comparing persistent deficits. Never a
// feasibility constraint or a reduction of the planned rates.
inline constexpr double serviceThreshold=.95;
// A common diagnostic interval for all candidates. These perturbations
// do not change the planner, its order rates, or the acceptance criteria.
struct Window {
    double warmup=300,seconds=120,fraction=2./3.;
    size_t events=1000000;
    bool nominalOnly=false,prioritizeNominal=false;
};
// Each observation spends only the events actually charged. Previous
// cost is an estimate, never a minimum for a different installation.
struct EventBudget {
    size_t limit=Window{}.events,used=0,estimate=0;
    EventBudget()=default;
    EventBudget(size_t trials,size_t standard):
        limit(Window{}.events+2*Window{}.events*min(trials,standard)/standard){}
    size_t next()const{
        const auto left=limit-used;
        return min(left,Window{}.events);
    }
    void account(size_t count,bool completed=true){
        used+=count;
        if(completed)estimate=count;
    }
};
// Count all actions. Time a sparse sample per kind, without querying the
// clock on every event. The last two bins are not calendar charges.
struct DispatchStats {
    struct Bin {size_t count=0,samples=0;Clock::duration sampled{};};
    array<Bin,9> kinds{};
    Clock::duration nominal{},stress{};
    size_t paired=0;
    J report()const;
};
struct ComponentCache;
// Tie breaking is a scenario parameter, never a guarantee of service.
enum class Arbitration { Rotate, First, Last };
struct Plant {
    vector<Task> tasks;
    vector<Stop> stops;
    vector<Meter> meters;
    vector<Store> stores;
    bool operator==(const Plant&)const=default;
    void service(const Frame& a,const Frame& b,const Frame& c,J& report)const;
    int add(string key,int parent,double transit,double capacity,double slots){
        int id=int(stops.size());
        if(parent>=0)stops.at(parent).next.push_back(id);
        stops.push_back({move(key),parent,transit,capacity,slots});
        return id;
    }
    void join(int id,int parent,double transit){
        if(parent<0||parent>=id||stops.at(parent).key!=stops.at(id).key||
           transit+1.e-8<stops[parent].access)throw logic_error("invalid timing inlet");
        stops[id].extra.push_back({parent,transit});
        stops[parent].next.push_back(id);
    }
    J forecast()const;
    // Cumulative sample times, with one input multiplier per interval.
    Trace run(const vector<pair<double,double>>& phases,size_t budget,stop_token cancel={},
              const vector<set<string>>& blocked={},const DeliveryLimit* limit=nullptr,
              DispatchStats* stats=nullptr,const function<size_t()>& extend={},
              Arbitration policy=Arbitration::Rotate)const;
    J evaluate(Window window={},stop_token cancel={},double upper=1.,ComponentCache* cache=nullptr,
               size_t after=SIZE_MAX,bool parallel=false)const;
};
// External supply history is a boundary condition. Only complete traces
// from the same empty start may be re-used in one comparison.
struct ComponentCache {
    using Phases=vector<pair<double,double>>;
    struct Entry {Plant plant;Phases phases;Trace trace;};
    map<pair<string,size_t>,vector<Entry>> entries;
    size_t lookups=0,hits=0,saved=0;
    DispatchStats stats;
};
// One synchronous comparison. Equality includes every contact, direction,
// machine load and control reader. A verification starts a fresh run.
struct Observations {
    stop_token cancel;
    EventBudget work;
    double upper=1.,milliseconds=0.;
    size_t runs=0,hits=0,executed=0;
    vector<pair<Plant,J>> completed;
    ComponentCache components;
    bool parallel=false,nominalOnly=false,prioritizeNominal=false;
    J inspect(Plant plant);
};
}
