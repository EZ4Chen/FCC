#pragma once
#include <chrono>
#include <utility>
#include <vector>

namespace physical {
using Clock=std::chrono::steady_clock;
using Duration=Clock::duration;
inline long long micros(Duration d){return std::chrono::duration_cast<std::chrono::microseconds>(d).count();}
struct Timer {
    Duration* bucket;
    Clock::time_point start;
    explicit Timer(Duration* to):bucket(to){if(to)start=Clock::now();}
    void stop(){if(bucket){*bucket+=Clock::now()-start;bucket=nullptr;}}
    ~Timer(){stop();}
};

// Nested work times, never inputs to the solver. The scope follows the
// worker that owns this batch, even when a start changes workers.
struct BeaconWork {
    Duration search{},fields{};
    long long searches=0,queries=0,indexHits=0;
    std::vector<std::pair<int,int>> columns;
    inline static thread_local BeaconWork* active=nullptr;
    struct Scope {
        BeaconWork* previous=active;
        explicit Scope(BeaconWork& current){active=&current;}
        ~Scope(){active=previous;}
    };
};
}
