#pragma once
#include "routing/network.hpp"
#include "placement/place.hpp"

namespace physical {
inline pair<Point,int> linkEnd(const FactoryState& s,int id,int port,bool output){
    if(id>=0){
        auto& t=s.tracks.at(id);
        return output?pair{t.end(),t.dir}:pair{t.start(),t.heading()};
    }
    auto& d=s.network->device(id);
    return {d.mouth(port,output),d.facing(port,output)};
}

inline void reserveNetwork(const FactoryState& s,Board& board){
    auto& net=*s.network;
    for(auto& d:net.plan.devices){
        board.claim(d.p);
        if(!d.join())board.claim(d.cell(1));
    }
    for(auto& e:net.plan.links){
        Point from=linkEnd(s,e.from,e.out,true).first,to=linkEnd(s,e.to,e.in,false).first;
        // Board::reserve owns the station mouths. A one-tile connection
        // uses the same square for both ends of this particular job.
        if(e.from<0&&(from!=to||e.to<0))board.claim(from);
        if(e.to<0&&to!=from)board.claim(to);
    }
}
inline void requestNetwork(const Problem& p,const FactoryState& s,const Board& board,
                           vector<Request>& jobs,vector<pair<int,int>>& contacts){
    auto& net=*s.network;
    for(int i=0;i<int(net.plan.links.size());++i){
        auto& e=net.plan.links[i];
        auto [a,h]=linkEnd(s,e.from,e.out,true);
        auto [b,z]=linkEnd(s,e.to,e.in,false);
        int grade=net.tiers[i],ceiling=e.tier?e.tier:p.hw.count();
        auto& job=jobs.emplace_back(Request{board.index(a),h,board.index(b),z,grade,ceiling,-1,0,0});
        if(e.from>=0&&s.tracks[e.from].leaveOnTap)job.firstLevel=s.tracks[e.from].tier;
        if(e.to>=0&&s.tracks[e.to].enterOnTap)job.lastLevel=s.tracks[e.to].tier;
        contacts.emplace_back(max(e.from,-1),max(e.to,-1));
    }
}

// Derive one passage per material. A common tail or a shared tile is
// installed once; each active material channel carries its own rate.
inline void indexNetwork(FactoryState& s,InstalledNetwork& installed,Circuit& c){
    auto& net=*s.network;
    auto& part=installed.passages[c.key];
    c.path.clear();
    c.terminals.clear();
    for(int id:net.order){
        auto& v=net.nodes.at(id);
        if(!v.items.contains(c.key))continue;
        auto& cells=installed.nodes.at(id);
        require(!cells.empty(),"empty network vertex");
        c.path.insert(c.path.end(),cells.begin(),cells.end());
        if(!v.outputs())c.terminals.push_back(cells.back());
        int side=v.items.at(c.key).lane;
        if(side>=0)for(int tile:cells)part.lanes.emplace(tile,side);
        if(id<0){
            part.devices.emplace(cells.front(),id);
        }else{
            auto& t=s.tracks[id];
            double flow=v.inputs()?net.streams.at(v.in[0]).at(c.key).rate:0.;
            size_t next=t.key==c.key?0:t.taps.size();
            for(size_t i=0;i<cells.size();++i){
                Point at=s.assets.at(cells[i]).p;
                while(next<t.taps.size()&&t.taps[next].p==at)flow+=t.taps[next++].amount;
                if(i+1<cells.size())part.segments.push_back({cells[i],cells[i+1],0,0,flow,-1});
            }
            require(next==t.taps.size(),"incomplete network contact");
        }
        for(int e:v.out)if(e>=0&&net.streams[e].contains(c.key)){
            auto& wire=net.plan.links[e];
            auto& carried=net.streams[e].at(c.key);
            int previous=cells.back(),socket=wire.out;
            for(int tile:installed.links.at(e)){
                if(carried.lane>=0)part.lanes.emplace(tile,carried.lane);
                part.segments.push_back({previous,tile,socket,0,carried.rate,e});
                c.path.push_back(tile);
                previous=tile;socket=0;
            }
            int next=installed.nodes.at(wire.to).front();
            part.segments.push_back({previous,next,socket,wire.in,carried.rate,e});
        }
    }
}

// Station endpoints, link flows and paths survive a slide of an interior
// hand. Prefix flows do not. Re-derive them from the new tap positions,
// leaving any other quote on this same set of paths unchanged.
inline void reindexNetwork(FactoryState& s){
    if(!s.installed)return;
    auto next=make_shared<InstalledNetwork>();
    next->nodes=s.installed->nodes;
    next->links=s.installed->links;
    for(auto& c:s.circuits)if(c.network)indexNetwork(s,*next,c);
    s.installed=move(next);
}

template<class Steps,class RoutingReport>
inline void installNetwork(const Problem& p,FactoryState& s,const Board& board,const map<int,Crossing>& gaps,
                           Steps steps,RoutingReport& report,int& job){
    auto& net=*s.network;
    auto installed=make_shared<InstalledNetwork>();
    installed->links.resize(net.plan.links.size());
    for(int i=0;i<int(net.plan.links.size());++i){
        auto& edge=net.plan.links[i];
        auto& key=net.streams[i].begin()->first;
        auto& path=installed->links[i];
        int start=int(s.assets.size());
        for(auto& step:steps(job++))
            path.push_back(s.add(board.point(step.cell),p.hw.belts.at(step.level).type(step.kind),step.dir,step.kind,key));
        if(path.empty())throw Blocked("unrouted network port",-1,key);
        int length=int(path.size());
        int station=max(edge.from,edge.to);
        report.legs.push_back({max(-1,edge.from),max(-1,edge.to),start,start+length});
        if(length>report.length){
            report.length=length;report.worst=station<0?-1:s.tracks[station].group;report.net=key;
        }
    }
    for(int id:net.order){
        auto& path=installed->nodes[id];
        auto& v=net.nodes.at(id);
        if(id<0){
            auto& d=net.device(id);
            int asset=s.add(d.p,d.name,d.dir,0,v.items.begin()->first);
            s.assets[asset].branchSide=d.side;
            path.push_back(asset);
            continue;
        }
        auto& t=s.tracks.at(id);
        if(t.enterOnTap){
            auto& incoming=installed->links.at(v.in[0]);
            if(incoming.empty())throw Blocked("overlapping network contacts",t.group,t.key);
            t.taps.front().routedTier=p.hw.grades.at(s.assets[incoming.back()].name);
            path.push_back(incoming.back());incoming.pop_back();
        }
        int count=1+distance(t.taps.front().p,t.taps.back().p)-int(t.leaveOnTap);
        for(int i=int(t.enterOnTap);i<count;++i){
            Point q=t.taps.front().p+delta[t.dir]*i;
            auto gap=gaps.find(board.index(q));
            if(gap==gaps.end())path.push_back(s.add(q,p.hw.belts[t.tier].name,t.dir,0,t.key));
            else{
                auto& g=gap->second;
                auto& name=p.hw.belts[g.level].tunnel;
                path.push_back(s.add(q,name,t.dir,1,t.key));
                path.push_back(s.add(q+delta[t.dir]*g.length,name,t.dir,2,t.key));
                i+=g.length;
            }
        }
        if(t.leaveOnTap){
            auto& outgoing=installed->links.at(v.out[0]);
            if(outgoing.empty())throw Blocked("overlapping network contacts",t.group,t.key);
            t.taps.back().routedTier=p.hw.grades.at(s.assets[outgoing.front()].name);
            path.push_back(outgoing.front());outgoing.erase(outgoing.begin());
        }
    }
    for(auto& c:s.circuits)if(c.network)indexNetwork(s,*installed,c);
    s.installed=move(installed);
}
} // namespace physical
