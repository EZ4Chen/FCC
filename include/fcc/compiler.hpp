#pragma once
#include <fcc/factorio.hpp>

namespace fcc {
J lower(const J& snapshot);
bool cudaAvailable() noexcept;
class Compiler {
    Catalog catalog;
    Evaluation external;
public:
    explicit Compiler(Evaluation fb):external(move(fb)){}
    bool hasBench()const{return external.available();}
    Plan prepare(const J& snapshot) const;
    Result compile(const Plan& plan,const J& options,const string& mode,const Progress& progress) const;
    Result verify(const J& design,const string& mode,const Progress& progress) const;
};
} // namespace fcc
