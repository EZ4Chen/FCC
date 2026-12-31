#include <fcc/language.hpp>
#include <fcc/cancellation.hpp>
#include <fcc/compiler.hpp>
#include <fcc/bench.hpp>
#include <fcc/economy.hpp>
#include "emit/blueprint.hpp"
#include "assessment/events.hpp"
#include "assessment/natural.hpp"
#include "assessment/timing.hpp"
#include "assessment/delivery_order.hpp"
#include "physical.hpp"
#include <format>

namespace fcc {
namespace {
// Observational only. This runs after selection or signed replay, never on a challenger.
void naturalReport(Result& r){
    if(!r.summary.contains("service_analysis"))return;
    auto& summary=r.summary["service_analysis"];
    if(summary.contains("shared_hands"))summary["natural"]=assessment::natural(r.layout);
}
// Evaluation is job-local. A cached observation is usable only for the
// same complete service model, initial conditions, random draws and clock.
struct RuntimeBook {
    map<string,J> samples;
    J history=J::array();
    int64_t used=0;
    int hits=0;
    int refillWork=0;
    bool screen(Result& r,const Progress& progress,int budget=assessment::automaticEvents,double startup=0){
        if(progress.eventLimit>0)budget=budget<0?progress.eventLimit:min(progress.eventLimit,budget);
        auto& ir=r.layout.at("ir");
        if(!assessment::needsSimulation(ir,r.layout))return false;
        auto routes=assessment::measuredRoutes(ir,r.layout);
        auto key=assessment::observationKey(ir,r.layout,routes);
        auto it=samples.find(key);
        if(startup>0){
            // Never rescore a partial steady run. A completed first
            // checkpoint can be reused only at the identical time.
            J q;
            if(it!=samples.end()&&it->second.contains("phases")&&!it->second.at("phases").empty()){
                auto& phase=it->second.at("phases").front();
                if(phase.contains("startup_observation")&&phase.at("startup_observation").at("seconds")==startup){
                    q={{"scope","startup_only"},{"startup_observation",phase.at("startup_observation")},
                       {"events",phase.at("startup_observation").at("events")},{"truncated",false}};
                    ++hits;
                }
            }
            if(q.is_null()){
                q=assessment::startupWindow(ir,r.layout,routes,startup,budget,progress.stop);
                used+=q.at("events").get<int>();
            }
            q["model_key"]=key;r.summary["simulation"]=move(q);
            return true;
        }
        if(it!=samples.end()&&(!it->second.value("truncated",false)||
           it->second.at("work").at("budget")>=(budget<0?it->second.at("work").at("automatic_events").get<int>():budget))){
            ++hits;r.summary["simulation"]=it->second;
        }else{
            auto q=assessment::simulate(ir,r.layout,routes,progress.stop,budget);
            used+=q.at("events").get<int>();
            q["model_key"]=key;samples[key]=q;
            r.summary["simulation"]=move(q);
        }
        return true;
    }
};
// Compare the same installed return subgraph before running the one
// whole-plant assessment. Both observations spend challenger events.
// A local gain can order two controls, never certify the rest of the plant.
template<class Rebuild>
void chooseRefill(Result& result,const J& row,RuntimeBook& book,const Progress& progress,Rebuild rebuild){
    if(!result.layout.contains("retention")||!ranges::any_of(result.layout.at("retention"),[](auto& r){
        return r.contains("refill_service")&&r.at("refill_service").contains("lead_items")&&r.contains("transfer");
    }))return;
    using namespace assessment;
    int available=progress.eventLimit>0?progress.eventLimit:std::numeric_limits<int>::max();
    int spent=0;
    auto observe=[&](const Result& r){
        auto& ir=r.layout.at("ir");
        auto q=returnWindow(ir,r.layout,measuredRoutes(ir,r.layout),available,progress.stop,true);
        if(!q.is_null())spent+=q.at("events").get<int>();
        return q;
    };
    auto parent=observe(result);
    if(parent.is_null())return;
    J log={{"parent",parent},{"changed",false}};
    if(parent.at("truncated")==false){
        auto alt=row;
        alt.erase("layout");alt["placement"]["meter_refill"]=true;
        try{
            auto candidate=rebuild(alt);
            auto q=observe(candidate);
            log["metered"]=q;
            if(!q.is_null()&&q.at("truncated")==false&&q.contains("all_machines_seconds")&&
               q.at("all_machines_seconds")<parent.value("all_machines_seconds",numeric_limits<double>::infinity())){
                result=move(candidate);log["changed"]=true;
            }
        }catch(const invalid_argument& e){
            checkStop(progress.stop);log["replay_error"]=e.what();
        }
    }
    book.used+=spent;book.refillWork=spent;
    result.summary["refill_comparison"]=move(log);
}
inline J runtimeAxes(const J& row){
    J out;
    for(auto k:{"generation","island","version","branch","partition","body_area","variable_us","shape_loss",
                "local_variant","return_groups","return_model","runtime_of","equipment","line_counts"})
        if(row.contains(k))out[k]=row.at(k);
    if(row.contains("topology")){
        out["holding_items"]=economy::holding(row);
        out["exposure"]=economy::exposure(row);
    }
    if(row.contains("placement")&&row.at("placement").contains("return_cut"))
        out["return_cut"]=row.at("placement").at("return_cut");
    return out;
}
// The layout has already passed physical review. Probe its control decisions
// with spare events only. No new routing trial, replacement of an archived
// placement, or change to the reference boundary is permitted.
template<class Rebuild>
J compareAllocation(Result& result,const J& row,RuntimeBook& book,int& remaining,
                    const Progress& progress,Rebuild rebuild){
    using namespace assessment;
    J log=J::array();
    if(!row.at("placement").contains("local_caps")||remaining<=0||
       result.summary.at("simulation").at("truncated")==true)return log;
    vector<string> keys;
    for(auto& rule:result.layout.at("retention"))
        if(rule.contains("pickup_limits")&&rule.contains("direct_fresh")&&
           rule.at("growth").contains("pilot_rate")&&!rule.at("growth").contains("loop_wire")&&
           rule.at("growth").at("machines").size()>1)
            keys.push_back(str(rule.at("material")));
    if(keys.empty())return log;
    J base=row;
    base.erase("layout");
    for(auto& key:keys){
        auto observe=[&](const Result& r){
            auto q=allocationWindow(r.layout,key,remaining,progress.stop);
            int cost=q.at("events");
            remaining-=cost;book.used+=cost;
            return q;
        };
        if(remaining<=0)break;
        auto reference=observe(result);
        auto& entry=log.emplace_back(J{{"material",key},{"parent",reference}});
        if(!reference.contains("pool"))continue;
        for(bool focus:{false,true}){
            if(remaining<=0)break;
            auto& note=entry["alternatives"].emplace_back(J{{"prefetch",focus}});
            auto proposal=base;
            proposal["placement"]["expansion"][key]=focus;
            Result candidate;
            try{candidate=rebuild(proposal);}
            catch(const invalid_argument& e){
                checkStop(progress.stop);
                note["replay_error"]=e.what();continue;
            }
            auto prior=book.used;
            if(!book.screen(candidate,progress,remaining))continue;
            remaining-=int(book.used-prior);
            auto& planned=candidate.summary.at("simulation");
            if(!noWorse(planned,result.summary.at("simulation"))){
                note["reason"]="planned_service";continue;
            }
            if(remaining<=0)break;
            auto q=observe(candidate);
            note["observation"]=q;
            if(!q.contains("pool")||q.at("outlets")!=reference.at("outlets")||
               q.at("seconds")!=reference.at("seconds"))continue;
            // One additional net item can compensate at most one deferred
            // local item. Never reward starving every local consumer.
            auto delta=[&](const char* field){
                return q.at("pool").at(field).template get<double>()-reference.at("pool").at(field).template get<double>();
            };
            double gain=delta("net_growth"),service=delta("local_use");
            if(gain<0||gain+service<=0||q.at("pool").at("local_use")<=0){
                note["reason"]="no_net_gain";continue;
            }
            note["reason"]="improved";
            entry["selected_prefetch"]=focus;
            result=move(candidate);base=move(proposal);reference=move(q);
        }
    }
    return log;
}
// A rank can be costlier than another even when it is the only candidate
// of its family. Keep the price, the screening decision and the outcome
// separate so an unobserved layout is never called a dynamic failure.
template<class Rebuild>
void compareRuntime(Result& result,size_t& chosen,const J& search,const vector<const J*>& rows,
                    const vector<size_t>& admissible,const vector<economy::Candidate>& options,
                    const economy::Selection& choice,RuntimeBook& book,bool enabled,
                    const Progress& progress,Rebuild rebuild){
    using namespace assessment;
    const auto initial=chosen;
    auto& baseline=result.summary.at("simulation");
    J audit=J::array(),compared=J::array();
    vector<bool> allowed(rows.size()),front(rows.size());
    for(size_t i:admissible)allowed[i]=true;
    for(size_t i:choice.frontier)front[i]=true;
    for(size_t i=0;i<rows.size();++i){
        auto info=runtimeAxes(*rows[i]);
        info["id"]=i;info["frontier"]=bool(front[i]);
        info["static_rank"]=choice.balance.rank(options[i]);
        info["static_admissible"]=bool(allowed[i]);
        if(auto it=choice.excluded.find(i);it!=choice.excluded.end()){
            auto [by,reason]=it->second;
            info["static_exclusion"]={{"reason",reason},{"by",by}};
        }
        // Preserve the actual dominance axes even for candidates that
        // never reach the runtime shortlist. A subtotal is not a price.
        const auto& installed=options[i];
        info["equipment"]={{"machines",installed.machines},{"beacons",installed.towers},
                           {"infrastructure",installed.infrastructure}};
        info["priced"]=installed.effort.unknown.empty()&&installed.effort.us>0;
        info["bill_complete"]=installed.effort.unknown.empty();
        info["known_us"]=installed.effort.us;
        info["reason"]=enabled?"comparison_limit":"feedback_off";
        audit.push_back(move(info));
    }
    for(auto& row:search.at("archive"))if(!row.value("eligible",false)){
        auto info=runtimeAxes(row);info["reason"]="layout_preference";audit.push_back(move(info));
    }
    for(auto& e:search.at("trace")){
        if(e.value("phase","")=="partial_sample"){
            auto info=runtimeAxes(e);info["reason"]="completed_branch_preferred";audit.push_back(move(info));
        }else if((e.value("request","")=="partition return inventory"||e.value("request","")=="joint return layout")&&!e.value("reviewed",false)){
            auto info=runtimeAxes(e);
            for(auto k:{"return_cut","return_move","exit_conflict","return_reoriented","error","stock_signals","constraint"})if(e.contains(k))info[k]=e.at(k);
            info["reason"]=e.contains("error")?"physical_trial_failed":"not_archived";
            audit.push_back(move(info));
        }
    }
    const double horizon=result.layout.at("ir").value("production_horizon",3600.);
    auto baseRank=[&](size_t i){return choice.balance.deliveryBase(options[i],options[initial]);};
    auto rank=[&](size_t i,const J& q,bool useWork=true){
        auto loss=economy::measuredLoss(q,horizon);
        return loss?choice.balance.observed(options[i],options[initial],*loss,useWork):baseRank(i);
    };
    set<string> observed;
    auto record=[&](size_t i,const Result& entry){
        const auto& q=entry.summary.at("simulation");
        observed.insert(str(q.at("model_key")));
        J point={{"id",i},{"sig",entry.summary.at("sig")},{"body_area",options[i].body}};
        for(auto k:{"trials","requested","steady","truncated","blocked","shortage","spoiled","pending","events",
                   "minimum_window_delivery","ramp_seconds","startup_loss_seconds","steady_loss_seconds","effective_loss_seconds","restart","model_key"})
            if(q.contains(k))point[k]=q.at(k);
        if(q.contains("scope"))point["scope"]=q.at("scope");
        if(q.contains("startup_observation"))point["startup_observation"]=q.at("startup_observation");
        if(q.contains("phases")&&!q.at("phases").empty()){
            auto& phase=q.at("phases").front();
            if(phase.contains("startup_observation"))point["startup_observation"]=phase.at("startup_observation");
        }
        point["pools"]=entry.metrics.contains("return_model")?entry.metrics.at("return_model").at("pools").size():0;
        if(auto loss=economy::measuredLoss(q,horizon)){
            point["production_horizon"]=horizon;
            point["production_loss_fraction"]=*loss;
            point["combined_rank"]=rank(i,q);
        }
        audit[i]["observation"]=point;
        compared.push_back(move(point));
    };
    record(initial,result);
    auto estimate=[&](size_t i){
        auto& row=*rows[i];
        return row.contains("return_model")?row.at("return_model").value("fill_seconds",numeric_limits<double>::infinity()):
               numeric_limits<double>::infinity();
    };
    auto family=[&](size_t i){
        auto& row=*rows[i];
        return row.contains("return_model")?row.at("return_model").at("pools").size():size_t(0);
    };
    // Compare a distinct inventory partition, then the closest economic
    // or feedback alternative. Estimates order trials, never prove a cut.
    vector<size_t> order;
    // Keep the full hard-preference class. In particular, a premium
    // equipment comparison cannot prove a worse startup schedule.
    if(enabled)for(size_t i=0;i<rows.size();++i)if(i!=initial)order.push_back(i);
    ranges::stable_sort(order,{},[&](size_t i){
        return tuple{!rows[i]->contains("runtime_of"),baseRank(i),estimate(i)};
    });
    optional<size_t> cycleProbe;
    if(!order.empty()&&family(initial)){
        auto first=ranges::min_element(order,{},[&](size_t i){
            return tuple{!family(i)||family(i)==family(initial),estimate(i),baseRank(i)};
        });
        rotate(order.begin(),first,next(first));
        // A fast first deposit does not imply a short steady cycle. Keep
        // a different cut and the fastest admissible circulation distinct.
        auto cycle=[&](size_t i){
            return family(i)&&allowed[i]?rows[i]->at("return_model").at("mean_cycle_seconds").get<double>():
                numeric_limits<double>::infinity();
        };
        auto pos=order.begin()+(family(order.front())!=family(initial));
        if(pos!=order.end()){
            auto winner=min_element(pos,order.end(),[&](size_t i,size_t j){
                return tuple{cycle(i),estimate(i),baseRank(i)}<tuple{cycle(j),estimate(j),baseRank(j)};
            });
            if(cycle(*winner)<min(cycle(initial),pos==order.begin()?cycle(initial):cycle(order.front()))){
                cycleProbe=*winner;
                rotate(pos,winner,next(winner));
            }
        }
        // With one visit reserved for an alternative cut, compare the
        // earliest complete injection on the incumbent family. A partly
        // supplied partition cannot win on its first box alone.
        auto injection=[&](size_t i){
            if(family(i)!=family(initial))return numeric_limits<double>::infinity();
            double last=0;
            for(auto& pool:rows[i]->at("return_model").at("pools"))
                last=max(last,pool.value("entry_seconds",numeric_limits<double>::infinity()));
            return last;
        };
        if(order.size()>1&&cycleProbe!=order[1]&&!rows[order[1]]->contains("runtime_of")){
            auto start=next(order.begin());
            auto early=min_element(start,order.end(),[&](size_t a,size_t b){return injection(a)<injection(b);});
            if(injection(*early)<injection(initial))rotate(start,early,next(early));
        }
    }
    // Keep the independent structural probe. Use the next observation
    // for an economic challenger. Full delivery is an optimistic bound,
    // not proof that the scheduled installation will attain it.
    optional<size_t> economicProbe;
    if(options[initial].run.horizon&&order.size()>1){
        auto at=min_element(next(order.begin()),order.end(),[&](size_t i,size_t j){
            auto priority=[&](size_t id){
                auto& c=options[id];
                return tuple{c.residual()!=options[initial].residual(),choice.balance.rank(c),baseRank(id)};
            };
            return priority(i)<priority(j);
        });
        economicProbe=*at;
        rotate(next(order.begin()),at,next(at));
    }
    for(size_t k=0;k<order.size();++k){
        auto i=order[k];
        audit[i]["screen_order"]=k+1;
        audit[i]["priority"]=economicProbe==i?"economic_challenger":cycleProbe==i?"short_cycle":!k&&family(i)&&family(i)!=family(initial)?"alternative_partition":
                             rows[i]->contains("runtime_of")?"runtime_feedback":
                             rows[i]->value("local_variant","")=="launch"?"return_launch":"economic";
    }
    double startup=0.;
    if(baseline.at("truncated")==true&&!baseline.at("phases").empty()){
        auto& phase=baseline.at("phases").front();
        if(phase.contains("startup_observation"))startup=phase.at("startup_observation").at("seconds");
    }
    int allowance=baseline.at("work").at("automatic_events");
    if(progress.eventLimit>0)allowance=min(allowance,progress.eventLimit);
    int remaining=max(0,allowance-book.refillWork);
    book.refillWork=0;
    optional<Result> replacement;
    auto incumbent=[&]() -> const J& {return replacement?replacement->summary.at("simulation"):baseline;};
    set<string> decisions{rows[initial]->at("placement").dump()};
    for(size_t i:order){
        if(compared.size()>=3)break;
        if(!decisions.insert(rows[i]->at("placement").dump()).second){
            audit[i]["reason"]="duplicate_decision";continue;
        }
        if(remaining<=0){audit[i]["reason"]="event_budget";continue;}
        auto candidate=rebuild(*rows[i]);
        auto prior=book.used;
        // If even the reference was censored, reserve room for a second
        // startup observation. Unspent events stay in the challenger pool.
        int budget=baseline.at("truncated")==true&&compared.size()==1&&order.size()>1?
                   remaining/2:remaining;
        if(!book.screen(candidate,progress,budget,startup)){audit[i]["reason"]="no_simulation";continue;}
        remaining-=int(book.used-prior);
        auto& q=candidate.summary.at("simulation");
        if(observed.contains(str(q.at("model_key")))){
            audit[i]["reason"]="same_service_model";audit[i]["model_key"]=q.at("model_key");continue;
        }
        record(i,candidate);
        auto& current=incumbent();
        auto& row=audit[i];
        row["against"]=chosen;
        if(startup>0){
            row["reason"]=q.at("truncated")==true?"incomplete_observation":"incomplete_reference";
            continue;
        }
        if(!comparable(q,current)){
            row["reason"]=q.at("truncated")==true?"incomplete_observation":
                          current.at("truncated")==true?"incomplete_reference":"different_evidence";continue;
        }
        // A complete run which never reached the measurement window
        // has no observed zero-shortage record to defend. Censored runs
        // were already excluded by comparable().
        if(family(i)&&family(chosen)&&current.at("steady")==0&&q.at("steady")==q.at("trials")&&
           q.at("steady")>0&&q.value("pending",0)==0&&q.value("blocked",0)==0&&
           q.value("spoiled",0)==0&&(!q.contains("restart")||q.at("restart").at("restarted")==true)){
            audit[chosen]["reason"]="startup_limit";
            audit[chosen]["replaced_by"]=i;
            chosen=i;replacement=move(candidate);
            continue;
        }
        if(!noWorse(q,current)){
            row["reason"]="risk_regression";
            if(current.contains("minimum_window_delivery")&&
               q.value("minimum_window_delivery",0.)+1.e-8<current.at("minimum_window_delivery").template get<double>())
                row["worse"].push_back("minimum_window_delivery");
            if(q.at("steady")<current.at("steady"))row["worse"].push_back("steady");
            for(auto k:{"shortage","blocked","spoiled","pending","steady_loss_seconds"})
                if(q.contains(k)&&current.contains(k)&&q.at(k)>current.at(k))row["worse"].push_back(k);
            if(q.contains("restart")&&q.at("restart").at("restarted")<current.at("restart").at("restarted"))
                row["worse"].push_back("restart");
            continue;
        }
        auto loss=economy::measuredLoss(q,horizon),previousLoss=economy::measuredLoss(current,horizon);
        bool common=options[i].residual()==options[chosen].residual();
        bool saferRun=safer(q,current);
        if(loss&&previousLoss&&(rank(i,q,common)<rank(chosen,current,common)||
           (saferRun&&rank(i,q,common)==rank(chosen,current,common)))){
            audit[chosen]["reason"]=saferRun?"safer_alternative":"lower_combined_loss";
            audit[chosen]["replaced_by"]=i;
            chosen=i;replacement=move(candidate);
        }else row["reason"]=loss&&previousLoss?"economic_tradeoff":"incomplete_economic_window";
    }
    if(replacement)result=move(*replacement);
    J allocation;
    if(enabled)allocation=compareAllocation(result,*rows[chosen],book,remaining,progress,rebuild);
    // Spend only unclaimed comparisons after all decisions are final.
    // A censored plant remains censored even if this smaller trial finishes.
    auto& sample=result.summary.at("simulation");
    if(remaining>0&&sample.contains("service_model")&&
       (sample.at("truncated")==true||sample.at("steady")<sample.at("requested"))){
        auto& ir=result.layout.at("ir");
        auto local=returnWindow(ir,result.layout,measuredRoutes(ir,result.layout),remaining,progress.stop);
        if(!local.is_null()){
            int cost=local.at("events");remaining-=cost;book.used+=cost;
            sample["return_projection"]=move(local);
        }
    }
    audit[chosen]["reason"]="selected";
    for(auto& q:compared){
        auto& info=audit.at(q.at("id").get<size_t>());
        q["reason"]=info.at("reason");
        if(info.contains("worse"))q["worse"]=info.at("worse");
    }
    book.history.push_back({{"economic",initial},{"selected",chosen},{"candidates",move(audit)}});
    auto& selection=result.summary["runtime_selection"];
    selection={{"compared",move(compared)},{"changed",chosen!=initial},{"selected",chosen},{"economic",initial},
               {"executed_events",book.used},{"challenger_budget",allowance},{"reused",book.hits},{"challenger_budget_left",remaining}};
    if(!allocation.empty()){
        if(ranges::any_of(allocation,[](auto& a){return a.contains("selected_prefetch");}))selection["changed"]=true;
        selection["allocation"]=move(allocation);
    }
    for(auto& e:search.at("trace")){
        if(e.contains("runtime_feedback"))selection["feedback"]=e.at("runtime_feedback");
        if(e.value("request","")=="reroute from simulation")selection["reroute"]=e.at("phase");
    }
}
// Forecasts only schedule comparisons. Neither a forecast nor static
// Pareto dominance proves that another layout delivers at least as well.
// Timing is a preference only; it never invalidates an admissible layout.
template<class Rebuild>
void compareDelivery(Result& next,size_t& chosen,const vector<const J*>& rows,const vector<size_t>& admissible,
                     const vector<economy::Candidate>& options,const economy::Balance& balance,
                     assessment::timing::Observations& contacts,Rebuild rebuild){
    const auto& budget=contacts.work;
    if(!next.summary.contains("delivery_timing")||next.summary.at("delivery_timing").at("truncated")==true)return;
    const auto& initial=options[chosen];
    using assessment::timing::forecastOrder;
    auto cost=[&](size_t i){return balance.deliveryBase(options[i],initial);};
    vector<size_t> shortlist{chosen};
    for(auto i:admissible)if(i!=chosen)shortlist.push_back(i);
    stable_sort(shortlist.begin()+1,shortlist.end(),[&](size_t a,size_t b){
        return pair{cost(a),forecastOrder(*rows[a])}<pair{cost(b),forecastOrder(*rows[b])};
    });
    const bool economic=initial.run.horizon>0;
    struct Observation {
        size_t id;
        assessment::timing::DeliveryScore delivery;
        Result sample;
    };
    vector<Observation> examined;
    double fastest=numeric_limits<double>::infinity();
    const auto& observation=next.summary.at("delivery_timing");
    // Stress and recovery are hypothetical. A change to the economic
    // recommendation must preserve its worst output under actual demand.
    const double nominal=observation.at("nominal").at("minimum_fulfillment");
    const auto& full=observation.at("nominal");
    string repeatedShortage;
    if(full.contains("adjacent")&&full.at("adjacent").at("status")=="below_both")
        repeatedShortage=full.at("adjacent").value("split_wait_material",full.value("limiting_input",string{}));
    const auto& adjacent=full.at("adjacent");
    const bool atRisk=adjacent.value("persistent_service",1.)<assessment::timing::serviceThreshold;
    string cause;
    if(atRisk){
        cause=adjacent.value("service_kind",adjacent.contains("split_wait_material")?"":"capacity");
        if(adjacent.contains("service_material"))repeatedShortage=adjacent.at("service_material");
    }
    const double horizon=observation.at("warmup_seconds").get<double>()+observation.at("window_seconds").get<double>();
    map<string,optional<economy::Rank>> limits;
    size_t bounded=0,deferred=0,duplicates=0,truncated=0;
    J nominalCuts=J::array();
    // Entity/wire signatures do not include assigned loads. Only identical
    // decisions can skip replay. Observations checks the full timing model.
    set<string> placements;
    assessment::timing::DeliveryOrder order(rows,shortlist);
    while(auto scheduled=order.next(budget.next()!=0)){
        auto id=*scheduled;
        auto& upper=limits[options[id].effort.unknown];
        if(!economic&&!atRisk&&upper&&cost(id)>*upper){++bounded;continue;}
        if(!placements.insert(rows[id]->at("placement").dump()).second){++duplicates;continue;}
        if(id!=chosen&&!budget.next()){++deferred;continue;}
        Result candidate;
        if(id!=chosen){
            // Use only complete, equally long nominal observations for the
            // economic comparison. No fallback scores for missing stress.
            contacts.nominalOnly=economic&&(atRisk||observation.value("nominal_only",false));
            candidate=rebuild(*rows[id],!economic&&!atRisk&&upper?get<0>(*upper):1.);
            contacts.nominalOnly=false;
        }
        auto& summary=id==chosen?next.summary:candidate.summary;
        if(!summary.contains("delivery_timing"))continue;
        auto& t=summary.at("delivery_timing");
        if(t.at("truncated")==true){++truncated;continue;}
        if(upper&&t.contains("nominal_loss_bound")){
            nominalCuts.push_back({{"area",options[id].body},{"lower",t.at("nominal_loss_bound")},
                                   {"upper",get<0>(*upper)},{"events",t.at("events")},{"prefix",t.value("prefix_bound",false)}});
            continue;
        }
        double first=0,end=t.at("warmup_seconds").get<double>()+t.at("window_seconds").get<double>();
        for(auto& [_,d]:t.at("nominal").at("deliveries").items())first=max(first,d.value("first_seconds",end));
        fastest=min(fastest,first);
        bool only=t.value("nominal_only",false);
        auto& pairWindow=t.at("nominal").at("adjacent");
        examined.push_back({id,{cost(id),first,t.at("nominal").at("minimum_fulfillment"),
                             only?0.:t.at("limited").at("minimum_fulfillment").get<double>(),
                             only?0.:t.at("recovery").back().at("minimum_fulfillment").get<double>(),
                             pairWindow.at("persistent_service")},move(candidate)});
        // An ineligible challenger cannot establish a bound for later ones.
        auto& delivery=examined.back().delivery;
        order.record(id,!only&&delivery.recoveryBinds(),repeatedShortage,
                     cause.empty()&&adjacent.contains("split_wait_material"),cause);
        if(delivery.full<nominal)continue;
        if(economic)continue;
        auto limit=delivery.rank(0.,horizon);
        if(!upper||limit<*upper)upper=limit;
    }
    if(economic){
        // Never apply an old fractional-loss cutoff to machine-seconds.
        // Extrapolate only the steady interval of each individual outlet.
        double duration=initial.run.horizon;
        if(duration<horizon)return;
        Observation* winner=nullptr;
        pair<double,economy::Rank> winning{};
        J report={{"bounded",0},{"event_budget",budget.limit},{"events",budget.used},
                  {"deferred",deferred},{"truncated",truncated},{"duplicates",duplicates},
                  {"baseline_nominal",nominal},{"fastest_observed_seconds",fastest},{"nominal_cuts",nominalCuts}};
        double reference=numeric_limits<double>::infinity();
        for(auto& row:examined){
            auto& summary=row.id==chosen?next.summary:row.sample.summary;
            auto& d=row.delivery;
            double deficit=0;
            for(auto& [k,output]:summary.at("delivery_timing").at("nominal").at("deliveries").items()){
                double rate=output.at("reference_per_second");
                if(rate<=0||!output.contains("cumulative_deficit"))return;
                double start=max(0.,output.at("cumulative_deficit").template get<double>()/rate);
                deficit=max(deficit,min(1.,(start+(duration-horizon)*max(0.,1.-output.at("fulfilled_fraction").template get<double>()))/duration));
            }
            bool comparable=options[row.id].residual()==initial.residual();
            auto value=balance.observed(options[row.id],initial,deficit);
            bool qualifies=comparable&&d.full>=nominal;
            auto priority=pair{d.risk(),value};
            if(qualifies)reference=min(reference,d.first);
            report["compared"].push_back({{"sig",summary.at("sig")},{"area",options[row.id].body},
                {"nominal",d.full},{"preserves_nominal",d.full>=nominal},{"competitive",qualifies},
                {"limited",d.limited},{"recovered",d.recovery},{"last_first_seconds",d.first},
                {"production_loss_fraction",deficit},{"economic_rank",value},
                {"recovery_probe",order.recoveryProbe(row.id)},{"from_feedback",rows[row.id]->contains("runtime_of")}});
            auto& topo=rows[row.id]->at("topology");
            auto& info=report["compared"].back();
            info["takeoffs"]=topo.at("takeoffs");
            info["internal_belts"]=topo.at("internal_belts");
            info["max_join_wait_seconds"]=topo.contains("timing")?topo.at("timing").at("max_join_wait_seconds"):J(nullptr);
            if(auto key=order.outputProbe(row.id);!key.empty())info["shared_output_probe"]=key;
            info["persistent_service"]=d.persistent;
            info["risk"]=d.risk();
            if(summary.at("delivery_timing").value("nominal_only",false)){
                info["limited"]=nullptr;info["recovered"]=nullptr;
            }
            if(auto key=order.serviceProbe(row.id);!key.empty())info["service_probe"]=key;
            if(qualifies&&(!winner||priority<winning)){
                winner=&row;winning=priority;report["production_loss_fraction"]=deficit;
            }
        }
        if(!winner)return;
        report["startup_reference_seconds"]=reference;
        report["changed"]=winner->id!=chosen;
        if(winner->id!=chosen){next=move(winner->sample);chosen=winner->id;}
        next.summary["delivery_selection"]=move(report);
        return;
    }
    if(!limits[initial.effort.unknown])return;
    double smallestRisk=1;
    for(auto& row:examined)if(row.delivery.full>=nominal)
        smallestRisk=min(smallestRisk,row.delivery.risk());
    // The old cost bound applies only among equally reliable contenders.
    // In particular a cheaper but persistently deficient first sample
    // cannot bound the economic rank of a better supplied alternative.
    if(atRisk){
        limits.clear();
        for(auto& row:examined)if(row.delivery.full>=nominal&&row.delivery.risk()==smallestRisk){
            auto& bound=limits[options[row.id].effort.unknown];
            auto value=row.delivery.rank(0.,horizon);
            if(!bound||value<*bound)bound=value;
        }
    }
    // Same minimax regret as the economic choice. A slowest delivery
    // is measured against its own order, never compensated by extra output
    // elsewhere. Recovery is measured against the original order too.
    // A startup delay of dt with order rate q represents q*dt units
    // missed out of q*horizon. Dividing by the fastest arrival instead
    // can make a short delay cost more than losing the entire order.
    // Reapply the final upper bound to earlier observations as well.
    // A layout pruned for cost or nominal loss could never set this clock.
    auto contends=[&](const Observation& row){
        if(row.delivery.full<nominal||row.delivery.risk()!=smallestRisk)return false;
        auto& bound=limits.at(options[row.id].effort.unknown);
        return bound&&row.delivery.contends(nominal,*bound);
    };
    double reference=numeric_limits<double>::infinity();
    for(auto& row:examined)if(contends(row))reference=min(reference,row.delivery.first);
    auto rank=[&](const Observation& row){return row.delivery.rank(reference,horizon);};
    map<string,const Observation*> leaders;
    for(auto& row:examined)if(contends(row)){
        auto& leader=leaders[options[row.id].effort.unknown];
        if(!leader||rank(row)<rank(*leader))leader=&row;
    }
    auto best=ranges::min_element(leaders,{},[&](const auto& kv){
        auto& row=*kv.second;
        auto service=row.delivery;
        service.base=balance.rank(options[row.id],true,false);
        return pair{service.rank(reference,horizon),!kv.first.empty()};
    })->second;
    J report={{"changed",best->id!=chosen},{"bounded",bounded},{"deferred",deferred},{"duplicates",duplicates},
              {"fastest_observed_seconds",fastest},{"startup_reference_seconds",reference},{"baseline_nominal",nominal},
              {"nominal_cuts",move(nominalCuts)},{"truncated",truncated},{"event_budget",budget.limit},{"events",budget.used}};
    if(!balance.priced())report["baseline_placements"]=initial.installations();
    for(auto& row:examined){
        auto& summary=row.id==chosen?next.summary:row.sample.summary;
        auto& topo=rows[row.id]->at("topology");
        auto& d=row.delivery;
        report["compared"].push_back({{"sig",summary.at("sig")},{"area",options[row.id].body},
            {"takeoffs",topo.at("takeoffs")},{"internal_belts",topo.at("internal_belts")},
            {"max_join_wait_seconds",topo.contains("timing")?topo.at("timing").at("max_join_wait_seconds"):J(nullptr)},
            {"from_feedback",rows[row.id]->contains("runtime_of")},
            {"recovery_probe",order.recoveryProbe(row.id)},
            {"last_first_seconds",d.first},{"nominal",d.full},{"preserves_nominal",d.full>=nominal},
            {"competitive",contends(row)},{"limited",d.limited},
            {"recovered",d.recovery},{"max_loss",get<0>(rank(row))}});
        report["compared"].back()["persistent_service"]=d.persistent;
        if(auto key=order.serviceProbe(row.id);!key.empty())report["compared"].back()["service_probe"]=key;
        if(auto key=order.outputProbe(row.id);!key.empty())report["compared"].back()["shared_output_probe"]=key;
        if(!balance.priced())report["compared"].back()["placements"]=options[row.id].installations();
    }
    if(best->id!=chosen){next=move(best->sample);chosen=best->id;}
    next.summary["delivery_selection"]=move(report);
}
}
J invokePhysical(const J& ir,const J& devices,const J& opt,bool placement,const Progress* progress,
                 assessment::timing::Observations* observations,const J* signedPlacement){
    if(progress)checkStop(progress->stop);
    J request={{"production",ir},{"hardware",devices},{"locale",tr("zh","en")}};
    if(placement){
        request["placement"]=opt;
        // New decisions include the bound transport graph. Verify exactly
        // the fields signed by the author of an existing synthesis document.
        request["record_transport"]=!signedPlacement||signedPlacement->contains("transport");
        if(signedPlacement&&signedPlacement->contains("transport"))
            request["transport"]=signedPlacement->at("transport");
    }
    else{request["config"]=opt;request["profile"]=true;}
    auto result=J::parse(runPhysical(request.dump(),progress,observations));
    if(progress)checkStop(progress->stop);
    return result;
}
namespace {
void measuredInputs(J& summary,const J& windows){
    if(windows.empty())return;
    map<pair<string,string>,vector<double>> groups;
    for(auto& port:summary.at("ports")){
        if(port.at("role")!="input"||port.value("material_type","item")!="item"||port.contains("continuation"))continue;
        auto id=str(port.at("entity_id"));
        if(port.contains("lane"))id+="/"+str(port.at("lane"));
        double items=0,seconds=0;
        for(auto& w:windows){
            if(!w.contains("inlets")||!w.at("inlets").contains(id)){seconds=0;break;}
            double q=w.at("inlets").at(id),t=w.at("seconds");
            ensure(isfinite(q)&&q>=0&&isfinite(t)&&t>0,fcc::tr("FB 入口计量无效 ","Invalid FactoryBench inlet measurement: ")+id);
            items+=q*t;seconds+=t;
        }
        if(seconds==0)continue;
        port["measured_rate"]=items/seconds;
        groups[{port.value("net",str(port.at("item"))),str(port.at("edge"))}].push_back(items/seconds);
    }
    if(summary.contains("input_balance"))for(auto& row:summary.at("input_balance")){
        auto& rates=groups[{str(row.at("material")),str(row.at("edge"))}];
        if(row.at("count")!=rates.size())continue;
        double target=row.at("per_port"),error=0;
        for(auto q:rates)error=max(error,abs(q-target));
        row["measured_deviation"]=error;
    }
}
void measure(Result& r,const Evaluation& fb,const Progress& progress,Clock::time_point deadline){
    for(auto& port:r.layout.at("ports"))if(port.value("unrated",false))
        throw Issue(Outcome::Unsupported,"BENCH_PUMP",fcc::tr("运行验收缺少供液泵的实测流量","Missing measured pump speed for runtime verification"));
    // A paired mouth has one driven external belt and separate lane meters.
    for(auto& port:r.layout.at("ports"))if(port.value("material_type","item")=="item"&&!port.contains("loader")&&
                                           !(port.at("role")=="input"&&port.contains("lane")))
        throw Issue(Outcome::Unsupported,"BENCH_LOADER",
            fcc::tr("当前评测环境没有满足该带速的装卸机，无法进行运行验收。物料 ",
                    "The test environment lacks a matching loader for runtime verification of ")+str(port.at("item")));
    auto observation=fb.run(r,progress,deadline);
    auto& attempt=r.report.at("attempts").back();
    const string mode=r.layout.at("startup").empty()?"warm":"cold";
    ensure(observation.at("sig")==attempt.at("sig")&&observation.at(mode).at("mode")==mode,fcc::tr("FB 验收对象或启动方式不符","FactoryBench test target or startup mode mismatch"));
    attempt[mode]=observation.at(mode);
    auditRates(r.layout.at("ir"),attempt.at(mode));
    if(attempt.at(mode).contains("windows"))measuredInputs(r.summary,attempt.at(mode).at("windows"));
    if(observation.contains("control"))attempt["control"]=observation.at("control");
    bool passed=attempt.at(mode).at("passed")==true&&(!attempt.contains("control")||attempt.at("control").at("passed")==true);
    r.report["passed"]=passed;r.report["mode"]=mode;
    if(!passed)r.report["accepted"]=nullptr;
}
void validateMode(const J& ir,const string& mode,const Evaluation& fb){
    ensure(mode=="static"||mode=="warm"||mode=="cold",fcc::tr("不支持的验收方式","Unsupported acceptance method"));
    if(mode!="static"){
        ensure((mode=="cold")==ir.contains("startup"),fcc::tr("初始投料必须使用冷启动，其余计划使用热启动","Use a cold start for an initial charge and a warm start for all other plans"));
        ensure(ir.at("delivery")=="belt",fcc::tr("入箱交付仅支持静态复核","Chest delivery only supports static verification"));
        ensure(!ir.contains("objectives"),fcc::tr("设备直接交付按实装产能静态复核。FB 物流计量无法验证设备交付。","Direct machine delivery is verified statically against installed capacity. FactoryBench cannot measure this delivery type."));
        ensure(fb.available(),fcc::tr("未连接独立 FactoryBench 环境","No isolated FactoryBench environment connected"));
    }
}
}
Plan Compiler::prepare(const J& snapshot)const{
    const bool report=snapshot.is_object()&&snapshot.value("schema","")=="factorycc.diagnostic.v1";
    if(report)ensure(snapshot.contains("snapshot")&&(snapshot.at("snapshot").contains("evaluated")||
                      snapshot.at("snapshot").value("schema","")=="factorycc.production.v1"),fcc::tr("这份诊断报告不含可重放的生产计划。请查看错误阶段和原因。","This diagnostic report has no production plan to replay. See the failed stage and reason."));
    auto ir=lower(report?snapshot.at("snapshot"):snapshot);
    // A multiplier refers to the unmodified prototype. Never multiply
    // a large stack already supplied by a mod a second time.
    auto& reference=(ir.at("mods").contains("space-age")?catalog.expansion:catalog.base).at("item_stack_sizes");
    for(auto& [key,n]:ir.at("nets").items())if(n.contains("stack_size")){
        string name=n.value("prototype",key);
        n["stack_base"]=reference.contains(name)?reference.at(name):n.at("stack_size");
    }
    resolveQualities(ir);
    validate(ir);
    if(report&&snapshot.contains("settings"))ir=fcc::apply(ir,snapshot.at("settings"));
    J form=prepareForm(ir,catalog);
    return {move(ir),move(form)};
}
Result Compiler::verify(const J& design,const string& mode,const Progress& progress)const{
    checkStop(progress.stop);
    const auto& ir=design.at("production");
    const auto& decision=design.at("placement");
    ensure(design.at("schema")=="factorycc.synthesis.v1"&&design.at("verification").at("design")==digest(J::array({ir,decision})),
           fcc::tr("生产合同或物理决策与签名不一致","The production contract or physical decisions do not match the signature"));
    validate(ir);validateMode(ir,mode,external);
    auto start=Clock::now();
    progress.stage(fcc::tr("重放物理决策","Replaying physical decisions"));
    auto hw=catalog.resolve(ir,catalog.describe(ir).at("options"));
    const J& placement=decision.at("physical");
    assessment::timing::Observations contacts{progress.stop,{}};
    if(progress.eventLimit>0)contacts.work.limit=min(contacts.work.limit,size_t(progress.eventLimit));
    auto result=materialize(ir,hw,placement,invokePhysical(ir,hw,placement,true,&progress,&contacts,&decision));
    RuntimeBook{}.screen(result,progress);
    // The author belongs to the document. The assessment always identifies
    // the running verifier. Neither is part of the physical signature.
    if(design.contains("compiler")){
        const auto& author=design.at("compiler");
        keys(author,{"version","release","build","commit"},fcc::tr("设计构建信息","Design build information"));
        for(auto key:{"version","release","build","commit"})
            ensure(author.at(key).is_string()&&author.at(key).get_ref<const string&>().size()<=80,fcc::tr("设计构建信息无效","Invalid design build information"));
        result.design["compiler"]=author;
        result.summary["compiler"]=author;
    }
    ensure(result.design==design,fcc::tr("独立重放的设计与原结果不一致","Independent replay differs from the original design"));
    if(mode!="static")measure(result,external,progress,Clock::now()+external.timeout);
    naturalReport(result);
    result.report["elapsed_ms"]=elapsed(start);
    return result;
}
Result Compiler::compile(const Plan& plan,const J& settings,const string& mode,const Progress& progress)const{
    checkStop(progress.stop);
    J ir=fcc::apply(plan.source,settings);
    validateMode(ir,mode,external);
    auto profile=ir.at("planet")==plan.source.at("planet")
        ?catalog.resolve(ir,plan.form.at("options"))
        :catalog.resolve(ir,catalog.describe(ir).at("options"));
    auto config=searchSettings(ir);
    if(progress.eventLimit)config["event_limit"]=progress.eventLimit;
    if(progress.autoTrialLimit&&config.contains("budget")){
        int cap=progress.autoTrialLimit;
        ensure(cap>=8,tr("自动试排上限至少为 8","Automatic trial limit must be at least 8"));
        int base=config.at("budget"),reserve=config.value("reserve_trials",0);
        config["auto_trial_limit"]=cap;
        config["limit_applied"]=cap<base+reserve;
        if(cap<base){
            // Leave two complete sample sets on each retained start.
            int starts=min(config.at("islands").get<int>(),cap/(2*config.at("samples").get<int>()));
            config["islands"]=starts;
            config["passes"]=min(config.at("passes").get<int>(),cap/(2*starts));
            config["rounds"]=1;
            config["budget"]=cap;
        }
        config["reserve_trials"]=min(reserve,max(0,cap-base));
    }
    if(mode!="static")config["external_review"]=true;
    progress.stage(fcc::tr("联合布局、布线与供电","Optimizing layout, routing and power"));
    auto start=Clock::now();
    auto search=invokePhysical(ir,profile,config,false,&progress);
    double nativeMs=elapsed(start);
    if(search.contains("profile")){
        // The cache key includes the worker configuration. Compare every
        // observation, but do not compare its storage address across runs.
        auto decisions=search.at("trace");
        for(auto& event:decisions)if(event.contains("runtime_sample"))
            event["runtime_sample"].erase("model_key");
        search["profile"]["decision_trace"]=digest(decisions);
        J order=J::array();
        for(auto& candidate:search.at("archive"))order.push_back(digest(candidate.at("placement")));
        search["profile"]["archive_order"]=digest(order);
    }
    auto& frontier=search.at("frontier");
    if(frontier.empty()){
        map<string,int> failures;
        map<string,int> affected;
        map<string,map<string,int>> byReason;
        J lane,exit;
        J mappings=J::object();
        int reversed=0,routed=0,interfaceFailures=0;
        for(auto& e:search.at("trace")){
            if(e.at("phase")=="unsupported"){
                auto id=str(e.at("module"));
                if(e.contains("net"))throw Issue(Outcome::Unsupported,"FLUID_PORT",
                    fcc::localizedFormat("工序 {} 的流体 {} 缺少可映射的接口。","No supported port for fluid {1} in step {0}.",id,str(e.at("net"))),e);
                throw Issue(Outcome::Unsupported,"SOLID_PORTS",
                    fcc::tr("当前无法布置这组物料进出口，工序 ","Unsupported combination of item ports in step ")+id,e);
            }
            if(e.at("phase")=="infeasible"&&e.value("reason","")=="quota control"){
                auto d=e.at("capacity");
                d["attempts"]=search.at("attempts");
                auto reason=!d.at("completion").get<bool>()?
                    fcc::tr("未采集到完工信号","No measured completion signal"):
                    d.at("constant_wire")==0?
                    fcc::tr("缺少可接线的标准常量运算器","No usable standard constant combinator with a circuit connection"):
                    d.at("wire")==0?
                    fcc::tr("缺少可接线的机器或运算器","No circuit connection on the machine or required combinator"):
                    fcc::localizedFormat("接线距离 {:.5g} 格，至少需要 {:.5g} 格","Wire reach {:.5g} tiles, at least {:.5g} required",
                        d.at("wire").get<double>(),d.at("minimum_wire").get<double>());
                throw Issue(Outcome::Infeasible,"QUOTA_CONTROL",fcc::localizedFormat(
                    "工序 {} 的 {} 无法按配额限产。{}","Step {} cannot regulate {} by quota. {}",
                    str(d.at("module")),str(d.at("machine")),reason),d);
            }
            if(e.at("phase")=="infeasible"&&e.value("reason","")=="transfer capacity"){
                auto d=e.at("capacity");
                d["attempts"]=search.at("attempts");
                d["failure_scope"]="physical_bound";
                string message=fcc::localizedFormat(
                    "{} 的 {} 台 {} 共需进料 {:.6g} 件/秒、出料 {:.6g} 件/秒。按所选机械臂的取放上限，至少需要 {:.0f} 个周边位置，实际只有 {} 个。",
                    "{} across {} × {} needs {:.6g}/s in and {:.6g}/s out. The selected inserters require at least {:.0f} perimeter positions, but only {} are available.",
                    str(d.at("recipe")),d.at("count").get<int>(),str(d.at("machine")),
                    d.at("input_rate").get<double>(),d.at("output_rate").get<double>(),
                    d.at("required_positions").get<double>(),d.at("available_positions").get<int>());
                if(d.at("input_only")==true)message+=fcc::tr("仅进料就超出了周边取放能力，自动出料无法消除这个缺口。"," Input alone exceeds the available positions even with automatic discharge.");
                else if(d.at("automatic_discharge")==true)message+=fcc::tr("自动出料箱的取出能力也不足。"," The automatic discharge bin also lacks pickup capacity.");
                throw Issue(Outcome::Infeasible,"TRANSFER_CAPACITY",move(message),move(d));
            }
            if(e.value("reason","")=="machine footprint")throw Issue(Outcome::Infeasible,"AREA_LIMIT",fcc::tr("仅生产机器的占地已超过面积上限","Production machines alone exceed the area limit"),
                {{"machine_area",e.at("machine_area")},{"limit",e.at("limit")}});
            if(e.contains("error"))++failures[str(e.at("error"))];
            if(e.contains("request")&&e.value("stage","")=="mapping"&&
               (e.value("constraint","")=="interface"||e.value("constraint","")=="capacity"))++interfaceFailures;
            if(e.contains("row")&&e.value("stage","")=="mapping"){
                auto row=e.at("row");
                auto& module=mappings[str(row.at("module"))];
                row.erase("module");
                row["error"]=e.at("error");
                row["constraint"]=e.value("constraint","other");
                row["request"]=e.at("request");
                if(!e.value("net","").empty())row["net"]=e.at("net");
                // One example per distinct failure and local decision.
                auto key=J::array({row.at("error"),row.value("faces",""),row.value("transfer",""),
                                  row.value("sockets",J{})}).dump();
                if(!module.contains(key))module[key]=move(row);
            }
            if(e.contains("exit_conflict")&&(exit.is_null()||(!exit.at("queued").get<bool>()&&
               e.at("exit_conflict").at("queued").get<bool>()))){
                exit=e.at("exit_conflict");
                for(auto k:{"island","generation","version"})exit[k]=e.at(k);
                for(auto k:{"equipment","line_counts"})if(e.contains(k))exit[k]=e.at(k);
            }
            if(e.contains("repair_of")){
                ++reversed;
                if(!exit.is_null()&&exit.at("version")==e.at("repair_of")&&exit.at("island")==e.at("island")&&
                   exit.at("generation")==e.at("generation")&&exit.value("equipment",J{})==e.value("equipment",J{})&&
                   exit.value("line_counts",J{})==e.value("line_counts",J{}))
                    exit["outcome"]=e.value("error",e.value("phase",""));
            }
            if(e.contains("request")&&(e.contains("routed")||e.contains("routing_rounds")))++routed;
            if(!e.value("net","").empty()){
                auto key=str(e.at("net"));
                ++affected[key];
                if(e.contains("error"))++byReason[str(e.at("error"))][key];
            }
            if(e.value("error","")=="catalyst lane capacity"&&
               (lane.is_null()||e.at("required_rate")>lane.at("required_rate")))
                lane={{"material",e.at("net")},{"required_rate",e.at("required_rate")},{"available_rate",e.at("available_rate")}};
        }
        J shortage;
        for(auto& e:search.at("trace"))if(e.contains("required_rate")&&e.value("error","").starts_with("fresh science")&&
           (shortage.is_null()||e.at("required_rate")<shortage.at("required_rate")))shortage=e;
        if(!shortage.is_null())throw Issue(Outcome::SearchExhausted,"FRESH_SCIENCE_CAPACITY",fcc::localizedFormat(
            "保持研究目标需 {} 至少 {:.6g} 件/秒，{}仅 {:.6g} 件/秒。","To maintain the research target, {} must reach {:.6g}/s. The {} is only {:.6g}/s.",str(shortage.at("net")),
            shortage.at("required_rate").get<double>(),shortage.at("error")=="fresh science input limit"?fcc::tr("指定上限","specified limit"):
            shortage.at("error")=="fresh science production deficit"?fcc::tr("已分配的厂内供给","allocated internal supply"):fcc::tr("当前物流能力","current transport capacity"),
            shortage.at("available_rate").get<double>()),shortage);
        auto most=max_element(failures.begin(),failures.end(),[](auto& a,auto& b){return a.second<b.second;});
        string cause=most==failures.end()?"":most->first;
        string location;
        if(auto it=byReason.find(cause);it!=byReason.end()){
            location=ranges::max_element(it->second,{},[](auto& v){return v.second;})->first;
            for(auto& row:ir.at("modules"))if(str(row.at("id"))==location){
                location=str(row.at("recipe"));break;
            }
        }
        J details={{"failures",failures},{"affected",affected},{"by_reason",byReason},{"search",config}};
        for(auto& [id,choices]:mappings.items())for(auto& row:choices)
            details["mapping_failures"][id].push_back(move(row));
        for(auto key:{"rejected_mappings","skipped_mappings","diagnostics","routes","route_expansions","logical_route_expansions","route_splits",
                      "route_hits","route_lookups","route_cut_checks","route_cut_expansions","detail_us","allocation"})
            if(search.at("profile").contains(key))details[key]=search.at("profile").at(key);
        for(auto k:{"attempts","feasible_seen","unique_layouts","equipment_limited"})details[k]=search.at(k);
        string remaining=search.at("equipment_limited").get<bool>()?fcc::tr("搜索预算内还有未试排的设备或机数组合。","Some equipment or machine counts were not tried within the search budget."):"";
        if(!lane.is_null()){
            details.update(lane);
            throw Issue(Outcome::SearchExhausted,"CATALYST_LANE_CAPACITY",fcc::localizedFormat("已试排的方案中，催化剂 {} 回流需要 {:.9g} 件/秒，超过所选传送带的单侧容量 {:.9g} 件/秒。","In the layouts tried, returning catalyst {} requires {:.9g}/s. One lane of the selected belt can carry {:.9g}/s.",
                str(lane.at("material")),lane.at("required_rate").get<double>(),lane.at("available_rate").get<double>())+remaining,
                move(details));
        }
        if(cause=="storage bank capacity")cause=fcc::tr("按当前箱容量和堆叠上限，缓冲区无法容纳所需库存","The chosen chests and stack limits cannot hold the required inventory");
        if(cause=="occupied exit")cause=fcc::tr("预留的传送带出口被占用","A reserved belt outlet is occupied");
        if(cause=="routing work limit")cause=fcc::tr("寻路工作量已达到预算，仍有候选未搜完","The routing work budget was reached with candidates still unexplored");
        if(cause=="routing access")cause=fcc::tr("试排时未找到接入物流端点的通道","Routing did not reach a transport endpoint in the layouts tried");
        if(cause=="routing congestion")cause=fcc::tr("物流通道相互阻挡","Transport routes block each other");
        if(cause=="insufficient boundary space")cause=fcc::tr("指定厂界放不下所有独立进出口","The selected edge has too little space for the separate inlets and outlets");
        if(cause=="machine spoil outlet"||cause=="transport spoil outlet")cause=fcc::tr("缺少可达厂区边界的过期产物清理路径","No route to the factory boundary for expired products");
        if(cause=="spoils before research"||cause=="spoils in transit")cause=fcc::tr("在到达用料工位前已过期","Material expires before reaching the consumer");
        if(cause=="spoils during craft")cause=fcc::tr("产物在加工结束前已过期","Product expires before crafting finishes");
        if(cause=="fresh science production deficit")cause=fcc::tr("厂内科技包有效供给不足，无法按原规划维持研究目标","Internal science supply cannot sustain the planned research target");
        if(cause=="unresolved freshness cycle")cause=fcc::tr("无法从已知原料和刷新规则确定回流物料的新鲜度","Cannot determine freshness in the loop from the known inputs and reset rules");
        if(cause=="face capacity"||cause=="no free transfer columns")
            cause=fcc::tr("已试排的机器接口没有排下所需的机械臂","The tested interface arrangements did not fit all required inserters");
        if(cause=="shared feed requires signals")cause=fcc::tr("无信号模式下未找到可以消除抢料的物理分配","No physical split could resolve competing demand with circuits disabled");
        if(cause=="input limit")cause=fcc::tr("所试设备组合的原料用量超过指定上限","Tested equipment combinations exceeded the specified input limit");
        if(cause=="no feasible terminal pair")cause=fcc::tr("同一条混合带无法在这排机器上同时供应两种原料","One mixed belt cannot supply both ingredients to this row");
        if(cause=="no capacity-feasible supply order")cause=fcc::tr("当前站点及取放方向下，没有满足各段运力的供料顺序","No order meets segment capacities for these stations and tap directions");
        if(cause=="supply order search limit")cause=fcc::tr("供料顺序尚未穷尽，已试顺序未满足各段运力","The tested supply orders exceeded segment capacity. Other orders remain unexplored.");
        if(cause=="supply boundary search limit")cause=fcc::tr("外送分组尚未穷尽，已试分组未满足流量平衡","The tested outlet groups did not balance the flow. Other groups remain unexplored.");
        if(cause=="shared inlet capacity")cause=fcc::tr("当前进料带无法同时承载厂外供给与厂内补料","The input belt cannot carry both external supply and internal replenishment");
        if(cause=="through belt capacity")cause=fcc::tr("本厂补料后没有留下足够的贯通运力","Insufficient through capacity after replenishing this factory");
        if(cause=="inventory belt capacity")cause=fcc::tr("库存回路的总流量超过所选带组的可用容量","Total loop flow exceeds the selected belt group's capacity");
        if(cause=="deposit lane capacity")cause=fcc::tr("回路机械臂向同一侧放料过多，无法在该侧完成输送","Loop inserters overload one lane of the belt");
        if(cause=="quality sorting unavailable")cause=fcc::tr("当前设备和物流条件无法为各品质分别布置出口","The selected equipment and logistics cannot provide separate quality outlets");
        if(cause=="mixed lane capacity")cause=fcc::tr("混合带的单侧带道运力不足","One lane of the mixed belt is overloaded");
        if(cause=="inserter capacity")cause=fcc::tr("当前排布下机械臂的取放速率不足","Inserter throughput is too low in this layout");
        if(cause=="lightning coverage")cause=fcc::tr("未找到可供电且覆盖全部设备的防雷布局","No powered lightning layout covering all installed entities was found");
        if(cause=="heat coverage")cause=fcc::tr("热管无法从边界接到换热器或覆盖所有需防冻的设备","Heat pipes cannot reach all exchangers and freezable entities from the boundary");
        if(cause=="heat connection")cause=fcc::tr("存在未接到外部供热口的热管","Some heat pipes lack an external connection");
        if(cause=="heat capacity")cause=fcc::tr("热管额定功率或温度不足","Insufficient heat pipe rating or temperature");
        if(cause=="heat balance")cause=fcc::tr("换热器热功率与规划不符","Heat exchanger duty differs from the plan");
        if(cause=="reserve signal reach")cause=fcc::tr("库存控制信号超出了电路线的连接距离","Inventory control exceeds circuit wire reach");
        if(cause=="missing pickup control")cause=fcc::tr("分料需要判断运算器，请重新导出含该设备和电路距离的快照","Splitting requires a decider combinator. Export a new snapshot with this device and its wire reach");
        if(cause=="missing completion signal or circuit device")cause=fcc::tr("信号控制需要实测的完工信号、接线距离和匹配的运算器","Control requires a measured completion signal, wire reach and matching combinators");
        if(cause=="no powered clock site")cause=fcc::tr("接线范围内没有可供电的时钟控制器位置","No powered clock site is within circuit wire reach");
        if(cause=="no powered reserve gate site")cause=fcc::tr("接线范围内没有可供电的库存判断器位置","No powered reserve decider site is within circuit wire reach");
        if(cause=="missing reserve gate")cause=fcc::tr("合并库存条件需要可接线的判断运算器","Combining stock conditions requires a decider with measured circuit wire reach");
        if(cause=="ambiguous reserve signal")cause=fcc::tr("当前接线无法独立读取同名流体的库存","This wiring cannot distinguish separate tank readings for the same fluid");
        if(cause=="shared clock credit")cause=fcc::tr("当前接线无法隔离各台机器的完工额度","This wiring cannot isolate each machine's completion credit");
        if(cause=="unsupported delivery pulse rate")cause=fcc::tr("单台机器的目标完工脉冲频率超出时钟范围","The target completion pulse rate exceeds the machine clock range");
        if(cause=="delivery clock resolution")cause=fcc::tr("当前时钟精度无法表示目标完工频率","The target completion rate cannot be represented at the available clock resolution");
        if(cause=="missing circuit reach")cause=fcc::tr("设备快照缺少电路连接距离","Equipment snapshot lacks circuit wire reach");
        if(cause=="pickup signal out of reach")cause=fcc::tr("共用传送带的分料信号超出接线距离","Shared belt control exceeds wire reach");
        if(cause=="no powered pickup counter site")cause=fcc::tr("没有足够的供电空位放置分料运算器","Insufficient powered space for the distribution combinator");
        if(cause=="no shared belt measurement span")cause=fcc::tr("共用传送带缺少能分别读取进料和末端库存的带段","The shared belt lacks separate segments to read incoming and end inventory");
        if(cause=="pickup also serves another material")cause=fcc::tr("分料机械臂还需为另一种物料取货","The distribution inserter also needs to pick up another material");
        if(cause=="unrepresentable pickup share")cause=fcc::tr("分料比例超出电路的整数范围","The split ratio exceeds circuit integer limits");
        if(cause=="pipe access")cause=fcc::tr("管道无法连接所有流体接口","Pipes cannot connect all required fluid ports");
        if(cause=="no filtered inserter")cause=fcc::tr("分拣需要支持筛选且臂长合适的机械臂","Sorting needs an inserter with filters and suitable reach");
        if(cause=="insufficient surplus space")cause=fcc::tr("指定角落没有足够的空间放置副产物出口","Insufficient space for byproduct outlets in the selected corner");
        if(cause=="beacon coverage")cause=fcc::tr("无法在保留取放口和物流通道的同时满足每台机器的插件塔数量","Cannot fit the required beacons per machine while preserving inserter access and transport routes");
        if(cause=="beacon interference")cause=fcc::tr("相邻机列或拼接副本的插件塔会额外影响机器","Beacons on adjacent rows or repeated copies would affect extra machines");
        if(cause=="body area")cause=fcc::tr("工厂主体超过面积上限","The main factory exceeds the area limit");
        if(!location.empty())cause+=fcc::tr("（"," (")+location+fcc::tr("）",")");
        if(!exit.is_null()){
            if(!exit.contains("outcome"))exit["outcome"]=exit.at("queued").get<bool>()?"not tried":"not queued";
            details["exit_conflict"]=move(exit);
            details["reversal_attempts"]=reversed;
            details["routing_attempts"]=routed;
        }
        // No paths requested is not by itself evidence of a mapping failure.
        // Only a uniform set of failed interface attempts supports this diagnosis.
        bool interfaceOnly=interfaceFailures>0&&interfaceFailures==search.at("attempts").get<int>()&&
                           !routed&&!details.value("routes",0LL);
        details["failure_scope"]=interfaceOnly?"interface_candidates":"search_budget";
        details["interface_failures"]=interfaceFailures;
        details["routing_attempts"]=routed;
        auto status=interfaceOnly?
            fcc::tr("本次试排均停在机器接口分配，尚未进入布线，不能据此判定物理无解",
                    "All trials stopped at machine interface assignment before routing. Physical infeasibility is unproven"):
            fcc::tr("预算内未找到完整布局","No complete layout found within budget");
        throw Issue(Outcome::SearchExhausted,"NO_LAYOUT",status+(cause.empty()?string{}:fcc::tr("。最常见的阻碍是",". Most frequent obstacle: ")+cause)+fcc::tr("。",". ")+remaining,move(details));
    }
    auto phase=Clock::now();
    J attempts=J::array(),points=J::array();
    for(auto& row:frontier){
        points.push_back({{"width",row.at("width")},{"height",row.at("height")},
                          {"area",row.at("area")},{"bill",row.at("bill")},
                          {"variable_us",row.at("variable_us")},{"towers",row.value("tower_count",0)},
                          {"body_area",row.at("body_area")},{"body_span",row.at("body_span")},{"shape_loss",row.at("shape_loss")}});
        if(row.contains("machine_count"))points.back()["machines"]=row.at("machine_count");
        if(row.at("topology").contains("holding_items"))points.back()["holding_items"]=economy::holding(row);
        if(row.at("topology").contains("outage_fraction"))points.back()["exposure_fraction"]=economy::exposure(row);
    }
    if(progress.reviewing)progress.reviewing();
    progress.stage(fcc::tr("整厂静态复核","Verifying the whole factory"));
    assessment::timing::Observations contacts{progress.stop,{search.at("allocation").at("budget").get<size_t>(),standardSearchTrials}};
    if(progress.eventLimit>0)contacts.work.limit=min(contacts.work.limit,size_t(progress.eventLimit));
    contacts.parallel=config.at("workers").get<int>()>1;
    double rebuildMs=0;
    int rebuilds=0;
    auto rebuild=[&](const J& row,double upper=1.){
        const auto& placement=row.at("placement");
        contacts.upper=upper;
        auto before=Clock::now();
        auto replay=invokePhysical(ir,profile,placement,true,&progress,&contacts);
        rebuildMs+=elapsed(before);
        ++rebuilds;
        for(auto k:{"area","bill","variable_us","unpriced_key","purchases","sizing","width","height","body_area","body_span","body_origin","occupied","material_span","topology"})
            ensure(replay.at("metrics").at(k)==row.at(k),fcc::tr("重放与入选方案不一致","Replay differs from the selected candidate"));
        if(row.contains("economics"))ensure(row.at("economics")==replay.at("metrics").at("economics"),
            fcc::tr("重放经济评价不一致","Economic estimate changed on replay"));
        if(row.contains("layout"))ensure(row.at("layout")==replay.at("layout"),fcc::tr("重放实体或物流分配不符","Replayed entities or material allocations differ"));
        return materialize(ir,profile,placement,replay);
    };
    // Rejected layouts must not define an unattainable ideal for the next
    // FB attempt. The physical search selects the admissible class once.
    vector<const J*> candidates;
    for(auto& row:search.at("archive"))if(row.value("eligible",false))candidates.push_back(&row);
    Result result;
    auto deadline=Clock::time_point::max();
    set<string> seen;
    ensure(!candidates.empty(),fcc::tr("候选集与前沿不一致","Candidate set does not match the Pareto frontier"));
    RuntimeBook book;
    for(auto& event:search.at("trace"))if(event.contains("runtime_sample")){
        auto& q=event.at("runtime_sample");
        book.samples[str(q.at("model_key"))]=q;
    }
    while(!candidates.empty()){
        checkStop(progress.stop);
        vector<economy::Candidate> options;
        for(auto row:candidates)options.push_back(economy::Candidate::installed(*row));
        vector<size_t> admissible;
        auto choice=economy::select(options,&admissible);
        // The reference class is the full eligible archive before any
        // external rejection. Verify both the membership and the axes.
        if(seen.empty()){
            ensure(choice.frontier.size()==frontier.size(),fcc::tr("前沿数量不符","Frontier size mismatch"));
            for(size_t i=0;i<frontier.size();++i){
                auto id=choice.frontier[i];
                auto& b=options[id];
                ensure(frontier.at(i).at("placement")==candidates[id]->at("placement"),
                       fcc::tr("前沿布局不符","Frontier placement mismatch"));
                for(size_t j=0;j<i;++j){
                    auto& a=options[choice.frontier[j]];
                    ensure(a.body<=b.body&&!a.atMost(b)&&!b.atMost(a),
                           fcc::tr("候选方案的多目标前沿无效","Invalid Pareto frontier for the installed layouts"));
                }
            }
        }
        size_t chosen=choice.winner;
        const auto& winner=*candidates[chosen];
        auto match=ranges::find_if(frontier,[&](auto& row){return row.at("placement")==winner.at("placement");});
        ensure(!seen.empty()||match!=frontier.end(),fcc::tr("综合推荐未进入可行前沿","The recommended layout is missing from the feasible frontier"));
        contacts.prioritizeNominal=seen.empty()&&config.at("feedback")==true&&
            options[chosen].run.horizon>0&&admissible.size()>1;
        auto next=rebuild(chosen==choice.winner&&match!=frontier.end()?*match:*candidates[chosen]);
        contacts.prioritizeNominal=false;
        if(seen.contains(str(next.summary.at("sig")))){
            candidates.erase(candidates.begin()+chosen);
            continue;
        }
        if(seen.empty()&&config.at("feedback")==true)
            chooseRefill(next,*candidates[chosen],book,progress,rebuild);
        book.screen(next,progress);
        if(seen.empty()&&!next.summary.contains("simulation")&&config.at("feedback")==true){
            compareDelivery(next,chosen,candidates,admissible,options,choice.balance,contacts,rebuild);
            if(next.summary.contains("delivery_selection"))for(auto& e:search.at("trace")){
                auto& selection=next.summary["delivery_selection"];
                if(e.contains("runtime_feedback"))selection["feedback"]=e.at("runtime_feedback");
                if(e.value("request","")=="reroute from simulation")selection["reroute"]=e.at("phase");
            }
        }
        if(seen.empty()&&next.summary.contains("simulation")){
            progress.stage(fcc::tr("比较候选布局的启动和库存风险","Comparing startup and inventory risks across layouts"));
            compareRuntime(next,chosen,search,candidates,admissible,options,choice,book,config.at("feedback"),progress,rebuild);
        }
        auto& selected=*candidates[chosen];
        candidates.erase(candidates.begin()+chosen);
        seen.insert(str(next.summary.at("sig")));
        result=move(next);
        if(selected.contains("shape_band"))search["shape"]["band"]=selected.at("shape_band");
        auto& selection=result.summary["selection"]=choice.balance.report(options[chosen]);
        selection["service_evidence"]="static";
        auto& chosenRun=options[chosen].run;
        if(selected.contains("economics"))selection["economics"]=selected.at("economics");
        optional<double> measured;
        if(result.summary.contains("simulation")){
            double horizon=result.layout.at("ir").value("production_horizon",3600.);
            selection["production_horizon"]=horizon;
            measured=economy::measuredLoss(result.summary.at("simulation"),horizon);
            selection["service_evidence"]=measured?"simulation":"static_incomplete_observation";
        }else if(result.summary.contains("delivery_selection")&&result.summary.at("delivery_selection").contains("production_loss_fraction")){
            measured=result.summary.at("delivery_selection").at("production_loss_fraction");
            selection["service_evidence"]="delivery_timing";
        }
        if(measured){
            selection["production_loss_fraction"]=*measured;
            if(chosenRun.horizon){
                selection["effective_seconds"]=chosenRun.horizon*(1-*measured);
                selection.erase("work_per_effective_second");
                if(*measured<1&&chosenRun.investment())selection["work_per_effective_second"]=chosenRun.unit(*measured);
            }else{
                selection["static_max_loss"]=selection.at("max_loss");
                selection["max_loss"]=get<0>(choice.balance.observed(options[chosen],options[choice.winner],*measured));
            }
        }
        if(mode=="static")break;
        if(deadline==Clock::time_point::max())deadline=Clock::now()+external.timeout;
        measure(result,external,progress,deadline);
        attempts.push_back(result.report.at("attempts").back());
        if(result.report.at("passed")==true)break;
    }
    if(mode!="static")result.report["attempts"]=move(attempts);
    naturalReport(result);
    result.design["compiler"]=result.summary.at("compiler");
    result.report["elapsed_ms"]=elapsed(phase);
    result.frontier=move(points);
    result.profile=search.at("profile");
    result.profile["candidate_rebuild_ms"]=rebuildMs;
    result.profile["candidate_rebuilds"]=rebuilds;
    if(!book.history.empty())result.profile["runtime_audit"]=move(book.history);
    if(contacts.runs){
        result.profile["contact_work"]={{"events",contacts.work.used},{"executed_events",contacts.executed},{"budget",contacts.work.limit},
            {"runs",contacts.runs},{"hits",contacts.hits},{"ms",contacts.milliseconds},
            {"component_lookups",contacts.components.lookups},{"component_hits",contacts.components.hits},
            {"dispatch",contacts.components.stats.report()},{"component_events_reused",contacts.components.saved}};
        result.summary["profile"]["contact_work"]=result.profile.at("contact_work");
    }
    result.profile.update(J{{"native_ms",nativeMs},{"total_ms",elapsed(start)},{"valid",search.at("valid")},
                            {"partitions",search.at("partitions")},{"structures",search.at("structures")},
                            {"config",config},{"shape",search.at("shape")}});
    result.summary["shape"]=search.at("shape");
    result.summary["frontier"]=result.frontier;
    for(auto key:{"total_ms","valid","partitions","structures","attempts","feasible_seen","unique_layouts",
                   "paired_attempts","paired_valid","local_variants","branches","equipment_limited","allocation","config",
                   "equivalent_buffers_skipped","placement_us","detail_us","review_us","route_hits","routes",
                   "route_expansions","logical_route_expansions","route_splits","route_cut_checks","route_cut_expansions","route_lookups",
                   "diagnostics","pipes_us","guide_us","equipment_us","power_us"})
        result.summary["profile"][key]=result.profile.at(key);
    for(auto& [key,value]:result.profile.items())
        if(key.starts_with("port_")||key.starts_with("joint_")||key=="tree_resumed")
            result.summary["profile"][key]=value;
    result.summary["profile"]["limit"]=ir.at("limit");
    return result;
}
}
