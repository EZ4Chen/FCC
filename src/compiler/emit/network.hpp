#pragma once
#include "routing/network.hpp"
#include "placement/equipment.hpp"

namespace physical {
// Check the installed tile graph, independently from the max-flow solution.
// One physical face may be shared by declared lanes, never by other routes.
inline void reviewNetwork(const Problem& p,const FactoryState& s,const Board& board,set<int>& used,
                          SharedBelts& shared,TransportDemand* demand,vector<double>* traffic){
    if(!s.network)return;
    require(bool(s.installed),"uninstalled junction graph");
    auto& net=*s.network;
    auto& installed=*s.installed;
    set<int> owned;
    set<pair<Point,Point>> links;
    auto at=[&](Point q){return board.surface.at(board.index(q));};
    auto belt=[&](int id){return id>=0&&(p.hw.grades.contains(s.assets[id].name)||s.assets[id].branchSide);};
    map<int,set<int>> sides;
    for(auto& c:s.circuits)if(c.network){
        auto& pass=installed.passages.at(c.key);
        auto* load=demand?&(*demand)[c.key]:nullptr;
        map<int,double> arrivals,departures,taps;
        map<int,int> rank;
        set<pair<int,int>> in,out;
        for(int i:c.path){
            auto& a=s.assets.at(i);
            require(rank.emplace(i,int(rank.size())).second&&at(a.p)==i,"duplicate network asset");
            if(owned.insert(i).second)require(used.insert(i).second,"network asset reused outside its graph");
            else require(pass.lanes.contains(i),"undeclared network reuse");
            if(auto node=pass.devices.find(i);node!=pass.devices.end()){
                auto& d=net.device(node->second);
                require(a.name==d.name&&a.dir==d.dir&&a.p==d.p&&a.branchSide==d.side&&!a.kind,
                        "wrong junction installation");
            }else require(!a.branchSide&&belt(i),"unknown network asset");
            if(auto it=pass.lanes.find(i);it!=pass.lanes.end()){
                require((it->second==0||it->second==1)&&sides[i].insert(it->second).second,"occupied belt side");
                if(sides[i].size()==2&&!a.branchSide)++shared.shared;
            }else require(a.net==c.key,"wrong network material");
        }
        for(int id:c.tracks)for(auto& t:s.tracks.at(id).taps){
            int tile=at(t.p);
            require(rank.contains(tile)&&!pass.devices.contains(tile)&&
                    pass.lanes.contains(tile)==(net.nodes.at(id).items.size()>1),
                    "misplaced network contact");
            taps[tile]+=t.amount;
        }
        auto grade=[&](const Asset& a){return a.branchSide?p.hw.splitters.at(a.name):beltGrade(p,a);};
        for(auto& e:pass.segments){
            auto& a=s.assets.at(e.from);auto& z=s.assets.at(e.to);
            require(rank.at(e.from)<rank.at(e.to)&&out.emplace(e.from,e.out).second&&
                    in.emplace(e.to,e.in).second&&e.rate>=-eps,"invalid network incidence");
            Point u=e.out?a.other():a.p,v=e.in&&z.branchSide?z.other():z.p;
            auto step=delta[a.dir];
            int n=distance(u,v);
            if(a.kind==1){
                require(z.kind==2&&z.dir==a.dir&&a.name==z.name&&n>=2&&n<=p.hw.belts[grade(a)].span&&
                        u+step*n==v,"broken network tunnel");
                for(int j=1;j<n;++j){
                    int hit=at(u+step*j);
                    if(hit>=0&&s.assets[hit].name==a.name&&s.assets[hit].dir==a.dir)
                        throw Blocked("intercepted network tunnel",-1,c.key);
                }
            }else if(u+step!=v||z.kind==2||z.dir==(a.dir+2)%4||((z.kind||z.branchSide)&&z.dir!=a.dir))
                throw Blocked("wrong network direction",-1,c.key);
            if(pass.devices.contains(e.to)){
                auto& d=net.device(pass.devices.at(e.to));
                if(d.join()){
                    int side=LaneUse::pair(0,1,z.dir,a.dir).side;
                    if(side!=e.in||side!=pass.lanes.at(e.to))throw Blocked("wrong network lane",-1,c.key);
                }
            }
            if(pass.devices.contains(e.from)){
                auto& d=net.device(pass.devices.at(e.from));
                if(!d.filter.empty())require((e.out==d.priority)==(c.key==d.filter),"wrong filter output");
            }
            if(pass.lanes.contains(e.from)&&pass.lanes.contains(e.to))
                require(pass.lanes.at(e.from)==pass.lanes.at(e.to),"discontinuous network lane");
            for(auto* a1:{&a,&z}){
                double cap=p.hw.capacity(c.key,grade(*a1));
                if(e.rate>cap+eps)throw Blocked(Conflict::Capacity,"network port capacity",-1,c.key);
                if(load)load->peak=max(load->peak,e.rate/cap);
            }
            links.emplace(u,v);
            arrivals[e.to]+=e.rate;departures[e.from]+=e.rate;
            if(traffic)(*traffic)[e.from]+=e.rate;
            if(load){
                load->segment(u,v,e.rate);
                // Stations are straight. For a routed arc the lower bound
                // goes from the departure socket to the arrival socket,
                // regardless of the turns and tunnels between them.
                if(e.link<0)load->ordered+=n;
                else{
                    auto& link=net.plan.links.at(e.link);
                    if(e.from==installed.nodes.at(link.from).back()){
                        auto& last=s.assets.at(installed.nodes.at(link.to).front());
                        load->ordered+=distance(u,link.in&&last.branchSide?last.other():last.p);
                    }
                }
            }
        }
        for(int id:c.path){
            require(fcc::rates::balanced(arrivals[id],taps[id],departures[id]),"unbalanced installed network");
            if(!s.assets[id].branchSide&&max(arrivals[id],departures[id])>
               p.hw.capacity(c.key,grade(s.assets[id]))+eps)
                throw Blocked(Conflict::Capacity,"network tile overload",-1,c.key);
        }
    }
    for(auto& [_,lanes]:sides)require(lanes.size()==2,"missing shared lane");
    // Inspect inactive faces too. A neighbouring belt can introduce a
    // second source or couple two networks without appearing in the plan.
    auto accepts=[](const Asset& to,int dir){
        if(to.branchSide)return dir==to.dir;
        if(dir%2!=to.dir%2)return true; // one exposed half at either underground mouth
        return dir==to.dir&&to.kind!=2;
    };
    for(int id:owned){
        auto& a=s.assets[id];
        for(int j=0;j<=int(bool(a.branchSide));++j){
            Point v=j?a.other():a.p;
            for(int d=0;d<4;++d){
                if(!accepts(a,d))continue;
                Point u=v-delta[d];int k=at(u);
                if(k==id||!belt(k))continue;
                auto& other=s.assets[k];
                if(other.dir==d&&other.kind!=1&&!links.contains({u,v}))
                    throw Blocked("extra junction input",-1,a.net);
            }
            if(a.kind==1)continue;
            Point target=v+delta[a.dir];int k=at(target);
            if(!belt(k)||links.contains({v,target}))continue;
            auto& other=s.assets[k];
            if(accepts(other,a.dir))throw Blocked("extra junction output",-1,a.net);
        }
    }
}

inline void exportLaneService(J& path,int entity,int side){
    path["services"].push_back({{"entity",entity},{"kind",side==0?"left_lane":"right_lane"}});
}

inline void exportNetwork(const FactoryState& s,const Circuit& c,J& path,int first){
    auto& net=*s.network;
    auto& installed=*s.installed;
    auto& wires=path["connections"]=J::array();
    for(int i=0;i<int(net.plan.links.size());++i)if(net.streams[i].contains(c.key)){
        auto& edge=net.plan.links[i];
        auto& channel=net.streams[i].at(c.key);
        J tiles=J::array();
        for(int id:installed.links[i])tiles.push_back(first+id);
        wires.push_back({{"from",edge.from},{"out",edge.out},{"to",edge.to},{"in",edge.in},
                         {"assets",move(tiles)},{"rate",channel.rate},{"lane",channel.lane}});
    }
    auto& segments=path["segments"]=J::array();
    for(auto& e:installed.passages.at(c.key).segments)
        segments.push_back({first+e.from,first+e.to,e.out,e.in,e.rate});
    // Export only the selected local obligations. A symmetric numerical
    // witness alone does not turn an ordinary fork into an equal-service one.
    for(auto [tile,id]:installed.passages.at(c.key).devices){
        auto& d=net.device(id);
        auto& v=net.nodes.at(id);
        auto requireService=[&](const char* kind){
            path["services"].push_back({{"entity",first+tile},{"kind",kind}});
        };
        if(d.join())exportLaneService(path,first+tile,v.items.at(c.key).lane);
        else if(d.filter.empty()){
            if(v.inputs()==2)requireService("merge");
            if(v.outputs()==2)requireService(d.equalLoad?"equal_split":"split");
        }
    }
}
} // namespace physical
