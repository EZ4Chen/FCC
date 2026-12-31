#pragma once
#include "placement/layout.hpp"
#include "routing/branch.hpp"
#include "routing/ordered_bus.hpp"
#include "search/domain.hpp"
#include <memory>

namespace physical {

// Choose an aisle from the measured endpoints, not a prescribed number
// of belts or a machine pitch. Project consumers onto each feasible axis.
// Between two junctions the router still owns bends, tunnels and grades.
struct Aisle {
    int saving=0;
    vector<ForkSite> sites;
    int circuit=-1,first=-1;
    SupplyBranches install(vector<vector<int>>& chains)const{
        SupplyBranches branches;
        for(auto& v:sites)branches.emplace(v.index(),v);
        // A grouped proposal is already in the parent's traversal.
        // Only projected single stations may have been permuted.
        if(sites.size()>1&&ranges::all_of(sites,[](auto& v){return v.count==1;})){
            auto& chain=chains.at(circuit);
            auto cursor=ranges::find(chain,first);
            for(auto& v:sites){
                require(cursor!=chain.end()&&!forksAt(branches,*cursor).empty(),"non-contiguous supply bus");
                *cursor++=v.track;
            }
        }
        return branches;
    }
};

// Estimate construction on one fixed L-shaped trunk. A group pays for
// one branch and one grade for its aggregate draw. Endpoint positions
// and local station belts are fixed. Footprints and competing routes
// are deliberately left for joint realization, never used as a proof.
inline optional<OrderedBus> groupWithdrawals(const Problem& p,const FactoryState& s,
        span<const SupplyCut> run,Point corner){
    auto& c=s.circuits[run.front().circuit];
    auto& belt=p.hw.belts.at(c.tier);
    OrderedBus::Cost setup=p.hw.prices.at(belt.splitter)-p.hw.prices.at(belt.name);
    Point a=run.front().a,b=run.back().b;
    vector<double> rate{0};
    vector<OrderedBus::Cost> path{0},entry;
    auto offset=[](Point q,Point u,Point v){return (distance(q,u)+distance(q,v)-distance(u,v))/2;};
    for(size_t i=0;i<run.size();++i){
        auto& t=s.tracks[run[i].track];
        auto head=t.start();
        rate.push_back(rate.back()-t.rate());
        entry.push_back(min(offset(head,a,corner),offset(head,corner,b)));
        if(i){
            Point prev=s.tracks[run[i-1].track].taps.back().p;
            path.push_back(path.back()+max(0,distance(prev,head)-1));
        }
    }
    return OrderedBus::solve(run.size(),[&](size_t i,size_t end)->optional<OrderedBus::Cost>{
        int tier=p.hw.tier(c.key,rate[end]-rate[i],c.input>0);
        if(tier>c.tier)return nullopt;
        auto length=entry[i]+path[end-1]-path[i];
        return setup+length*p.hw.prices.at(p.hw.belts.at(tier).name);
    });
}

inline void planAisles(const Problem& p,const FactoryState& s,const Board& board,
                const vector<SupplyCut>& cuts,size_t begin,size_t end,vector<Aisle>& choices,
                const vector<size_t>& groups={}){
    auto a=cuts[begin].a,b=cuts[end-1].b;
    size_t count=groups.empty()?end-begin:groups.size();
    int serial=0;
    for(size_t j=begin;j<end;++j){
        auto& t=s.tracks[cuts[j].track];
        serial+=distance(cuts[j].a,t.start());
    }
    serial+=distance(s.tracks[cuts[end-1].track].end(),b);
    auto& c=s.circuits[cuts[begin].circuit];
    auto project=[](Point v,Point axis){return v.x*axis.x+v.y*axis.y;};
    for(int d=0;d<4;++d){
        auto along=delta[d],across=delta[(d+1)%4];
        int span=project(b-a,along);
        // Input, splitter and onward belt each need their own tile.
        if(span<3*int(count)-1)continue;
        // Project only the consecutive withdrawals of this proposed trunk.
        // Compare to the unmodified serial traversal, and never reorder
        // across a deposit, a controlled stop or the final downstream leg.
        vector<size_t> order(count);
        for(size_t i=0;i<count;++i)order[i]=begin+(groups.empty()?i:groups[i]);
        if(groups.empty()&&(c.through||!p.feeds.contains(c.key)))
            ranges::stable_sort(order,{},[&](size_t j){return project(s.tracks[cuts[j].track].start(),along);});
        int edge=project(Point{s.width-1,s.height-1},across);
        int lo=min(0,edge)-project(a,across),hi=max(0,edge)-project(a,across);
        for(int offset=lo;offset<=hi;++offset){
            Point origin=a+across*offset;
            int cost=span+abs(offset)+abs(project(b-origin,across));
            // Neither the Manhattan estimate nor a cheaper fitting strip
            // proves that a trunk can connect to all of its endpoints.
            vector<ForkSite> sites;
            int next=1;
            for(size_t j=0;j<count;++j){
                auto cut=cuts[order[j]];
                size_t limit=groups.empty()?order[j]+1:j+1<count?order[j+1]:end;
                for(size_t k=order[j]+1;k<limit;++k)cost+=distance(cuts[k].a,s.tracks[cuts[k].track].start());
                cut.a=a;cut.b=b;
                auto& t=s.tracks[cut.track];
                Point head=t.start();
                ForkGeometry geometry{p,s,board,cut,head,t.heading()};
                int high=span-1-3*int(count-1-j);
                if(next>high)break;
                int at=clamp(project(head-origin,along)-1,next,high);
                int side=project(head-origin,across)<0?-1:1;
                bool placed=false;
                for(int r=0;!placed&&(at-r>=next||at+r<=high);++r){
                    for(int x:{at-r,at+r}){
                        if(x<next||x>high)continue;
                        ForkSite v{cut.track,origin+along*x,d,side,false};
                        v.count=int(limit-order[j]);
                        if(!geometry.fits(v))continue;
                        cost+=distance(v.takeoff(),head);
                        sites.push_back(v);next=x+3;placed=true;
                        break;
                    }
                }
                if(!placed)break;
            }
            if(sites.size()!=count)continue;
            // A blocked strip is possible by tunnel, at the cost of
            // crossing the occupied tiles rather than sharing that aisle.
            for(int x=1;x<span;++x)cost+=board.wall[board.index(origin+along*x)]!=0;
            choices.push_back({serial-cost,move(sites),cuts[begin].circuit,cuts[begin].track});
        }
    }
}

// The estimated aisles are priorities, not the domain. A leaf can also use
// either side of any oriented splitter on the board. Represent these sites
// by integer coordinates, and charge the same routing trial for a joint
// installation as for a single installation. Individual routes need not win.
struct BranchDomain {
    struct Leaf {
        int track;
        vector<ForkSite> preferred;
        size_t lengths=1;
    };
    int width=0,height=0;
    vector<Leaf> leaves;
    vector<Aisle> ranked;
    vector<Aisle> joint;
    // Each grouped split owns a traversal and an independent site axis
    // per takeoff. A failed first site must not close that traversal.
    struct Pattern {
        LayoutDecision::Branch route;
        vector<vector<ForkSite>> preferred;
    };
    struct Split {
        std::shared_ptr<const Pattern> pattern;
        SupplyPlan::Tree::Mask active;
        DecisionProduct locations;
        Split(std::shared_ptr<const Pattern> p,size_t footprints,SupplyPlan::Tree::Mask enabled={}):
            pattern(move(p)),active(move(enabled)){
            if(active.empty())active.assign(pattern->route.tree.spans.size(),true);
            for(size_t i=0;i<active.size();++i)
                locations.axis(active[i]?pattern->preferred[i].size()+footprints-1:0);
        }
    };
    deque<Split> balanced;
    bool reconsider=false;
    bool leadJoint=false;
    DecisionProduct product;
    bool alternate=false,lastDraw=false;
    bool empty()const{return balanced.empty()&&joint.empty()&&ranked.empty()&&product.done();}
    // For each direction the trunk needs a cell before and after it.
    // Its second lane occupies one more row or column. Rank exactly the
    // in-bounds footprints without building a table per withdrawal.
    size_t sites(int direction)const{
        int along=direction%2?width:height,across=width+height-along;
        return size_t(max(0,along-2))*max(0,across-1)*2;
    }
    ForkSite site(int track,size_t k)const{
        int dir=0;
        while(dir<4&&k>=sites(dir)){k-=sites(dir);++dir;}
        require(dir<4,"invalid junction rank");
        int side=k%2?1:-1;
        auto other=delta[(dir+side+4)%4];
        auto cols=width-abs(other.x)-2*abs(delta[dir].x);
        auto x=int((k/2)%cols)+abs(delta[dir].x)+max(0,-other.x);
        auto y=int((k/2)/cols)+abs(delta[dir].y)+max(0,-other.y);
        return {track,{x,y},dir,side,false};
    }
    void prepare(const FactoryState& s,const vector<SupplyCut>& cuts){
        width=s.width;height=s.height;
        map<int,size_t> axis;
        for(auto& cut:cuts){
            axis.emplace(cut.track,leaves.size());
            leaves.push_back({cut.track});
        }
        // Legal intervals can start together, but can never end together:
        // the inner splitter would have no onward consumer. Index by the
        // final withdrawal, selecting a length backwards within this run.
        // This represents nested and serial choices with one axis per stop.
        for(size_t i=1;i<cuts.size();++i)
            if(cuts[i-1].circuit==cuts[i].circuit&&cuts[i-1].next==cuts[i].track)
                leaves[i].lengths+=leaves[i-1].lengths;
        set<int> covered;
        for(size_t i=ranked.size();i-->0;){
            auto& aisle=ranked[i];
            if(covered.insert(aisle.circuit).second)joint.push_back(aisle);
            for(auto& site:aisle.sites)
                leaves.at(axis.at(site.track)+site.count-1).preferred.push_back(site);
        }
        if(joint.size()<2)joint.clear();
        // Continuing trunks have two fixed ends. Elsewhere the first
        // single proposal is cheaper to probe unless every aisle saves
        // a detour. Neither ranking removes the other alternative.
        leadJoint=ranges::all_of(joint,[&](const Aisle& a){
            return a.saving>0||s.circuits[a.circuit].through;
        });
        for(auto& leaf:leaves)product.axis(leaf.preferred.size()+leaf.lengths*2*(sites(0)+sites(1)));
    }
    SupplyBranches at(const vector<size_t>& values)const{
        SupplyBranches result;
        for(size_t i=0;i<leaves.size();++i)if(values[i]){
            auto& leaf=leaves[i];
            size_t k=values[i]-1;
            auto choose=[&](){
                if(k<leaf.preferred.size())return leaf.preferred[k];
                auto rank=k-leaf.preferred.size();
                auto offset=rank%leaf.lengths;
                auto v=site(leaves[i-offset].track,rank/leaf.lengths);
                v.count=int(offset)+1;
                return v;
            };
            auto v=choose();
            result.emplace(v.index(),v);
        }
        return result;
    }
    SupplyBranches take(vector<vector<int>>& chains,mt19937& rng,set<int>& flipped){
        if(!balanced.empty()&&(!balanced.front().locations.distance||reconsider||
                              (joint.empty()&&ranked.empty()&&product.done()))){
            auto split=move(balanced.front());balanced.pop_front();
            auto& a=split.pattern->route;
            SupplyBranches result;
            for(size_t i=0;i<a.tree.spans.size();++i)if(split.active[i]){
                auto& span=a.tree.spans[i];
                auto& choices=split.pattern->preferred[i];
                auto k=split.locations.value[i];
                auto place=k<choices.size()?choices[k]:site(span.front(),k-choices.size());
                place.count=int(span.size());
                result.emplace(place.index(),place);
            }
            flipped=a.flipped;
            chains.at(a.circuit)=a.traversal;
            // Interleave one new subtree with the current site's cursor.
            // The root alone already has its own reservation and shortlist.
            optional<Split> sibling;
            if(!split.locations.distance&&split.active.size()>2){
                auto mask=split.active;
                if(a.tree.next(mask)&&ranges::count(mask,true)>1)
                    sibling.emplace(split.pattern,2*(sites(0)+sites(1)),move(mask));
            }
            if(split.locations.next())balanced.push_back(move(split));
            if(sibling)balanced.push_back(move(*sibling));
            reconsider=false;
            return result;
        }
        reconsider=true;
        if(!joint.empty()&&(leadJoint||alternate)){
            SupplyBranches result;
            for(auto& aisle:joint)result.merge(aisle.install(chains));
            joint.clear();
            return result;
        }
        if(!ranked.empty()&&(!alternate||product.done())){
            auto first=move(ranked.back());
            ranked.pop_back();alternate=true;
            return first.install(chains);
        }
        alternate=false;
        lastDraw=!lastDraw&&rng()%2;
        if(lastDraw)return at(product.draw(rng));
        if(!product.next())return {};
        return at(product.value);
    }
};

// Choose a delivery partition before estimating any junction coordinates.
// The serial witness keeps its own order. Its tap geometry and stock are
// never mutated by a failed attempt to realize this alternative.
inline void proposeBalanced(const Problem& p,const FactoryState& prepared,const vector<SupplyCut>& initial,
                            BranchDomain& domain,const set<int>& reopened={}){
    if(p.feeds.empty())return;
    domain.width=prepared.width;domain.height=prepared.height;
    auto footprints=2*(domain.sites(0)+domain.sites(1));
    if(!footprints)return;
    set<int> seen;
    for(auto& first:initial){
        int ci=first.circuit;
        if(!seen.insert(ci).second)continue;
        auto& original=prepared.circuits[ci];
        if(!original.itinerary.empty())continue; // only the physical order can be permuted
        auto model=withdrawalPlan(p,prepared,original);
        if(!fcc::rates::atMost(model.total,p.hw.capacity(original.key,original.tier,original.input>0)))continue;
        auto begin=domain.balanced.size();
        auto propose=[&](SupplyPlan::Routes groups,bool orient,size_t depth){
            auto s=prepared;
            auto& c=s.circuits[ci];
            erase_if(c.tracks,[&](int id){return s.tracks[id].rate()<0;});
            Point hub=c.tracks.empty()?c.inlet():s.tracks[c.tracks.back()].end();
            set<int> ends,flips;
            // After the last takeoff the remaining load may use one side
            // of a shared belt. The join has a physical heading of its own.
            auto paired=[&](int id){return s.tracks[id].mate>=0;};
            stable_partition(groups.begin(),groups.end(),[&](auto& leg){return ranges::none_of(leg.to,paired);});
            // A leaf starts at the common source, not at the far end
            // of its former serial predecessor. Both traversals remain
            // available. Reversals belong to the replayable pose.
            for(auto& leg:groups){
                auto& ids=leg.to;
                if(orient){
                    auto near=[&](int id){
                        auto& t=s.tracks[id];
                        return min(distance(hub,t.taps.front().p),distance(hub,t.taps.back().p));
                    };
                    if(near(ids.back())<near(ids.front()))ranges::reverse(ids);
                    Point at=hub;
                    for(int id:ids){
                        auto& t=s.tracks[id];
                        if(t.mate<0&&distance(at,t.taps.back().p)<distance(at,t.taps.front().p)){
                            flips.insert(id);ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
                        }
                        at=t.taps.back().p;
                    }
                }
                stable_partition(ids.begin(),ids.end(),[&](int id){return !paired(id);});
                c.tracks.insert(c.tracks.end(),ids.begin(),ids.end());
            }
            BranchDomain::Pattern split{{ci,c.tracks,SupplyPlan::tree(groups,depth),move(flips)}};
            auto& leaves=split.route.tree.spans;
            if(leaves.empty()||!ranges::is_permutation(c.tracks,original.tracks)||
               !model.equalCuts(c.tracks,leaves))return;
            for(size_t j=begin;j<domain.balanced.size();++j)
                if(domain.balanced[j].pattern->route==split.route)return;
            for(auto& ids:leaves)ends.insert(ids.back());
            for(int id:c.tracks)
                s.tracks[id].endpoints(id!=c.tracks.front()||c.input>0,id!=c.tracks.back()||c.continues());
            Board board(p,s);
            ExitConflicts exits;
            ends.insert(reopened.begin(),reopened.end());
            board.reserve(p,s,&exits,ends);
            if(exits.pendingOutlets())return;
            auto cuts=supplyCuts(p,s);
            map<int,pair<Point,int>> origins;
            for(size_t k=0;k<leaves.size();++k){
                auto& ids=leaves[k];
                auto cut=leafCut(cuts,ids.front(),int(ids.size()));
                if(auto prior=origins.find(ids.front());prior!=origins.end())
                    tie(cut.a,cut.heading)=prior->second;
                auto& t=s.tracks[ids.front()];
                auto splitAfter=[&](int id){
                    return any_of(leaves.begin()+k+1,leaves.end(),[&](auto& region){return region.front()==id;});
                };
                auto sites=ForkGeometry{p,s,board,cut,t.start(),t.heading()}.proposals(
                    splitAfter(ids.front()),splitAfter(cut.next));
                auto& preferred=split.preferred.emplace_back();
                for(auto& [_,site]:sites)preferred.push_back(site);
                // The shortlist only changes search order. Even a later
                // junction blocked by a preferred predecessor has an axis.
                if(preferred.empty())continue;
                auto& site=preferred.front();
                origins[ids.front()]={site.takeoff(),site.dir};
                origins[cut.next]={site.onward(),site.dir};
                for(auto q:{site.trunk,site.leaf(),site.input(),site.onward(),site.takeoff()})board.wall[board.index(q)]=1;
            }
            domain.balanced.emplace_back(make_shared<const BranchDomain::Pattern>(move(split)),footprints);
        };
        // A coarse regional bus and a fully divided tree can have very
        // different physical costs. Neither displaces the serial order.
        for(auto& legs:model.binaryOrders(original.tracks)){
            for(bool orient:{true,false})try{propose(legs,orient,SIZE_MAX);}catch(const Blocked&){}
            if(SupplyPlan::regions(legs).size()>1)
                for(bool orient:{true,false})try{propose(legs,orient,1);}catch(const Blocked&){}
        }
    }
}

inline BranchDomain proposeBranches(const Problem& p,const FactoryState& prepared,int offset,bool exploreBus,
                                    const string& focus={},const set<int>& reopened={}){
    FactoryState s=prepared;
    auto eligible=[&]{
        auto sites=supplyCuts(p,s);
        if(!focus.empty())erase_if(sites,[&](auto& v){return s.circuits.at(v.circuit).key!=focus;});
        return sites;
    };
    auto cuts=eligible();
    if(cuts.empty())return {};
    BranchDomain domain;
    proposeBalanced(p,prepared,cuts,domain,reopened);
    set<int> leaves=reopened;
    // A serial row may turn on its last pickup. Claiming the straight
    // clearance of every possible leaf here can reject a different tree.
    // reserveBranches commits only the selected ends on the actual board.
    for(auto& cut:cuts)leaves.insert(cut.track);
    Board board(p,s);
    ExitConflicts exits;
    try{board.reserve(p,s,&exits,leaves);}
    catch(const Blocked&){
        if(domain.balanced.empty())throw;
        return domain;
    }
    cuts=eligible();
    if(cuts.empty())return domain;
    auto& choices=domain.ranked;
    for(size_t i=0;i<cuts.size();){
        size_t end=i+1;
        while(end<cuts.size()&&cuts[end-1].circuit==cuts[end].circuit&&cuts[end-1].next==cuts[end].track)++end;
        auto first=choices.size();
        // Each unfiltered exit needs recipients on BOTH lanes. Rank a
        // short joint interval; the lazy product retains longer intervals.
        auto& traversal=s.circuits.at(cuts[i].circuit).itinerary;
        if(!traversal.empty()){
            set<string> tail;
            size_t last=traversal.size();
            while(last&&tail.size()<2)tail.insert(s.tracks[traversal[--last]].key);
            for(size_t k=i;k<end;++k){
                auto& cut=cuts[k];
                auto& t=s.tracks[cut.track];
                size_t j=k+1;
                while(j<end&&s.tracks[cuts[j].track].key==t.key)++j;
                if(j==end||ranges::find(traversal,cuts[j].track)>=traversal.begin()+last)break;
                auto span=leafCut(cuts,cut.track,int(j-k+1));
                auto sites=ForkGeometry{p,s,board,span,t.start(),t.heading()}.proposals();
                for(auto& [_,site]:sites){
                    site.count=int(j-k+1);
                    choices.push_back({cut.potential,{site},cut.circuit,cut.track});
                }
                if(!sites.empty())break;
            }
            reverse(choices.begin()+first,choices.end());
            i=end;
            continue;
        }
        planAisles(p,s,board,cuts,i,end,choices);
        if(end-i>1){
            auto a=cuts[i].a,b=cuts[end-1].b;
            auto run=span<const SupplyCut>(cuts).subspan(i,end-i);
            set<vector<size_t>> tried;
            for(Point corner:{Point{a.x,b.y},Point{b.x,a.y}}){
                auto bus=groupWithdrawals(p,s,run,corner);
                if(bus&&bus->starts.size()<run.size()&&tried.insert(bus->starts).second)
                    planAisles(p,s,board,cuts,i,end,choices,bus->starts);
            }
        }
        // Equal estimates retain the original axis order when popped.
        reverse(choices.begin()+first,choices.end());
        i=end;
    }
    // Pop the best proposal first. A longer bus may still be the only
    // routable one, so keep it behind obstacle-aware single junctions.
    ranges::stable_sort(choices,{},[&](const Aisle& a){
        return tuple{a.saving>0,exploreBus&&a.sites.size()>1,a.saving};
    });
    if(choices.empty()||choices.back().saving<=0){
        // Detour priority must never reorder the underlying traversal.
        auto ranked=cuts;
        ranges::stable_sort(ranked,greater<>(),&SupplyCut::potential);
        auto first=choices.size();
        set<int> proposed;
        for(size_t i=0;i<cuts.size();++i){
            auto& cut=ranked.at((offset+i)%ranked.size());
            if(proposed.contains(cut.circuit)||!s.circuits[cut.circuit].itinerary.empty())continue;
            auto& t=s.tracks[cut.track];
            auto sites=ForkGeometry{p,s,board,cut,t.start(),t.heading()}.proposals();
            if(sites.empty())continue;
            proposed.insert(cut.circuit);
            for(auto& [_,site]:sites)choices.push_back({0,{site},cut.circuit,cut.track});
            if(!exploreBus)break;
        }
        reverse(choices.begin()+first,choices.end());
    }
    domain.prepare(s,cuts);
    return domain;
}

// Two rows can form a return loop. Removing either alone pins the other
// connection to the far side. Cut the entire run between fixed trunk
// points and negotiate all takeoffs as a single change.
struct SupplyRun {
    SupplyCut cut;
    vector<int> tracks;
};
inline vector<SupplyRun> throughRuns(const Problem& p,const FactoryState& s){
    auto cuts=supplyCuts(p,s);
    ranges::sort(cuts,{},[](auto& v){return pair{v.circuit,v.begin};});
    vector<SupplyRun> runs;
    for(size_t i=0;i<cuts.size();){
        size_t end=i+1;
        while(end<cuts.size()&&cuts[end].circuit==cuts[i].circuit&&cuts[end-1].next==cuts[end].track)++end;
        auto& c=s.circuits[cuts[i].circuit];
        auto& last=cuts[end-1];
        SupplyRun run{cuts[i],{}};
        auto& cut=run.cut;
        int dir=c.inward;
        if(end>i+1&&c.through&&cut.heading==dir&&last.exit==dir&&
           cut.a+delta[dir]*distance(cut.a,last.b)==last.b){
            cut.b=last.b;cut.end=last.end;cut.next=last.next;cut.exit=last.exit;
            for(size_t j=i;j<end;++j)run.tracks.push_back(cuts[j].track);
            runs.push_back(move(run));
        }
        i=end;
    }
    return runs;
}

struct TrunkWindow:FrozenWindow {
    struct Leaf {int track,dir;Point head,tail;bool reverse;};
    vector<Leaf> rows;
    int length;
    TrunkWindow(const Problem& p,const FactoryState& s,const SupplyRun& run)
       :FrozenWindow(p,s,run.cut),length(distance(cut.a,cut.b)){
        if(length+1<2*int(run.tracks.size()))throw Blocked("insufficient splitter pitch");
        for(int id:run.tracks){
            auto& t=s.tracks[id];
            Point first=t.taps.front().p,last=t.taps.back().p;
            auto away=[&](Point q){return abs(laneAt(q,cut.heading)-laneAt(cut.a,cut.heading));};
            bool reverse=away(last)<away(first);
            if(reverse)swap(first,last);
            int dir=(t.dir+(reverse?2:0))%4;
            if(first+delta[dir]*distance(first,last)!=last)throw Blocked("indirect branch row");
            terminal(first,last,dir);
            rows.push_back({id,dir,first,last,reverse});
        }
    }
    bool fits(const Leaf& row,const ForkSite& v)const{
        auto clear=[&](Point q){return !fixed.wall[fixed.index(q)];};
        return clear(v.trunk)&&clear(v.leaf())&&
               (v.trunk==cut.a||clear(v.input()))&&clear(v.onward())&&
               (v.takeoff()==row.head||clear(v.takeoff()));
    }
    using Choice=pair<int,vector<ForkSite>>;
    vector<Choice> proposals()const{
        // Reverse distances offer both sides of the spine to each row.
        // Keep a bounded set of ordered, non-overlapping site assignments.
        int tier=s.circuits[cut.circuit].tier;
        vector<int> label(4*fixed.n);
        vector<Choice> partial(1);
        for(int i=0;i<int(rows.size());++i){
            auto& row=rows[i];
            Request query{-1,0,fixed.index(row.head),row.dir,tier,p.hw.count(),-1,0,0};
            guide::cpu({fixed.wall.data(),fixed.w,p.hw.channels.reach},fixed.n,&query,1,label.data());
            vector<Choice> next;
            int limit=length-2*(int(rows.size())-i-1);
            for(int k=2*i;k<limit;++k)for(int side:{-1,1}){
                ForkSite v{row.track,cut.a+delta[cut.heading]*k,cut.heading,side,row.reverse};
                if(!fits(row,v))continue;
                int cost=label[4*fixed.index(v.takeoff())+v.dir];
                if(cost>=guide::unreachable)continue;
                for(auto& [total,path]:partial){
                    if(!path.empty()&&distance(cut.a,path.back().trunk)+2>k)continue;
                    if(next.size()==12&&total+cost>next.back().first)continue;
                    Choice proposal{total+cost,path};
                    proposal.second.push_back(v);
                    auto where=ranges::lower_bound(next,proposal);
                    next.insert(where,move(proposal));
                    if(next.size()>12)next.pop_back();
                }
            }
            partial=move(next);
            if(partial.empty())break;
        }
        for(auto& [_,sites]:partial)sites.front().together=int(sites.size());
        return partial;
    }

