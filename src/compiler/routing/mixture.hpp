#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace physical {
// Keys in the production ledger stay independent. Two products may share
// physical space only while their item and quality remain distinguishable.
struct SortKey {
    std::string item,quality;
    auto operator<=>(const SortKey&)const=default;
    bool accepts(const SortKey& product)const{
        return item==product.item&&(quality.empty()||quality==product.quality);
    }
};
struct Mixture {
    struct Part {
        double rate[2]{};
        int layers=1;
    };
    std::map<SortKey,Part> cargo;
    void add(const SortKey& key,int lane,double rate,int layers=1){
        if(key.item.empty()||lane<0||lane>1||!std::isfinite(rate)||rate<0||layers<1)
            throw std::invalid_argument("invalid mixed belt deposit");
        if(!rate)return;
        auto [i,fresh]=cargo.try_emplace(key);
        auto& part=i->second;
        if(!fresh&&part.layers!=layers)throw std::invalid_argument("unequal stack commitments");
        part.layers=layers;
        part.rate[lane]+=rate;
    }
    double rate(const SortKey& key)const{
        double q=0;
        for(auto& [k,p]:cargo)if(key.accepts(k))q+=p.rate[0]+p.rate[1];
        return q;
    }
    std::array<double,2> load()const{
        std::array<double,2> occupied{};
        for(auto& [_,p]:cargo)for(int i:{0,1})occupied[i]+=p.rate[i]/p.layers;
        return occupied;
    }
    double peak()const{
        auto q=load();
        return std::max(q[0],q[1]);
    }
    // A splitter preserves belt lanes. Turns never swap left and right.
    bool fits(double speed)const{return peak()<=speed/2+1.e-7;}
    // Each filtered product side-loads a single pure lane, even if it
    // arrived on both lanes. Check future outlets before committing a join.
    bool canDischargeWith(const Mixture& other,double speed)const{
        for(auto& [k,p]:other.cargo){
            auto at=cargo.find(k);
            double q=p.rate[0]+p.rate[1];
            if(at!=cargo.end())q+=at->second.rate[0]+at->second.rate[1];
            if(q>speed/2+1.e-7)return false;
        }
        return true;
    }
    void merge(const Mixture& other){
        for(auto& [k,p]:other.cargo)for(int i:{0,1})add(k,i,p.rate[i],p.layers);
    }
    Mixture extract(const SortKey& filter){
        Mixture result;
        for(auto i=cargo.begin();i!=cargo.end();)
            if(filter.accepts(i->first))result.cargo.insert(cargo.extract(i++));
            else ++i;
        return result;
    }
};
// The two sides of a collection belt can face different numbers of
// producers. Cut before either lane or a feed belt would be overbooked.
struct CollectionRow {
    std::vector<int> devices[2];
    std::map<std::string,double> feed[2];
    Mixture output;
    int size()const{return int(devices[0].size()+devices[1].size());}
    bool add(int machine,const Mixture& products,const std::map<std::string,double>& input,
             double feedSpeed,double beltSpeed,int maxDevices){
        if(size()>=maxDevices)return false;
        int first=devices[0].size()<=devices[1].size()?0:1;
        for(int side:{first,1-first}){
            auto next=output;
            for(auto& [key,part]:products.cargo)
                next.add(key,side,part.rate[0]+part.rate[1],part.layers);
            if(!next.fits(beltSpeed))continue;
            auto load=feed[side];
            bool fits=true;
            for(auto& [key,q]:input)if((load[key]+=q)>feedSpeed+1.e-7)fits=false;
            if(!fits)continue;
            output=std::move(next);
            feed[side]=std::move(load);
            devices[side].push_back(machine);
            return true;
        }
        return false;
    }
};

// A step represents one pure outlet. Stream identities do not constrain
// where its splitters sit or which face a feeder enters.
struct SortStep {
    struct Cut {int stream,join;double peak,otherPeak;};
    SortKey key;
    std::vector<Cut> cuts;
    bool last;
};
inline std::vector<SortStep> sortingPlan(const std::vector<CollectionRow>& rows,
        const std::vector<SortKey>& order,double speed,bool merge){
    std::map<int,Mixture> live;
    for(int i=0;i<int(rows.size());++i)live.emplace(i,rows[i].output);
    std::vector<SortStep> steps;
    for(int n=0;n<int(order.size());++n){
        bool last=n+1==int(order.size());
        auto key=order[n];
        double load=0;
        for(auto it=live.begin();it!=live.end();++it){
            auto& flow=it->second;
            int join=-1;
            auto lane=flow.load();
            double peak=std::max(lane[0],lane[1]),otherPeak=0;
            if(merge&&!last)for(auto next=std::next(it);next!=live.end();++next){
                auto other=next->second.load();
                if(std::max(lane[0]+other[0],lane[1]+other[1])>speed/2+1.e-7||
                   !flow.canDischargeWith(next->second,speed))continue;
                join=next->first;
                otherPeak=std::max(other[0],other[1]);
                flow.merge(next->second);
                live.erase(next);
                break;
            }
            auto match=flow.extract(key);
            double rate=match.rate(key);
            // A side feed uses only one lane even on a two-lane trunk.
            if(rate<=0||rate>speed/2+1.e-7||last!=flow.cargo.empty())return {};
            if(!load||load+rate>speed/2+1.e-7){
                steps.push_back({key,{},last});
                load=0;
            }
            steps.back().cuts.push_back({it->first,join,peak,otherPeak});
            load+=rate;
        }
    }
    return steps;
}
}
