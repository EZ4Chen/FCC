#pragma once
#include "routing/flow.hpp"
#include "placement/beacons.hpp"
#include "routing/routing.hpp"
#include "placement/equipment.hpp"
#include "routing/controls.hpp"
#include "routing/reservoir.hpp"
#include "routing/sharing.hpp"
#include "routing/transfer_limits.hpp"
#include "routing/cleanup.hpp"
#include "routing/freshness.hpp"
#include "routing/heat.hpp"
#include "search/startup.hpp"
#include "emit/collection.hpp"
#include "emit/network.hpp"
namespace physical {
using Wires=vector<array<int,2>>;
struct Evidence {
    Score score;
    Balance balance;
    Footprint footprint;
    int sharedBelts,singleBeacons;
    map<string,DirectedSupply::Exposure> hydraulic;
};
// Rebuild occupancy and connectivity from individual devices, installed assets
// and sockets only. No packing group or router cache enters this function.
inline Evidence review(const Problem& p,const FactoryState& s,const Wires& wires,TransportDemand* demand=nullptr,
                       vector<double>* traffic=nullptr){
    Board b(p,s);b.machines(p,s);
    if(traffic)traffic->assign(s.assets.size(),0.);
    set<int> powered;
    vector<int> degree(s.assets.size());
    int poleCount=0;
    for(int i=0;i<int(s.assets.size());++i){
        auto& a=s.assets[i];
        auto pole=p.hw.pole(a.name);
        int size=p.hw.side(a.name);
        for(int y=0;y<size;++y)for(int x=0;x<size;++x)b.claim(a.p+Point{x,y},i);
        if(p.hw.twoTiles(a.name))b.claim(secondCell(a.p,a.dir),i);
        require(bool(a.branchSide)==p.hw.splitters.contains(a.name),"invalid splitter footprint");
        if(a.branchSide){
            require(abs(a.branchSide)==1&&a.dir>=0&&a.dir<4&&!a.kind,"invalid splitter orientation");
            b.claim(a.other(),i);
        }
        if(pole){
            require(s.powerPrototype.empty()||s.powerPrototype==pole->name,"wrong power prototype");
            ++poleCount;
            if(a.p==s.anchor){powered.insert(i);degree[i]=1;}
        }
    }
    require(powered.size()==1,"missing electrical anchor");
    auto at=[&](Point q){return b.surface.at(b.index(q));};
    for(auto [i,j]:wires){
        auto& src=s.assets.at(i);auto& dst=s.assets.at(j);
        auto a=p.hw.pole(src.name);auto z=p.hw.pole(dst.name);
        require(a&&z&&powered.contains(i)&&powered.insert(j).second&&
                ++degree[i]<=a->connections&&++degree[j]<=z->connections,"invalid power tree");
        Point span=center2(src.p,*a)-center2(dst.p,*z);
        require(.5*hypot(double(span.x),double(span.y))<=min(a->wire,z->wire)+eps,"invalid copper span");
    }
    require(int(powered.size())==poleCount,"disconnected pole");
    auto supply=[&](Point q,int side=1){
        for(int id:powered){
            auto& a=s.assets[id];
            if(covers(q,a.p,*p.hw.pole(a.name),side))return;
        }
        throw runtime_error("unpowered device");
    };
    for(int i=0;i<int(s.machines.size());++i)if(p.module(i).electric){
        auto& m=s.machines[i];
        auto d=p.module(i).extent(m.turn);
        require(ranges::any_of(powered,[&](int id){
            auto& a=s.assets[id];
            return covers(m.origin,a.p,*p.hw.pole(a.name),d);
        }),"unpowered machine");
    }
    int singleBeacons=checkBeacons(p,s);
    set<int> used=powered;
    for(int i=0;i<int(s.assets.size());++i)if(auto& a=s.assets[i];a.beacon>=0){
        supply(a.p,p.beacons.at(a.beacon).side);used.insert(i);
    }
    reviewMachineControls(p,s,used);
    for(auto& [key,slots]:s.growth)for(int i:slots){
        auto& a=s.assets.at(i);
        require(a.name==p.hw.decider&&used.insert(i).second,"invalid growth control");
        auto end=secondCell(a.p,a.dir);
        require(ranges::any_of(powered,[&](int j){
            auto& e=s.assets.at(j);auto& pole=*p.hw.pole(e.name);
            return covers(a.p,e.p,pole)||covers(end,e.p,pole);
        }),"unpowered growth control");
    }
    reviewReserves(p,s,b,used);
    fuelGates(p,s);
    reviewFeedMeters(p,s,used);
    reviewTransfers(p,s,used);
    if(p.heat)heating::review(p,s,&used);
    if(p.lightning){
        vector<const Asset*> rods;
        for(int i=0;i<int(s.assets.size());i++)if(auto& a=s.assets[i];p.hw.attractors.contains(a.name)){
            supply(a.p,p.hw.side(a.name));rods.push_back(&a);used.insert(i);
        }
        for(Point target:strikeTargets(p,s))
            require(ranges::any_of(rods,[&](auto a){return protectedBy(target,a->p,p.hw.attractors.at(a->name));}),
                    "unprotected site");
    }
    auto inside=[&](Point q,int id){
        auto r=q-s.machines.at(id).origin;
        auto d=p.module(id).extent(s.machines[id].turn);
        return min(r.x,r.y)>=0&&r.x<d.x&&r.y<d.y;
    };
    reviewStartup(p,s,used,supply,inside);
    reviewCleanup(p,s,used,supply,inside);
    map<Point,int> bins;
    map<int,Point> discharge;
    map<Point,map<string,double>> take;
    set<int> retained;
    for(int i=0;i<int(s.machines.size());++i)if(auto& outlet=p.module(i).ejection){
        auto& device=s.machines[i];
        auto q=device.origin+rotateBy(*outlet,device.turn)-corner(p.module(i).dimensions,device.turn);
        int arm=b.surface.at(b.index(q));
        if(arm>=0&&p.hw.arm(s.assets[arm].name)){
            auto& a=s.assets[arm];
            require(inside(a.pickup(p.hw),i)||inside(a.drop(p.hw),i),"unrelated arm at discharge port");
            retained.insert(i);
        }else discharge[i]=q;
    }
    reviewCollection(p,s,used,discharge,at,supply,inside);
    for(auto& stage:s.sorters){
        auto& box=s.assets.at(stage.box);
        require(discharge.contains(stage.machine)&&box.p==discharge.at(stage.machine)&&box.name==p.buffer.name&&
                used.insert(stage.box).second&&bins.emplace(box.p,stage.machine).second,"missing discharge bin");
        if(stage.relay<0){discharge.erase(stage.machine);continue;}
        auto& arm=s.assets.at(stage.relay);
        require(used.insert(stage.relay).second&&arm.pickup(p.hw)==box.p&&
                p.hw.at(arm.name).filters>=int(stage.reserved.size()),"invalid sorting transfer");
        supply(arm.p);
        discharge.at(stage.machine)=arm.drop(p.hw);
    }
    require(discharge.empty(),"unconnected automatic outlet");
    if(!bins.empty()){
        for(auto& t:s.tracks)for(auto& u:t.taps)if(u.arm>=0&&u.machine>=0&&u.amount>0&&p.module(u.machine).ejection&&!retained.contains(u.machine))
            take[s.assets.at(u.arm).pickup(p.hw)][t.key]+=u.amount;
        // Trace every output back from its last filter. Each relay must
        // pass all remaining items and retain exactly the completed ones.
        map<int,map<string,double>> downstream;
        for(auto& stage:views::reverse(s.sorters)){
            auto& further=downstream[stage.machine];
            auto& here=take.at(s.assets.at(stage.box).p);
            if(stage.relay>=0){
                auto& arm=s.assets.at(stage.relay);
                vector<string> reserved;
                for(auto& [k,q]:here)if(!further.contains(k))reserved.push_back(k);
                double load=0;
                for(auto& [k,q]:further)load+=q/arm.armRate(p.hw,k);
                require(load>0&&load<=1+eps&&reserved==stage.reserved,"invalid sorting capacity or filter");
            }
            for(auto& [k,q]:here)further[k]+=q;
            require(int(further.size())<=p.buffer.slots,"insufficient discharge slots");
        }
    }
    auto reaches=[&](Point q,int machine,bool output){
        if(output&&p.module(machine).ejection&&!retained.contains(machine))return bins.contains(q)&&bins.at(q)==machine;
        return inside(q,machine);
    };
    map<int,double> relayLoads;
    // Distinct physical arms can carry disjoint shares of the same logical
    // edge. The rate ledger balances their sum. Each arm is still exclusive.
    for(auto& link:s.direct){
        auto& a=s.assets.at(link.arm);supply(a.p);
        auto& f=link.flow;
        require(f.from!=f.to&&f.rate>0&&p.hw.arm(a.name)&&!p.hw.at(a.name).full&&
                a.net==f.key&&f.rate<=a.armRate(p.hw)+eps&&
                inside(a.pickup(p.hw),link.flow.from)&&inside(a.drop(p.hw),link.flow.to)
                &&used.insert(link.arm).second,"invalid direct handoff");
    }
    auto inspectChest=[&](const Tap& u,const string& key){
        auto& box=s.assets.at(u.chest);
        auto& a=s.assets.at(u.arm);
        supply(a.p);
        bool pickup=u.machine<0?a.pickup(p.hw)==u.p&&u.amount<0:
                                   reaches(a.pickup(p.hw),u.machine,true)&&u.amount>0;
        auto endpoint=a.drop(p.hw)-box.p;
        require(p.inventory&&box.name==p.hw.chest&&box.net==key&&
                p.boundary.at(key)<0&&p.hw.arm(a.name)&&a.net==key&&
                min(endpoint.x,endpoint.y)>=0&&max(endpoint.x,endpoint.y)<p.hw.chestSide&&pickup&&used.insert(u.arm).second,
                "invalid storage connection");
        used.insert(u.chest);
    };
    for(auto& u:s.deposits)inspectChest(u,s.assets.at(u.chest).net);
    b.protectGaps(p,s);
    set<int> onward;
    SharedBelts occupiedLanes;
    reviewNetwork(p,s,b,used,occupiedLanes,demand,traffic);
    map<int,int> sharedArms;
    if(p.centralized){
        map<pair<string,int>,vector<double>> groups;
        for(auto& c:s.circuits)if(c.input>0&&!c.fluid){
            double withdrawals=0;
            for(int id:c.tracks)withdrawals-=s.tracks.at(id).rate();
            require(abs(withdrawals-c.input)<eps,"inlet demand differs from physical taps");
            groups[{c.key,c.inward}].push_back(withdrawals);
        }
        for(auto& [key,ports]:groups){
            double share=p.boundary.at(key.first)/ports.size();
            for(double rate:ports)if(abs(rate-share)>eps)throw Blocked("unbalanced grouped input",-1,key.first);
        }
    }
    for(auto& c:s.circuits){
        if(c.input){
            require(c.fluid||c.tier<=p.maxTier,"inlet above requested belt tier");
            auto& a=s.assets.at(c.path.at(0));
            auto& b2=s.assets.at(c.path.at(1));
            int dir=c.inward;
            require(c.boundary==s.edge(dir,laneAt(c.boundary,dir)),"invalid inlet side");
            auto rule=p.entry(c.key);
            require(c.through==rule.through&&
                    ((!p.centralized&&!p.entries.contains(c.key)&&p.repeatAxis<0)||dir==rule.dir),
                    "inlet violates edge contract");
            if(c.through){
                auto& end=s.assets.at(c.path.back());
                require(!c.fluid&&c.output==0&&end.kind==0&&end.p==s.outlet(c)&&end.dir==dir&&
                        onward.insert(c.path.back()).second,"invalid through connection");
            }
            bool open=!c.fluid&&p.hw.belts.at(c.tier).open;
            if(open){
                require(c.span==1&&c.marker<0&&a.name==p.hw.belts.at(c.tier).name&&a.dir==dir&&
                        !a.kind&&!b2.kind,"incorrect surface inlet");
            }else if(c.fluid&&p.hw.marker.empty())require(c.marker<0,"unexpected fluid marker");
            else{
                auto& marker=s.assets.at(c.marker);
                int markerOffset=distance(marker.p,c.boundary);
                const auto& owner=c.inletOwner<0?c:s.circuits.at(c.inletOwner);
                require(marker.name==p.hw.marker&&marker.net==owner.key&&markerOffset>0&&
                        markerOffset<c.span&&marker.p==c.boundary+delta[dir]*markerOffset&&
                        (c.inletOwner<0?used.insert(c.marker).second:owner.marker==c.marker&&used.contains(c.marker)),
                        "missing input signal");
            }
            require(a.p==c.boundary&&b2.p==a.p+delta[dir]*c.span&&
                    s.assets.at(c.path.at(2)).p==c.inlet()&&a.name==b2.name&&b2.dir==dir,
                    "misplaced input pair");
            if(c.fluid)require(a.name==p.hw.buried&&a.dir==(dir+2)%4,"incorrect fluid inlet");
            else if(!open)require(a.name==p.hw.belts.at(c.tier).tunnel&&a.dir==dir&&
                         a.kind==1&&b2.kind==2,"incorrect belt inlet");
        }
        auto* load=demand?&(*demand)[c.key]:nullptr;
        if(load){
            ++load->circuits;
            if(c.fluid)load->peak=max(load->peak,max(c.input,c.output)/(c.mouths(p.hw)*p.hw.boundaryRate()));
        }
        map<int,int> index;
        int tail=c.tracks.back();
        auto& terminal=s.tracks.at(tail);
        int partner=terminal.mate;
        if(c.outletPeer>=0){
            auto& other=s.circuits.at(c.outletPeer);
            auto& path=c.path;
            require(other.outletPeer==int(&c-s.circuits.data())&&c.key==other.key&&
                    c.secondOutlet!=other.secondOutlet&&c.inward==other.inward&&c.tier==other.tier&&
                    c.boundary==other.boundary&&path.size()>=3&&other.path.size()>=3&&
                    path.back()==other.path.back()&&path[path.size()-2]==other.path[other.path.size()-2]&&
                    c.output>0&&c.output<=p.hw.capacity(c.key,c.tier)+eps,"unbalanced output pair");
            auto& arrival=s.assets.at(path[path.size()-3]);
            auto& join=s.assets.at(path[path.size()-2]);
            require(arrival.p==c.approach()&&arrival.dir==c.approachDir()&&
                    join.p==c.boundary-delta[c.inward]&&join.dir==c.inward&&!join.kind&&
                    beltGrade(p,join)==c.tier&&s.assets.at(path.back()).p==c.boundary&&
                    s.assets.at(path.back()).dir==c.inward,"invalid output join");
        }
        int junction=-1;
        if(terminal.bus>=0){
            partner=c.peerTrack;
            auto& peer=s.tracks.at(partner);
            require(p.mixedInputs&&c.input>0&&!c.continues()&&!c.network&&
                    peer.bus==terminal.bus&&peer.inletLane==1-terminal.inletLane&&peer.key!=c.key&&
                    !c.itinerary.empty()&&s.assets.at(c.path.back()).p==s.tracks.at(c.itinerary.back()).taps.back().p,
                    "invalid mixed bus");
            if(c.inletOwner>=0){
                auto& owner=s.circuits.at(c.inletOwner);
                require(owner.inletOwner<0&&owner.path==c.path&&owner.itinerary==c.itinerary&&
                        owner.tier==c.tier&&owner.peerTrack==tail&&owner.branches.size()==c.branches.size(),
                        "inconsistent mixed bus");
                for(auto& branch:c.branches){
                    auto* same=owner.branchAt(branch.splitter);
                    require(same&&same->path==branch.path,"inconsistent mixed branch");
                }
            }
            junction=c.path.front();
        }else if(terminal.inletLane>=0){
            auto& other=s.tracks.at(partner);
            require(p.mixedInputs&&c.input>0&&!c.continues()&&!c.network&&c.tracks.size()==1&&
                    other.mate==tail&&other.inletLane==1-terminal.inletLane&&other.key!=terminal.key&&
                    terminal.rate()<0&&other.rate()<0&&terminal.dir==other.dir&&terminal.start()==other.start()&&
                    ranges::all_of(terminal.taps,[](auto& u){return u.amount<0&&u.arm>=0;})&&
                    terminal.lastPickup(s.tracks)==other.lastPickup(s.tracks)&&
                    s.assets.at(c.path.back()).p==terminal.lastPickup(s.tracks),"invalid mixed inlet");
            if(c.inletOwner>=0){
                auto& owner=s.circuits.at(c.inletOwner);
                require(owner.inletOwner<0&&owner.tracks.front()==partner&&owner.path==c.path&&
                        owner.tier==c.tier&&owner.inward==c.inward,"inconsistent shared inlet");
            }
            junction=c.path.front();
        }else if(partner>=0){
            auto& other=s.tracks.at(partner);
            junction=at(terminal.feed+delta[terminal.entry]);
            require(other.mate==tail&&other.dir==terminal.dir&&other.key!=terminal.key&&
                    (other.entry+2)%4==terminal.entry&&terminal.dir%2!=terminal.entry%2,"invalid two-lane orientation");
            require(junction>=0&&junction==at(other.feed+delta[other.entry]),"missing two-lane junction");
            require(terminal.tier==other.tier,"inconsistent two-lane tier");
            require(terminal.rate()<0&&other.rate()<0&&c.output==0,"invalid two-lane terminal demand");
            require(terminal.lastPickup(s.tracks)==other.lastPickup(s.tracks),"inconsistent two-lane pickup");
        }
        bool common=false;
        map<int,int> leaf;
        map<int,int> branches;
        if(!c.branches.empty()){
            require(!c.fluid&&!c.opposedOutput&&!c.laneSupply&&(!p.retention.contains(c.key)||releasedTree(s,c))&&
                    (c.input>0||s.tracks.at(c.tracks.front()).rate()>0),"invalid supply tree");
            if(c.output>0)require(!c.input&&!c.through&&!c.path.empty()&&
                    s.assets.at(c.path.back()).p==s.outlet(c)&&s.assets.at(c.path.back()).dir==c.inward,
                    "delivery outlet must terminate the continuing trunk");
        }
        size_t connected=0;
        auto visit=[&](auto& self,const vector<int>& path,int parent)->void{
            for(int i=0;i<int(path.size());++i){
                int id=path[i];
                if(id==junction){
                    require(parent<0&&(terminal.inletLane>=0?i==0:
                            i>0&&at(terminal.feed)==path[i-1]&&s.assets.at(id).dir==terminal.dir),"bad side load");
                    common=true;
                }
                bool reused=!used.insert(id).second;
                if(common)require(occupiedLanes.bind(id,c.key,terminal.bus>=0?
                    LaneUse{tail,partner,terminal.inletLane}:terminal.laneUse(tail),reused),
                                  "unexpected belt reuse");
                else require(reused==(c.secondOutlet&&i+2>=int(path.size())),"unexpected path overlap");
                if(!reused)require(s.assets.at(id).net==c.key,"bad asset reference");
                if(parent>=0)leaf.emplace(id,parent);
                index[id]=int(index.size());
                if(!s.assets.at(id).branchSide)continue;
                const auto* branch=c.branchAt(id);
                require((!common||terminal.bus>=0)&&branch&&!branch->path.empty()&&i>0&&i+1<int(path.size()),"missing splitter branch");
                ++connected;
                for(int station:c.stations(*branch)){
                    auto& t=s.tracks.at(station);
                    auto it=branches.find(station);
                    require((it==branches.end()?-1:it->second)==parent&&t.mate<0&&!t.ordered&&
                            ranges::all_of(t.taps,[](auto& tap){return tap.amount<0;}),"invalid takeoff");
                    branches[station]=id;
                }
                self(self,branch->path,id);
            }
        };
        if(c.network){
            require(c.branches.empty()&&!c.input&&!c.output&&!c.through&&!c.fluid,"invalid network boundary");
            for(int id:c.path)index.emplace(id,int(index.size()));
        }else visit(visit,c.path,-1);
        require(connected==c.branches.size(),"disconnected supply branch");
        require(common==(partner>=0),"missing mixed belt");
        if(c.input||c.output)require(index.contains(at(c.boundary)),"missing boundary");
        if(c.fluid){
            bool controlled=c.output&&p.retention.contains(c.key);
            require(controlled==(c.outletPump>=0),"missing outlet isolation");
            if(controlled){
                auto& valve=s.assets.at(c.outletPump);
                auto d=delta[c.inward];
                require(valve.name==p.hw.pump&&valve.net==c.key&&valve.dir==c.inward&&
                        at(c.boundary-d)==c.outletPump&&at(c.boundary-d*2)==c.outletPump&&
                        s.assets.at(c.path[0]).p==c.boundary&&s.assets.at(c.path[1]).p==c.boundary-d*3&&
                        used.insert(c.outletPump).second,"invalid outlet pump");
                supply(valve.p);
                for(auto step:delta){
                    int j=at(c.boundary+step);
                    if(j<0)continue;
                    auto& neighbor=s.assets[j];
                    if(neighbor.name==p.hw.pipe||(neighbor.name==p.hw.buried&&neighbor.p+delta[neighbor.dir]==c.boundary))
                        throw Blocked("outlet bypass",-1,c.key);
                }
            }
        }else if(!c.network){
            if(c.opposedOutput){
                require(c.output>0&&!c.input&&partner<0,"invalid two-lane output");
                double lanes[2]{};
                for(int i:c.path){
                    auto& a=s.assets.at(i);
                    require(a.dir==1&&a.kind==0&&beltGrade(p,a)==c.tier,
                            "two-lane collector must be a straight belt");
                }
                for(int t:c.tracks)for(auto& u:s.tracks[t].taps){
                    require(u.amount>0,"invalid collector drop");
                    addDeposit(lanes,p.hw,s,u,1);
                }
                double peak=max(lanes[0],lanes[1]);
                if(peak>p.hw.capacity(c.key,c.tier)+eps)
                    throw Blocked(Conflict::Capacity,"collector lane overload",-1,c.key);
                if(load)load->peak=max(load->peak,peak/p.hw.capacity(c.key,c.tier));
            }
            map<int,double> transfers;
            for(int t:c.tracks)for(auto& u:s.tracks.at(t).taps)transfers[at(u.p)]+=u.amount;
            // Charge each leaf once at its junction. A splitter is fed
            // on one side only. The other side must not import an extra
            // source and the prioritized output must face its own branch.
            for(auto& branch:c.branches){
                auto& a=s.assets.at(branch.splitter);
                auto& first=s.assets.at(branch.path.front());
                auto v=delta[a.dir];
                int spare=at(a.other()-v);
                if(spare>=0){
                    auto& w=s.assets.at(spare);
                    if((p.hw.grades.contains(w.name)||w.branchSide)&&w.dir==a.dir&&w.kind!=1)
                        throw Blocked("second splitter input",-1,c.key);
                }
                require(a.name==p.hw.belts.at(c.tier).splitter&&first.p==a.other()+v&&
                        first.dir!=(a.dir+2)%4&&(!first.kind||first.dir==a.dir),"broken priority outlet");
                for(int id:c.stations(branch))transfers[branch.splitter]+=s.tracks.at(id).rate();
            }
            auto laneLoads=c.laneSupply?installedLaneLoads(p,s,c):map<Point,double>{};
            auto directed=[&](const vector<int>& path,double flow,double output,bool through){
                Point stop=s.assets.at(path.front()).p;
                // Local shipments exclude spare capacity sent to the next copy.
                double transit=through?max(0.,p.hw.capacity(c.key,c.tier,true)-c.input):0.;
                bool mixed=terminal.inletLane>=0;
                for(int i=0;i<int(path.size());++i){
                    if(path[i]==junction)mixed=true;
                    auto& a=s.assets.at(path[i]);
                    if(a.dir<0||a.dir>=int(size(delta)))throw runtime_error("invalid belt direction");
                    auto step=delta[a.dir];
                    int tier=a.branchSide?c.tier:beltGrade(p,a);
                    if(through)require(partner<0&&tier>=c.tier,"through belt narrows before next copy");
                    double nextFlow=flow;
                    if(auto j=transfers.find(path[i]);j!=transfers.end())nextFlow+=j->second;
                    double capacity=p.hw.capacity(c.key,tier,(c.input>0&&!mixed)||c.opposedOutput);
                    double used=max(flow,nextFlow)+transit;
                    if(c.laneSupply)used=laneLoads.at(a.p);
                    require(min(flow,nextFlow)>=-eps&&used<=capacity+eps,"insufficient belt capacity");
                    if(traffic)(*traffic)[path[i]]+=max(0.,nextFlow);
                    if(load)load->peak=max(load->peak,used/capacity);
                    if(load){
                        // Keep the installed order, including junctions. The
                        // next segment carries the balance AFTER this tap.
                        if(transfers.contains(path[i])||i+1==int(path.size())){
                            load->ordered+=distance(stop,a.p);
                            stop=a.p;
                        }
                        if(i+1<int(path.size()))load->segment(a.p,s.assets.at(path[i+1]).p,nextFlow);
                    }
                    if((c.input||c.output)&&a.p==c.boundary)require(tier==c.tier,"loader grade mismatch");
                    flow=nextFlow;
                    if(i+1==int(path.size())){
                        int next=at(a.p+step);
                        require(a.kind!=1,"belt ends inside a tunnel");
                        // Independent pickups can face one another. Neither
                        // feeds the other belt, unlike a perpendicular join.
                        if(next>=0&&terminal.separateInlet&&c.input>0&&!through&&!c.output){
                            auto& other=s.assets[next];
                            if(other.net==c.key&&p.hw.grades.contains(other.name)&&!other.kind&&
                               other.dir==(a.dir+2)%4)break;
                            if(ranges::any_of(terminal.taps,[&](auto& tap){return tap.arm==next;}))break;
                        }
                        if(next>=0&&!p.hw.pole(s.assets[next].name)&&!p.hw.attractors.contains(s.assets[next].name)&&!p.hw.thermal.contains(s.assets[next].name)&&
                           ranges::none_of(s.cleanup,[&](auto& outlet){return outlet.arm==next;}))
                            throw Blocked("unintended side feed at "+to_string(a.p.x)+","+to_string(a.p.y)+
                                          " into "+s.assets[next].name,-1,c.key);
                        break;
                    }
                    auto& o=s.assets.at(path[i+1]);
                    if(a.kind==1){
                        int n=distance(a.p,o.p);
                        require(o.kind==2&&o.dir==a.dir&&o.name==a.name&&n>=2&&n<=p.hw.belts[tier].span&&
                            a.p+step*n==o.p,"invalid underground pair");
                        for(int j=1;j<n;j++){
                            int k=at(a.p+step*j);
                            if(k>=0&&s.assets[k].name==a.name&&s.assets[k].dir==a.dir)
                                throw Blocked("intercepted underground belt",-1,c.key);
                        }
                    }else require(a.p+step==o.p&&o.dir!=(a.dir+2)%4&&
                                  (!(o.kind||o.branchSide)||o.dir==a.dir),"broken directed belt");
                }
                require(abs(flow-output)<=eps,"outstanding belt flow");
            };
            directed(c.path,c.input,c.output,c.through);
            for(auto& branch:c.branches){
                double flow=-transfers.at(branch.splitter);
                if(load){
                    auto origin=s.assets.at(branch.splitter).other(),head=s.assets.at(branch.path.front()).p;
                    load->segment(origin,head,flow);
                    load->ordered+=distance(origin,head);
                }
                directed(branch.path,flow,0.,false);
            }
        }
        int previous=-1;
        for(int t:c.tracks)for(auto& tap:s.tracks.at(t).taps){
            int q=at(tap.p);require(index.contains(q),"missing socket");
            require(!s.assets.at(q).branchSide&&
                    (branches.contains(t)?leaf.contains(q)&&leaf.at(q)==branches.at(t):!leaf.contains(q)),
                    "pickup outside assigned supply branch");
            if(!c.fluid&&tap.amount>0&&p.hw.layers(c.key)>1){
                auto& drop=s.assets.at(tap.arm);
                const auto& type=p.hw.at(drop.name);
                require(type.full&&drop.stack==p.hw.layers(c.key)&&type.beltStack>=drop.stack&&
                        p.hw.hand(type,c.key)>=drop.stack,"belt stack without a capable inserter");
            }
            if(tap.sorted>=0){
                require(!c.fluid&&index[q]>previous,"missing sorted belt contact");
                previous=index[q];continue;
            }
            if(tap.chest>=0){
                require(!c.fluid&&index[q]>previous&&tap.machine<0,"unreachable collection point");
                previous=index[q];inspectChest(tap,c.key);continue;
            }
            if(tap.buffer>=0){
                auto& box=s.assets.at(tap.buffer);
                auto& arm=s.assets.at(tap.arm);
                Point src=arm.pickup(p.hw),dst=arm.drop(p.hw);
                if(tap.amount>0)swap(src,dst);
                require(!c.fluid&&index[q]>previous&&tap.machine<0&&s.tracks.at(t).port!=retention::Port::none&&
                        box.name==p.buffer.name&&box.net==c.key&&arm.net==c.key&&
                        src==tap.p&&dst==box.p&&used.insert(tap.arm).second,"invalid stock transfer");
                supply(arm.p);used.insert(tap.buffer);previous=index[q];continue;
            }
            auto& m=s.machines.at(tap.machine);
            auto& mod=p.module(tap.machine);
            if(c.fluid){
                if(!ranges::any_of(mod.sockets,[&](auto& port){
                    return port.pipe&&port.key==c.key&&(tap.amount>0?port.emits:port.accepts)&&
                           m.origin+mod.face(port.slot,m.turn,m.mirrored)==tap.p;
                }))throw Blocked(Conflict::Interface,"fluid face mismatch",-1,c.key);
                continue;
            }
            require(index[q]>previous,"unreachable downstream tap");previous=index[q];
            auto& a=s.assets.at(tap.arm);supply(a.p);
            double needed=m.hits>=0?peakRate(p,s,tap):abs(tap.amount);
            if(needed>a.movingRate(p.hw,c.key,beltGrade(p,s.assets.at(q)),c.input>0&&s.tracks[t].mate<0&&s.tracks[t].bus<0&&tap.amount<0)+eps)
                throw Blocked(Conflict::Capacity,"inserter capacity",-1,c.key);
            if(p.hw.at(a.name).full&&tap.amount<0){
                auto pin=ranges::find(mod.pins,c.key,&Pin::key);
                require(tap.amount<0&&s.tracks[t].mate<0&&!s.tracks[t].ordered&&c.input>0&&a.stack>1&&
                        pin!=mod.pins.end()&&pin->amount<0&&
                        abs(remainder(pin->amount,double(a.stack)))<eps,"unbounded wait for full hand");
            }
            Point src=a.pickup(p.hw),dst=a.drop(p.hw);
            if(tap.amount>0)swap(src,dst);
            if(tap.relay>=0){
                int box=at(dst);
                auto& feed=s.assets.at(tap.relay);
                Point nearBox=feed.pickup(p.hw),nearMachine=feed.drop(p.hw);
                if(tap.amount>0)swap(nearBox,nearMachine);
                require(box>=0&&s.assets.at(box).name==p.buffer.name&&
                        s.assets[box].net==c.key&&nearBox==dst&&feed.net==c.key,
                        "incorrect staging transfer");
                double& combined=relayLoads[tap.relay];
                if(!combined){
                    require(used.insert(tap.relay).second&&used.insert(box).second,"shared staging chest");
                    supply(feed.p);
                }
                combined+=needed;
                if(combined>feed.armRate(p.hw,c.key)+eps)throw Blocked(Conflict::Capacity,"inserter capacity",-1,c.key);
                dst=nearMachine;
            }
            require(src==tap.p&&reaches(dst,tap.machine,tap.amount>0),
                    "wrong inserter face");
            if(!used.insert(tap.arm).second){
                require(t==tail&&partner>=0&&sharedArms.contains(tap.arm)&&sharedArms.at(tap.arm)==partner,
                        "unexpected inserter reuse");
                auto& other=s.tracks[partner];
                auto j=ranges::find(other.taps,tap.arm,&Tap::arm);
                // The two materials can require different hand sizes. Their
                // fractions of the available swing time must fit together.
                require(j!=other.taps.end()&&j->machine==tap.machine&&
                        a.sharedLoad(p.hw,c.key,tap.amount,other.key,j->amount)<=1+eps,"shared inserter capacity");
                sharedArms.erase(tap.arm);
            }else if(t==tail&&partner>=0&&ranges::any_of(s.tracks.at(partner).taps,
                    [&](const Tap& other){return other.arm==tap.arm;}))sharedArms[tap.arm]=tail;
        }
    }
    // Check both faces of a join. A dangling belt or an open pipe must
    // not couple two copies outside the intentional continuation.
    if(p.repeatAxis>=0)for(int d:{p.repeatAxis,p.repeatAxis+2}){
        for(int i=0;i<s.lanes(d);++i){
            int from=at(s.edge((d+2)%4,i)),to=at(s.edge(d,i));
            if(from<0||to<0||onward.contains(from))continue;
            auto& a=s.assets[from];auto& next=s.assets[to];
            if((p.hw.grades.contains(a.name)||a.branchSide)&&a.dir==d&&a.kind!=1&&
               (p.hw.grades.contains(next.name)||next.branchSide))
                throw Blocked("unexpected belt across join",-1,a.net);
            if((a.name==p.hw.pipe||(a.name==p.hw.buried&&a.dir==d))&&
               (next.name==p.hw.pipe||(next.name==p.hw.buried&&next.dir==(d+2)%4)))
                throw Blocked("unexpected pipe across join",-1,a.net);
        }
    }
    require(occupiedLanes.open.empty()&&sharedArms.empty()&&used.size()==s.assets.size(),"unused infrastructure");
    auto verified=solve_static({p,s});
    require(verified.shipments.size()==s.shipments.size(),"shipment count");
    for(size_t i=0;i<s.shipments.size();++i){
        auto& a=s.shipments[i];auto& v=verified.shipments[i];
        require(a.key==v.key&&a.from==v.from&&a.to==v.to&&abs(a.rate-v.rate)<=eps,"shipment mismatch");
    }
    FluidGraph installed(p,s);
    auto hydraulic=installed.outages(p);
    installed.audit(s,verified.shipments);
    Footprint geometry(p,s);
    return {score(p,s,geometry.body.area()),move(verified),geometry,occupiedLanes.shared,singleBeacons,move(hydraulic)};
}

inline void measureReturns(const Problem& p,const FactoryState& s,J& retention,bool includeContinuous=false){
    int first=int(s.machines.size())+1;
    // Preserve the two directed legs separately. A machine charge is
    // delivered at its own intake; it does not travel the average circuit.
    for(auto& row:retention)if(row.contains("growth")){
        string key=row.at("material");
        set<int> poolBoxes=row.at("boxes").get<set<int>>();
        if(poolBoxes.size()!=1||p.perish.contains(key)||
           (!includeContinuous&&ranges::none_of(s.charges,[&](auto& c){return c.key==key;})))continue;
        int box=*poolBoxes.begin()-first;
        double work=0,peak=0,refill=0;
        map<int,array<double,2>> travel;
        int successor=0;
        double delay=0,rate=0;
        for(auto& c:s.circuits)if(c.key==key&&!c.network&&!c.fluid){
            const Tap* root=nullptr;
            retention::Port role{};
            for(int i:c.tracks)for(auto& u:s.tracks[i].taps)if(u.buffer==box){
                root=&u;role=s.tracks[i].port;
            }
            if(!root)continue;
            if(role==retention::Port::recycle&&row.contains("belt_reader")&&row.contains("recycle")&&
               row.at("recycle").size()==1&&root->arm>=0){
                auto& a=s.assets.at(root->arm);
                int reader=row.at("belt_reader"),arm=first+root->arm;
                if(a.drop(p.hw)==s.assets.at(reader-first).p&&p.hw.at(a.name).wire>=1&&
                   p.hw.circuitReach.contains(s.assets.at(reader-first).name)&&
                   p.hw.circuitReach.at(s.assets.at(reader-first).name)>=1){
                    row["refill_service"]={{"arm",arm},{"hand",a.handSize(p.hw,key)},
                        {"rate",a.movingRate(p.hw,key,c.tier,false)}};
                }
            }
            BeltSpan span(p,s,c);
            auto at=[&](const Tap& u){return span.positions.at(u.p).seconds;};
            for(int i:c.tracks)for(auto& u:s.tracks[i].taps){
                if(&u==root)continue;
                double seconds=abs(at(u)-at(*root))+halfSwing(p,s,u.arm)+halfSwing(p,s,root->arm);
                if(role==retention::Port::internal&&u.buffer>=0){
                    successor=first+u.buffer;delay=seconds;rate=root->amount;
                }
                if(u.machine<0||!(role==retention::Port::incoming||role==retention::Port::recycle))continue;
                work+=abs(u.amount)*seconds;
                if(role==retention::Port::recycle)refill+=abs(u.amount)*seconds;
                auto& leg=travel[u.machine+1][role==retention::Port::recycle];
                leg=max(leg,seconds);
            }
        }
        J legs=J::array();
        for(auto [id,span]:travel){
            legs.push_back({id,span[0],span[1]});
            peak=max(peak,span[0]+span[1]);
            if(id==row.value("first_machine",0))row["first_transit_seconds"]=span[0]+span[1];
        }
        if(!legs.empty()){
            row["return_seconds"]=move(legs);
            row["peak_transit_seconds"]=peak;
            row["transit_items"]=work;
        }
        if(successor)row["transfer"]={{"to",successor},{"seconds",delay},{"rate",rate}};
        if(row.contains("refill_service")&&!row.contains("outlets")&&row.contains("return_seconds")&&refill>0)
            row["refill_service"]["lead_items"]=refill;
    }
}
inline void meterRefills(const Problem& p,J& retention,J& entities,J& wires){
    bool metered=false;
    for(auto& row:retention)
        if(row.contains("refill_service")&&row.at("refill_service").contains("lead_items")){
            // The stock network must not feed back into this measurement.
            // Read just the refill belt on the other colour. Lead-time demand
            // plus one wave is a candidate watermark, not a feasibility bound.
            auto& service=row.at("refill_service");
            double refill=service.at("lead_items");
            string key=row.at("material");
            int id=service.at("arm"),reader=row.at("belt_reader");
            int color=row.at("growth").value("loop_wire","red")=="red"?2:1;
            double level=ceil(refill)+row.at("cycle").get<int>()+service.at("hand").get<int>();
            if(level>INT_MAX)continue;
            auto& arm=entities.at(id-1);
            require(!arm.contains("control_behavior"),"occupied refill control");
            service["below"]=int(level);
            arm["control_behavior"]={{"circuit_enabled",true},{"circuit_condition",{
                {"first_signal",{{"type","item"},{"name",key},{"quality",p.itemQuality(key)}}},
                {"constant",int(level)},{"comparator","<"}}}};
            wires.push_back({reader,color,id,color});
            metered=true;
        }
    require(metered,"missing independent refill reader");
}

inline J materialize(const Problem& p,const FactoryState& s,const Wires& wires){
    J entities=J::array(),loads=J::array(),ports=J::array(),links=J::array(),flows=J::array(),paths=J::array();
    int first=int(s.machines.size())+1;
    // The measured return simulation also consumes the connected chain.
    // Without its transport records, a deterministic outlet would have
    // zero slots even when the physical belt is present.
    bool dynamic=p.stochastic||!p.perish.empty()||ranges::any_of(s.charges,[&](auto& charge){
        auto r=p.retention.find(charge.key);
        return r!=p.retention.end()&&!r->second.grower.empty();
    });
    auto add=[&](Point pt,const string& name,int d,double offset)->J&{
        entities.push_back({{"entity_number",entities.size()+1},{"name",name},{"direction",d*4},
            {"position",{{"x",pt.x+offset-s.width/2},{"y",pt.y+offset-s.height/2}}}});
        return entities.back();
    };
    for(int i=0;i<int(s.machines.size());i++){
        auto& m=s.machines[i];auto& v=p.module(i);
        auto extent=v.extent(m.turn);
        auto& e=add(m.origin,v.name,m.turn,extent.x/2.);
        e["position"]["y"]=m.origin.y+extent.y/2.-s.height/2;
        if(m.mirrored)e["mirror"]=true;
        if(!v.landing)e["recipe"]=v.recipe;
        if(!v.landing&&v.recipeQuality!="normal")e["recipe_quality"]=v.recipeQuality;
        if(v.launch)e["launch_to_orbit_automatically"]=true;
        e["quality"]=v.quality;
        if(!v.requests.empty())e["items"]=v.requests;
        loads.push_back({v.key,i-v.first,m.load});
    }
    set<int> balanced;
    for(auto& c:s.circuits)if(equalTakeoffs(p,s,c))
        for(auto& b:c.branches)balanced.insert(b.splitter);
    if(s.network)for(int id:s.network->order)if(id<0&&s.network->device(id).priority<0)
        balanced.insert(s.installed->nodes.at(id).front());
    for(auto& a:s.assets){
        auto& e=add(a.p,p.hw.prototype(a.name),a.dir,p.hw.side(a.name)/2.);
        if(p.hw.variants.contains(a.name))e["quality"]=p.hw.quality(a.name);
        if(a.beacon>=0){
            auto& b=p.beacons.at(a.beacon);
            e["quality"]=b.quality;
            if(!b.requests.empty())e["items"]=b.requests;
        }
        if(p.hw.twoTiles(a.name)){
            auto axis=(a.dir%2!=0)?"x":"y";
            e["position"][axis]=e.at("position").at(axis).get<double>()+.5;
        }
        if(a.branchSide){
            auto offset=a.other()-a.p;
            e["position"]["x"]=a.p.x+.5+.5*offset.x-s.width/2;
            e["position"]["y"]=a.p.y+.5+.5*offset.y-s.height/2;
            if(!balanced.contains(int(&a-s.assets.data())))e["output_priority"]=a.branchSide<0?"left":"right";
        }
        if(a.stroke.active()){
            auto& h=a.stroke;
            require(h.legal(p.hw.at(a.name),a.dir),"unavailable inserter vector");
            e["pickup_position"]={h.from.x,h.from.y};
            e["drop_position"]={h.to.x+h.bias.x*Stroke::step,h.to.y+h.bias.y*Stroke::step};
        }
        if(a.stack)e["override_stack_size"]=a.stack;
        if(a.kind)e["type"]=a.kind==1?"input":"output";
        if(a.name==p.hw.chest&&int(&a-s.assets.data())!=s.provider)e["bar"]=1;
    }
    if(s.network)for(int id:s.network->order)if(id<0){
        auto& key=s.network->device(id).filter;
        if(key.empty())continue;
        auto& e=entities.at(first-1+s.installed->nodes.at(id).front());
        e["filter"]={{"name",p.prototype(key)},{"quality",p.itemQuality(key)},{"comparator","="}};
    }
    for(auto& [id,key]:s.collection.filters){
        auto& filter=entities.at(first-1+id)["filter"];
        filter={{"name",key.item}};
        if(!key.quality.empty())filter.update(J{{"quality",key.quality},{"comparator","="}});
    }
    // A machine with co-products must sort them physically before they
    // reach separate boxes or belts. A selective return also keeps spoiled
    // material out of the next catalyst cycle.
    // Omitting the quality comparison matches all grades of the named
    // product. A relay's blacklist must match exactly what its outlet takes.
    auto itemFilter=[&](int machine,const string& key,int index){
        J x={{"index",index},{"name",key}};
        if(!p.module(machine).grades.contains(key))x.update(J{{"quality",p.itemQuality(key)},{"comparator","="}});
        return x;
    };
    // A common output arm may collect every product but never the fuel.
    for(auto [machine,belt,arm]:s.collection.sources){
        const auto& fuel=p.module(machine).fuel;
        if(arm<0||fuel.empty())continue;
        if(!p.hw.at(s.assets.at(arm).name).filters)throw Blocked("selective transfer requires filtered inserter",-1,fuel);
        auto& e=entities.at(first-1+arm);
        e["use_filters"]=true;e["filter_mode"]="blacklist";
        e["filters"]=J::array({itemFilter(machine,fuel,1)});
    }
    for(const auto& stage:s.sorters)if(stage.relay>=0&&!stage.reserved.empty()){
        auto& e=entities.at(first-1+stage.relay);
        e["use_filters"]=true;e["filter_mode"]="blacklist";
        int index=0;
        for(auto& key:stage.reserved)e["filters"].push_back(itemFilter(stage.machine,key,++index));
    }
    auto filter=[&](const Tap& u,const string& key,bool selective=false){
        if(u.machine<0||u.arm<0)return;
        const auto& m=p.module(u.machine);
        if(selective||m.filtered.contains(key)){
            if(!p.hw.at(s.assets[u.arm].name).filters)throw Blocked("selective transfer requires filtered inserter",-1,key);
            if(p.perish.contains(key))entities.at(first-1+u.arm)["spoil_priority"]="fresh-first";
            entities.at(first-1+u.arm)["use_filters"]=true;
            entities.at(first-1+u.arm)["filters"]=J::array({itemFilter(u.machine,key,1)});
            if(m.maturation&&u.amount<0){
                if(p.hw.at(s.assets[u.arm].name).filters<2)throw Blocked("missing maturation filter",-1,key);
                entities.at(first-1+u.arm)["filters"].push_back({{"index",2},{"name",p.perish.at(key).result},
                    {"quality",p.itemQuality(p.perish.at(key).result)},{"comparator","="}});
            }
        }
    };
    set<int> mixedHands;
    if(s.network)for(auto& [id,v]:s.network->nodes)if(id>=0&&v.items.size()>1)
        for(auto& tap:s.tracks.at(id).taps)mixedHands.insert(tap.arm);
    for(auto& t:s.tracks)for(auto& tap:t.taps)if(t.mate<0||t.selective(s.tracks,tap)){
        bool shared=mixedHands.contains(tap.arm);
        filter(tap,t.key,t.mate>=0||t.bus>=0||shared);
        if(tap.relay>=0){
            auto direct=tap;
            direct.arm=tap.relay;
            filter(direct,t.key);
        }
    }
    for(auto& u:s.deposits){
        auto& key=s.assets.at(u.chest).net;
        filter(u,key);
        if(u.machine>=0&&p.module(u.machine).grades.contains(key)){
            int slots=p.module(u.machine).grades.at(key);
            if(slots>p.hw.chestSlots)throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
            entities.at(first-1+u.chest)["bar"]=slots;
        }
    }
    for(auto& a:s.direct)if(p.module(a.flow.from).filtered.contains(a.flow.key))
        filter({a.flow.from,{},a.flow.rate,a.arm},a.flow.key);
    for(auto [a,b]:wires)links.push_back({a+first,5,b+first,5});
    for(auto& f:s.shipments)flows.push_back({f.key,f.from+1,f.to+1,s.researchRate(p,f.key,f.to,f.rate)});
    vector<Shipment> liquids;
    auto networks=FluidGraph(p,s).audit(s,liquids);
    for(auto& f:liquids)flows.push_back({f.key,f.from+1,f.to+1,f.rate});
    J stock=J::array();
    map<int,size_t> boxes;
    auto deposit=[&](const Tap& u){
        auto [entry,firstUse]=boxes.emplace(u.chest,stock.size());
        if(!firstUse){
            auto& rate=stock[entry->second]["required_rate"];
            rate=rate.get<double>()+abs(u.amount);
            return;
        }
        stock.push_back({{"entity_id",u.chest+first},{"item",s.assets.at(u.chest).net},
                         {"required_rate",abs(u.amount)}});
    };
    for(auto& u:s.deposits){
        deposit(u);
        paths.push_back({{"key",s.assets.at(u.chest).net},{"tier",0},
                         {"assets",J::array({u.arm+first,u.chest+first})},{"taps",J::array()}});
        if(dynamic)paths.back()["transport"]={{"rate",abs(u.amount)},{"output",abs(u.amount)},
                                              {"seconds",halfSwing(p,s,u.arm)},{"slots",0}};
    }
    for(auto& a:s.direct){
        auto& f=a.flow;
        auto& arm=s.assets.at(a.arm);
        paths.push_back({{"key",f.key},{"tier",0},{"assets",J::array({a.arm+first})},
                         {"capacity",arm.armRate(p.hw)},
                         {"taps",J::array()},{"direct",J::array({f.from+1,f.to+1,f.rate})}});
        if(dynamic)paths.back()["transport"]={{"rate",f.rate},{"seconds",halfSwing(p,s,a.arm)},{"slots",0}};
    }
    set<int> readers;
    for(auto& meter:s.meters)readers.insert(meter.share.arrivals);
    for(auto& c:s.circuits){
        J path=J::array(),taps=J::array();
        map<Point,int> ids;
        J branches=J::array();
        map<Point,double> transfers;
        double required=s.inletRate(p,c);
        double supply=c.through?p.hw.capacity(c.key,c.tier,true):required;
        if(!c.branches.empty())for(int id:c.tracks)
            for(auto& u:s.tracks.at(id).taps)transfers[u.p]+=s.researchRate(p,c.key,u.machine,u.amount);
        auto addId=[&](int i){path.push_back(i+first);ids[s.assets[i].p]=i+first;};
        auto exportPath=[&](auto& self,const vector<int>& route,double available)->void{
            for(int i:route){
                addId(i);
                if(auto branch=c.branchAt(i)){
                    J branchIds=J::array();
                    for(int j:branch->path)branchIds.push_back(j+first);
                    double draw=0.;
                    for(int id:c.stations(*branch))for(auto& u:s.tracks.at(id).taps)
                        draw-=s.researchRate(p,c.key,u.machine,u.amount);
                    branches.push_back({{"splitter",i+first},{"assets",move(branchIds)},
                                        {"rate",draw},{"incoming",available},{"onward",max(0.,available-draw)}});
                    if(balanced.contains(i))branches.back()["balanced"]=true;
                    self(self,branch->path,draw);
                    available-=draw;
                }
                if(!transfers.empty()){
                    auto t=transfers.find(s.assets.at(i).p);
                    if(t!=transfers.end())available+=t->second;
                }
            }
        };
        exportPath(exportPath,c.path,supply);
        for(int i:c.tracks)for(auto& t:s.tracks[i].taps){
            if(t.chest>=0)deposit(t);
            if(t.sorted>=0){
                for(auto [producer,q]:s.collection.outlets.at(t.sorted).producers)
                    taps.push_back({producer+1,ids.at(t.p),0,q});
            }else taps.push_back({t.machine+1,ids.at(t.p),t.arm<0?0:t.arm+first,s.researchRate(p,c.key,t.machine,t.amount)});
        }
        paths.push_back({{"key",c.key},{"tier",c.tier},{"assets",move(path)},{"taps",move(taps)}});
        // Saturation is a stress scenario, not an extra demand. Keep
        // fractional loads and the original transfer shares. Use actual
        // installed coverage rather than nominal module counts.
        double fullDraw=0,draw=0,fullSupply=0,supplyRate=0,sharedDuty=0;
        if(!c.fluid)for(int id:c.tracks){
            auto& t=s.tracks[id];
            for(auto& u:t.taps)if(u.machine>=0){
                double full=peakRate(p,s,u);
                if(u.amount>0){fullSupply+=full;supplyRate+=u.amount;continue;}
                draw-=u.amount;fullDraw+=full;
                if(t.mate<0||u.arm<0)continue;
                auto& peer=s.tracks.at(t.mate);
                auto other=ranges::find(peer.taps,u.arm,&Tap::arm);
                if(other==peer.taps.end())continue;
                int grade=beltGrade(p,s.assets.at(ids.at(u.p)-first));
                sharedDuty=max(sharedDuty,s.assets.at(u.arm).sharedLoad(p.hw,t.key,full,peer.key,
                    peakRate(p,s,*other),grade));
            }
        }
        if(fullDraw>draw+eps||fullSupply>supplyRate+eps||sharedDuty>1+eps)
            paths.back()["full_speed"]={{"draw",fullDraw},{"supply",fullSupply},{"planned_draw",draw},
                                        {"planned_supply",supplyRate},{"max_shared_duty",sharedDuty}};
        if(c.network)exportNetwork(s,c,paths.back(),first);
        else if(!c.fluid&&!c.tracks.empty()){
            int tail=c.tracks.back();
            const auto& t=s.tracks.at(tail);
            if(t.mate>=0||t.bus>=0)exportLaneService(paths.back(),ids.at(t.inletLane>=0?c.boundary:t.feed+delta[t.entry]),
                                           t.laneUse(tail).side);
        }
        if(p.retention.contains(c.key)&&releasedSupply(s,c))paths.back()["released"]=true;
        if(!c.fluid&&p.hw.layers(c.key)>1)paths.back()["stack_height"]=p.hw.layers(c.key);
        bool measured=!readers.empty()&&p.feeds.contains(c.key);
        if(!c.fluid&&(dynamic||measured)){
            BeltSpan span(p,s,c);
            if(dynamic)paths.back()["transport"]=span.describe(p,s,c);
            if(measured){
                auto network=span.graph(p,s,c,readers);
                auto& stops=paths.back()["passage"]=J::array();
                for(auto& stop:network.stops){
                    stops.push_back({stop.asset+first,stop.parent<0?0:network.stops.at(stop.parent).asset+first,
                                     stop.seconds,stop.capacity});
                    if(!stop.extra.empty()){
                        J joins=J::array();
                        for(auto& edge:stop.extra)
                            joins.push_back({network.stops.at(edge.parent).asset+first,edge.seconds,edge.capacity});
                        stops.back().push_back(move(joins));
                    }
                }
            }
        }
        if(!branches.empty())paths.back()["branches"]=move(branches);
        if(c.outletPeer>=0)paths.back()["outlet_lane"]=c.secondOutlet?1:0;
        if((c.input||c.output)&&!c.secondOutlet){
            int id=ids.at(c.boundary);
            double exported=c.output+(c.outletPeer>=0?s.circuits.at(c.outletPeer).output:0.);
            J port={{"item",c.key},{"role",c.input?"input":"output"},{"edge",edgeName[c.input?c.inward:(c.inward+2)%4]},
                    {"entity_id",to_string(id)},{"position",entities.at(id-1).at("position")},
                    {"required_rate",(required+exported)/c.mouths(p.hw)}};
            int lane=c.input&&!c.fluid?s.tracks.at(c.tracks.front()).inletLane:-1;
            if(lane>=0)port["lane"]=lane==0?"left":"right";
            if(c.input){
                if(c.marker>=0){
                    int marker=c.marker+first;
                    port["marker_id"]=marker;
                    auto& label=entities.at(marker-1);
                    J signal={{"index",1},{"name",c.key},{"quality",p.itemQuality(c.key)},{"comparator","="},{"count",1}};
                    if(c.fluid){signal["type"]="fluid";signal["name"]=p.prototype(c.key);}
                    auto& sections=label["control_behavior"]["sections"]["sections"];
                    if(sections.is_null())sections=J::array({J{{"index",1},{"filters",J::array()}}});
                    if(lane>=0)signal["index"]=lane+1;
                    auto& filters=sections.at(0).at("filters");
                    filters.push_back(move(signal));
                    if(lane==0&&filters.size()==2)swap(filters[0],filters[1]);
                }else if(!c.fluid)port["surface_inlet"]=true;
                if(c.through){
                    int end=c.path.back()+first;
                    double speed=p.hw.capacity(c.key,c.tier,true);
                    int64_t copies=int64_t(floor((speed+1e-8)/required));
                    port["continuation"]={{"entity_id",to_string(end)},{"edge",edgeName[(c.inward+2)%4]},
                        {"position",entities.at(end-1).at("position")},{"capacity",speed},
                        {"remaining",max(0.,speed-required)},{"copies",copies}};
                }
            }
            if(c.fluid){
                port["material_type"]="fluid";
                if(p.hw.pumpPerTick>0)port["rate"]=p.hw.boundaryRate();
                else port["unrated"]=true;
                port["net"]=c.key;port["item"]=p.prototype(c.key);
                if(p.fluidTemperatures.contains(c.key))port["temperature"]=p.fluidTemperatures.at(c.key);
            }
            else{auto& kit=p.hw.belts.at(c.tier);
                if(p.itemGrades.contains(c.key))port["quality"]=p.itemQuality(c.key);
                if(c.output&&p.sortQualities){
                    for(int route:c.tracks)for(auto& u:s.tracks[route].taps)if(u.sorted>=0){
                        auto& grade=s.collection.outlets.at(u.sorted).key.quality;
                        require(!grade.empty()&&(!paths.back().contains("quality")||paths.back().at("quality")==grade),
                                "mixed delivery grades");
                        paths.back()["quality"]=port["quality"]=grade;
                    }
                }
                if(p.hw.layers(c.key)>1)port["stack_height"]=p.hw.layers(c.key);
                double cap=p.hw.capacity(c.key,c.tier,lane<0);
                port["capacity"]=cap;
                if(c.input>0&&c.parallel.empty()&&supplyRate<=eps&&abs(draw-c.input)<=eps&&fullDraw>draw+eps){
                    port["full_speed_draw"]=fullDraw;
                    port["full_speed_excess"]=max(0.,fullDraw-cap);
                }
                if(lane<0&&!kit.loader.empty())port["loader"]=kit.loader;
                port["rate"]=lane>=0?kit.speed*.5:kit.loader.empty()?kit.speed:kit.loaderSpeed;
            }
            ports.push_back(port);
            for(auto q:c.parallel){
                auto other=ids.at(q);
                port["entity_id"]=to_string(other);
                port["position"]=entities.at(other-1).at("position");
                port.erase("marker_id");
                ports.push_back(port);
            }
        }
    }
    // Physical inputs to the independent blueprint check. They contain
    // no wire assignment, combinator IDs, instructions or clock ratios.
    J inputs;
    if(p.quota||!p.feeds.empty()||!p.reserves.empty()){
        for(int id=0;id<int(s.machines.size());++id)
            inputs["capacity"].push_back(s.machines[id].capacity(p.module(id)));
        auto competing=FluidGraph::competing(p,s);
        competing.insert(s.pacedConsumers.begin(),s.pacedConsumers.end());
        for(int id:competing)inputs["competing"].push_back(id+1);
        for(auto& r:p.reserves)if(r.release)
            for(int id:r.consumers)inputs["protected"].push_back(id+1);
        for(auto& share:feedShares(p,s)){
            int hands=0;
            vector<int> pickups;
            for(int i:share.pickups){
                auto& arm=s.assets.at(i);
                hands+=arm.handSize(p.hw,share.key);
                pickups.push_back(first+i);
            }
            inputs["picks"].push_back({{"pickups",pickups},{"hands",hands},{"arrivals",first+share.arrivals},
                {"stock",first+share.stock},{"part",share.part},{"total",share.total},{"watermark",share.watermark},
                {"item",share.key}});
            for(int id:share.deposits)inputs["picks"].back()[share.withdrawals?"withdrawals":"deposits"].push_back(first+id);
        }
    }
    J startWires=J::array();
    auto startup=emitStartup(p,s,entities,first,startWires);
    auto network=emitNetwork(p,s,entities,first);
    J signalWires=J::array();
    J retention=J::array();
    auto reserves=emitReserves(p,s,entities,signalWires,retention);
    measureReturns(p,s,retention);
    if(s.meterRefill)meterRefills(p,retention,entities,signalWires);
    auto controls=emitMachineControls(p,s,entities,first,signalWires);
    double armWatts=0;
    for(auto& asset:s.assets)if(auto arm=p.hw.arm(asset.name))armWatts+=arm->watts;
    double towers=0;
    for(auto& a:s.assets)if(a.beacon>=0)towers+=p.beacons.at(a.beacon).watts;
    double machineWatts=p.fixtureRating;
    for(int i=0;i<int(s.machines.size());++i)if(s.machines[i].hits>=0){
        auto& m=p.module(i);
        machineWatts+=s.machines[i].rating(m).watts-m.watts;
    }
    // Separate the benchmark supply margin from installed control loads.
    double installed=(machineWatts+towers)*1.6+max(s.machines.size()*1100000.,armWatts)+2000000.;
    installed+=s.roboports.size()*p.hw.hubWatts;
    for(auto& a:s.assets){
        if(a.name==p.hw.pump)installed+=p.hw.pumpWatts;
        if(auto i=p.hw.controlWatts.find(a.name);i!=p.hw.controlWatts.end())installed+=i->second;
    }
    J layout={{"retention",move(retention)},{"startup_network",move(network)},{"startup",move(startup)},{"startup_wires",move(startWires)},{"reserves",move(reserves)},{"reserve_wires",move(signalWires)},
            {"quota_wires",move(controls)},{"entities",move(entities)},{"machines",move(loads)},{"ports",move(ports)},{"copper",move(links)},
            {"stock",move(stock)},{"shipments",move(flows)},{"paths",move(paths)},{"width",s.width},{"height",s.height},
            {"anchor",s.anchor},{"watts",int64_t(ceil(installed))}};
    for(int i=0;i<int(s.machines.size());++i){
        layout["installed_crafts"].push_back(s.machines[i].capacity(p.module(i)));
        if(s.paced(i))layout["paced_machines"].push_back(i+1);
    }
    if(!inputs.empty())layout["signal_inputs"]=move(inputs);
    if(!networks.empty())layout["fluid_networks"]=move(networks);
    if(!s.collection.sources.empty())layout["sorting"]=describeCollection(p,s,first);
    if(p.heat)layout["heat"]=heating::review(p,s);
    if(!s.cleanup.empty())layout["cleanup"]=emitCleanup(s,layout.at("entities"),first);
    if(!s.freshness.empty())layout["freshness"]=s.freshness;
    emitFeedMeters(p,s,first,layout);
    emitTransfers(p,s,first,layout);
    regulateFreshness(p,s,first,layout);
    return layout;
}
}
