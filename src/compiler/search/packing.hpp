#pragma once
#include "search/arrangement.hpp"

namespace physical {

inline Bounds rigidBounds(const Arrangement& d,const Mapping& m,const FactoryState& s){
    auto fixed=machineBounds(m.p,s);
    // Cover may slide an arm to open a power site.
    if(d.grid!=GridPolicy::Cover)
        for(size_t i=0;i<m.banks.size();++i)for(auto& a:m.banks[i].assets)
            if(m.p.hw.arm(a.name))fixed.include(m.banks[i].position(d.floor.poses[i],a.p),1);
    return fixed;
}

// A side trim translates all banks by the same vector. Internal belt
// taps stay in the body, whereas the external inlet strip can move.
// This bound says nothing about a different pose, cover or grouping.
inline int trimLowerBound(Bounds fixed,const Arrangement& d,const FactoryState& s){
    if(d.grid!=GridPolicy::Cover)for(auto& c:s.circuits)if(!c.fluid&&!c.input)
        for(int id:c.tracks)for(auto& tap:s.tracks.at(id).taps)fixed.include(tap.p,1);
    return fixed.area();
}

// This part of the footprint is fixed before outlet reservation. It
// remains a lower bound when a deferred reservation is resumed.
inline int areaLowerBound(const Arrangement& d,const Mapping& m,const FactoryState& s){
    auto fixed=rigidBounds(d,m,s);
    for(auto& c:s.circuits)if(!c.fluid){
        if(c.output&&!c.input&&!c.through&&!c.opposedOutput&&!c.secondOutlet){
            // The tangential lane may move during reservation. The rectangle
            // between a rigid machine and ANY admissible outlet contains
            // the projection of that machine onto the admissible interval.
            auto q=c.boundary;
            if(c.range.pitch){
                int lane=laneAt(s.machines.front().origin,c.inward);
                q=s.edge((c.inward+2)%4,clamp(lane,c.range.lo,c.range.hi));
            }
            fixed.include(q,1);
        }
        if(d.grid!=GridPolicy::Cover)for(int id:c.tracks)
            for(auto& tap:s.tracks.at(id).taps)fixed.include(tap.p,1);
    }
    return fixed.area();
}

// A hard area limit is independent of the objective and the proposed
// route. Report the lower bound even at equality for independent checks.
inline bool overArea(int limit,const Arrangement& d,const Mapping& m,const FactoryState& s,int& lower,J& event){
    lower=areaLowerBound(d,m,s);
    event["area_lower_bound"]=lower;
    if(lower>limit){event["limit"]=limit;return true;}
    return false;
}

// A rectangle of area A and aspect r has long side sqrt(A*max(r,1/r)).
// Use the installed bank envelopes (including service strips), not a
// machine count, to propose shorter intervals. This is a packing scale,
// never a bound on the legal lengths or a reason to reject a layout.
inline optional<Arrangement> splitLongBanks(const Mapping& m,const Arrangement& parent,double aspect,int openingSpan=0){
    double area=0;
    vector<int> owner(m.p.owner.size(),-1);
    for(int i=0;i<int(m.banks.size());++i){
        auto& b=m.banks[i];
        area+=double(b.size.x)*b.size.y;
        for(auto& [id,_]:b.devices)owner[id]=i;
    }
    if(area<=0)return {};
    const double span=sqrt(area*(aspect>0?max(aspect,1./aspect):1.));
    Arrangement next;
    next.depth=parent.depth;next.gap=parent.gap;next.opposed=parent.opposed;
    next.partition=parent.partition;
    next.batchInputs=parent.batchInputs;next.expedited=parent.expedited;
    next.grid=parent.grid;
    auto& cuts=next.partition.cuts;
    for(auto& row:m.graph.rows){
        if(row.coupled())continue;
        auto& ids=row.devices;
        for(int first=0,end,n=int(ids.size());first<n;first=end){
            int group=owner.at(ids[first]);
            for(end=first+1;end<n&&owner.at(ids[end])==group;++end){}
            if(group<0||end==first+1)continue;
            auto size=m.banks[group].size;
            // Only preempt the ordinary opening for an envelope too long
            // in both rotations. Later feedback can still split shorter rows.
            int length=max(size.x,size.y);
            if(length<=openingSpan)continue;
            int parts=min(end-first,int(ceil(length/span)));
            if(parts<=1)continue;
            // Recreate both implicit boundaries as well. Otherwise an
            // adjacent row could absorb the shortened interval at mapping.
            if(first)cuts.insert(ids[first]);
            if(end<n)cuts.insert(ids[end]);
            for(int j=1;j<parts;++j)cuts.insert(ids[first+(end-first)*j/parts]);
        }
    }
    if(cuts==parent.partition.cuts)return {};
    return next;
}

// Project the bank rectangles on each axis. A gap in the union separates
// two sets of banks, even when neither outer edge can move. Keep routing
// space at the seam and submit the largest area reduction as a new pose.
// Pipes, external stations, power and belt crossings are all solved again.
inline bool closeInteriorGap(Floorplan& f,const Mapping& m){
    struct Cut {int gain=0,axis=0,at=0,removed=0;} best;
    int keep=Floorplanner::routingGap(m);
    for(int axis:{0,1}){
        vector<pair<int,int>> spans;
        for(size_t i=0;i<f.poses.size();++i){
            auto& pose=f.poses[i];
            auto size=m.banks[i].box(pose.turn);
            int lo=axis?pose.pos.y:pose.pos.x;
            spans.emplace_back(lo,lo+(axis?size.y:size.x));
        }
        ranges::sort(spans);
        int end=-1;
        for(auto [lo,hi]:spans){
            int space=lo-end-keep;
            if(end>=0&&space>0){
                int gain=space*(axis?f.width:f.height);
                if(gain>best.gain)best={gain,axis,lo,space};
            }
            end=max(end,hi);
        }
    }
    if(!best.gain)return false;
    for(auto& pose:f.poses){
        int& pos=best.axis?pose.pos.y:pose.pos.x;
        if(pos>=best.at)pos-=best.removed;
    }
    (best.axis?f.height:f.width)-=best.removed;
    return true;
}

} // namespace physical
