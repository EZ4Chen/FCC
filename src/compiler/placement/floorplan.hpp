#pragma once
#include "search/permutation.hpp"
#include "placement/layout.hpp"

namespace physical {

// A failed cross-bank field is conditional on the poses. Keep the bank
// interiors (including their own measured covers) and solve a different
// packing on the existing separation DAG. For every i before j require
// end_i <= start_j, fieldEnd_i <= receiverStart_j and the converse.
// A prefix maximum per constraint gives the least nonnegative shifts
// for these orders in O(B log B + assets + machines) per axis.
inline bool separateFields(Floorplan& floor,const Mapping& map,int limit){
    auto candidate=floor;
    for(int axis:{0,1}){
        auto coord=[&](Point q){return axis?q.y:q.x;};
        struct Span {
            int lo=INT_MAX,hi=INT_MIN;
            void include(int start,int width){lo=min(lo,start);hi=max(hi,start+width);}
        };
        struct Box {Span body,field,receiver;int shift=0;};
        vector<Box> boxes(map.banks.size());
        vector<int> begin,end;
        for(int i=0;i<int(boxes.size());++i){
            auto& bank=map.banks[i];
            auto& pose=floor.poses[i];
            auto& box=boxes[i];
            box.body.include(coord(pose.pos),coord(bank.box(pose.turn)));
            for(auto& a:bank.assets)if(a.beacon>=0){
                auto& tower=map.p.beacons[a.beacon];
                box.field.include(coord(bank.placed(map.p,a,pose).p)-tower.radius,tower.side+2*tower.radius);
            }
            for(auto& [id,d]:bank.devices){
                auto& m=map.p.module(id);
                if(m.thermal||m.maturation)continue;
                auto placed=bank.placed(map.p,id,d,pose);
                box.receiver.include(coord(placed.origin),coord(m.extent(placed.turn)));
            }
            begin.push_back(i);
        }
        end=begin;
        ranges::sort(begin,{},[&](int i){return boxes[i].body.lo;});
        ranges::sort(end,{},[&](int i){return boxes[i].body.hi;});
        int body=INT_MIN,field=INT_MIN,receiver=INT_MIN;
        size_t k=0;
        for(int i:begin){
            auto& b=boxes[i];
            while(k<end.size()&&boxes[end[k]].body.hi<=b.body.lo){
                auto& a=boxes[end[k++]];
                body=max(body,a.body.hi+a.shift);
                if(a.field.hi!=INT_MIN)field=max(field,a.field.hi+a.shift);
                if(a.receiver.hi!=INT_MIN)receiver=max(receiver,a.receiver.hi+a.shift);
            }
            auto clear=[&](int high,int low){
                if(high!=INT_MIN&&low!=INT_MAX)b.shift=max(b.shift,high-low);
            };
            clear(body,b.body.lo);clear(field,b.receiver.lo);clear(receiver,b.field.lo);
            auto& pos=candidate.poses[i].pos;
            (axis?pos.y:pos.x)+=b.shift;
            auto& span=axis?candidate.height:candidate.width;
            span=max(span,b.body.hi+b.shift);
            if(1LL*candidate.height*candidate.width>limit)return false;
        }
    }
    if(candidate.poses==floor.poses)return false;
    floor=move(candidate);
    return true;
}

// Open a continuous service aisle along a group of independent supply
// belts. The two sides move as rigid sets, preserving their clearances.
// A proposal has to pay for any additional land in the ordinary ranking.
inline bool openAisle(Floorplan& floor,const Mapping& map,const FactoryState& s,int limit){
    struct Demand {int lanes=0;vector<int> receivers;};
    std::map<pair<string,int>,Demand> demand;
    for(auto& c:s.circuits){
        if(c.fluid||c.output||c.laneSupply||map.p.hw.belts[c.tier].splitter.empty())continue;
        vector<int> banks;
        for(int id:c.tracks){
            auto& t=s.tracks[id];
            if(t.group>=0&&t.rate()<0&&t.mate<0&&!t.ordered&&!t.intakeOrder)banks.push_back(t.group);
        }
        if(banks.size()<2)continue;
        bool horizontal=c.input?bool(c.inward%2):floor.width>=floor.height;
        auto& group=demand[{c.key,horizontal}];
        ++group.lanes;
        group.receivers.insert(group.receivers.end(),banks.begin(),banks.end());
    }
    if(demand.empty())return false;
    auto best=ranges::max_element(demand,{},[](auto& q){return q.second.receivers.size();});
    auto& group=best->second;
    bool horizontal=best->first.second;
    auto axis=[&](Point v){return horizontal?v.y:v.x;};
    vector<int> lo,hi,mid;
    for(int i=0;i<int(floor.poses.size());++i){
        auto& a=floor.poses[i];
        lo.push_back(axis(a.pos));
        hi.push_back(lo.back()+axis(map.banks[i].box(a.turn)));
        mid.push_back((hi.back()+lo.back())/2);
    }
    int shift=0,cut=0;
    long long bestCost=LLONG_MAX;
    for(int line:mid){
        int before=0,after=axis({floor.width,floor.height});
        for(int i=0;i<int(mid.size());++i){
            if(mid[i]<line)before=max(before,hi[i]);
            else after=min(after,lo[i]);
        }
        if(!before)continue;
        int extra=max(0,before+group.lanes+1-after);
        if(int64_t(floor.area())+int64_t(extra)*(horizontal?floor.width:floor.height)>limit)continue;
        long long cost=int64_t(extra)*(horizontal?floor.width:floor.height);
        for(int id:group.receivers)cost+=abs(mid.at(id)+(mid[id]>=line?extra:0)-before);
        if(cost<bestCost){bestCost=cost;shift=extra;cut=line;}
    }
    if(!shift)return false;
    (horizontal?floor.height:floor.width)+=shift;
    for(int i=0;i<int(mid.size());++i)if(mid[i]>=cut){
        auto& pos=floor.poses[i].pos;
        (horizontal?pos.y:pos.x)+=shift;
    }
    return true;
}

// A pair of orders gives one separation axis for every pair of banks. Longest
// paths place them without overlap. Positions are derived, not a starting map.
class Floorplanner {
    const Mapping& m;
    // Compile one- and two-stop nets into linear boundary terms and
    // weighted pair distances. These are exact HPWL identities. Longer
    // nets retain one full bounding box, including their boundary pin.
    struct Link {vector<int> terminals; int edge;};
    struct Pair {int a,b,x,y;};
    vector<Link> nets;
    const DeliverySpace& deliveries;
    vector<Pair> pairs;
    vector<pair<int,int>> linear;
    int eastWeight=0;
    vector<array<Point,2>> boxes;
    vector<array<Point,4>> clearance;
    vector<Point> centers;
    struct Mouth {int bank,dir,edge;Point local;};
    vector<Mouth> contacts;
    vector<bool> oriented;
    int count;
    struct Sequence {
        vector<int> order,rank,turn;
    };
    vector<Point> xy,wh,latest,front;
    // A spatial group does not fuse the service stations. In particular
    // each machine keeps its own fluid sockets and potential seed site.
    struct Offset {int member; Point delta;};
    struct Cluster {int parent; Point size; vector<Offset> offsets;};
    vector<Cluster> clusters;
    vector<int> owner;
    struct StockEdge {int from,to;double weight;};
    vector<StockEdge> stockEdges;
    // A sparse transportation plan is a placement hint, never a binding
    // assignment. In particular one bank can straddle several service areas.
    struct Terminal {int bank; array<Point,4> offset;};
    struct Segment {Terminal a,b;double weight;};
    vector<Segment> corridors;
    vector<int> cohort;
public:
    // Intersect cumulative intervals, without rounding either side to a
    // whole station. The unmatched remainder stays on the common trunk.
    // O(ports) links, regardless of the number of source/destination pairs.
    size_t priceCorridors(){
        struct End {Terminal pin;double amount;};
        struct Line {vector<End> give,take;bool fluid=false;};
        map<string,Line> lines;
        for(int i=0;i<count;++i){
            auto& bank=m.banks[i];
            for(auto& t:bank.tracks){
                if(t.taps.empty()||deliveries.supports.contains(t.key))continue;
                double q=t.rate();
                if(abs(q)<=eps)continue;
                auto& line=lines[t.key];
                line.fluid=t.dir<0;
                auto& side=q>0?line.give:line.take;
                auto& end=side.emplace_back();
                end.amount=abs(q);
                end.pin.bank=i;
                for(int r=0;r<4;++r){
                    auto box=boxes[i][r%2];
                    auto mid=Point{box.x/2,box.y/2};
                    auto a=bank.position({{},r},t.taps.front().p);
                    auto b=bank.position({{},r},t.taps.back().p);
                    end.pin.offset[r]=clearance[i][r]+Point{(a.x+b.x)/2,(a.y+b.y)/2}-mid;
                }
            }
        }
        for(auto& [key,line]:lines){
            auto& a=line.give;auto& b=line.take;
            if(a.size()+b.size()<3)continue;
            auto link=[&](const End& u,const End& v,double weight){
                if(u.pin.bank==v.pin.bank)return;
                oriented[u.pin.bank]=oriented[v.pin.bank]=true;
                corridors.push_back({u.pin,v.pin,weight});
            };
            // Same-side stations may share a header even on a pure import
            // or export. Distinct socket positions reward parallel headers
            // on banks carrying several different fluids.
            double width=line.fluid?m.p.hw.boundaryRate():m.p.hw.lane(key);
            for(auto side:{&a,&b})for(size_t i=1;i<side->size();++i){
                auto& u=side->at(i-1);auto& v=side->at(i);
                link(u,v,line.fluid?1.:min(1.,min(u.amount,v.amount)/width));
            }
            for(size_t i=0,j=0;i<a.size()&&j<b.size();){
                double q=min(a[i].amount,b[j].amount);
                link(a[i],b[j],q/width);
                a[i].amount-=q;b[j].amount-=q;
                if(a[i].amount<=eps)++i;
                if(b[j].amount<=eps)++j;
            }
        }
        return corridors.size();
    }
    // Soft spans rather than rigid super-banks. A bank with cross-region
    // transfers belongs to every incident span and can still rotate/move.
    void attractCycle(const Mapping& rows,const retention::CycleRegion& r){
        if(r.anchor.empty())return;
        auto labels=rows.p.cells(r);
        // The ordinary routing gap counts belt crossings only. In the
        // split proposal leave one surface step for a header to turn out
        // of each incident bank. No margin is imposed on other proposals.
        for(int i=0;i<int(rows.banks.size());++i){
            if(ranges::none_of(rows.banks[i].tracks,[&](auto& t){
                return t.dir<0&&r.local.contains(t.key);
            }))continue;
            auto& pad=clearance[i];
            for(auto& side:pad){side.x=max(side.x,1);side.y=max(side.y,1);}
            for(int turn=0;turn<2;++turn)
                boxes[i][turn]=rows.banks[i].box(turn)+pad[turn]+pad[turn+2];
        }
        int ports=int(rows.p.primingFluids.size());
        for(auto& key:r.local)if(rows.p.primingFluids.contains(key))ports+=r.parts-1;
        if(ports)minimum.x=max(minimum.x,6+ports*(rows.p.hw.tank.size+2));
        vector<set<int>> groups(r.parts);
        map<pair<int,string>,set<int>> legs;
        cohort.assign(count,r.parts);
        for(int i=0;i<int(rows.banks.size());++i)for(auto& device:rows.banks[i].devices){
            int cell=labels.at(device.first);
            if(cell<0)continue;
            groups[cell].insert(i);
            cohort[i]=min(cohort[i],cell);
            for(auto& pin:rows.p.module(device.first).pins)
                if(rows.p.domain(r).materials.contains(pin.key))legs[{cell,pin.key}].insert(i);
        }
        for(auto& group:groups)if(group.size()>1)
            nets.push_back({{group.begin(),group.end()},0});
        // Price consecutive conversion spans inside a region even when
        // the physical header is shared. No supplier identity is pinned.
        for(auto& [id,leg]:legs)if(leg.size()>1&&leg!=groups[id.first])
            nets.push_back({{leg.begin(),leg.end()},0});
    }
private:
    // For the next bank of rank r, front[r] holds the largest right
    // edge of earlier, lower-ranked banks and the largest top edge of
    // earlier, higher-ranked ones. X is nondecreasing, Y nonincreasing.
    // Propagate each new edge only as far as it changes those bounds.
    int target;
    Point inset{},margin{},minimum{};
    Point outline()const{
        return {max(minimum.x,extent.x+margin.x),max(minimum.y,extent.y+margin.y)};
    }
    double ratio;
    bool shaped=false,expand=false;
    Point extent;
    template<bool save=false>
    double measure(const Sequence& s,double pressure){
        extent={};
        fill(front.begin(),front.end(),Point{});
        for(int i:s.order){
            int r=s.rank[i];
            auto size=boxes[i][s.turn[i]&1];
            if(!clusters.empty()&&owner[i]>=0){
                auto& group=clusters[owner[i]];
                if(i!=group.parent)continue;
                size=group.size;
            }
            const Point pos=front[r];
            if constexpr(save){wh[i]=size;xy[i]=pos;}
            centers[i]={pos.x+size.x/2,pos.y+size.y/2};
            int right=pos.x+size.x,top=pos.y+size.y;
            extent.x=max(extent.x,right);
            extent.y=max(extent.y,top);
            for(int j=r+1;j<count&&front[j].x<right;++j)front[j].x=right;
            for(int j=r-1;j>=0&&front[j].y<top;--j)front[j].y=top;
        }
        auto [width,height]=outline();
        double wire=eastWeight*width;
        for(auto& group:clusters){
            auto start=centers[group.parent]-Point{group.size.x/2,group.size.y/2};
            for(auto [i,q]:group.offsets){
                auto size=boxes[i][0];
                centers[i]=start+q+Point{size.x/2,size.y/2};
            }
        }
        for(auto& link:stockEdges)
            wire+=link.weight*distance(centers[link.from],centers[link.to]);
        auto portAt=[&](const Terminal& t){return centers[t.bank]+t.offset[s.turn[t.bank]];};
        for(auto& link:corridors)
            wire+=link.weight*distance(portAt(link.a),portAt(link.b));
        for(auto [i,c]:linear)wire+=c*centers[i].x;
        for(auto [i,j,x,y]:pairs)
            wire+=x*abs(centers[i].x-centers[j].x)+y*abs(centers[i].y-centers[j].y);
        for(auto& net:nets){
            int l=width,r=0,t=height,b=0;
            for(int i:net.terminals){
                auto [x,y]=centers[i];
                l=min(l,x);r=max(r,x);t=min(t,y);b=max(b,y);
            }
            if(net.edge&1)b=height;
            if(net.edge&2)l=0;
            if(net.edge&4)t=0;
            if(net.edge&8)r=width;
            wire+=(r-l+b-t)*(net.terminals.size()>3?3:2);
        }
        wire+=deliveries.evaluate([&](const DeliverySpace::Pin& pin){
            int i=pin.bank,turn=s.turn[i];
            auto size=boxes[i][turn&1];
            return centers[i]-Point{size.x/2,size.y/2}+clearance[i][turn]+pin.offset[turn];
        });
        // Score the actual two faces of each independently movable
        // junction. The shorter assignment is also the one used at bind.
        auto placed=[&](int i,Point q){
            int turn=s.turn[i];
            auto& bank=m.banks[i];
            auto size=bank.box(turn);
            Point origin=centers[i]-Point{size.x/2,size.y/2}+inset;
            return origin+rotateBy(q,turn)-corner(bank.size,turn);
        };
        for(size_t i=0;i<m.streams.size();++i){
            auto& leg=m.streams[i];
            auto source=[&](const Collection::Link& link){
                return placed(link.src,link.start(m.banks[link.src].assets[link.from]));
            };
            auto& dest=m.banks[leg.dst].assets[leg.to];
            Point a=source(leg),x=placed(leg.dst,leg.end(dest));
            if(i+1<m.streams.size()&&m.streams[i+1].second){
                auto& other=m.streams[++i];
                Point b=source(other),y=placed(leg.dst,other.end(dest));
                wire+=min(distance(a,x)+distance(b,y),distance(a,y)+distance(b,x));
            }else wire+=distance(a,x);
        }
        for(auto& port:contacts){
            int direction=(port.dir+s.turn[port.bank])%4;
            int edge=port.edge<0?direction:port.edge;
            wire+=edgeDistance(placed(port.bank,port.local),edge,width,height);
            if(port.edge>=0&&(direction+2)%4!=edge)wire+=min(width,height);
        }
        int area=width*height;
        double shape=abs(width-ratio*height);
        if(shaped){
            // The smaller the area required to inscribe this packing in
            // the chosen aspect, the less blank space needs to be routed.
            // External I/O corridors shrink incompletely at legalization.
            // Compare the requested outline to the usable row envelope.
            shape=abs((width-margin.x*.5)-ratio*(height-margin.y*.5))/sqrt(ratio);
            return wire+pressure*max(0,area-target)+.06*area+(12+count)*shape;
        }
        return wire+pressure*max(0,area-target)+area*.04+5*shape;
    }
    Floorplan materialize(const Sequence& s,double bias){
        auto [width,height]=outline();
        // A placement budget is a ceiling. Keep a compact packing as a
        // candidate alongside proposals with room for extra routes.
        while(expand&&((width+1)*height<=target||width*(height+1)<=target)){
            if(width*(height+1)>target||((width+1)*height<=target&&width<ratio*height))++width;
            else ++height;
        }
        Floorplan result{width,height,vector<Pose>(count)};
        for(int a=count-1;a>=0;--a){
            int i=s.order[a];
            if(!clusters.empty()&&owner[i]>=0&&clusters[owner[i]].parent!=i)continue;
            Point q{width-margin.x,height-margin.y};
            for(int b=a+1;b<count;++b){
                int j=s.order[b];
                if(!clusters.empty()&&owner[j]>=0&&clusters[owner[j]].parent!=j)continue;
                if(s.rank[i]<s.rank[j])q.x=min(q.x,latest[j].x);
                else q.y=min(q.y,latest[j].y);
            }
            latest[i]=q-wh[i];
            auto coord=[&](int lo,int hi,int range,int length){
                double fraction=(lo+length*.5)/range;
                return lo+int(round((hi-lo)*clamp(bias+.35*(fraction-.5),0.,1.)));
            };
            Point pos{inset.x+coord(xy[i].x,latest[i].x,extent.x,wh[i].x),
                      inset.y+coord(xy[i].y,latest[i].y,extent.y,wh[i].y)};
            if(!clusters.empty()&&owner[i]>=0){
                for(auto [id,offset]:clusters[owner[i]].offsets)
                    result.poses[id]={pos+offset+clearance[id][0],0,{}};
            }else result.poses[i]={pos+clearance[i][s.turn[i]],s.turn[i],{}};
        }
        return result;
    }
public:
    // Estimate simultaneous crossings per row of banks. A fast track
    // cannot borrow the underground layer of a slower belt. This is a
    // spacing proposal only. Detailed routing still checks every crossing.
    static int routingGap(const Mapping& m){
        if(m.banks.size()<2)return 0;
        auto& hw=m.p.hw;
        auto& rules=hw.channels;
        double demand=0;
        for(auto& b:m.banks)for(auto& t:b.tracks)if(t.dir>=0&&t.mate<0){
            bool input=m.p.boundary.at(t.key)>0;
            int grade=hw.tier(t.key,abs(t.rate()),input);
            int span=0;
            for(int j=grade;j<=rules.layers;++j)span+=rules.span[j];
            demand+=1./max(1,span);
        }
        return clamp(int(ceil(demand/sqrt(double(m.banks.size()))))-1,0,rules.reach);
    }
    Floorplanner(const Mapping& mapping,int gap,const DeliverySpace& spaceOfDeliveries,bool byDelivery,bool priceTaps):
        m(mapping),deliveries(spaceOfDeliveries),count(int(mapping.banks.size())),
        xy(count),wh(count),latest(count),front(count),target(0),ratio(1.){
        vector<int> coefficient(count);
        centers.resize(count);
        oriented.resize(count);
        // A measured field can overlap another row. Pack the actual
        // footprint and validate the receivers at their final positions.
        // Exact coverage still needs the original separation.
        for(auto& bank:m.banks){
            array<Point,4> pad{};
            if(count>1&&m.p.heat&&m.p.heat->cold)
                for(auto& side:pad)side={1,1};
            for(auto& a:bank.assets)if(a.beacon>=0&&!m.p.optimizeBeacons){
                const auto& spec=m.p.beacons.at(a.beacon);
                for(int r=0;r<4;++r){
                    Point q=bank.placed(m.p,a,{{},r}).p;
                    pad[r].x=max(pad[r].x,spec.radius-q.x);
                    pad[r].y=max(pad[r].y,spec.radius-q.y);
                }
            }
            for(int r=0;r<4;++r){
                int half=(gap+r/2)/2;
                pad[r].x=max(pad[r].x,half);
                pad[r].y=max(pad[r].y,half);
            }
            // Opposite rotations exchange leading and trailing margins.
            boxes.push_back({bank.box(0)+pad[0]+pad[2],bank.box(1)+pad[1]+pad[3]});
            clearance.push_back(pad);
        }
        map<string,set<int>> adj;
        map<pair<string,fcc::sharing::Claim>,set<int>> services;
        map<pair<string,int>,set<int>> withdrawals;
        map<string,int> inlets,outlets;
        set<string> fluids;
        set<string> otherTerminals,secondLanes;
        for(int i=0;i<count;++i){
            auto& bank=m.banks[i];
            oriented[i]=!bank.collection.belts.empty()||ranges::any_of(bank.tracks,[](auto& t){
                return t.separateInlet&&t.entry>=0&&t.mate<0;
            });
            for(auto& t:bank.tracks){
                if(t.sortedStart()||(t.separateOutlet&&t.taps.size()==1&&oriented[i]))
                    contacts.push_back({i,t.dir,(m.p.outDir(t.key)+2)%4,t.taps.back().p});
                else if(t.separateInlet&&t.mate<0&&t.entry>=0&&oriented[i])
                    contacts.push_back({i,t.entry,-1,t.taps.front().p});
                else otherTerminals.insert(t.key);
            }
        }
        for(int i=0;i<count;i++)for(auto& t:m.banks[i].tracks){
            if(!deliveries.supports.contains(t.key))adj[t.key].insert(i);
            else if(priceTaps)oriented[i]=true;
            if(byDelivery&&t.dir>=0&&m.p.feeds.contains(t.key)&&!deliveries.supports.contains(t.key)){
                auto& users=m.p.feeds.at(t.key);
                for(auto& u:t.taps)if(u.amount<0&&u.machine>=0){
                    auto it=users.find(m.p.owner.at(u.machine));
                    if(it!=users.end())services[{t.key,it->second}].insert(i);
                }
            }
            if(t.inletGroup>=0&&m.feeds.stations.contains(t.key))
                withdrawals[{t.key,t.inletGroup}].insert(i);
            if(t.inletLane==1)secondLanes.insert(t.key);
            if(t.dir<0)fluids.insert(t.key);
            else if(t.separateInlet&&t.rate()<0)++inlets[t.key];
            else if(t.separateOutlet)++outlets[t.key];
        }
        // A narrow envelope around the common trunk can still hide
        // long detours inside each delivery. Charge each distinct
        // downstream span once in the service-aware packing proposal.
        for(auto& [key,banks]:services)if(banks.size()>1&&banks!=adj.at(key.first))
            nets.push_back({{banks.begin(),banks.end()},0});
        // Keep the material together at the edge and group the consumers
        // of each individual inlet, including machines fed from two belts.
        for(auto& [port,groups]:withdrawals)
            nets.push_back({{groups.begin(),groups.end()},1<<m.p.entry(port.first).dir});
        // Reserve access on the physical edges, and include *both* fixed
        // borders of every pass-through in the wire-length estimate.
        array<int,4> space{1,1,1,1},mouths{};
        if(m.p.entries.empty())space[1]=3;
        // Free inlets rotate with their production rows. The marker,
        // underground exit and first routed tile must fit on any edge.
        if(ranges::any_of(contacts,[](auto& port){return port.edge<0;}))space.fill(4);
        if(!m.p.inventory)space[(m.p.productDir()+2)%4]=3;
        for(auto& [key,terminals]:adj){
            double capacity=m.p.hw.capacity(key,m.p.maxTier,true);
            double flow=m.p.boundary.at(key);
            int edge=flow>0?-1:m.p.outgoing(key)>0?1:0;
            int side=0;
            if(flow>0){
                auto [d,pass]=m.p.entry(key);
                // A 30/s input needs two adjacent slots when only 15/s belts
                // are allowed. Charge the gap once per material boundary.
                if(m.p.centralized){
                    if(mouths[d])mouths[d]+=inletGap;
                    mouths[d]+=m.feeds.counts.contains(key)?m.feeds.counts.at(key):
                        max(1,int(ceil((flow-eps)/(fluids.contains(key)?m.p.hw.boundaryRate():capacity))));
                }else if(!fluids.contains(key)&&!secondLanes.contains(key)){
                    // Dedicated taps still consume a boundary lane when
                    // their aggregate rate fits on fewer belts.
                    int ports=m.feeds.stations.contains(key)&&m.feeds.counts.contains(key)?
                        m.feeds.counts.at(key):int(ceil((flow-eps)/capacity));
                    mouths[d]+=max(inlets[key],ports);
                }
                space[d]=max(space[d],3);
                side=1<<d;
                if(pass){
                    int other=(d+2)%4;
                    space[other]=max(space[other],2);
                    side|=1<<other;
                }
            }else if(edge>0){
                int d=(m.p.outDir(key)+2)%4;
                space[d]=max(space[d],m.p.retention.contains(key)&&fluids.contains(key)?5:3);
                side=1<<d;
                if(m.p.surplus.contains(key)||outlets.contains(key)){
                    if(m.p.surplus.contains(key))side|=8|(m.p.topSurplus?4:1);
                    bool pipe=fluids.contains(key);
                    int n=max(1,int(ceil((m.p.outgoing(key)-eps)/(pipe?m.p.hw.boundaryRate():m.p.hw.lane(key)))));
                    mouths[d]+=pipe?2*n:max(n,outlets[key]);
                }
            }
            if(!otherTerminals.contains(key))continue;
            if(terminals.size()>2||(edge<0&&side!=2)||(edge>0&&side!=8)){
                nets.push_back({{terminals.begin(),terminals.end()},side});
                continue;
            }
            int i=*terminals.begin(),j=*terminals.rbegin();
            if(edge>0)eastWeight+=2;
            // 2 max(a,b) = a+b+|a-b|. At the east boundary use
            // 2 (width-min(a,b)) = 2 width-a-b+|a-b|.
            coefficient[i]-=edge;
            coefficient[j]-=edge;
            if(i!=j)pairs.push_back({i,j,edge?1:2,2});
        }
        if(m.p.requester&&m.p.hw.hubSize){
            space[2]=max(space[2],m.p.hw.hubSize+1);
            minimum.x=max(minimum.x,m.p.hw.hubSize+6);
        }
        if(!m.p.primingFluids.empty()){
            int size=m.p.hw.tank.size;
            space[2]=max(space[2],size+4);
            minimum.x=max(minimum.x,6+int(m.p.primingFluids.size())*(size+2));
        }
        inset={space[1],space[2]};
        margin={space[1]+space[3],space[0]+space[2]};
        for(int d=0;d<4;d++)if(mouths[d]){
            int& size=(d%2!=0)?minimum.y:minimum.x;
            size=max(size,2+mouths[d]);
        }
        for(int i=0;i<count;++i)if(coefficient[i])linear.emplace_back(i,coefficient[i]);
    }

