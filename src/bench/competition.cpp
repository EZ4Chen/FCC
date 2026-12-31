#include <fcc/competition.hpp>
#include <algorithm>
#include <limits>
#include <map>
#include <stdexcept>

namespace fcc::service::competition {
using namespace std;
namespace {
void require(bool condition,const char* code){
    if(!condition)throw invalid_argument(code);
}
Units plusUnits(Units a,Units b){
    if(b>numeric_limits<Units>::max()-a)throw overflow_error("competition_count");
    return a+b;
}
Units times(Units a,Units b){
    if(a&&b>numeric_limits<Units>::max()/a)throw overflow_error("competition_count");
    return a*b;
}
Units excess(Units a,Units b){return a>b?a-b:0;}
void valid(const Interval& x){require(!x.high||x.low<=*x.high,"competition_interval");}
} // namespace

vector<Interval> share(Interval total,const vector<Interval>& bounds){
    valid(total);
    Units low=0,finite=0;
    size_t unknown=0;
    for(const auto& b:bounds){
        valid(b);
        low=plusUnits(low,b.low);
        if(b.high)finite=plusUnits(finite,*b.high);
        else ++unknown;
    }
    require((!total.high||low<=*total.high)&&(unknown||finite>=total.low),"competition_total");
    auto result=bounds;
    for(auto& r:result){
        const auto otherLow=low-r.low;
        if(unknown==size_t(!r.high))
            r.low=max(r.low,excess(total.low,finite-r.high.value_or(0)));
        if(total.high){
            auto cap=*total.high-otherLow;
            if(!r.high||*r.high>cap)r.high=cap;
        }
    }
    return result;
}

namespace {
struct Cutoff {};
using State=vector<Units>;
using Labels=vector<Range>;
using Frontier=map<State,Labels>;

void include(Range& a,Range b){
    a.low=min(a.low,b.low);
    a.high=max(a.high,b.high);
}
Range emptyRange(){return {numeric_limits<Units>::max(),0};}

// Each tick is factored into a release step for each falling hand and an
// allocation of the anonymous pickup total. No hand can both gain and lose
// the same item in that tick. Different items still share the same hand.
class Schedule {
    const Problem& p;
    Budget& budget;
    Result& result;
    const size_t cells;
    vector<vector<size_t>> destinations;
    vector<bool> falling;
    bool testJoint=false;
    size_t cost{},maxStates{};

    void spend(size_t n){
        if(n>budget.work)throw Cutoff{};
        budget.work-=n;
    }
    void prepare(){
        require(p.materials&&!p.limit.empty()&&cells/p.materials==p.limit.size(),"competition_shape");
        require(cells==p.initial.size(),"competition_initial");
        spend(cells+p.receivers.size());
        if(cells>budget.bytes/(sizeof(vector<size_t>)+sizeof(Interval)+2*sizeof(Range)))throw Cutoff{};
        destinations.resize(cells);
        falling.resize(cells);
        for(size_t h=0;h<p.limit.size();++h){
            require(p.limit[h]>0,"competition_hand");
            size_t occupied=0;
            for(size_t k=0;k<p.materials;++k){
                auto q=p.initial[h*p.materials+k];
                require(q<=p.limit[h],"competition_initial");
                occupied+=q!=0;
            }
            require(occupied<=1,"competition_mixed_hand");
        }
        for(size_t i=0;i<p.receivers.size();++i){
            require(!p.receivers[i].cells.empty(),"competition_receiver");
            for(auto cell:p.receivers[i].cells){
                spend(1);
                require(cell<cells,"competition_receiver");
                auto& dest=destinations[cell];
                require(dest.empty()||dest.back()!=i,"competition_duplicate");
                dest.push_back(i);
            }
        }
        vector<Units> last(p.materials),total(p.materials),drops(cells);
        Units t=0;
        for(const auto& e:p.pulses){
            spend(1+e.dropping.size());
            require(e.material<p.materials&&e.tick>=t&&e.tick>last[e.material],"competition_order");
            t=last[e.material]=e.tick;
            total[e.material]=plusUnits(total[e.material],e.taken);
            for(auto h:e.dropping){
                require(h<p.limit.size(),"competition_outlet");
                ++drops[h*p.materials+e.material];
            }
        }
        result.pooled.resize(cells);
        for(size_t k=0;k<p.materials;++k){
            vector<Interval> raw;
            for(size_t h=0;h<p.limit.size();++h){
                const auto i=h*p.materials+k;
                // Each observed decrease releases 1..capacity items. Initial
                // contents can pay part of this, final contents cannot be negative.
                raw.push_back({excess(drops[i],p.initial[i]),
                    plusUnits(times(drops[i],p.limit[h]),p.limit[h]-p.initial[i])});
            }
            auto box=share({total[k],total[k]},raw);
            for(size_t h=0;h<p.limit.size();++h)result.pooled[h*p.materials+k]=box[h];
        }
    }

