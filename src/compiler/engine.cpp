#include <fcc/language.hpp>
#include "physical.hpp"
#include <memory>
#include <atomic>
#include <deque>
#include <mutex>
#include "assessment/events.hpp"
#include "search/fit.hpp"
#include "search/capacity.hpp"
#include "placement/paired_rows.hpp"
#include "search/budget.hpp"
#include "emit/transport.hpp"
#include "placement/service_pressure.hpp"
#include "placement/manifolds.hpp"
namespace physical {
// Read the stored poses of explicit designs created before physical row mapping.
// Search never constructs these legacy groups or inherits saved placements.
J decisions(const Draft& d,int variant){
    J poses=J::array();
    for(auto& g:d.groups)poses.push_back({g.first,g.n,g.turn,g.variant});
    return {{"poses",move(poses)},{"aspect",d.aspect},{"gap",d.gap},{"variant",variant}};
}
Trial evaluate(const Problem& p,Draft& d,int variant,int version,SearchWork* work=nullptr){
    Timer placing(work?&work->placement:nullptr);
    Trial trial;
    auto& s=trial.s;
    s.version=version;
    pack(p,d,s);place(p,d,s);
    allocate(p,s,variant);
    s.shipments=solve_static({p,s}).shipments;
    Board b(p,s);b.reserve(p,s);
    int size=p.hw.poles.front().size;
    for(int y=0;y<size;++y)for(int x=0;x<size;++x)b.wall[b.index({x,y})]=0;
    placing.stop();
    Timer wiring(work?&work->power:nullptr);
    trial.wires=power(p,s,b,trial.grid,GridPolicy::Local,false);
    wiring.stop();
    RouteFeedback feedback;
    trial.routed=route(p,s,b,feedback,52,5,work);
    trial.value=score(p,s);
    return trial;
}
static J releaseProof(const ChannelWork& work){
    return {{"jobs",work.active.jobs},{"cells",work.active.cells}};
}
J replay(const Problem& p,const J& placement,fcc::assessment::timing::Observations* observe=nullptr,
         bool record=false,const J* transport=nullptr){
    optional<fcc::logistics::Transport> pinned;
    if(transport)pinned.emplace(fcc::logistics::Decision::read(p.production,*transport,true));
    bool joint=placement.contains("service_release");
    require(!joint||placement.contains("service_leg"),"missing joint route key");
    auto emit=[&](const Problem& installed,Trial& t){
        if(placement.contains("services"))services::replay(installed,t,placement.at("services"),joint);
        if(placement.contains("pipe_forest"))manifolds::replay(installed,t,placement.at("pipe_forest"));
        J result={{"metrics",check(installed,t,nullptr,nullptr,nullptr,observe)},
                  {"layout",materialize(installed,t.s,t.wires)}};
        if(record||transport){
            auto analysis=serviceAnalysis(installed,t.s);
            if(!analysis.is_null())result["metrics"]["service_analysis"]=move(analysis);
            // Costs alone cannot distinguish two unpriced assets. Check
            // the installed prototype, quality, module and count before
            // projecting shared equipment onto multiple material paths.
            size_t first=installed.machinePurchases.empty()?t.s.machines.size():0;
            require(fcc::economy::purchases(result.at("layout").at("entities"),first)==variablePurchases(installed,t.s),
                    "installed equipment differs from the variable purchase list");
            auto bound=installedTransport(installed,t.s);
            auto graph=fcc::logistics::Decision::write(bound,true);
            if(transport)require(graph==*transport,"reconstructed transport does not match the signed decision");
            result["transport"]=move(graph);
        }
        return result;
    };
    if(placement.contains("service_leg")){
        auto parent=placement;
        auto key=parent.at("service_leg");
        parent.erase("service_leg");parent.erase("services");parent.erase("service_release");
        ChannelWork decision;
        require(parent.contains("chains")&&!parent.contains("forks")&&!parent.contains("route_leg")&&
                key.is_number_integer()&&key>=0&&key<=INT_MAX,"invalid service route parent");
        optional<Trial> chosen;
        auto select=[&](const Problem& q,Trial& t,int id){
            if(id<0)return services::hints(q,t);
            if(key==id&&joint==!decision.active.jobs.empty()&&
               (!joint||placement.at("service_release")==releaseProof(decision)))chosen=move(t);
            return ChannelQuote{};
        };
        return replayFit(p,parent,pinned?&*pinned:nullptr,[&](const Problem& q,Trial&){
            require(bool(chosen),"missing service route");
            return emit(q,*chosen);
        },select,&decision);
    }
    if(placement.contains("services")||placement.contains("pipe_forest")){
        auto parent=placement;
        parent.erase("services");
        parent.erase("pipe_forest");
        if(parent.contains("paired_rows")){
            auto t=replayPaired(p,parent);
            return emit(p,t);
        }
        require(parent.contains("chains"),"missing routed service parent");
        return replayFit(p,parent,pinned?&*pinned:nullptr,emit);
    }
    if(placement.contains("paired_rows")){
        auto t=replayPaired(p,placement);
        return emit(p,t);
    }
    if(placement.contains("chains"))return replayFit(p,placement,pinned?&*pinned:nullptr,emit);
    require(!p.inventory,"stock delivery needs a bounded site");
    Draft d;
    d.aspect=placement.at("aspect");d.gap=placement.at("gap");
    int variant=placement.at("variant");
    require(d.gap>=0&&d.gap<=12&&d.aspect>=.25&&d.aspect<=4&&variant>=0,"invalid site parameters");
    set<int> covered;
    for(auto& row:placement.at("poses")){
        Group g{row.at(0),row.at(1),{},row.at(2),row.at(3)};
        auto& m=p.module(g.first);
        require(g.n>0&&g.n<=p.limit&&(!m.single||g.n==1)&&g.n<=m.first+m.count-g.first&&
                (g.turn==0||g.turn==2)&&g.variant>=0&&g.variant<=3,"invalid machine group");
        for(int i=0;i<g.n;i++)require(covered.insert(g.first+i).second,"duplicate machine");
        d.groups.push_back(g);
    }
    require(covered.size()==p.owner.size()&&decisions(d,variant)==placement,"incomplete placement");
    auto trial=evaluate(p,d,variant,0);
    return emit(p,trial);
}
struct SearchProfile {
    Duration search{},paired{},replay{},facilities{};
    int serviceWorkers=0;
    J serviceWork=J::object(),replayWork=J::object();
    int workers=0,replayWorkers=0;
    J pairedWork=J::object();
    long long heatCells=0,powerCells=0,serviceBids=0,serviceVariants=0,independent=0;
    ChannelWork facilityWork;
    heating::FacilityWork refit;
};
struct Plant {
    J selection;
    Problem problem;
};
J optimize(const J& production,const vector<Plant>& plants,const Settings& cfg,int limit,SearchProfile& elapsed,
           vector<FitWorkspace>& cache,J trace,J& selected,stop_token stop){
    vector<Solution> done;
    Team team(cfg.workers);
    int jobs=int(cache.size()),count=int(plants.size());
    auto owner=[&](int i){return cache[i].plant;};
    // Split an island's finite passes among the plants assigned to it.
    // A separate workspace keeps every mapping bound to its own machines.
    // Decisions between generations use only completed batches. Always
    // merge in job order, independently of the order workers returned.
    vector<Batch> batch((cfg.rounds+1)*jobs);
    deque<int> ready;
    vector<int> passes(jobs);
    Allocation allocation(cfg);
    vector<Batch> paired(count);
    {
        Timer separate(&elapsed.paired);
        // Preserve each regular sample window. Share the remainder in
        // windows that can actually reach the same acceptance threshold.
        int perStart=(jobs+cfg.islands-1)/cfg.islands;
        int pairQuota=min(cfg.passes,cfg.islands*max(0,cfg.passes-cfg.samples*perStart));
        for(int i=0;i<count&&pairQuota-allocation.paired>=cfg.samples;++i){
            Settings budget=cfg;
            int remaining=pairQuota-allocation.paired;
            int windows=min(count-i,remaining/cfg.samples);
            budget.passes=(remaining+windows-1)/windows;
            pairedCandidates(plants[i].problem,budget,limit,paired[i],elapsed.pairedWork,stop,cache.front().observer);
            allocation.paired+=trials(paired[i]);
        }
        for(int i=0;i<cfg.islands;++i)
            allocation.limits[i]-=allocation.paired/cfg.islands+int(i<allocation.paired%cfg.islands);
    }
    Timer parallel(&elapsed.search);
    auto scheduleIsland=[&](int island,int gen){
        int quota=allocation.limits[island];
        vector<int> order;
        for(int i=island;i<jobs;i+=cfg.islands)order.push_back(i);
        int active=int(order.size());
        // A closed parent needs one visit, independent samples and a
        // proposal beyond the minimum. Avoid fragmenting the same budget
        // into branches that cannot possibly complete their sample set.
        if(gen&&cfg.feedback&&active>1){
            // A measured partial layout is the only route to a first
            // delivery on this start. Let its grouping finish sampling
            // before dividing another round among wholly blocked choices.
            bool resume=ranges::none_of(order,[&](int i){return !cache[i].front.empty();})&&
                        ranges::any_of(order,[&](int i){return !cache[i].unfinished.empty();});
            if(resume){
                auto tail=stable_partition(order.begin(),order.end(),[&](int i){return !cache[i].unfinished.empty();});
                active=int(tail-order.begin());
            }
        }
        if(gen&&cfg.feedback&&active>1&&active*(cfg.samples+2)>quota){
            vector<int> rank(jobs,4),owners;
            vector<fcc::economy::Candidate> candidates;
            Settings::Rank best=Settings::worst;
            for(int i:order){
                if(!cache[i].unfinished.empty())rank[i]=3;
                if(cache[i].front.empty())continue;
                rank[i]=2;
                auto& r=recommend(cache[i].front,cfg);
                auto fit=cfg.preference(r.metrics);
                if(fit>best)continue;
                if(fit<best){best=fit;owners.clear();candidates.clear();}
                owners.push_back(i);
                candidates.push_back(cfg.candidate(r.score,r.metrics));
            }
            if(!owners.empty()){
                auto choice=fcc::economy::select(candidates);
                for(auto k:choice.frontier)rank[owners[k]]=1;
                rank[owners[choice.winner]]=0;
            }
            // An unfinished mapping with an audited installation also
            // needs a parent visit and independent samples. Do not discard
            // its evidence merely because no other mapping closed.
            if(!owners.empty()||ranges::find(rank,3)!=rank.end()){
                rotate(order.begin(),order.begin()+(gen-1)%active,order.begin()+active);
                ranges::stable_sort(order.begin(),order.begin()+active,{},[&](int i){return rank[i];});
                active=min(active,max(1,quota/(cfg.samples+2)));
            }
        }
        for(int k=0;k<int(order.size());++k){
            int i=order[k];
            passes[i]=k<active?quota/active+int(k<quota%active):0;
            ready.push_back(gen*jobs+i);
        }
    };
    mutex lock;
    auto work=[&,lang=fcc::language](){
        fcc::LanguageScope locale(lang);
#ifdef FCC_CUDA
        // One owner per worker, including on cancellation and exception.
        guide::CudaWorkspace gpu;
#endif
        while(true){
            fcc::checkStop(stop);
            int id;
            {
                lock_guard guard(lock);
                if(ready.empty())break;
                id=ready.front();ready.pop_front();
            }
            int i=id%jobs,gen=id/jobs,island=i%cfg.islands;
            Settings budget=cfg;
            // The first island of EACH machine allocation tries shared
            // rows. A global island parity would starve alternate counts.
            budget.shareBeacons=(cache[i].start+gen)%2==0;
            budget.passes=passes[i];
            auto& b=batch[id];
            Timer total(&cache[i].worker);
            ParallelWork::Scope nested(cache[i].inner,team);
            BeaconWork::Scope measure(cache[i].beaconTime);
#ifdef FCC_CUDA
            // An island can switch workers only after this batch closes.
            cache[i].cuda=&gpu;
#endif
            auto before=cache[i].channels.work.expanded;
            auto charged=cache[i].channels.work.logical();
            if(budget.passes)b=fitBatch(plants[owner(i)].problem,budget,limit,island,gen,cache[i]);
            b.expanded=cache[i].channels.work.expanded-before;
            b.logical=cache[i].channels.work.logical()-charged;
#ifdef FCC_CUDA
            cache[i].cuda=nullptr;
#endif
            cache[i].observer.update(true);
            total.stop();
        }
#ifdef FCC_CUDA
        gpu.close();
#endif
    };
    // Freeze every search decision (including adaptive stopping) before
    // considering any edits. No service proposal can displace a trial.
    auto refitServices=[&](){
        Finalists pool;
        struct Source {Batch* batch;size_t index;int plant;};
        vector<Source> sources;
        auto include=[&](Batch& b,int plant){
            for(size_t i=0;i<b.closed.size();++i){
                pool.add(cfg,b.closed[i],sources.size());
                sources.push_back({&b,i,plant});
            }
        };
        for(int gen=0;gen<=cfg.rounds;++gen)
            for(int i=0;i<jobs;++i)include(batch[gen*jobs+i],owner(i));
        for(int i=0;i<count;++i)include(paired[i],i);
        if(pool.options.empty())return;
        auto frontier=fcc::economy::select(pool.options).frontier;
        struct Bid {
            optional<Solution> replacement;
            vector<Solution> extra;
            heating::FacilityWork refit;
            ChannelWork routes;
            ParallelWork counters;
            long long heat=0,power=0,bids=0;
            exception_ptr error;
        };
        vector<Bid> bids(frontier.size());
        auto evaluateBid=[&](size_t k){
            auto& out=bids[k];
            ParallelWork::Scope nested(out.counters,team);
            fcc::checkStop(stop);
            auto [b,id,plant]=sources[pool.ids[frontier[k]]];
            auto parent=b->closed[id];
            auto& p=plants[plant].problem;
            bool grid=p.heat||parent.metrics.at("power").at("poles")>=2;
            if(!grid&&p.hw.pipe.empty())return;
            vector<Solution> proposals;
            auto offer=[&](const Problem& installed,Trial& t)->J{
                auto pipes=[&](const Trial& base){
                    if(!cfg.feedback||!parent.placement.contains("chains"))return;
                    manifolds::negotiate(installed,base,[&](Trial& next,const J& forest){
                        fcc::checkStop(stop);
                        if(next.value.bodyArea>limit)return;
                        auto metrics=parent.metrics;
                        metrics.update(check(installed,next));
                        if(cfg.preference(metrics)!=cfg.preference(parent.metrics))return;
                        metrics["local_variant"]="pipe_forest";
                        auto row=parent.placement;
                        row["pipe_forest"]=forest;
                        proposals.push_back({next.value,move(metrics),move(row)});
                    });
                };
                if(!grid){pipes(t);return nullptr;}
                services::Site site(installed,t);
                auto improved=services::improve(site,out.refit);
                if(!improved){pipes(t);return nullptr;}
                auto& trial=improved->trial;
                auto metrics=parent.metrics;
                metrics.update(check(installed,trial));
                if(cfg.preference(metrics)!=cfg.preference(parent.metrics)||
                   cfg.shapeLoss(metrics)>cfg.shapeLoss(parent.metrics)){pipes(t);return nullptr;}
                metrics["local_variant"]="services";
                auto row=parent.placement;
                row["services"]=improved->edit.write();
                // Reuse the parent's tie position for its strictly improved
                // installation when the catalog has no construction prices.
                // Keep the original independently eligible and replayable.
                parent=Solution{move(trial.value),move(metrics),move(row)};
                out.replacement=parent;
                pipes(trial);
                return nullptr;
            };
            // Do not modify the placement being read by replayFit.
            auto decisions=parent.placement;
            ChannelWork replayWork;
            replayWork.stop=stop;
            auto bid=[&](const Problem& installed,Trial& t,int leg){
                fcc::checkStop(stop);
                if(leg<0)return services::hints(installed,t,&out.heat,&out.power);
                ++out.bids;
                auto row=decisions;
                row["service_leg"]=leg;
                services::Site site(installed,t);
                bool joint=!replayWork.active.jobs.empty();
                if(joint)row["service_release"]=releaseProof(replayWork);
                auto retain=[&](Trial& result){
                    if(result.value.bodyArea>limit)return;
                    auto metrics=parent.metrics;
                    metrics.update(check(installed,result));
                    if(cfg.preference(metrics)!=cfg.preference(parent.metrics))return;
                    metrics["local_variant"]=joint?"service_joint":"service_route";
                    proposals.push_back({result.value,move(metrics),row});
                };
                // A rebuild with fewer inlets may buy more hardware. Keep
                // the raw installation independently in the economic pool.
                if(joint)retain(t);
                if(auto improved=services::improve(site,out.refit,joint)){
                    row["services"]=improved->edit.write();
                    retain(improved->trial);
                }else if(!joint)retain(t);
                return ChannelQuote{};
            };
            try{
                if(decisions.contains("paired_rows")){
                    auto t=replayPaired(p,decisions);
                    offer(p,t);
                }else if(decisions.contains("chains")){
                    bool probe=cfg.feedback&&!decisions.contains("forks")&&!decisions.contains("route_leg");
                    replayFit(p,decisions,nullptr,offer,probe?FacilityBid(bid):FacilityBid{},&replayWork);
                    out.routes=move(replayWork);
                    out.extra=move(proposals);
                }
            }catch(const Blocked&){
                // Infeasibility of the optional edit leaves the parent intact.
            }
        };
        // No worker may append to a parent's vector while another is reading
        // it. Preserve the original tie position and proposal order.
        atomic_size_t cursor{0};
        elapsed.serviceWorkers=team.lanes(int(frontier.size()),[&](int,int){
            for(;;){
                auto k=cursor.fetch_add(1,memory_order_relaxed);
                if(k>=bids.size())return;
                try{evaluateBid(k);}catch(...){bids[k].error=current_exception();}
            }
        });
        for(size_t k=0;k<bids.size();++k){
            auto& out=bids[k];
            if(out.error)rethrow_exception(out.error);
            auto& source=sources[pool.ids[frontier[k]]];
            auto& closed=source.batch->closed;
            if(out.replacement){
                swap(closed[source.index],*out.replacement);
                closed.push_back(move(*out.replacement));
            }
            elapsed.serviceVariants+=out.extra.size();
            for(auto& extra:out.extra)closed.push_back(move(extra));
            out.counters.add(elapsed.serviceWork);
            elapsed.refit.merge(out.refit);
            elapsed.heatCells+=out.heat;elapsed.powerCells+=out.power;elapsed.serviceBids+=out.bids;
            auto& exchange=elapsed.facilityWork;
            auto& r=out.routes;
            exchange.searches+=r.serviceSearches;exchange.expanded+=r.serviceExpanded;
            exchange.labels+=r.labels;exchange.merges+=r.merges;exchange.subsetChecks+=r.subsetChecks;
            exchange.unfinished+=r.unfinished;exchange.groups+=r.groups;exchange.extensions+=r.extensions;
            exchange.jointSearches+=r.jointSearches;exchange.jointExpanded+=r.jointExpanded;
        }
    };
    bool screened=false;
    for(int gen=0;jobs&&gen<=cfg.rounds;++gen){
        for(int i=0;i<cfg.islands;++i)scheduleIsland(i,gen);
        // One simulation may steer the remaining trials. Choose its owner
        // in stable schedule order, never by worker completion time.
        int probe=-1;
        if(cfg.feedback&&!screened)for(int id:ready){
            int i=id%jobs;
            auto& p=plants[owner(i)].problem;
            if(passes[i]<=cfg.samples||(!p.stochastic&&p.perish.empty()&&!p.competingItems))continue;
            probe=i;
            cache[i].simulate=[&,i](const Problem& problem,const Trial& t,const J& metrics)->J{
                // A geometric repair only needs the critical material. Use
                // the already computed forecast, never a second full window.
                if(!problem.stochastic&&problem.perish.empty())
                    return metrics.at("topology").value("timing",J{});
                auto layout=materialize(problem,t.s,t.wires);
                if(!fcc::assessment::needsSimulation(production,layout))return {};
                auto& plant=plants[owner(i)];
                auto ir=production;
                if(!ir.value("fixed_machines",true))restoreMachines(ir,plant.problem.hw,plant.selection);
                if(layout.contains("freshness"))fcc::assessment::applyResearchFlows(ir,layout);
                auto routes=fcc::assessment::measuredRoutes(ir,layout);
                auto observation=fcc::assessment::simulate(ir,layout,routes,stop,cfg.eventLimit?cfg.eventLimit:-1);
                observation["model_key"]=fcc::assessment::observationKey(ir,layout,routes);
                return observation;
            };
            break;
        }
        auto start=Clock::now();
        const int active=int(ranges::count_if(passes,[](int n){return n>0;}));
        int workers=min(cfg.workers,max(1,active));
        elapsed.workers=max(elapsed.workers,workers);
        team.lanes(workers,[&](int,int){work();});
        if(probe>=0){
            screened=!cache[probe].simulate;
            cache[probe].simulate={};
        }
        allocation.observe(gen,batch,paired,cache,Clock::now()-start);
    }
    allocation.previous=nullptr;
    {
        Timer refit(&elapsed.facilities);
        refitServices();
    }
    // Do not let extra independent quotations steer sampling, early
    // stopping or which original parent receives facility refinement.
    for(auto& b:batch){
        elapsed.independent+=b.independent.size();
        for(auto& v:b.independent)b.closed.push_back(move(v));
    }
    parallel.stop();
    // Preserve the selection among fully sampled branches. Only when
    // none closed do we rank reviewed layouts from open windows.
    auto complete=[](const Batch& b){return !b.closed.empty();};
    bool usePartial=!ranges::any_of(batch,complete)&&!ranges::any_of(paired,complete);
    // Deterministic archive order is independent of worker completion time.
    vector<int> owners;
    set<size_t> layouts;
    int attempts=0,reviewed=0,pairedAttempts=0,pairedValid=0,variants=0;
    int sampled=0,incomplete=0,scanned=0,limited=0;
    auto collect=[&](Batch& b,int plant){
        const auto& selection=plants[plant].selection;
        layouts.insert(b.reviewed.begin(),b.reviewed.end());
        reviewed+=int(b.reviewed.size());
        for(auto& e:b.events){
            if(e.contains("request")&&e.at("phase")!="validated")++attempts;
            if(e.contains("samples_met")){
                if(e.at("samples_met"))++sampled;else ++incomplete;
                if(e.at("neighborhood_complete"))++scanned;
                if(e.at("budget_exhausted"))++limited;
            }
            e.update(selection);
            trace.push_back(move(e));
        }
        if(usePartial)b.closed=move(b.partial);
        else for(auto& v:b.partial)if(v.metrics.contains("return_model")){
            auto& skipped=v.metrics;
            skipped["phase"]="partial_sample";skipped.update(selection);
            trace.push_back(move(skipped));
        }
        for(auto& r:b.closed){
            variants+=r.metrics.contains("local_variant");
            r.placement.update(selection);
            owners.push_back(plant);
            done.push_back(move(r));
        }
    };
    for(int gen=0;gen<=cfg.rounds;gen++)
        for(int i=0;i<jobs;i++)collect(batch[gen*jobs+i],owner(i));
    for(int i=0;i<count;++i){
        int before=attempts;
        auto& group=usePartial?paired[i].partial:paired[i].closed;
        pairedValid+=int(ranges::count_if(group,[](auto& r){return !r.metrics.contains("local_variant");}));
        collect(paired[i],i);
        pairedAttempts+=attempts-before;
    }
    require(attempts<=allocation.budget(),"search exceeded budget");
    Finalists pool;
    for(size_t i=0;i<done.size();++i){
        auto& r=done[i];
        pool.add(cfg,r,i);
        r.metrics["shape_loss"]=cfg.shapeLoss(r.metrics);
        if(cfg.aspect)r.metrics["shape_band"]=cfg.band(r.metrics);
    }
    J front=J::array(),archive=J::array(),shape=J::object();
    set<string> structures;
    map<string,int> partitions;
    for(auto& r:done){
        const auto& placement=r.placement;
        auto prefix=plants[owners[archive.size()]].selection.dump();
        structures.insert(prefix+placement["poses"].dump());
        auto row=move(r.metrics);
        string key=prefix+row.value("grouping",string("paired"));
        row.erase("grouping");
        row["partition"]=partitions.try_emplace(move(key),int(partitions.size())).first->second;
        if(cfg.preference(row)==pool.preference)row["eligible"]=true;
        row["placement"]=placement;
        archive.push_back(move(row));
    }
    if(!pool.options.empty()){
        auto choice=fcc::economy::select(pool.options);
        auto winner=pool.ids[choice.winner];
        selected=plants[owners[winner]].selection;
        // Close the last round on the same priced frontier as delivery.
        // Preserve the actual pre-exchange observation for budget audits.
        if(!allocation.rounds.empty()&&(elapsed.independent||elapsed.serviceVariants||
            ranges::any_of(archive,[](auto& row){return row.at("placement").contains("services");}))){
            auto& last=allocation.rounds.back();
            for(auto key:{"best_area","best_bill","best_variable_us"})
                if(last.contains(key))last["before_services"][key]=last.at(key);
            auto& value=done[winner].value;
            last["best_area"]=value.bodyArea;
            last["best_bill"]=value.bill;
            last["best_variable_us"]=value.effort.unknown.empty()&&value.effort.us?J(value.effort.us):J(nullptr);
        }
        if(cfg.aspect)shape["band"]=archive.at(winner).at("shape_band");
        // Selection is closed. Each replay reads an immutable decision and
        // owns its board. Completion order never chooses a winner or error.
        Timer replayTime(&elapsed.replay);
        const auto& frozen=as_const(archive);
        const size_t n=choice.frontier.size();
        vector<J> rows(n);
        vector<exception_ptr> errors(n);
        atomic_size_t next{0};
        auto rebuild=[&,lang=fcc::language](){
            fcc::LanguageScope locale(lang);
            for(;;){
                size_t j=next.fetch_add(1,memory_order_relaxed);
                if(j>=n)return;
                try{
                    fcc::checkStop(stop);
                    auto id=pool.ids[choice.frontier[j]];
                    const auto& r=done[id];
                    auto row=frozen.at(id);
                    auto decisions=r.placement;
                    decisions.erase("equipment");
                    decisions.erase("line_counts");
                    decisions.erase("buffer");
                    auto rebuilt=replay(plants[owners[id]].problem,decisions);
                    require(rebuilt["metrics"]["area"]==r.value.area&&rebuilt["metrics"]["body_area"]==r.value.bodyArea&&
                            rebuilt["metrics"]["bill"]==r.value.bill&&rebuilt["metrics"]["variable_us"]==r.value.effort.us&&
                            rebuilt["metrics"]["unpriced_key"]==r.value.effort.unknown&&
                            rebuilt["metrics"]["purchases"]==r.value.effort.purchases&&
                            rebuilt["metrics"]["sizing"]==row.at("sizing"),"replay mismatch");
                    row["layout"]=move(rebuilt["layout"]);
                    rows[j]=move(row);
                }catch(...){errors[j]=current_exception();}
            }
        };
        elapsed.replayWorkers=min(cfg.workers,int(n));
        vector<ParallelWork> observations(elapsed.replayWorkers);
        team.lanes(elapsed.replayWorkers,[&](int lane,int){
            ParallelWork::Scope nested(observations[lane],team);
            rebuild();
        });
        for(auto& sample:observations)sample.add(elapsed.replayWork);
        for(size_t j=0;j<n;++j){
            if(errors[j])rethrow_exception(errors[j]);
            front.push_back(move(rows[j]));
        }
    }
    return {{"trace",move(trace)},{"archive",move(archive)},{"frontier",move(front)},{"shape",move(shape)},{"allocation",allocation.report()},
            {"attempts",attempts},{"feasible_seen",reviewed},{"unique_layouts",layouts.size()},
            {"paired_attempts",pairedAttempts},{"paired_valid",pairedValid},
            {"branches",{{"sampled",sampled},{"partial_delivery",usePartial&&!done.empty()},{"incomplete",incomplete},{"scanned",scanned},{"budget_limited",limited}}},
            {"partitions",partitions.size()},{"valid",done.size()-variants},{"local_variants",variants},{"structures",structures.size()}};
}
// Count trial failures once. Reviewed layouts may also miss the sample
// threshold, the user's preference class, or the final cost/area frontier.
J searchDiagnostics(const J& report){
    using fcc::tr;
    map<string,int> rejected;
    auto reason=[](const J& e){
        auto error=e.value("error",""),constraint=e.value("constraint","");
        if(error=="routing work limit")return tr("寻路预算耗尽","Routing work limit");
        if(error=="routing congestion")return tr("带路拥堵","Belt congestion");
        if(error=="routing access")return tr("带路端点受阻","Belt access");
        if(error=="duplicate arrangement")return tr("重复布局","Duplicate layout");
        if(error=="body area"||error=="routing grid size")return tr("面积限制","Area limit");
        if(error.starts_with("occupied tile"))return tr("占地冲突","Overlapping entities");
        if(constraint=="pipeline_extent")return tr("管网跨度超限","Pipeline extent exceeded");
        if(error.starts_with("pipe ")||constraint=="fluid_contact")return tr("管道冲突","Pipe conflicts");
        if(error.starts_with("beacon ")||constraint=="beacon")return tr("插件塔覆盖","Beacon coverage");
        if(constraint=="capacity")return tr("搬运能力","Transfer capacity");
        if(constraint=="interface")return tr("接口位置","Port placement");
        if(constraint=="controls")return tr("信号控制","Circuit control");
        if(constraint=="freshness")return tr("新鲜度","Freshness");
        if(error.starts_with("power ")||e.contains("power_gap"))return tr("供电","Power");
        if(error=="no supply fork site")return tr("分流位置","Splitter placement");
        return tr("其他物理约束","Other physical constraints");
    };
    struct Inlets {
        J inputs;
        int attempts=0,passed=0;
        map<string,int> failures;
    };
    map<string,Inlets> plans;
    int extended=0,stalled=0,limited=0,roundLimited=0,fixed=0,branches=0,congested=0;
    map<string,int> scopes;
    int regions=0,largest=0,orderLimited=0,areaParents=0;
    int jointLayouts=0,jointBranches=0,jointGroups=0,jointReviewed=0,jointRevisits=0;
    int footprintSplits=0,gapClosures=0;
    int stationTrials=0,externalTrials=0,internalTrials=0,combinedTrials=0,resumed=0;
    int learned=0,reused=0,backtracks=0,pageLimited=0,channelCuts=0;
    long long stationProposals=0,jointProposals=0;
    int corridorStarts=0,trunkWalks=0,stationExchanges=0,earlyPipes=0;
    J capacityCuts=J::object();
    J cycleTrials=J::array();
    for(auto& e:report.at("trace")){
        pageLimited+=e.value("order_page_limited",false);
        if(!e.contains("request")||e.at("phase")=="validated")continue;
        if(e.contains("cycle_region")){
            auto proposal=e.at("cycle_region");
            for(auto k:{"island","generation","version","phase","reviewed","error","net"})
                if(e.contains(k))proposal[k]=e.at(k);
            cycleTrials.push_back(move(proposal));
        }
        footprintSplits+=e.at("request")=="split by footprint";
        gapClosures+=e.at("request")=="close interior gap";
        if(e.contains("proof_scope"))++scopes[e.at("proof_scope").get<string>()];
        if(e.contains("origin")&&e.contains("repair_excess_area"))++areaParents;
        if(e.contains("order_search_limited"))++orderLimited;
        learned+=e.value("learned_conflict",false);
        reused+=e.value("reused_conflict",false);
        backtracks+=e.value("conflict_backtrack",false);
        stationProposals+=e.value("station_proposals",0LL);
        corridorStarts+=e.value("corridor_links",0)>0;
        trunkWalks+=e.value("trunk_walks",0);
        stationExchanges+=e.value("station_exchanges",0);
        earlyPipes+=e.contains("early_pipe_layout");
        if(e.contains("capacity_cut")){
            auto& cut=e.at("capacity_cut");
            auto& worst=capacityCuts[cut.at("material").get<string>()];
            if(worst.is_null()||cut.at("excess")>worst.at("excess")){
                worst=cut;
                for(auto key:{"island","generation","version"})if(e.contains(key))worst[key]=e.at(key);
            }
        }
        if(e.contains("joint_proposals"))jointProposals+=e.at("joint_proposals").size();
        if(e.contains("joint_layout")){
            ++jointLayouts;
            jointRevisits+=e.at("joint_layout").value("revisit",false);
            jointBranches+=!e.at("joint_layout").at("branches").empty();
            jointGroups+=!e.at("joint_layout").at("groups").empty();
            jointReviewed+=e.value("reviewed",false);
        }
        if(e.contains("station_choice")){
            ++stationTrials;
            if(e.at("station_choice").contains("groups"))++internalTrials;
            else if(e.at("station_choice").at("circuit")<0)++externalTrials;
            if(e.at("station_choice").contains("joint"))++combinedTrials;
            if(e.value("repair_generation",0)<e.value("generation",0))++resumed;
        }
        int moved=e.contains("relative_motion")?int(e.at("relative_motion").at("banks").size()):
                  e.contains("region")?int(e.at("region").at("banks").size()):
                  e.contains("moved_with")?1+int(e.at("moved_with").size()):0;
        if(moved){++regions;largest=max(largest,moved);}
        if(e.contains("inlet_plan")){
            auto& proposed=e.at("inlet_plan");
            auto& plan=plans[proposed.dump()];
            if(!plan.attempts)plan.inputs=proposed;
            ++plan.attempts;
            if(e.contains("error"))++plan.failures[reason(e)];
            else if(e.value("reviewed",false))++plan.passed;
        }
        extended+=e.value("routing_extended",false);
        stalled+=e.value("routing_stalled",false);
        limited+=e.value("routing_work_limited",false);
        roundLimited+=e.value("routing_round_limited",false);
        fixed+=e.value("routing_fixed_conflict",false);
        channelCuts+=e.contains("channel_cut");
        if(e.at("request")=="route supply tree"&&e.value("takeoffs",0)>1){
            ++branches;
            congested+=e.value("error","")=="routing congestion";
        }
        if(e.contains("error"))++rejected[reason(e)];
    }
    auto& archive=report.at("archive");
    int eligible=int(ranges::count_if(archive,[](auto& row){return row.value("eligible",false);}));
    int preference=int(archive.size())-eligible,rank=eligible-int(report.at("frontier").size());
    if(preference>0)rejected[tr("偏好排序","Preference ranking")]=preference;
    if(rank>0)rejected[tr("未进入候选前沿","Outside final frontier")]=rank;
    J reasons=J::array();
    for(auto& [label,n]:rejected)reasons.push_back({{"reason",label},{"count",n}});
    J inlets=J::array();
    for(auto& [_,plan]:plans)
        inlets.push_back({{"inputs",move(plan.inputs)},{"attempts",plan.attempts},
                          {"passed",plan.passed},{"failures",plan.failures}});
    return {{"extended",extended},{"stalled",stalled},{"routing_work_limited",limited},
            {"cycle_trials",move(cycleTrials)},
            {"corridor_starts",corridorStarts},{"trunk_walks",trunkWalks},
            {"station_exchanges",stationExchanges},{"early_pipe_layouts",earlyPipes},
            {"peak_cuts",move(capacityCuts)},
            {"proof_scopes",move(scopes)},{"order_search_limited",orderLimited},
            {"station_proposals",stationProposals},{"station_trials",stationTrials},{"external_trials",externalTrials},
            {"internal_trials",internalTrials},{"joint_station_trials",combinedTrials},{"resumed_station_trials",resumed},
            {"learned_conflicts",learned},{"reused_conflicts",reused},
            {"conflict_backtracks",backtracks},{"order_page_limited",pageLimited},
            {"joint_proposals",jointProposals},
            {"joint_layouts",jointLayouts},{"joint_branches",jointBranches},{"joint_groups",jointGroups},
            {"joint_reviewed",jointReviewed},{"joint_revisits",jointRevisits},
            {"joint_moves",regions},{"largest_region",largest},{"area_parents",areaParents},
            {"footprint_splits",footprintSplits},{"interior_compactions",gapClosures},
            {"routing_round_limited",roundLimited},{"routing_fixed_conflicts",fixed},{"channel_capacity_cuts",channelCuts},
            {"bus_attempts",branches},
            {"bus_congested",congested},{"rejections",move(reasons)},{"inlet_plans",move(inlets)}};
}
J search(const J& production,const Hardware& hardware,Guidance guide,bool compare,
         const J& config,bool profile,SearchObserver observer){
    Settings cfg{config.at("seed"),config.at("islands"),config.at("rounds"),config.at("samples"),
                 config.at("workers"),config.at("passes"),config.at("feedback")};
    cfg.budget=config.value("budget",0);
    cfg.reserveTrials=config.value("reserve_trials",0);
    cfg.eventLimit=config.value("event_limit",0);
    cfg.staticRanking=!config.value("external_review",false)&&!production.contains("risk_horizon");
    auto shape=config.value("shape",string("auto"));
    cfg.aspect=targetAspect(shape);
    int limit=config.value("max_area",300000);
    require(limit>0&&limit<=300000,"invalid site limit");
    require(cfg.islands>0&&cfg.islands<=64&&cfg.rounds>=0&&cfg.rounds<=32&&cfg.workers>0,
            "invalid search dimensions");
    require(cfg.passes>0&&cfg.passes<=512&&cfg.samples>=2&&cfg.samples<=32,"invalid sample budget");
    if(observer.progress&&observer.progress->searching){
        const auto& modules=production.at("modules");
        fcc::SearchInfo info{Allocation(cfg).budget()+cfg.reserveTrials,cfg.workers,int(modules.size()),0,production.value("fixed_machines",true)};
        for(auto& m:modules)info.machines+=m.at("count").get<int>();
        observer.progress->searching(info);
    }
    vector<Plant> plants;
    J trace=J::array();
    int least=INT_MAX,examined=0;
    // An automatic start needs room to repair an interface before collecting
    // a sample set. The alternate tower cover has its own independent set.
    // Otherwise many machine counts get exactly the minimum number of trials
    // and a single blocked face eliminates every count in the first round.
    int window=cfg.samples;
    if(cfg.budget&&cfg.feedback){
        ++window;
        if(ranges::any_of(production.at("modules"),[](const J& row){return row.contains("beacon");}))
            window*=2;
    }
    int slots=cfg.islands*max(1,cfg.passes/window);
    const auto stop=observer.progress?observer.progress->stop:stop_token{};
    auto available=[&](){
        fcc::checkStop(stop);
        return int(plants.size())<slots&&examined<cfg.passes*cfg.islands;
    };
    auto reject=[&](const J& selection,const Blocked& e){
        J rejected={{"phase","equipment rejected"},{"error",e.what()}};
        if(!e.net.empty())rejected["net"]=e.net;
        rejected.update(selection);
        trace.push_back(move(rejected));
    };
    auto offerOne=[&](const J& ir,const J& selection,bool* distinguish=nullptr){
        ++examined;
        int footprint=0;
        for(auto& m:ir.at("modules")){
            int side=m.at("size").at(0);
            footprint+=m.at("count").get<int>()*side*m.at("size").at(1).get<int>();
        }
        least=min(least,footprint);
        if(footprint>limit){
            J rejected={{"phase","equipment rejected"},{"reason","plant footprint"},
                        {"machine_area",footprint},{"limit",limit}};
            rejected.update(selection);
            trace.push_back(move(rejected));
            return false;
        }
        try{
            Problem problem(ir,hardware,selection.value("buffer",""));
            if(distinguish)*distinguish=problem.usesTransferBoxes();
            if(auto deficit=quotaDeficit(problem)){
                if(distinguish)*distinguish=false;
                J rejected={{"phase",ir.value("fixed_machines",true)?"infeasible":"equipment rejected"},
                            {"reason","quota control"},{"error","missing completion signal or circuit device"},
                            {"net",deficit->at("module")},{"capacity",move(*deficit)}};
                rejected.update(selection);
                trace.push_back(move(rejected));
                return true;
            }
            if(auto deficit=transferDeficit(problem)){
                if(distinguish)*distinguish=false;
                J rejected={{"phase",ir.value("fixed_machines",true)?"infeasible":"equipment rejected"},{"reason","transfer capacity"},
                            {"error","face capacity"},{"net",deficit->at("module")},{"capacity",move(*deficit)}};
                rejected.update(selection);
                trace.push_back(move(rejected));
                return true; // A different allocation can have more machines.
            }
            auto& plant=plants.emplace_back(Plant{selection,move(problem)});
            plant.problem.guidance=guide;
            plant.problem.compareGuides=compare;
        }catch(const UnsupportedPorts& e){
            if(distinguish)*distinguish=false;
            reject(selection,e);
            auto& event=trace.back();
            event["module"]=e.module;
            if(ir.value("fixed_machines",true))event["phase"]="unsupported";
        }catch(const Blocked& e){
            if(ir.value("fixed_machines",true)&&hardware.buffers.size()<=1)throw;
            reject(selection,e);
        }
        return true;
    };
    // Different slot counts change the number of transfer stations, the
    // wiring and the space needed to reach the belts. Compare real layouts
    // using the existing shared trial budget, including fixed-machine plans.
    bool limitedBoxes=false;
    int equivalentBoxes=0;
    auto offer=[&](const J& ir,J selection){
        if(hardware.buffers.size()<=1)return offerOne(ir,selection);
        bool possible=false;
        size_t start=plants.size();
        for(size_t i=0;i<hardware.buffers.size();++i){
            bool redundant=false;
            for(size_t j=start;j<plants.size();++j)
                if(plants[j].problem.coversBuffer(hardware.buffers[i])){redundant=true;break;}
            if(redundant){++equivalentBoxes;continue;}
            if(!available()){limitedBoxes=true;break;}
            selection["buffer"]=hardware.buffers[i].name;
            // A priming capacity failure can occur in the constructor.
            // Keep the remaining choices until independence is established.
            bool distinguish=true;
            possible|=offerOne(ir,selection,&distinguish);
            if(!possible)break; // equipment-independent machine footprint
            if(!distinguish){
                equivalentBoxes+=int(hardware.buffers.size()-i-1);
                break;
            }
        }
        return possible;
    };
    // Alternate new equipment with count changes on earlier assignments.
    // A large transport estimate must not occupy every plant slot first.
    struct CountWalk {J base,selection;MachineCounts range;Counts choice;};
    deque<CountWalk> walks;
    auto advance=[&](){
        auto walk=move(walks.front());
        walks.pop_front();
        auto candidate=walk.base;
        installCounts(candidate,walk.choice);
        walk.selection["line_counts"]=walk.choice;
        offer(candidate,walk.selection);
        if(auto next=walk.range.next()){
            walk.choice=move(*next);
            walks.push_back(move(walk));
        }
    };
    bool exhaustive=equipmentChoices(production,[&](const Equipment& choice){
        if(!available())return false;
        J selection=J::object();
        if(production.value("fixed_machines",true)){
            checkInputLimits(production);
            offer(production,selection);
            return true;
        }
        if(!choice.empty())selection["equipment"]=choice;
        auto sized=production;
        MachineCounts counts;
        if(!sizeMachines(sized,hardware,choice,counts)){
            ++examined;
            trace.push_back({{"phase","equipment rejected"},{"equipment",choice},{"reason","production constraints"}});
            return true;
        }
        try{checkInputLimits(sized);}
        catch(const Blocked& e){
            ++examined;
            reject(selection,e);
            return true;
        }
        if(MachineCounts::fits(counts.nominal)&&!offer(sized,selection)&&counts.minimum==counts.nominal)
            return true;
        if(!walks.empty()&&available())advance();
        if(auto next=counts.next())
            walks.push_back({move(sized),move(selection),move(counts),move(*next)});
        return true;
    });
    while(!walks.empty()&&available())advance();
    exhaustive=exhaustive&&walks.empty()&&!limitedBoxes;
    if(plants.empty()&&exhaustive&&least!=INT_MAX&&least>limit)
        trace.push_back({{"phase","infeasible"},{"reason","machine footprint"},{"machine_area",least},{"limit",limit}});
    if(!exhaustive)trace.push_back({{"phase","incomplete"},{"reason","equipment budget"}});
    // Equipment order must not dictate the only pose stream a plant sees.
    // Cross the starts with the feasible equipment choices when each can
    // sample, trim each side and still probe a parent and a new movement.
    int count=int(plants.size());
    int depth=max(window,cfg.samples+2)+int(size(delta));
    bool cross=cfg.feedback&&count>1&&cfg.passes/count>=depth;
    int jobs=count==0?0:cross?cfg.islands*count:max(cfg.islands,count);
    vector<FitWorkspace> cache(jobs);
    observer.batches=jobs*(1+cfg.rounds);
    for(int i=0;i<jobs;++i){
        cache[i].plant=cross?i/cfg.islands:i%count;
        cache[i].start=cross?i%cfg.islands:i/count;
        cache[i].observer=observer;
        cache[i].channels.work.stop=stop;
    }
    SearchProfile elapsed;
    J selected;
    J report=optimize(production,plants,cfg,limit,elapsed,cache,move(trace),selected,stop);
    report["equipment_limited"]=!exhaustive;
    if(!production.value("fixed_machines",true)&&!report.at("frontier").empty()){
        J sized=production;
        restoreMachines(sized,hardware,selected);
        report["machines"]=move(sized.at("modules"));
        report["nets"]=move(sized.at("nets"));
    }
    report["shape"]["preference"]=shape;
    report["shape"]["target"]=cfg.aspect;
    if(profile){
        J total=move(elapsed.pairedWork);
        for(auto& row:report.at("trace"))if(row.contains("request")&&
            (row.at("request")=="partition return inventory"||row.at("request")=="joint return layout"||row.at("request")=="joint facility placement")){
            auto& entry=total["coupled_trials"][row.at("request").get<string>()];
            if(entry.is_null())entry=J::object();
            entry["attempts"]=entry.value("attempts",0)+1;
            if(row.contains("return_move")){
                auto& move=entry["moves"][row.at("return_move").get<string>()];
                if(move.is_null())move=J::object();
                move["attempts"]=move.value("attempts",0)+1;
                if(row.value("reviewed",false))move["reviewed"]=move.value("reviewed",0)+1;
                else move["last_block"]=row.value("error","unresolved");
            }
            if(row.contains("stock_signals")){
                auto& signal=row.at("stock_signals");
                entry["signals"]=signal;
                for(auto key:{"retries","swapped","readers"})
                    entry[key]=entry.value(key,0)+signal.value(key,0);
                if(signal.value("joint",false))entry["joint"]=entry.value("joint",0)+1;
            }
            if(row.value("reviewed",false))entry["reviewed"]=entry.value("reviewed",0)+1;
            else entry["last_block"]=row.value("error","unresolved");
        }
        total["paired_routes"]=total.value("routes",0LL);
        total["paired_route_expansions"]=total.value("route_expansions",0LL);
        for(auto& w:cache)w.accumulateInto(total);
        total["service_exchange"]={{"wall_us",micros(elapsed.facilities)},{"heat_cells",elapsed.heatCells},{"power_cells",elapsed.powerCells},
            {"routes",elapsed.facilityWork.searches},{"expansions",elapsed.facilityWork.expanded},
            {"release_merges",elapsed.facilityWork.merges},{"subset_checks",elapsed.facilityWork.subsetChecks},
            {"release_labels",elapsed.facilityWork.labels},{"unfinished",elapsed.facilityWork.unfinished},
            {"groups",elapsed.facilityWork.groups},{"extensions",elapsed.facilityWork.extensions},
            {"joint_routes",elapsed.facilityWork.jointSearches},{"joint_expansions",elapsed.facilityWork.jointExpanded},
            {"bids",elapsed.serviceBids},{"variants",elapsed.serviceVariants},{"independent",elapsed.independent}};
        total["service_exchange"]["refit"]=elapsed.refit.report();
        total["service_exchange"]["workers"]=elapsed.serviceWorkers;
        total["service_exchange"]["parallel"]=move(elapsed.serviceWork);
        total["replay_parallel"]=move(elapsed.replayWork);
        total["search_workers"]=elapsed.workers;
        total["replay_workers"]=elapsed.replayWorkers;
        total["search_wall_us"]=micros(elapsed.search);
        total["equivalent_buffers_skipped"]=equivalentBoxes;
        total["diagnostics"]=searchDiagnostics(report);
        size_t pending=0,incomplete=0,partitions=0,remaps=0,supplies=0,grids=0,proposals=0;
        size_t openings=0,motions=0,outlets=0,areaParents=0,joint=0;
        for(auto& workspace:cache){
            openings+=workspace.unfinished.size();
            areaParents+=workspace.areaRepairs.size();
            auto countPending=[&](const BoundaryQueue& q){
                pending+=q.orders.size();
                motions+=q.motions.size();
                joint+=q.pendingJoint();
                outlets+=q.outlets.size();
                supplies+=q.cuts.size();
                grids+=q.grids.size();
            };
            for(auto& [_,q]:workspace.boundaries)countPending(q);
            for(auto& v:workspace.unfinished)countPending(v.remaining);
            if(auto& m=workspace.remaps){
                partitions+=m->domains.size();
                remaps+=m->pending.size();
                proposals+=m->proposed;
            }
            incomplete+=workspace.capacities.incomplete.size();
        }
        total["diagnostics"]["pending_station_parents"]=pending;
        total["diagnostics"]["pending_capacity_searches"]=incomplete;
        // Count cursors and ready proposals, never multiply the domain
        // sizes or infer physical infeasibility from lack of reviewed rows.
        total["diagnostics"]["candidate_domains"]={{"mapping_proposals",proposals},
            {"pending_mapping_domains",partitions},{"pending_remaps",remaps},
            {"pending_supply_parents",supplies},{"pending_power_parents",grids},{"pending_sample_parents",openings},
            {"pending_motion_domains",motions},{"pending_joint_poses",joint},
            {"pending_outlet_plans",outlets},{"pending_area_parents",areaParents}};
        total["paired_wall_us"]=micros(elapsed.paired);
        total["replay_wall_us"]=micros(elapsed.replay);
        for(auto key:{"attempts","feasible_seen","unique_layouts","branches","paired_attempts","paired_valid","local_variants","equipment_limited","allocation"})
            total[key]=report.at(key);
        report["profile"]=move(total);
    }
    return report;
}
// Each message owns its IR, search state, CUDA workspaces and verification.
J dispatch(J request,SearchObserver observer,fcc::assessment::timing::Observations* observations){
    fcc::LanguageScope locale(fcc::clientLanguage(request.value("locale","")));
    auto& production=request.at("production");
    bool resize=!production.value("fixed_machines",true);
    require(!resize||!production.contains("reserves"),"fluid reserves require fixed machines");
    Hardware hardware(request.at("hardware"),production);
    for(auto& row:production.at("modules"))if(row.contains("beacon")){
        auto& b=row.at("beacon");string name=b.at("name");
        int side=b.at("size").at(0);
        auto [it,first]=hardware.beaconSides.emplace(name,side);
        // Installed production equipment occupies floor space but does
        // not count towards the transport bill.
        require(it->second==side&&(!first||hardware.prices.emplace(name,0).second),"inconsistent beacon prototype");
    }
    auto options=production.value("optimization",J::object());
    auto backend=options.value("guide",string("off"));
    if(request.contains("config"))
        require(backend==request.at("config").value("guide",string("off")),"guide setting differs from IR");
    require(backend=="cpu"||backend=="off"||backend=="cuda","unknown coarse router");
    // Independently reconstruct even a GPU-produced layout with CPU labels.
    Guidance guide=backend=="off"?Guidance::Off:Guidance::CPU;
    if(backend=="cuda"&&request.contains("config")){
#ifdef FCC_CUDA
        guide=Guidance::CUDA;
#else
        throw runtime_error("CUDA requested in a CPU-only build");
#endif
    }
    if(!request.contains("placement"))
        return search(production,hardware,guide,request.value("compare_guides",false),
                      request.at("config"),request.value("profile",false),observer);
    auto& placement=request.at("placement");
    require(hasEquipment(production)==placement.contains("equipment"),"missing or unexpected equipment selection");
    if(resize){
        restoreMachines(production,hardware,placement);
        placement.erase("equipment");
        placement.erase("line_counts");
    }
    require((hardware.buffers.size()>1)==placement.contains("buffer"),"missing or unexpected transfer chest choice");
    checkInputLimits(production);
    Problem p(production,hardware,placement.value("buffer",""));
    placement.erase("buffer");
    p.guidance=guide;
    fcc::assessment::timing::Observations single{observer.progress?observer.progress->stop:stop_token{},{}};
    auto response=replay(p,placement,observations?observations:&single,request.value("record_transport",false),
                         request.contains("transport")?&request.at("transport"):nullptr);
    if(resize){
        response["machines"]=move(production.at("modules"));
        response["nets"]=move(production.at("nets"));
    }
    return response;
}
}
namespace fcc {
bool cudaAvailable() noexcept {
#ifdef FCC_CUDA
    return guide::available();
#else
    return false;
#endif
}

string runPhysical(string_view request,const Progress* progress,assessment::timing::Observations* observations){
    try{
        return physical::dispatch(J::parse(request),{progress},observations).dump();
    }catch(const Cancelled&){throw;}
    catch(const exception& e){
        throw invalid_argument(e.what());
    }
}
}
