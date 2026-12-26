#pragma once
#include "routing/lane_pairs.hpp"
#include "routing/channel_assignment.hpp"
#include <array>
#include <bit>
#include <iostream>
#include <set>
#include <stdexcept>

namespace shared_reference {
inline void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}

// Independent edge-subset enumeration, without calling the pair solver.
inline void lanes(){
    using namespace physical;
    std::array<std::pair<int,int>,15> list{};
    int n=0;
    for(int i=0;i<6;++i)for(int j=i+1;j<6;++j)list[n++]={i,j};
    std::vector<unsigned> matchings;
    for(unsigned mask=0;mask<1u<<15;++mask){
        unsigned used=0;
        for(int i=0;i<15;++i)if(mask>>i&1u){
            auto [a,b]=list[i];
            unsigned pins=(1u<<a)|(1u<<b);
            if(used&pins){used=~0u;break;}
            used|=pins;
        }
        if(used!=~0u)matchings.push_back(mask);
    }
    check(matchings.size()==76,"incorrect independent pair reference");
    std::array<int,4> counts{};
    int greedyMiss=0;
    for(unsigned graph=0;graph<1u<<15;++graph){
        LanePairs domain(6);
        int used=0,greedy=0,best=0;
        std::array<unsigned,4> supported{};
        for(unsigned mask:matchings)if(!(mask&~graph)){
            int k=std::popcount(mask);
            supported[k]|=mask;
            best=std::max(best,k);
        }
        for(int i=0;i<15;++i)if(graph>>i&1u){
            auto [a,b]=list[i];
            domain.allow(a,b);
            int pins=(1<<a)|(1<<b);
            if(!(used&pins)){used|=pins;++greedy;}
        }
        auto ids=domain.all();
        check(domain.maximum(ids)==best,"wrong lane matching bound");
        for(int k=1;k<=3;++k){
            unsigned support=0;
            for(auto e:domain.choices(ids,k)){
                auto j=std::ranges::find(list,e)-list.begin();
                check(j<15,"unknown lane pair");
                support|=1u<<j;
            }
            check(support==supported[k],"pair option lost or falsely admitted");
        }
        ++counts[best];
        greedyMiss+=greedy!=best;
    }
    check(counts==std::array<int,4>{1,191,7753,24823}&&greedyMiss==11395,"wrong C1 distribution");
    std::cout<<"C1 lane graphs=32768 partitions="<<matchings.size()<<" greedy misses="<<greedyMiss<<'\n';
}

