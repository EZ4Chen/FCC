#pragma once
#include "routing/branch.hpp"

namespace physical {

// Two rows can form a return loop. Removing either alone pins the other
// connection to the far side. Cut the entire run between fixed trunk
// points and negotiate all takeoffs as a single change.
struct SupplyRun {
    SupplyCut cut;
    vector<int> tracks;
};
vector<SupplyRun> throughRuns(const Problem& p,const FactoryState& s){
    auto cuts=supplyCuts(p,s);
    ranges::sort(cuts,{},[](auto& v){return pair{v.circuit,v.begin};});
    vector<SupplyRun> runs;
    for(size_t i=0;i<cuts.size();){
        size_t end=i+1;
        while(end<cuts.size()&&cuts[end].circuit==cuts[i].circuit&&cuts[end-1].next==cuts[end].track)++end;
        auto& c=s.circuits[cuts[i].circuit];
        auto& last=cuts[end-1];
        SupplyRun run{cuts[i],{}};
        auto& cut=run.cut;
        int dir=c.inward;
        if(end>i+1&&c.through&&cut.heading==dir&&last.exit==dir&&
           cut.a+delta[dir]*distance(cut.a,last.b)==last.b){
            cut.b=last.b;cut.end=last.end;cut.next=last.next;cut.exit=last.exit;
            for(size_t j=i;j<end;++j)run.tracks.push_back(cuts[j].track);
            runs.push_back(move(run));
        }
        i=end;
    }
    return runs;
}

struct TrunkWindow:FrozenWindow {
    struct Leaf {int track,dir;Point head,tail;bool reverse;};
    vector<Leaf> rows;
    int length;
    TrunkWindow(const Problem& p,const FactoryState& s,const SupplyRun& run)
       :FrozenWindow(p,s,run.cut),length(distance(cut.a,cut.b)){
        if(length+1<2*int(run.tracks.size()))throw Blocked("insufficient splitter pitch");
        for(int id:run.tracks){
            auto& t=s.tracks[id];
            Point first=t.taps.front().p,last=t.taps.back().p;
            auto away=[&](Point q){return abs(laneAt(q,cut.heading)-laneAt(cut.a,cut.heading));};
            bool reverse=away(last)<away(first);
            if(reverse)swap(first,last);
            int dir=(t.dir+(reverse?2:0))%4;
            if(first+delta[dir]*distance(first,last)!=last)throw Blocked("indirect branch row");
            terminal(first,last,dir);
            rows.push_back({id,dir,first,last,reverse});
        }
    }
    bool fits(const Leaf& row,const ForkSite& v)const{
        auto clear=[&](Point q){return !fixed.wall[fixed.index(q)];};
        return clear(v.trunk)&&clear(v.leaf())&&
               (v.trunk==cut.a||clear(v.input()))&&clear(v.onward())&&
               (v.takeoff()==row.head||clear(v.takeoff()));
    }
    using Choice=pair<int,vector<ForkSite>>;
    vector<Choice> proposals()const{
        // Reverse distances offer both sides of the spine to each row.
        // Keep a bounded set of ordered, non-overlapping site assignments.
        int tier=s.circuits[cut.circuit].tier;
        vector<int> label(4*fixed.n);
        vector<Choice> partial(1);
        for(int i=0;i<int(rows.size());++i){
            auto& row=rows[i];
            Request query{-1,0,fixed.index(row.head),row.dir,tier,p.hw.count(),-1,0,0};
            guide::cpu({fixed.wall.data(),fixed.w,p.hw.channels.reach},fixed.n,&query,1,label.data());
            vector<Choice> next;
            int limit=length-2*(int(rows.size())-i-1);
            for(int k=2*i;k<limit;++k)for(int side:{-1,1}){
                ForkSite v{row.track,cut.a+delta[cut.heading]*k,cut.heading,side,row.reverse};
                if(!fits(row,v))continue;
                int cost=label[4*fixed.index(v.takeoff())+v.dir];
                if(cost>=guide::unreachable)continue;
                for(auto& [total,path]:partial){
                    if(!path.empty()&&distance(cut.a,path.back().trunk)+2>k)continue;
                    if(next.size()==12&&total+cost>next.back().first)continue;
                    Choice proposal{total+cost,path};
                    proposal.second.push_back(v);
                    auto where=ranges::lower_bound(next,proposal);
                    next.insert(where,move(proposal));
                    if(next.size()>12)next.pop_back();
                }
            }
            partial=move(next);
            if(partial.empty())break;
        }
        for(auto& [_,sites]:partial)sites.front().together=int(sites.size());
        return partial;
    }

