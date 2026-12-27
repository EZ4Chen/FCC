#include "installed.hpp"
#include <fcc/competition.hpp>
#include <limits>

namespace fcc::service {
namespace {
using namespace competition;
struct Store {
    Id id{};
    vector<Id> hands,feeds;
    vector<const Cut*> targets;
};
struct Span {
    const J& before;
    const J& after;
    const J& hand(Id id,bool last)const{
        const auto& h=sample(last?after:before,"arms",id);
        ensure(!h.value("unknown",false),"unidentified_item");
        return h;
    }
    Count change(Id id,const string& field,const string& key)const{
        auto n=amount(hand(id,true),field,key)-amount(hand(id,false),field,key);
        ensure(n>=0,"counter_reset");
        return n;
    }
};

const char* outcome(Joint j){
    switch(j){
    case Joint::NoRequirement:return "not_requested";
    case Joint::All:return "all";
    case Joint::Some:return "some";
    case Joint::None:return "none";
    case Joint::Unknown:return "unknown";
    }
    throw invalid_argument("competition_status");
}
J interval(Range x){return J::array({x.low,x.high});}
bool contains(Range x,Units n){return n>=x.low&&n<=x.high;}

// Validate the anonymous source total independently of the receiving
// machines' loads, individual pickup counts and final hand contents.
Count stockBalance(const Installed& g,const Store& source,const Span& w,const string& key){
    auto id=source.id;
    if(g.machines.contains(id)){
        const auto& a=sample(w.before,"machines",id);
        const auto& b=sample(w.after,"machines",id);
        auto crafts=countOf(b.at("finished"))-countOf(a.at("finished"));
        const auto& output=g.machines.at(id).output;
        ensure(crafts>=0&&output.contains(key)&&output.at(key)>0,"unverified_output");
        return crafts*output.at(key)+amount(a,"output",key)-amount(b,"output",key);
    }
    auto n=amount(w.before.at("boxes"),to_string(id),key)-amount(w.after.at("boxes"),to_string(id),key);
    for(auto h:source.feeds){
        auto added=w.change(h,"released",key);
        ensure(n<=numeric_limits<Count>::max()-added,"counter_overflow");
        n+=added;
    }
    return n;
}

struct Local {
    const Installed& g;
    const Store& store;
    const Span& w;
    map<Id,size_t> index;
    vector<string> keys;
    vector<Units> totals;
    Problem p;
    J goals=J::array();

    Local(const Installed& graph,const Store& source,const Span& span):g(graph),store(source),w(span){}

    void inputs(const J& trace,const J& log){
        ensure(!log.value("truncated",false),"pulse_limit");
        // The material list is shared by all windows. Include motionless
        // hands and known outputs, even if nothing was taken during the run.
        set<string> known;
        for(const auto& entry:log.at("materials")){
            auto k=str(entry);
            ensure(known.insert(k).second,"duplicate_material");
            keys.push_back(k);
        }
        const size_t encoded=keys.size();
        auto append=[&](const string& k){if(known.insert(k).second)keys.push_back(k);};
        if(g.machines.contains(store.id))
            for(auto& [k,n]:g.machines.at(store.id).output)append(k);
        for(auto h:store.hands){
            index.emplace(h,p.limit.size());
            ensure(g.arms.at(h).hand>0,"variable_hand_limit");
            p.limit.push_back(g.arms.at(h).hand);
            for(auto& [k,n]:w.hand(h,false).at("held").items())append(k);
        }
        for(auto* cut:store.targets)append(cut->material);
        p.materials=keys.size();
        ensure(p.materials>0,"unknown_material");
        ensure(p.materials<=maxBytes/sizeof(Units)/index.size(),"competition_dimensions");
        for(auto& k:keys)ensure(!trace.at("perishable").contains(k),"perishable");
        for(auto h:store.hands)for(auto& k:keys)p.initial.push_back(amount(w.hand(h,false),"held",k));

        const auto begin=countOf(w.before.at("tick")),end=countOf(w.after.at("tick"));
        totals.resize(keys.size());
        for(auto& row:log.at("pulses")){
            const auto t=countOf(row.at(0));
            if(t<=begin||t>end)continue;
            auto code=size_t(countOf(row.at(1)));
            ensure(code&&code<=encoded,"competition_material");
            auto k=code-1;
            Pulse e{Units(t),k,Units(countOf(row.at(2))),{}};
            for(size_t i=3;i<row.size();++i){
                auto h=countOf(row.at(i));
                ensure(h<=numeric_limits<Id>::max(),"competition_hand");
                e.dropping.push_back(index.at(Id(h)));
            }
            totals[k]+=e.taken;
            p.pulses.push_back(move(e));
        }
        for(size_t k=0;k<keys.size();++k){
            auto balance=stockBalance(g,store,w,keys[k]);
            ensure(balance>=0&&Units(balance)==totals[k],"competition_source_balance");
        }
    }

