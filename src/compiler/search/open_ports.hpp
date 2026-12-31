#pragma once
#include "search/joint_choices.hpp"
#include <algorithm>
#include <cstdlib>

namespace physical {
// Generate a directed acyclic port graph without first selecting paths
// or source shares. A vertex is ready when its input arity is available.
// For any legal target, following a topological order and taking exactly
// its incoming sockets is a witness in this domain.
struct OpenPorts {
    using Row=std::vector<int>;
    struct Socket {int node,index;};
    JointChoices::Trial& trial;
    size_t pick(JointChoices::Axis axis,size_t n){return trial.choose(axis,n);}
    int quantity(int maximum,int preferred=0){
        // No arbitrary cap by station count. The caller supplies a physical
        // area bound. Short counts are exposed first, with a resumable tail.
        int count=0;
        while(count<maximum&&pick(JointChoices::DeviceCount,2))++count;
        return count==0?preferred:count<=preferred?count-1:count;
    }
    template<class Add,class Connect>
    bool build(Row supply,Row demand,int slots,Add add,Connect connect,bool boundary=false){
        if(supply.empty()||demand.empty())return false;
        enum Kind { Head, Deposit, Draw, Fork, Join, Cross, End, Kinds };
        std::array<Row,Kinds> bag;
        auto roles=[&](Row& items,Kind extreme,Kind middle){
            // Every nonempty subset can be a boundary. At least one
            // deposit must start a path and one withdrawal must end one.
            // Use the FIRST boundary as the witness for each subset.
            size_t required=pick(JointChoices::Assignment,items.size());
            for(size_t i=0;i<items.size();++i){
                bool pass=i<required||(i>required&&pick(JointChoices::Assignment,2));
                bag[pass?middle:extreme].push_back(items[i]);
            }
        };
        if(boundary){
            bag[Head]=supply;bag[End]=demand;
        }else{
            roles(supply,Head,Deposit);roles(demand,End,Draw);
        }
        int imbalance=int(bag[End].size())-int(bag[Head].size());
        int room=slots-std::abs(imbalance);
        if(room<0)return false;
        int pairs=quantity(room/2,int(!boundary&&!imbalance&&room>=2));
        int forks=std::max(0,imbalance)+pairs,joins=std::max(0,-imbalance)+pairs;
        int crosses=quantity(room-2*pairs);
        constexpr int in[]={0,1,1,1,2,2,1},out[]={1,1,1,2,1,2,0};
        for(auto [kind,count]:{std::pair{Fork,forks},{Join,joins},{Cross,crosses}})
            for(int i=0;i<count;++i)bag[kind].push_back(add(in[kind],out[kind]));
        std::vector<Socket> available;
        auto pop=[&](auto& list){
            auto i=pick(JointChoices::Assignment,list.size());
            auto v=list[i];
            list[i]=list.back();list.pop_back();
            return v;
        };
        size_t remaining=supply.size()+demand.size()+forks+joins+crosses;
        while(remaining--){
            std::array<int,Kinds> ready{};
            size_t n=0;
            for(int kind=0;kind<Kinds;++kind){
                if(bag[kind].empty()||available.size()<size_t(in[kind]))continue;
                // With no new source, consuming the last available socket
                // would leave every remaining vertex without a predecessor.
                if(kind==End&&remaining&&available.size()==1&&bag[Head].empty())continue;
                if(kind==Join&&available.size()==2&&!bag[Cross].empty()&&bag[Head].empty()&&bag[Fork].empty())continue;
                ready[n++]=kind;
            }
            if(!n)return false;
            int kind=ready[pick(JointChoices::Graph,n)];
            // Unbound devices of one arity have no identity until use.
            // Grade, geometry and mode are chosen after the graph closes.
            int at;
            if(kind==Fork||kind==Join||kind==Cross){
                at=bag[kind].back();
                bag[kind].pop_back();
            }else at=pop(bag[kind]);
            for(int j=0;j<in[kind];++j)connect(pop(available),Socket{at,j});
            for(int j=0;j<out[kind];++j)available.push_back({at,j});
        }
        return available.empty();
    }
};
} // namespace physical
