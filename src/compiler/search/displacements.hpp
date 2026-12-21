#pragma once
#include <algorithm>
#include <cstddef>
#include <set>
#include <utility>
#include <vector>

namespace physical {
// Sparse CSP over final footprints. Staying is implicit. Voluntary changes
// are chosen in axis order. Once a target covers an old cell its owner can
// no longer stay. Branch on the most constrained such owner before making
// another voluntary choice. Swaps and cycles need no free intermediate cell.
//
// Each solution has one path: choose its first unassigned change unless a
// displaced owner is pending, in which case the deterministic pivot wins.
// Iterate by sum of ranks. The first supported forced value costs no rank,
// so even a long forced chain is reachable on the first pass. Every tested
// move still spends work. A suspended cursor never certifies infeasibility.
struct Displacements {
    struct Frame {
        int first;
        long long left;
        int forced=-1;
        std::vector<int> supported;
        int axis=0,rank=0;
        int ring=2,bank=0,index=0;
        bool alternate=false;
    };
    std::vector<int> sizes;
    std::vector<std::pair<int,int>> path;
    std::vector<Frame> stack;
    std::vector<unsigned char> occupied,assigned;
    std::vector<int> hits;
    std::set<int> displaced;
    long long distance=1,limit=0;
    int largest=0,radius=1;
    bool reported=false;
    void axis(int count,int reach=0){
        sizes.push_back(count);
        limit+=std::max(count,reach);
        largest=std::max(largest,count);
        radius=std::max(radius,reach);
    }
    bool done()const{return distance>limit;}

    // visit(i,k,check) visits the cells of value k of variable i. Owners
    // -1 and sizes.size() denote empty and immovable cells respectively.
    struct Local {
        std::pair<int,int> operator()(int,int)const{return {};}
    };
    template<class Visit,class Ring=Local>
    bool next(const std::vector<int>& owners,Visit visit,size_t& work,Ring extra={}){
        if(!work||done())return false;
        const int n=int(sizes.size());
        if(assigned.empty()){
            occupied.resize(owners.size());
            assigned.resize(n);hits.resize(n);
        }
        auto fits=[&](int first,int i,int k){
            return visit(i,k,[&](int q){
                int old=owners[q];
                return !occupied[q]&&(old<0||(old<n&&(assigned[old]||old==i||old>=first)));
            });
        };
        auto mark=[&](int i,int k,bool place){
            assigned[i]=place;
            if(place)displaced.erase(i);
            visit(i,k,[&](int q){
                occupied[q]=place;
                int j=owners[q];
                if(j>=0){
                    hits[j]+=place?1:-1;
                    if(!hits[j])displaced.erase(j);
                    else if(!assigned[j])displaced.insert(j);
                }
                return true;
            });
            if(!place&&hits[i])displaced.insert(i);
        };
        auto pop=[&]{
            stack.pop_back();
            if(path.empty()){++distance;return;}
            auto [i,k]=path.back();path.pop_back();
            mark(i,k,false);
        };
        if(reported){reported=false;pop();}
        while(work&&!done()){
            if(stack.empty())stack.push_back({0,distance});
            auto& f=stack.back();
            int i=0,k=0,first=0,cost=0;
            auto nearby=[&]{
                if(f.forced>=0){
                    if(f.rank>f.left||f.rank>=int(f.supported.size()))return false;
                    i=f.forced;k=f.supported[f.rank];first=f.first;cost=f.rank++;
                    return true;
                }
                if(f.first>=n)return false;
                for(;f.rank<f.left&&f.rank<largest;++f.rank,f.axis=f.first){
                    while(f.axis<n&&(assigned[f.axis]||sizes[f.axis]<=f.rank))++f.axis;
                    if(f.axis==n)continue;
                    i=f.axis++;k=f.rank;first=i+1;cost=k+1;
                    return true;
                }
                return false;
            };
            // Distant alternatives cost their displacement, not the number
            // of assignments involving cheaper poses of unrelated banks.
            // The pivot depends only on local supports; widening a layer
            // never changes the canonical path of an earlier solution.
            auto distant=[&]{
                for(;f.ring<=radius&&f.ring<=f.left;++f.ring,f.bank=0){
                    int end=f.forced>=0?f.forced+1:n;
                    f.bank=std::max(f.bank,f.forced>=0?f.forced:f.first);
                    for(;f.bank<end;++f.bank,f.index=0){
                        if(assigned[f.bank])continue;
                        auto [begin,stop]=extra(f.bank,f.ring);
                        if(begin+f.index>=stop)continue;
                        i=f.bank;k=begin+f.index++;cost=f.ring;
                        first=f.forced>=0?f.first:i+1;
                        return true;
                    }
                }
                return false;
            };
            bool found=f.alternate?(distant()||nearby()):(nearby()||distant());
            if(!found){pop();continue;}
            f.alternate=!f.alternate;
            --work;
            if(!fits(first,i,k))continue;
            mark(i,k,true);
            path.emplace_back(i,k);
            auto& child=stack.emplace_back(Frame{first,f.left-cost});
            child.axis=first;
            for(int j:displaced){
                std::vector<int> allowed;
                for(int value=0;value<sizes[j];++value){
                    if(fits(first,j,value))allowed.push_back(value);
                    if(child.forced>=0&&allowed.size()>=child.supported.size())break;
                }
                if(child.forced<0||allowed.size()<child.supported.size()){
                    child.forced=j;child.supported=std::move(allowed);
                    if(child.supported.empty())break;
                }
            }
            if(child.forced<0&&!child.left){reported=true;return true;}
        }
        return false;
    }
};
}
