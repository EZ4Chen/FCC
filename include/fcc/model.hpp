#pragma once
#include <fcc/language.hpp>
#include <nlohmann/json.hpp>
#include <fcc/model/retention.hpp>
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <string_view>
#include <utility>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <stop_token>
#include <unordered_map>
#include <vector>

namespace fcc {
using namespace std;
namespace fs = std::filesystem;
using J = nlohmann::json;
using Clock = chrono::steady_clock;
enum class Outcome { Infeasible, Unsupported, SearchExhausted, Failed };
struct Issue : invalid_argument {
    Outcome outcome;
    string code;
    J details;
    Issue(Outcome result,string key,string text,J data=J::object()):
        invalid_argument(move(text)),outcome(result),code(move(key)),details(move(data)){}
};
struct Progress {
    function<void(string)> stage;
    function<void(bool,int)> search;
    stop_token stop;
};
constexpr size_t maxBytes = 64u << 20;
constexpr size_t maxEncoded = 16u << 20;
constexpr size_t pageSize = 3584;
constexpr int protocol = 1;
inline double elapsed(Clock::time_point t){
    return round(chrono::duration<double,milli>(Clock::now()-t).count()*1000.)/1000.;
}
inline void ensure(bool valid,const string& error){if(!valid)throw invalid_argument(error);}
inline bool one(const string& s,initializer_list<string_view> values){
    return ranges::find(values,string_view(s))!=values.end();
}
inline string str(const J& v){return v.get<string>();}
inline int researchTicks(string_view name){
    constexpr string_view prefix="custom-research-";
    if(!name.starts_with(prefix))return 0;
    int ticks=0;
    auto end=name.data()+name.size();
    auto [p,ec]=from_chars(name.data()+prefix.size(),end,ticks);
    return p==end&&ec==errc()&&ticks>0?ticks:0;
}
inline bool serviceKey(string_view key){
    return key=="custom-electric-power"||researchTicks(key)>0||key=="custom-silo-part"||key=="custom-silo-rocket";
}
inline double plannedPowerLoad(const J& ir){
    double watts=0;
    for(const auto& m:ir.at("modules"))watts+=m.value("fp_watts",0.);
    return watts;
}
inline bool nearly(double x,double y,double rel=1e-7){
    return abs(x-y)<=max(1.e-6,rel*max(abs(x),abs(y)));
}
inline int number(const J& n,int lo,int hi,const string& name){
    ensure(n.is_number_integer()&&n.get<double>()>=lo&&n.get<double>()<=hi,fcc::tr("数值超出范围 ","Value out of range: ")+name);
    return n.get<int>();
}
inline void keys(const J& v,initializer_list<string_view> fields,const string& where){
    ensure(v.is_object(),where+fcc::tr(" 需要 JSON 对象"," must be a JSON object"));
    for(auto& [key,_]:v.items())ensure(one(key,fields),where+fcc::tr(" 不支持字段 "," does not support field ")+key);
}
string readFile(const fs::path& path);
string_view resource(const wchar_t* name);
string sha256(string_view bytes);
void saveFile(const fs::path& path,string_view raw);
J parse(string_view raw);
string encode(string_view raw);
string decode(string_view packed);
unsigned checksum(string_view raw);
string id();
string canonical(const J& v);
string digest(const J& v);

inline bool needsCharge(const J& ir,string_view kind){
    return ir.contains("startup")&&ranges::any_of(ir.at("startup"),[&](const J& a){return str(a.at("kind"))==kind;});
}
struct Catalog {
    J base, expansion;
    Catalog();
    J describe(const J& production) const;
    J resolve(const J& production,const J& options) const;
    const J& source(const J& production) const;
};
struct Plan {
    J source, form;
};
void resolveQualities(J& ir);
J prepareForm(const J& ir,const Catalog& catalog);
J apply(const J& source,const J& settings);
J searchSettings(const J& source);
void validate(const J& source);

struct Result {
    J design, layout, metrics, summary, report, profile, frontier;
    string code;
};
} // namespace fcc
