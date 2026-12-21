#pragma once
#include "routing/channel.hpp"
#include <algorithm>
#include <deque>
#include <memory>
#include <stdexcept>
#include <vector>

// Reverse shortest paths on the static board. One state per (tile, heading).
// Omit live congestion, reservations, tier premiums and path self-intersection:
// these can only remove transitions or increase their cost. Lack of a reverse
// path proves inaccessibility. A finite estimate is never a feasibility proof.
namespace guide {
constexpr int unreachable=0x3fffffff;
#ifdef __CUDACC__
#define FCC_BOTH __device__ __host__
#else
#define FCC_BOTH
#endif
struct Grid {
    const unsigned char* wall;
    int stride,range;
    // The discounted negotiation price is 10 per step plus at least 14
    // for a pair, less at most 2 per buried step. Long modded tunnels can
    // therefore cost less than a straight surface run. Tariff refinement
    // uses only reachability from these labels, not the distance estimate.
    FCC_BOTH static int crossing(int span){
        int discounted=8*span+14;
        return discounted<10*span?discounted:10*span;
    }
    FCC_BOTH bool valid(int p,const Request& t)const{
        return p==t.a||(!wall[p]&&p!=t.b);
    }
    template<class Offer>
    FCC_BOTH void back(int z,int score,const Request& t,Offer offer)const{
        int h=z%4,q=z/4;
        if(q==t.a)return;
        int step=h==0?-stride:h==1?1:h==2?stride:-1;
        int p=q-step;
        if(valid(p,t)){
            offer(p*4+h,score+10);
            offer(p*4+(h+1)%4,score+16);
            offer(p*4+(h+3)%4,score+16);
        }
        // A final underground outlet can be the sink itself. Ordinary
        // jumps must have a clear outlet *before* the next belt square.
        if(q==t.b&&h==t.end){
            for(int k=2;k<=range;k++){
                int u=q-k*step;
                if(valid(u,t))offer(u*4+h,score+crossing(k));
            }
        }
        if(wall[p]||p==t.b||p==t.a)return;
        for(int k=3;k<=range+1;k++){
            int u=q-k*step;
            if(valid(u,t))offer(u*4+h,score+crossing(k-1)+10);
        }
    }
};
#undef FCC_BOTH

#ifndef __CUDACC__
inline void cpu(Grid board,int cells,const Request* jobs,int count,int* out){
    const int states=cells*4;
    std::vector<unsigned char> active(states);
    std::deque<int> todo;
    for(int j=0;j<count;++j,out+=states){
        auto& job=jobs[j];
        std::fill_n(out,states,unreachable);
        auto offer=[&](int z,int d){
            if(d>=out[z])return;
            out[z]=d;
            if(active[z])return;
            active[z]=1;
            if(!todo.empty()&&d<out[todo.front()])todo.push_front(z);
            else todo.push_back(z);
        };
        for(int h=0;h<4;h++)if((h+2)%4!=job.end)offer(4*job.b+h,0);
        while(!todo.empty()){
            int z=todo.front();todo.pop_front();
            active[z]=0;
            board.back(z,out[z],job,offer);
        }
    }
}
#endif

#ifdef FCC_CUDA
bool available() noexcept;
// One worker may run many independent guides. The owning scope ends
// before a worker returns to the host or exits.
class CudaWorkspace {
    struct Scratch;
    std::unique_ptr<Scratch> storage;
public:
    CudaWorkspace();
    ~CudaWorkspace();
    void run(Grid board,int cells,const Request* jobs,int count,int* out);
    void close();
};
#endif
}