    void apply(span<const ForkSite> sites,FactoryState& next,Routing& routing,ChannelWork* work)const{
        if(sites.size()!=rows.size())throw Blocked("incomplete trunk decision");
        auto wall=fixed.wall;
        vector<Request> jobs;
        vector<int> feeds,takeoffs;
        int tier=s.circuits[cut.circuit].tier;
        auto connect=[&](Point a,Point b,int end){
            int id=int(jobs.size());
            jobs.push_back({fixed.index(a),cut.heading,fixed.index(b),end,tier,p.hw.count(),-1,0,0});
            wall[fixed.index(a)]=wall[fixed.index(b)]=1;
            return id;
        };
        Point start=cut.a;
        int previous=-2;
        for(int i=0;i<int(rows.size());++i){
            auto& v=sites[i];auto& row=rows[i];
            if(v.trunk.x<0||v.trunk.y<0||v.trunk.x>=s.width||v.trunk.y>=s.height)
                throw Blocked("trunk outside site");
            int k=distance(cut.a,v.trunk);
            if(v.track!=row.track||v.dir!=cut.heading||v.reverse!=row.reverse||
               v.together!=(i?1:int(rows.size()))||v.release!=-1||k<previous+2||
               k>=length||cut.a+delta[cut.heading]*k!=v.trunk)throw Blocked("invalid trunk decision");
            if(!fits(row,v))throw Blocked("unavailable splitter site");
            wall[fixed.index(v.trunk)]=wall[fixed.index(v.leaf())]=1;
            feeds.push_back(v.trunk==start?-1:connect(start,v.input(),v.dir));
            takeoffs.push_back(connect(v.takeoff(),row.head,row.dir));
            previous=k;start=v.onward();
        }
        int exit=connect(start,cut.b,cut.exit);
        vector<int> ends(jobs.size());
        vector<Step> steps(4*fixed.n);
        int stats[4]{};
        Congestion feedback;
        int ok=routeChannels(fixed.w,fixed.n,wall.data(),locks.data(),int(locks.size()),
                 jobs.data(),int(jobs.size()),12,5+8*7,steps.data(),int(steps.size()),ends.data(),stats,
                 &feedback,nullptr,nullptr,nullptr,p.hw.channels,nullptr,{},nullptr,work);
        require(ok!=-3,"trunk route resource error");
        if(ok<0)throw Blocked("trunk routes compete");
        strip(next,routing);
        auto& c=next.circuits[cut.circuit];
        auto append=[&](vector<int>& path,int job,int src,int dst,bool spine){
            if(job<0)return;
            int begin=int(next.assets.size());
            for(int i=job?ends[job-1]:0;i<ends[job];++i){
                auto& step=steps[i];
                if(spine&&step.dir!=cut.heading)throw Blocked("bent supply trunk");
                auto& name=p.hw.belts.at(step.level).type(step.kind);
                path.push_back(next.add(fixed.point(step.cell),name,step.dir,step.kind,c.key));
            }
            routing.legs.push_back({src,dst,begin,int(next.assets.size())});
        };
        vector<int> spine;
        auto& belt=p.hw.belts.at(tier);
        int last=cut.previous;
        for(int i=0;i<int(rows.size());++i){
            auto& v=sites[i];auto& row=rows[i];
            append(spine,feeds[i],last,row.track,true);
            int splitter=next.add(v.trunk,belt.splitter,v.dir,0,c.key);
            next.assets[splitter].branchSide=v.side;
            spine.push_back(splitter);
            auto& branch=c.branches.emplace_back(Branch{row.track,splitter,{}});
            append(branch.path,takeoffs[i],-1,row.track,false);
            auto& track=next.tracks[row.track];
            if(row.reverse)ranges::reverse(track.taps);
            track.dir=row.dir;track.leaveOnTap=false;
            for(Point q=row.head;q!=row.tail;){
                q=q+delta[row.dir];
                branch.path.push_back(next.add(q,belt.name,row.dir,0,c.key));
            }
            last=row.track;
        }
        append(spine,exit,last,cut.next,true);
        c.path.insert(c.path.begin()+cut.begin,spine.begin(),spine.end());
        next.shipments=solve_static({p,next}).shipments;
        routing.record(stats,feedback);
        if(feedback.hits)routing.contention[c.key]+=feedback.hits;
    }
};

// Remove a now empty turn column, retaining the final output belt at
// the real edge. A crossing, inlet, machine or other fixed entity vetoes it.
inline bool closeTurnColumn(const Problem& p,FactoryState& s,Routing& routing){
    int edge=s.width-1;
    vector<bool> removed(s.assets.size());
    bool any=false;
    for(auto& c:s.circuits)if(c.opposedOutput&&c.inward==1&&c.boundary.x==edge){
        if(c.path.size()<2)return false;
        int end=c.path.back(),prior=c.path[c.path.size()-2];
        auto& last=s.assets[prior];
        if(last.p+delta[1]!=c.boundary||last.kind||last.dir!=1||last.branchSide)return false;
        removed[end]=true;any=true;
    }
    if(!any)return false;
    for(int i=0;i<int(s.machines.size());++i)
        if(s.machines[i].origin.x+p.module(i).extent(s.machines[i].turn).x>edge)return false;
    for(int i=0;i<int(s.assets.size());++i)if(!removed[i]){
        auto& a=s.assets[i];
        if(a.p.x+p.hw.side(a.name)>edge||(a.branchSide&&a.other().x>=edge))return false;
    }
    for(auto& c:s.circuits)if(removed[c.path.back()]){
        c.path.pop_back();c.boundary=s.assets[c.path.back()].p;
    }
    removeBeltAssets(s,routing,removed);
    --s.width;
    return true;
}
}
