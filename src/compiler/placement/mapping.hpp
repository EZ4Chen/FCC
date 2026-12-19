#pragma once
#include "search/state.hpp"
#include "routing/transfer.hpp"
#include "placement/beacons.hpp"
#include "routing/inputs.hpp"
#include "routing/lanes.hpp"
#include "routing/direct.hpp"

namespace physical {

// Mapping keeps machine identity and workload independent of the physical rows.
// A device used in a direct pair must no longer emit the same flow onto a belt.
struct Row {
    vector<int> devices;
    vector<int> suppliers;
    string via;
    vector<Shipment> edges;
    bool coupled()const{return !edges.empty()&&devices.size()!=suppliers.size();}
};

// Stable machine ids, never transient bank indices. A cut starts a new
// row at a device. A released sink is served by a belt instead of direct arms.
struct Topology {
    map<int,string> transfers,faces;
    map<int,vector<int>> sockets;
    BeaconExclusions avoid;
    auto operator<=>(const Topology&) const = default;
};
struct Partition : Topology {
    set<int> cuts,released,spaced,gathered;
    int directSink=-1;
    string directKey,feedKey;
    vector<int> feedOrder;
    string powerPrototype;
    bool tailQuota=false,balanced=false,beaconRows=false,fluidRows=false,headerInlet=false;
    auto operator<=>(const Partition&) const = default;
};
struct Netlist {
    vector<double> load;
    vector<Row> rows;
    map<string,int> consumers;
    map<string,double> carried;
    vector<int> stationOrder()const{
        vector<int> ids;
        for(auto& row:rows)for(size_t i=0;i<max(row.devices.size(),row.suppliers.size());++i){
            if(i<row.suppliers.size())ids.push_back(row.suppliers[i]);
            if(i<row.devices.size())ids.push_back(row.devices[i]);
        }
        return ids;
    }
    static const Pin& pin(const Problem& p,int id,const string& key){
        auto& pins=p.module(id).pins;
        auto it=ranges::find(pins,key,&Pin::key);
        require(it!=pins.end(),"unknown device pin "+key);
        return *it;
    }
    double rate(const Problem& p,int id,const string& key)const{
        return pin(p,id,key).amount*load[id];
    }
    // A catalyst appears on two sockets of the same machine. The net
    // identifies the shared pipe, the socket identifies the signed flow.
    double fluidRate(const Problem& p,int id,const Pin& face)const{
        auto& pins=p.module(id).pins;
        auto it=ranges::find_if(pins,[&](const Pin& t){
            return t.fluid&&t.slot==face.slot&&t.key==face.key;
        });
        require(it!=pins.end(),"unknown fluid socket "+face.key);
        return it->amount*load[id];
    }
    // Walk the two ordered supply/demand intervals. Each non-empty
    // intersection becomes one transfer, including both sides of a
    // producer split. Independent connected components can move separately.
    bool connectRows(const Problem& p,const Module& source,const Module& sink,const string& key){
        if(source.count==sink.count||consumers.at(key)!=sink.count||
           !source.draw.empty()||!sink.draw.empty()||!source.charge.empty()||!sink.charge.empty())return false;
        for(auto* mod:{&source,&sink})for(auto& pin:mod->pins)if(pin.fluid)return false;
        int parts=gcd(source.count,sink.count),n=source.count/parts,m=sink.count/parts;
        if(max(n,m)>p.limit)return false;
        double supply=rate(p,source.first,key),demand=-rate(p,sink.first,key);
        if(abs(n*supply-m*demand)>eps||min(supply,demand)>p.moves.upper+eps)return false;
        for(int part=0;part<parts;++part){
            Row row{{},{},key};
            for(int i=0;i<n;++i)row.suppliers.push_back(source.first+part*n+i);
            for(int j=0;j<m;++j)row.devices.push_back(sink.first+part*m+j);
            int i=0,j=0;
            while(i<n&&j<m){
                double a=(i+1)*supply,b=(j+1)*demand;
                double amount=min(a,b)-max(i*supply,j*demand);
                require(amount>eps,"empty direct connection");
                row.edges.push_back({key,row.suppliers[i],row.devices[j],amount});
                if(a<=b+eps)++i;
                if(b<=a+eps)++j;
            }
            rows.push_back(move(row));
        }
        return true;
    }
    explicit Netlist(const Problem& p,const Partition& choice={}){
        for(auto& m:p.modules){
            load.insert(load.end(),m.count,m.crafts/m.count);
            for(auto& [key,_]:m.draw)consumers[key]+=m.count;
            for(auto& x:m.pins)if(x.amount<0){
                if(!m.draw.contains(x.key))consumers[x.key]+=m.count;
                if(!x.fluid&&p.boundary.at(x.key)==0)carried[x.key]-=x.amount*m.crafts;
            }
        }
        vector<bool> mapped(p.owner.size());
        // Pair a wide, internal stream before committing to a belt count.
        // Each supplier row has a lower bound from the capacity of its remaining
        // devices and an upper bound from both machines in each pair.
        vector<const Module*> priority;
        for(auto& mod:p.modules)priority.push_back(&mod);
        if(choice.directSink>=0){
            auto first=ranges::find_if(priority,[&](auto m){return m->first==choice.directSink;});
            require(first!=priority.end(),"unknown direct receiver");
            rotate(priority.begin(),first,first+1);
        }
        for(auto* receiver:priority){
            auto& sink=*receiver;
            if(p.separate(sink)||sink.single||sink.beaconCount>4||sink.pins.size()>3||mapped[sink.first]||choice.released.contains(sink.first))continue;
            for(auto& x:sink.pins){
                if(sink.first==choice.directSink&&x.key!=choice.directKey)continue;
                double need=-x.amount*sink.crafts;
                if(need<=eps||p.boundary.at(x.key)!=0||x.fluid||p.retention.contains(x.key))continue;
                struct Source {const Module* m; double unit; int n; double lo,hi;};
                vector<Source> src;
                int total=0;
                for(auto& a:p.modules)if(!p.separate(a)&&!a.single&&a.beaconCount<=4&&a.size==sink.size&&a.pins.size()<=3&&!mapped[a.first]&&a.first!=sink.first)
                    for(auto& o:a.pins)if(o.key==x.key&&o.amount>0){
                        src.push_back({&a,o.amount,0,0,0});total+=a.count;
                    }
                if(src.size()==1&&connectRows(p,*src.front().m,sink,x.key)){
                    for(auto m:{src.front().m,&sink})fill_n(mapped.begin()+m->first,m->count,true);
                    carried[x.key]-=need;
                    break;
                }
                if(total<sink.count)continue;
                // Even a narrow stream needs no belt when every producer and
                // consumer can be matched one-to-one with no other consumer.
                if(need<=p.hw.lane(x.key)+eps&&(total!=sink.count||consumers.at(x.key)!=sink.count))continue;
                int left=sink.count;
                for(auto& a:src){a.n=sink.count*a.m->count/total;left-=a.n;}
                stable_sort(src.begin(),src.end(),[&](auto& a,auto& b){
                    return sink.count*a.m->count%total>sink.count*b.m->count%total;
                });
                for(int i=0;i<left;i++)++src[i].n;
                double lo=0,hi=0;
                bool ok=true;
                for(auto& a:src){
                    double available=a.m->crafts*a.unit,cap=a.unit*a.m->cap;
                    a.lo=max(0.,available-(a.m->count-a.n)*cap);
                    a.hi=min(available,a.n*min({cap,-x.amount*sink.cap,p.moves.upper}));
                    if(a.lo>a.hi+eps)ok=false;
                    lo+=a.lo;hi+=a.hi;
                }
                if(!ok||need<lo-eps||need>hi+eps)continue;
                double t=hi-lo>eps?clamp((need-lo)/(hi-lo),0.,1.):0;
                auto flow=[&](auto& a){return a.lo+(a.hi-a.lo)*t;};
                for(auto& a:src)if((a.n&&flow(a)<eps)||
                    (a.n<a.m->count&&a.m->crafts*a.unit-flow(a)<eps))ok=false;
                // A direct arm occupies one face. All remaining pins must
                // fit on the opposite face, including extra high-flow taps.
                auto fits=[&](const Module& m){
                    int slots=0;
                    for(auto& pin:m.pins)if(pin.key!=x.key){
                        double q=abs(pin.amount)*m.crafts/m.count;
                        double unit=p.hw.adjustable?p.hw.limit(1,pin.key):min(p.hw.limit(1,pin.key),4.8);
                        slots+=int(ceil(q/unit-1e-9));
                    }
                    return slots<=m.size;
                };
                if(!ok||!fits(sink)||ranges::any_of(src,[&](auto& a){return !fits(*a.m);}))continue;
                Row r{{},{},x.key};
                int j=sink.first;
                for(auto& a:src){
                    double q=flow(a);
                    for(int k=0;k<a.m->count;++k){
                        int i=a.m->first+k;
                        if(k>=a.n){load[i]=(a.m->crafts-q/a.unit)/(a.m->count-a.n);continue;}
                        load[i]=q/(a.unit*a.n);load[j]=q/(-x.amount*a.n);
                        mapped[i]=mapped[j]=true;
                        r.edges.push_back({x.key,i,j,q/a.n});
                        r.devices.push_back(j++);r.suppliers.push_back(i);
                    }
                }
                carried[x.key]-=need;
                rows.push_back(move(r));break;
            }
        }
        if(choice.directSink>=0&&(rows.empty()||rows.front().via!=choice.directKey||
           rows.front().devices.front()!=choice.directSink))throw Blocked("direct transfer unavailable",-1,choice.directKey);
        // If only the last machine needs a fractional load, one meter can
        // enforce the whole delivery rate. Direct pairs already have per-arm
        // assignments. Keep their allocation and all Planner totals intact.
        if(choice.tailQuota){
            require(p.quota&&p.pace==1,"tail metering requires exact delivery pacing");
            for(auto& m:p.modules){
                double tail=m.crafts-(m.count-1)*m.cap;
                if(m.count<2||tail<=eps||tail>=m.cap-eps)continue;
                if(!ranges::any_of(m.pins,[&](auto& pin){
                    return pin.amount>0&&p.boundary.at(pin.key)<0;
                }))continue;
                auto first=mapped.begin()+m.first;
                if(find(first,first+m.count,true)!=first+m.count)continue;
                fill_n(load.begin()+m.first,m.count-1,m.cap);
                load[m.first+m.count-1]=tail;
            }
        }
        InletPlan::loadTails(p,mapped,load);
        // Coalesce equal physical interfaces even when speed or productivity
        // differs. Retain each original device's load and per-craft quantities.
        map<vector<string>,int> types;
        for(int i=0;i<int(mapped.size());i++)if(!mapped[i]){
            auto& m=p.module(i);
            vector<string> sig{m.name,m.recipe};
            for(auto& x:m.pins)sig.push_back((x.amount<0?"-":"+")+x.key+
                                            (x.fluid?to_string(x.slot):""));
            if(p.sortQualities)for(auto& [item,parts]:m.rolls)
                for(auto& [grade,_]:parts)sig.push_back("quality:"+item+"/"+grade);
            sort(sig.begin()+2,sig.end());
            if(m.beacon>=0)sig.push_back("beacon:"+to_string(m.beacon)+"/"+to_string(m.beaconCount));
            auto [it,inserted]=types.try_emplace(sig,int(rows.size()));
            if(inserted)rows.emplace_back();
            rows[it->second].devices.push_back(i);
        }
    }
};

struct Pose {
    Point pos{};
    int turn=0;
    set<int> reverse;
    bool operator==(const Pose&) const = default;
};
struct Bank {
    Point size{};
    vector<Point> serviceStrip;
    vector<pair<int,Machine>> devices;
    vector<Asset> assets;
    vector<Track> tracks;
    vector<Direct> direct;
    vector<SortingStage> sorters;
    Collection collection;
    vector<Tap> deposits;
    vector<ChargeSite> charges;
    const Machine& device(int id)const{
        auto it=ranges::find(devices,id,&pair<int,Machine>::first);
        require(it!=devices.end(),"machine outside bank");
        return it->second;
    }
    // Two independently fed rows can face the same strip of towers.
    // Intersect only identical tower footprints, never move a tap through
    // a beacon. Assignment, routing and power are recomputed for the pair.
    bool shareEdge(const Problem& p,const Bank& next){
        if(p.beacons.empty()||devices.empty()||next.devices.empty()||size.y!=next.size.y||
           !charges.empty()||!next.charges.empty()||tracks.size()+next.tracks.size()>=32)return false;
        int type=p.module(next.devices.front().first).beacon;
        if(type<0)return false;
        int side=p.beacons[type].side;
        auto edge=[&](const Bank& b,bool right){
            set<pair<int,int>> strip;
            auto inside=[&](int x,int z=1){return right?x+z>b.size.x-side:x<side;};
            for(auto& [id,m]:b.devices)if(inside(m.origin.x,p.module(id).size))return decltype(strip){};
            for(auto& a:b.assets)if(inside(a.p.x,p.hw.side(a.name))){
                if(a.beacon<0||p.hw.side(a.name)!=side||a.p.x!=(right?b.size.x-side:0))return decltype(strip){};
                strip.emplace(a.p.y,a.beacon);
            }
            for(auto& t:b.tracks){
                for(auto& u:t.taps)if(inside(u.p.x))return decltype(strip){};
                for(auto q:t.manifold)if(inside(q.x))return decltype(strip){};
                if(t.mate>=0&&inside(t.feed.x))return decltype(strip){};
            }
            return strip;
        };
        auto row=edge(next,false);
        if(row.empty()||edge(*this,true)!=row)return false;
        append(p,next,{{size.x-side,0}},true);
        return true;
    }
    Point box(int turn)const{return (turn%2!=0)?Point{size.y,size.x}:size;}
    Point position(const Pose& pose,Point q)const{
        return pose.pos+rotateBy(q,pose.turn)-corner(size,pose.turn);
    }
    Asset placed(const Problem& p,Asset a,const Pose& pose)const{
        int side=p.hw.side(a.name);
        Point original=a.p;
        a.p=position(pose,a.p)+corner({side,side},pose.turn);
        if(p.hw.twoTiles(a.name)){
            Point tail=position(pose,secondCell(original,a.dir));
            a.p={min(a.p.x,tail.x),min(a.p.y,tail.y)};
        }
        a.dir=(a.dir+pose.turn)%4;
        a.stroke=a.stroke.rotate(pose.turn);
        return a;
    }
    Machine placed(const Problem& p,int id,const Machine& m,const Pose& pose)const{
        auto extent=p.module(id).extent(m.turn);
        return {position(pose,m.origin)+corner(extent,pose.turn),(m.turn+pose.turn)%4,m.load,m.hits};
    }
    Track placed(Track t,const Pose& pose,int offset,int first)const{
        if(t.dir>=0){
            if(t.mate>=0){
                t.mate+=first;t.feed=position(pose,t.feed);t.entry=(t.entry+pose.turn)%4;
            }
            t.dir=(t.dir+pose.turn)%4;
        }
        if(t.mate<0&&t.entry>=0)t.entry=(t.entry+pose.turn)%4;
        for(auto& tap:t.taps){
            tap.p=position(pose,tap.p);
            if(tap.arm>=0)tap.arm+=offset;
            if(tap.chest>=0)tap.chest+=offset;
            if(tap.buffer>=0)tap.buffer+=offset;
            if(tap.relay>=0)tap.relay+=offset;
            if(tap.sorted>=0)tap.sorted+=offset;
        }
        for(auto& q:t.manifold)q=position(pose,q);
        t.bypass=rotateBy(t.bypass,pose.turn);
        return t;
    }
    void append(const Problem& p,const Bank& next,Pose pose,bool sharedEdge=false){
        for(auto q:next.serviceStrip)serviceStrip.push_back(next.position(pose,q));
        require(next.deposits.empty(),"cannot join a bank with external storage");
        int offset=int(assets.size()),first=int(tracks.size());
        for(auto& [id,m]:next.devices)devices.emplace_back(id,next.placed(p,id,m,pose));
        // Towers follow all indexed arms, so removing an identical edge
        // tower leaves every track and direct transfer index intact.
        for(auto& a:next.assets)if(!(sharedEdge&&a.beacon>=0&&a.p.x==0))
            assets.push_back(next.placed(p,a,pose));
        for(auto d:next.direct){d.arm+=offset;direct.push_back(move(d));}
        for(auto& stage:next.sorters)sorters.push_back(stage.shifted(offset));
        collection.append(next.collection,offset);
        for(auto site:next.charges){
            for(auto& a:site.equipment)a=next.placed(p,move(a),pose);
            charges.push_back(move(site));
        }
        for(auto& t:next.tracks)tracks.push_back(next.placed(t,pose,offset,first));
        auto end=pose.pos+next.box(pose.turn);
        size={max(size.x,end.x),max(size.y,end.y)};
    }
    void bind(const Problem& p,FactoryState& s,int group,const Pose& pose)const{
        for(auto q:serviceStrip)s.serviceStrip.push_back(position(pose,q));
        for(auto& [id,m]:devices)s.machines[id]=placed(p,id,m,pose);
        int offset=int(s.assets.size()),first=int(s.tracks.size());
        for(auto& a:assets)s.assets.push_back(placed(p,a,pose));
        for(auto a:direct){a.arm+=offset;s.direct.push_back(move(a));}
        for(auto& stage:sorters)s.sorters.push_back(stage.shifted(offset));
        s.collection.append(collection,offset);
        for(auto drop:deposits){
            drop.p=position(pose,drop.p);
            drop.chest+=offset;drop.arm+=offset;
            s.deposits.push_back(drop);
        }
        for(auto& t:tracks){
            s.tracks.push_back(placed(t,pose,offset,first));
            s.tracks.back().group=group;
        }
    }
};

// Put a service strip between complete machines. The distance to
// consecutive strips is bounded by the supply width of a pole.
struct SupplySpacing {
    int first,pitch,width;
    SupplySpacing(const Hardware& hw,int size,int count,const string& prototype={}){
        auto& pole=*ranges::max_element(hw.supply(prototype),{},&Hardware::Pole::radius);
        // Only the covered tiles outside the pole can host consumers.
        int reach=max(0,int(floor(pole.radius-(pole.size-1)*.5+eps)));
        int span=max(1,2*(reach/size));
        int strips=(count+span-1)/span;
        pitch=(count+strips-1)/strips;
        first=max(1,pitch/2);
        width=pole.size;
    }
    int offset(int machine)const{
        return machine<first?0:width*(1+(machine-first)/pitch);
    }
};

struct Mapping {
    // Only a non-default socket assignment needs a private view. All
    // placement, flow checks and replay must see that same set of boxes.
    static unique_ptr<Problem> bindPorts(const Problem& base,const Partition& choice){
        if(choice.sockets.empty())return {};
        auto selected=make_unique<Problem>(base);
        for(auto& [id,slots]:choice.sockets){
            require(id>=0&&id<int(base.owner.size()),"unknown fluid machine");
            auto& m=selected->modules[base.owner[id]];
            require(id==m.first&&slots.size()==m.candidates.size()&&slots!=m.slots()&&
                    m.match(slots)==slots,"invalid fluid socket assignment");
            m.bind(slots);
        }
        return selected;
    }
    unique_ptr<Problem> selectedPorts;
    const Problem& p;
    Netlist graph;
    InletPlan feeds;
    DirectSites direct;
    vector<Bank> banks;
    vector<Collection::Link> streams;
    int clearance;
    bool balanced;
    map<int,string> requested,transfers,faces;
    vector<Alternative> alternatives;
    void portChoices(const Problem& base){
        for(auto& m:p.modules){
            if(m.candidates.empty())continue;
            auto current=m.slots();
            auto original=base.module(m.first).slots();
            set<vector<int>> seen;
            for(int i=0;i<int(m.candidates.size());++i)for(int j:m.candidates[i]){
                if(m.ports[j].slot==current[i])continue;
                auto preferred=current;
                preferred[i]=m.ports[j].slot;
                auto next=m.match(move(preferred),i);
                if(next.empty()||!seen.insert(next).second)continue;
                if(next==original)next.clear();
                alternatives.push_back({m.first,{},Alternative::Sockets,move(next)});
            }
        }
    }
    // The first choice is a starting point. Keep other ways to serve the
    // same device available to a separate, fully routed search branch.
    string transfer(int id,const vector<string>& modes){
        if(modes.size()==1)return modes.front();
        // A specific machine-side decision fully identifies the local path.
        if(auto it=transfers.find(id);it!=transfers.end()&&it->second=="local")transfers.erase(it);
        auto it=requested.find(id);
        auto& selected=it==requested.end()?modes.front():it->second;
        if(ranges::find(modes,selected)==modes.end())throw Blocked(Conflict::Interface,"unavailable transfer",-1,p.module(id).key);
        if(transfers.emplace(id,selected).second){
            // Visit the other local paths before changing the whole feed.
            // In a single-start budget there may be only one remap.
            auto pos=ranges::find_if(alternatives,[&](auto& option){return option.first==id;});
            for(auto& mode:modes)if(mode!=selected)pos=next(alternatives.emplace(pos,id,mode));
        }
        return selected;
    }
    vector<int> pairBeacons(int depth,const Partition& choice);
    void pairFluids(vector<int>& paired,int depth,const Partition& choice);
    optional<Bank> recycleRow(const Row& row,int first,int n,bool narrow)const;
    Bank discharge(int id);
    bool collect(const Row& row,int depth,const Partition& choice,bool opposed);
    optional<Bank> stageTransfers(int id,const vector<string>& keys)const;
    void addCharge(Bank& b,int id,const string& key,int amount,int f,Point hand,Point box,Point marker,Point end)const{
        const Hardware::Arm* arm=nullptr;
        for(auto& a:p.hw.arms)if(!a.full&&a.covers(1)&&a.filters>0&&(!p.requester||a.wire>=sqrt(1.25))){
            if(!arm||tuple{a.weight,-a.rate,a.name}<tuple{arm->weight,-arm->rate,arm->name})arm=&a;
        }
        require(arm!=nullptr,"startup requires a filtered inserter with enough circuit reach");
        Asset sign{marker,"constant-combinator",f,0,key};
        if(p.requester){
            sign={{min(marker.x,end.x),min(marker.y,end.y)},"decider-combinator",f,0,key};
        }
        b.charges.push_back({id,amount,key,{Asset::straight(hand,{arm,1},f,key,1),
                                          Asset{box,p.starterBox(),0,0,key},move(sign)}});
    }
    // A thermal row has a continuous steam side. The perpendicular
    // water taps sit between boilers, with fuel delivered from behind.
    // Coordinates always refer to the actual, unrotated fluid boxes.
    Bank thermalRow(const Row& row,int first,int count)const{
        auto& m=p.module(row.devices[first]);
        bool boiler=!m.fuel.empty()||m.heatSocket.has_value();
        auto dim=m.dimensions;
        int pitch=dim.x+int(boiler);
        Bank b;
        b.size={pitch*count+int(boiler),dim.y+(m.heatSocket?2:boiler?3:1)};
        int top=0;
        for(auto& pin:m.pins)if(pin.fluid){
            auto q=m.face(pin.slot,0);
            if(q.y<0)top=1;
            if(boiler?(pin.amount>0?q.y!=-1:q.x!=-1&&q.x!=dim.x):(q.y!=-1&&q.y!=dim.y))
                throw Blocked("unsupported thermal port arrangement",-1,pin.key);
        }
        for(int j=0;j<count;++j){
            int id=row.devices[first+j];
            auto pos=Point{pitch*j+int(boiler),top};
            b.devices.push_back({id,{pos,0,graph.load[id]}});
            if(m.heatSocket)b.assets.push_back({pos+*m.heatSocket,"heat-pipe",0,0,{}});
        }
        for(auto& pin:m.pins){
            auto& t=b.tracks.emplace_back(Track{pin.key,-1,pin.fluid?-1:1,0,{}});
            for(auto& [id,d]:b.devices){
                if(pin.fluid){
                    auto q=d.origin+m.face(pin.slot,0);
                    t.taps.push_back({id,q,graph.fluidRate(p,id,pin),-1});
                }else{
                    require(pin.key==m.fuel&&pin.amount<0,"unexpected thermal solid product");
                    auto arm=d.origin+Point{dim.x/2,dim.y};
                    double q=graph.rate(p,id,pin.key);
                    t.taps.push_back({id,arm+delta[2],q,int(b.assets.size())});
                    b.assets.push_back(Asset::straight(arm,p.hw.pick(pin.key,q,1),2,pin.key));
                }
            }
        }
        return b;
    }
    Mapping(const Problem& prob,int depth,bool opposed=false,int gap=2,const Partition& choice={},
            DirectSites::Cache* sites=nullptr)
        :selectedPorts(bindPorts(prob,choice)),p(selectedPorts?*selectedPorts:prob),
         graph(p,choice),feeds(p,graph.load,graph.stationOrder(),choice.feedKey,choice.feedOrder),
         direct{p,sites},clearance(max(1,gap)),balanced(choice.balanced),requested(choice.transfers){
        portChoices(prob);
        try{
            buildRows(depth,opposed,gap,choice);
        }catch(Blocked& e){
            e.alternatives=move(alternatives);
            throw;
        }
    }
    void buildRows(int depth,bool opposed,int gap,const Partition& choice){
        vector<int> paired;
        if(choice.beaconRows&&!p.beacons.empty())paired=pairBeacons(min(p.limit,depth),choice);
        if(choice.fluidRows)pairFluids(paired,min(p.limit,depth),choice);
        for(auto& row:graph.rows)try{
            int begin=paired.empty()?0:paired[row.devices.front()];
            if(begin==int(row.devices.size()))continue;
            auto& m=p.module(row.devices.front());
            if(!begin&&collect(row,min(depth,p.limit),choice,opposed))continue;
            if(p.separate(m))throw Blocked("quality sorting unavailable",-1,m.key);
            if(!m.ejection&&ranges::count_if(m.pins,[](auto& pin){return !pin.fluid;})>6&&
               ranges::count_if(m.pins,[](auto& pin){return pin.amount>0&&!pin.fluid;})>1)
                throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
            if(m.ejection){
                for(;begin<int(row.devices.size());++begin){
                    auto b=discharge(row.devices[begin]);
                    bindInlets(b);
                    if(!placeBeacons(p,b,choice.avoid,opposed))throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
                    banks.push_back(move(b));
                }
                continue;
            }
            if(m.thermal){
                while(begin<int(row.devices.size())){
                    int n=min({depth,p.limit,int(row.devices.size())-begin});
                    for(int j=1;j<n;++j)if(choice.cuts.contains(row.devices[begin+j]))n=j;
                    for(auto& pin:m.pins){
                        double cap=pin.fluid?fluidPortRate:p.hw.capacity(pin.key,p.maxTier,true);
                        double rate=abs(graph.rate(p,row.devices[begin],pin.key));
                        if(rate*n>cap+eps)n=max(1,int((cap+eps)/rate));
                    }
                    auto b=thermalRow(row,begin,n);
                    bindInlets(b);
                    banks.push_back(move(b));begin+=n;
                }
                continue;
            }
            int liquids=int(count_if(m.pins.begin(),m.pins.end(),[](auto& x){return x.fluid;}));
            // Two sockets on parallel faces can run along the whole row.
            bool parallel=liquids==2&&(m.pins[0].slot/(m.size*2)==m.pins[1].slot/(m.size*2))
                          &&m.pins.size()<=5;
            int length=liquids>1&&!parallel?1:min(depth,p.limit);
            // Two continuous headers enclose the spaces between adjacent
            // machines. Keep a heat path open to the hands on both sides.
            if(parallel&&p.heat&&p.heat->heating>0)length=1;
            int total=int(row.devices.size());
            if(row.coupled()){
                Bank b=build(row,0,total,0,false,opposed);
                if(p.hw.adjustable)assignTransfers(b);
                if(p.hw.fullHands)assignBatches(b);
                bindInlets(b);
                if(!placeBeacons(p,b,choice.avoid,opposed))throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
                banks.push_back(move(b));
                continue;
            }
            if(opposed&&m.beacon<0&&!m.draw.empty()&&row.via.empty()&&!liquids){
                // Only complete, unpartitioned transfers share a row. A
                // flow cut or an independent charge remains a row boundary.
                while(begin+1<total){
                    int n=min(total-begin,length);
                    for(int j=1;j<n;++j)if(choice.cuts.contains(row.devices[begin+j])){n=j;break;}
                    optional<Bank> bank;
                    for(;n>=2;--n)if((bank=recycleRow(row,begin,n,false)))break;
                    if(!bank)break;
                    banks.push_back(move(*bank));
                    begin+=n;
                }
                if(begin==total)continue;
            }
            if(!m.draw.empty()||!m.charge.empty())length=1;
            if(!liquids&&(m.pins.size()>5||(m.pins.size()>4&&m.filtered.size()>1)))length=1;
            // No station may require more than one belt. A direct pair
            // shares its cut, so split both rows at the same device index.
            auto constrain=[&](const vector<int>& ids){
                if(ids.empty())return;
                for(auto& x:p.module(ids.front()).pins)if(x.key!=row.via){
                    if(x.fluid){
                        if(abs(p.boundary.at(x.key))>fluidPortRate+eps){
                            double peak=0;
                            for(int id:ids)peak=max(peak,abs(graph.fluidRate(p,id,x)));
                            if(peak>eps)length=min(length,max(1,int(min(double(length),(fluidPortRate+eps)/peak))));
                        }
                        continue;
                    }
                    double limit=p.boundary.at(x.key)>0?p.hw.capacity(x.key,p.maxTier,true):p.hw.lane(x.key);
                    double peak=0,sum=0;
                    for(int i:ids){
                        double q=abs(graph.rate(p,i,x.key));
                        peak=max(peak,q);sum+=q;
                    }
                    // A long transfer may need to alternate supply with
                    // pickup. Half-lane stations always admit a next stop:
                    // either the next source fits or the next sink is fed.
                    if(graph.carried.contains(x.key)&&
                       graph.carried.at(x.key)>(choice.balanced?1.:2.)*limit+eps)limit/=2;
                    if(sum<=limit+eps)continue;
                    if(peak>limit+eps){
                        if(row.via.empty()){length=1;continue;}
                        throw Blocked(Conflict::Capacity,"single pickup exceeds belt capacity",-1,x.key);
                    }
                    length=min(length,int((limit+eps)/peak));
                }
            };
            constrain(row.devices);constrain(row.suppliers);
            const int firstId=row.devices.front();
            const int items=int(m.pins.size())-liquids;
            const bool ordinary=row.via.empty()&&m.draw.empty()&&m.charge.empty()&&!m.maturation;
            const bool hasLong=p.hw.limit(2)>0;
            const bool stacked=ranges::any_of(m.pins,[&](auto& pin){
                return !pin.fluid&&pin.amount>0&&p.hw.layers(pin.key)>1;
            });
            // An upper bound on grouping is not a requirement to line up the
            // whole row. Only two near belts fit along a pair of dry faces.
            if(ordinary&&!hasLong&&items>2)length=1;
            string form;
            if(ordinary&&(items>=2||stacked)){
                if(choice.faces.contains(firstId))form=choice.faces.at(firstId);
                vector<string> modes{""};
                if(total>1&&length>1&&(liquids||items>=3))modes.push_back("individual");
                if(items<=4&&(liquids<=1||parallel)&&(items<=2||hasLong||stacked)&&
                   (liquids||items>=3||stacked))modes.push_back("separate");
                if(m.size>=3&&items<=4&&(liquids||items>2)&&hasLong)modes.push_back("perimeter");
                if(ranges::find(modes,form)==modes.end())throw Blocked(Conflict::Interface,"unavailable face plan",-1,m.key);
                for(auto& candidate:modes)if(candidate!=form)
                    alternatives.push_back({firstId,candidate,Alternative::Faces});
                if(!form.empty())faces[firstId]=form;
            }
            if(form=="individual"||form=="perimeter"||
               (ordinary&&liquids==1&&!hasLong&&items==2&&form!="separate"))length=1;
            if(liquids==1&&m.size>=3&&m.pins.size()>=5){
                // A whole row of terminal consumers can share both pairs
                // of solid lanes alongside a fluid header. build() checks
                // each arm's combined rate. A mixed belt cannot terminate
                // at several rows. Independent cells use three dry faces.
                bool terminal=opposed&&total<=length&&m.pins.size()<=6&&
                    ranges::all_of(m.pins,[&](auto& pin){
                        return pin.fluid||pin.amount>0||graph.consumers.at(pin.key)==total;
                    });
                if(!terminal&&form!="separate")length=1;
            }
            if(!liquids&&m.pins.size()==5&&total>length)length=1;
            bool split=ranges::any_of(row.devices,[&](int id){return choice.cuts.contains(id)||(!feeds.shares.empty()&&!feeds.shares[id].empty());});
            if(form.empty()&&!split&&m.beacon<0&&opposed&&liquids==0&&row.via.empty()&&m.size==3&&m.pins.size()==4&&
               total>length&&total<=2*length&&buildOpposed(row))continue;
            for(int i=begin,n=total;i<n;){
                int parts=(n-i+length-1)/length;
                int count=(n-i+parts-1)/parts;
                for(int j=1;j<count;++j)if(choice.cuts.contains(row.devices[i+j])||
                    feeds.separate(row.devices[i],row.devices[i+j])||
                    (!row.suppliers.empty()&&feeds.separate(row.suppliers[i],row.suppliers[i+j]))){
                    count=j;
                    break;
                }
                auto section=[&](int first,int size){
                    bool spaced=size>1&&choice.spaced.contains(m.first);
                    optional<SupplySpacing> space;
                    if(spaced)space.emplace(p.hw,m.size,size,choice.powerPrototype);
                    Bank b;
                    try{
                        b=build(row,first,size,liquids,choice.gathered.contains(m.first),opposed,
                                spaced&&!row.via.empty()?&*space:nullptr);
                    }catch(Blocked& e){
                        e.first=row.devices[first];e.count=size;
                        throw;
                    }
                    if(p.hw.adjustable)assignTransfers(b);
                    if(p.hw.fullHands||!m.draw.empty())assignBatches(b);
                    bindInlets(b);
                    if(spaced&&row.via.empty()){
                        // The long tracks stretch with the row. Keep a continuous
                        // pipe header and translate each arm with its own machine.
                        int start=b.devices.front().second.origin.y;
                        auto shift=[&](Point& q){
                            q.y+=space->offset(clamp((q.y-start)/m.size,0,size-1));
                        };
                        for(auto& [_,v]:b.devices)shift(v.origin);
                        for(auto& a:b.assets)shift(a.p);
                        for(auto& t:b.tracks){
                            for(auto& u:t.taps)shift(u.p);
                            if(t.mate>=0)shift(t.feed);
                            if(t.manifold.empty())continue;
                            Point q=t.manifold.front(),end=t.manifold.back();
                            shift(q);shift(end);
                            t.manifold.clear();
                            for(;q.y<=end.y;++q.y)t.manifold.push_back(q);
                        }
                        b.size.y+=space->offset(size-1);
                    }
                    return b;
                };
                Bank b;
                for(;;){
                    b=section(i,count);
                    // A flow cut separates belts, not beacon coverage.
                    // Group independent cells before solving the tower sites.
                    if(opposed&&length==1&&m.beacon>=0&&row.via.empty()&&
                       (m.draw.empty()||choice.beaconRows)&&m.charge.empty()&&!choice.spaced.contains(m.first)){
                        int joined=shareCells(b,row,i,min(depth,p.limit),liquids,choice);
                        if(joined>1){count=joined;break;}
                    }
                    if(placeBeacons(p,b,choice.avoid,opposed,-1,choice.beaconRows&&!split))break;
                    if(count==1)throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
                    // A continuous pickup face can leave no tower site for
                    // the middle machines. Keep the two belt sections aligned
                    // and solve their common end before separating the banks.
                    int left=(count+1)/2;
                    if(choice.beaconRows&&p.optimizeBeacons&&!split&&m.beacon>=0&&
                       m.measured.size()>1&&row.via.empty()&&!liquids&&m.draw.empty()&&m.charge.empty()){
                        auto head=section(i,left),tail=section(i+left,count-left);
                        if(head.tracks.size()+tail.tracks.size()<=32){
                            head.append(p,tail,{{0,head.size.y}});
                            if(placeBeacons(p,head,choice.avoid,opposed,-1,true)){
                                b=move(head);
                                break;
                            }
                        }
                    }
                    count=left;
                }
                bool join=opposed&&!banks.empty()&&!choice.cuts.contains(row.devices[i])&&
                          banks.back().devices.size()+b.devices.size()<=size_t(min(p.limit,depth));
                if(!join||!banks.back().shareEdge(p,b))banks.push_back(move(b));
                i+=count;
            }
        }catch(Blocked& e){
            if(e.first<0){e.first=row.devices.front();e.count=int(row.devices.size());}
            if(!row.via.empty())e.release=p.module(row.devices.front()).first;
            // The failing row may be competing for a terminal already taken
            // by an earlier row. Try local edits first and keep those siblings.
            stable_partition(alternatives.begin(),alternatives.end(),[&](auto& option){
                return p.module(option.first).first==p.module(e.first).first;
            });
            throw;
        }
        if(p.inventory){
            collectProducts();
            if(gap==0&&p.hw.chestSide==1)shareSupplies(min(depth,p.limit),choice);
        }
        for(auto& [key,rule]:p.retention)if(!rule.fluid)addInventory(key,rule);
    }
    // Up to four cells can face a common corner. Each retains its own
    // input partitions and track directions. Evaluate tower contacts for
    // the complete bank before exposing it to the factory placer.
    int shareCells(Bank& first,const Row& row,int start,int depth,int liquids,const Partition& choice){
        // Keep both long edges accessible for dense, all-belt cells.
        // Two such columns can still meet at an identical tower strip.
        int columns=!liquids&&first.tracks.size()>=4?1:2;
        int available=min({columns*2,depth,int(row.devices.size())-start});
        if(available<2)return 1;
        auto& m=p.module(row.devices[start]);
        Point pitch=first.size;
        // The individual cell leaves an approach in front of its fluid
        // socket. Face the sockets inward, keeping a clear tile at each.
        int inset=0,left=0,right=0;
        auto origin=first.devices.front().second.origin;
        for(auto& t:first.tracks)if(t.dir<0&&t.manifold.empty()){
            auto q=t.taps.front().p;
            if(liquids==1&&q.y+1==origin.y)inset=max(0,q.y-1);
            left+=q.x<origin.x;
            right+=q.x>=origin.x+m.size;
        }
        auto pose=[&](int index){
            int x=index%columns,y=index/columns;
            // When several fluids share a side, turn the busier side
            // outward so that incompatible outlets do not face each other.
            bool flip=inset?y==0:liquids>1&&(x?left>right:right>left);
            return Pose{{x*pitch.x,y*(pitch.y-2*inset)},flip?2:0};
        };
        Bank joint;
        joint.append(p,first,pose(0));
        int n=1;
        for(;n<available;++n){
            int id=row.devices[start+n];
            if(choice.cuts.contains(id))break;
            auto cell=build(row,start+n,1,liquids,choice.gathered.contains(m.first),true,nullptr);
            if(cell.size!=pitch||joint.tracks.size()+cell.tracks.size()>=32)break;
            if(p.hw.adjustable)assignTransfers(cell);
            if(p.hw.fullHands||!m.draw.empty())assignBatches(cell);
            bindInlets(cell);
            joint.append(p,cell,pose(n));
        }
        if(n<2||!placeBeacons(p,joint,choice.avoid,true,-1,choice.beaconRows))return 1;
        auto towers=ranges::count_if(joint.assets,[](const Asset& a){return a.beacon>=0;});
        if(towers>=n*m.beaconCount)return 1;
        first=move(joint);
        return n;
    }
    void bindInlets(Bank& b)const{
        if(feeds.shares.empty())return;
        for(auto& t:b.tracks)for(auto& u:t.taps){
            auto& cuts=feeds.get(u.machine,t.key);
            if(cuts.empty())continue;
            if(t.inletGroup<0&&cuts.size()==1)t.inletGroup=cuts.front().inlet;
            if(ranges::find(cuts,t.inletGroup,&InletPlan::Share::inlet)==cuts.end())
                throw Blocked("row crosses inlet partition",-1,t.key);
            if(cuts.size()<2)continue;
            // A fractional supplement must not grab a whole hand while
            // another inlet is delivering the bulk of this craft.
            auto& arm=b.assets.at(u.arm);
            auto& type=p.hw.at(arm.name);
            auto& machine=b.device(u.machine);
            double batch=-u.amount/machine.load;
            int hand=max(1,int(round(batch)));
            bool fixed=abs(batch-hand)<eps;
            if(!type.full&&(fixed||batch<1)&&hand<=p.hw.hand(type,t.key)&&
               arm.stroke.rate(type,hand)>=batch*machine.capacity(p.module(u.machine))-eps)
                arm.stack=hand;
            t.intakeOrder=fixed?2:1;
        }
    }
    // Place storage and every transfer as a real movable bank. Extra boxes
    // are parallel taps of the same material, sharing one stock signal.
    void addInventory(const string& key,const retention::Rule& rule){
        const Hardware::Arm* arm=nullptr;
        auto rank=[&](auto& a){return tuple{-p.hw.beltRate(a,key),a.weight,a.name};};
        for(auto& a:p.hw.arms)if(!a.full&&a.covers(1)&&a.wire>=1&&(!arm||rank(a)<rank(*arm)))arm=&a;
        if(!arm||!p.buffer.slots||p.buffer.wire<1||!p.hw.slotSizes.contains(key))
            throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
        auto ports=rule.ports();
        require(ports.size()>=2&&ports.size()<=4,"invalid storage balance "+key);
        int capacity=p.hw.hand(*arm,key);
        int count=1;
        for(auto [role,rate]:ports)count=max(count,int(ceil(abs(rate)/p.hw.beltRate(*arm,key)-1.e-9)));
        // A controlled outlet still deposits onto a single belt lane per
        // hand. Size the number of release points as well as the storage.
        if(p.outgoing(key)>eps)count=max(count,int(ceil((p.outgoing(key)-eps)/p.hw.lane(key))));
        int64_t size=int64_t(p.hw.slotSizes.at(key))*p.buffer.slots;
        // Keep space for simultaneous fresh deposits, returns and withdrawals.
        // Each extra parallel box adds both storage and active hands.
        int64_t needed=int64_t(max(rule.minimum,rule.protectedCycle()))+max(rule.working,rule.first);
        if(size<=2LL*capacity)throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
        int64_t required=max<int64_t>(count,needed/(size-2LL*capacity)+1);
        if(rule.fill){
            int64_t load=int64_t(rule.fill)+max(rule.working,rule.cycle);
            required=max(required,1+(load-1)/(size-capacity));
        }
        // Whole deposits need to fit on their actual lanes. If two sides
        // cannot carry the producers, partition the incoming stations
        // before placing the controlled pickups. Leave return paths intact.
        vector<double> incoming;
        if(!rule.returned&&rule.exported&&rule.fresh>p.hw.lane(key)+eps){
            vector<Track*> sources;
            for(auto& bank:banks)for(auto& t:bank.tracks)
                if(t.key==key&&t.rate()>eps)sources.push_back(&t);
            double cap=min(p.hw.lane(key),p.hw.beltRate(*arm,key));
            ranges::stable_sort(sources,greater<>(),[](auto t){return t->rate();});
            vector<int> assigned;
            for(auto t:sources){
                double q=t->rate();
                if(q>cap+eps)break;
                auto it=ranges::find_if(incoming,[&](double load){return load+q<=cap+eps;});
                int id=int(it-incoming.begin());
                if(it==incoming.end())incoming.push_back(0.);
                incoming[id]+=q;
                assigned.push_back(id);
            }
            // A first-fit packing can open a third station when two lanes
            // still suffice. Leave those rows together for the real lane solve.
            if(incoming.size()>2&&required<=2&&assigned.size()==sources.size()){
                vector<DepositLoad> loads;
                for(auto t:sources)loads.push_back({t->rate(),0,true});
                if(depositDirections(loads,cap,eps))incoming.clear();
            }
            if(incoming.size()>2&&int64_t(incoming.size())>=required&&assigned.size()==sources.size()&&
               abs(accumulate(incoming.begin(),incoming.end(),0.)-rule.fresh)<=eps){
                required=int64_t(incoming.size());
                for(size_t i=0;i<sources.size();++i)sources[i]->inletGroup=assigned[i];
            }else incoming.clear();
        }
        // Each box alone occupies one tile. Reject impossible banks
        // before allocating a vector proportional to the requested stock.
        if(required>p.maxArea||required>INT_MAX/size)throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
        count=int(required);
        Bank b;
        // Adjacent stations share the longitudinal belt corridors. Only
        // the short faces need a transverse tap and a turn on either side.
        bool cleanup=p.perish.contains(key)&&!p.perish.at(key).result.empty();
        int pitch=ports.size()==4?6:ports.size()==3?(cleanup?5:4):3;
        b.size={7+pitch*(count-1),7};
        bool singleLane=ranges::all_of(ports,[&](auto& entry){return abs(entry.second)<=p.hw.lane(key)+eps;});
        map<retention::Port,int> rails;
        for(int i=0;i<count;++i){
            Point center{3+pitch*i,3};
            int box=int(b.assets.size());
            b.assets.push_back({center,p.buffer.name,0,0,key});
            int face=0;
            for(auto [role,flow]:ports){
                int d=ports.size()==2?2*face++:face++;
                Point axis=delta[d];
                int id=int(b.assets.size());
                double q=incoming.empty()?flow/count:flow*incoming[i]/rule.fresh;
                bool release=role==retention::Port::dispatch||
                             (role==retention::Port::internal&&rule.returned&&!rule.deficit);
                // Small overflow rates need only a single item per hand.
                int hand=release?min(capacity,max(1,int(ceil(q*1.25/arm->swings)))):0;
                b.assets.push_back(Asset::straight(center+axis,{arm,1},q<0?d:(d+2)%4,key,hand));
                // A single-lane bank can use two continuous rails. On a
                // two-lane bank leave both approaches reversible by station.
                Tap tap{-1,center+axis*2,q,id,-1,box};
                if(singleLane&&d%2==0&&flow<=p.hw.capacity(key,1)+eps){
                    auto [it,added]=rails.emplace(role,int(b.tracks.size()));
                    if(!added){b.tracks[it->second].taps.push_back(tap);continue;}
                }
                auto& t=b.tracks.emplace_back(Track{key,-1,d%2?(d+1)%4:1,0,{tap}});
                t.port=role;
                if(!incoming.empty()&&role==retention::Port::incoming)t.inletGroup=i;
            }
        }
        banks.push_back(move(b));
    }
    int splitDevice(int bank)const{
        const auto& b=banks.at(bank);
        if(b.devices.size()<2)return -1;
        set<int> members;
        for(auto& [id,_]:b.devices)members.insert(id);
        // Paired rows are cut through both sides at the same station.
        for(auto& row:graph.rows){
            if(row.coupled())continue;
            vector<int> ids;
            for(int id:row.devices)if(members.contains(id))ids.push_back(id);
            if(ids.size()>1)return ids[ids.size()/2];
        }
        if(!b.direct.empty())return -1;
        return b.devices[b.devices.size()/2].first;
    }
    // Different end products can draw from the same trunk. Keep the individual
    // machines and chests, merging only compatible input stops. The first belt
    // has a short arm, the two outer belts require long arms.
    void shareSupplies(int depth,const Partition& choice){
        struct Shelf {
            int size=0;
            vector<int> ids;
            map<string,double> sum,peak;
        };
        vector<Shelf> rows;
        vector<Bank> other;
        for(auto& b:banks){
            if(b.devices.size()!=1||p.module(b.devices.front().first).beacon>=0||choice.cuts.contains(b.devices.front().first)||b.deposits.size()!=1||!b.direct.empty()||
               b.tracks.empty()||b.tracks.size()>3||b.deposits.front().amount>4.8+eps||
               ranges::any_of(b.tracks,[](auto& t){
                    return t.dir<0||t.mate>=0||t.inletGroup>=0||t.taps.size()!=1||t.rate()>=0;
               })){
                other.push_back(move(b));continue;
            }
            int id=b.devices.front().first,z=p.module(id).size;
            int best=-1,index=-1;
            Shelf chosen;
            for(int j=-1;j<int(rows.size());j++){
                Shelf a=j<0?Shelf{z}:rows[j];
                if(a.size!=z||int(a.ids.size())>=depth||z<3)continue;
                int reuse=0;
                bool legal=true;
                for(auto& t:b.tracks){
                    reuse+=a.sum.contains(t.key);
                    a.peak[t.key]=max(a.peak[t.key],-t.rate());
                    double cap=p.hw.capacity(t.key,1,p.boundary.at(t.key)>0);
                    if((a.sum[t.key]-=t.rate())>cap+eps)legal=false;
                }
                if(!legal||a.sum.size()>3||ranges::any_of(a.peak,[&](auto& v){return v.second>min(4.8,p.hw.limit(1,v.first))+eps;})||
                   ranges::count_if(a.peak,[&](auto& v){return v.second>p.hw.limit(2,v.first)+eps;})>1)continue;
                if(reuse>best){best=reuse;index=j;chosen=move(a);}
            }
            if(best<0){other.push_back(move(b));continue;}
            chosen.ids.push_back(id);
            if(index<0)rows.push_back(move(chosen));
            else rows[index]=move(chosen);
        }
        banks=move(other);
        for(auto& row:rows){
            auto& b=banks.emplace_back();
            vector<string> keys;
            for(auto& [k,q]:row.peak)keys.push_back(k);
            ranges::stable_sort(keys,[&](auto& a,auto& c){return row.peak.at(a)>row.peak.at(c);});
            for(auto& k:keys)b.tracks.push_back({k,-1,2,0,{}});
            int z=row.size,left=1+min(2,int(keys.size())),right=left+z;
            b.size={right+2+int(keys.size()==3),z*int(row.ids.size())};
            for(int i=0;i<int(row.ids.size());++i){
                int id=row.ids[i],y=z*i;
                b.devices.push_back({id,{{left,y},0,graph.load[id]}});
                for(auto& pin:p.module(id).pins){
                    double q=graph.rate(p,id,pin.key);
                    int arm=int(b.assets.size());
                    if(q>0){
                        Point box{right+1,y+1};
                        b.assets.push_back(Asset::straight({right,y+1},p.hw.pick(pin.key,q,1,false,true),3,pin.key));
                        b.assets.push_back({box,p.hw.chest,0,0,pin.key});
                        b.deposits.push_back({id,box,q,arm,arm+1});
                    }else{
                        int k=int(ranges::find(keys,pin.key)-keys.begin());
                        Point a{k==2?right:left-1,y+(k==0?1:i?0:2)};
                        int dir=k==2?1:3;
                        b.assets.push_back(Asset::straight(a,p.hw.pick(pin.key,q,k?2:1),dir,pin.key));
                        b.tracks.at(k).taps.push_back({id,a+delta[dir]*(k?2:1),q,arm});
                    }
                }
            }
            if(p.hw.adjustable)assignTransfers(b);
        }
    }
    // Each final machine drops into a local one-slot provider. A product
    // that is also an ingredient stays on the internal net. Its inventory
    // station is a real consumer and competes for the same belt capacity.
    void collectProducts(){
        const string box=p.hw.chest;
        for(auto& b:banks){
            vector<int> ids(b.tracks.size(),-1);
            vector<Track> keep;
            for(int i=0;i<int(b.tracks.size());i++){
                auto& t=b.tracks[i];
                if(!t.ordered&&p.hw.chestSide==1&&p.storage(t.key)>0&&p.outgoing(t.key)==0&&!graph.consumers.contains(t.key)){
                    require(t.dir>=0&&t.mate<0,"only solid goods can enter storage");
                    for(auto u:t.taps){
                        u.chest=int(b.assets.size());
                        b.assets.push_back({u.p,box,0,0,t.key});
                        b.deposits.push_back(u);
                    }
                }else{
                    ids[i]=int(keep.size());
                    keep.push_back(move(t));
                }
            }
            for(auto& t:keep)if(t.mate>=0)t.mate=ids.at(t.mate);
            b.tracks=move(keep);
        }
        for(auto& [key,balance]:p.boundary)if(p.storage(key)>0&&!p.localFuel.contains(key)&&
                (p.hw.chestSide>1||graph.consumers.contains(key)||p.outgoing(key)>0)){
            double q=-p.storage(key);
            int side=p.hw.chestSide;
            int count=max(1,int(ceil(-q/p.hw.lane(key)-eps)));
            for(int j=0;j<count;++j){
                Bank b;
                int n=max(1,int(ceil(-q/(count*min(4.8,p.hw.limit(1,key)))-eps)));
                int boxes=(n+side-1)/side;
                b.size={2+side,boxes*side+2};
                auto& t=b.tracks.emplace_back(Track{key,-1,2,0,{}});
                int chest=-1;
                for(int i=0;i<n;++i){
                    if(i%side==0){
                        chest=int(b.assets.size());
                        b.assets.push_back({{2,i+1},box,0,0,key});
                    }
                    int arm=int(b.assets.size());
                    double amount=q/(n*count);
                    b.assets.push_back(Asset::straight({1,i+1},p.hw.pick(key,amount),3,key));
                    t.taps.push_back({-1,{0,i+1},amount,arm,chest});
                }
                banks.push_back(move(b));
            }
        }
    }
    // Face two equal-interface rows toward a pair of shared input belts.
    // A near arm on one face corresponds to a long arm on the other. Taps on
    // each common belt are merged in physical order before cut-flow analysis.
    bool buildOpposed(const Row& row){
        auto& ids=row.devices;
        int n=int(ids.size()),left=(n+1)/2;
        auto& mod=p.module(ids.front());
        vector<string> inner,outer;
        for(auto& pin:mod.pins){
            double need=0,peak=0;
            for(int i:ids){
                double q=-graph.rate(p,i,pin.key);
                need+=q;peak=max(peak,q);
            }
            double cap=p.boundary.at(pin.key)>0?p.hw.capacity(pin.key,p.maxTier,true):p.hw.lane(pin.key);
            if(need>0&&need<=cap+eps&&peak<=2.5+eps&&inner.size()<2)inner.push_back(pin.key);
            else outer.push_back(pin.key);
        }
        if(inner.size()!=2)return false;
        if(graph.rate(p,ids[0],outer[0])>0)swap(outer[0],outer[1]);
        Bank b;
        int top=clearance/2;
        b.size={16,left*3+clearance};
        for(auto& key:inner)b.tracks.push_back({key,-1,2,0,{}});
        for(int side=0;side<2;side++){
            for(auto& key:outer)b.tracks.push_back({key,-1,2,0,{}});
            int x=side?10:3,sign=side?-1:1,rows=side?n-left:left;
            for(int i=0;i<rows;i++){
                int id=ids[i+side*left],y=top+3*i;
                b.devices.push_back({id,{{x,y},0,graph.load[id]}});
                for(int k=0;k<4;k++){
                    bool common=k<2;
                    int dir=common?sign:-sign;
                    bool far=common?k!=side:k==3;
                    auto& t=b.tracks[common?k:k+2*side];
                    double rate=graph.rate(p,id,t.key);
                    if(far&&abs(rate)>2.5+eps)return false;
                    int ay=y+(far?(i?0:2):1);
                    Point pos{x+(dir<0?-1:3),ay};
                    if(rate>0&&p.hw.layers(t.key)>1&&
                       p.hw.stackLimit(t.key,far?2:1,mod.filtered.contains(t.key))+eps<rate)return false;
                    auto arm=p.hw.beltPick(t.key,rate,far?2:1,mod.filtered.contains(t.key));
                    t.taps.push_back({id,pos+Point{dir*(far?2:1),0},rate,int(b.assets.size())});
                    b.assets.push_back(Asset::straight(pos,arm,(rate>0)==(dir>0)?3:1,t.key));
                }
            }
        }
        for(int i=0;i<2;++i)ranges::sort(b.tracks[i].taps,{},[](auto& t){return t.p.y;});
        if(p.hw.adjustable)assignTransfers(b);
        banks.push_back(move(b));return true;
    }
    // Use the two lanes of an outer belt for a pair of terminal ingredients.
    // The near belt stays independent, including its filter and cleanup site.
    Bank terminalCell(int id,vector<string> keys)const{
        auto& m=p.module(id);
        if(m.size<3||!m.draw.empty()||!m.charge.empty()||feeds.split(id)||keys.size()>12||
           ranges::any_of(m.pins,[](auto& pin){return pin.fluid;}))
            throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        auto dedicated=[&](auto& k){
            return graph.rate(p,id,k)>0||p.perish.contains(k)||p.entry(k).through||p.retention.contains(k)||graph.consumers.at(k)>1;
        };
        stable_partition(keys.begin()+4,keys.end(),dedicated);
        Bank b;
        int z=m.size,n=int(keys.size());
        b.size={z+8,z+8};
        b.devices.push_back({id,{{4,4},0,graph.load[id]}});
        vector<int> outer;
        for(int face=0;face<4;++face){
            auto& key=keys[face];
            double q=graph.rate(p,id,key);
            auto pick=p.hw.beltPick(key,q,1,m.filtered.contains(key));
            int count=max(1,int(ceil(abs(q)/pick.rate-eps)));
            if(count>z)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
            if(count<z)outer.push_back(face);
            auto& track=b.tracks.emplace_back(Track{key,-1,(face+1)%4,0,{}});
            for(int i=0;i<count;i++){
                auto pos=b.position({{},face},{4+i,3});
                track.taps.push_back({id,pos+delta[face],q/count,int(b.assets.size())});
                b.assets.push_back(Asset::straight(pos,pick,(face+(q>0?2:0))%4,key));
            }
        }
        int lanes=int(outer.size()),paired=n-4-lanes;
        if(paired>lanes)throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        for(int i=0;i<lanes;++i){
            int face=outer[i];
            Point pos=b.position({{},face},{3+z,3});
            Point tap=pos+delta[face]*2;
            int arm=int(b.assets.size());
            auto& a=keys[4+i];double qa=graph.rate(p,id,a);
            if(i<lanes-paired){
                auto pick=p.hw.beltPick(a,qa,2,m.filtered.contains(a));
                if(abs(qa)>pick.rate+eps)throw Blocked(Conflict::Capacity,"face capacity",-1,a);
                b.assets.push_back(Asset::straight(pos,pick,(face+(qa>0?2:0))%4,a));
                b.tracks.push_back({a,-1,(face+1)%4,0,{{id,tap,qa,arm}}});
                continue;
            }
            auto& c=keys[4+paired+i];double qc=graph.rate(p,id,c);
            auto pick=Asset::sharedPickup(p.hw,a,qa,c,qc);
            if(dedicated(a)||dedicated(c)||!pick.arm)throw Blocked(Conflict::Interface,"no feasible terminal pair",-1,m.key);
            b.assets.push_back(Asset::straight(pos,pick,face,a));
            int start=int(b.tracks.size());
            for(int j=0;j<2;++j){
                auto& t=b.tracks.emplace_back(Track{j?c:a,-1,(face+2)%4,0,{{id,tap,j?qc:qa,arm}}});
                t.mate=start+1-j;t.entry=(face+1+j*2)%4;
                t.feed=tap+delta[face]-delta[t.entry];
            }
        }
        return b;
    }
    // A single machine with many distinct ingredients has four exposed
    // faces. Assign independent taps in descending flow order, using the
    // outer belts only after all four near belts have been allocated.
    Bank cell(int id,const vector<string>& pins){
        auto staged=stageTransfers(id,pins);
        vector<string> modes;
        if(pins.size()>8)modes.push_back("mixed");
        if(staged)modes.push_back("staged");
        Bank b;
        int z=p.module(id).size;
        b.size={z+6,z+6};
        int turn=0;
        array<int,4> occupied{};
        auto& m=p.module(id);
        for(auto& x:m.pins)if(x.fluid){
            turn=array{0,2,1,3}[x.slot/z];break;
        }
        for(auto& x:m.pins)if(x.fluid){
            Point port=fluidFace(x.slot,turn,z);
            b.tracks.push_back({x.key,-1,-1,0,{{id,Point{3,3}+port,graph.fluidRate(p,id,x),-1}}});
            occupied[port.y<0?0:port.x==z?1:port.y==z?2:3]=z;
        }
        b.devices.push_back({id,{{3,3},turn,graph.load[id]}});
        // Parallel belts across a whole face can seal the middle hands
        // away from heat. For independent terminal flows use the corners,
        // including free corners on a side with a fluid connection.
        vector<pair<Point,int>> sites;
        if(p.heat&&p.heat->heating&&pins.size()>4&&m.draw.empty()&&m.charge.empty()&&
           !p.centralized&&z>=3&&pins.size()<=8&&ranges::all_of(pins,[&](auto& k){
               double q=graph.rate(p,id,k);
               return abs(q+p.boundary.at(k))<=eps&&!p.entry(k).through&&!p.retention.contains(k)&&
                      abs(q)<=p.hw.limit(1,k)+eps;
           })){
            for(int offset:{0,z-1})for(int f=0;f<4;++f){
                Point a=b.position({{},f},{3+offset,2});
                if(ranges::none_of(b.tracks,[&](auto& t){return t.taps.front().p==a;}))
                    sites.emplace_back(a,f);
            }
            if(sites.size()>=pins.size())modes.push_back("corners");
        }
        modes.push_back("independent");
        auto mode=transfer(id,modes);
        if(mode=="mixed")return terminalCell(id,pins);
        if(mode=="staged")return move(*staged);
        if(mode=="corners"){
            auto adjacent=[&](Point q){
                return ranges::any_of(b.tracks,[&](auto& t){return distance(q,t.taps.front().p)==1;});
            };
            stable_partition(sites.begin(),sites.end(),[&](auto& v){return !adjacent(v.first);});
            for(int j=0;j<int(pins.size());++j){
                auto& k=pins[j];
                auto [a,f]=sites[j];
                double q=graph.rate(p,id,k);
                auto pick=p.hw.beltPick(k,q,1,m.filtered.contains(k));
                auto& t=b.tracks.emplace_back(Track{k,-1,(f+(q<0?2:0))%4,0,{}});
                t.separateInlet=q<0;
                t.taps.push_back({id,a+delta[f],q,int(b.assets.size())});
                b.assets.push_back(Asset::straight(a,pick,(f+(q>0?2:0))%4,k));
            }
            return b;
        }
        auto byReach=pins;
        if(!p.hw.beltStacks.empty()){
            // Fill constrained near positions before flexible transfers.
            // Leave far-only deposits until the outer belt pass.
            auto reach=[&](const string& key){
                if(graph.rate(p,id,key)<=0||p.hw.layers(key)==1)return 1;
                bool filter=m.filtered.contains(key);
                return !p.hw.stackLimit(key,1,filter)?2:!p.hw.stackLimit(key,2,filter)?0:1;
            };
            ranges::stable_sort(byReach,{},reach);
        }
        int part=0,unassigned=int(pins.size());
        for(auto& key:byReach){
            --unassigned;
            double rate=graph.rate(p,id,key);
            if(auto loop=m.draw.find(key);loop!=m.draw.end()){
                // The drop is upstream of the return arm on one straight
                // two-stop belt. No other consumer can be inserted between.
                while(part<4&&occupied[part])++part;
                if(part>=4)throw Blocked(Conflict::Interface,"no catalyst return face",-1,key);
                int face=part++;
                if(p.retention.contains(key)){
                    // The machine has two different belts. Neither the
                    // returned batch nor its replacement can block the other.
                    double back=loop->second*graph.load[id];
                    for(double q:{rate+back,-back}){
                        Point pos=b.position({{},face},{q>0?3:2+z,2});
                        int index=int(b.assets.size());
                        b.assets.push_back(Asset::straight(pos,p.hw.pick(key,q,1,false,true),(face+(q<0?0:2))%4,key));
                        b.tracks.push_back({key,-1,(face+(q>0?3:1))%4,0,{{id,pos+delta[face],q,index}}});
                    }
                    occupied[face]=z;
                    continue;
                }
                auto& t=b.tracks.emplace_back(Track{key,-1,(face+1)%4,0,{}});
                t.ordered=true;
                double back=loop->second*graph.load[id];
                const bool local=p.localFuel.contains(key);
                for(double q:{(local?0.:rate)+back,-back}){
                    Point pos=b.position({{},face},{3+occupied[face]++,2});
                    int index=int(b.assets.size());
                    auto arm=p.hw.pick(key,q,1,false,true);
                    int hand=local&&back<=arm.arm->swings?1:0;
                    b.assets.push_back(Asset::straight(pos,arm,(face+(q<0?0:2))%4,key,hand));
                    t.taps.push_back({id,pos+delta[face],q,index});
                }
                if(!local)continue;
                if(p.storage(key)>0){
                    // Direct inventory transfers need no belt pickup or
                    // unloading time. Size each hand for a legal full swing.
                    const Hardware::Arm* best=nullptr;
                    double capacity=0;
                    for(auto& arm:p.hw.arms)if(!arm.full&&arm.filters&&arm.covers(1)&&arm.wire>0){
                        double speed=p.hw.hand(arm,key)*arm.swings;
                        if(speed>capacity){best=&arm;capacity=speed;}
                    }
                    if(!best)throw Blocked("no filtered inserter",-1,key);
                    int n=max(1,int(ceil(p.storage(key)/capacity-eps)));
                    for(int j=0;j<n;++j){
                        while(part<4&&occupied[part]>=z)++part;
                        if(part==4)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
                        auto pos=b.position({{},part},{3+occupied[part]++,2});
                        int arm=int(b.assets.size());
                        b.assets.push_back(Asset::straight(pos,{best,1},(part+2)%4,key));
                        auto box=pos+delta[part];
                        b.assets.push_back({box,p.hw.chest,0,0,key});
                        b.deposits.push_back({id,box,p.storage(key)/n,arm,arm+1});
                    }
                    if(occupied[part])++part;
                    rate-=p.storage(key);
                    if(rate<=eps)continue;
                }
            }
            double limit=p.boundary.at(key)>0?p.hw.capacity(key,p.maxTier,true):p.hw.lane(key);
            bool terminal=abs(p.boundary.at(key)+rate)<=eps&&!p.entry(key).through&&!p.retention.contains(key);
            if(!terminal&&!p.localFuel.contains(key)&&graph.carried.contains(key)&&graph.carried.at(key)>(balanced?1.:2.)*limit+eps)limit/=2;
            const auto& cuts=feeds.get(id,key);
            // Size the number of belts by the physical face capacity. The
            // pickup margin can use spare slots, but cannot require a belt.
            const bool filtered=m.filtered.contains(key);
            bool intake=rate<0&&p.boundary.at(key)>0;
            bool stacked=rate>0&&p.hw.layers(key)>1;
            bool near=!stacked||p.hw.stackLimit(key,1,filtered)>0;
            double farLimit=stacked?p.hw.stackLimit(key,2,filtered):p.hw.limit(2,key);
            if(!near)part=max(part,4);
            auto pick=[&](double q,int reach){
                auto a=p.hw.beltPick(key,q,reach,filtered);
                if(reach==1&&a.arm->reach==1)a.rate=p.hw.movingRate(*a.arm,key,intake?p.maxTier:p.hw.count(),intake,a.stack);
                return a;
            };
            int pieces=int(cuts.size()),across=0,radials=0;
            double tail=0;
            if(!pieces){
                double perFace=z*pick(rate,near?1:2).rate;
                if(part>=4&&farLimit>0){
                    int available=0;
                    for(int f=part;f<8;++f)available=max(available,z-occupied[f%4]);
                    if(available){
                        perFace=available*farLimit;
                        if(near&&terminal&&(!intake||!p.centralized))perFace=max(perFace,pick(rate,1).rate);
                    }
                }
                limit=min(limit,perFace);
                pieces=max(1,int(ceil(abs(rate)/limit-1e-9)));
                if(terminal&&intake&&!p.centralized&&part<4){
                    for(int f=part;f<4;++f)if(!occupied[f])++across;
                    if(across&&pieces>across){
                        // Fill the straight feeds first. Additional inputs
                        // can fit on individual exposed tiles of those faces.
                        tail=-rate-across*limit;
                        auto a=pick(-tail,1);
                        radials=int(ceil(tail/p.hw.movingRate(*a.arm,key,p.maxTier,false)-eps));
                        pieces=across+radials;
                    }
                }
            }
            double left=rate;
            for(int j=0;j<pieces;++j,++part){
                double partRate=cuts.empty()?rate/pieces:-cuts[j].rate;
                if(radials)partRate=j<across?-limit:-tail/radials;
                if(terminal&&rate>0&&cuts.empty()&&pieces>1&&z>1&&rate>limit+eps)
                    partRate=min(limit,left);
                left-=partRate;
                int face=0,count=0;
                bool far=false,radial=false;
                Hardware::Pick arm{};
                for(;part<8;part++){
                    face=part%4;far=part>=4;
                    if(occupied[face]==z)continue;
                    if(far&&near&&terminal&&occupied[face]>0&&cuts.empty()&&(!intake||!p.centralized)){
                        arm=pick(partRate,1);
                        Point tap=b.position({{},face},{3+occupied[face],1});
                        bool reserved=ranges::any_of(b.tracks,[&](auto& t){
                            return t.ordered&&(t.start()==tap||t.end()==tap);
                        });
                        if(!reserved&&abs(partRate)<=arm.rate+eps){
                            radial=true;far=false;count=1;break;
                        }
                    }
                    arm=pick(partRate,far?2:1);
                    int needed=max(1,int(ceil(abs(partRate)/arm.rate-eps)));
                    count=(pieces>1||pins.size()>4||part+unassigned>=4||abs(partRate)>p.hw.limit(1,key)*z+eps)?
                          min(z-occupied[face],needed):arm.taps(partRate,z-occupied[face]);
                    if(count>=1&&abs(partRate)<=count*arm.rate+eps)break;
                }
                if(part>=8)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
                // Two high-rate pickups in series do not both see a full
                // belt. A distributed feed can approach from both ends.
                double share=partRate/count;
                bool separate=terminal&&intake&&count==2&&!far&&!p.centralized&&cuts.empty()&&
                              -share>p.hw.movingRate(*arm.arm,key,p.maxTier,true,0,-share*(count-1))+eps;
                if(separate&&z-occupied[face]>count&&int(pins.size())<=4+part){
                    separate=false;share=partRate/++count;
                }
                int first=radial?occupied[face]:far?z-count:0;
                for(int a=0;a<count;a++){
                    if(!a||separate){
                        int turnBy=radial?(intake?2:0):separate&&a?3:1;
                        auto& t=b.tracks.emplace_back(Track{key,-1,(face+turnBy)%4,0,{}});
                        t.separateInlet=separate||(intake&&radial);
                        if(!cuts.empty())t.inletGroup=cuts[j].inlet;
                    }
                    Point pos=b.position({{},face},{3+first+a,2});
                    int index=int(b.assets.size());
                    b.assets.push_back(Asset::straight(pos,arm,(face+(rate<0?0:2))%4,key));
                    b.tracks.back().taps.push_back({id,pos+delta[face]*(far?2:1),share,index});
                }
                occupied[face]+=count;
                if(radial&&occupied[face]<z)--part;
            }
        }
        for(auto& [key,amount]:m.charge){
            int f=0;
            while(f<4&&occupied[f])++f;
            if(f>=4){
                // A fluid socket or a partial belt face may still have a
                // free adjacent pickup. Reserve its real tiles, not a side.
                auto free=[&](Point q){
                    return ranges::none_of(b.assets,[&](auto& a){return a.p==q;})&&
                           ranges::none_of(b.tracks,[&](auto& t){
                               // The closed return belt has fixed clearance
                               // at both ends even when its taps are free.
                               if(t.ordered&&(t.start()==q||t.end()==q))return true;
                               return ranges::any_of(t.taps,[&](auto& u){return u.p==q;});
                           })&&
                           ranges::none_of(b.charges,[&](auto& c){return ranges::any_of(c.equipment,[&](auto& a){return a.p==q;});});
                };
                bool placed=false;
                for(int d=0;d<4&&!placed;++d)for(int i=0;i<z&&!placed;++i){
                    auto pos=[&](int x,int y){return b.position({{},d},{3+x,y});};
                    auto hand=pos(i,2),box=pos(i,1),mark=pos(i,0),end=pos(i,1);
                    if(p.requester){mark=pos(i?i-1:1,1);end=pos(i?i-1:1,2);}
                    if(!free(hand)||!free(box)||!free(mark)||!free(end))continue;
                    addCharge(b,id,key,amount,d,hand,box,mark,end);
                    placed=true;
                }
                if(!placed)throw Blocked(Conflict::Interface,"no free face for startup charge",-1,key);
                continue;
            }
            occupied[f]=z;
            auto point=[&](int x,int y){return b.position({{},f},{x,y});};
            Point hand=point(3,2),box=point(3,1),marker=point(4,1);
            addCharge(b,id,key,amount,f,hand,box,marker,point(4,2));
        }
        return b;
    }
    // Retain a shared arm as one physical resource. A transfer is sized
    // against the sum of its ingredients at machine nameplate speed.
    void assignTransfers(Bank& b)const{
        struct Job {int machine=-1;Point tap{};double demand=0;};
        vector<Job> jobs(b.assets.size());
        for(auto& t:b.tracks)for(auto& u:t.taps)if(u.arm>=0&&u.machine>=0&&u.relay<0){
            Job& j=jobs.at(u.arm);
            require(j.machine<0||(j.machine==u.machine&&j.tap==u.p),"inconsistent shared arm");
            j.machine=u.machine;j.tap=u.p;
            j.demand+=u.amount*p.module(u.machine).cap/graph.load[u.machine];
        }
        for(int i=0;i<int(jobs.size());++i){
            auto& work=jobs[i];auto& a=b.assets[i];
            if(work.machine<0||(a.stroke.active()&&a.stroke.to!=a.stroke.from*-1))continue;
            int z=p.module(work.machine).size;
            auto device=ranges::find_if(b.devices,[&](auto& v){return v.first==work.machine;});
            require(device!=b.devices.end(),"machine missing from transfer assignment");
            auto outward=delta[(a.dir+(work.demand>0?2:0))%4];
            Transfer selected;
            selected.face(p.hw,a.net,a.p,a.dir,work.tap,device->second.origin,z,outward,work.demand,
                          p.module(work.machine).filtered.contains(a.net));
            const auto& old=p.hw.at(a.name);
            const double capacity=a.armRate(p.hw);
            if(selected.price!=INT_MAX&&(capacity+eps<abs(work.demand)||selected.price<old.weight||
                                        (selected.price==old.weight&&selected.capacity>capacity+eps))){
                selected.arm.net=a.net;
                a=move(selected.arm);
            }
        }
    }

