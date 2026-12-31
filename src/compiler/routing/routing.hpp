#pragma once
#include <span>
#include "search/measure.hpp"
#include "search/parallel.hpp"
#include "placement/place.hpp"
#include "routing/flow.hpp"
#include "routing/network_routes.hpp"
#include "routing/conflicts.hpp"
#include "routing/fluids.hpp"
#include "cuda/guide.hpp"
#include "compute/device.hpp"
#include <queue>
namespace physical {
// A tank is a metering tap on a complete pipe network. It may attach to
// several pipes of its own fluid, but never substitutes for a pipe segment.
template<class Put>
inline vector<int> placeTanks(const Problem& p,FactoryState& s,Board& b,const vector<int>& fluid,Put put){
    if(p.reserves.empty())return {};
    auto& tank=p.hw.tank;
    vector<int> mouths(b.n,-1);
    int w=tank.size;
    for(auto& rule:p.reserves){
        auto it=ranges::find(s.circuits,rule.fluid,&Circuit::key);
        require(it!=s.circuits.end()&&it->fluid&&!it->path.empty(),"missing metered fluid circuit");
        auto& c=*it;
        auto fill=ranges::find_if(s.fills,[&](auto& v){return v.key==rule.fluid;});
        if(fill!=s.fills.end()){
            // The startup tank already reads the internal pipe. Its red
            // latch and the green export threshold read the same inventory.
            s.tanks.push_back(fill->tank);
            auto& placed=s.assets.at(fill->tank);
            tankPorts(tank,placed.p,placed.dir,[&](Point q,int){mouths[b.index(q)]=fill->tank;});
            continue;
        }
        Point selected{},connection{};
        int turn=0;
        double cost=numeric_limits<double>::infinity();
        for(int y=0;y+w<=s.height;++y)for(int x=0;x+w<=s.width;++x){
            Point cornerPos{x,y};
            bool fits=true;
            for(int j=0;j<w&&fits;++j)for(int i=0;i<w;++i){
                int k=b.index({x+i,y+j});
                if(b.wall[k]||mouths[k]>=0){fits=false;break;}
            }
            if(!fits)continue;
            double signalCost=0;
            if(c.outletPump>=0)signalCost=.4*distance(cornerPos+Point{w/2,w/2},s.assets[c.outletPump].p);
            for(int id:rule.consumers){
                auto& m=p.module(id);
                auto center=s.machines[id].origin*2+m.extent(s.machines[id].turn);
                auto z=cornerPos*2+Point{w,w}-center;
                double length=.5*hypot(double(z.x),double(z.y));
                double reach=min(tank.wire,m.wire);
                signalCost+=length*.2+max(0.,length-reach)*3;
            }
            if(signalCost>=cost)continue;
            for(int d=0;d<4;d++){
                Point tap{};
                int link=INT_MAX;
                bool valid=true;
                tankPorts(tank,cornerPos,d,[&](Point q,int){
                    int k=b.index(q),id=fluid[k];
                    if(c.outletPump>=0&&q==c.boundary){valid=false;return;}
                    if(mouths[k]>=0||(b.wall[k]&&(id<0||s.assets[id].net!=c.key||s.assets[id].name!=p.hw.pipe))){
                        valid=false;return;
                    }
                    for(int face=0;face<4;++face){
                        int neighbor=fluid[b.index(q+delta[face])];
                        if(neighbor>=0&&s.assets[neighbor].net!=c.key&&
                           (s.assets[neighbor].name==p.hw.pipe||s.assets[neighbor].dir==(face+2)%4))return;
                    }
                    for(int pipe:c.path)if(s.assets[pipe].name==p.hw.pipe&&
                                           (c.outletPump<0||s.assets[pipe].p!=c.boundary)){
                        int length=distance(q,s.assets[pipe].p);
                        if(length<link){link=length;tap=q;}
                    }
                });
                if(valid&&link<INT_MAX&&signalCost+link<cost){
                    selected=cornerPos;turn=d;connection=tap;cost=signalCost+link;
                }
            }
        }
        if(!isfinite(cost))throw Blocked("no room for metering tank",-1,c.key);
        int id=s.add(selected,tank.name,turn,0,c.key);
        s.tanks.push_back(id);
        for(int j=0;j<w;++j)for(int i=0;i<w;++i)b.claim(selected+Point{i,j},id);
        tankPorts(tank,selected,turn,[&](Point q,int){mouths[b.index(q)]=id;});
        if(fluid[b.index(connection)]<0)put(c,connection);
    }
    return mouths;
}

struct PipePassages {
    struct Run {int first,step,dir;vector<int> ids;};
    vector<Run> runs;
    RouteAccess access;
    // Only generated pipe segments follow this index. Devices, taps,
    // boundary mouths, meters and their asset references precede it.
    int begin=0;
    template<class Steps>
    void install(const Problem& p,FactoryState& s,const Board& b,Steps steps,int count)const{
        if(runs.empty())return;
        vector<unsigned char> occupied(b.n);
        for(int j=0;j<count;++j)for(auto& t:steps(j))occupied[t.cell]=1;
        vector<int> remap;
        for(auto& r:runs){
            int lo=int(r.ids.size()),hi=0;
            for(int i=1;i+1<int(r.ids.size());++i)if(occupied[r.first+r.step*i]){
                lo=min(i,lo);hi=i;
            }
            if(!hi)continue;
            if(remap.empty())remap.resize(s.assets.size());
            auto mouth=[&](int id,int dir){
                auto& a=s.assets.at(id);
                a.name=p.hw.buried;a.dir=dir;
            };
            mouth(r.ids[lo-1],(r.dir+2)%4);
            mouth(r.ids[hi+1],r.dir);
            for(int k=lo;k<=hi;++k)remap[r.ids[k]]=-1;
        }
        if(remap.empty())return;
        int to=begin;
        for(int i=begin;i<int(s.assets.size());++i)if(remap[i]>=0){
            remap[i]=to;
            if(i!=to)s.assets[to]=move(s.assets[i]);
            ++to;
        }
        s.assets.erase(s.assets.begin()+to,s.assets.end());
        for(auto& c:s.circuits)if(c.fluid){
            erase_if(c.path,[&](int i){return remap[i]<0;});
            for(int& i:c.path)if(i>=begin)i=remap[i];
        }
    }
};
inline void pipes(const Problem& p,FactoryState& s,Board& b,PipePassages* passages,
                  const vector<int>* reconnect=nullptr){
    if(none_of(s.circuits.begin(),s.circuits.end(),[](auto& c){return c.fluid;}))return;
    const int step[]={-b.w,1,b.w,-1};
    vector<int> fluid(b.n,-1);
    vector<int> separate;
    if(ranges::any_of(s.fills,[&](auto& fill){return s.primingCount(fill.key)>1;}))
        separate.assign(b.n,-1);
    vector<bool> external(b.n);
    // One bit per axis. A crossing is legal, an overlapping run is not.
    vector<unsigned char> buried(b.n);
    auto claim=[&](int axis,int i){
        int mask=1<<axis;
        bool clear=!(buried[i]&mask);
        buried[i]|=mask;
        return clear;
    };
    auto put=[&](Circuit& c,Point q,int d=-1){
        int id=s.add(q,d<0?p.hw.pipe:p.hw.buried,max(0,d),0,c.key);
        c.path.push_back(id);b.wall[b.index(q)]=1;fluid[b.index(q)]=id;
        if(!separate.empty())separate[b.index(q)]=int(&c-s.circuits.data());
    };
    if(reconnect){
        // Reconstruct the immutable forest, including its buried resources.
        // Do not re-create terminals, pumps or stock gauges during an edit.
        for(auto& c:s.circuits)if(c.fluid){
            if(c.outletPump>=0)external[b.index(c.boundary)]=true;
            for(int id:c.path){
                int at=b.index(s.assets[id].p);
                if(fluid[at]>=0)throw Blocked("duplicate pipe site");
                fluid[at]=id;
                if(!separate.empty())separate[at]=int(&c-s.circuits.data());
            }
        }
        for(auto& c:s.circuits)if(c.fluid)for(int id:c.path){
            auto& a=s.assets[id];
            if(a.name!=p.hw.buried||a.dir<2)continue;
            int at=b.index(a.p);
            for(int n=0;;++n,at-=step[a.dir]){
                if(n>p.hw.pipeReach||!claim(a.dir%2,at))throw Blocked("unpaired manifold span");
                if(fluid[at]<0)continue;
                auto& z=s.assets[fluid[at]];
                if(z.name==p.hw.buried&&z.dir==a.dir-2)break;
            }
        }
    }else for(auto& c:s.circuits)if(c.fluid){
        if(c.input){
            int d=c.inward;
            put(c,c.boundary,(d+2)%4);put(c,c.inlet()-delta[d],d);put(c,c.inlet());
            for(int x=0;x<=c.span;x++)claim(d%2,b.index(c.boundary+delta[d]*x));
        }else if(c.output){
            // The outlet pipe is on the far side of a one-way pump. It
            // cannot be a routing target or a contact of the internal tree.
            external[b.index(c.boundary)]=c.outletPump>=0;
            put(c,c.boundary);
            put(c,c.boundary-delta[c.inward]*(c.outletPump>=0?3:1));
        }
        for(auto q:c.parallel)for(int j=0;j<=(c.input?c.span+1:0);++j)put(c,q+delta[c.inward]*j);
        for(auto& fill:s.fills)if(fill.circuit==int(&c-s.circuits.data()))put(c,fill.tap);
        for(int id:c.tracks){
            auto& t=s.tracks[id];
            for(auto& tap:t.taps){
                if(t.bypass==Point{}){
                    if(!c.input||c.inlet()!=tap.p)put(c,tap.p);
                }
                else{
                    int d=0;
                    int span=distance(t.bypass,{});
                    while(d<4&&delta[d]*span!=t.bypass)++d;
                    require(d<4&&span>=2,"invalid manifold crossing");
                    if(span>p.hw.pipeReach)throw Blocked(Conflict::Interface,"short pipe span",t.group,c.key);
                    put(c,tap.p,(d+2)%4);put(c,tap.p+t.bypass,d);
                    for(int k=0;k<=span;k++)if(!claim(d%2,b.index(tap.p+delta[d]*k)))
                        throw Blocked("pipe span collision",t.group,c.key);
                }
            }
            for(auto q:t.manifold)put(c,q);
        }
    }
    // Every outlet constrains the facing pipe, including ports not
    // chosen as taps. A buried end facing away from a mouth remains legal.
    vector<array<const string*,4>> sockets(b.n);
    for(int i=0;i<int(s.machines.size());++i){
        auto& mod=p.module(i);auto& m=s.machines[i];
        for(auto& socket:mod.sockets){
            if(!socket.pipe)continue;
            int cell=b.index(m.origin+mod.face(socket.slot,m.turn,m.mirrored));
            int face=socket.towardMachine(mod.size,m.turn,m.mirrored);
            sockets[cell][face]=&socket.key;
            int fixed=fluid[cell];
            if(fixed<0)continue;
            auto& other=s.assets[fixed];
            if(external[cell])throw Blocked("outlet bypass",-1,other.net);
            if(other.net==socket.key||(other.name==p.hw.buried&&other.dir!=face))continue;
            for(auto& track:s.tracks)if(track.key==socket.key&&
                    ranges::any_of(track.taps,[&](auto& u){return u.machine==i;}))
                throw Blocked(Conflict::FluidContact,"fluid outlet contact",track.group,socket.key);
        }
    }
    vector<int> mouths;
    if(!reconnect){
        mouths=placeTanks(p,s,b,fluid,put);
        s.pipeStart=int(s.assets.size());
    }else if(!s.tanks.empty()||!s.fills.empty()){
        mouths.assign(b.n,-1);
        auto protect=[&](int id){
            auto& a=s.assets.at(id);
            tankPorts(p.hw.tank,a.p,a.dir,[&](Point q,int){mouths[b.index(q)]=id;});
        };
        for(auto id:s.tanks)protect(id);
        for(auto& fill:s.fills)protect(fill.tank);
    }
    FluidGraph installed(p,s);
    int begin=int(s.assets.size());
    vector<int> order;
    if(reconnect)order=*reconnect;
    else for(int i=0;i<int(s.circuits.size());++i)if(s.circuits[i].fluid)order.push_back(i);
    for(int circuitId:order){
        auto& c=s.circuits[circuitId];
        // A second independent starter must not share the first one's
        // tank level. Cells on the current tree do not change this test.
        int owner=!separate.empty()&&p.primingFluids.contains(c.key)&&s.primingCount(c.key)>1?
            int(&c-s.circuits.data()):-1;
        vector<signed char> safeCell(b.n,-1);
        auto safe=[&](int i,int face=-1){
            if(!mouths.empty()&&mouths[i]>=0&&s.assets[mouths[i]].net!=c.key)return false;
            if(face<0&&safeCell[i]>=0)return bool(safeCell[i]);
            bool ok=true;
            for(int d=0;d<4;d++){
                if(face>=0&&d!=face)continue;
                if(auto key=sockets[i][d];key&&*key!=c.key){ok=false;break;}
                int id=fluid[i+step[d]];
                if(id<0)continue;
                auto& other=s.assets[id];
                if((other.net!=c.key||external[i+step[d]]||external[i]||
                    (owner>=0&&separate[i+step[d]]!=owner))&&
                   (other.name==p.hw.pipe||other.dir==(d+2)%4)){ok=false;break;}
            }
            if(face<0)safeCell[i]=ok;
            return ok;
        };
        vector<int> tree;
        vector<unsigned char> goal(b.n);
        map<int,vector<int>> headers;
        int remaining=0;
        for(int id:c.path){
            auto& asset=s.assets[id];
            int i=b.index(asset.p);
            bool plain=asset.name==p.hw.pipe;
            if(!safe(i,plain?-1:asset.dir))throw Blocked("mixed fluid", -1,c.key);
            if(!plain||external[i])continue;
            headers[installed.root(installed.pipes.at(id))].push_back(i);
            if(!goal[i]){goal[i]=1;++remaining;}
        }
        auto connect=[&](int i){
            auto& group=headers.at(installed.root(installed.pipes.at(fluid[i])));
            for(int other:group)if(goal[other]){
                goal[other]=0;--remaining;tree.push_back(other);
            }
        };
        if(remaining)connect(headers.begin()->second.front());
        // Surface segments cost 1. Underground segments cost more on
        // external feeds than on internal networks (initial fluid fill).
        // Generate arrivals in increasing cost order so nearby targets
        // need no tunnel scans. Equal-cost arrivals from an earlier
        // layer (tunnels) precede surface moves, then larger cell ids win,
        // exactly as in the multi-source priority queue.
        const int jump=c.input?10:3;
        vector<vector<int>> layers(jump+1);
        vector<int> prev(b.n),dir(b.n),touched;
        vector<unsigned char> seen(b.n);
        while(remaining){
            for(int i:touched)seen[i]=0;
            touched.clear();
            for(auto& layer:layers)layer.clear();
            int target=-1;
            for(int i:tree){
                prev[i]=-1;
                seen[i]=1;
                if(goal[i])target=max(target,i);
            }
            layers[0]=tree;
            sort(layers[0].rbegin(),layers[0].rend());
            auto expand=[&](int i,bool underground,vector<int>& arrivals){
                for(int d=0;d<4;d++){
                    if(prev[i]>=0&&d==(dir[i]+2)%4)continue;
                    const int inc=step[d],mask=1<<(d%2);
                    const int last=underground?p.hw.pipeReach+2:1;
                    for(int len=underground?2:1;len<=last;len++){
                        int at=i+inc*len;
                        if(len>1){
                            // Only the open end of a buried pipe touches its
                            // neighbour. Side faces can pass a different fluid.
                            if(len==2&&(b.wall[i+inc]||!safe(i+inc,s.directionalPipes?(d+2)%4:-1)))break;
                            if(buried[at-inc]&mask)break;
                            if(len<4||b.wall[at-inc])continue;
                        }
                        if(seen[at]||(b.wall[at]&&!goal[at])||!safe(at))continue;
                        if(len>1&&!safe(at-inc,s.directionalPipes?d:-1))continue;
                        // A cheap jump may overshoot a turn. Neither its
                        // mouths nor its landing may cover a previous mouth.
                        bool conflict=false;
                        for(int u=i;prev[u]>=0;u=prev[u]){
                            int deltaIndex=step[dir[u]];
                            if(u-prev[u]==deltaIndex)continue;
                            auto intersects=[&](int x){
                                return x==at||(len>1&&(x==at-inc||x==i+inc));
                            };
                            if(intersects(u-deltaIndex)||intersects(prev[u]+deltaIndex)){conflict=true;break;}
                        }
                        if(!conflict){
                            dir[at]=d;prev[at]=i;seen[at]=1;
                            touched.push_back(at);arrivals.push_back(at);
                            if(goal[at])target=max(target,at);
                        }
                    }
                }
            };
            int lastReached=0;
            for(int price=1;target<0&&price<=lastReached+jump;++price){
                auto& arrivals=layers[price%layers.size()];
                arrivals.clear();
                if(price>=jump)for(int i:layers[(price-jump)%layers.size()])expand(i,true,arrivals);
                for(int i:layers[(price-1)%layers.size()])expand(i,false,arrivals);
                if(arrivals.empty())continue;
                lastReached=price;
                sort(arrivals.rbegin(),arrivals.rend());
            }
            if(target<0)throw Blocked("pipe access", -1,c.key);
            connect(target);
            for(int at=target;prev[at]>=0;at=prev[at]){
                auto q=b.point(at),r=b.point(prev[at]);
                int d=dir[at];
                if(at!=target){put(c,q);tree.push_back(at);}
                if(distance(q,r)>1){
                    put(c,r+delta[d],(d+2)%4);put(c,q-delta[d],d);
                    for(auto z=r+delta[d];z!=q;z=z+delta[d])
                        if(!claim(d%2,b.index(z)))throw Blocked("pipe span collision",-1,c.key);
                }
            }
        }
    }
    if(!passages||p.hw.pipeReach<2)return;
    passages->begin=begin;
    // Never detach a branch or introduce a second underground pair
    // on the same axis. The two end cells must stay available as mouths.
    for(int d:{1,2}){
        int inc=step[d],across=step[d-1];
        auto straight=[&](int i){
            int id=fluid[i];
            return id>=begin&&s.assets[id].name==p.hw.pipe&&
                   fluid[i-inc]>=0&&fluid[i+inc]>=0&&fluid[i-across]<0&&fluid[i+across]<0&&
                   !(buried[i]&(1<<(d%2)))&&(mouths.empty()||mouths[i]<0)&&
                   ranges::none_of(sockets[i],[](auto v){return v;});
        };
        for(int id=begin;id<int(s.assets.size());++id){
            int first=b.index(s.assets[id].p);
            if(!straight(first)||straight(first-inc))continue;
            while(straight(first)){
                PipePassages::Run r{first,inc,d,{}};
                while(int(r.ids.size())<=p.hw.pipeReach&&straight(first)){
                    r.ids.push_back(fluid[first]);first+=inc;
                }
                if(r.ids.size()<3)continue;
                for(int k=1;k+1<int(r.ids.size());++k)passages->access.passages.push_back(r.first+inc*k);
                passages->runs.push_back(move(r));
            }
        }
    }
}
struct RouteFeedback {
    ExitConflicts exits;
    Congestion failure;
    bool disconnected=false,learned=false,reused=false;
    vector<pair<int,int>> links;
    vector<Point> hot;
    // Device sockets are not external map terminals. Store one list of
    // adjacent stations per connected component of devices. A job entirely
    // between devices can then reopen its owners, including both materials
    // of a shared leg. Never walk through a station into another component.
    size_t portStart=0;
    vector<int> component;
    vector<vector<int>> anchors;
    void indexPorts(const PortPlan& plan,size_t first){
        portStart=first;
        component.assign(plan.links.size(),-1);
        anchors.clear();
        vector<int> parent(plan.devices.size());
        iota(parent.begin(),parent.end(),0);
        auto root=[&](int i){
            while(parent[i]!=i){parent[i]=parent[parent[i]];i=parent[i];}
            return i;
        };
        for(auto& e:plan.links)if(e.from<0&&e.to<0)parent[root(~e.from)]=root(~e.to);
        anchors.resize(parent.size());
        for(size_t i=0;i<plan.links.size();++i){
            auto& e=plan.links[i];
            if(e.from>=0&&e.to>=0)continue;
            int id=component[i]=root(~min(e.from,e.to));
            if(e.from>=0)anchors[id].push_back(e.from);
            if(e.to>=0)anchors[id].push_back(e.to);
        }
        for(auto& ids:anchors){
            ranges::sort(ids);
            ids.erase(unique(ids.begin(),ids.end()),ids.end());
        }
    }
    template<class Accept>
    bool owners(int job,Accept accept)const{
        size_t i=size_t(job)-portStart;
        if(i<component.size()&&component[i]>=0){
            for(int id:anchors[component[i]])accept(id);
            return false;
        }
        auto [a,b]=links.at(job);
        if(a>=0)accept(a);
        if(b>=0)accept(b);
        return a<0||b<0;
    }
    void describe(J& event)const{
        if(exits.reassigned)event["relocated_outlets"]=exits.reassigned;
        if(learned)event["learned_conflict"]=true;
        if(reused)event["reused_conflict"]=true;
        if(!failure.witness.empty())event["mandatory_jobs"]=failure.witness;
        if(failure.rounds)event["routing_rounds"]=failure.rounds;
        if(failure.extended)event["routing_extended"]=true;
        if(failure.stalled)event["routing_stalled"]=true;
        if(failure.workLimited)event["routing_work_limited"]=true;
        if(failure.roundLimited)event["routing_round_limited"]=true;
        if(failure.forcedResource>=0){
            event["routing_fixed_conflict"]=true;
            event["mandatory_resource"]=failure.forcedResource;
        }
        if(auto& cut=failure.cut;cut.violated()){
            event["routing_fixed_conflict"]=true;
            event["channel_cut"]={{"axis",cut.axis?"y":"x"},{"after",cut.seam},
                {"required",cut.required},{"available",cut.available},{"jobs",cut.jobs}};
        }
        if(disconnected)event["unreachable_job"]=failure.job;
    }
    // This certificate belongs to the installed requests and obstacle map.
    // Replacing any of their endpoints, spans or locks reopens the decision.
    bool fixedConflict()const{
        return disconnected||failure.forcedResource>=0||failure.cut.violated();
    }
};
// Counters belong to one island. Even blocked attempts contribute to work
// time. Wall times are measured separately across all workers. Neither set
// participates in the search or in a replay proof.
// One completed maze per workspace. The equipment catalog (including
// channel rules) and guidance mode are immutable in this workspace. Store
// geometry, not installed entities, power, branch choices or price quotes.
struct SolvedChannels {
    long long charge=0;
    int width=0,rounds=0,effort=0;
    vector<unsigned char> wall;
    vector<Request> jobs;
    vector<int> locks,ends;
    vector<Crossing> initial,solved;
    vector<Step> steps;
    array<int,4> stats{};
    Congestion history;
    bool matches(const Board& b,int limit,int depth,const vector<Request>& requests,
                 const vector<int>& fixed,const vector<Crossing>& gaps)const{
        return b.w==width&&limit==rounds&&depth==effort&&jobs==requests&&locks==fixed&&
               initial==gaps&&wall==b.wall;
    }
};
struct SearchWork {
    ChannelMemo channels;
    RouteConflicts conflicts;
    SolvedChannels solved;
    long long solvedHits=0;
#ifdef FCC_CUDA
    guide::CudaWorkspace* cuda=nullptr;
#endif
    long long guideJobs=0,guidePrunes=0;
    BeaconWork beaconTime;
    ParallelWork inner;
    Duration mappingTime{},preparing{};
    Duration worker{},placement{},pipe{},guide{},detail{},equipment{},power{},review{};
    void accumulateInto(J& total)const{
        inner.add(total["parallel"]);
        auto add=[&](const char* key,long long n){total[key]=total.value(key,0LL)+n;};
        add("routes",channels.work.searches);add("route_expansions",channels.work.expanded);
        add("route_epoch_hits",channels.work.epochHits);add("route_epoch_saved",channels.work.epochReplayed);
        add("logical_route_expansions",channels.work.logical());
        add("route_splits",channels.work.splits);
        add("route_cut_checks",channels.work.cutChecks);
        add("route_cut_expansions",channels.work.cutExpansions);
        add("route_lookups",channels.lookups);add("route_hits",channels.reused);
        add("solved_channel_hits",solvedHits);
        add("guide_jobs",guideJobs);add("guide_prunes",guidePrunes);
        add("bank_mapping_us",micros(mappingTime));add("pose_prepare_us",micros(preparing));
        add("beacon_search_us",micros(beaconTime.search));add("beacon_searches",beaconTime.searches);
        add("beacon_fields_us",micros(beaconTime.fields));add("beacon_field_queries",beaconTime.queries);
        add("beacon_index_hits",beaconTime.indexHits);
        add("worker_us",micros(worker));add("placement_us",micros(placement));
        add("pipes_us",micros(pipe));add("guide_us",micros(guide));add("detail_us",micros(detail));
        add("equipment_us",micros(equipment));add("power_us",micros(power));add("review_us",micros(review));
        add("epochs",channels.epochs);add("polished",channels.polished);add("bounded",channels.skipped);
    }
};
struct ForkSite {
    int track;
    Point trunk;
    int dir,side;
    bool reverse;
    int release=-1;
    int together=1;
    bool closeEdge=false;
    int count=1;
    // Ancestors and descendants can start at the same withdrawal. Open
    // the widest interval first so the next fork is on its child path.
    pair<int,int> index()const{return {track,-count};}
    Point leaf()const{return trunk+delta[(dir+side+4)%4];}
    Point input()const{return trunk-delta[dir];}
    Point onward()const{return trunk+delta[dir];}
    Point takeoff()const{return leaf()+delta[dir];}
    auto operator<=>(const ForkSite&)const=default;
};
using SupplyBranches=map<pair<int,int>,ForkSite>;
inline auto forksAt(const SupplyBranches& sites,int station){
    return ranges::subrange(sites.lower_bound({station,INT_MIN}),sites.upper_bound({station,0}));
}
struct Routing {
    // A displaced belt retains its resolved endpoint contract. A station
    // number alone cannot encode the approach to a shared outlet.
    struct Leg {int src,dst,begin,end;optional<Request> request={};};
    vector<Leg> legs;
    map<string,int> contention;
    RouteExchange exchange;
    int conflicts=0,rounds=0,worst=-1,length=0;
    int excess=0,peakExcess=0,overloaded=0;
    void record(const int* stats,const Congestion& history){
        rounds+=stats[0];excess+=stats[2];conflicts+=history.hits;
        peakExcess=max(peakExcess,history.worst);overloaded+=history.overloaded;
    }
    string net;
};
// The exact same reconstruction is used to price a tentative exchange
// and to publish the final maze solution. No sizing or pole state leaks
// between proposals.
template<class Steps>
inline void installPaths(const Problem& p,FactoryState& s,const Board& b,
                  const vector<Crossing>& gaps,Steps steps,const vector<Request>& jobs,
                  const RouteFeedback& feedback,Routing& report,const SupplyBranches& forks,const PipePassages& passages){
    const int count=int(jobs.size());
    passages.install(p,s,b,steps,count);
    map<int,Crossing> openings;
    for(auto& gap:gaps)if(gap.level)openings.emplace(gap.first,gap);
    int job=0;
    // Keep mixed assets before all re-routable pure paths. Subsequent
    // branch edits can then replace a pure belt without moving these IDs.
    for(auto& link:s.collection.links){
        int begin=int(s.assets.size());
        for(auto& step:steps(job)){
            int id=s.add(b.point(step.cell),p.hw.belts.at(step.level).type(step.kind),step.dir,step.kind);
            s.collection.belts.push_back(id);
        }
        auto& t=s.tracks.at(link.dst);
        int end=int(s.assets.size());
        report.legs.push_back({link.src,link.dst,begin,end});
        if(end-begin>report.length){report.worst=t.group;report.length=end-begin;report.net=t.key;}
        ++job;
    }
    if(s.network)installNetwork(p,s,b,openings,steps,report,job);
    map<int,vector<int>> shared;
    for(auto& c:s.circuits)if(!c.fluid&&!c.network){
        if(c.inletOwner>=0){
            auto& owner=s.circuits.at(c.inletOwner);
            c.path=owner.path;
            for(auto& branch:owner.branches){
                auto [head,length]=projectLeaf(c,branch.track,branch.count);
                c.branches.push_back({head,branch.splitter,branch.path,length});
                tie(branch.track,branch.count)=projectLeaf(owner,branch.track,branch.count);
            }
            continue;
        }
        auto* path=&c.path;
        auto put=[&](Point q,int d,int kind,int tier){
            path->push_back(s.add(q,p.hw.belts.at(tier).type(kind),d,kind,c.key));
        };
        auto append=[&](int group){
            int begin=int(s.assets.size());
            const auto& leg=steps(job);
            for(const auto& step:leg)put(b.point(step.cell),step.dir,step.kind,step.level);
            int length=int(s.assets.size())-begin;
            auto [src,dst]=feedback.links.at(job);
            if(length&&src>=0&&s.tracks[src].leaveOnTap)s.tracks[src].taps.back().routedTier=leg.front().level;
            if(length&&dst>=0&&s.tracks[dst].enterOnTap)s.tracks[dst].taps.front().routedTier=leg.back().level;
            auto request=jobs.at(job);
            if(src>=0&&length>0&&s.tracks[src].leaveOnTap&&s.tracks[src].taps.size()==1&&
               s.assets[begin].dir==(s.tracks[src].dir+2)%4){
                s.tracks[src].dir=s.assets[begin].dir;
                request.h=s.tracks[src].dir;
            }
            report.legs.push_back({src,dst,begin,int(s.assets.size()),request});
            if(length>report.length){report.worst=group;report.length=length;report.net=c.key;}
            ++job;
        };
        bool upstream=c.input>0;
        if(upstream){
            put(c.boundary,c.inward,c.span==1?0:1,c.tier);
            put(c.inlet()-delta[c.inward],c.inward,c.span==1?0:2,c.tier);
        }
        vector<pair<size_t,vector<int>*>> continuations;
        c.branches.reserve(forks.size());
        size_t position=0;
        for(int id:c.physicalStops()){
            auto& t=s.tracks[id];
            if(upstream)append(t.group);
            for(auto& [_,site]:forksAt(forks,id)){
                const auto* fork=&site;
                int splitter=s.add(fork->trunk,p.hw.belts.at(c.tier).splitter,fork->dir,0,c.key);
                s.assets.at(splitter).branchSide=fork->side;
                path->push_back(splitter);
                continuations.emplace_back(position+fork->count,path);
                path=&c.branches.emplace_back(Branch{id,splitter,{},fork->count}).path;
                append(t.group);
            }
            upstream=true;
            ++position;
            if(t.inletLane>=0&&t.bus<0){
                // The maze owns the first contact. Both logical paths
                // use the same installed strip, including all later taps.
                for(int j=1;j<=distance(t.start(),t.lastPickup(s.tracks));++j)
                    put(t.start()+delta[t.dir]*j,t.dir,0,t.tier);
                continue;
            }
            if(t.mate>=0&&shared.contains(t.mate)){
                auto& tail=shared.at(t.mate);c.path.insert(c.path.end(),tail.begin(),tail.end());continue;
            }
            Point head=t.mate<0?t.taps.front().p:t.feed+delta[t.entry];
            auto mark=c.path.size();
            int cells=1+distance(head,t.lastPickup(s.tracks))-int(t.enterOnTap)-int(t.leaveOnTap);
            if(t.enterOnTap)head=head+delta[t.dir];
            for(int i=0;i<cells;i++){
                auto q=head+delta[t.dir]*i;
                auto it=openings.find(b.index(q));
                if(it==openings.end())put(q,t.dir,0,t.tier);
                else{
                    auto& gap=it->second;
                    put(q,t.dir,1,gap.level);
                    put(q+delta[t.dir]*gap.length,t.dir,2,gap.level);
                    i+=gap.length;
                }
            }
            if(!continuations.empty()&&position==continuations.back().first){
                path=continuations.back().second;continuations.pop_back();
            }
            if(t.mate>=0)shared[id].assign(c.path.begin()+mark,c.path.end());
        }
        if(c.continues()){
            append(s.tracks[c.tracks.back()].group);
            if(c.secondOutlet){
                auto& other=s.circuits.at(c.outletPeer).path;
                require(other.size()>=3,"missing collector trunk");
                path->insert(path->end(),other.end()-2,other.end());
            }else{
                if(c.outletPeer>=0)put(c.boundary-delta[c.inward],c.inward,0,c.tier);
                put(s.outlet(c),c.inward,0,c.tier);
            }
        }
    }
    require(job==count,"incomplete routing materialization");
}
using PriceInstallation=function<ChannelQuote(FactoryState&&,Routing&&,int)>;
inline Routing route(const Problem& p,FactoryState& s,Board& b,RouteFeedback& feedback,int rounds=52,
              int effort=5,SearchWork* work=nullptr,const PriceInstallation& price={},const SupplyBranches& forks={},
              const PriceInstallation& facilities={},ChannelWork* replayWork=nullptr){
    Timer pipeTime(work?&work->pipe:nullptr);
    PipePassages passages;
    pipes(p,s,b,price?&passages:nullptr);
    pipeTime.stop();
    vector<Request> jobs;
    for(auto& link:s.collection.links){
        auto& a=s.assets.at(link.from);
        auto& z=s.assets.at(link.to);
        jobs.push_back({b.index(link.start(a)),a.dir,b.index(link.end(z)),z.dir,
                        link.tier,p.hw.count(),-1,0,0});
        feedback.links.emplace_back(link.src,link.dst);
    }
    const auto firstPortJob=jobs.size();
    if(s.network){
        requestNetwork(p,s,b,jobs,feedback.links);
        feedback.indexPorts(s.network->plan,firstPortJob);
    }
    for(auto& c:s.circuits)if(!c.fluid&&!c.network){
        if(c.inletOwner>=0)continue;
        Point last=c.inlet();int prev=c.inward;
        int prior=-1;
        bool connected=c.input>0;
        // Quote each link at its own cut, before comparing surface paths
        // with the allowed underground spans. Keep constrained trunks intact.
        BeltCut cut{c.input,c.output};
        bool variable=!c.through&&!c.expedited&&!c.laneSupply&&!c.opposedOutput;
        bool both=c.input>0;
        for(int id:c.tracks){
            auto& t=s.tracks[id];
            if(t.ordered||t.mate>=0||t.bus>=0)variable=false;
            for(auto& u:t.taps){
                if(u.relay>=0||u.buffer>=0)variable=false;
                if(u.amount>0)both=false;
                else cut.demand+=peakRate(p,s,u);
            }
        }
        int exitGrade=1;
        vector<pair<size_t,const ForkSite*>> continuations;
        size_t position=0;
        for(int id:c.physicalStops()){
            auto& t=s.tracks[id];
            int grade=c.tier,branchGrade=c.tier,nextGrade=1;
            if(variable){
                double consumed=0;
                for(auto& u:t.taps){
                    if(u.amount>0)cut.supply+=peakRate(p,s,u);
                    else consumed+=peakRate(p,s,u);
                }
                // A routed endpoint can own the first or last tap. Budget
                // the whole row there, including hand advance on bulk arms.
                auto endpoint=[&](const Tap& u){
                    if(u.arm<0)return 1;
                    return s.assets.at(u.arm).requiredGrade(p.hw,c.key,peakRate(p,s,u),both&&u.amount<0,c.tier);
                };
                int row=cut.grade(p,c,both);
                int first=t.enterOnTap?endpoint(t.taps.front()):1;
                grade=max({exitGrade,row,first});
                branchGrade=max(first,BeltCut{consumed,consumed}.grade(p,c,both));
                if(t.leaveOnTap)nextGrade=max(row,endpoint(t.taps.back()));
                cut.demand-=consumed;
            }
            for(auto& [_,site]:forksAt(forks,id)){
                const auto* fork=&site;
                require(connected,"missing trunk supply");
                // The two outputs have distinct starting cells. The main
                // line continues to the next stop without visiting the leaf.
                jobs.push_back({b.index(last),prev,b.index(fork->input()),fork->dir,grade,p.hw.count(),-1,0,0});
                feedback.links.emplace_back(prior,id);
                continuations.emplace_back(position+fork->count,fork);
                last=fork->takeoff();prev=fork->dir;prior=-1;
                if(fork->count==1)grade=branchGrade;
            }
            if(connected){
                jobs.push_back({b.index(last),prev,b.index(t.start()),t.heading(),grade,p.hw.count(),-1,0,0});
                feedback.links.emplace_back(prior,id);
            }
            last=t.end();prev=t.dir;connected=true;
            prior=id;exitGrade=nextGrade;
            ++position;
            if(!continuations.empty()&&position==continuations.back().first){
                // The takeoff also owns the next trunk leg. A through
                // outlet has no destination station to identify that net.
                auto& branch=*continuations.back().second;
                last=branch.onward();prev=branch.dir;exitGrade=1;
                continuations.pop_back();
            }
        }
        if(c.continues()){
            jobs.push_back({b.index(last),prev,b.index(c.outletPeer<0?s.outlet(c)-delta[c.inward]:c.approach()),c.approachDir(),c.tier,p.hw.count(),-1,0,0});
            feedback.links.emplace_back(prior,-1);
        }
    }
    Routing report;
    if(price)for(auto [src,dst]:feedback.links){
        const Track* t=src>=0?&s.tracks[src]:nullptr;
        passages.access.reversible.push_back(t&&t->leaveOnTap&&!t->enterOnTap&&t->mate<0&&
            !t->ordered&&t->taps.size()==1&&b.index(t->end())==jobs[passages.access.reversible.size()].a);
    }
    vector<int> locks;
    s.collection.tunnels(s.assets,[&](int id,int,int length){
        const auto& a=s.assets[id];
        int base=(1+a.dir%2+2*(p.hw.grades.at(a.name)-1))*b.n;
        for(int k=0;k<=length;++k)locks.push_back(base+b.index(a.p+delta[a.dir]*k));
    });
    for(auto& c:s.circuits)if(c.input&&!c.fluid&&c.span>1&&c.inletOwner<0){
        int base=(1+c.inward%2+2*(c.tier-1))*b.n;
        for(int x=0;x<=c.span;x++)locks.push_back(base+b.index(c.boundary+delta[c.inward]*x));
    }
    // A tap used as a global endpoint belongs to its maze request. Only
    // release strip interiors whose two mouths remain under row ownership.
    vector<Crossing> gaps;
    for(auto& t:s.tracks)if(t.dir>=0&&t.mate<0){
        for(int j=1;j<int(t.taps.size());++j){
            Point a=t.taps[j-1].p,z=t.taps[j].p;
            bool underField=t.taps[j-1].bridges(t.taps[j]);
            if(t.tunnel(a,z)||underField){
                int inset=underField?0:1;
                int len=distance(a,z)-2*inset,grade=t.tier;
                while(grade<=p.hw.count()&&p.hw.channels.span[grade]<len)++grade;
                if(grade>p.hw.count())throw Blocked("arm crossing span",t.group,t.key);
                gaps.push_back({b.index(a+delta[t.dir]*inset),t.dir,len,t.tier,grade,true});
                continue;
            }
            // Keep side-loaded receiver belts on the surface. A tunnel
            // mouth at the deposit would sever the sorted branch.
            if(t.taps[j-1].sorted>=0)a=a+delta[t.dir];
            if(t.taps[j].sorted>=0)z=z-delta[t.dir];
            if(t.enterOnTap&&j==1)a=a+delta[t.dir];
            if(t.leaveOnTap&&j+1==int(t.taps.size()))z=z-delta[t.dir];
            int len=distance(a,z);
            if(len<2||len>p.hw.channels.reach)continue;
            gaps.push_back({b.index(a),t.dir,len,t.tier});
            for(int k=1;k<len;++k)b.wall[b.index(a+delta[t.dir]*k)]=0;
        }
    }
    vector<Step> steps;
    vector<int> ends(jobs.size());
    array<int,4> stats{};
    // The joint exchange calls the live installation evaluator. Even an
    // identical maze can have a different quote with another power grid.
    auto* saved=fcc::reuseEnabled()&&work&&!facilities&&!jobs.empty()&&!(price&&p.hw.channels.quoted)?&work->solved:nullptr;
    if(saved&&saved->matches(b,rounds,effort,jobs,locks,gaps)){
        steps=saved->steps;ends=saved->ends;gaps=saved->solved;
        stats=saved->stats;feedback.failure=saved->history;
        ++work->solvedHits;
        work->channels.work.replayed+=saved->charge;
        work->channels.lookups+=jobs.size();
        work->channels.reused+=jobs.size();
    }else if(!jobs.empty()||!gaps.empty()){
        RouteFacts facts{b.w,b.wall,jobs,locks,gaps};
        if(work&&work->conflicts.rejects(p.hw.channels,facts,feedback.failure)){
            feedback.reused=true;
            auto& proof=feedback.failure;
            feedback.disconnected=proof.job>=0;
            feedback.hot.push_back(b.point(feedback.disconnected?jobs[proof.job].a:proof.forcedResource));
            throw Blocked(feedback.disconnected?"routing access":"routing congestion");
        }
        vector<int> guides;
        if(!jobs.empty()&&p.guidance!=Guidance::Off){
            Timer labelTime(work?&work->guide:nullptr);
            size_t dim=4ULL*b.n;
            guides.resize(dim*jobs.size());
            guide::Grid board{b.wall.data(),b.w,p.hw.channels.reach};
            int count=int(jobs.size());
            if(p.guidance==Guidance::CPU)compute::reverseLabels(board,b.n,jobs.data(),count,guides.data());
#ifdef FCC_CUDA
            else{
                // Replay and standalone row construction do not have a cache.
                guide::CudaWorkspace local;
                auto& gpu=work&&work->cuda?*work->cuda:local;
                gpu.run(board,b.n,jobs.data(),count,guides.data());
                if(&gpu==&local)gpu.close();
                if(p.compareGuides){
                    vector<int> reference(guides.size());
                    guide::cpu(board,b.n,jobs.data(),count,reference.data());
                    require(reference==guides,"CPU and CUDA reverse distances differ");
                }
            }
#endif
            if(work)work->guideJobs+=count;
            for(int j=0;j<count;++j)if(guides[dim*j+4*jobs[j].a+jobs[j].h]==guide::unreachable){
                if(work)++work->guidePrunes;
                feedback.disconnected=true;
                feedback.failure.job=j;feedback.hot.push_back(b.point(jobs[j].a));
                if(work)feedback.learned=work->conflicts.remember(p.hw.channels,facts,feedback.failure,true);
                throw Blocked("routing access");
            }
        }
        Timer routingTime(work?&work->detail:nullptr);
        steps.resize(4*b.n);
        auto initial=saved?gaps:vector<Crossing>{};
        auto assess=[&](const vector<ChannelPath>& paths,const vector<Crossing>& open,int leg,const PriceInstallation& visit){
            Routing trial;
            FactoryState next=s;
            auto tiles=[&](int j)->const vector<Step>&{return paths.at(j).tiles;};
            installPaths(p,next,b,open,tiles,jobs,feedback,trial,forks,passages);
            return visit(move(next),move(trial),leg);
        };
        QuoteRoutes ordinary=[&](auto& paths,auto& open,int leg){
            if(leg>=originalRoute)return assess(paths,open,leg,price);
            try{return assess(paths,open,leg,price);}
            catch(const Blocked&){return ChannelQuote{};}
        };
        QuoteRoutes extra;
        if(facilities)extra=[&](auto& paths,auto& open,int leg){
            try{return assess(paths,open,leg,facilities);}
            catch(const Blocked&){return ChannelQuote{};}
        };
        auto before=saved?work->channels.work.logical():0;
        int res=routeChannels(b.w,b.n,b.wall.data(),locks.data(),int(locks.size()),jobs.data(),int(jobs.size()),rounds,
                      5+8*effort,steps.data(),int(steps.size()),ends.data(),stats.data(),
                      &feedback.failure,&gaps,work?&work->channels:nullptr,guides.empty()?nullptr:guides.data(),
                      p.hw.channels,price&&!jobs.empty()?&report.exchange:nullptr,ordinary,&passages.access,replayWork,extra);
        routingTime.stop();
        require(res!=-3,"channel solver resource error");
        if(res<0){
            if(work&&feedback.fixedConflict())
                feedback.learned=work->conflicts.remember(p.hw.channels,facts,feedback.failure,false);
            // Decode padded layer resources here. A raw routing index
            // has no geometric meaning after the next resize.
            if(res==-1)feedback.hot.push_back(b.point(stats[3]));
            else for(int r:feedback.failure.resources)feedback.hot.push_back(b.point(r%b.n));
            Point q=b.point(stats[3]);int closest=INT_MAX,g=-1;string net;
            for(auto& t:s.tracks)for(auto& tap:t.taps)if(distance(q,tap.p)<closest){
                closest=distance(q,tap.p);g=t.group;net=t.key;
            }
            if(feedback.failure.workLimited)throw Blocked("routing work limit",g,net);
            throw Blocked(res==-1?"routing access":"routing congestion",g,net);
        }
        if(saved){
            saved->charge=work->channels.work.logical()-before;
            saved->width=b.w;saved->rounds=rounds;saved->effort=effort;
            saved->wall=b.wall;saved->jobs=jobs;saved->locks=move(locks);
            saved->initial=move(initial);saved->solved=gaps;
            saved->steps.assign(steps.begin(),steps.begin()+res);saved->ends=ends;
            saved->stats=stats;saved->history=feedback.failure;
        }
    }
    report.record(stats.data(),feedback.failure);
    if(!feedback.failure.contention.empty()){
        // A path hit belongs to one job, even when both endpoints
        // are physical production stops.
        auto& occupied=feedback.failure.contention;
        for(size_t i=0;i<occupied.size();++i)if(occupied[i]){
            auto [a,z]=feedback.links.at(i);
            // A device-to-device corridor occupies one routing job. Its
            // material is known, but it has no movable machine endpoint.
            auto& key=a>=0||z>=0?s.tracks.at(a>=0?a:z).key:
                      s.network->streams.at(i-firstPortJob).begin()->first;
            report.contention[key]+=occupied[i];
        }
    }
    auto tiles=[&](int job){
        int begin=job?ends.at(job-1):0;
        return span<const Step>(steps.data()+begin,ends.at(job)-begin);
    };
    installPaths(p,s,b,gaps,tiles,jobs,feedback,report,forks,passages);
    return report;
}
}