    // Generate one optional packing of a chosen stock partition. A bank
    // remains indivisible here, but the next proposal can regroup the same
    // banks, or remove the grouping entirely, without changing the mapping.
    int groupReturns(const string& key,const set<int>& upstream,int span){
        using Port=retention::Port;
        array<map<int,double>,2> demand;
        int home=-1;
        for(int i=0;i<count;++i)for(auto& t:m.banks[i].tracks)if(t.key==key){
            if(t.port==Port::recycle)home=i;
            for(auto& u:t.taps)if(u.machine>=0&&m.p.module(u.machine).draw.contains(key))
                demand[upstream.contains(u.machine)][i]+=abs(u.amount);
        }
        if(home<0)return 0;
        owner.assign(count,-1);
        int other=-1;
        for(int side:{0,1}){
            auto& rows=demand[side];
            if(rows.empty())continue;
            vector<int> members;
            double traffic=0;
            for(auto [i,q]:rows){
                if(owner[i]>=0)throw Blocked("return group crosses a bank");
                members.push_back(i);traffic+=q;
            }
            // A virtual hub on the upstream group is only a placement
            // price. The real second bank needs a separate physical site.
            int anchor=side?members[members.size()/2]:home;
            if(side)other=anchor;
            for(auto [i,q]:rows)if(i!=anchor)
                stockEdges.push_back({anchor,i,q*rows.size()/traffic});
            int n=int(members.size());
            int width=span>0?span:max(1,int(ceil(sqrt(double(n)))));
            // Pack short, independently movable runs. Rectangles include
            // measured equipment, separation and pipe clearances.
            for(int begin=0;begin<n;begin+=width){
                int end=min(n,begin+width);
                if(end-begin<2)continue;
                Cluster c{members[begin],{},{}};
                for(int j=begin;j<end;++j){
                    int id=members[j];
                    owner[id]=int(clusters.size());
                    c.offsets.push_back({id,{c.size.x,0}});
                    c.size.x+=boxes[id][0].x;
                    c.size.y=max(c.size.y,boxes[id][0].y);
                }
                clusters.push_back(move(c));
            }
        }
        if(other>=0)stockEdges.push_back({home,other,1.});
        return int(clusters.size());
    }