    // A waiting hand must be able to release a whole sub-batch without
    // a second recipe or a co-rider providing the last item. Never stack
    // onto a belt whose capacity was computed for single items.
    void assignBatches(Bank& b)const{
        for(auto& t:b.tracks){
            if(t.ordered){
                // Return at most one craft per hand. The producer must
                // release its output together, so the last batch can be
                // collected before it passes the withdrawal tile.
                auto& u=t.taps.back();
                auto& a=b.assets.at(u.arm);
                auto& spec=p.hw.at(a.name);
                double lot=p.module(u.machine).draw.at(t.key);
                if(lot<p.hw.hand(spec,t.key)&&lot>=1&&abs(lot-round(lot))<=eps&&
                   a.stroke.rate(spec,int(round(lot)))>=lot*b.device(u.machine).capacity(p.module(u.machine))*1.25)
                    a.stack=int(round(lot));
                continue;
            }
            if(!p.hw.fullHands||t.dir<0||t.mate>=0||p.boundary.at(t.key)<=eps)continue;
            for(auto& u:t.taps)if(u.amount<0&&u.machine>=0){
                auto& m=p.module(u.machine);
                if(m.fuel==t.key)continue;
                double lot=-Netlist::pin(p,u.machine,t.key).amount;
                if(lot<2||abs(lot-round(lot))>eps)continue;
                auto& arm=b.assets.at(u.arm);
                auto& machine=b.device(u.machine);
                double peak=-u.amount*machine.capacity(m)/machine.load;
                if(peak<1.-eps)continue;
                auto& old=p.hw.at(arm.name);
                int batch=0;
                auto divides=[&](int q){return abs(remainder(lot,double(q)))<eps;};
                for(int q=1;q<=min(255,p.hw.hand(old,t.key));++q)if(divides(q))batch=q;
                for(auto& a:p.hw.arms){
                    if(!a.full||a.weight>old.weight||(!arm.stroke.active()&&old.reach!=a.reach)||
                       !arm.stroke.legal(a,arm.dir))continue;
                    for(int q=min(255,p.hw.hand(a,t.key));q>batch;--q)if(divides(q)&&arm.stroke.rate(a,q)>=peak*1.25){
                        arm.name=a.name;arm.stack=batch=q;break;
                    }
                }
            }
        }
    }

