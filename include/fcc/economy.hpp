#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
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

// Money has no cross-mod unit. Compare standard extraction work, with
// identical unknown lines cancelling on both sides of a comparison.
struct Effort {
    Micros us=0;
    std::string unknown;
    bool comparable(const Effort& other)const{return unknown==other.unknown;}
    bool cheaper(const Effort& other)const{return comparable(other)&&us<other.us;}
    auto operator<=>(const Effort&) const=default;
};
class Book {
    struct Catalog;
    std::shared_ptr<const Catalog> data;
public:
    explicit Book(const Json& production);
    Effort evaluate(const Bill&)const;
    Json describe(const Json& entities,size_t fixed)const;
};

// Only compare closed, feasible candidates in the same requested shape
// and inlet class. Unequal unpriced purchases cannot be valued as free.
struct Balance {
    int area=0;
    Micros cost=0;
    std::string unknown;
    bool comparable=true;
    void include(int a,const Effort& work){
        if(!area){area=a;cost=work.us;unknown=work.unknown;return;}
        area=std::min(area,a);
        cost=std::min(cost,work.us);
        comparable&=unknown==work.unknown;
    }
    bool priced()const{return comparable&&cost>0;}
    auto rank(int a,const Effort& work)const{
        double space=double(a-area)/area;
        double labor=priced()?double(work.us-cost)/cost:0.;
        return std::tuple{std::max(space,labor),space+labor,a};
    }
    Json report(int a,const Effort& work)const;
};
struct Candidate {
    int body;
    Effort effort;
    int occupied,towers;
};
struct Selection {
    Balance balance;
    size_t winner=0;
    std::vector<size_t> frontier;
};
Selection select(const std::vector<Candidate>&);
// Local rewrites are a comparison of two complete installations. Neither
// proposal is priced on just the edited leg or an isolated group of towers.
inline bool improves(int a,const Effort& work,int prior,const Effort& previous){
    Balance b;
    b.include(a,work);b.include(prior,previous);
    return b.rank(a,work)<b.rank(prior,previous);
}
} // namespace fcc::economy
