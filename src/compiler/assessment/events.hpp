#pragma once
#include "assessment/variability.hpp"

namespace fcc::assessment {
inline bool needsSimulation(const J& ir,const J& layout){
    if(layout.contains("retention"))for(auto& row:layout.at("retention"))
        if(row.contains("return_seconds"))return true;
    return ir.contains("risk_horizon")||layout.contains("freshness")||
           (layout.contains("sorting")&&layout.at("sorting").at("summary").at("by_quality")==true);
}
// Only a strict improvement on comparable, completed runs may replace
// the economic recommendation. A gain on one axis cannot buy another risk.
inline bool comparable(const J& a,const J& b){
    if(a.at("truncated")==true||b.at("truncated")==true||a.contains("restart")!=b.contains("restart"))return false;
    if(a.value("service_model","")!=b.value("service_model",""))return false;
    for(auto key:{"seed","seconds","trials"})if(a.at(key)!=b.at(key))return false;
    return !a.contains("restart")||(a.at("restart").at("truncated")==false&&b.at("restart").at("truncated")==false);
}
inline bool noWorse(const J& a,const J& b){
    if(!comparable(a,b)||a.at("steady")<b.at("steady"))return false;
    if(b.contains("minimum_window_delivery")&&(!a.contains("minimum_window_delivery")||
       a.at("minimum_window_delivery").get<double>()+1.e-8<b.at("minimum_window_delivery").get<double>()))return false;
    if(a.contains("restart")&&a.at("restart").at("restarted")==false&&b.at("restart").at("restarted")==true)return false;
    for(auto key:{"blocked","shortage","spoiled","pending"})if(a.at(key)>b.at(key))return false;
    if(a.contains("steady_loss_seconds")&&b.contains("steady_loss_seconds")&&
       a.at("steady_loss_seconds")>b.at("steady_loss_seconds"))return false;
    return true;
}
inline bool safer(const J& a,const J& b){
    if(!noWorse(a,b))return false;
    if(a.at("steady")>b.at("steady"))return true;
    if(a.contains("restart")&&a.at("restart").at("restarted")!=b.at("restart").at("restarted"))return true;
    for(auto key:{"blocked","shortage","spoiled","pending"})if(a.at(key)<b.at(key))return true;
    return false;
}
// Screening evidence for an installed layout. Never changes the static
// proof, the target rates, the requested initial charges or FB acceptance.
// -1 requests a model-sized observation. Zero means no events left.
inline constexpr int automaticEvents=-1;
// A fixed startup window has no steady-state verdict. This is useful
// when the reference was censored before comparable risk data existed.
J startupWindow(const J& ir,const J& layout,const Routes& routes,double seconds,int budget,stop_token stop);
// Matched cold-start observation with an accepting surplus sink. Never
// supplies a steady-state verdict or replaces the planned delivery contract.
J allocationWindow(const J& layout,const string& key,int budget,stop_token stop);
// The stock model observes these IR fields and the installed controls,
// not just entity positions. Routes include effective capacity and lag.
inline string observationKey(const J& ir,const J& layout,const Routes& routes){
    J key;
    for(auto k:{"nets","modules","optimization","risk_horizon","sort_qualities","freshness","accumulation"})
        if(ir.contains(k))key["ir"][k]=ir.at(k);
    for(auto k:{"machines","installed_crafts","paced_machines","startup","retention","reserves","sorting","freshness"})
        if(layout.contains(k))key["layout"][k]=layout.at(k);
    for(auto& path:layout.at("paths")){
        key["taps"].push_back(path.at("taps"));
        if(path.contains("transport"))key["timed_paths"].push_back({path.at("key"),path.at("transport"),path.at("taps")});
    }
    for(auto& [name,r]:routes)key["routes"][name]={r.belt,r.boxes,r.stop,r.seconds};
    return digest(key);
}
J returnWindow(const J& ir,const J& layout,const Routes& routes,int budget,stop_token stop={},bool paired=false);
J simulate(const J& ir,const J& layout,const Routes& routes,stop_token stop={},int budget=automaticEvents);
}
