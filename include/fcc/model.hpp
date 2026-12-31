#pragma once
#include <fcc/common.hpp>
#include <fcc/model/retention.hpp>

namespace fcc {
inline constexpr int standardSearchTrials=128;
enum class Outcome { Infeasible, Unsupported, SearchExhausted, Failed };
struct Issue : invalid_argument {
    Outcome outcome;
    string code;
    J details;
    Issue(Outcome result,string key,string text,J data=J::object()):
        invalid_argument(move(text)),outcome(result),code(move(key)),details(move(data)){}
};
// An optional, read-only view of a reviewed trial. Coordinates refer to the
// measured body, not the (usually larger) search canvas. No solver objects
// or mutable references cross the worker/UI boundary.
struct SearchPreview {
    enum Kind { Machine, Logistics, Beacon, Output };
    struct Rect {int x,y,w,h; Kind kind;};
    int width=0,height=0,machines=0;
    vector<Rect> rects;
};
struct SearchInfo {
    int budget=0,workers=0,steps=0,machines=0;
    bool fixed=false;
};
struct Progress {
    function<void(string)> stage;
    function<void(bool,int)> search;
    stop_token stop;
    function<void(SearchInfo)> searching{};
    // The factory is synchronous. Most trials need only a scalar comparison.
    function<void(int,const function<shared_ptr<const SearchPreview>()>&)> reviewed{};
    function<void()> reviewing{};
    // Local resource preferences are copied when the job is accepted.
    // They never change the signed production or hardware contract.
    int autoTrialLimit=0,eventLimit=0;
};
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
inline bool needsCharge(const J& ir,string_view kind){
    return ir.contains("startup")&&ranges::any_of(ir.at("startup"),[&](const J& a){return str(a.at("kind"))==kind;});
}
struct Catalog {
    J base, expansion;
    Catalog();
    J describe(const J& production,string world={}) const;
    J resolve(const J& production,const J& options) const;
    const J& source(const J& production) const;
    static void checkEquipment(const J& production,const J& layout);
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
