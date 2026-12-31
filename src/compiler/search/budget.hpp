#pragma once
#include <fcc/language.hpp>

namespace physical {
int trials(const Batch& b){
    return int(ranges::count_if(b.events,[](auto& e){return e.contains("request")&&e.at("phase")!="validated";}));
}

// Preserve the parent, a complete sample set and one new move. Share only
// discretionary trials between starts that made measurable progress.
// Fast mapping failures must not win by doing no pathfinding.
void balanceRoutes(vector<int>& limits,const vector<long long>& expanded,
                   const vector<int>& progress,const vector<int>& minimum){
    vector<double> weight(limits.size());
    vector<int> extra(limits.size());
    int pool=0;
    for(size_t i=0;i<limits.size();++i){
        if(!expanded[i]||!progress[i]||limits[i]<=minimum[i])continue;
        int spare=limits[i]-minimum[i];
        weight[i]=double(spare)*progress[i]/expanded[i];
        limits[i]-=spare;pool+=spare;
    }
    // Highest averages in stable island order. Equal observed efficiencies
    // recover the input allocation exactly, with no extra trials.
    while(pool-->0){
        size_t pick=0;
        for(size_t i=1;i<limits.size();++i)
            if(weight[i]*(extra[pick]+1)>weight[pick]*(extra[i]+1))pick=i;
        ++extra[pick];
    }
    for(size_t i=0;i<limits.size();++i)limits[i]+=extra[i];
}

// Account once for every attempt, even if it was screened out. Time is a
// measurement only. Branch choices depend on deterministic physical evidence.
struct Allocation {
    const Settings& cfg;
    vector<int> limits;
    vector<string> modes;
    set<size_t> observed;
    int spent=0,paired=0,granted=0;
    const Solution* previous=nullptr;
    J rounds=J::array();
    string reason;
    explicit Allocation(const Settings& c):cfg(c),limits(c.islands,c.passes),modes(c.islands,c.budget?"start":"manual"),
        reason(c.budget?fcc::tr("按规模、分组自由度和约束分配首轮","Allocated the first round by scale, grouping options and constraints"):fcc::tr("按指定参数分配","Using the specified search parameters")){}
    void observe(int gen,const vector<Batch>& history,const vector<Batch>& pairedRows,
                 vector<FitWorkspace>& cache,Duration elapsed){
        int quota=accumulate(limits.begin(),limits.end(),0);
        if(!quota)return;
        int jobs=int(cache.size()),valid=0,attempts=0;
        vector<int> near(cfg.islands),routed(cfg.islands),refining(cfg.islands);
        vector<long long> expanded(cfg.islands),logical(cfg.islands);
        vector<int> reviewed(cfg.islands),fresh(cfg.islands),front(cfg.islands);
        vector<int> opening(cfg.islands);
        vector<set<size_t>> discoveries(cfg.islands);
        set<size_t> found;
        using Loss=pair<fcc::economy::Rank,decltype(fcc::economy::Candidate{}.tieBreak())>;
        const Loss worst{{numeric_limits<double>::infinity(),numeric_limits<double>::infinity(),INT_MAX,0.},{}};
        vector<Loss> best(cfg.islands,worst),prior=best,now=best;
        map<string,int> failures;
        for(int i=0;i<jobs;++i){
            auto& b=history[gen*jobs+i];
            int island=i%cfg.islands;
            attempts+=trials(b);valid+=int(b.reviewed.size());
            expanded[island]+=b.expanded;
            logical[island]+=b.logical;
            reviewed[island]+=int(b.reviewed.size());
            // Use the preceding round as a common reference for all workers.
            for(size_t id:b.reviewed)if(!observed.contains(id)){
                discoveries[island].insert(id);
                found.insert(id);
            }
            // Measure the work to open a second grouping. A fresh start
            // needs room to reach that decision and sample the new layout.
            for(auto& e:b.events)if(e.value("reason","")=="new mapping"){
                opening[island]+=e.at("version").get<int>();
                break;
            }
            if(!cache[i].unfinished.empty())++near[island];
            if(b.refining)++refining[island];
            for(auto& e:b.events)if(e.contains("error")){
                ++failures[e.at("error").get<string>()];
                // A layout can still be repaired, but a certificate for
                // this binding is not progress toward routing that binding.
                if(e.value("proof_scope","none")!="none")continue;
                int left=e.value("excess",-1);
                if(left==0||(left>0&&left<=Congestion::repairable&&left<e.value("initial_excess",-1)))
                    ++routed[island];
            }
        }
        for(int i=0;i<cfg.islands;++i)fresh[i]=int(discoveries[i].size());
        observed.insert(found.begin(),found.end());
        spent+=attempts;
        auto& row=rounds.emplace_back(J{{"round",gen+1},{"limits",limits},{"attempts",attempts},
            {"verified",valid},{"new_layouts",found.size()},{"new_by_island",fresh},{"modes",modes},
            {"failures",failures},{"reason",reason},{"elapsed_ms",micros(elapsed)/1000.},
            {"route_expansions",expanded},{"logical_route_expansions",logical},{"verified_by_island",reviewed},{"near_routes_by_island",routed},
            {"refining_by_island",refining}});
        if(!gen){
            long long separate=0;
            for(auto& b:pairedRows)separate+=b.expanded;
            row["paired_route_expansions"]=separate;
        }
        Finalists pool;
        vector<pair<int,const Solution*>> points;
        auto include=[&](const Batch& batch,int island){
            for(auto& s:batch.closed){
                pool.add(cfg,s,points.size());
                points.emplace_back(island,&s);
            }
        };
        for(int g=0;g<gen;++g)for(int i=0;i<jobs;++i)include(history[g*jobs+i],i%cfg.islands);
        auto first=points.size();
        for(int i=0;i<jobs;++i)include(history[gen*jobs+i],i%cfg.islands);
        for(auto& b:pairedRows)include(b,-1);
        int winner=-1;
        bool improved=false,same=false;
        if(!pool.options.empty()){
            auto selection=fcc::economy::select(pool.options);
            auto [island,chosen]=points[pool.ids[selection.winner]];
            auto loss=[&](const Solution& s){
                auto candidate=cfg.candidate(s.value,s.metrics);
                return Loss{selection.balance.rank(candidate),candidate.tieBreak()};
            };
            // A new ideal can move every relative score. Reprice the
            // preceding winner against this round's identical reference.
            improved=!previous||pool.preference<cfg.preference(previous->metrics)||loss(*chosen)<loss(*previous);
            previous=chosen;
            winner=island;
            for(auto id:pool.ids){
                auto [owner,s]=points[id];
                if(owner<0)continue;
                auto& current=(id<first?prior:now)[owner];
                current=min(current,loss(*s));
                best[owner]=min(best[owner],current);
            }
            for(auto rank:selection.frontier){
                auto id=pool.ids[rank];
                int owner=points[id].first;
                if(id>=first&&owner>=0)++front[owner];
            }
            row["frontier_by_island"]=front;
            same=ranges::all_of(best,[&](auto& v){return v==loss(*chosen);});
            row["best_area"]=chosen->value.bodyArea;
            row["best_bill"]=chosen->value.bill;
            row["best_variable_us"]=chosen->value.effort.unknown.empty()&&chosen->value.effort.us?J(chosen->value.effort.us):J(nullptr);
        }
        if(gen==cfg.rounds)return;
        if(!cfg.budget){fill(limits.begin(),limits.end(),cfg.passes);return;}
        // Size only reserves work. The first real round determines how
        // many islands still have a productive frontier. Time and worker
        // completion order never enter this decision.
        if(!gen&&cfg.reserveTrials>0){
            int productive=0;
            for(int i=0;i<cfg.islands;++i){
                bool progress=near[i]||routed[i]||refining[i]||
                              (fresh[i]&&(!same||valid<attempts));
                if(progress)++productive;
            }
            granted=cfg.reserveTrials*productive/cfg.islands;
            row["productive_starts"]=productive;
            row["extra_trials"]=granted;
        }
        int available=budget()-spent-paired;
        int cap=available/(cfg.rounds-gen);
        fill(limits.begin(),limits.end(),0);
        bool easy=attempts>0&&valid*2>=attempts&&ranges::max(near)==0&&ranges::max(refining)==0;
        if(!available||(cfg.feedback&&same&&easy&&gen>0&&!improved)){
            row["stop"]=available?fcc::tr("多个起点收敛且本轮无改善","Several starts converged with no improvement this round"):fcc::tr("预算用尽","Budget exhausted");
            return;
        }
        for(int i=0;i<cfg.islands;++i)limits[i]=cap/cfg.islands+int(i<cap%cfg.islands);
        reason=fcc::tr("继续检验分组与布线","Continue testing groups and routes");
        if(!cfg.feedback){fill(modes.begin(),modes.end(),"balance");return;}
        // Give every island enough budget for a parent, independent
        // samples and a new move. Only the remainder may change hands.
        // A repeat can close a sample set, but buys no extra depth.
        vector<int> progress(cfg.islands);
        int deepen=0,broaden=0;
        for(int i=0;i<cfg.islands;++i){
            bool promising=winner==i||front[i]||(prior[i]!=worst&&now[i]<prior[i]);
            bool resume=near[i]&&fresh[i];
            bool repair=!reviewed[i]&&routed[i];
            bool follow=resume||repair||(promising&&fresh[i]&&(refining[i]||improved));
            bool restart=!follow&&winner!=i&&(!fresh[i]||!front[i]||same);
            modes[i]=resume?"resume":repair?"repair":follow?"refine":restart?"explore":"balance";
            deepen+=int(follow);broaden+=int(restart);
            // The first round's new results, and subsequent *new* results,
            // are compared at the same deterministic routing cost.
            progress[i]=repair?routed[i]:fresh[i];
            for(int j=i;j<jobs;j+=cfg.islands){
                auto& w=cache[j];
                w.deepen=follow;
                if(restart&&w.unfinished.empty())w.restart=true;
                if(resume&&!w.unfinished.empty())w.restart=true;
            }
        }
        if(deepen&&broaden)
            reason=fcc::tr("延续有进展的起点，其余起点探索新分组","Refine productive starts and explore new groups elsewhere");
        else if(deepen)
            reason=fcc::tr("优先完成有新结果的分支与接近布通的布局","Continue branches with new layouts or nearly connected routes");
        else if(broaden)
            reason=fcc::tr("保留已验证结果，重新探索分组和朝向","Preserve verified layouts and explore new groups and orientations");
        // Share surplus from exploration with promising starts. For jobs
        // unrelated to measured progress, keep their independent samples.
        int surplus=0;
        vector<int> minimum(cfg.islands,cfg.samples+2);
        for(int i=0;i<cfg.islands;++i)if(modes[i]=="explore")
            minimum[i]=max(minimum[i],opening[i]+cfg.samples);
        if(deepen)for(int i=0;i<cfg.islands;++i)if(modes[i]=="explore"){
            int spare=max(0,limits[i]-minimum[i]);
            limits[i]-=spare;surplus+=spare;
        }
        if(deepen)for(int i=0,ordinal=0;i<cfg.islands;++i)
            if(modes[i]=="resume"||modes[i]=="repair"||modes[i]=="refine"){
                limits[i]+=surplus/deepen+int(ordinal<surplus%deepen);
                ++ordinal;
            }
        auto proposed=limits;
        balanceRoutes(limits,logical,progress,minimum);
        if(limits!=proposed){
            row["before_work_allocation"]=move(proposed);
            reason+=fcc::tr(" · 按新布局和布线进展的寻路工作量调整",
                            " · Adjusted for routing work per new layout or nearly connected route");
        }
    }
    int budget()const{return cfg.budget?cfg.budget+granted:cfg.passes*cfg.islands*(cfg.rounds+1);}
    J report()const{
        return {{"budget",budget()},{"base_trials",budget()-granted},{"reserve_trials",cfg.reserveTrials},
                {"extra_trials",granted},{"exhausted",spent+paired>=budget()},{"paired_in_budget",true},{"rounds",rounds}};
    }
};
}