    // Merge labels only for identical future state, including the unassigned
    // part of this pulse. Each label is one additive objective, never a tuple
    // of simultaneously reachable extrema.
    void push(Frontier& next,State& state,const Labels& old,size_t cell,Units dropped){
        spend(cost);
        if(testJoint&&dropped){
            for(auto i:destinations[cell])state[cells+i]=excess(state[cells+i],dropped);
        }
        auto [it,fresh]=next.try_emplace(state);
        if(next.size()>maxStates)throw Cutoff{};
        if(testJoint)return;
        auto& label=it->second;
        if(fresh)label.assign(old.size(),emptyRange());
        for(size_t j=0;j<old.size();++j){
            Units inc=0;
            if(dropped&&(j==cell||(j>=cells&&binary_search(destinations[cell].begin(),
                                                            destinations[cell].end(),j-cells))))inc=dropped;
            include(label[j],{plusUnits(old[j].low,inc),plusUnits(old[j].high,inc)});
        }
    }
    void advance(Frontier& current,Frontier& next){
        require(!next.empty(),"competition_no_trajectory");
        result.peakStates=max(result.peakStates,next.size());
        current.swap(next);
        next.clear();
    }
    void release(Frontier& current,Frontier& next,size_t cell){
        for(const auto& [s,label]:current){
            spend(1);
            for(Units n=0;n<s[cell];++n){
                auto state=s;
                state[cell]=n;
                push(next,state,label,cell,s[cell]-n);
            }
        }
        advance(current,next);
    }
    void allocate(Frontier& current,Frontier& next,const Pulse& e){
        if(!e.taken)return;
        for(size_t h=0;h<p.limit.size();++h){
            const auto cell=h*p.materials+e.material;
            for(const auto& [s,label]:current){
                spend(p.materials);
                const auto left=h==0?e.taken:s.back();
                bool free=!falling[cell];
                for(size_t k=h*p.materials;k<(h+1)*p.materials;++k)
                    if(k!=cell&&s[k])free=false;
                const Units hi=free?min(left,p.limit[h]-s[cell]):0;
                const Units lo=h+1==p.limit.size()?left:0;
                if(lo>hi)continue;
                auto state=s;
                for(auto n=lo;;++n){
                    state[cell]=s[cell]+n;
                    state.back()=left-n;
                    push(next,state,label,cell,0);
                    if(n==hi)break;
                }
            }
            advance(current,next);
        }
    }

    Frontier run(bool joint){
        testJoint=joint;
        auto state=p.initial;
        if(joint)for(const auto& q:p.receivers)state.push_back(q.minimum.value_or(0));
        state.push_back(0); // unassigned pickup amount within a single pulse
        const size_t width=joint?0:cells+p.receivers.size();
        cost=state.size()+2*width;
        // Only the two adjacent layers are live. Account for the map node
        // and both vector payloads before expanding high-capacity hands.
        auto node=sizeof(Frontier::value_type)+4*sizeof(void*)+cost*sizeof(Units);
        maxStates=budget.bytes/2/node;
        if(!maxStates)throw Cutoff{};
        Frontier current,next;
        current.emplace(move(state),Labels(width));
        result.peakStates=max<size_t>(result.peakStates,1);
        for(size_t begin=0,end;begin<p.pulses.size();begin=end){
            for(end=begin;end<p.pulses.size()&&p.pulses[end].tick==p.pulses[begin].tick;++end){
                auto& e=p.pulses[end];
                for(auto h:e.dropping){
                    auto cell=h*p.materials+e.material;
                    require(!falling[cell],"competition_duplicate_drop");
                    falling[cell]=true;
                    release(current,next,cell);
                }
            }
            for(size_t j=begin;j<end;++j)allocate(current,next,p.pulses[j]);
            for(size_t j=begin;j<end;++j)
                for(auto h:p.pulses[j].dropping)falling[h*p.materials+p.pulses[j].material]=false;
        }
        return current;
    }
    void projections(){
        auto end=run(false);
        result.released.assign(cells,emptyRange());
        result.picked.assign(cells,emptyRange());
        result.received.assign(p.receivers.size(),emptyRange());
        for(const auto& [s,label]:end){
            for(size_t i=0;i<cells;++i){
                const auto d=label[i];
                include(result.released[i],d);
                // P = D + H_end - H_start. Use the same terminal state as D.
                const auto lo=plusUnits(d.low,s[i]),hi=plusUnits(d.high,s[i]);
                require(lo>=p.initial[i],"competition_hand_balance");
                include(result.picked[i],{lo-p.initial[i],hi-p.initial[i]});
            }
            for(size_t i=0;i<result.received.size();++i)include(result.received[i],label[cells+i]);
        }
    }
    void simultaneous(){
        size_t undecided=0;
        for(size_t i=0;i<p.receivers.size();++i){
            const auto d=p.receivers[i].minimum;
            if(!d)continue;
            if(result.received[i].high<*d){result.joint=Joint::None;return;}
            result.joint=Joint::All;
            undecided+=result.received[i].low<*d;
        }
        if(!undecided)return;
        if(undecided==1){result.joint=Joint::Some;return;}
        // Marginal maxima may require incompatible histories. Only for this
        // second question retain the unmet part of each threshold in state.
        result.joint=Joint::Unknown;
        auto end=run(true);
        result.joint=Joint::None;
        for(const auto& [s,label]:end)
            if(all_of(s.begin()+cells,s.end(),[](Units n){return !n;})){
                result.joint=Joint::Some;
                break;
            }
    }
public:
    Schedule(const Problem& problem,Budget& allowance,Result& r):
        p(problem),budget(allowance),result(r),cells(p.materials*p.limit.size()){}
    void analyze(){
        prepare();
        projections();
        simultaneous();
    }
};
} // namespace

Result solve(const Problem& p,Budget& budget){
    const auto initial=budget.work;
    Result r;
    try{Schedule(p,budget,r).analyze();}
    catch(const Cutoff&){
        r.truncated=true;
        r.joint=Joint::Unknown;
    }
    r.work=initial-budget.work;
    return r;
}
} // namespace fcc::service::competition
