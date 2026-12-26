#include "logistics_reference.hpp"
#include "junction_reference.hpp"
#include "placement/transport_bound.hpp"
#include "search/domain.hpp"
#include "routing/ordered_bus.hpp"
#include "routing/station_partitions.hpp"
#include "routing/supply_groups.hpp"
#include "routing/supply_plan.hpp"
#include <array>
#include <bit>
#include <iostream>
#include <stdexcept>
#include <string>

void referencePlant();

namespace {
using namespace reference;
void check(bool valid,const std::string& why){if(!valid)throw std::runtime_error(why);}

// The transport matrix is integral at a vertex. If each required edge
// occurs in some feasible table, summing one such vertex per edge pays
// at least one unit on each. Conversely divide that sum by the edge count.
// Hall inequalities on the residual integer problem are an independent
// exact test, with no solver tolerance or forest traversal involved.
bool positiveSupport(Row a,Row b,unsigned mask){
    int scale=std::popcount(mask);
    if(!scale)return false;
    for(auto& q:a)q*=scale;
    for(auto& q:b)q*=scale;
    for(size_t e=0;e<a.size()*b.size();++e)if(mask>>e&1u)
        if(--a[e/b.size()]<0||--b[e%b.size()]<0)return false;
    for(unsigned rows=1;rows<(1u<<a.size());++rows){
        unsigned targets=0;
        int extra=0;
        for(size_t i=0;i<a.size();++i)if(rows>>i&1u){
            extra+=a[i];
            targets|=mask>>(i*b.size());
        }
        for(size_t j=0;j<b.size();++j)if(targets>>j&1u)extra-=b[j];
        if(extra>0)return false;
    }
    return true;
}

// Reconstruct every forest by removing a leaf. The reverse operation
// allocates the smaller remaining margin. Compute the minimum cover of
// every support by distinct forests, not a count of greedy traversals.
std::pair<int,Row> forestCovers(Row a,Row b){
    std::set<unsigned> forests;
    auto grow=[&](auto& self,unsigned mask)->void{
        bool complete=true;
        for(size_t i=0;i<a.size();++i)if(a[i]){
            complete=false;
            for(size_t j=0;j<b.size();++j)if(b[j]){
                int q=std::min(a[i],b[j]);
                a[i]-=q;b[j]-=q;
                self(self,mask|(1u<<(i*b.size()+j)));
                a[i]+=q;b[j]+=q;
            }
        }
        if(complete)forests.insert(mask);
    };
    grow(grow,0);
    Row count(size_t{1}<<(a.size()*b.size()),-1);
    count[0]=0;
    for(unsigned tree:forests)for(unsigned m=0;m<count.size();++m)if(count[m]>=0){
        auto& cost=count[m|tree];
        if(cost<0||cost>count[m]+1)cost=count[m]+1;
    }
    return {int(forests.size()),std::move(count)};
}

void supplySupports(){
    auto checkMargins=[](const Row& a,const Row& b){
        auto [trees,closure]=forestCovers(a,b);
        int n=int(a.size()),m=int(b.size()),legal=0;
        physical::DecisionProduct links;
        for(int e=0;e<n*m;++e)links.axis(1);
        std::set<unsigned> visited;
        do{
            physical::Transport graph(n,m);
            for(int i=0;i<n;++i)graph.supply(i,a[i]);
            for(int j=0;j<m;++j)graph.demand(j,b[j]);
            unsigned mask=0;
            for(int e=0;e<n*m;++e)if(links.value[e]){
                mask|=1u<<e;
                graph.contact(e/m,e%m,std::min(a[e/m],b[e%m]));
            }
            bool exact=positiveSupport(a,b,mask);
            check(visited.insert(mask).second&&exact==(closure[mask]>0)&&exact==graph.realize(),
                  "positive support, forest union or transport witness mismatch");
            if(!exact)continue;
            ++legal;
            std::vector<double> row(a.begin(),a.end()),col(b.begin(),b.end());
            graph.eachContact([&](int i,int j,double q){
                check(q>0,"lost an active edge");
                row[i]-=q;col[j]-=q;
            });
            auto zero=[](double q){return q==0;};
            check(std::ranges::all_of(row,zero)&&std::ranges::all_of(col,zero),"contact changed a margin");
        }while(links.next());
        check(visited.size()==closure.size(),"contact cursor omitted a mask");
        return std::array{int(visited.size()),legal,trees,std::ranges::max(closure)};
    };
    int cases=0,checked=0,legal=0,trees=0;
    Rows margins;
    for(int x=1;x<=3;++x)for(int y=1;y<=3;++y)for(int z=1;z<=3;++z)margins.push_back({x,y,z});
    for(auto& a:margins)for(auto& b:margins)
        if(std::accumulate(a.begin(),a.end(),0)==std::accumulate(b.begin(),b.end(),0)){
            auto one=checkMargins(a,b);
            ++cases;checked+=one[0];legal+=one[1];trees+=one[2];
        }
    check(cases==141&&checked==72192&&legal==8817&&trees==1404,"3x3 supply reference changed");
    auto unit=checkMargins(Row(4,1),Row(4,1));
    check(unit==std::array{65536,7443,24,6},"4x4 supply cover changed");
    std::cout<<"supply support masks="<<checked<<" legal="<<legal<<" forests="<<trees
             <<" unit supports="<<unit[1]<<" largest cover="<<unit[3]<<'\n';
}

void parallelTransfers(){
    // An unfinished path is not a closed network. Keep both connection
    // obligations until both have their own capacity and endpoint arcs.
    for(int count:{1,2}){
        physical::TransferFlow net;
        double send[]{1.5,.5},take[]{-1.5,-.5};
        if(count==1){send[0]=2;take[0]=-2;}
        for(int i=0;i<count;++i){
            int at=net.tap(-1,0,send[i],2,1);
            net.tap(at,1,take[i],2,1);
        }
        check(net.assign(0.)==(count==2),"parallel paths collapsed into a single capacity");
        if(count==2)check(send[0]==1&&send[1]==1&&take[0]==-1&&take[1]==-1,
                          "parallel flow not conserved separately");
    }
}

void stationPartitions(){
    using physical::StationPartitions;
    using physical::SupplyGroups;
    int checked=0,found=0;
    auto run=[&](Row rate,bool tie,double outlet=0){
        const unsigned n=unsigned(rate.size()),all=(1u<<n)-1;
        std::vector<StationPartitions::Station> rows;
        for(unsigned i=0;i<n;++i)rows.push_back({int(i),double(rate[i]),{int(i)}});
        // Station 2 contracts two previously unrelated inventories.
        if(tie)rows[2].inventories={0,1,2};
        // Exhaust disjoint zero-sum subsets, independent of the label cursor.
        std::set<SupplyGroups> expected,actual;
        SupplyGroups assigned;
        auto fill=[&](auto& self,unsigned left)->void{
            if(!left&&assigned.size()>1)expected.insert(assigned);
            for(auto sub=left;sub;sub=(sub-1)&left){
                if(!(sub&(left&(~left+1)))||(tie&&(sub&7)&&(sub&7)!=7))continue;
                int sum=0;Row g;
                for(unsigned i=0;i<n;++i)if(sub&(1u<<i)){sum+=rate[i];g.push_back(int(i));}
                if(sum<0||sum>outlet)continue;
                assigned.push_back(g);
                self(self,left^sub);
                assigned.pop_back();
            }
        };
        fill(fill,all);
        std::ranges::reverse(rows);
        StationPartitions cursor(std::move(rows),0,outlet);
        size_t work=0;
        check(!cursor.next(work)&&!cursor.done,"a paused search reported infeasibility");
        while(!cursor.done){
            work=1;
            if(auto next=cursor.next(work))check(actual.insert(*next).second,"repeated partition");
        }
        check(expected==actual,"lost a station partition or duplicated an inventory");
        ++checked;found+=int(actual.size());
    };
    for(int n:{4,6,8})for(int mask=0;mask<1<<n;++mask)if(2*std::popcount(unsigned(mask))==n){
        Row rate(n);
        for(int i=0;i<n;++i)rate[i]=(mask>>i)&1?1:-1;
        for(bool tie:{false,true})run(rate,tie);
    }
    for(bool tie:{false,true}){
        run({3,2,1,-2,-1,-1,-2},tie);
        run({5,-1,-2,3,-1,-4},tie);
        run({2,2,-1,-3},tie);
        run({6,6,-3},tie,7.5);
        run({5,3,-2,1,-2,3},tie,7.5);
        run({3,2,1},tie,5);
    }
    StationPartitions cursor({{0,1},{1,1},{2,-1},{3,-1}},0);
    cursor.includeCommon=true;
    SupplyGroups expected[]={{ {0,1,2,3} },{{0,2},{1,3}},{{0,3},{1,2}}};
    int seen=0;
    while(!cursor.done){
        size_t work=1;
        if(auto g=cursor.next(work))check(seen<3&&*g==expected[seen++],"wrong resumed partition");
    }
    check(seen==3,"missed combined or independent supply");
    // Reprice a non-contiguous pair of suppliers. The accounting-only
    // customer must not cause the two delivery paths to be connected.
    Row amounts{5,5,-2,-1};
    auto priced=physical::deliveryGroups({0,1,2,3},[&](int i){return amounts[i];},
        [](int i,int j){return i+j==3?1:10;},0.,nullptr,7.5);
    check(physical::membership(priced)==SupplyGroups{{0,3},{1,2}},
          "a logical demand joined physically independent outlets");
    auto orders=[](bool variable){
        physical::OrderCursor domain;
        domain.cap=7.5;domain.variable=variable;
        for(double q:{5.,5.,-4.,-6.}){
            physical::SupplyStop stop;
            stop.source=q>0;stop.tap(q);
            domain.stops.push_back({int(domain.stops.size()),stop,false});
        }
        std::set<Row> result;
        while(!domain.done){
            size_t work=1;
            if(auto item=domain.next(work))result.insert(item->tracks);
        }
        return result;
    };
    auto fixed=orders(false),open=orders(true);
    check(open.size()==8&&open.contains({0,1,2,3})&&!fixed.contains({0,1,2,3})&&
          std::ranges::includes(open,fixed),"an adjustable traversal inherited a fixed-flow cut");
    std::cout<<"closed station graphs="<<checked<<" partitions="<<found<<'\n';
}

// B5. Enumerate every cut mask directly, restarting the load at zero.
// Independently walk the interval representation, comparing actual cuts.
void outletCuts(){
    size_t orders=0,trials=0,feasible=0,solutions=0;
    for(int n=1;n<=7;++n)for(int code=0;code<(1<<(2*n));++code){
        std::vector<double> a;
        constexpr int value[]={-6,-3,3,6};
        for(int i=0;i<n;++i)a.push_back(value[(code>>(2*i))&3]);
        if(std::ranges::min(a)>=0||std::accumulate(a.begin(),a.end(),0.)<=0)continue;
        ++orders;
        std::set<int> legal,actual;
        for(int mask=0;mask<(1<<(n-1));++mask){
            ++trials;
            double level=0;
            for(int i=0;i<n;++i){
                level+=a[i];
                if(level<0||level>7.5)break;
                if(i+1==n)legal.insert(mask);
                if(mask&(1<<i))level=0;
            }
        }
        physical::OutletCuts cuts(a,7.5);
        auto walk=[&](auto& self,size_t i,int mask)->void{
            for(size_t j=i+1;j<=cuts.last[i];++j){
                if(j==a.size())actual.insert(mask);
                else self(self,j,mask|(1<<(j-1)));
            }
        };
        walk(walk,0,0);
        check(actual==legal,"fixed-order outlet set mismatch");
        auto ends=cuts.witness([](size_t){return true;});
        check(ends.empty()==legal.empty(),"lost the outlet witness");
        if(!ends.empty()){
            int mask=0;
            for(auto j:ends)if(j<a.size())mask|=1<<(j-1);
            check(ends.back()==a.size()&&legal.contains(mask),"illegal recovered cuts");
        }
        feasible+=!legal.empty();solutions+=legal.size();
    }
    physical::OutletCuts tied({6,-3,6},7.5);
    check(tied.witness([](size_t j){return j!=2;}).empty(),"split a shared inventory");
    // A zero tail closes an internal path, not an outlet. Reapply a
    // fixed number of positive tails to the same interval DAG. A second
    // pass makes stations 0 and 2 share an inventory.
    std::vector<double> flow{3,3,-3,3};
    physical::OutletCuts variable(flow,7.5);
    auto count=[&](int wanted,bool shared){
        auto solve=[&](auto& self,size_t i,int left)->int{
            if(i==flow.size())return left==0;
            int ways=0;
            double tail=0;
            for(size_t j=i+1;j<=variable.last[i];++j){
                tail+=flow[j-1];
                if(!shared||j>=3)ways+=self(self,j,left-int(tail>0));
            }
            return ways;
        };
        return solve(solve,0,wanted);
    };
    check(count(1,false)==1&&count(2,false)==3&&count(3,false)==0&&
          count(1,true)==1&&count(2,true)==1,"outlet count or inventory lock was fixed in advance");
    check(orders==9645&&trials==533384&&feasible==3081&&solutions==10007,"B5 reference totals changed");
    std::cout<<"outlet orders="<<orders<<" trials="<<trials<<" feasible="<<feasible<<" cuts="<<solutions<<'\n';
}

void orderedBus(){
    using physical::OrderedBus;
    using Cost=OrderedBus::Cost;
    std::array positions{0,1,2,10,11,12};
    auto sample=OrderedBus::solve(positions.size(),[&](size_t i,size_t end){
        Cost cost=4;
        for(size_t j=i;j<end;++j)cost+=positions[j]-positions[i];
        return cost;
    });
    check(sample&&sample->cost==14&&sample->starts==std::vector<size_t>{0,3},"ordered bus example changed");
    // Independent oracle. Every cut is a separate bit. Both missing
    // intervals and ties in the price must be handled before backtracking.
    for(size_t n=1;n<=9;++n)for(size_t trial=0;trial<32;++trial){
        auto price=[&](size_t i,size_t end)->std::optional<Cost>{
            auto x=(trial+5*i+13*end+7*i*end)%23;
            if(trial==0||x%4==0)return {};
            return Cost(x%7);
        };
        std::optional<std::pair<Cost,size_t>> exact;
        for(unsigned mask=0;mask<(1u<<(n-1));++mask){
            size_t start=0;Cost value=0;
            for(size_t j=1;j<=n;++j)if(j==n||(mask&(1u<<(j-1)))){
                auto g=price(start,j);
                if(!g)break;
                value+=*g;start=j;
            }
            if(start==n){
                std::pair<Cost,size_t> rank{value,1+std::popcount(mask)};
                if(!exact||rank<*exact)exact=rank;
            }
        }
        auto solution=OrderedBus::solve(n,price);
        check(bool(solution)==bool(exact),"lost or invented a partition");
        if(!solution)continue;
        auto& cuts=solution->starts;
        check(std::pair{solution->cost,cuts.size()}==*exact&&cuts.at(0)==0,
              "ordered partition disagrees with exhaustive pricing");
        Cost replay=0;cuts.push_back(n);
        for(size_t i=1;i<cuts.size();++i){
            check(cuts[i-1]<cuts[i],"empty or reversed bus group");
            replay+=price(cuts[i-1],cuts[i]).value();
        }
        check(replay==solution->cost,"wrong predecessor in bus reconstruction");
    }
    size_t calls=0;
    auto large=OrderedBus::solve(20,[&](size_t i,size_t j){++calls;return 7+(j-i)*(j-i);});
    check(large&&calls==210,"bus priced the same interval twice");
}

struct Counts {
    int all=0,feasible=0,multiple=0;
    std::array<int,3> disconnected{};
    bool operator==(const Counts&)const=default;
};

// Section 5 of the mathematical study. Enumerate boxes, not random seeds.
// The bitset is indexed by actual integer witnesses (at most 24 in this suite).
Counts capacities(int n,int q){
    auto tables=flows(Row(n,q),Row(n,q));
    check(!tables.empty()&&tables.size()<=32,"reference requires 1..32 integer witnesses");
    std::vector<std::array<unsigned,3>> moves(tables.size());
    for(size_t i=0;i<tables.size();++i)for(size_t j=0;j<tables.size();++j){
        int k=ring(tables[i],tables[j],n);
        if(k)for(int d=k/2;d<=n;++d)moves[i][d-2]|=1u<<j;
    }
    Counts stats;
    Row cap(n*n);
    std::vector<bool> support(cap.size());
    do{
        ++stats.all;
        unsigned valid=0;
        std::fill(support.begin(),support.end(),false);
        for(size_t i=0;i<tables.size();++i){
            auto& x=tables[i];
            if(!std::equal(x.begin(),x.end(),cap.begin(),std::less_equal<int>{}))continue;
            valid|=1u<<i;
            for(size_t e=0;e<x.size();++e)if(x[e])support[e]=true;
        }
        physical::Transport t(n,n);
        for(int i=0;i<n;++i){
            t.supply(i,q);t.demand(i,q);
            for(int j=0;j<n;++j)if(cap[i*n+j])t.contact(i,j,cap[i*n+j]);
        }
        check((t.solve(0)==n*q)==bool(valid),"wrong transport feasibility in box "+std::to_string(stats.all));
        if(valid){
            ++stats.feasible;
            // Integral margins and capacities imply integral vertices. The
            // union of their supports is attainable by a convex combination.
            for(int e=0;e<n*n;++e)if(cap[e])
                check(t.activate(e/n,e%n)==support[e],"wrong support on a selected contact");
            std::vector<double> sent(n),taken(n);
            for(int e=0;e<n*n;++e){
                double amount=t.flow(e/n,e%n);
                check(amount>=0&&amount<=cap[e]&&(amount>0)==support[e],"lost a previously opened contact");
                sent[e/n]+=amount;taken[e%n]+=amount;
            }
            check(sent==std::vector<double>(n,q)&&taken==sent,"activation changed a marginal");
        }
        if(std::popcount(valid)>1){
            ++stats.multiple;
            for(int d=0;d<n-1;++d){
                unsigned pending=1u<<std::countr_zero(valid),seen=0;
                while(pending){
                    int i=std::countr_zero(pending);
                    seen|=1u<<i;
                    pending=(pending|moves[i][d])&valid&~seen;
                }
                if(seen!=valid)++stats.disconnected[d];
            }
        }
        int e=0;
        while(e<n*n&&cap[e]==q)cap[e++]=0;
        if(e==n*n)break;
        ++cap[e];
    }while(true);
    std::cout<<"transport n="<<n<<" q="<<q<<" boxes="<<stats.all<<" feasible="<<stats.feasible
             <<" multiple="<<stats.multiple<<" disconnected at 4/6/8=";
    for(int i=0;i<3;++i)std::cout<<(i+1<n?std::to_string(stats.disconnected[i]):"-")<<' ';
    std::cout<<'\n';
    return stats;
}

void transportBounds(){
    using physical::TransportBound;
    auto point=[](int x,int y=0){return TransportBound::Box{x,x,y,y};};
    TransportBound line;
    line.add(point(0),2);line.add(point(11),2);
    line.add(point(2),-2);line.add(point(5),-2);
    check(line.lower(0)==16&&line.lower(1024)==16,"one-dimensional cut integral");
    TransportBound diagonal;
    diagonal.add(point(0,0),1);diagonal.add(point(2,2),1);
    diagonal.add(point(0,2),-1);diagonal.add(point(2,0),-1);
    check(diagonal.lower(0)==0&&diagonal.lower(1024)==4,"zero projected balance hid diagonal work");
    TransportBound ab,bc;
    ab.add(point(0),1);ab.add({2,8,0,0},-1);
    bc.add({4,10,0,0},1);bc.add(point(12),-1);
    check(ab.lower(1024)+bc.lower(1024)==4,"independent port envelopes");
    for(int x:{2,8}){
        ab.ports[1]=point(x);bc.ports[0]=point(x+2);
        check(ab.lower(1024)+bc.lower(1024)==10,"correlated pose was lost");
    }
    TransportBound free;
    free.add(point(-100),7);free.add(point(0),1);free.add(point(3),-1);
    check(free.lower(0)<=3&&free.lower(1024)<=3,"unmatched flow charged as a delivery");
    for(double& q:free.rates)q=-q;
    check(free.lower(1024)<=3,"missing imports charged as a delivery");
    // Independent oracle. Integrality gives an optimum on one of these
    // tables for any linear unit costs at the given integer margins.
    auto tables=flows({2,1,1},{1,2,1});
    Row loc{0,1,2,3,4,5};
    int count=0;
    do{
        TransportBound domain;
        for(int i=0;i<6;++i)domain.add(point(loc[i]%3,loc[i]/3),Row{2,1,1,-1,-2,-1}[i]);
        auto exact=[&](){
            int best=1000;
            for(auto& table:tables){
                int w=0;
                for(int k=0;k<9;++k)w+=table[k]*domain.ports[k/3].gap(domain.ports[3+k%3]);
                best=std::min(best,w);
            }
            return best;
        };
        int fixed=exact();
        check(domain.lower(0)<=fixed&&domain.lower(1024)==fixed,"port bound exceeded independent optimum");
        domain.ports[0].include(2,1);
        domain.ports[5].include(0,0);
        int relaxed=exact();
        check(relaxed<=fixed&&domain.lower(0)<=relaxed&&domain.lower(1024)==relaxed,"wider port domain raised bound");
        ++count;
    }while(std::ranges::next_permutation(loc).found);
    std::cout<<"transport bounds="<<count<<" fixed + relaxed, diagonal=4, correlated=4/10\n";
}

void alternatingMoves(){
    using namespace physical;
    for(int n:{3,4,7}){
        std::vector<double> units(n,1.);
        auto allowed=[&](int i,int j){return i==j||j==(i+1)%n;};
        auto price=[](int i,int j){return i==j?0:1;};
        auto a=nearbyDeliveries(units,units,price,0.,allowed);
        auto b=exchangeDeliveries(units,units,a,price,0.,allowed);
        check(int(a.size())==n&&int(b.size())==n,"no complete cyclic exchange");
        Row x(n*n),y(n*n);
        for(auto [i,j,q]:a){check(i==j&&q==1,"wrong initial matching");x[i*n+j]=1;}
        for(auto [i,j,q]:b){check(j==(i+1)%n&&q==1,"unused or forbidden contact");y[i*n+j]=1;}
        check(ring(x,y,n)==2*n,"exchange did not follow the full alternating ring");
        auto missing=[&](int i,int j){return allowed(i,j)&&(i!=0||j==0);};
        check(exchangeDeliveries(units,units,a,price,0.,missing).empty(),"invented return arc");
    }
    // A partly occupied contact has a reverse residual arc. That reverse
    // must never be taken as a return path for the very same contact.
    Transport t(3,3);
    for(int i=0;i<3;++i){
        t.contact(i,i,1.,.75);
        t.contact(i,(i+1)%3,i==1?.625:1.,.25);
    }
    auto edge=t.find(0,1);
    check(t.pivot(edge,0.,.125)==.125&&t.pivot(edge,0.)==.25&&t.pivot(edge,0.)==0.,
          "a partial exchange exceeded a contact bound");
    for(int i=0;i<3;++i)
        check(t.flow(i,i)==.375&&t.flow(i,(i+1)%3)==.625,"changed a gross margin");
    std::cout<<"alternating rings=6,8,14 constrained and fractional OK\n";
}

std::string show(const Row& data){
    std::string s;
    for(int q:data)s+=(s.empty()?"":",")+std::to_string(q);
    return "["+s+"]";
}
void wholeStations(){
    int cases=0,success=0,solutions=0,missed=0,impossible=0;
    for(int n=2;n<=5;++n){
        Row lots(n,1);
        for(;;){
            for(int k=2;k<=std::min(n,3);++k){
                auto exact=allocations(lots,k);
                int total=std::accumulate(lots.begin(),lots.end(),0);
                for(const auto& need:demands(total,k)){
                    physical::SupplyPlan p;
                    for(int i=0;i<n;++i)p.sources.push_back({i,i,-1,double(lots[i])});
                    for(int j=0;j<k;++j)p.add({std::to_string(j)},{n+j,j,n+j,-1,double(need[j]),double(need[j])});
                    auto candidates=p.supports(SIZE_MAX);
                    if(!exact.contains(need)){
                        ++impossible;
                        check(candidates.empty(),"impossible allocation produced a whole-station proposal");
                        continue;
                    }
                    const auto& answers=exact.at(need);
                    ++cases;
                    solutions+=int(answers.size());
                    if(candidates.empty()){
                        if(!missed++)std::cout<<"first missed whole-station request supply="<<show(lots)
                           <<" demand="<<show(need)<<" owner="<<show(*answers.begin())<<'\n';
                        continue;
                    }
                    std::set<Row> observed;
                    for(auto& candidate:candidates){
                        Row owner(n,-1);
                        for(auto& leg:candidate){
                            check(leg.to.size()==1,"crossed whole-station deliveries");
                            for(int i:leg.from){
                                check(owner.at(i)<0,"station assigned twice");
                                owner[i]=leg.to.front()-n;
                            }
                        }
                        check(observed.insert(owner).second,"duplicate whole-station proposal");
                    }
                    check(answers==observed,"whole-station support differs from exact set");
                    ++success;
                }
            }
            int i=0;
            while(i<n&&lots[i]==3)lots[i++]=1;
            if(i==n)break;
            ++lots[i];
        }
    }
    std::cout<<"whole stations feasible="<<cases<<" found="<<success<<" missed="<<missed
             <<" impossible="<<impossible<<" distinct witnesses="<<solutions<<'\n';
    check(cases==10801&&solutions==48132&&impossible==3374&&success==cases,"whole-station coverage regressed");
}

// Structural projection. Keep station order, which leg is the takeoff and
// nesting. Geometry, splitter sites, grade and timing are still open.
void branches(){
    using Plan=physical::SupplyPlan;
    using Signature=std::pair<Row,Rows>;
    int checked=0,feasible=0,proposed=0,legal=0,generated=0;
    for(int n=2;n<=4;++n){
        Row load(n,1);
        for(;;){
            Plan p;
            Row order(n);
            std::iota(order.begin(),order.end(),0);
            for(int j:order)p.add({std::to_string(j)},{j,j,j,-1,double(load[j]),double(load[j])});
            std::set<Signature> exact,offers;
            do{
                for(auto& [cuts,equal]:trees(order,load))if(!cuts.empty()){
                    ++checked;
                    check(p.equalCuts(order,cuts)==equal,"splitter load verification disagrees with the tree");
                    check(p.balanced(order,cuts)==(equal&&cuts.size()+1==order.size()),"incorrect leaf count");
                    if(equal)exact.emplace(order,cuts);
                }
                for(auto& legs:p.binaryOrders(order)){
                    Row ids;
                    for(auto& leg:legs)ids.insert(ids.end(),leg.to.begin(),leg.to.end());
                    auto tree=Plan::tree(legs);
                    Plan::Tree::Mask enabled(tree.spans.size(),true);
                    do{
                        Rows cuts;
                        for(size_t i=0;i<enabled.size();++i)if(enabled[i])cuts.push_back(tree.spans[i]);
                        offers.emplace(ids,move(cuts));
                    }while(tree.next(enabled));
                }
            }while(std::next_permutation(order.begin(),order.end()));
            check(std::ranges::includes(exact,offers),"binary proposal is not a valid equal-flow tree");
            legal+=int(exact.size());generated+=int(offers.size());
            if(!exact.empty()){
                ++feasible;
                if(!offers.empty())++proposed;
                else if(feasible==proposed+1)std::cout<<"first missed balanced loads="<<show(load)
                       <<" first takeoff="<<show(exact.begin()->second.front())<<'\n';
            }
            int i=0;
            while(i<n&&load[i]==3)load[i++]=1;
            if(i==n)break;
            ++load[i];
        }
    }
    std::cout<<"equal cuts checked="<<checked<<" feasible requests="<<feasible
             <<" found="<<proposed<<" legal trees="<<legal<<" generated="<<generated<<'\n';
    check(checked==27882&&feasible==49&&legal==870&&proposed==feasible&&generated==legal,
          "equal-flow tree coverage regressed");
}
}

int main(){
    try{
        check(capacities(3,1)==Counts{512,247,97,{6,0,0}},"3x3 binary reference mismatch");
        check(capacities(3,2)==Counts{19683,8606,5705,{90,0,0}},"3x3 double reference mismatch");
        check(capacities(4,1)==Counts{65536,37823,24791,{3192,72,0}},"4x4 binary reference mismatch");
        orderedBus();
        supplySupports();
        parallelTransfers();
        stationPartitions();
        outletCuts();
        transportBounds();
        alternatingMoves();
        junctionReference();
        wholeStations();
        branches();
        referencePlant();
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
