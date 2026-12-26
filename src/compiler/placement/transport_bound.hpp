#pragma once
#include "placement/transport.hpp"
#include <numeric>

namespace physical {
// A rate belongs to an inventory, not to any particular arm. Its box
// contains all admitted pickup/drop positions. Relaxing correlated poses
// and splitting a lot among customers can only reduce the minimum work.
struct TransportBound {
    struct Box {
        int left,right,top,bottom;
        void include(int x,int y){
            left=std::min(left,x);right=std::max(right,x);
            top=std::min(top,y);bottom=std::max(bottom,y);
        }
        int gap(const Box& b)const{
            return std::max({0,left-b.right,b.left-right})+
                   std::max({0,top-b.bottom,b.top-bottom});
        }
    };
    std::vector<Box> ports;
    std::vector<double> rates;
    void add(Box box,double amount){
        ports.push_back(box);
        rates.push_back(amount);
    }
    // The signed balance left of a seam is in [lo,hi]. A straddling
    // port may put its entire amount on either side. An excess of either
    // margin can remain unmatched anywhere, at zero cost.
    double projection(bool vertical,double excess)const{
        struct Event {int at;double lo,hi;};
        std::vector<Event> changes;
        changes.reserve(2*ports.size());
        for(size_t i=0;i<ports.size();++i){
            auto& p=ports[i];
            int l=vertical?p.left:p.top,r=vertical?p.right:p.bottom;
            double q=rates[i];
            changes.push_back({q>0?r:l,q,0});
            changes.push_back({q>0?l:r,0,q});
        }
        std::ranges::sort(changes,{},&Event::at);
        double lo=-std::max(0.,excess),hi=std::max(0.,-excess),work=0;
        int last=0;
        for(auto [at,a,b]:changes){
            work+=(at-last)*std::max({0.,lo,-hi});
            lo+=a;hi+=b;last=at;
        }
        return work;
    }
    // Item-tiles per second on this abstract port domain. Never a bound
    // on the bill, area, feasibility or improvement relative to a parent.
    double lower(size_t work)const{
        std::vector<size_t> a,b;
        std::vector<double> supply,demand;
        for(size_t i=0;i<rates.size();++i){
            double q=rates[i];
            if(!q)continue;
            (q>0?a:b).push_back(i);
            (q>0?supply:demand).push_back(std::abs(q));
        }
        if(a.empty()||b.empty())return 0.;
        double out=std::accumulate(supply.begin(),supply.end(),0.);
        double in=std::accumulate(demand.begin(),demand.end(),0.);
        double excess=out-in;
        auto cost=[&](int i,int j){return ports[a[i]].gap(ports[b[j]]);};
        if(!excess&&(a.size()==1||b.size()==1)){
            double value=0;
            for(int i=0;i<int(a.size());++i)for(int j=0;j<int(b.size());++j)
                value+=std::min(supply[i],demand[j])*cost(i,j);
            return value;
        }
        double sweep=projection(true,excess)+projection(false,excess);
        // Cap the price computation, never the set of legal assignments.
        if(work/a.size()/b.size()<a.size()+b.size())return sweep;
        std::vector<long long> v;
        double tol=std::max(std::abs(excess),std::numeric_limits<double>::epsilon()*std::max(out,in)*rates.size());
        nearbyDeliveries(supply,demand,cost,tol,[](int,int){return true;},&v);
        if(v.empty())return sweep;
        // A primal witness is an upper estimate. Certify a dual solution
        // instead: u_i=min_j(c_ij-v_j), so every u_i+v_j <= c_ij, even
        // if the flow solver stopped short due to roundoff.
        double dual=0;
        long long highest=0;
        for(int i=0;i<int(a.size());++i){
            long long u=cost(i,0)-v[0];
            for(int j=1;j<int(b.size());++j)u=std::min(u,cost(i,j)-v[j]);
            highest=std::max(highest,u);
            dual+=supply[i]*double(u);
        }
        for(size_t j=0;j<b.size();++j)dual+=demand[j]*double(v[j]);
        dual-=std::max(0.,excess)*double(highest)+std::max(0.,-excess)*double(std::max(0LL,std::ranges::max(v)));
        return std::max(sweep,dual);
    }
};
}