    Floorplan generate(mt19937& rng,int area,double aspect,bool preferred,
                       vector<Floorplan>* alternatives=nullptr,bool compact=false,
                       const Dependencies* dependencies=nullptr){
        constexpr int steps=26000;
        static const auto temperatures=[](){
            vector<double> values(steps);
            for(int k=0;k<steps;++k)values[k]=220.*exp(-5.6*k/steps);
            return values;
        }();
        shaped=preferred;expand=!compact;
        target=area;ratio=aspect;
        Sequence current{vector<int>(count),vector<int>(count),vector<int>(count)};
        iota(current.order.begin(),current.order.end(),0);current.rank=current.order;
        permute(current.order,rng);
        permute(current.rank,rng);
        if(!cohort.empty()){
            stable_sort(current.order.begin(),current.order.end(),[&](int a,int b){return cohort[a]<cohort[b];});
            auto ranks=current.order;
            stable_sort(ranks.begin(),ranks.end(),[&](int a,int b){
                return tie(cohort[a],current.rank[a])<tie(cohort[b],current.rank[b]);
            });
            for(int i=0;i<count;++i)current.rank[ranks[i]]=i;
        }
        if(dependencies)current.order=dependencies->order(current.order);
        for(auto& v:current.turn)v=int(rng()%4);
        for(auto& c:clusters)for(auto [i,_]:c.offsets)current.turn[i]=0;
        double best=1e30;
        Sequence winner;
        vector<Sequence> late;
        double pressure=.25;
        double cost=measure(current,pressure);
        auto overflow=[&](){auto size=outline();return max(0,size.x*size.y-target);};
        int excess=overflow();
        for(int k=0;k<steps;++k){
            if(k&&k%256==0){
                pressure=.25+2.*k/steps;
                cost=measure(current,pressure);
                // Save a small deterministic sample from the cold part
                // of this same anneal. Do not draw a second random stream.
                if(alternatives&&k>=steps*3/4&&k%512==0)late.push_back(current);
            }
            double temp=temperatures[k];
            int a=int(rng()%count),b=int(rng()%count);
            int i=current.order[a],j=current.order[b];
            int op=int(rng()%6),change=int(rng()%3)+1;
            auto update=[&](int d){
                if(op==0||op==1||op==4)swap(current.order[a],current.order[b]);
                if(op==2||op==3||op==4)swap(current.rank[i],current.rank[j]);
                if(op==5&&(clusters.empty()||owner[i]<0))current.turn[i]=(current.turn[i]+4+change*d)%4;
            };
            update(1);
            // Rotating a square bank can still change both endpoints.
            bool same=op==5?!oriented[i]&&(change==2||boxes[i][0]==boxes[i][1]):a==b;
            double next=same?cost:measure(current,pressure);
            int over=same?excess:overflow();
            double metric=next+(30.-pressure)*over;
            if(metric<best){best=metric;winner=current;}
            if(next<=cost||generate_canonical<double,32>(rng)<exp((cost-next)/temp)){
                cost=next;excess=over;
            }else update(-1);
        }
        measure<true>(winner,pressure);
        double bias=.32+.36*generate_canonical<double,32>(rng);
        auto base=materialize(winner,bias);
        for(auto& v:late){
            measure<true>(v,pressure);
            auto f=materialize(v,bias);
            if(f.area()>base.area()||f.poses==base.poses)continue;
            if(shaped&&abs(log(f.width/(ratio*f.height)))>abs(log(base.width/(ratio*base.height)))+eps)
                continue;
            alternatives->push_back(move(f));
        }
        return base;
    }
};
}
