#include <cstring>
#include <memory>
#include <deque>
#include <mutex>
#include "search/fit.hpp"
#include "search/capacity.hpp"
#include "placement/paired_rows.hpp"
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
    trial.routed=route(p,s,b,variant,nullptr,52,0,work);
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
J optimize(const Problem& p,const Settings& cfg,int limit,WallTimes& elapsed,vector<FitWorkspace>& cache){
    Timer parallel(&elapsed.search);
    vector<Solution> done;
    J trace=J::array();
    require(cfg.islands>0&&cfg.islands<=64&&cfg.rounds>=0&&cfg.rounds<=32&&cfg.workers>0,
            "invalid search dimensions");
    // This bound applies to every mapping, including paired furnaces.
    // Use the machines actually selected by capacity sizing.
    long long footprint=0;
    for(auto& m:p.modules)footprint+=1LL*m.count*m.size*m.size;
    if(footprint>limit){
        trace.push_back({{"phase","infeasible"},{"reason","machine footprint"},
                         {"machine_area",footprint},{"limit",limit}});
        return {{"trace",move(trace)},{"archive",J::array()},{"frontier",J::array()},
                {"partitions",0},{"valid",0},{"structures",0}};
    }
    // Only consecutive generations on the same island have a dependency.
    // Queue each successor as soon as its own parent closes. Each job has
    // at most one successor, so an empty queue lets idle workers retire.
    vector<Batch> batch((cfg.rounds+1)*cfg.islands);
    deque<int> ready;
    for(int i=0;i<cfg.islands;++i)ready.push_back(i);
    mutex lock;
    auto work=[&](){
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
            int i=id%cfg.islands,gen=id/cfg.islands;
            auto& b=batch[id];
            Timer total(&cache[i].worker);
#ifdef FCC_CUDA
            // An island can switch workers only after this batch closes.
            cache[i].cuda=&gpu;
#endif
            b=fitBatch(p,cfg,limit,i,gen,cache[i]);
#ifdef FCC_CUDA
            cache[i].cuda=nullptr;
#endif
            cache[i].observer.update(true);
            total.stop();
            if(gen<cfg.rounds){
                lock_guard guard(lock);
                ready.push_back(id+cfg.islands);
            }
        }
#ifdef FCC_CUDA
        gpu.close();
#endif
    };
    vector<future<void>> threads;
    for(int k=1;k<min(cfg.islands,cfg.workers);k++)threads.push_back(async(launch::async,work));
    work();
    for(auto& worker:threads)worker.get();
    parallel.stop();
    // Deterministic archive order is independent of worker completion time.
    for(int gen=0;gen<=cfg.rounds;gen++){
        for(int i=0;i<cfg.islands;i++){
            auto& b=batch[gen*cfg.islands+i];
            for(auto& e:b.events)trace.push_back(move(e));
            for(auto& r:b.closed)done.push_back(move(r));
        }
    }
    {
        Timer paired(&elapsed.paired);
        pairedCandidates(p,cfg,limit,done,trace);
    }
    pair<int,int> bestFit{INT_MAX,INT_MAX};
    for(auto& r:done){
        auto fit=cfg.preference(r.metrics);
        bestFit=min(bestFit,fit);
        if(cfg.aspect)r.metrics["shape_band"]=fit.first;
    }
    J front=J::array(),archive=J::array();
    vector<size_t> ids;
    vector<fcc::economy::Candidate> options;
    set<string> structures;
    map<string,int> partitions;
    for(auto& r:done){
        const auto& placement=r.placement;
        structures.insert(placement["poses"].dump());
        auto row=move(r.metrics);
        string key=row.value("grouping",string("paired"));
        row.erase("grouping");
        row["partition"]=partitions.try_emplace(move(key),int(partitions.size())).first->second;
        if(cfg.preference(row)==bestFit){
            auto& v=r.value;
            ids.push_back(archive.size());
            options.push_back({v.bodyArea,v.effort,v.area,v.beacons});
        }
        row["placement"]=placement;
        archive.push_back(move(row));
    }
    if(!options.empty())for(auto index:fcc::economy::select(options).frontier){
        auto id=ids[index];
        auto& r=done[id];
        auto& placement=r.placement;
        auto row=archive.at(id);
        Timer replayTime(&elapsed.replay);
        auto rebuilt=replay(p,placement);
        require(rebuilt["metrics"]["area"]==r.value.area&&rebuilt["metrics"]["body_area"]==r.value.bodyArea&&
                rebuilt["metrics"]["bill"]==r.value.bill&&rebuilt["metrics"]["variable_us"]==r.value.effort.us&&
                rebuilt["metrics"]["unpriced_key"]==r.value.effort.unknown,"replay mismatch");
        row["layout"]=move(rebuilt["layout"]);front.push_back(move(row));
    }
    return {{"trace",move(trace)},{"archive",move(archive)},{"frontier",move(front)},
            {"partitions",partitions.size()},{"valid",done.size()},{"structures",structures.size()}};
}
J search(const Problem& p,const J& config,bool profile,SearchObserver observer){
    Settings cfg{config.at("seed"),config.at("islands"),config.at("rounds"),config.at("samples"),
                 config.at("workers"),config.at("passes"),config.at("feedback")};
    auto shape=config.value("shape",string("auto"));
    cfg.aspect=targetAspect(shape);
    int limit=config.value("max_area",300000);
    require(limit>0&&limit<=300000,"invalid site limit");
    require(cfg.islands>0&&cfg.islands<=64,"invalid island count");
    require(cfg.passes>0&&cfg.passes<=512&&cfg.samples>=2&&cfg.samples<=32,"invalid sample budget");
    vector<FitWorkspace> cache(cfg.islands);
    observer.batches=cfg.islands*(1+cfg.rounds);
    for(auto& w:cache)w.observer=observer;
    WallTimes elapsed;
    J report=optimize(p,cfg,limit,elapsed,cache);
    report["shape"]={{"preference",shape},{"target",cfg.aspect}};
    if(!report["frontier"].empty()&&cfg.aspect)
        report["shape"]["band"]=report["frontier"][0]["shape_band"];
    if(profile){
        J total=J::object();
        for(auto& w:cache){
            auto data=w.statistics();
            for(auto& [k,n]:data.items())total[k]=total.value(k,0LL)+n.get<long long>();
        }
        total["search_wall_us"]=micros(elapsed.search);
        total["paired_wall_us"]=micros(elapsed.paired);
        total["replay_wall_us"]=micros(elapsed.replay);
        report["profile"]=move(total);
    }
    return report;
}
// Each message owns its IR, search state, CUDA workspaces and verification.
J dispatch(J request,SearchObserver observer){
    auto& production=request.at("production");
    bool resize=!production.value("fixed_machines",true);
    require(!resize||!production.contains("reserves"),"fluid reserves require fixed machines");
    Hardware hardware(request.at("hardware"),production);
    if(resize)sizeMachines(production,hardware);
    for(auto& row:production.at("modules"))if(row.contains("beacon")){
        auto& b=row.at("beacon");string name=b.at("name");
        int side=b.at("size").at(0);
        auto [it,first]=hardware.beaconSides.emplace(name,side);
        // Installed production equipment occupies floor space but does
        // not count towards the transport bill.
        require(it->second==side&&(!first||hardware.prices.emplace(name,0).second),"inconsistent beacon prototype");
    }
    Problem p(production,hardware);
    auto options=production.value("optimization",J::object());
    auto backend=options.value("guide",string("off"));
    if(request.contains("config"))
        require(backend==request.at("config").value("guide",string("off")),"guide setting differs from IR");
    require(backend=="cpu"||backend=="off"||backend=="cuda","unknown coarse router");
    // Independently reconstruct even a GPU-produced layout with CPU labels.
    if(backend!="off")p.guidance=Guidance::CPU;
    if(backend=="cuda"&&request.contains("config")){
#ifdef FCC_CUDA
        p.guidance=Guidance::CUDA;
        p.compareGuides=request.value("compare_guides",false);
#else
        throw runtime_error("CUDA requested in a CPU-only build");
#endif
    }
    auto response=request.contains("placement")?replay(p,request.at("placement")):search(p,request.at("config"),request.value("profile",false),observer);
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
