#include <fcc/competition.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace std;
using namespace fcc::service::competition;
void check(bool test,const char* message){if(!test)throw runtime_error(message);}
bool same(Range v,Units a,Units b){return v.low==a&&v.high==b;}
template<class F> void rejects(F fn){
    try{fn();}catch(const invalid_argument&){return;}
    throw runtime_error("inconsistent evidence accepted");
}
Result full(const Problem& p){
    Budget budget{1000000,1000000};
    auto result=solve(p,budget);
    check(!result.truncated,"unexpected cutoff");
    return result;
}
void totals(){
    auto a=share({7,9},{{1,2},{3,4},{0,nullopt}});
    check(a[2].low==1&&a[2].high==5,"one unknown upper");
    auto b=share({7,nullopt},{{1,nullopt},{2,nullopt}});
    check(b[0].low==1&&b[1].low==2&&!b[0].high&&!b[1].high,"infinite upper subtraction");
    auto c=share({6,6},{{0,6},{0,6}});
    check(c[0].low==0&&c[1].low==0,"total alone invented fairness");
    rejects([]{share({3,3},{{0,1},{0,1}});});
    rejects([]{share({0,2},{{2,3},{1,nullopt}});});
}
void cases(){
    Problem p{1,{2,2},{0,0},{{1,0,3,{}},{2,0,0,{0,1}}},{{{0},2},{{1},2},{{0,1},nullopt}}};
    auto a=full(p);
    check(same(a.received[0],1,2)&&same(a.received[1],1,2)&&same(a.received[2],2,3),"shared grant");
    check(a.joint==Joint::None,"incompatible maxima accepted together");
    p.receivers[1].minimum=1;
    auto marginal=full(p);
    check(marginal.joint==Joint::Some,"common witness lost");
    // An exact marginal result does not settle simultaneous service if
    // there is no work left for the remaining-demand states.
    Budget firstPass{marginal.work,100000};
    p.receivers[1].minimum=2;
    auto partial=solve(p,firstPass);
    check(partial.truncated&&partial.joint==Joint::Unknown&&same(partial.received[0],1,2),
          "partial joint check acquired a verdict");
    p.receivers[1].minimum=1;
    p.receivers[0].minimum=1;
    check(full(p).joint==Joint::All,"guaranteed simultaneous minimum lost");
    p.pulses={{1,0,2,{}},{2,0,0,{0,1}},{3,0,2,{}}};
    auto early=full(p);
    p.pulses={{1,0,2,{}},{2,0,0,{0}},{3,0,2,{}},{4,0,0,{1}}};
    auto late=full(p);
    check(early.pooled[0].high==late.pooled[0].high&&same(early.released[0],1,1)&&
          same(late.released[0],1,2),"phase ignored");
    Budget budget{2,100000};
    auto unknown=solve(p,budget);
    check(unknown.truncated&&unknown.joint==Joint::Unknown&&unknown.picked.empty(),"work cap proved shortage");
    Problem wide{1,{1000000,1000000},{0,0},{{1,0,1000000,{}}},{}};
    Budget small{1000000,4096};
    auto cutoff=solve(wide,small);
    check(cutoff.truncated&&cutoff.joint==Joint::Unknown&&cutoff.picked.empty(),"memory cutoff proved shortage");
    p.pulses={{1,0,1,{0}}};
    rejects([&]{full(p);});
    p.pulses={{2,0,1,{}},{1,0,1,{}}};
    rejects([&]{full(p);});

    // Different materials share a hand. Two simultaneous pickups with
    // different identities cannot be assigned to one partially filled arm.
    Problem q{2,{2,2},{0,0,0,0},{{1,0,2,{}},{1,1,1,{}},{2,0,0,{0}}},{}};
    auto mix=full(q);
    check(same(mix.picked[0],2,2)&&same(mix.picked[3],1,1),"one hand held two materials");
    q.limit={3};q.initial={0,0};
    rejects([&]{full(q);});
    q.initial={2,0};
    q.pulses={{1,1,3,{}},{1,0,0,{0}}};
    auto swap=full(q);
    check(same(swap.released[0],2,2)&&same(swap.picked[1],3,3),"item changed at one endpoint");
}

// Enumerate concrete complete histories, then erase pickup identities and
// release counts. The reference never expands anonymized pulses.
size_t exhaustive(){
    using Pair=array<Units,2>;
    using Record=array<unsigned,3>;
    struct Concrete {Pair picked{},released{};};
    size_t verified=0;
    for(Units a=0;a<=2;++a)for(Units b=0;b<=2;++b){
        map<Record,vector<Concrete>> records;
        for(unsigned path=0;path<9*9*9;++path){
            unsigned rest=path;
            Record rec{};
            Concrete c;
            Pair state{a,b};
            for(auto& code:rec)for(unsigned i=0;i<2;++i){
                Units n=rest%3;
                rest/=3;
                if(n<state[i]){
                    c.released[i]+=state[i]-n;
                    code|=1u<<i;
                }else{
                    c.picked[i]+=n-state[i];
                    code+=unsigned(n-state[i])*4;
                }
                state[i]=n;
            }
            records[rec].push_back(c);
        }
        for(const auto& [rec,paths]:records){
            Problem p{1,{2,2},{a,b},{},{{{0},nullopt},{{1},nullopt},{{0,1},nullopt}}};
            for(size_t j=0;j<rec.size();++j){
                if(!rec[j])continue;
                Pulse pulse{j+1,0,rec[j]/4,{}};
                for(unsigned i=0;i<2;++i)if(rec[j]&(1u<<i))pulse.dropping.push_back(i);
                p.pulses.push_back(move(pulse));
            }
            Pair lo{9,9},hi{},dl{9,9},dh{};
            Units groupMin=18,groupMax=0;
            for(auto& c:paths){
                for(size_t i=0;i<2;++i){
                    lo[i]=min(lo[i],c.picked[i]);hi[i]=max(hi[i],c.picked[i]);
                    dl[i]=min(dl[i],c.released[i]);dh[i]=max(dh[i],c.released[i]);
                }
                groupMin=min(groupMin,c.released[0]+c.released[1]);
                groupMax=max(groupMax,c.released[0]+c.released[1]);
            }
            for(size_t i=0;i<2;++i)p.receivers[i].minimum=dh[i];
            bool both=any_of(paths.begin(),paths.end(),[&](auto& c){return c.released==dh;});
            auto r=full(p);
            for(size_t i=0;i<2;++i){
                check(same(r.picked[i],lo[i],hi[i])&&same(r.released[i],dl[i],dh[i]),"incorrect projection");
                check(r.pooled[i].low<=lo[i]&&r.pooled[i].high>=hi[i],"aggregate excluded history");
            }
            check(same(r.received[2],groupMin,groupMax),"combined receipt extrema");
            check(r.joint==(dl==dh?Joint::All:both?Joint::Some:Joint::None),"common trajectory");
            ++verified;
        }
    }
    return verified;
}
} // namespace

int main(){
    try{
        totals();cases();auto n=exhaustive();
        std::cout<<"Competition OK, "<<n<<" distinct records\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