    void demands(){
        const auto duration=countOf(w.after.at("tick"))-countOf(w.before.at("tick"));
        for(auto* c:store.targets){
            const auto& m=g.machines.at(c->receiver);
            auto k=size_t(find(keys.begin(),keys.end(),c->material)-keys.begin());
            const Units batch=m.input.at(c->material);
            const Units stock=amount(sample(w.before,"machines",c->receiver),"input",c->material);
            const double plan=m.load*double(duration)/60.;
            Demand q;
            for(auto h:c->monitored)q.cells.push_back(index.at(h)*p.materials+k);
            J entry={{"entity",c->receiver},{"material",c->material},{"arms",c->monitored},
                     {"batch",batch},{"input_initial",stock},{"planned",plan}};
            // Allow a full initial work-in-process batch and an empty end
            // inventory. This is necessary for the plan, never sufficient.
            if(plan>=0&&plan==floor(plan)&&plan<=numeric_limits<uint32_t>::max()){
                const auto need=(plan>0?Units(plan)-1:0)*batch;
                q.minimum=need>stock?need-stock:0;
                entry["required_release"]=*q.minimum;
            }
            goals.push_back(move(entry));
            p.receivers.push_back(move(q));
        }
    }

    // These counters are not part of Problem. They are read after solving.
    J verify(const Result& r){
        J items=J::array();
        vector<optional<Units>> releases(p.initial.size());
        for(size_t k=0;k<keys.size();++k){
            const auto& key=keys[k];
            J rows=J::array();
            Units sum=0;
            bool observed=true;
            for(size_t i=0;i<store.hands.size();++i){
                const auto h=store.hands[i];
                const auto cell=i*p.materials+k;
                const auto& box=r.pooled[cell];
                J arm={{"arm",h},{"destination",g.arms.at(h).to},{"hand_limit",p.limit[i]},
                       {"initial",p.initial[cell]},{"pooled_pick",J::array({box.low,*box.high})},
                       {"picked",interval(r.picked[cell])},{"released",interval(r.released[cell])}};
                auto& a=w.hand(h,false);
                auto& b=w.hand(h,true);
                if(a.contains("picked")&&b.contains("picked")&&a.contains("released")&&
                   b.contains("released")&&b.contains("held")){
                    const Units x=w.change(h,"picked",key),y=w.change(h,"released",key);
                    const Units final=amount(b,"held",key);
                    ensure(final<=p.limit[i]&&x+p.initial[cell]==final+y,"competition_hand_balance");
                    ensure(contains(r.picked[cell],x)&&contains(r.released[cell],y),"competition_observation");
                    sum+=x;
                    releases[cell]=y;
                    arm["observed"]={{"picked",x},{"released",y}};
                }else observed=false;
                rows.push_back(move(arm));
            }
            ensure(!observed||sum==totals[k],"competition_pick_total");
            items.push_back({{"material",key},{"total_pick",totals[k]},{"outlets",move(rows)},
                             {"verification",observed?"within_bounds":"not_observed"}});
        }
        bool allKnown=true,allMet=true;
        for(size_t i=0;i<goals.size();++i){
            auto& goal=goals[i];
            auto y=r.received[i];
            goal["released"]=interval(y);
            const auto upper=(y.high+goal.at("input_initial").get<Units>())/goal.at("batch").get<Units>()+1;
            goal["completion_upper"]=upper;
            const auto& q=p.receivers[i];
            if(all_of(q.cells.begin(),q.cells.end(),[&](size_t cell){return releases[cell].has_value();})){
                Units actual=0;
                for(auto cell:q.cells)actual+=*releases[cell];
                ensure(contains(y,actual),"competition_receipt");
                goal["observed_release"]=actual;
                if(q.minimum&&actual<*q.minimum)allMet=false;
            }else if(q.minimum)allKnown=false;
            const auto v=store.targets[i]->receiver;
            auto& a=sample(w.before,"machines",v);
            auto& b=sample(w.after,"machines",v);
            if(a.contains("finished")&&b.contains("finished")){
                auto done=countOf(b.at("finished"))-countOf(a.at("finished"));
                ensure(done>=0&&Units(done)<=upper,"competition_completions");
                goal["observed_completed"]=done;
            }
        }
        ensure(r.joint!=Joint::All||allMet,"competition_joint_lower");
        ensure(r.joint!=Joint::None||!allKnown||!allMet,"competition_joint_upper");
        return items;
    }
};

J analyze(const Installed& g,const Store& store,const Span& w,const J& trace,Budget& budget){
    J row={{"source",store.id},{"hands",store.hands}};
    try{
        if(!budget.work){row["truncated"]=true;return row;}
        const auto& log=trace.at("competition").at(to_string(store.id));
        Local local(g,store,w);
        local.inputs(trace,log);
        local.demands();
        const auto r=solve(local.p,budget);
        row["pulses"]=local.p.pulses.size();
        row["work"]=r.work;
        row["peak_states"]=r.peakStates;
        row["truncated"]=r.truncated;
        if(!r.picked.empty()){
            row["items"]=local.verify(r);
            row["receivers"]=move(local.goals);
            row["joint_receipts"]=outcome(r.joint);
        }
    }catch(const exception& e){row["unresolved"]=e.what();}
    return row;
}
} // namespace

J outletSchedule(const Installed& g,const J& trace){
    ensure(trace.contains("competition"),"missing_competition");
    auto& endpoints=trace.at("samples");
    map<Id,Store> stores;
    for(auto& [h,a]:g.arms)
        if(g.machines.contains(a.from)||trace.at("competition").contains(to_string(a.from))){
            auto& pool=stores[a.from];
            pool.id=a.from;
            pool.hands.push_back(h);
        }
    erase_if(stores,[](const auto& pair){return pair.second.hands.size()<2;});
    for(auto& [h,a]:g.arms)if(stores.contains(a.to))stores.at(a.to).feeds.push_back(h);
    for(auto& c:g.cuts){
        if(!c.other.empty()||c.monitored.empty())continue;
        const auto u=g.arms.at(c.monitored.front()).from;
        // A shared consumer with another possible source has no assigned
        // quota on this store. Its individual arms are still in the model.
        if(stores.contains(u)&&all_of(c.monitored.begin(),c.monitored.end(),
             [&](Id h){return g.arms.at(h).from==u;}))stores.at(u).targets.push_back(&c);
    }
    Budget budget{maxBytes,maxBytes};
    auto window=[&](const J& a,const J& b){
        J rows=J::array();
        for(auto& [u,s]:stores)rows.push_back(analyze(g,s,{a,b},trace,budget));
        return J{{"start_tick",a.at("tick")},{"end_tick",b.at("tick")},{"stores",move(rows)}};
    };
    J result={{"scope","observed_pulses"},{"windows",J::array()}};
    result["total"]=window(endpoints.front(),endpoints.back());
    for(size_t i=1;i<endpoints.size();++i)result["windows"].push_back(window(endpoints[i-1],endpoints[i]));
    result["work"]=maxBytes-budget.work;
    return result;
}
} // namespace fcc::service
