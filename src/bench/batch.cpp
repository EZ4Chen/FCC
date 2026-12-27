#include <fcc/batch.hpp>
#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace fcc::service {
using namespace std;
namespace {
Tick later(Tick t,Tick delay){
    if(t>numeric_limits<Tick>::max()-delay)throw overflow_error("event_time");
    return t+delay;
}
struct Prerequisite {
    size_t source;
    Tick take,initial,give;
};
struct Event {
    size_t action,rank;
    size_t waiting=0;
    Tick earliest=0;
    optional<Tick> latest=0;
    vector<size_t> next;
};
} // namespace

size_t workForBytes(size_t bytes){
    // Soft limit on expansion storage, independent of the layout budget.
    // Allow vector growth for events, actor indices and the ready queue.
    const size_t bytesPerEvent=2*sizeof(Event)+sizeof(Occurrence)+4*sizeof(size_t);
    return bytes/bytesPerEvent;
}

Tick required(Tick rank,Tick take,Tick initial,Tick give){
    if(!take||!give)throw invalid_argument("zero_batch");
    if(rank>numeric_limits<Tick>::max()/take)throw overflow_error("event_rank");
    const Tick n=rank*take;
    return n<=initial?0:1+(n-initial-1)/give;
}

bool sustainableInIsolation(const Inventory& s){
    if(!s.take||!s.give||!s.capacity||s.initial>*s.capacity)throw invalid_argument("inventory");
    // Occupancy is invariant modulo gcd. Avoid overflow in give + take.
    const auto g=gcd(s.take,s.give);
    const auto slots=(*s.capacity-s.initial%g)/g;
    return slots>=s.give/g&&slots-s.give/g>=s.take/g-1;
}

Prefix propagate(const vector<Action>& actions,const vector<Inventory>& inventory,
                 const vector<size_t>& ranks,size_t workLimit){
    if(actions.size()!=ranks.size())throw invalid_argument("event_dimensions");
    vector<vector<Prerequisite>> incoming(actions.size());
    for(const auto& a:actions)
        if(a.maximum&&(!a.minimum||a.minimum>*a.maximum))
            throw invalid_argument("unproved_deadline");
    for(const auto& s:inventory){
        if(!s.give||!s.take||s.writer>=actions.size()||s.reader>=actions.size()||
           (s.capacity&&s.initial>*s.capacity))throw invalid_argument("inventory");
        incoming[s.reader].push_back({s.writer,s.take,s.initial,s.give});
        if(s.capacity)
            incoming[s.writer].push_back({s.reader,s.give,*s.capacity-s.initial,s.take});
    }

    // Close the requested prefix backwards, once per (action,rank).
    // Both goods and vacancies have a real initial marking. Rank 0 is
    // already supplied, so it adds no edge or fictional starting event.
    vector<Event> jobs;
    vector<vector<size_t>> ids(actions.size());
    size_t work=0;
    auto request=[&](size_t actor,Tick n){
        auto& list=ids[actor];
        while(list.size()<n){
            if(work==workLimit)return false;
            ++work;
            list.push_back(jobs.size());
            jobs.push_back({actor,list.size(),0,0,0,{}});
        }
        return true;
    };
    for(size_t i=0;i<ranks.size();++i)
        if(!request(i,ranks[i]))return {{},work,true};
    vector<size_t> ready;
    for(size_t i=0;i<jobs.size();++i){
        const auto v=jobs[i].action,k=jobs[i].rank;
        auto link=[&](size_t parent){
            jobs[parent].next.push_back(i);
            ++jobs[i].waiting;
        };
        if(k>1){
            if(work==workLimit)return {{},work,true};
            ++work;
            link(ids[v][k-2]);
        }
        for(const auto& p:incoming[v]){
            if(work==workLimit)return {{},work,true};
            ++work;
            auto n=required(k,p.take,p.initial,p.give);
            if(!n)continue;
            if(!request(p.source,n))return {{},work,true};
            link(ids[p.source][static_cast<size_t>(n-1)]);
        }
        if(!jobs[i].waiting)ready.push_back(i);
    }

    Prefix result;
    result.work=work;
    result.events.resize(actions.size());
    for(size_t i=0;i<ids.size();++i)result.events[i].resize(ids[i].size());
    while(!ready.empty()){
        auto i=ready.back();ready.pop_back();
        const auto& e=jobs[i];
        const auto& a=actions[e.action];
        auto& time=result.events[e.action][e.rank-1];
        time.earliest=max(a.firstNotBefore,later(e.earliest,a.minimum));
        if(a.maximum&&e.latest){
            time.latest=later(*e.latest,*a.maximum);
            if(*time.earliest>*time.latest)throw invalid_argument("inconsistent_deadline");
        }
        for(auto child:e.next){
            auto& q=jobs[child];
            q.earliest=max(q.earliest,*time.earliest);
            if(q.latest&&time.latest)q.latest=max(*q.latest,*time.latest);
            else q.latest.reset();
            if(!--q.waiting)ready.push_back(child);
        }
    }
    return result;
}

CountBounds counts(const Prefix& graph,size_t actor,Tick start,Tick end){
    if(start>end)throw invalid_argument("interval_order");
    if(start==end)return {0,0};
    if(graph.truncated)return {};
    const auto& events=graph.events.at(actor);
    auto by=[&](Tick t){
        CountBounds r;
        for(size_t i=0;i<events.size();++i){
            const auto& event=events[i];
            if(!event.earliest||*event.earliest>t){
                r.upper=i;
                break;
            }
            if(event.latest&&*event.latest<=t)++r.lower;
        }
        return r;
    };
    const auto a=by(start),b=by(end);
    CountBounds r;
    if(a.upper&&b.lower>*a.upper)r.lower=b.lower-*a.upper;
    if(b.upper)r.upper=*b.upper-a.lower;
    return r;
}
} // namespace fcc::service
