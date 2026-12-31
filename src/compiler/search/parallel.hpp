#pragma once
#include "measure.hpp"
#include <fcc/language.hpp>
#include <algorithm>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>

namespace physical {
// One owner per compilation. The invoking thread participates in every
// batch. Reserve only idle helpers, so nested batches never wait for
// another batch to release its workers.
class Team {
    struct Batch {
        std::function<void(int,int)> run;
        std::vector<std::exception_ptr> errors;
        int width,remaining;
        fcc::Language language=fcc::language;
        void execute(int lane) noexcept {
            fcc::LanguageScope locale(language);
            try{run(lane,width);}catch(...){errors[lane]=std::current_exception();}
        }
    };
    struct Job { Batch* batch;int lane; };
    std::mutex mutex;
    std::condition_variable ready,finished;
    std::vector<Job> jobs;
    std::vector<std::thread> threads;
    int available;
    bool closing=false;
    void worker(){
        std::unique_lock lock(mutex);
        for(;;){
            ready.wait(lock,[&]{return closing||!jobs.empty();});
            if(closing)return;
            auto job=jobs.back();jobs.pop_back();
            lock.unlock();
            job.batch->execute(job.lane);
            lock.lock();
            if(!--job.batch->remaining)finished.notify_all();
        }
    }
public:
    const int limit;
    explicit Team(int count):available(count-1),limit(count){
        jobs.reserve(available);threads.reserve(available);
    }
    ~Team(){
        {std::lock_guard lock(mutex);closing=true;}
        ready.notify_all();
        for(auto& t:threads)t.join();
    }
    // The callback owns a disjoint output partition. The caller reduces
    // these partitions in input order only after all helpers have joined.
    template<class F> int lanes(int wanted,F&& fn){
        if(wanted<=1||limit==1){fn(0,1);return 1;}
        std::unique_lock lock(mutex);
        int take=std::min(available,wanted-1);
        if(!take){lock.unlock();fn(0,1);return 1;}
        Batch b{std::forward<F>(fn),std::vector<std::exception_ptr>(take+1),take+1,take};
        while(int(threads.size())<limit-1-available+take)
            threads.emplace_back([this]{worker();});
        available-=take;
        for(int i=1;i<=take;++i)jobs.push_back({&b,i});
        lock.unlock();ready.notify_all();
        b.execute(0);
        lock.lock();
        finished.wait(lock,[&]{return !b.remaining;});
        available+=take;
        lock.unlock();
        for(auto& e:b.errors)if(e)std::rethrow_exception(e);
        return b.width;
    }
};

struct ParallelWork {
    Duration negotiation{},polish{},exchange{},cover{},connect{};
    long long proposed=0,committed=0,discardedExpansions=0,coverRounds=0;
    Duration useful{},wasted{},retry{},wait{},idle{};
    long long reused=0,reusedExpansions=0,invalidated=0,readWords=0;
    long long retreats=0,advances=0,delayed=0;
    Duration first{},repair{},conflicts{},negWait{},geometry{},upload{},compute{},readback{},queue{};
    long long negTried=0,negUsed=0,negWaste=0,negInvalid=0,negCold=0,negRepriced=0;
    long long dispatches=0,uploaded=0,downloaded=0,boards=0,boardHits=0;
    inline static thread_local ParallelWork* current=nullptr;
    inline static thread_local Team* team=nullptr;
    struct Scope {
        ParallelWork* previous=current;
        Team* prior=team;
        Scope(ParallelWork& counters,Team& pool){current=&counters;team=&pool;}
        ~Scope(){current=previous;team=prior;}
    };
    template<class Json> void add(Json& j)const{
        if(j.is_null())j=Json::object();
        auto sum=[&](const char* key,long long v){j[key]=j.value(key,0LL)+v;};
        sum("negotiation_us",micros(negotiation));sum("polish_us",micros(polish));
        sum("exchange_us",micros(exchange));sum("coverage_us",micros(cover));sum("connect_us",micros(connect));
        sum("polish_proposed",proposed);sum("polish_committed",committed);
        sum("discarded_expansions",discardedExpansions);sum("parallel_cover_rounds",coverRounds);
        sum("polish_useful_us",micros(useful));sum("polish_wasted_us",micros(wasted));
        sum("polish_retry_us",micros(retry));sum("polish_wait_us",micros(wait));
        sum("polish_helper_idle_us",micros(idle));sum("polish_read_words",readWords);
        sum("polish_reused",reused);sum("polish_reused_expansions",reusedExpansions);
        sum("polish_invalidated",invalidated);sum("polish_deferred",delayed);
        sum("polish_shrink",retreats);sum("polish_grow",advances);
        sum("initial_routes_us",micros(first));sum("repair_routes_us",micros(repair));
        sum("conflict_scan_us",micros(conflicts));sum("negotiation_wait_us",micros(negWait));
        sum("negotiation_proposed",negTried);sum("negotiation_committed",negUsed);
        sum("negotiation_waste",negWaste);sum("negotiation_invalid",negInvalid);
        sum("epoch_cold",negCold);sum("epoch_repriced",negRepriced);
        sum("geometry_us",micros(geometry));sum("geometry_boards",boards);sum("geometry_hits",boardHits);
        sum("vk_submissions",dispatches);sum("vk_uploaded",uploaded);sum("vk_downloaded",downloaded);
        sum("vk_upload_us",micros(upload));sum("vk_submit_wait_us",micros(compute));
        sum("vk_readback_us",micros(readback));sum("vk_queue_us",micros(queue));
    }
};
}