    // Match one arm per track to distinct base tiles along a single face.
    // Up to three tracks can be reached from that face. The freed side
    // is part of the packing decision, before power, pin and path search.
    optional<Bank> gather(const vector<int>& ids,int first,int n,int top,int gap,
                          const vector<string>& solids)const{
        int z=p.module(ids[first]).size,ports=int(solids.size());
        if(ports<1||ports>min(3,z))return {};
        Bank b;
        b.size={z+1+ports,z*n+gap};
        for(auto& k:solids)b.tracks.push_back({k,-1,2,0,{}});
        for(int i=0;i<n;++i){
            int id=ids[first+i],y=top+z*i;
            Point origin{1+ports,y};
            b.devices.push_back({id,{origin,0,graph.load[id]}});
            vector<vector<Transfer>> candidates(ports,vector<Transfer>(z));
            for(int k=0;k<ports;++k){
                auto& receiver=p.module(id);
                double cap=receiver.cap;
                // A shared strip may select a lower measured rating. Keep
                // the arm face open until the actual coverage and peak
                // transfer are known. mixCoverage checks every final hand.
                bool adjustableField=p.optimizeBeacons&&receiver.beacon>=0&&receiver.measured.size()>1;
                if(adjustableField)for(auto& [hits,v]:receiver.measured)
                    if(hits&&fcc::rates::atMost(graph.load[id],v.cap))cap=min(cap,v.cap);
                double load=graph.rate(p,id,solids[k])*cap/graph.load[id];
                int d=load<0?3:1;
                bool filter=p.module(id).filtered.contains(solids[k]);
                for(int slot=0;slot<z;++slot){
                    auto& option=candidates[k][slot];
                    if(!p.hw.adjustable){
                        for(auto& arm:p.hw.arms)if(!arm.full&&arm.reach==k+1&&(!filter||arm.filters>0)){
                            double rate=p.hw.beltRate(arm,solids[k]);
                            if(rate+eps<abs(load)*(adjustableField?1.:1.25)||!option.better(arm.weight,rate))continue;
                            option.price=arm.weight;option.capacity=rate;
                            option.arm=Asset::straight({ports,y+slot},{&arm,k+1,rate},d,solids[k]);
                            option.tap={ports-k-1,y+slot};
                        }
                    }else for(int at=0;at<z;++at)
                        option.face(p.hw,solids[k],{ports,y+slot},d,{ports-k-1,y+at},origin,z,{-1,0},load,filter);
                }
            }
            int best=INT_MAX;
            double speed=0;
            array<int,3> taken{},winner{};
            auto match=[&](auto&& self,int k,int price,double rate)->void{
                if(k==ports){
                    if(price<best||(price==best&&rate>speed+eps)){
                        best=price;speed=rate;winner=taken;
                    }
                    return;
                }
                for(int j=0;j<z;++j){
                    auto& v=candidates[k][j];
                    if(v.price==INT_MAX||price+v.price>best||find(taken.begin(),taken.begin()+k,j)!=taken.begin()+k)continue;
                    taken[k]=j;
                    self(self,k+1,price+v.price,rate+v.capacity);
                }
            };
            match(match,0,0,0.);
            if(best==INT_MAX)return {};
            for(int k=0;k<ports;++k){
                auto& v=candidates[k][winner[k]];
                v.arm.net=solids[k];
                b.tracks[k].taps.push_back({id,v.tap,graph.rate(p,id,solids[k]),int(b.assets.size())});
                b.assets.push_back(move(v.arm));
            }
        }
        return b;
    }
    Bank build(const Row& row,int first,int n,int liquids,bool gathered,bool opposed,
               const SupplySpacing* spacing=nullptr){
        Bank b;
        const auto& ids=row.devices;
        auto& m=p.module(ids[first]);
        int z=m.size;
        int gap=liquids>1&&n==1?4:(z==2||n==1||m.pins.size()>4)?2:clearance;
        if(p.inventory&&n==1&&z>=3&&m.pins.size()<=4&&liquids<=1)gap=clearance;
        int top=gap/2;
        const int stations=row.coupled()?int(max(ids.size(),row.suppliers.size())):n;
        b.size.y=z*stations+gap+(spacing?spacing->offset(stations-1):0);
        auto count=[&](const vector<int>& devices){return row.coupled()?int(devices.size()):n;};
        // Centre unequal columns on a common pitch. The gaps are available
        // to outside bases, power poles and other routes.
        auto yAt=[&](const vector<int>& devices,int i){
            return top+int(round(z*((i+.5)*stations/count(devices)-.5)))+(spacing?spacing->offset(i):0);
        };
        auto addArm=[&](Point q,int d,const string& key,Hardware::Pick choice){
            int id=int(b.assets.size());b.assets.push_back(Asset::straight(q,choice,d,key));return id;
        };
        auto makeTrack=[&](const string& key,int dir)->Track&{
            b.tracks.push_back({key,-1,dir,0,{}});return b.tracks.back();
        };
        auto keys=[&](const vector<int>& devices){
            vector<string> pins;
            for(auto& x:p.module(devices[first]).pins)if(!x.fluid&&x.key!=row.via)pins.push_back(x.key);
            auto load=[&](const string& key){
                double peak=0;
                for(int i=first;i<first+count(devices);i++)peak=max(peak,abs(graph.rate(p,devices[i],key)));
                return peak;
            };
            stable_sort(pins.begin(),pins.end(),[&](auto& a,auto& other){return load(a)>load(other);});
            return pins;
        };
        auto put=[&](const vector<int>& devices,int left,int turn){
            for(int i=0;i<count(devices);i++){
                int id=devices[first+i];
                b.devices.push_back({id,{{left,yAt(devices,i)},turn,graph.load[id]}});
            }
        };
        // Each face has a near belt and a second belt reached by a long arm.
        auto belt=[&](const vector<int>& devices,int left,int sign,int offset,const string& key,
                      int shift=0,int reserve=0){
            int x=sign<0?left-1:left+z;
            const auto& portions=feeds.get(devices[first],key);
            if(count(devices)==1&&portions.size()>1){
                if(portions.size()>2||z<2)throw Blocked(Conflict::Interface,"shared supply face",-1,key);
                int id=devices[first],d=sign<0?3:1;
                for(int j=0;j<2;++j){
                    Point base{x,yAt(devices,0)+(j?z-1:0)};
                    auto& part=portions[j];
                    auto arm=p.hw.pick(key,part.rate,offset,false,p.module(id).filtered.contains(key));
                    if(arm.rate+eps<part.rate||ranges::find(b.assets,base,&Asset::p)!=b.assets.end())
                        throw Blocked(Conflict::Interface,"shared supply pickup",-1,key);
                    auto& track=makeTrack(key,j?2:0);
                    track.inletGroup=part.inlet;
                    track.taps.push_back({id,base+Point{sign*offset,0},-part.rate,addArm(base,d,key,arm)});
                }
                return;
            }
            auto& track=makeTrack(key,2);
            for(int i=0;i<count(devices);i++){
                int id=devices[first+i];
                int y=yAt(devices,i)+(offset==2?(z==3&&i==0&&(count(devices)>1||top==0)?2:0):1)+shift;
                double q=graph.rate(p,id,key);
                int d=sign<0?3:1;
                auto pick=p.hw.beltPick(key,q,offset,p.module(id).filtered.contains(key));
                // Split a high-rate transfer over distinct adjacent taps.
                // Each arm owns its own pickup/drop tile and share of the cut.
                int base=yAt(devices,i);
                vector<int> slots;
                for(int yy=base;yy<base+z;yy++)
                    if(ranges::find(b.assets,Point{x,yy},&Asset::p)==b.assets.end()&&
                       ranges::none_of(b.tracks,[&](auto& t){
                           return t.dir<0&&ranges::find(t.taps,Point{x,yy},&Tap::p)!=t.taps.end();
                       }))slots.push_back(yy);
                // The desired pickup margin is a preference. The selected
                // inserter rate and the number of available taps are hard limits.
                double capacity=pick.rate;
                int arms=pick.taps(q,max(0,int(slots.size())-reserve));
                // Before committing several bases (or rejecting this row),
                // try a single angled stroke on the same machine face. Size
                // it for peak demand, not the average load of a partial row.
                if(p.hw.adjustable&&(arms>1||abs(q)>capacity+eps)){
                    Transfer single;
                    double peak=q*p.module(id).cap/graph.load[id];
                    for(int slot:slots)for(int at=base;at<base+z;++at)
                        single.face(p.hw,key,{x,slot},q<0?d:(d+2)%4,{x+sign*offset,at},
                                    {left,base},z,{sign,0},peak,p.module(id).filtered.contains(key));
                    if(single.price!=INT_MAX&&(single.price<=arms*pick.arm->weight||abs(q)>arms*capacity+eps)){
                        single.arm.net=key;
                        track.taps.push_back({id,single.tap,q,int(b.assets.size())});
                        b.assets.push_back(move(single.arm));
                        continue;
                    }
                }
                if(arms<1||abs(q)>arms*capacity+eps)throw Blocked(Conflict::Capacity,"inserter capacity",-1,key);
                stable_sort(slots.begin(),slots.end(),[&](int a,int c){return abs(a-y)<abs(c-y);});
                slots.resize(arms);
                ranges::sort(slots);
                for(int slot:slots){
                    int arm=addArm({x,slot},q<0?d:(d+2)%4,key,pick);
                    track.taps.push_back({id,{x+sign*offset,slot},q/arms,arm});
                }
            }
        };
        auto face=[&](const vector<int>& devices,int left,int sign,const vector<string>& facePins){
            require(facePins.size()<=2,"too many ports on face");
            for(int k=0;k<int(facePins.size());k++)belt(devices,left,sign,k+1,facePins[k]);
        };
        struct SharedInput {
            array<string,2> keys;
            vector<Hardware::Pick> pickups;
        };
        auto pairInputs=[&](vector<string>& remaining){
            // A shared pickup must carry both ingredients. Keep high-volume
            // inputs on a near arm unless both can be served by the long arm.
            // Other rows may withdraw upstream. Reserve at most one
            // mixed tail per material and never put a mixed stop inside
            // the prefix interleaving required by an overloaded trunk.
            auto terminal=[&](const string& k){
                if(graph.rate(p,ids[first],k)>=0||p.entry(k).through||p.outgoing(k)>0||p.retention.contains(k)||feeds.counts.contains(k))return false;
                if(graph.consumers.at(k)==n)return true;
                if(graph.carried.contains(k)&&graph.carried.at(k)>p.hw.lane(k)+eps)return false;
                for(auto& bank:banks)for(auto& t:bank.tracks)if(t.key==k&&t.mate>=0)return false;
                return true;
            };
            SharedInput mixed;
            int ia=-1,ic=-1,best=3;
            for(int a=0;a<int(remaining.size());a++)if(terminal(remaining[a])){
                for(int c=a+1;c<int(remaining.size());c++)if(terminal(remaining[c])){
                    const auto& one=remaining[a];
                    const auto& two=remaining[c];
                    int shared=int(graph.consumers.at(one)>n)+int(graph.consumers.at(two)>n);
                    if(shared>=best)continue;
                    vector<Hardware::Pick> pickups;
                    for(int i=first;i<first+n;++i){
                        auto pick=Asset::sharedPickup(p.hw,one,graph.rate(p,ids[i],one),
                                                       two,graph.rate(p,ids[i],two));
                        if(!pick.arm)break;
                        pickups.push_back(pick);
                    }
                    if(int(pickups.size())==n){
                        best=shared;ia=a;ic=c;
                        mixed.pickups=move(pickups);
                    }
                }
            }
            if(ia<0)throw Blocked(Conflict::Interface,"no feasible terminal pair",-1,m.key);
            mixed.keys={remaining[ia],remaining[ic]};
            remaining.erase(remaining.begin()+ic);
            remaining.erase(remaining.begin()+ia);
            return mixed;
        };
        auto commonBelt=[&](const SharedInput& mixed,int left,int sign,int offset){
            int start=int(b.tracks.size()),armX=sign<0?left-1:left+z;
            int x=armX+2*sign;
            for(int k=0;k<2;k++){
                auto& t=makeTrack(mixed.keys[k],2);
                t.mate=start+1-k;t.entry=k?3:1;t.feed={x+2*k-1,top-1};
                for(int i=0;i<n;i++){
                    int id=ids[first+i],y=top+z*i+offset;
                    int arm=k?b.tracks[start].taps[i].arm:addArm({armX,y},sign<0?3:1,mixed.keys[0],mixed.pickups[i]);
                    t.taps.push_back({id,{x,y},graph.rate(p,id,t.key),arm});
                }
            }
        };
        auto solids=keys(ids);
        if(n==1&&m.maturation&&row.via.empty())return cell(ids[first],solids);
        const auto selected=faces.find(ids.front());
        const string_view form=selected==faces.end()?string_view{}:string_view(selected->second);
        if(n==1&&row.via.empty()&&(form=="perimeter"||
           (form!="separate"&&solids.size()>size_t(liquids==1?1:2)&&p.hw.limit(2)==0&&m.draw.empty()&&m.charge.empty())))
            return cell(ids[first],solids);
        if(form.empty()&&gathered&&liquids==0&&row.via.empty()&&m.draw.empty()&&!feeds.split(ids[first]))
            if(auto one=gather(ids,first,n,top,gap,solids))return move(*one);
        if(!m.draw.empty()||!m.charge.empty()){
            require(n==1,"a startup point belongs to exactly one machine");
            stable_partition(solids.begin(),solids.end(),[&](auto& k){return m.draw.contains(k);});
            return cell(ids[first],solids);
        }
        if(n==1&&row.via.empty()&&z>=3&&feeds.split(ids[first]))return cell(ids[first],solids);
        // Allocate by reach, not item identity. Each face has up to two
        // independent belts. A pipe can cross both if its buried span and
        // the remaining inserter bases permit it. Keep the actual socket
        // free when assigning the hands. There are at most 4! permutations.
        if(form=="separate"){
            int turn=liquids?array{3,1,0,2}[m.pins.front().slot/z]:0;
            array<const Pin*,2> wet{};
            for(auto& pin:m.pins)if(pin.fluid){
                auto socket=fluidFace(pin.slot,turn,z);
                int side=socket.x<0?0:1;
                if((socket.x!=-1&&socket.x!=z)||wet[side])
                    throw Blocked(Conflict::Interface,"fluid face conflicts with pickups",-1,m.key);
                wet[side]=&pin;
            }
            vector<int> order(solids.size());
            iota(order.begin(),order.end(),0);
            // A far-only arm can require an empty near belt position.
            // Empty slots are interchangeable, so there are still at most 4! orders.
            if(ranges::any_of(solids,[&](auto& k){return graph.rate(p,ids[first],k)>0&&p.hw.layers(k)>1;}))
                order.resize(4,int(solids.size()));
            int height=b.size.y;
            do{
                b=Bank{};
                int lanes[2]{},hands[2]{};
                for(int i=0;i<int(order.size());++i)if(order[i]<int(solids.size())){
                    lanes[i%2]=i/2+1;
                    ++hands[i%2];
                }
                if(hands[0]+int(wet[0]!=nullptr)>z||hands[1]+int(wet[1]!=nullptr)>z)continue;
                if((wet[0]&&lanes[0]+1>p.hw.pipeReach)||(wet[1]&&lanes[1]+1>p.hw.pipeReach))continue;
                auto width=[&](int side){return 1+lanes[side]+2*int(wet[side]!=nullptr);};
                int left=width(0);
                b.size={left+z+width(1),height};
                put(ids,left,turn);
                for(int side:{0,1})if(wet[side]){
                    auto& pin=*wet[side];
                    auto q=fluidFace(pin.slot,turn,z);
                    int span=1+lanes[side],sign=side?1:-1;
                    auto& t=makeTrack(pin.key,-1);
                    if(lanes[side])t.bypass={sign*span,0};
                    int x=left+q.x+sign*(lanes[side]?span+1:1);
                    for(int y=top+q.y;y<=top+q.y+z*(n-1);++y)t.manifold.push_back({x,y});
                    for(int j=0;j<n;++j){
                        int id=ids[first+j];
                        t.taps.push_back({id,Point{left,top+j*z}+q,graph.fluidRate(p,id,pin),-1});
                    }
                }
                try{
                    for(int i=0;i<int(order.size());++i)if(order[i]<int(solids.size())){
                        int side=i%2,reach=i/2+1;
                        belt(ids,left,side?1:-1,reach,solids[order[i]],0,lanes[side]-reach);
                    }
                    return b;
                }catch(const Blocked& e){
                    if(e.conflict!=Conflict::Capacity&&e.conflict!=Conflict::Interface)throw;
                }
            }while(next_permutation(order.begin(),order.end()));
            throw Blocked(Conflict::Interface,"face capacity",-1,m.key);
        }
        if(n==1&&row.via.empty()&&liquids>=2&&z>=3&&solids.size()>4)return cell(ids[first],solids);
        if(n==1&&liquids==1&&z>=3&&(solids.size()>=4||(!solids.empty()&&
           (abs(graph.rate(p,ids[first],solids.front()))>min(p.hw.lane(solids.front())/2,4.8*z)+eps||
            (solids.size()>1&&abs(graph.rate(p,ids[first],solids[1]))>p.hw.limit(2,solids[1])+eps)))))
            return cell(ids[first],solids);
        if(n==1&&!liquids&&!solids.empty()&&row.via.empty()&&z>=3&&
           (solids.size()>4||abs(graph.rate(p,ids[first],solids.front()))>4.8+eps||
            (solids.size()>2&&abs(graph.rate(p,ids[first],solids[2]))>2.5+eps)))
            return cell(ids[first],solids);
        if(!row.via.empty()){
            auto sources=keys(row.suppliers);
            int a=int(sources.size())+1, c=a+z+1;
            put(row.suppliers,a,0);put(ids,c,0);
            face(row.suppliers,a,-1,sources);face(ids,c,1,solids);
            b.size.x=c+z+1+int(solids.size());
            vector<Shipment> edges;
            if(row.coupled())edges=row.edges;
            else edges.assign(row.edges.begin()+first,row.edges.begin()+first+n);
            optional<Bank> best;
            tuple<int,int,double> score{INT_MAX,INT_MAX,0.};
            // Try the common aisle, touching sides and staggered columns.
            // Every port on the moving side follows the corresponding body.
            auto tryPair=[&](Point shift){
                Bank candidate=b;
                candidate.size.x+=shift.x;
                for(auto& [_,v]:candidate.devices)if(v.origin.x>=c)v.origin=v.origin+shift;
                for(auto& arm:candidate.assets)if(arm.p.x>=c)arm.p=arm.p+shift;
                for(auto& t:candidate.tracks)for(auto& u:t.taps)if(u.p.x>=c)u.p=u.p+shift;
                if(!direct.install(candidate,edges))return;
                int cost=0;
                double slack=0;
                for(auto& link:candidate.direct){
                    auto& arm=candidate.assets[link.arm];
                    cost+=p.hw.at(arm.name).weight;
                    slack+=(arm.stack?-1:1)*arm.armRate(p.hw,true)/link.flow.rate;
                }
                int area=candidate.size.x*candidate.size.y;
                auto rank=opposed?tuple{cost,area,-slack}:tuple{area,cost,-slack};
                if(rank<score){score=rank;best=move(candidate);}
            };
            tryPair({});
            if(p.hw.adjustable){
                tryPair({-1,0});
                if(gap>=2){
                    for(int dy:{-1,1}){
                        tryPair({-1,dy});
                        tryPair({0,dy});
                    }
                }
            }
            if(!best)throw Blocked(Conflict::Interface,"unreachable direct transfers",-1,row.via);
            return move(*best);
        }else if(liquids==2&&n>1){
            // Each fluid owns a header parallel to the machine row. A socket
            // crosses the first header (or a near belt) using two pipe ends.
            auto& firstPin=m.pins[0];auto& secondPin=m.pins[1];
            int turn=array{3,1,0,2}[firstPin.slot/z];
            auto a=fluidFace(firstPin.slot,turn,z),c=fluidFace(secondPin.slot,turn,z);
            bool together=c.x<0;
            bool mixed=solids.size()==3;
            if(together&&mixed)throw Blocked(Conflict::Interface,"shared fluid face has too many pickups",-1,m.key);
            SharedInput pair;
            if(mixed)pair=pairInputs(solids);
            auto near=[&](int k){
                for(int i=first;i<first+n;++i)
                    if(abs(graph.rate(p,ids[i],solids[k]))>p.hw.limit(2,solids[k])+eps)return true;
                return false;
            };
            bool leftNear=together||(!solids.empty()&&near(0));
            bool rightNear=!together&&!mixed&&solids.size()>1&&near(1);
            int left=leftNear?4:solids.empty()?2:3;
            int right=together?1+int(solids.size()):rightNear||mixed?4:solids.size()>1?3:2;
            b.size.x=left+z+right;
            put(ids,left,turn);
            auto header=[&](const Pin& wet,Point socket,bool cross){
                int side=socket.x<0?-1:1;
                auto& t=makeTrack(wet.key,-1);
                if(cross)t.bypass={2*side,0};
                int x=left+socket.x+side*(cross?3:1);
                for(int y=top+socket.y;y<=top+socket.y+z*(n-1);++y)t.manifold.push_back({x,y});
                for(int i=0;i<n;++i){
                    int id=ids[first+i];
                    t.taps.push_back({id,Point{left,top+z*i}+socket,graph.fluidRate(p,id,wet),-1});
                }
            };
            header(firstPin,a,!together&&leftNear);
            header(secondPin,c,together||rightNear);
            if(together)face(ids,left,1,solids);
            else{
                if(mixed)commonBelt(pair,left,1,c.y==1?2:1);
                for(int k=0;k<int(solids.size());k++){
                    int sign=k?1:-1,offset=(k?rightNear:leftNear)?1:2;
                    if((k?rightNear:leftNear)){belt(ids,left,k?1:-1,1,solids[k]);continue;}
                    auto& lane=makeTrack(solids[k],2);
                    for(int i=0;i<n;i++){
                        int id=ids[first+i];
                        double q=graph.rate(p,id,solids[k]);
                        Point pos{left+(sign<0?-1:z),top+z*i+((k?c.y:a.y)==1?0:1)};
                        auto arm=p.hw.beltPick(solids[k],q,offset,m.filtered.contains(solids[k]));
                        int aid=addArm(pos,(q>0)==(sign>0)?3:1,solids[k],arm);
                        lane.taps.push_back({id,pos+Point{sign*offset,0},q,aid});
                    }
                }
            }
        }else if(liquids==1){
            // The pipe occupies the left face. A 2x2 device still has two
            // pickup positions on the other side, including the no-belt case.
            require(solids.size()<=(z==2?2u:5u),"unsupported wet face "+m.key);
            auto wet=*ranges::find(m.pins,true,&Pin::fluid);
            int turn=array{3,1,0,2}[wet.slot/z];
            int left=solids.size()==5?4:solids.size()>=3?3:2;
            put(ids,left,turn);
            Point socket=fluidFace(wet.slot,turn,z);
            auto& t=makeTrack(wet.key,-1);
            for(int y=top+socket.y;y<=top+socket.y+z*(n-1);y++)t.manifold.push_back({left-2,y});
            for(int i=0;i<n;i++){
                int id=ids[first+i];
                t.taps.push_back({id,Point{left,top+z*i}+socket,graph.fluidRate(p,id,wet),-1});
            }
            bool shared=solids.size()>=4;
            if(shared){
                auto pair=pairInputs(solids);
                commonBelt(pair,left,1,1);
            }
            if(shared&&solids.size()==3){
                auto pair=pairInputs(solids);
                commonBelt(pair,left,-1,socket.y==1?2:1);
            }else if(solids.size()==3||(shared&&solids.size()==2)){
                auto key=solids.back();solids.pop_back();
                auto& lane=makeTrack(key,2);
                for(int i=0;i<n;i++){
                    int id=ids[first+i];double q=graph.rate(p,id,key);
                    int y=top+z*i+(socket.y==1?(i==0&&n>1?2:0):1);
                    int arm=addArm({left-1,y},q<0?3:1,key,p.hw.beltPick(key,q,2,m.filtered.contains(key)));
                    lane.taps.push_back({id,{left-3,y},q,arm});
                }
            }
            if(shared){
                belt(ids,left,1,1,solids[0],1);
                b.size.x=left+z+4;
            }else{
                face(ids,left,1,solids);b.size.x=left+z+1+int(solids.size());
            }
        }else if(solids.size()==5){
            // A terminal pair can share the two lanes without a separator.
            auto mixed=pairInputs(solids);
            int left=4;
            put(ids,left,0);
            b.size.x=left+z+3;
            face(ids,left,1,{solids[0],solids[2]});
            belt(ids,left,-1,1,solids[1],1);
            commonBelt(mixed,left,-1,1);
        }else{
            require((liquids||!solids.empty())&&solids.size()<=4,"unsupported device");
            // A dedicated external feed can take recipe-sized batches.
            // A shared feed must keep its place in the pickup order.
            // At equal rates favour a final drop that can clear every craft.
            for(int i=2;i<int(solids.size());++i){
                auto& out=solids[i];
                double rate=graph.rate(p,ids[first],out);
                if(rate<=0||p.outgoing(out)<=0||m.stochastic.contains(out)||graph.consumers.contains(out))continue;
                auto handles=[&](const string& key,int reach,double swings){
                    return ranges::any_of(p.hw.arms,[&](const auto& a){
                        return !a.full&&a.covers(reach)&&a.swings+eps>=swings&&
                               p.hw.beltRate(a,key)+eps>=rate&&(!m.filtered.contains(key)||a.filters>0);
                    });
                };
                if(handles(out,2,m.cap)||!handles(out,1,m.cap))continue;
                for(int j=1;j>=0;--j){
                    auto& in=solids[j];
                    if(abs(graph.rate(p,ids[first],in)+rate)>eps||p.boundary.at(in)<=0||
                       graph.consumers.at(in)!=1||!handles(in,2,0))continue;
                    swap(in,out);break;
                }
            }
            vector<string> a,c;
            for(int i=0;i<int(solids.size());i++)((i%2!=0)?c:a).push_back(solids[i]);
            int turn=0;
            for(;turn<4;++turn){
                bool blocked=false;
                for(auto& pin:m.pins)if(pin.fluid){
                    auto q=fluidFace(pin.slot,turn,z);
                    if((q.x<0&&!a.empty())||(q.x==z&&!c.empty()))blocked=true;
                }
                if(!blocked)break;
            }
            if(turn==4)throw Blocked(Conflict::Interface,"fluid face conflicts with pickups",-1,m.key);
            int left=max(liquids?2:1,1+int(a.size()));
            put(ids,left,turn);face(ids,left,-1,a);face(ids,left,1,c);
            b.size.x=left+z+max(liquids?2:1,1+int(c.size()));
            for(auto& x:m.pins)if(x.fluid){
                auto& t=makeTrack(x.key,-1);
                t.taps.push_back({ids[first],Point{left,top}+fluidFace(x.slot,turn,z),
                                  graph.fluidRate(p,ids[first],x),-1});
            }
        }
        return b;
    }
};
}

#include "placement/recycle_rows.hpp"
#include "placement/discharge.hpp"
#include "placement/collection.hpp"
#include "placement/staging.hpp"
#include "placement/beacon_rows.hpp"
#include "placement/fluid_rows.hpp"
