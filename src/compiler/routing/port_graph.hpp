#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>
#include <span>

namespace physical {
// A complete pairing is given. To give 'output' its requested input,
// close ONE alternating cycle. Other ports keep their original mates.
// This local test is exact only with fixed roles and one use per socket.
struct SocketMatch {
    using List=std::vector<int>;
    // Contract the matched arcs. u -> v means u can take v's input.
    // One reverse search from i gives *all* inputs that can be forced
    // without changing the fixed prefix. A new edge is extendible iff
    // its owner can return to i. The path also supplies the rotation.
    struct Rotation {
        const std::vector<List>& allowed;
        std::vector<List> incoming;
        List owner,next,pending,options;
        explicit Rotation(const std::vector<List>& a):allowed(a),incoming(a.size()),owner(a.size(),-1),next(a.size()){}
        bool bind(const List& mate){
            int n=int(mate.size());
            if(allowed.size()!=mate.size())return false;
            for(int u=0;u<n;++u){
                for(int j:allowed[u]){
                    if(j<0||j>=n)return false;
                    incoming[j].push_back(u);
                }
                int j=mate[u];
                if(j<0||j>=n||owner[j]!=-1||std::ranges::find(allowed[u],j)==allowed[u].end())return false;
                owner[j]=u;
            }
            return true;
        }
        void extend(const List& mate,int i,int first,std::uint64_t* work=nullptr){
            std::ranges::fill(next,-1);
            pending.assign(1,i);next[i]=i;
            for(size_t k=0;k<pending.size();++k){
                int v=pending[k];
                auto& from=incoming[mate[v]];
                if(work)*work+=from.size();
                for(int u:from)if(u>=first&&next[u]<0){
                    next[u]=v;
                    pending.push_back(u);
                }
            }
            options.clear();
            for(int j:allowed[i])if(next[owner[j]]>=0)options.push_back(j);
        }
        bool apply(List& mate,int i,int input){
            if(std::ranges::find(options,input)==options.end())return false;
            for(int v=owner[input];v!=i;v=next[v]){
                mate[v]=mate[next[v]];
                owner[mate[v]]=v;
            }
            mate[i]=input;owner[input]=i;
            return true;
        }
    };
    static List force(const std::vector<List>& allowed,List mate,int output,int input){
        if(output<0||output>=int(mate.size()))return {};
        Rotation path(allowed);
        if(!path.bind(mate))return {};
        path.extend(mate,output,0);
        if(!path.apply(mate,output,input))return {};
        return mate;
    }
    template<class Choose>
    static List assign(const std::vector<List>& allowed,List mate,Choose choose,std::uint64_t* work=nullptr){
        Rotation path(allowed);
        if(!path.bind(mate))return {};
        for(int i=0;i<int(mate.size());++i){
            path.extend(mate,i,i,work);
            int input=choose(i,path.options,mate);
            if(!path.apply(mate,i,input))return {};
        }
        return mate;
    }
};

// One entrance, an ordered sequence of withdrawal stations, no continuation.
// The degree word stores children minus one. No whole-tree rank is needed.
struct OrderedSkeletons {
    using Spans=std::vector<std::pair<int,int>>;
    using Word=std::vector<int>;
    static Word degrees(int n,int k){
        if(k<0||k>=n)throw std::invalid_argument("invalid ordered tree size");
        Word w(n-k-1,0);
        for(int j=0;j<k;++j){w.push_back(1);w.push_back(-1);}
        w.push_back(-1);
        return w;
    }
    // A sum of -1 gives one valid cyclic shift. Each tree has exactly
    // n+k preimages, so uniform shuffling is uniform at fixed n,k.
    static Spans decode(std::span<const int> word){
        int sum=0,low=0;
        size_t first=0;
        for(size_t i=0;i<word.size();++i){
            sum+=word[i];
            if(sum<low){low=sum;first=i+1;}
        }
        if(sum!=-1)throw std::invalid_argument("invalid ordered tree balance");
        Spans out;
        std::vector<size_t> pending;
        int station=0;
        for(size_t i=0;i<word.size();++i){
            int degree=word[(first+i)%word.size()];
            if(degree==1){
                pending.push_back(out.size());
                out.emplace_back(station,-1);
            }else if(degree==0)++station;
            else if(degree==-1){
                ++station;
                if(!pending.empty()){
                    out[pending.back()].second=station;
                    pending.pop_back();
                }
            }else throw std::invalid_argument("unknown ordered tree degree");
        }
        return out;
    }
    template<class Choose>
    static Spans draw(int n,int k,Choose choose){
        auto w=degrees(n,k);
        for(size_t i=w.size();i>1;--i)std::swap(w[i-1],w[i-1-choose(i)]);
        return decode(w);
    }
    // A resumable traversal chooses degrees directly. Do not enumerate
    // all permutations of indistinguishable forks or cyclic shifts.
    template<class Choose>
    static Spans prefix(int n,int k,Choose choose){
        if(k<0||k>=n)throw std::invalid_argument("invalid ordered tree size");
        int unary=n-k-1,leaves=k+1,open=1;
        Word word;
        word.reserve(n+k);
        while(open){
            std::array<int,3> options;
            size_t count=0;
            if(unary)options[count++]=0;
            if(leaves&&(open>1||(!unary&&!k)))options[count++]=-1;
            if(k)options[count++]=1;
            int degree=options[choose(count)];
            word.push_back(degree);
            open+=degree;
            if(degree==0)--unary;
            else if(degree==1)--k;
            else --leaves;
        }
        return decode(word);
    }
};
} // namespace physical
