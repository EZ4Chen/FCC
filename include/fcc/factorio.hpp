#pragma once
#include <fcc/model.hpp>

namespace fcc {
J measurementLayout(const Result& result);
J measurementContract(const Result& result);
struct Evaluation {
    fs::path root;
    chrono::seconds timeout{chrono::minutes(30)};
    bool available() const;
    J run(const Result& result,const Progress& progress,Clock::time_point deadline) const;
};
} // namespace fcc
