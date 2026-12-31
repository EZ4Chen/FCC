#include "installed.hpp"
#include <fcc/batch.hpp>
#include <limits>

namespace fcc::service {
namespace {
const J& machine(const J& start,Id i){return sample(start,"machines",i);}
bool idle(const J& start,Id i){
    const auto& m=machine(start,i);
    return m.at("active")==false&&countOf(m.at("finished"))==0;
}
Tick plusCount(Tick total,Tick n){
    ensure(n<=numeric_limits<Tick>::max()-total,"inventory_range");
    return total+n;
}

// For a private item path, everything produced but not yet incorporated
// into a completed downstream batch must fit somewhere on this path.
// Giving this material every slot is optimistic, never a guaranteed capacity.
optional<Tick> room(const Installed& g,const Cut& c,const J& trace,
                    const map<Id,const J*>& rows,Tick take){
    const auto source=*c.sources.begin();
    for(auto h:g.machines.at(source).outgoing)
        if(g.arms.at(h).to!=c.receiver)return nullopt;
    const auto& a=*rows.at(source);
    const auto& b=*rows.at(c.receiver);
    if(!a.contains("output_slots")||!b.contains("input_slots")||!trace.contains("stacks")||
       !trace.at("stacks").contains(c.material))return nullopt;
    // Each factor is checked as uint32. Widen before multiplying and
    // check the sum separately, even for very large modded inventories.
    const Tick stack=countOf(trace.at("stacks").at(c.material));
    const Tick out=countOf(a.at("output_slots")),in=countOf(b.at("input_slots"));
    if(!out||!in||!stack)return nullopt;
    Tick n=plusCount(out*stack,in*stack);
    for(auto h:c.monitored)n=plusCount(n,g.arms.at(h).hand);
    return plusCount(n,take); // one in-process batch at the consumer
}
} // namespace

J startup(const Installed& g,const J& trace,const J& report){
    const auto& initial=trace.at("initial");
    auto origin=countOf(initial.at("tick"));
    map<Id,const J*> rows;
    for(auto& m:trace.at("machines"))rows.emplace(m.at("id").get<Id>(),&m);
    map<Id,size_t> index;
    map<Id,map<string,Count>> receipts;
    vector<Action> actors;
    vector<Inventory> stores;
    J graph=J::array(),first=J::array();
    for(const auto& [id,m]:g.machines){
        // Observed availability can only delay the first possible completion.
        // Do not invent a positive lag or a maximum response from rated speed.
        Count ready=origin;
        const auto& row=*rows.at(id);
        if(idle(initial,id)&&row.contains("ready")){
            for(const auto& [key,n]:m.input){
                if(!n||!row.at("ready").contains(key))continue;
                auto t=countOf(row.at("ready").at(key));
                ensure(t>=origin,"receipt_before_initial");
                receipts[id][key]=t;
                ready=max(ready,t);
            }
        }
        index.emplace(id,actors.size());
        actors.push_back({0,nullopt,static_cast<Tick>(ready)});
    }
    for(auto& c:g.cuts){
        // Material precedence remains necessary if the writer also feeds
        // other consumers. Reverse vacancy edges do not survive that relaxation.
        if(c.sources.size()!=1||!c.other.empty())continue;
        auto u=*c.sources.begin(),v=c.receiver;
        if(!idle(initial,u)||!idle(initial,v))continue;
        Tick give=g.machines.at(u).output.at(c.material);
        Tick take=g.machines.at(v).input.at(c.material);
        Tick q=amount(machine(initial,u),"output",c.material)+amount(machine(initial,v),"input",c.material);
        for(auto h:c.monitored){
            auto& hand=sample(initial,"arms",h);
            ensure(!hand.value("unknown",false),"unidentified_item");
            const auto held=amount(hand,"held",c.material);
            ensure(held<=g.arms.at(h).hand,"hand_balance");
            q=plusCount(q,held);
        }
        auto cap=room(g,c,trace,rows,take);
        if(cap&&*cap<q)throw invalid_argument("initial_inventory");
        stores.push_back({index.at(u),index.at(v),give,take,q,cap});
        J edge={{"writer",u},{"reader",v},{"material",c.material},{"give",give},{"take",take},
                {"initial",q},{"required_first",required(1,take,q,give)}};
        if(cap){
            edge["capacity_upper"]=*cap;
            edge["vacant_upper"]=*cap-q;
            // This is a necessary capacity test on the relaxed single
            // inventory. It does not assert liveness of the real path.
            edge["isolated_capacity_test"]=sustainableInIsolation(stores.back())?
                "not_excluded":"insufficient_even_at_upper";
        }
        graph.push_back(move(edge));
    }
    // Bound auxiliary memory independently of the layout search. In
    // particular, growing rank recurrences cannot consume the compiler budget.
    const auto times=propagate(actors,stores,vector<size_t>(actors.size(),1),workForBytes(maxBytes));
    J result={{"scope","observed_startup"},{"dependencies",move(graph)},{"work",times.work},
              {"response","unproven"},{"truncated",times.truncated}};
    if(times.truncated)return result;
    for(auto [id,i]:index){
        const auto& t=times.events.at(i).front();
        J entry={{"entity",id},{"first_ingredient_receipts",receipts[id]},{"latest",nullptr}};
        if(t.earliest)entry["not_before"]=*t.earliest;
        // Live observations have tick resolution. An abstract causal cycle
        // without proven intra-tick order is not a physical stall verdict.
        else entry["unresolved"]="event_order_cycle";
        if(report.contains("first")&&report.at("first").contains("finished")){
            const auto& log=report.at("first").at("finished");
            if(log.contains(to_string(id))){
                const auto tick=countOf(log.at(to_string(id)));
                entry["observed"]=tick;
                if(!t.earliest||static_cast<Tick>(tick)<*t.earliest){
                    entry.erase("not_before");
                    entry["unresolved"]="inconsistent_startup";
                }
            }
        }
        first.push_back(move(entry));
    }
    result["first"]=move(first);
    return result;
}
} // namespace fcc::service
