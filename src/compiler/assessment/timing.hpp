#pragma once
#include <fcc/common.hpp>
#include <stop_token>

namespace fcc::assessment::timing {
// A node is a physical contact. Independent passages for the same item
// never acquire an edge merely because they have the same material key.
struct Port {
    int machine; // -1 is a measured external mouth
    double rate,delay=0;
    int hand=1,arm=-1;
    int debit=-1;
    vector<int> pulse;
    bool operator==(const Port&)const=default;
};
struct Stop {
    string key;
    int parent;
    double transit,capacity;
    vector<Port> put,take;
    vector<int> next;
    bool overflow=false;
    vector<int> readers,stock;
    bool direct=false;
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
struct Frame {
    double at=0;
    map<string,double> supplied,delivered,first;
    vector<double> started,finished;
    vector<map<string,double>> taken,starved;
};
struct Trace {
    size_t events=0;
    bool truncated=false;
    vector<Frame> samples;
};
// A common diagnostic interval for all candidates. These perturbations
// do not change the planner, its order rates, or the acceptance criteria.
struct Window {
    double warmup=300,seconds=120,fraction=2./3.;
    size_t events=1000000;
};
// A full first observation is always reserved. The old two alternative
// windows are shared at standard intensity, scaled down with the trial
// allowance. A cheap observation leaves more work for other contenders.
struct EventBudget {
    size_t limit=Window{}.events,used=0,estimate=0;
    EventBudget()=default;
    EventBudget(size_t trials,size_t standard):
        limit(Window{}.events+2*Window{}.events*min(trials,standard)/standard){}
    size_t next()const{
        const auto left=limit-used;
        return left<estimate?0:min(left,Window{}.events);
    }
    void account(size_t count,bool completed=true){
        used+=count;
        if(completed)estimate=count;
    }
};
struct Plant {
    vector<Task> tasks;
    vector<Stop> stops;
    vector<Meter> meters;
    bool operator==(const Plant&)const=default;
    int add(string key,int parent,double transit,double capacity){
        int id=int(stops.size());
        if(parent>=0)stops.at(parent).next.push_back(id);
        stops.push_back({move(key),parent,transit,capacity});
        return id;
    }
    J forecast()const;
    // Cumulative sample times, with one input multiplier per interval.
    Trace run(const vector<pair<double,double>>& phases,size_t budget,stop_token cancel={})const;
    J evaluate(Window window={},stop_token cancel={},double upper=1.)const;
};
// One synchronous comparison. Equality includes every contact, direction,
// machine load and control reader. A verification starts a fresh run.
struct Observations {
    stop_token cancel;
    EventBudget work;
    double upper=1.,milliseconds=0.;
    size_t runs=0,hits=0;
    vector<pair<Plant,J>> completed;
    J inspect(Plant plant);
};
}
