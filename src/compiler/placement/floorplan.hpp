#pragma once
#include "placement/mapping.hpp"

namespace physical {

struct Floorplan {
    int width=0,height=0;
    vector<Pose> poses;
    int area()const{return width*height;}
};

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
    vector<Pair> pairs;
    vector<pair<int,int>> linear;
    int eastWeight=0;
    vector<array<Point,2>> boxes;
    vector<array<Point,4>> clearance;
    vector<Point> centers;
    vector<int> collectors;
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
    bool shaped=false;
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
        // A bank centre says nothing about the side of a long takeoff.
        // Price the actual outlet positions and the turns to the exit.
        for(int i:collectors){
            auto& bank=m.banks[i];
            int turn=s.turn[i];
            auto size=bank.box(turn);
            Point corner=centers[i]-Point{size.x/2,size.y/2};
            for(auto& t:bank.tracks)if(t.separateOutlet&&t.taps.front().sorted>=0){
                int dir=m.p.outDir(t.key);
                Point end=bank.position({corner,turn},t.taps.back().p);
                wire+=edgeDistance(end,(dir+2)%4,width,height);
                if((t.dir+turn)%4!=dir)wire+=min(width,height);
            }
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
        // Distribute the available routing whitespace, staying inside the site.
        while((width+1)*height<=target||width*(height+1)<=target){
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
    explicit Floorplanner(const Mapping& mapping):m(mapping),count(int(mapping.banks.size())),
        xy(count),wh(count),latest(count),front(count),target(0),ratio(1.){
        vector<int> coefficient(count);
        centers.resize(count);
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
            // Opposite rotations exchange leading and trailing margins.
            boxes.push_back({bank.box(0)+pad[0]+pad[2],bank.box(1)+pad[1]+pad[3]});
            clearance.push_back(pad);
        }
        map<string,set<int>> adj;
        map<string,int> inlets,outlets;
        set<string> fluids;
        for(int i=0;i<count;i++)if(!m.banks[i].collection.sources.empty())collectors.push_back(i);
        for(int i=0;i<count;i++)for(auto& t:m.banks[i].tracks){
            adj[t.key].insert(i);
            if(t.dir<0)fluids.insert(t.key);
            else if(t.separateInlet&&t.rate()<0)++inlets[t.key];
            else if(t.separateOutlet)++outlets[t.key];
        }
        // Reserve access on the physical edges, and include *both* fixed
        // borders of every pass-through in the wire-length estimate.
        array<int,4> space{1,1,1,1},mouths{};
        if(m.p.entries.empty())space[1]=3;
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
                    mouths[d]+=max(1,int(ceil((flow-eps)/(fluids.contains(key)?fluidPortRate:capacity))));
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
                    int n=max(1,int(ceil((m.p.outgoing(key)-eps)/(pipe?fluidPortRate:m.p.hw.lane(key)))));
                    mouths[d]+=pipe?2*n:max(n,outlets[key]);
                }
            }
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
                       vector<Floorplan>* alternatives=nullptr){
        constexpr int steps=26000;
        static const auto temperatures=[](){
            vector<double> values(steps);
            for(int k=0;k<steps;++k)values[k]=220.*exp(-5.6*k/steps);
            return values;
        }();
        shaped=preferred;
        target=area;ratio=aspect;
        Sequence current{vector<int>(count),vector<int>(count),vector<int>(count)};
        iota(current.order.begin(),current.order.end(),0);current.rank=current.order;
        shuffle(current.order.begin(),current.order.end(),rng);
        shuffle(current.rank.begin(),current.rank.end(),rng);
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
            // A 180 degree turn can change a port without changing this
            // cost model. Keep the decision and the same random stream.
            bool same=op==5?(change==2||boxes[i][0]==boxes[i][1]):a==b;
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
