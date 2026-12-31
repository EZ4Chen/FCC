#pragma once
#include "search/state.hpp"
#include "placement/transport.hpp"
#include "cuda/guide.hpp"
namespace physical {
inline Point sizeOf(const Module& m,int n){
    int left=0,right=0,above=0,below=0;
    for(auto& pin:m.pins){
        if(pin.fluid){if(pin.slot<3)above=2;else below=2;}
        else if(pin.slot==3)above=3;
        else if(pin.slot<2)left=max(left,2+pin.slot);
        else right=max(right,pin.slot==2?3:2);
    }
    return {max(1,left)+m.size+max(1,right),m.size*n+above+below};
}
inline void pack(const Problem& p,Draft& d,FactoryState& s){
    int a=0,wide=0;
    for(auto& g:d.groups){
        auto [w,h]=sizeOf(p.module(g.first),g.n);wide=max(wide,w);a+=(w+d.gap)*(h+2+d.gap);
    }
    int span=clamp(int(sqrt(a*d.aspect)),wide,4000);
    vector<int> skyline(span+d.gap,0);
    s.width=0;s.height=0;
    for(auto& g:d.groups){
        auto [w,h]=sizeOf(p.module(g.first),g.n);
        int best=INT_MAX,bx=0;
        for(int x=0;x+w<=span;++x){
            int y=*max_element(skyline.begin()+x,skyline.begin()+x+w+d.gap);
            if(y<best){best=y;bx=x;}
        }
        fill_n(skyline.begin()+bx,w+d.gap,best+h+2+d.gap);
        g.pos={bx+4+d.gap,best+2+d.gap};
        s.width=max(s.width,g.pos.x+w+3+d.gap);s.height=max(s.height,g.pos.y+h+2+d.gap);
    }
    require(1LL*s.width*s.height<=300000,"factory exceeds native routing grid");
}
inline void place(const Problem& p,const Draft& d,FactoryState& s){
    s.machines.resize(p.owner.size());
    for(int j=0;j<int(d.groups.size());++j){
        auto& g=d.groups[j];auto& m=p.module(g.first);
        auto [w,h]=sizeOf(m,g.n);
        int left=1,above=0;
        for(auto& pin:m.pins){
            if(pin.fluid){if(pin.slot<3)above=2;}
            else if(pin.slot==3)above=3;
            else if(pin.slot<2)left=max(left,2+pin.slot);
        }
        auto pos=[&](int x,int y){return g.pos+(g.turn?Point{w-1-x,h-1-y}:Point{x,y});};
        auto direction=[&](int dir){return (dir+g.turn)%4;};
        for(int i=0;i<g.n;++i){
            int y=above+i*m.size;
            auto origin=pos(left,y);
            if(g.turn)origin=origin-Point{m.size-1,m.size-1};
            s.machines.at(g.first+i)={origin,g.turn,m.crafts/m.count};
        }
        for(auto& pin:m.pins){
            int slot=pin.slot;
            if(!pin.fluid&&g.variant%2&&slot<2&&
               ranges::any_of(m.pins,[](auto& x){return !x.fluid&&x.slot==1;})&&
               ranges::all_of(m.pins,[&](auto& x){return x.fluid||x.slot!=0||-x.amount*m.crafts/m.count<=p.hw.limit(2,x.key)+eps;}))
                slot=1-slot;
            bool reverse=!pin.fluid&&slot!=4&&slot!=3&&(g.variant&2);
            Track t{pin.key,j,pin.fluid?-1:direction(slot==3?1:reverse?0:2),0,{}};
            for(int i=0;i<g.n;++i){
                int y=above+i*m.size;
                Point pt;
                double q=pin.amount*s.machines[g.first+i].load;
                int arm=-1;
                if(pin.fluid){
                    pt=pos(left+slot%3,y+(slot<3?-1:3));
                }else{
                    bool far=slot==1||slot==2;
                    int dx=slot<2?-1:1;
                    int ax=left+(dx<0?-1:m.size),ay=y+(far?0:1);
                    int facing=slot==3?0:(slot==2?1:3);
                    if(slot==3){ax=left+1;ay=y-1;}
                    pt=slot==3?pos(ax,ay-1):pos(ax+dx*(far?2:1),ay);
                    arm=s.addArm(pos(ax,ay),p.hw.pick(pin.key,q,far?2:1,m.filtered.contains(pin.key)),direction(facing),pin.key);
                }
                t.taps.push_back({g.first+i,pt,q,arm});
            }
            if(reverse)ranges::reverse(t.taps);
            s.tracks.push_back(move(t));
        }
    }
}

// Logistic coverage is a square. Doubled coordinates keep even and odd
// footprints on their exact half-tile centres.
inline int hubRange2(const Hardware& hw,Point hub,Point box){
    Point d=(hub-box)*2+Point{hw.hubSize-1,hw.hubSize-1};
    return max(abs(d.x),abs(d.y));
}
inline bool hubCovers(const Hardware& hw,Point hub,Point box){
    return hubRange2(hw,hub,box)<2*hw.hubRadius;
}
inline bool hubLink(const Hardware& hw,Point a,Point b){
    return hypot(double(a.x-b.x),double(a.y-b.y))<=2*hw.hubRadius;
}

// The external connector in the fixture is centred 2.5 tiles above the
// top edge. The available wire determines how far the entry can move in.
inline int entryDepth(int height,const Hardware::Pole& pole){
    constexpr double lead=2.5;
    return min(height-pole.size,int(floor(clamp(pole.wire-lead-.5*pole.size+eps,0.,double(height)))));
}

struct Board {
    int pad;
    int w,n;
    vector<unsigned char> wall;
    vector<int> surface;
    Board(const Problem& p,const FactoryState& s):pad(p.hw.channels.padding),w(s.width+2*pad),n(w*(s.height+2*pad)),wall(n,1),surface(n,-1){
        require(p.hw.channels.canIndex(n),"routing grid exceeds resource index range");
        for(int y=0;y<s.height;y++)fill_n(wall.begin()+index({0,y}),s.width,uint8_t{0});
    }
    int index(Point p)const{return (p.y+pad)*w+p.x+pad;}
    Point point(int i)const{return {i%w-pad,i/w-pad};}
    bool freeSquare(Point q,int size,int width,int height)const{
        if(q.x<0||q.y<0||q.x+size>width||q.y+size>height)return false;
        for(int y=0;y<size;++y)for(int x=0;x<size;++x)
            if(wall[index(q+Point{x,y})])return false;
        return true;
    }
    void claim(Point p,int id=-2){
        int at=index(p);
        if(wall.at(at))throw OccupiedTile(p,surface[at],id);
        wall[at]=1;surface[at]=id;
    }
    void claim(Point p,Reservation r){claim(p,r.stamp());}
    void machines(const Problem& p,const FactoryState& s){
        for(int i=0;i<int(s.machines.size());++i){
            auto dim=p.module(i).extent(s.machines[i].turn);
            for(int y=0;y<dim.y;++y)for(int x=0;x<dim.x;++x)claim(s.machines[i].origin+Point{x,y},{Reservation::Machine,i});
        }
    }
    // Keep the spacer between two pipe mouths free even if a supply
    // was explicitly requested on this same edge.
    void protectOutletGaps(const Problem& p,const FactoryState& s){
        if(p.surplus.empty())return;
        int d=(p.outDir(p.surplus.begin()->first)+2)%4;
        set<int> outlets;
        for(auto& c:s.circuits)if(c.output&&p.surplus.contains(c.key))
            outlets.insert(laneAt(c.boundary,d));
        if(outlets.empty())return;
        for(int i=*outlets.begin()+1;i<*outlets.rbegin();++i)
            if(!outlets.contains(i))claim(s.edge(d,i),{Reservation::Gap,d});
    }
    // A grouped interface reserves the two empty slots and the signal
    // positions behind them, even after the working routing board is rebuilt.
    void protectGaps(const Problem& p,const FactoryState& s,int edge=-1){
        if(edge<0)protectOutletGaps(p,s);
        if(!p.centralized)return;
        array<map<int,string>,4> at;
        for(auto& c:s.circuits)if(c.input&&(edge<0||edge==c.inward))
            require(at[c.inward].emplace(laneAt(c.boundary,c.inward),c.key).second,"duplicate inlet");
        set<string> seen;
        for(int d=0;d<4;++d){
            int last=-1;
            string previous;
            for(auto& [pos,key]:at[d]){
                if(key==previous)require(pos==last+1,"separated feeds of the same material");
                else{
                    require(seen.insert(key).second,"split inlet group");
                    if(last>=0){
                        require(pos-last>inletGap,"missing inlet clearance");
                        for(int i=1;i<=inletGap;++i){
                            Point q=s.edge(d,pos-i);
                            claim(q,{Reservation::Gap,d});claim(q+delta[d],{Reservation::Gap,d});
                        }
                    }
                }
                last=pos;previous=key;
            }
        }
    }
    // Minimize displacement of complete material groups. All members have
    // adjacent lanes, while different groups can move independently.
    void reserveEdge(const Problem& p,FactoryState& s,int d,vector<Circuit*>& ports){
        if(ports.empty())return;
        int m=s.lanes(d)-2,k=int(ports.size()),depth=s.lanes(1-d%2);
        if(m<k||depth<4)throw Blocked("insufficient inlet space");
        auto lane=[d](Circuit* c){return laneAt(c->boundary,d);};
        ranges::stable_sort(ports,{},lane);
        if(p.centralized){
            map<string,vector<int>> targets;
            for(auto c:ports)targets[c->key].push_back(lane(c));
            ranges::stable_sort(ports,{},[&](auto c){
                auto& group=targets.at(c->key);
                return pair{group[group.size()/2],string_view(c->key)};
            });
        }
        // Minimize extra belt grades, then distance to the actual terminals.
        using Price=pair<int,long long>;
        const Price inf{INT_MAX,0};
        vector<Price> prev(m,inf),cost(m);
        vector<int> parent(k*m,-1),spans(k*m),grades(k*m);
        auto clear=[&](int j){
            Point q=s.edge(d,j+1);
            return !wall[index(q)]&&!wall[index(q+delta[d])];
        };
        for(int i=0;i<k;i++){
            int best=-1;
            auto& c=*ports[i];
            // A mouth opposite its first pickup can still face away from it.
            // Price every candidate with one reverse traversal of the board.
            // The final router may also open crossings, so keep unpriced lanes.
            vector<int> approach;
            if(!c.fluid&&(p.centralized||!p.entries.empty())){
                auto& t=s.tracks[c.tracks.front()];
                Request query{-1,d,index(t.start()),t.heading(),c.tier,p.hw.count(),-1,0,0};
                approach.resize(4*n);
                guide::cpu({wall.data(),w,p.hw.channels.reach},n,&query,1,approach.data());
            }
            bool adjacent=p.centralized&&i&&ports[i-1]->key==c.key;
            int pitch=p.centralized?(adjacent?1:inletGap+1):portPitch(m+2,k);
            if(!p.centralized&&i&&ports[i-1]->fluid!=c.fluid)pitch=min(pitch,2);
            set<Point> headers;
            if(c.fluid)for(int track:c.tracks){
                auto& t=s.tracks[track];
                if(t.bypass==Point{})for(auto& tap:t.taps)headers.insert(tap.p);
            }
            // Flow sets a minimum speed. A different allowed kit can span a
            // blocked approach without changing the number of withdrawals.
            // Through belts already promise their full capacity downstream.
            const bool open=!c.fluid&&p.hw.belts.at(c.tier).open;
            int reach=depth-(c.through?4:2);
            if(c.fluid)reach=min(reach,p.hw.pipeReach);
            else reach=min(reach,max(int(open),p.hw.channels.reach));
            for(int j=0;j<m;j++){
                if(j>=pitch&&(adjacent||best<0||prev[j-pitch]<prev[best]))best=j-pitch;
                cost[j]=inf;
                if((i&&(best<0||prev[best]==inf))||!clear(j))continue;
                if(p.centralized&&i&&!adjacent){
                    bool room=true;
                    for(int gap=1;gap<=inletGap;++gap)if(!clear(j-gap))room=false;
                    if(!room)continue;
                }
                Point q=s.edge(d,j+1),u=delta[d];
                if(c.through){
                    auto tail=s.edge((d+2)%4,j+1);
                    if(wall[index(tail)]||wall[index(tail-u)])continue;
                }
                int length=open?1:2;
                while(length<=reach&&(wall[index(q+u*length)]||
                     (wall[index(q+u*(length+1))]&&!headers.contains(q+u*(length+1)))))++length;
                if(length>reach)continue;
                // A longer direct underground span can use an existing
                // header and leave the intervening power strip available.
                if(c.fluid)for(int span=length;span<=reach;++span)
                    if(!wall[index(q+u*span)]&&headers.contains(q+u*(span+1))){length=span;break;}
                int shift=3*abs(lane(&c)-j-1)+length-2;
                if(c.fluid)shift+=headers.contains(q+u*(length+1))?2-length:4;
                if(!approach.empty()){
                    int estimate=approach[4*index(q+u*(length+1))+d];
                    shift=length-2+(estimate==guide::unreachable?10000+shift:estimate/3);
                    if(c.through)shift+=3*abs(laneAt(s.tracks[c.tracks.back()].end(),d)-j-1);
                }
                int grade=c.tier;
                if(!c.fluid&&length>1){
                    int last=c.through?c.tier:p.maxTier;
                    while(grade<=last&&(p.hw.belts.at(grade).open||p.hw.belts.at(grade).span<length))++grade;
                    if(grade>last)continue;
                }
                grades[i*m+j]=grade;
                cost[j]=i?prev[best]:Price{};
                cost[j].first+=grade-c.tier;
                cost[j].second+=shift;
                parent[i*m+j]=best;
                spans[i*m+j]=length;
            }
            prev.swap(cost);
        }
        int j=int(min_element(prev.begin(),prev.end())-prev.begin());
        if(prev[j]>=inf)throw Blocked("insufficient inlet space");
        for(int i=k-1;i>=0;--i){
            auto& c=*ports[i];c.boundary=s.edge(d,j+1);c.span=spans[i*m+j];c.tier=grades[i*m+j];
            Reservation in{Reservation::Inlet,int(&c-s.circuits.data())};
            claim(c.boundary,in);claim(c.boundary+delta[d],in);
            if(c.span>1)claim(c.inlet()-delta[d],in);
            if(!c.fluid||!wall[index(c.inlet())])claim(c.inlet(),in);
            if(c.through){claim(s.outlet(c),in);claim(s.outlet(c)-delta[d],in);}
            if(c.span>1&&!p.hw.marker.empty())c.marker=s.add(c.boundary+delta[d],p.hw.marker,d,0,c.key);
            j=parent[i*m+j];
        }
        protectGaps(p,s,d);
    }
    void reserveInputs(const Problem& p,FactoryState& s){
        array<vector<Circuit*>,4> ports;
        for(auto& c:s.circuits)if(c.input&&c.inletOwner<0)ports[c.inward].push_back(&c);
        // A pass-through fixes both ends before perpendicular taps are assigned.
        for(bool first:{true,false})for(int d=0;d<4;++d)
            if((p.repeatAxis==d%2)==first)reserveEdge(p,s,d,ports[d]);
        for(auto& c:s.circuits)if(c.inletOwner>=0){
            auto& src=s.circuits.at(c.inletOwner);
            c.boundary=src.boundary;c.span=src.span;c.marker=src.marker;c.tier=src.tier;
        }
    }
    // Connect the edge stockpile to the actual requester positions, leaving
    // the rest of the site available for production. Start with an empty
    // network: an off-site logistic cell is never a coverage candidate.
    void logistics(const Problem& p,FactoryState& s){
        if(!p.requester||s.charges.empty())return;
        const auto& hw=p.hw;
        int side=hw.hubSize;
        require(side>0&&hw.providerSlots>0,"missing startup logistics hardware");
        vector<Point> pending;
        for(auto& v:s.charges)pending.push_back(s.assets.at(v.box).p);
        Point input{},marker{};
        long long best=LLONG_MAX;
        for(int d:{2,1,3,0})for(int j=1;j+1<s.lanes(d);++j){
            Point pos=s.edge(d,j);
            if(wall[index(pos)])continue;
            for(int next:{j+1,j-1}){
                Point mark=s.edge(d,next);
                if(wall[index(mark)])continue;
                long long cost=0;
                for(auto box:pending)cost+=distance(pos,box);
                if(cost<best){best=cost;input=pos;marker=mark;}
            }
        }
        if(best==LLONG_MAX)throw Blocked("no edge for the startup provider");
        claim(input);claim(marker);
        s.provider=s.add(input,p.hw.provider);
        s.providerMark=s.add(marker,p.hw.marker);
        // Grow one connected cover. A candidate must reach a requester
        // or bring the network closer to the next uncovered destination.
        vector<Point> sites;
        for(int y=0;y+side<=s.height;++y)for(int x=0;x+side<=s.width;++x){
            bool clear=true;
            for(int j=0;j<side&&clear;++j)for(int i=0;i<side;++i)
                if(wall[index({x+i,y+j})]){clear=false;break;}
            if(clear)sites.push_back({x,y});
        }
        auto gap=[&](Point box){
            int n=INT_MAX;
            for(int id:s.roboports)n=min(n,hubRange2(hw,s.assets[id].p,box));
            return n;
        };
        // The second order prices scarce access cells before occupying a
        // hub footprint. These are costs only, never feasibility predicates.
        vector<int> price;
        if(s.jointServices){
            price.assign(n,0);
            auto add=[&](Point q,int cost){
                if(q.x>=0&&q.y>=0&&q.x<s.width&&q.y<s.height)price[index(q)]+=cost;
            };
            for(int i=0;i<int(s.machines.size());++i){
                auto& m=p.module(i);auto& a=s.machines[i];
                if(m.heatSocket)add(a.origin+rotateBy(*m.heatSocket,a.turn)-corner(m.dimensions,a.turn),n);
            }
            for(auto& t:s.tracks)if(t.dir>=0&&!t.taps.empty()){
                add(t.start()-delta[t.dir],1);add(t.end()+delta[t.dir],1);
            }
            for(auto q:s.serviceStrip)add(q,1);
        }
        // When a bridge must go around an obstacle, moving away from a
        // requester is legal. Search the relaxed graph by rows; recheck
        // occupancy after each installed hub, including intermediate ones.
        auto bridge=[&](Point goal)->optional<Point>{
            vector<set<int>> rows(s.height);
            deque<pair<Point,Point>> queue;
            for(auto q:sites){
                if(ranges::any_of(s.roboports,[&](int id){return hubLink(hw,q,s.assets[id].p);}))
                    queue.emplace_back(q,q);
                else rows[q.y].insert(q.x);
            }
            int reach=int(min(2*hw.hubRadius,double(max(s.width,s.height))));
            while(!queue.empty()){
                auto [q,first]=queue.front();queue.pop_front();
                if(hubCovers(hw,q,goal))return first;
                for(int y=max(0,q.y-reach);y<=min(s.height-1,q.y+reach);++y){
                    auto& row=rows[y];
                    for(auto it=row.lower_bound(q.x-reach);it!=row.end()&&*it<=q.x+reach;){
                        Point v{*it,y};
                        if(!hubLink(hw,v,q)|| (abs(v.x-q.x)<side&&abs(v.y-q.y)<side)){++it;continue;}
                        queue.emplace_back(v,first);it=row.erase(it);
                    }
                }
            }
            return {};
        };
        while(!pending.empty()){
            Point goal=*ranges::min_element(pending,{},gap);
            int before=gap(goal);
            optional<Point> chosen;
            tuple<int,long long,int,int> rank{1,LLONG_MAX,INT_MAX,INT_MAX};
            for(Point pos:sites){
                bool linked=s.roboports.empty()?hubCovers(hw,pos,input):ranges::any_of(s.roboports,[&](int id){
                    return hubLink(hw,pos,s.assets[id].p);
                });
                if(!linked)continue;
                int hits=int(ranges::count_if(pending,[&](Point box){return hubCovers(hw,pos,box);}));
                int next=hubRange2(hw,pos,goal);
                if(!hits&&next>=before)continue;
                int span=hits?max(next,s.roboports.empty()?hubRange2(hw,pos,input):0):next;
                long long cost=0;
                if(s.jointServices)for(int y=0;y<side;y++)for(int x=0;x<side;x++)
                    cost+=price[index(pos+Point{x,y})];
                auto score=tuple{-hits,cost,s.jointServices?distance(pos,input):span,
                                 s.jointServices?span:distance(pos,input)};
                if(score<rank){rank=score;chosen=pos;}
            }
            if(!chosen&&!s.roboports.empty())chosen=bridge(goal);
            if(!chosen)throw Blocked("no connected coverage for startup requesters");
            Point q=*chosen;
            for(int y=0;y<side;++y)for(int x=0;x<side;++x)claim(q+Point{x,y});
            s.roboports.push_back(s.add(q,p.hw.hub));
            erase_if(pending,[&](Point box){return hubCovers(hw,q,box);});
            erase_if(sites,[&](Point t){return abs(q.x-t.x)<side&&abs(q.y-t.y)<side;});
        }
    }
    static J describe(const Problem& p,const FactoryState& s,Reservation r){
        int i=r.id;
        switch(r.kind){
        case Reservation::Machine:
            return {{"machine",i+1},{"line",p.module(i).key},{"group",s.machines.at(i).bank}};
        case Reservation::Device:{
            auto& a=s.assets.at(i);
            return {{"device",a.name},{"asset",i},{"material",a.net},{"group",a.bank}};
        }
        case Reservation::Track:{
            auto& t=s.tracks.at(i);
            return {{"track",i},{"group",t.group},{"material",t.key}};
        }
        case Reservation::Inlet:case Reservation::Outlet:case Reservation::Approach:{
            auto& c=s.circuits.at(i);
            return {{"circuit",i},{"material",c.key},{"boundary",c.boundary},{"direction",c.inward},
                    {"port",r.kind==Reservation::Inlet?"inlet":r.kind==Reservation::Outlet?"outlet":"approach"}};
        }
        case Reservation::Gap:return {{"gap",i}};
        case Reservation::Collection:return {{"collection",i}};
        case Reservation::Power:return "power";
        default:return i==-1?"boundary":"reserved";
        }
    }
    // Ordered outlet assignment with fixed edge, pitch and surplus slots.
    // For a displacement bound D, the earliest legal lane of each outlet
    // leaves a superset of the suffix choices of every later lane. Thus
    // earliest placement decides feasibility exactly, monotonically in D.
    // Only reassign a side where a rigid claim invalidates a target.
    int assignOutlets(FactoryState& s)const{
        auto accepts=[&](const Circuit& c,Point q){
            if(wall[index(q)])return false;
            auto approach=q-delta[c.inward];
            int cell=index(approach);
            if(!wall[cell])return true;
            if(c.fluid)return false;
            int tail=c.tracks.back();
            return s.tracks.at(tail).end()==approach&&
                   Reservation::read(surface[cell])==Reservation{Reservation::Track,tail};
        };
        array<bool,4> blocked{};
        for(auto& c:s.circuits)if(c.range.pitch&&!c.fluid&&!accepts(c,c.boundary))blocked[c.inward]=true;
        int changed=0;
        for(int dir=0;dir<4;++dir)if(blocked[dir]){
            vector<Circuit*> side;
            for(auto& c:s.circuits)if(c.inward==dir&&c.range.pitch)side.push_back(&c);
            auto lane=[&](Circuit* c){return laneAt(c->boundary,dir);};
            ranges::sort(side,{},lane);
            vector<int> positions(side.size());
            auto fits=[&](int radius){
                int last=-s.lanes(dir);
                for(size_t i=0;i<side.size();++i){
                    auto c=side[i];
                    int target=lane(c),reach=c->fluid?0:radius;
                    int lo=max({last+c->range.pitch,c->range.lo,target-reach});
                    int hi=min(c->range.hi,target+reach);
                    while(lo<=hi&&!accepts(*c,s.edge((dir+2)%4,lo)))++lo;
                    if(lo>hi)return false;
                    positions[i]=last=lo;
                }
                return true;
            };
            int low=0,high=s.lanes(dir);
            if(!fits(high))continue; // report the concrete conflicting pair below
            while(low+1<high){
                int mid=low+(high-low)/2;
                if(fits(mid))high=mid;else low=mid;
            }
            fits(high);
            // The earliest prefix gives an attainable lower limit for
            // each outlet. Work back from the right so unaffected outlets
            // keep their targets whenever the remaining interval permits.
            for(size_t i=side.size();i-->0;){
                auto c=side[i];
                int target=lane(c),lo=positions[i];
                int hi=min(c->range.hi,target+(c->fluid?0:high));
                if(i+1<side.size())hi=min(hi,positions[i+1]-side[i+1]->range.pitch);
                int closest=clamp(target,lo,hi);
                for(int step=0;step<=hi-lo;++step){
                    int left=closest-step,right=closest+step;
                    if(left>=lo&&accepts(*c,s.edge((dir+2)%4,left))){positions[i]=left;break;}
                    if(step&&right<=hi&&accepts(*c,s.edge((dir+2)%4,right))){positions[i]=right;break;}
                }
            }
            for(size_t i=0;i<side.size();++i){
                changed+=positions[i]!=lane(side[i]);
                side[i]->boundary=s.edge((dir+2)%4,positions[i]);
            }
        }
        return changed;
    }
    // A free approach can require several existing reservations to move.
    // Seed a unit-capacity matching with the exits already claimed. Only
    // exit reservations may move, not the fixed body of the same track.
    // The matching proposes a NEW trial. It never edits an installation.
    vector<int> matchExits(const FactoryState& s,const set<int>& starts,const set<int>& leaves,
                          const vector<int>& missing)const{
        CapacityFlow match;
        map<Point,int> cells;
        vector<pair<int,CapacityFlow::Edge>> reverse;
        set<int> absent(missing.begin(),missing.end());
        auto cell=[&](Point q){
            auto [it,fresh]=cells.try_emplace(q);
            if(fresh)it->second=match.node();
            return it->second;
        };
        for(int i=0;i<int(s.tracks.size());++i){
            auto& t=s.tracks[i];
            if(t.dir<0||t.ordered||t.mate>=0||t.leaveOnTap||t.separateInlet||leaves.contains(i))continue;
            const bool movable=!t.sortedStart()&&(starts.contains(i)||t.enterOnTap);
            if(!movable&&!absent.contains(i))continue;
            int id=match.node(),used=!absent.contains(i);
            match.link(match.source,id,1,used);
            if(used){
                int slot=cell(t.end());
                match.link(id,slot,1,1);
                match.link(slot,match.sink,1,1);
            }
            if(movable)reverse.emplace_back(i,match.link(id,cell(t.taps.front().p-delta[t.dir]),1));
            if(!used)match.link(id,cell(t.end()),1);
        }
        for(auto& [q,id]:cells)if(!wall.at(index(q)))match.link(id,match.sink,1);
        if(match.solve(0.)!=double(missing.size()))return {};
        vector<int> result;
        for(auto& [i,edge]:reverse)if(match.amount(edge)>0.)result.push_back(i);
        return result;
    }
    void reserve(const Problem& p,FactoryState& s,ExitConflicts* conflicts=nullptr,const set<int>& leaves={}){
        machines(p,s);
        for(auto& a:s.assets){
            Reservation device{Reservation::Device,int(&a-s.assets.data())};
            if(a.branchSide)claim(a.other(),device);
            if(p.hw.twoTiles(a.name))claim(secondCell(a.p,a.dir),device);
            int side=p.hw.side(a.name);
            for(int x=0;x<side;++x)for(int y=0;y<side;++y)claim(a.p+Point{x,y},device);
        }
        for(auto& link:s.collection.links){
            Reservation linkEnd{Reservation::Collection,int(&link-s.collection.links.data())};
            claim(link.start(s.assets.at(link.from)),linkEnd);
            claim(link.end(s.assets.at(link.to)),linkEnd);
        }
        set<int> starts;
        if(conflicts)for(auto& c:s.circuits)if(!c.fluid&&!c.input){
            if(c.network){
                for(int id:c.tracks)if(!s.tracks[id].enterOnTap)starts.insert(id);
            }else starts.insert(c.tracks.at(0));
        }
        for(int i=0;i<int(s.tracks.size());i++){
            auto& t=s.tracks[i];
            Reservation track{Reservation::Track,i};
            if(t.dir<0){
                for(auto& u:t.taps){
                    claim(u.p,track);
                    if(t.bypass!=Point{})claim(u.p+t.bypass,track);
                }
                for(auto q:t.manifold)claim(q,track);
                continue;
            }
            if(t.inletLane>=0&&t.bus<0){
                if(t.mate>i){
                    auto q=t.start(),end=t.lastPickup(s.tracks);
                    int span=distance(q,end);
                    if(q+delta[t.dir]*span!=end)throw Blocked("nonlinear shared inlet",t.group,t.key);
                    for(int j=0;j<=span;++j)claim(q+delta[t.dir]*j,track);
                }
                continue;
            }
            Point head=starts.contains(i)?t.taps.front().p:t.start();
            if(t.mate>=0){
                claim(t.feed,track);
                if(t.mate<i)continue;
                head=t.feed+delta[t.entry];
            }
            // Reserve every fixed segment before its reversible exit.
            // This makes a collision with an arm or another row independent
            // of which track happened to be visited first.
            Point last=conflicts&&t.mate<0&&!t.ordered?t.taps.back().p:t.end();
            if(t.mate>=0)last=t.lastPickup(s.tracks)+delta[t.dir];
            set<Point> below;
            for(int j=1;j<int(t.taps.size());++j){
                Point a=t.taps[j-1].p,z=t.taps[j].p;
                if(t.tunnel(a,z))for(int k=2;k<distance(a,z)-1;++k)below.insert(a+delta[t.dir]*k);
                if(t.taps[j-1].bridges(t.taps[j]))
                    for(int k=1;k<distance(a,z);++k)below.insert(a+delta[t.dir]*k);
            }
            for(Point q=head;;q=q+delta[t.dir]){
                if(!below.contains(q))claim(q,track);
                if(q==last)break;
            }
        }
        int reassigned=assignOutlets(s);
        if(conflicts){
            conflicts->reassigned=reassigned;
            // A different outlet assignment also changes which exits and
            // input lanes are free. Do not schedule their repairs twice.
            if(conflicts->pendingOutlets())return;
        }
        for(auto& c:s.circuits)if(c.output){
            int id=int(&c-s.circuits.data());
            if(c.secondOutlet)c.boundary=s.circuits.at(c.outletPeer).boundary;
            else claim(c.boundary,{Reservation::Outlet,id});
            Reservation approach{Reservation::Approach,id};
            auto q=c.boundary-delta[c.inward];
            if(c.outletPeer>=0){
                if(!c.secondOutlet)claim(q,approach);
                q=c.approach();
                if(q.x<=0||q.y<=0||q.x>=s.width-1||q.y>=s.height-1)
                    throw Blocked("outlet join outside body",-1,c.key);
            }
            if(c.fluid&&p.retention.contains(c.key)){
                Point second=q-delta[c.inward];
                claim(q,approach);claim(second,approach);claim(second-delta[c.inward],approach);
                c.outletPump=s.add({min(q.x,second.x),min(q.y,second.y)},p.hw.pump,c.inward,0,c.key);
                continue;
            }
            auto& tail=s.tracks[c.tracks.back()];
            // The path owns one tile when the row exit coincides with
            // its own outlet approach. This includes a turn after a single
            // tap. Reserving it twice creates a conflict in both directions.
            if(c.fluid||tail.end()!=q)claim(q,approach);
        }
        if(conflicts){
            for(int i=0;i<int(s.tracks.size());++i){
                auto& t=s.tracks[i];
                if(t.dir<0||t.ordered||t.mate>=0||t.leaveOnTap||t.separateInlet)continue;
                if(!wall.at(index(t.end()))){claim(t.end(),{Reservation::Track,i});continue;}
                // A priority outlet terminates at its last pickup. It needs
                // no outgoing connection. Review still rejects side feeds.
                if(leaves.contains(i))continue;
                Point opposite=t.taps.front().p-delta[t.dir];
                bool free=!wall.at(index(opposite));
                // With two fixed ends a reversal still requires both cells.
                bool reversible=free&&(starts.contains(i)||t.enterOnTap);
                if(conflicts->ids.empty()||(conflicts->reversible&&!reversible)){
                    conflicts->example={{"material",t.key},{"track",i},{"group",t.group},
                        {"cell",t.end()},{"owner",describe(p,s,Reservation::read(surface[index(t.end())]))},
                        {"opposite",opposite},{"reversible",reversible}};
                    if(!free)conflicts->example["opposite_owner"]=describe(p,s,Reservation::read(surface[index(opposite)]));
                }
                conflicts->ids.push_back(i);
                conflicts->reversible&=reversible;
            }
            if(!conflicts->ids.empty()){
                conflicts->flips=matchExits(s,starts,leaves,conflicts->ids);
                conflicts->reversible=!conflicts->flips.empty();
                throw Blocked("occupied exit",-1,conflicts->example.at("material").get<string>());
            }
        }
        for(auto& t:s.tracks)if(t.separateInlet&&t.entry>=0&&t.mate<0){
            Point ahead=t.taps.back().p+delta[t.dir];
            if(!wall.at(index(ahead)))claim(ahead,{Reservation::Track,int(&t-s.tracks.data())});
        }
        protectOutletGaps(p,s);
        reserveInputs(p,s);
        for(auto& c:s.circuits)if(c.fluid&&c.mouths(p.hw)>1){
            if(c.outletPump>=0)throw Blocked(Conflict::Capacity,"fluid port capacity",-1,c.key);
            c.parallel.clear();
            int side=c.input?c.inward:(c.inward+2)%4;
            int lane=laneAt(c.boundary,side);
            int left=c.mouths(p.hw)-1;
            // Even a single extra inlet must join the plain pipe behind
            // the primary underground pair. An outlet joins at the edge.
            for(int sign:{1,-1})for(int i=1;left;i++){
                int line=lane+sign*i;
                if(line<1||line+1>=s.lanes(side))break;
                auto q=s.edge(side,line);
                int depth=c.input?c.span+1:0;
                bool clear=true;
                for(int j=0;j<=depth;++j)if(wall[index(q+delta[side]*j)]){clear=false;break;}
                if(!clear)break;
                for(int j=0;j<=depth;++j)claim(q+delta[side]*j,{c.input?Reservation::Inlet:Reservation::Outlet,int(&c-s.circuits.data())});
                c.parallel.push_back(q);--left;
            }
            if(left)throw Blocked("insufficient boundary space",-1,c.key);
        }
        for(auto& [key,temperature]:p.primingFluids)for(int ci=0;ci<int(s.circuits.size());++ci){
            auto circuit=s.circuits.begin()+ci;
            if(circuit->key!=key)continue;
            require(circuit->fluid&&circuit->input==0,"invalid priming network");
            auto& taps=s.tracks.at(circuit->tracks.front()).taps;
            int target=taps.front().p.x;
            if(!s.region.anchor.empty()&&p.domain(s.region).materials.contains(key)){
                vector<int> receivers;
                for(int track:circuit->tracks)for(auto& t:s.tracks[track].taps)
                    if(t.amount<0)receivers.push_back(t.p.x);
                if(!receivers.empty()){
                    auto mid=receivers.begin()+receivers.size()/2;
                    nth_element(receivers.begin(),mid,receivers.end());
                    target=*mid;
                }
            }
            int x=-1,side=p.hw.tank.size,depth=side+4;
            int input=p.hw.tank.socketX(0),outlet=p.hw.tank.socketX(8);
            for(int a=2;a+side+1<s.width;++a){
                if(x>=0&&abs(x+outlet-target)<=abs(a+outlet-target))continue;
                bool open=s.height>depth;
                for(int y=0;y<depth&&open;++y)for(int i=-1;i<=side;++i)
                    if(wall[index({a+i,y})]){open=false;break;}
                if(open)x=a;
            }
            if(x<0)throw Blocked("no space for startup port",-1,key);
            // Keep the source isolated from the return, including the
            // two side connectors of a diagonally ported storage tank.
            for(int y=0;y<depth;++y)for(int i=-1;i<=side;++i)claim({x+i,y},{Reservation::Inlet,int(circuit-s.circuits.begin())});
            int valve=x+input,control=valve+(input>side/2?-1:1);
            int port=s.add({valve,0},p.hw.pipe,0,0,key);
            int pump=s.add({valve,1},p.hw.pump,2,0,key);
            int tank=s.add({x,3},p.hw.tank.name,0,0,key);
            int latch=s.add({control,1},p.hw.decider,0,0,key);
            int marker=s.add({control,0},p.hw.marker,0,0,key);
            int threshold=s.primingLevel(p,ci);
            s.fills.push_back({key,port,pump,tank,latch,marker,threshold,{x+outlet,depth-1},ci});
        }
        // Rigid endpoints take precedence over a movable electrical entry.
        // Reserve a complete legal footprint before committing any paths.
        auto& pole=p.hw.supply(s.powerPrototype).front();
        for(int y=0;y<=entryDepth(s.height,pole);++y)for(int x=0;x<=s.width-pole.size;++x){
            if(!freeSquare({x,y},pole.size,s.width,s.height))continue;
            s.anchor={x,y};
            for(int i=0;i<pole.size;++i)for(int j=0;j<pole.size;++j)claim(s.anchor+Point{i,j},{Reservation::Power,0});
            logistics(p,s);
            return;
        }
        throw Blocked("power inlet footprint");
    }
};

}
