#pragma once
#include <fcc/language.hpp>

namespace physical {
int trials(const Batch& b){
    return int(ranges::count_if(b.events,[](auto& e){return e.contains("request")&&e.at("phase")!="validated";}));
}

// Account once for every attempt, even if it was screened out. Time is a
// measurement only. Branch choices depend on deterministic physical evidence.
struct Allocation {
    const Settings& cfg;
    vector<int> limits;
    int spent=0,paired=0;
    const Solution* previous=nullptr;
    J rounds=J::array();
    string reason;
    explicit Allocation(const Settings& c):cfg(c),limits(c.islands,c.passes),
        reason(c.budget?fcc::tr("按规模、分组自由度和约束分配首轮","Allocated the first round by scale, grouping options and constraints"):fcc::tr("按指定参数分配","Using the specified search parameters")){}
    void observe(int gen,const vector<Batch>& history,const vector<Batch>& pairedRows,
                 vector<FitWorkspace>& cache,Duration elapsed){
        int quota=accumulate(limits.begin(),limits.end(),0);
        if(!quota)return;
        int jobs=int(cache.size()),valid=0,attempts=0,closed=0;
        vector<int> near(cfg.islands),routed(cfg.islands);
        using Loss=decltype(fcc::economy::Balance{}.rank(1,{}));
        const Loss worst{numeric_limits<double>::infinity(),numeric_limits<double>::infinity(),INT_MAX};
        vector<Loss> best(cfg.islands,worst);
        map<string,int> failures;
        for(int i=0;i<jobs;++i){
            auto& b=history[gen*jobs+i];
            int island=i%cfg.islands;
            attempts+=trials(b);valid+=int(b.reviewed.size());
            if(cache[i].unfinished)++near[island];
            for(auto& e:b.events)if(e.contains("error")){
                ++failures[e.at("error").get<string>()];
                if(e.contains("routed")||e.contains("routing_rounds"))++routed[island];
            }
        }
        spent+=attempts;
        auto& row=rounds.emplace_back(J{{"round",gen+1},{"limits",limits},{"attempts",attempts},
            {"verified",valid},{"failures",failures},{"reason",reason},{"elapsed_ms",micros(elapsed)/1000.}});
        Finalists pool;
        vector<pair<int,const Solution*>> points;
        auto include=[&](const Batch& batch,int island){
            for(auto& s:batch.closed){
                pool.add(cfg,s,points.size());
                points.emplace_back(island,&s);
            }
        };
        for(int g=0;g<=gen;++g)for(int i=0;i<jobs;++i)include(history[g*jobs+i],i%cfg.islands);
        for(auto& b:pairedRows)include(b,-1);
        int winner=-1;
        bool improved=false,same=false;
        if(!pool.options.empty()){
            auto selection=fcc::economy::select(pool.options);
            auto [island,chosen]=points[pool.ids[selection.winner]];
            auto loss=[&](const Solution& s){return selection.balance.rank(s.value.bodyArea,s.value.effort,cfg.shapeLoss(s.metrics));};
            // A new ideal can move every relative score. Reprice the
            // preceding winner against this round's identical reference.
            improved=!previous||pool.preference<cfg.preference(previous->metrics)||loss(*chosen)<loss(*previous);
            previous=chosen;
            winner=island;
            for(auto id:pool.ids){
                auto [owner,s]=points[id];
                if(owner>=0)best[owner]=min(best[owner],loss(*s));
            }
            closed=int(ranges::count_if(best,[&](auto& v){return v!=worst;}));
            same=ranges::all_of(best,[&](auto& v){return v==loss(*chosen);});
            row["best_area"]=chosen->value.bodyArea;
            row["best_bill"]=chosen->value.bill;
            row["best_variable_us"]=selection.balance.priced()?J(chosen->value.effort.us):J(nullptr);
        }
        if(!cfg.budget||gen==cfg.rounds)return;
        int available=cfg.budget-spent-paired;
        int cap=available/(cfg.rounds-gen);
        fill(limits.begin(),limits.end(),0);
        bool easy=valid*2>=attempts&&!ranges::any_of(near,[](int n){return n>0;});
        if(!available||(cfg.feedback&&same&&easy&&gen>0&&!improved)){
            row["stop"]=available?fcc::tr("多个起点收敛且本轮无改善","Several starts converged with no improvement this round"):fcc::tr("预算用尽","Budget exhausted");
            return;
        }
        for(int i=0;i<cfg.islands;++i)limits[i]=cap/cfg.islands+int(i<cap%cfg.islands);
        reason=fcc::tr("继续检验分组与布线","Continue testing groups and routes");
        if(!cfg.feedback)return;
        int priority=-1;
        if(ranges::max(near)>0){
            priority=int(ranges::max_element(near)-near.begin());
            reason=fcc::tr("优先补足已通过部分复核的分支样本","Prioritize samples for branches that passed some checks");
        }else if(!closed&&ranges::max(routed)>0){
            priority=int(ranges::max_element(routed)-routed.begin());
            reason=fcc::tr("加深已接近布通的起点","Deepen the search around nearly routed layouts");
        }else if(closed>1&&!same){
            int other=int(ranges::max_element(best)-best.begin());
            for(int i=other;i<jobs;i+=cfg.islands)cache[i].restart=true;
            reason=fcc::tr("起点结果有差异，保留优胜布局并从新分组探索","Starts produced different results. Keep the best layout and explore new groups");
        }else if(!closed&&!failures.empty()){
            reason=fcc::tr("本轮没有通过的布局，重新选择分组和朝向","No layout passed this round. Try new groups and orientations");
        }else if(improved&&winner>=0){
            priority=winner;
            reason=fcc::tr("优先细化本轮有改善的布局","Refine layouts that improved this round");
        }
        // Keep a complete independent sample set on every other island.
        if(priority>=0)for(int i=0;i<cfg.islands;++i)if(i!=priority){
            int extra=max(0,limits[i]/2-cfg.samples);
            limits[i]-=extra;limits[priority]+=extra;
        }
    }
    J report()const{
        return {{"budget",cfg.budget?cfg.budget:cfg.passes*cfg.islands*(cfg.rounds+1)},
                {"paired_in_budget",bool(cfg.budget)},{"rounds",rounds}};
    }
};
}