using Assignment=physical::ChannelAssignment;
// Enumerate all labelled allocations independently, even when several
// histories produce the same load vector.
inline std::set<int> wholeReference(const Assignment& p){
    std::set<int> solutions;
    auto free=p.capacity;
    auto visit=[&](auto&& self,int i,int code)->void{
        if(i==int(p.rows.size())){solutions.insert(code);return;}
        const auto& row=p.rows[i];
        for(int j:row.allowed)if(row.load<=free[j]){
            free[j]-=row.load;
            self(self,i+1,code*int(free.size())+j);
            free[j]+=row.load;
        }
    };
    visit(visit,0,0);
    return solutions;
}
inline std::set<int> wholeChoices(const Assignment& p,bool requireTable){
    physical::WholeChannels domain(p.capacity,int(p.rows.size()),
        [&](int i)->const Assignment::Row&{return p.rows[i];},0.);
    check(!requireTable||!domain.suffix.empty(),"exact whole table missing");
    std::set<int> found;
    auto free=p.capacity;
    auto visit=[&](auto&& self,int i,int code)->void{
        if(i==int(p.rows.size())){found.insert(code);return;}
        auto& row=p.rows[i];
        for(int j:domain.choices(i,row.load,row.allowed,free,0.)){
            auto before=found.size();
            double old=free[j];
            free[j]-=row.load;
            self(self,i+1,code*int(free.size())+j);
            free[j]=old;
            if(requireTable)check(found.size()>before,"C3 dead prefix exposed");
        }
    };
    visit(visit,0,0);
    return found;
}
template<class Check>
void matrix(int n,int m,int maxCapacity,Check run){
    Assignment p;
    p.capacity.resize(m);
    p.rows.resize(n);
    auto visit=[&](auto&& self,int i)->void{
        if(i==n+m){run(p);return;}
        if(i<m){
            for(int c=1;c<=maxCapacity;++c){p.capacity[i]=c;self(self,i+1);}
        }else{
            auto& row=p.rows[i-m];
            for(int mask=1;mask<(1<<m);++mask){
                row.allowed.clear();
                for(int j=0;j<m;++j)if(mask>>j&1)row.allowed.push_back(j);
                for(int q:{1,2}){row.load=q;self(self,i+1);}
            }
        }
    };
    visit(visit,0);
}
inline void channels(){
    int cases=0,split=0,whole=0,miss=0;
    matrix(3,3,3,[&](const Assignment& p){
        ++cases;
        bool all=true,single=true;
        for(int mask=1;mask<8;++mask){
            double room=0;
            for(int j=0;j<3;++j)if(mask>>j&1)room+=p.capacity[j];
            for(auto& row:p.rows)if(std::ranges::all_of(row.allowed,[&](int j){return mask>>j&1;}))room-=row.load;
            if(room<0){
                all=false;
                if(mask==7||std::has_single_bit(unsigned(mask)))single=false;
            }
        }
        auto proof=p.split();
        check(proof.violated()==!all,"C2 flow disagrees with exhaustive cuts");
        if(all){
            check(proof.witness.size()==3,"C2 missing flow");
            auto free=p.capacity;
            for(int i=0;i<3;++i){
                auto& row=p.rows[i];
                double q=row.load;
                for(auto [j,f]:proof.witness[i]){
                    check(f>0&&std::ranges::find(row.allowed,j)!=row.allowed.end(),"C2 illegal path");
                    q-=f;free[j]-=f;
                    check(free[j]>=0,"C2 slot overflow");
                }
                check(q==0,"C2 unsupplied");
            }
        }else{
            double q=0,c=0;
            for(int j:proof.channels)c+=p.capacity[j];
            for(int i:proof.restricted){
                q+=p.rows[i].load;
                for(int j:p.rows[i].allowed)
                    check(std::ranges::find(proof.channels,j)!=proof.channels.end(),"C2 omitted permission");
            }
            check(q==proof.required&&c==proof.available&&q>c,"C2 invalid certificate");
        }
        auto reference=wholeReference(p);
        check(wholeChoices(p,false)==reference,"C2 lost an indivisible assignment");
        bool possible=!reference.empty();
        check(!possible||all,"C2 whole witness eliminated");
        split+=all;whole+=possible;miss+=single&&!all;
    });
    check(cases==74088&&split==47708&&whole==42794&&miss==3669,"wrong C2 distribution");
    std::cout<<"C2 cases="<<cases<<" split="<<split<<" whole="<<whole<<" missed cuts="<<miss<<'\n';
}
inline void indivisible(){
    int cases=0,solutions=0,success=0,miss=0;
    matrix(4,2,6,[&](const Assignment& p){
        ++cases;
        auto reference=wholeReference(p);
        auto found=wholeChoices(p,true);
        check(found==reference,"C3 predecessor lost");
        solutions+=int(found.size());
        if(found.empty())return;
        ++success;
        auto free=p.capacity;
        std::vector<double> loose;
        for(auto& row:p.rows){
            auto legal=row.allowed;
            std::erase_if(legal,[&](int j){return row.load>p.capacity[j];});
            if(legal.size()==1)free[legal[0]]-=row.load;
            else loose.push_back(row.load);
        }
        double split=0;
        for(double load:loose){
            double left=std::min(load,free[0]);
            free[0]-=left;free[1]-=load-left;
            if(left>0&&left<load){
                // The split item alone can be released at the end.
                split=left;
            }
        }
        miss+=split>free[1];
    });
    check(cases==46656&&success==24734&&solutions==56000&&miss==254,"wrong C3 distribution");
    Assignment fractional{{.5,.5},{{.25,{0,1}},{.25,{0,1}},{.5,{0,1}}}};
    check(wholeChoices(fractional,true)==wholeReference(fractional),"C3 exact subunits");
    Assignment precise{{1.,1.},{{.1,{0,1}},{.3,{0,1}},{.25,{0,1}}}};
    check(wholeChoices(precise,false)==wholeReference(precise),"C3 inexact choice rounded");
    std::cout<<"C3 cases="<<cases<<" whole="<<success<<" witnesses="<<solutions<<" frozen misses="<<miss<<'\n';
}
}
