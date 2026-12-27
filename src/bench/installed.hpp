#pragma once
#include <fcc/service.hpp>
#include <cstdint>

namespace fcc::service {
using Count = int64_t;
using Id = int;
using Port = pair<Id,string>;

// A fixed amount belongs to an actual, typed recipe port. Missing amounts
// cannot be reconstructed from planned rates or expected yields.
struct Machine {
    map<string,Count> input,output;
    vector<Id> incoming,outgoing;
    double load{}; // comparison only
};
struct Arm {
    Id from,to;
    Count hand;
};
struct Cut {
    Id receiver;
    string material;
    vector<Id> monitored,other;
    set<Id> sources;
};
struct Installed {
    map<Id,Machine> machines;
    map<Id,Arm> arms;
    vector<Cut> cuts;
    J unknown=J::array();
    explicit Installed(const J& contract,const J& trace);
};
Count countOf(const J& n);
Count amount(const J& row,const string& field,const string& material);
const J& sample(const J& state,const string& table,Id id);
J startup(const Installed& g,const J& trace,const J& report);
J outletSchedule(const Installed& g,const J& trace);
}
