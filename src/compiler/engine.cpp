#include <fcc/language.hpp>
#include <cstring>
#include <memory>
#include <deque>
#include <mutex>
#include "assessment/events.hpp"
#include "search/fit.hpp"
#include "search/capacity.hpp"
#include "placement/paired_rows.hpp"
#include "search/budget.hpp"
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
    trial.routed=route(p,s,b,variant,feedback,52,0,work);
    trial.value=score(p,s);
    return trial;
}
J replay(const Problem& p,const J& placement){
    if(placement.contains("paired_rows"))return replayPaired(p,placement);
    if(placement.contains("chains"))return replayFit(p,placement);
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
    return {{"metrics",check(p,trial)},{"layout",materialize(p,trial.s,trial.wires)}};
}
struct WallTimes { Duration search{},paired{},replay{}; };
struct Plant {
    J selection;
    Problem problem;
};
J optimize(const J& production,const vector<Plant>& plants,const Settings& cfg,int limit,WallTimes& elapsed,
           vector<FitWorkspace>& cache,J trace,J& selected){
    vector<Solution> done;
    int jobs=int(cache.size()),count=int(plants.size());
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
        for(int i=0;i<count;++i){
            Settings budget=cfg;
            budget.passes=cfg.passes/count+int(i<cfg.passes%count);
            if(budget.passes)pairedCandidates(plants[i].problem,budget,limit,paired[i]);
            allocation.paired+=trials(paired[i]);
        }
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
        if(gen&&cfg.feedback&&active>1&&active*(cfg.samples+2)>quota){
            vector<int> rank(jobs,4),owners;
            vector<fcc::economy::Candidate> candidates;
            Settings::Rank best=Settings::worst;
            for(int i:order){
                if(cache[i].unfinished)rank[i]=3;
                if(cache[i].front.empty())continue;
                rank[i]=2;
                auto& r=recommend(cache[i].front,cfg);
                auto fit=cfg.preference(r.metrics);
                if(fit>best)continue;
                if(fit<best){best=fit;owners.clear();candidates.clear();}
                auto& score=r.score;
                owners.push_back(i);
                candidates.push_back({score.bodyArea,score.effort,score.area,score.beacons,r.metrics.value("machine_count",0),cfg.shapeLoss(r.metrics)});
            }
            if(!owners.empty()){
                auto choice=fcc::economy::select(candidates);
                for(auto k:choice.frontier)rank[owners[k]]=1;
                rank[owners[choice.winner]]=0;
                rotate(order.begin(),order.begin()+(gen-1)%active,order.end());
                ranges::stable_sort(order,{},[&](int i){return rank[i];});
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
            budget.shareBeacons=(i/count+gen)%2==0;
            budget.passes=passes[i];
            auto& b=batch[id];
            Timer total(&cache[i].worker);
#ifdef FCC_CUDA
            // An island can switch workers only after this batch closes.
            cache[i].cuda=&gpu;
#endif
            if(budget.passes)b=fitBatch(plants[i%count].problem,budget,limit,island,gen,cache[i]);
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
    bool screened=false;
    for(int gen=0;jobs&&gen<=cfg.rounds;++gen){
        for(int i=0;i<cfg.islands;++i)scheduleIsland(i,gen);
        // One simulation may steer the remaining trials. Choose its owner
        // in stable schedule order, never by worker completion time.
        int probe=-1;
        if(cfg.feedback&&!screened)for(int id:ready){
            int i=id%jobs;
            auto& p=plants[i%count].problem;
            if(passes[i]<=cfg.samples||(!p.stochastic&&p.perish.empty()))continue;
            probe=i;
            cache[i].simulate=[&,i](const J& layout)->J{
                if(!fcc::assessment::needsSimulation(production,layout))return {};
                auto& plant=plants[i%count];
                auto ir=production;
                if(!ir.value("fixed_machines",true))restoreMachines(ir,plant.problem.hw,plant.selection);
                if(layout.contains("freshness"))fcc::assessment::applyResearchFlows(ir,layout);
                return fcc::assessment::simulate(ir,layout,fcc::assessment::measuredRoutes(ir,layout));
            };
            break;
        }
        auto start=Clock::now();
        vector<future<void>> threads;
        for(int k=1;k<min(jobs,cfg.workers);k++)threads.push_back(async(launch::async,work));
        work();
        for(auto& worker:threads)worker.get();
        if(probe>=0){
            screened=!cache[probe].simulate;
            cache[probe].simulate={};
        }
        allocation.observe(gen,batch,paired,cache,Clock::now()-start);
    }
    parallel.stop();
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
        for(auto& r:b.closed){
            variants+=r.metrics.contains("local_variant");
            r.placement.update(selection);
            owners.push_back(plant);
            done.push_back(move(r));
        }
    };
    for(int gen=0;gen<=cfg.rounds;gen++)
        for(int i=0;i<jobs;i++)collect(batch[gen*jobs+i],i%count);
    for(int i=0;i<count;++i){
        int before=attempts;
        pairedValid+=int(paired[i].reviewed.size());
        collect(paired[i],i);
        pairedAttempts+=attempts-before;
    }
    require(!cfg.budget||attempts<=cfg.budget,"automatic search exceeded budget");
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
        if(cfg.aspect)shape["band"]=archive.at(winner).at("shape_band");
        for(auto index:choice.frontier){
            auto id=pool.ids[index];
            auto& r=done[id];
            auto& placement=r.placement;
            auto row=archive.at(id);
            Timer replayTime(&elapsed.replay);
            auto decisions=placement;
            decisions.erase("equipment");
            decisions.erase("line_counts");
            decisions.erase("buffer");
            auto rebuilt=replay(plants[owners[id]].problem,decisions);
            require(rebuilt["metrics"]["area"]==r.value.area&&rebuilt["metrics"]["body_area"]==r.value.bodyArea&&
                    rebuilt["metrics"]["bill"]==r.value.bill&&rebuilt["metrics"]["variable_us"]==r.value.effort.us&&
                    rebuilt["metrics"]["unpriced_key"]==r.value.effort.unknown,"replay mismatch");
            row["layout"]=move(rebuilt["layout"]);front.push_back(move(row));
        }
    }
    return {{"trace",move(trace)},{"archive",move(archive)},{"frontier",move(front)},{"shape",move(shape)},{"allocation",allocation.report()},
            {"attempts",attempts},{"feasible_seen",reviewed},{"unique_layouts",layouts.size()},
            {"paired_attempts",pairedAttempts},{"paired_valid",pairedValid},
            {"branches",{{"sampled",sampled},{"incomplete",incomplete},{"scanned",scanned},{"budget_limited",limited}}},
            {"partitions",partitions.size()},{"valid",done.size()-variants},{"local_variants",variants},{"structures",structures.size()}};
}
J search(const J& production,const Hardware& hardware,Guidance guide,bool compare,
         const J& config,bool profile,SearchObserver observer){
    Settings cfg{config.at("seed"),config.at("islands"),config.at("rounds"),config.at("samples"),
                 config.at("workers"),config.at("passes"),config.at("feedback")};
    cfg.budget=config.value("budget",0);
    auto shape=config.value("shape",string("auto"));
    cfg.aspect=targetAspect(shape);
    int limit=config.value("max_area",300000);
    require(limit>0&&limit<=300000,"invalid site limit");
    require(cfg.islands>0&&cfg.islands<=64&&cfg.rounds>=0&&cfg.rounds<=32&&cfg.workers>0,
            "invalid search dimensions");
    require(cfg.passes>0&&cfg.passes<=512&&cfg.samples>=2&&cfg.samples<=32,"invalid sample budget");
    vector<Plant> plants;
    J trace=J::array();
    int least=INT_MAX,examined=0;
    int slots=cfg.islands*max(1,cfg.passes/cfg.samples);
    auto available=[&](){return int(plants.size())<slots&&examined<cfg.passes*cfg.islands;};
    auto reject=[&](const J& selection,const Blocked& e){
        J rejected={{"phase","equipment rejected"},{"error",e.what()}};
        if(!e.net.empty())rejected["net"]=e.net;
        rejected.update(selection);
        trace.push_back(move(rejected));
    };
    auto offerOne=[&](const J& ir,const J& selection,double scale){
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
            Problem problem(ir,hardware,scale,selection.value("buffer",""));
            if(auto deficit=transferDeficit(problem)){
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
    auto offer=[&](const J& ir,J selection,double scale){
        if(hardware.buffers.size()<=1)return offerOne(ir,selection,scale);
        bool possible=false;
        for(auto& box:hardware.buffers){
            if(!available()){limitedBoxes=true;break;}
            selection["buffer"]=box.name;
            possible|=offerOne(ir,selection,scale);
            if(!possible)break; // equipment-independent machine footprint
        }
        return possible;
    };
    bool exhaustive=equipmentChoices(production,[&](const Equipment& choice){
        if(!available())return false;
        J selection=J::object();
        if(production.value("fixed_machines",true)){offer(production,selection,inputScale(production));return true;}
        if(!choice.empty())selection["equipment"]=choice;
        auto sized=production;
        MachineCounts counts;
        if(!sizeMachines(sized,hardware,choice,counts)){
            ++examined;
            trace.push_back({{"phase","equipment rejected"},{"equipment",choice},{"reason","production constraints"}});
            return true;
        }
        double scale;
        try{scale=inputScale(sized);}
        catch(const Blocked& e){
            ++examined;
            reject(selection,e);
            return true;
        }
        if(MachineCounts::fits(counts.nominal)&&!offer(sized,selection,scale)&&counts.minimum==counts.nominal)
            return true;
        return counts.alternatives([&](const Counts& chosen){
            if(!available())return false;
            auto candidate=sized;
            installCounts(candidate,chosen);
            selection["line_counts"]=chosen;
            offer(candidate,selection,scale);
            return true;
        });
    });
    exhaustive=exhaustive&&!limitedBoxes;
    if(plants.empty()&&exhaustive&&least!=INT_MAX&&least>limit)
        trace.push_back({{"phase","infeasible"},{"reason","machine footprint"},{"machine_area",least},{"limit",limit}});
    if(!exhaustive)trace.push_back({{"phase","incomplete"},{"reason","equipment budget"}});
    int jobs=plants.empty()?0:max(cfg.islands,int(plants.size()));
    vector<FitWorkspace> cache(jobs);
    observer.batches=jobs*(1+cfg.rounds);
    for(auto& w:cache)w.observer=observer;
    WallTimes elapsed;
    J selected;
    J report=optimize(production,plants,cfg,limit,elapsed,cache,move(trace),selected);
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
        J total=J::object();
        for(auto& w:cache){
            auto data=w.statistics();
            for(auto& [k,n]:data.items())total[k]=total.value(k,0LL)+n.get<long long>();
        }
        total["search_wall_us"]=micros(elapsed.search);
        total["paired_wall_us"]=micros(elapsed.paired);
        total["replay_wall_us"]=micros(elapsed.replay);
        for(auto key:{"attempts","feasible_seen","unique_layouts","branches","paired_attempts","paired_valid","local_variants","equipment_limited","allocation"})
            total[key]=report.at(key);
        report["profile"]=move(total);
    }
    return report;
}
// Each message owns its IR, search state, CUDA workspaces and verification.
J dispatch(J request,SearchObserver observer){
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
    Problem p(production,hardware,inputScale(production),placement.value("buffer",""));
    placement.erase("buffer");
    p.guidance=guide;
    auto response=replay(p,placement);
    if(resize){
        response["machines"]=move(production.at("modules"));
        response["nets"]=move(production.at("nets"));
    }
    return response;
}
}
// The caller supplies a length-delimited UTF-8 request. Both success and
// diagnostic buffers belong to this library and must be released here.
extern "C" __declspec(dllexport) int fcc_compile_v3(const char* bytes,size_t length,
        char** data,size_t* size,int (*notify)(const void*,int,int) noexcept,const void* context) noexcept {
    if(!data||!size)return -1;
    *data=nullptr;*size=0;
    auto send=[&](std::string_view message,int status){
        auto buffer=std::make_unique<char[]>(message.size());
        std::memcpy(buffer.get(),message.data(),message.size());
        *size=message.size();
        *data=buffer.release();
        return status;
    };
    try{
        if(!bytes||!length)return send("empty physical request",1);
        try{
            auto result=physical::dispatch(physical::J::parse(bytes,bytes+length),{notify,context});
            return send(result.dump(),0);
        }catch(const std::exception& e){
            return send(e.what(),1);
        }
    }catch(...){
        return -1;
    }
}

extern "C" __declspec(dllexport) void fcc_free_v1(char* data) noexcept {
    delete[] data;
}
