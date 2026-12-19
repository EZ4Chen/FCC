#pragma once
#include "search/state.hpp"

namespace physical {
// A pick is selected in local bank coordinates. Only the finished bank
// is rotated, so a placement never changes the chosen lane or swing time.
struct Transfer {
    Asset arm{};
    Point tap{};
    double capacity=0;
    int price=INT_MAX;
    bool better(int weight,double rate)const{
        return weight<price||(weight==price&&rate>capacity+eps);
    }
    void consider(const Hardware& hw,const string& key,Point base,int dir,Point belt,Point machine,
                  Point outward,double load,bool filtered){
        Stroke candidate{belt-base,machine-base,{}};
        if(load>0)swap(candidate.from,candidate.to);
        int height=load>0?hw.layers(key):1;
        for(auto& a:hw.arms){
            if(!a.spans||a.weight>price||(height>1?!hw.stacks(a,key):a.full)||(filtered&&a.filters<=0))continue;
            candidate.bias=load>0?outward:(a.offset?Point{}:delta[dir]*-1);
            if(!candidate.legal(a,dir))continue;
            double rate=candidate.rate(a,height>1?height:hw.hand(a,key));
            // Leave a margin for belt tracking and interrupted pickups.
            if(rate+eps<abs(load)*1.25||!better(a.weight,rate))continue;
            capacity=rate;price=a.weight;tap=belt;
            arm={base,a.name,dir,0,{},height>1?height:0};
            arm.stroke=candidate;
        }
    }
    // A tile on the edge of a multi-tile machine is a legal transfer
    // position. An adjacent corner may swing faster than its centre.
    void face(const Hardware& hw,const string& key,Point base,int dir,Point belt,Point origin,int z,
              Point outward,double load,bool filtered){
        auto shift=base-origin;
        for(int j=0;j<z;++j){
            Point local=outward.x?Point{outward.x<0?0:z-1,j}:Point{j,outward.y<0?0:z-1};
            if(abs(local.x-shift.x)>3||abs(local.y-shift.y)>3)continue;
            consider(hw,key,base,dir,belt,origin+local,outward,load,filtered);
        }
    }
};
}
