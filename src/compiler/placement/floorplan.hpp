#pragma once
#include "search/permutation.hpp"
#include "placement/mapping.hpp"
#include "routing/supply_order.hpp"

namespace physical {

struct Floorplan {
    int width=0,height=0;
    vector<Pose> poses;
    int area()const{return width*height;}
};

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
    struct Pin {int bank;array<Point,4> offset;};
    struct Service {vector<Pin> pins;int weight;};
    vector<Service> deliveries;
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
        int wire=eastWeight*width;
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
        for(auto& net:deliveries){
            int l=INT_MAX,r=INT_MIN,t=INT_MAX,b=INT_MIN;
            for(auto& pin:net.pins){
                auto [x,y]=centers[pin.bank]+pin.offset[s.turn[pin.bank]];
                l=min(l,x);r=max(r,x);t=min(t,y);b=max(b,y);
            }
            wire+=(r-l+b-t)*net.weight;
        }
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
            Point q{width-margin.x,height-margin.y};
            for(int b=a+1;b<count;++b){
                int j=s.order[b];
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
            result.poses[i]={pos+clearance[i][s.turn[i]],s.turn[i],{}};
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
    explicit Floorplanner(const Mapping& mapping,int gap=0,const InternalStations& internal={},bool byDelivery=false,
                          bool priceTaps=false):
        m(mapping),count(int(mapping.banks.size())),
        xy(count),wh(count),latest(count),front(count),target(0),ratio(1.){
        vector<int> coefficient(count);
        centers.resize(count);
        oriented.resize(count);
        // A measured field can overlap another row. Pack the actual
        // footprint and validate the receivers at their final positions.
        // Exact coverage still needs the original separation.
        for(auto& bank:m.banks){
            array<Point,4> pad{};
            if(count>1&&m.p.heat&&m.p.heat->heating>0)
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
        vector<pair<int,const Track*>> stations;
        map<pair<string,int>,set<int>> withdrawals;
        map<string,int> inlets,outlets;
        set<string> fluids;
        set<string> otherTerminals;
        for(int i=0;i<count;++i){
            auto& bank=m.banks[i];
            oriented[i]=!bank.collection.belts.empty();
            for(auto& t:bank.tracks){
                if(t.sortedStart())
                    contacts.push_back({i,t.dir,(m.p.outDir(t.key)+2)%4,t.taps.back().p});
                else if(t.separateInlet&&t.mate<0&&t.entry>=0&&oriented[i])
                    contacts.push_back({i,t.entry,-1,t.taps.front().p});
                else otherTerminals.insert(t.key);
            }
        }
        for(int i=0;i<count;i++)for(auto& t:m.banks[i].tracks){
            if(!internal.empty())stations.emplace_back(i,&t);
            if(!internal.contains(t.key))adj[t.key].insert(i);
            if(byDelivery&&t.dir>=0&&m.p.feeds.contains(t.key)&&!internal.contains(t.key)){
                auto& users=m.p.feeds.at(t.key);
                for(auto& u:t.taps)if(u.amount<0&&u.machine>=0){
                    auto it=users.find(m.p.owner.at(u.machine));
                    if(it!=users.end())services[{t.key,it->second}].insert(i);
                }
            }
            if(t.inletGroup>=0&&m.feeds.stations.contains(t.key))
                withdrawals[{t.key,t.inletGroup}].insert(i);
            if(t.dir<0)fluids.insert(t.key);
            else if(t.separateInlet&&t.rate()<0)++inlets[t.key];
            else if(t.separateOutlet)++outlets[t.key];
        }
        // A separated delivery spans its own taps, not bank centers. Use
        // the very same rotation and padding as materialize() and bind().
        // Cache the offsets so the inner loop only translates the pins.
        for(auto& [_,groups]:internal)for(auto& group:groups){
            set<int> banks;
            Service net;
            for(int id:group){
                auto [i,track]=stations.at(id);
                banks.insert(i);
                if(!priceTaps)continue;
                for(auto& tap:track->taps){
                    Pin pin{i,{}};
                    for(int r=0;r<4;++r){
                        auto size=boxes[i][r&1];
                        Pose pose{clearance[i][r],r,{}};
                        pin.offset[r]=m.banks[i].position(pose,tap.p)-Point{size.x/2,size.y/2};
                    }
                    net.pins.push_back(pin);
                }
            }
            if(banks.size()>1&&net.pins.empty()){
                nets.push_back({{banks.begin(),banks.end()},0});
            }else if(banks.size()>1){
                for(int i:banks)oriented[i]=true;
                net.weight=banks.size()>3?3:2;
                deliveries.push_back(move(net));
            }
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
                }else if(!fluids.contains(key)){
                    // Dedicated taps still consume a boundary lane when
                    // their aggregate rate fits on fewer belts.
                    mouths[d]+=max(inlets[key],int(ceil((flow-eps)/capacity)));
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
        if(dependencies)current.order=dependencies->order(current.order);
        for(auto& v:current.turn)v=int(rng()%4);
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
                if(op==5)current.turn[i]=(current.turn[i]+4+change*d)%4;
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
