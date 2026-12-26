#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

namespace physical {
// A complete pairing is given. To give 'output' its requested input,
// close ONE alternating cycle. Other ports keep their original mates.
// This local test is exact only with fixed roles and one use per socket.
struct SocketMatch {
    using List=std::vector<int>;
    static List force(const std::vector<List>& allowed,const List& mate,int output,int input){
        int n=int(mate.size());
        if(output<0||input<0||output>=n||input>=n||allowed.size()!=mate.size())return {};
        auto permits=[&](int a,int b){return std::ranges::find(allowed[a],b)!=allowed[a].end();};
        if(!permits(output,input))return {};
        List owner(n,-1);
        for(int i=0;i<n;++i){
            int j=mate[i];
            if(j<0||j>=n||owner[j]!=-1||!permits(i,j))return {};
            owner[j]=i;
        }
        if(mate[output]==input)return mate;
        // Contract the matched arcs. Each hop u -> v now stands for
        // u taking the input previously occupied by v.
        List previous(n,-1),pending{owner[input]};
        previous[pending.front()]=output;
        for(size_t k=0;k<pending.size()&&previous[output]<0;++k){
            int u=pending[k];
            for(int j:allowed[u]){
                if(j<0||j>=n)return {};
                int v=owner[j];
                if(previous[v]>=0)continue;
                previous[v]=u;
                pending.push_back(v);
            }
        }
        if(previous[output]<0)return {};
        auto next=mate;
        int v=output;
        do{
            next[previous[v]]=mate[v];
            v=previous[v];
        }while(v!=output);
        return next;
    }
};

// One entrance, an ordered sequence of withdrawal stations, no continuation.
// Index a whole tree by number of forks and rank, without materialising its
// siblings. Counts saturate only for indexing, never for an exclusion proof.
class OrderedSkeletons {
    using Index=std::uint64_t;
    using Spans=std::vector<std::pair<int,int>>;
    static constexpr auto limit=std::numeric_limits<Index>::max();
    int stations;
    static Index product(Index a,Index b){return b&&a>limit/b?limit:a*b;}
    static Index scaled(Index value,Index numerator,Index denominator){
        Index g=std::gcd(numerator,denominator);
        return product(value/(denominator/g),numerator/g);
    }
    void expand(Spans& spans,int lo,int n,int k,Index rank)const{
        while(k>0){
            Index straight=count(n-1,k);
            if(rank<straight){++lo;--n;continue;}
            rank-=straight;
            for(int i=1;i<n;++i)for(int a=std::max(0,k-n+i);a<std::min(k,i);++a){
                int b=k-1-a;
                Index right=count(n-i,b);
                Index block=product(count(i,a),right);
                if(rank>=block){rank-=block;continue;}
                spans.emplace_back(lo,lo+i);
                expand(spans,lo,i,a,rank/right);
                expand(spans,lo+i,n-i,b,rank%right);
                return;
            }
            throw std::logic_error("missing ordered skeleton");
        }
    }
public:
    explicit OrderedSkeletons(int n):stations(n){}
    Index count(int n,int k)const{
        if(n>stations||n<=0||k<0||k>=n)return 0;
        // Catalan(k) * choose(n+k-1,2k). Cancel before multiplying.
        Index trees=1;
        for(Index i=1;i<=Index(k)&&trees<limit;++i)trees=scaled(trees,4*i-2,i+1);
        Index slots=Index(n)+k-1,extra=std::min(2*Index(k),Index(n-k-1));
        Index placements=1;
        for(Index i=1;i<=extra&&placements<limit;++i)placements=scaled(placements,slots-extra+i,i);
        return product(trees,placements);
    }
    Spans at(int n,int k,Index rank)const{
        if(rank>=count(n,k))throw std::out_of_range("ordered skeleton rank");
        Spans out;
        expand(out,0,n,k,rank);
        return out;
    }
};
} // namespace physical
