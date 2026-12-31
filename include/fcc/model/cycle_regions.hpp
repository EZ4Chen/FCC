#pragma once
#include <fcc/model/circulation.hpp>
#include <numeric>

namespace retention {
// A region is a proposal on machine ordinals. It never allocates a
// particular producer to a consumer or modifies a production equation.
struct CycleRegion {
    std::string anchor;
    int parts=1;
    std::set<std::string> local;
    auto operator<=>(const CycleRegion&) const = default;
};
struct CycleBalance {
    double generated=0,used=0,incoming=0,outgoing=0;
    bool fluid=false;
    bool closed()const{return incoming==0&&outgoing==0&&std::abs(generated-used)<=1.e-6;}
};
struct CycleDomain {
    std::map<std::string,CycleBalance> materials;
    std::vector<int> rows;
    int divisor=0;
    bool simple=true;
    double seconds=0;

    int cell(const fcc::production::Operation& op,int machine,int parts)const{
        return (machine-op.first)/(op.count/parts);
    }
    bool admits(const CycleRegion& r)const{
        if(r.parts<1||r.parts>divisor||divisor%r.parts||!materials.contains(r.anchor))return false;
        for(auto& key:r.local)
            if(r.parts==1||!materials.contains(key)||!materials.at(key).closed())return false;
        return true;
    }
};
using CycleDomains=std::map<int,CycleDomain>;
inline CycleDomains cycleDomains(const fcc::production::Graph& g,const Loops& loops){
    CycleDomains domains;
    std::map<std::string,int> members;
    for(auto& [key,l]:loops){
        auto& d=domains[l.component];
        d.materials[key].fluid=g.material(key).fluid;
        d.simple&=l.producers.size()==1&&l.withdrawals.size()==1;
        for(auto& id:l.producers)members.emplace(id,l.component);
    }
    for(int i=0;i<int(g.steps.size());++i){
        auto& op=g.steps[i];
        auto it=members.find(op.id);
        if(it==members.end())continue;
        auto& d=domains.at(it->second);
        d.rows.push_back(i);
        d.divisor=std::gcd(d.divisor,op.count);
        d.seconds+=op.count/op.crafts;
    }
    for(auto& [id,d]:domains){
        d.simple&=d.rows.size()==d.materials.size();
        for(auto& [key,b]:d.materials){
            auto& m=g.material(key);
            auto count=[&](int index){
                auto& p=g.ports[index];
                auto it=p.external()?members.end():members.find(g.steps[p.step].id);
                bool inside=it!=members.end()&&it->second==id;
                if(p.source())(inside?b.generated:b.incoming)+=p.rate;
                else (inside?b.used:b.outgoing)+=p.rate;
            };
            for(int j:m.sources)count(j);
            for(int j:m.sinks)count(j);
        }
    }
    return domains;
}
// Exact replicas preserve every per-material balance by linearity.
// A non-divisor or a coupled external stream is NOT an impossibility
// proof. Shared and unmodified proposals keep their full flow domains.
inline std::vector<CycleRegion> regions(const CycleDomains& domains,const std::set<std::string>& protectedKeys){
    std::vector<CycleRegion> out;
    for(auto& [id,d]:domains){
        if(d.rows.size()<2)continue;
        auto anchor=d.materials.begin()->first;
        std::set<std::string> all,internal;
        for(auto& [key,b]:d.materials)if(b.closed()){
            all.insert(key);
            if(!protectedKeys.contains(key))internal.insert(key);
        }
        out.push_back({anchor,1,{}});
        std::set<int> divisors;
        for(int n=1;n<=d.divisor/n;++n)if(d.divisor%n==0){
            if(n>1)divisors.insert(n);
            if(d.divisor/n>1)divisors.insert(d.divisor/n);
        }
        for(int n:divisors){
            if(!internal.empty()&&internal!=all)out.push_back({anchor,n,internal});
            if(!all.empty())out.push_back({anchor,n,all});
            out.push_back({anchor,n,{}});
        }
    }
    return out;
}
} // namespace retention