    void apply(span<const ForkSite> sites,FactoryState& next,Routing& routing)const{
        if(sites.size()!=rows.size())throw Blocked("incomplete trunk decision");
        auto wall=fixed.wall;
        vector<Request> jobs;
        vector<int> feeds,takeoffs;
        int tier=s.circuits[cut.circuit].tier;
        auto connect=[&](Point a,Point b,int end){
            int id=int(jobs.size());
            jobs.push_back({fixed.index(a),cut.heading,fixed.index(b),end,tier,p.hw.count(),-1,0,0});
            wall[fixed.index(a)]=wall[fixed.index(b)]=1;
            return id;
        };
        Point start=cut.a;
        int previous=-2;
        for(int i=0;i<int(rows.size());++i){
            auto& v=sites[i];auto& row=rows[i];
            if(v.trunk.x<0||v.trunk.y<0||v.trunk.x>=s.width||v.trunk.y>=s.height)
                throw Blocked("trunk outside site");
            int k=distance(cut.a,v.trunk);
            if(v.track!=row.track||v.dir!=cut.heading||v.reverse!=row.reverse||
               v.together!=(i?1:int(rows.size()))||v.release!=-1||k<previous+2||
               k>=length||cut.a+delta[cut.heading]*k!=v.trunk)throw Blocked("invalid trunk decision");
            if(!fits(row,v))throw Blocked("unavailable splitter site");
            wall[fixed.index(v.trunk)]=wall[fixed.index(v.leaf())]=1;
            feeds.push_back(v.trunk==start?-1:connect(start,v.input(),v.dir));
            takeoffs.push_back(connect(v.takeoff(),row.head,row.dir));
            previous=k;start=v.onward();
        }
        int exit=connect(start,cut.b,cut.exit);
        vector<int> ends(jobs.size());
        vector<Step> steps(4*fixed.n);
        int stats[4]{};
        Congestion feedback;
        int ok=routeChannels(fixed.w,fixed.n,wall.data(),locks.data(),int(locks.size()),
                 jobs.data(),int(jobs.size()),12,5+8*7,steps.data(),int(steps.size()),ends.data(),stats,
                 &feedback,nullptr,nullptr,nullptr,p.hw.channels);
        require(ok!=-3,"trunk route resource error");
        if(ok<0)throw Blocked("trunk routes compete");
        strip(next,routing);
        auto& c=next.circuits[cut.circuit];
        auto append=[&](vector<int>& path,int job,int src,int dst,bool spine){
            if(job<0)return;
            int begin=int(next.assets.size());
            for(int i=job?ends[job-1]:0;i<ends[job];++i){
                auto& step=steps[i];
                if(spine&&step.dir!=cut.heading)throw Blocked("bent supply trunk");
                auto& name=p.hw.belts.at(step.level).type(step.kind);
                path.push_back(next.add(fixed.point(step.cell),name,step.dir,step.kind,c.key));
            }
            routing.legs.push_back({src,dst,begin,int(next.assets.size())});
        };
        vector<int> spine;
        auto& belt=p.hw.belts.at(tier);
        int last=cut.previous;
        for(int i=0;i<int(rows.size());++i){
            auto& v=sites[i];auto& row=rows[i];
            append(spine,feeds[i],last,row.track,true);
            int splitter=next.add(v.trunk,belt.splitter,v.dir,0,c.key);
            next.assets[splitter].branchSide=v.side;
            spine.push_back(splitter);
            auto& branch=c.branches.emplace_back(Branch{row.track,splitter,{}});
            append(branch.path,takeoffs[i],-1,row.track,false);
            auto& track=next.tracks[row.track];
            if(row.reverse)ranges::reverse(track.taps);
            track.dir=row.dir;track.leaveOnTap=false;
            for(Point q=row.head;q!=row.tail;){
                q=q+delta[row.dir];
                branch.path.push_back(next.add(q,belt.name,row.dir,0,c.key));
            }
            last=row.track;
        }
        append(spine,exit,last,cut.next,true);
        c.path.insert(c.path.begin()+cut.begin,spine.begin(),spine.end());
        next.shipments=solve_static({p,next}).shipments;
        routing.record(stats,feedback);
        if(feedback.hits)routing.contention[c.key]+=feedback.hits;
    }
};

// Remove a now empty turn column, retaining the final output belt at
// the real edge. A crossing, inlet, machine or other fixed entity vetoes it.
bool closeTurnColumn(const Problem& p,FactoryState& s,Routing& routing){
    int edge=s.width-1;
    vector<bool> removed(s.assets.size());
    bool any=false;
    for(auto& c:s.circuits)if(c.opposedOutput&&c.inward==1&&c.boundary.x==edge){
        if(c.path.size()<2)return false;
        int end=c.path.back(),prior=c.path[c.path.size()-2];
        auto& last=s.assets[prior];
        if(last.p+delta[1]!=c.boundary||last.kind||last.dir!=1||last.branchSide)return false;
        removed[end]=true;any=true;
    }
    if(!any)return false;
    for(int i=0;i<int(s.machines.size());++i)
        if(s.machines[i].origin.x+p.module(i).extent(s.machines[i].turn).x>edge)return false;
    for(int i=0;i<int(s.assets.size());++i)if(!removed[i]){
        auto& a=s.assets[i];
        if(a.p.x+p.hw.side(a.name)>edge||(a.branchSide&&a.other().x>=edge))return false;
    }
    for(auto& c:s.circuits)if(removed[c.path.back()]){
        c.path.pop_back();c.boundary=s.assets[c.path.back()].p;
    }
    removeBeltAssets(s,routing,removed);
    --s.width;
    return true;
}
}
