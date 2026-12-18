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
    pair<int,int> previous{INT_MAX,INT_MAX};
    J rounds=J::array();
    string reason;
    explicit Allocation(const Settings& c):cfg(c),limits(c.islands,c.passes),
        reason(c.budget?fcc::tr("按规模、分组自由度和约束分配首轮","Allocated the first round by scale, grouping options and constraints"):fcc::tr("按指定参数分配","Using the specified search parameters")){}
    void observe(int gen,const vector<Batch>& history,vector<FitWorkspace>& cache,Duration elapsed){
        int quota=accumulate(limits.begin(),limits.end(),0);
        if(!quota)return;
        int jobs=int(cache.size()),valid=0,attempts=0,closed=0;
        vector<int> near(cfg.islands),routed(cfg.islands);
        vector<pair<int,int>> best(cfg.islands,{INT_MAX,INT_MAX});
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
            if(cache[i].front.empty())continue;
            auto& result=recommend(cache[i].front,cfg);
            best[island]=min(best[island],pair{result.score.bodyArea,result.score.bill});
        }
        spent+=attempts;
        closed=int(ranges::count_if(best,[](auto v){return v.first<INT_MAX;}));
        auto winner=ranges::min_element(best);
        bool improved=*winner<previous;
        previous=min(previous,*winner);
        auto& row=rounds.emplace_back(J{{"round",gen+1},{"limits",limits},{"attempts",attempts},
            {"verified",valid},{"failures",failures},{"reason",reason},{"elapsed_ms",micros(elapsed)/1000.}});
        if(closed){row["best_area"]=winner->first;row["best_bill"]=winner->second;}
        if(!cfg.budget||gen==cfg.rounds)return;
        int available=cfg.budget-spent-paired;
        int cap=available/(cfg.rounds-gen);
        fill(limits.begin(),limits.end(),0);
        bool same=closed==cfg.islands&&ranges::all_of(best,[&](auto v){return v==*winner;});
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
        }else if(improved&&closed){
            priority=int(winner-best.begin());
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
