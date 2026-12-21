#include "placement/dependencies.hpp"
#include "placement/transport.hpp"
#include "routing/supply_order.hpp"
#include "routing/supply_groups.hpp"
#include "search/combinations.hpp"
#include "search/domain.hpp"
#include "search/permutation.hpp"
#include "search/displacements.hpp"
#include <stdexcept>

namespace {
using namespace physical;
void check(bool value,const char* reason){
    if(!value)throw std::runtime_error(reason);
}
void pricedFlow(){
    // A greedy first contact at cost one would leave a cost-ten leg.
    // Rerouting the first unit on the residual network costs four total.
    int costs[2][2]={{1,2},{2,10}};
    auto price=[&](int i,int j){return costs[i][j];};
    auto work=[&](std::vector<double> a,std::vector<double> b){
        double total=0;
        for(auto [i,j,q]:nearbyDeliveries(a,b,price,1e-9)){
            check(q>0,"empty assignment");
            a[i]-=q;b[j]-=q;total+=q*price(i,j);
        }
        for(auto v:{a,b})for(double q:v)check(std::abs(q)<1e-9,"unbalanced proposal");
        return total;
    };
    check(work({1,1},{1,1})==4&&work({1.5,.5},{1,1})==3.5,"froze a local delivery");
    check(nearbyDeliveries({1,1},{2,1},price,1e-9).empty(),"invented a residual input");
}
void balancedRegions(){
    std::vector<int> ids{1,3,5,6,7,8};
    double q[]={0,2,0,2,0,-1,-1,-1,-1};
    int x[]={0,0,0,10,0,1,2,8,9};
    auto rate=[&](int id){return q[id];};
    auto distance=[&](int i,int j){return std::abs(x[i]-x[j]);};
    SupplyGroups local{{1,5,6},{3,7,8}},cross{{1,5,7},{3,6,8}};
    check(membership(deliveryGroups(ids,rate,distance,1e-8))==local,"lost balanced support");
    check(membership(stationExchange(cross,rate,distance,1e-8))==local,"froze a station on its old belt");
    check(!closedGroups({{1,5,6},{3,6,8}},ids,rate,1e-8),"duplicate station at replay");
    check(!closedGroups({{1,5},{3,6,7,8}},ids,rate,1e-8),"invented inter-region transfer");
    q[1]=1.5;q[3]=2.5;
    check(deliveryGroups(ids,rate,distance,1e-8).empty(),"split a shared fractional station");
}
void proposalStream(){
    // A given seed fixes both the permutation and the next search draw.
    std::mt19937 rng(42);
    std::vector<int> empty,one{0},order{0,1,2,3,4,5,6,7,8,9};
    permute(empty,rng);permute(one,rng);permute(order,rng);
    check(order==std::vector<int>{9,0,2,6,7,8,1,4,3,5}&&rng()==1914837113,
          "the search permutation changed its probability stream");
}
void boundaries(){
    Dependencies g(6);
    using Kind=Dependencies::Kind;
    g.add(Kind::Material,"shared",{{0,0,7},{1,1,-3},{1,2,-1},{2,3,-3}});
    g.add(Kind::Inlet,"feed",{{3,4,-2},{4,5,-1}});
    g.add(Kind::Material,"internal",{{1,6,2},{1,7,-2}});
    check(g.boundary({0,1})==std::vector<int>{0}&&g.factors[0].pins.size()==4,
          "a joint boundary was split or taps were netted out");
    check(g.boundary({0,1,2}).empty()&&g.boundary({5}).empty(),"independent groups share a constraint");
    auto order=g.order({0,3,2,4,1,5});
    check(order==std::vector<int>({5,0,1,2,3,4}),"opened a disjoint component before finishing a shared net");
    g.add(Kind::Conflict,"",{{1},{4}});
    check(g.boundary({0,1,2})==std::vector<int>{2},"shared resource did not reopen the boundary");
    std::set<int> region{1};
    auto move=[&](int i,auto include){
        if(i==1){include(0);include(4);}
        if(i==4){include(1);include(3);}
        return true;
    };
    check(Dependencies::close(region,move)&&region==std::set<int>{0,1,3,4}&&
          g.boundary(region)==std::vector<int>{0},"truncated contact closure or forced an unrelated material owner");
    region={1};
    check(!Dependencies::close(region,[&](int i,auto include){return i!=3&&move(i,include);}),
          "contact closure moved through a fixed boundary");
    g.add(Kind::Inlet,"fixed",{{5,6,-4}},true);
    check(g.boundary({5})==std::vector<int>{3},"a single external port disappeared from the boundary");
    std::set<std::set<int>> wider;
    g.grow({0,1},[&](auto groups){wider.insert(groups);});
    check(wider==std::set<std::set<int>>{{0,1,2},{0,1,4}},
          "a new contact fused independent branches or stopped at a fixed region size");
    g.grow({5},[](auto){throw std::runtime_error("external terminal invented a movable neighbor");});
    Dependencies pair(2);
    pair.add(Kind::Material,"mid",{{0,0,1},{1,1,-1}});
    pair.add(Kind::Inlet,"feed",{{0,2,-1}},true);
    wider.clear();
    pair.grow({0},[&](auto groups){wider.insert(groups);});
    check(wider==std::set<std::set<int>>{{0,1}}&&pair.boundary({0,1})==std::vector<int>{1},
          "moving the whole component lost the fixed exterior");
    check(pair.order({0,1})==std::vector<int>{0,1}&&pair.order({1,0})==std::vector<int>{1,0},
          "a unary terminal forced every search start into one order");
    pair.add(Kind::Circuit,"feed",{{1,3,-.5,0},{1,3,-.5,1}},true);
    auto a=pair.separate({0}),b=pair.separate({1});
    check(a.crossing.size()==b.crossing.size()&&a.crossing!=b.crossing&&a.banks!=b.banks,
          "equal cut sizes merged different external constraints");
    auto& pins=pair.factors.at(b.crossing.back()).pins;
    check(pins.size()==2&&pins[0].tap==0&&pins[1].tap==1,
          "one of two identical withdrawals disappeared from the boundary");
}
void cuts(){
    std::vector<int> flows{8,6,4,4};
    flows.resize(15,7);
    std::vector<int> ids;
    for(int i=0;i<int(flows.size());++i)ids.push_back(i);
    auto cut=[&](double need){
        return balancedStations(ids,need,1e-8,[&](int i){return double(flows[i]);});
    };
    auto result=cut(10);
    check(result&&*result==std::vector<int>({1,2}),"a greedy outlet hid a balanced cut");
    std::vector<std::vector<int>> others;
    auto primary=balancedStations(ids,10,1e-8,[&](int i){return double(flows[i]);},8,&others);
    check(primary==result&&others==std::vector<std::vector<int>>{{1,3}},
          "capacity symmetry suppressed a distinct physical cut");
    result=cut(15);
    check(result&&*result==std::vector<int>({0,4}),"lost outlet IDs at a class boundary");
    flows[0]=7;
    result=cut(8);
    check(result&&*result==std::vector<int>({2,3}),"equal amounts cannot erase a second station");
    result=cut(9);
    check(result&&result->empty(),"an imbalanced outlet was accepted");
    CutCursor paused;
    others.clear();
    auto first=balancedStations(ids,15,1e-8,[&](int i){return double(flows[i]);},1,&others,&paused);
    check(first&&!first->empty()&&others.size()==1&&!paused.done,"lost the remaining physical cuts");
    std::set<std::vector<int>> distinct{*first,others.front()};
    while(!paused.done){
        size_t budget=1;
        if(auto next=paused.next(budget))check(distinct.insert(*next).second,"repeated a cut after resuming");
    }
    std::set<std::vector<int>> expected;
    for(int i:ids)if(flows[i]==7)expected.insert({i,2,3});
    check(distinct==expected,"equal-rate alternatives were discarded at a page boundary");
    flows.clear();ids.clear();
    for(int i=0;i<26;++i){ids.push_back(i);flows.push_back(2*(i+1));}
    check(!cut(351),"truncated subset search claimed an exact result");
}
void supply(){
    std::vector<int> ids;
    std::vector<SupplyStop> stops;
    std::map<int,double> planned;
    auto add=[&](double flow){
        ids.push_back(int(ids.size()));
        auto& s=stops.emplace_back();
        s.source=flow>0;s.tap(flow);
        if(flow<0){s.peaks[0]=-flow;planned[0]-=flow;}
    };
    auto order=[&](double cap){
        return capacityOrder(ids,stops,planned,cap,0.,1e-8,[](int a,int b){return std::abs(a-b);});
    };
    for(int flow:{4,5,-9})for(int i=0;i<5;++i)add(flow);
    auto result=order(10);
    check(result&&result->tracks.size()==15,"fixed source orders lost five balanced triples");
    SupplyChoices alternatives{5};
    auto chosen=capacityOrder(ids,stops,planned,10.,0.,1e-8,[](int a,int b){return std::abs(a-b);},&alternatives);
    check(chosen&&chosen->tracks==result->tracks&&alternatives.orders.size()==5&&
          alternatives.orders.front().tracks!=chosen->tracks,"lost physical choices inside a capacity class");
    double load=0;
    std::set<int> seen;
    for(int id:result->tracks){
        load+=stops[id].amount;
        check(seen.insert(id).second&&load>=0&&load<=10,"invalid station on a prefix");
    }
    auto tight=order(8);
    check(load==0&&tight&&tight->tracks.empty(),"ignored peak throughput");
    stops[10].terminal=true;
    result=order(10);
    check(result&&result->tracks.size()==15&&result->tracks.back()==10,"capacity equivalence swallowed the terminal constraint");
    stops[0].high=11;
    result=order(10);
    check(result&&result->tracks.empty(),"a net flow hid an internal overload");
    stops[0].high=4;
    for(int i=0;i<15;++i)stops[i].peaks[i+1]=planned[i+1]=.1;
    check(!order(10),"a truncated order search became a proof");
    ids.clear();stops.clear();planned.clear();
    add(6);add(6);add(-6);add(-6);
    stops[2].peaks[0]=12;stops[3].peaks[0]=12;
    result=order(10);
    check(result&&result->tracks.empty(),"downstream peaks were lost after the last injection");
    stops[2].peaks[0]=6;
    result=order(10);
    check(result&&result->tracks.size()==4&&result->tracks.back()==2,"last withdrawal did not preserve the row cap");
}
// Check the recurrence against physical tap sequences, without using the
// DP's per-station prefix summaries to decide which permutations fit.
void permutations(){
    std::vector<std::vector<int>> taps{{4,-1},{2},{3},{-2},{-1,-2},{-3}};
    std::vector<int> ids{0,1,2,3,4,5};
    std::vector<SupplyStop> stops(ids.size());
    for(int id:ids){
        stops[id].source=id<3;
        for(int q:taps[id])stops[id].tap(q);
    }
    stops[3].peaks[0]=4;stops[4].peaks[0]=4;stops[5].peaks[1]=3;
    for(int terminal:{-1,3,5})for(int inlet:{0,1})for(int cap=3;cap<=9;++cap){
        for(int id:ids)stops[id].terminal=terminal==id;
        auto legal=[&](const std::vector<int>& route){
            if(terminal>=0&&route.back()!=terminal)return false;
            int level=inlet,sources=3,first=8,second=3;
            for(int id:route){
                for(int q:taps[id]){
                    level+=q;
                    if(level<0||level>cap)return false;
                }
                if(id<3)--sources;
                else if(id==5)second=0;
                else first-=4;
                if(!sources&&inlet+std::min(5,first)+second>cap)return false;
            }
            return true;
        };
        auto route=ids;
        std::set<std::vector<int>> all,returned;
        do{if(legal(route))all.insert(route);}while(std::next_permutation(route.begin(),route.end()));
        bool found=!all.empty();
        SupplyChoices alternatives{720};
        auto result=capacityOrder(ids,stops,{{0,5},{1,3}},cap,inlet,1e-8,[](int a,int b){return std::abs(a-b);},&alternatives);
        check(result&&found==!result->tracks.empty(),"capacity result disagrees with permutations");
        if(found)check(std::ranges::is_permutation(ids,result->tracks)&&legal(result->tracks),
                       "invalid capacity witness");
        if(found)returned.insert(result->tracks);
        for(auto& path:alternatives.orders)
            check(returned.insert(path.tracks).second,"duplicate station witness");
        check(returned==all,"lost a route with a different prefix or the same terminal");
        OrderCursor cursor;
        cursor.planned={{0,5},{1,3}};
        cursor.inlet=cursor.residual=inlet;cursor.cap=cap;cursor.tolerance=1e-8;
        for(int id:ids)cursor.stops.push_back({id,stops[id],false});
        returned.clear();
        while(!cursor.done){
            size_t budget=3;
            if(auto v=cursor.next(budget))
                check(returned.insert(v->tracks).second,"resumed a prefix twice");
        }
        check(returned==all,"pausing the physical walk lost a feasible prefix");
    }
}
void orientations(){
    OrderCursor cursor;
    cursor.cap=5;cursor.tolerance=1e-8;
    for(int id:{3,5,9}){
        SupplyStop q;
        q.source=id!=9;
        if(id==3){q.tap(4);q.tap(-1);}
        else q.tap(id==5?2:-5);
        cursor.stops.push_back({id,q,id==3});
    }
    std::set<std::pair<std::vector<int>,std::set<int>>> found;
    while(!cursor.done){
        size_t budget=1;
        if(auto next=cursor.next(budget))found.emplace(next->tracks,next->reversed);
    }
    check(found==decltype(found){{{3,5,9},{}},{{5,3,9},{3}}},
          "two orientations with the same net change hid opposite prefix violations");
}
void combinations(){
    {
        Combinations walk;
        walk.addAxis();walk.addAxis();walk.addAxis();
        auto first=walk.next()->values;
        walk.expand(walk.next(),true,true,true);
        auto before=walk.pending.size();
        check(walk.redirect(first,{2})&&walk.next()->values==Combinations::Values{{0,1},{2,1}}&&
              walk.pending.size()==before,"backtracking dropped an unrelated axis or erased pending siblings");
    }
    // Neither single change makes the factory feasible. A failed node
    // must still open its joint children. The current prefix can be saved.
    for(auto count:std::vector<std::vector<int>>{{1,1},{2,0,3},{3,2,1},{1,2,3}}){
        Combinations walk;
        for(size_t i=0;i<count.size();++i)walk.addAxis();
        std::set<std::vector<int>> found;
        std::vector<int> zero(count.size());
        found.insert(zero);
        while(!walk.pending.empty()){
            auto head=walk.pending.begin();
            auto [axis,value]=head->values.back();
            bool available=int(value)<=count[axis];
            if(available){
                auto assignment=zero;
                for(auto [i,q]:head->values)assignment[i]=int(q);
                check(found.insert(assignment).second,"joint assignment repeated");
                if(count.size()==2&&found.size()<4)
                    check(assignment!=count,"unfair joint expansion");
            }
            walk.expand(head,available,available,true);
        }
        size_t total=1;
        for(int n:count)total*=n+1;
        check(found.size()==total&&found.contains(count),"failed single edits hid the joint solution");
    }
}
void domains(){
    for(auto caps:{std::vector<size_t>{}, {0,0}, {2,0,3}, {1,1,1}, {3,2,1,2}}){
        DecisionProduct cursor;
        std::set<std::vector<size_t>> expected,seen;
        std::vector<size_t> tuple;
        auto exact=[&](auto&& self){
            if(tuple.size()==caps.size()){expected.insert(tuple);return;}
            for(size_t i=0;i<=caps[tuple.size()];++i){
                tuple.push_back(i);self(self);tuple.pop_back();
            }
        };
        exact(exact);
        for(auto cap:caps)cursor.axis(cap);
        std::mt19937 rng(17);
        do{
            check(expected.contains(cursor.draw(rng)),"random proposal escaped the legal domain");
            check(seen.insert(cursor.value).second,"product resumed with a duplicate");
            check(cursor.done()==(seen==expected),"a pending choice was discarded");
            // Reject every isolated change. No success signal is needed
            // to resume the product or to reach a joint assignment.
        }while(cursor.next());
        check(expected==seen&&!cursor.next(),"lost combinations across a page boundary");
    }
    DecisionProduct large;
    for(int i=0;i<100;++i)large.axis(1);
    for(int i=0;i<100;++i)check(large.next()&&large.value[i]==1,"overflow in a large cut domain");
}
void propagatedMoves(){
    // Five occupants in a bent corridor. Vacating its first cell forces
    // the positions of the next four, even though the chain turns twice.
    Displacements path;
    for(int i=0;i<5;++i)path.axis(1);
    size_t work=5;
    check(path.next({0,1,2,3,4,-1},[](int i,int,auto test){return test(i+1);},work)
          &&path.path.size()==5&&!work,"forced displacement was postponed behind unrelated choices");
    // Include a cycle, fixed obstacle, forbidden target pair and several
    // distinct poses with the same footprint. Compare to the full product.
    const std::vector<int> owners{0,0,1,2,2,3,-1,-1,4};
    const std::vector<std::vector<std::vector<int>>> poses{
        {{0,1},{1,2},{2,3},{6,7}},{{2},{1},{5},{6}},
        {{3,4},{4,5},{7,8},{3,6}},{{5},{3},{2},{3}}};
    std::set<std::vector<size_t>> expected,found;
    DecisionProduct all;
    Displacements walk;
    for(auto& p:poses){all.axis(p.size()-1);walk.axis(int(p.size()-1));}
    while(all.next()){
        std::set<int> cells{8};
        bool ok=true;
        for(size_t i=0;i<poses.size();++i)
            for(int q:poses[i][all.value[i]])ok&=cells.insert(q).second;
        if(ok)expected.insert(all.value);
    }
    auto visit=[&](int i,int k,auto test){
        for(int q:poses[i][k+1])if(!test(q))return false;
        return true;
    };
    while(!walk.done()){
        work=1;
        if(!walk.next(owners,visit,work))continue;
        std::vector<size_t> changed(poses.size());
        for(auto [i,k]:walk.path)changed[i]=k+1;
        check(found.insert(changed).second,"duplicate forced assignment after resuming");
    }
    check(!expected.empty()&&found==expected,"propagation changed the set of feasible final positions");
}
void resumedCapacity(){
    StationFacts facts{{},{},0,1e-8};
    std::vector<int> ids;
    for(int i=1;i<=15;++i){
        ids.push_back(30-i);
        SupplyStop s;
        s.source=i<15;s.tap(s.source?i:-105);
        facts.stops.push_back(s);
    }
    check(!capacityOrder(ids,facts.stops,facts.planned,105,0,1e-8,[](int,int){return 1;}),
          "fixture did not reach the class limit");
    CapacitySearch cache;
    size_t budget=3;
    auto first=cache.resume(facts,105,ids,budget);
    check(!first&&!cache.excludes(facts,105)&&cache.incomplete.size()==1,"paused search became infeasible");
    budget=200;
    auto result=cache.resume(facts,105,ids,budget);
    check(result&&result->tracks==ids&&cache.incomplete.empty(),"lost physical IDs on a later page");
    budget=1;
    check(!cache.resume(facts,103,ids,budget),"too little work closed a tighter lane");
    budget=1;
    check(!cache.resume(facts,105,ids,budget),"too little work closed a wider lane");
    cache.remember(facts,104.);
    cache.remember(facts,102.);
    check(cache.excludes(facts,103)&&!cache.excludes(facts,105)&&cache.learned==1&&
          cache.incomplete.size()==1&&cache.incomplete.begin()->first.second==105,
          "wider lane inherited a tighter cut or a weaker proof replaced it");
    facts.stops[0].low=-1;
    check(!cache.excludes(facts,103),"station net rate replaced its oriented prefix");
}
}
int main(){
    pricedFlow();
    balancedRegions();
    proposalStream();
    boundaries();
    cuts();
    supply();
    permutations();
    orientations();
    combinations();
    domains();
    propagatedMoves();
    resumedCapacity();
}
