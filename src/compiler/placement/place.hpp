#pragma once
#include "search/state.hpp"
#include "cuda/guide.hpp"
namespace physical {
Point sizeOf(const Module& m,int n){
    int left=0,right=0,above=0,below=0;
    for(auto& pin:m.pins){
        if(pin.fluid){if(pin.slot<3)above=2;else below=2;}
        else if(pin.slot==3)above=3;
        else if(pin.slot<2)left=max(left,2+pin.slot);
        else right=max(right,pin.slot==2?3:2);
    }
    return {max(1,left)+m.size+max(1,right),m.size*n+above+below};
}
void pack(const Problem& p,Draft& d,FactoryState& s){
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
void place(const Problem& p,const Draft& d,FactoryState& s){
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
               ranges::all_of(m.pins,[&](auto& x){return x.fluid||x.slot!=0||-x.amount*m.crafts/m.count<=2.5;}))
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
                    arm=s.addArm(pos(ax,ay),p.hw.pick(pin.key,q,far?2:1,false,m.filtered.contains(pin.key)),direction(facing),pin.key);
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
int hubRange2(const Hardware& hw,Point hub,Point box){
    Point d=(hub-box)*2+Point{hw.hubSize-1,hw.hubSize-1};
    return max(abs(d.x),abs(d.y));
}
bool hubCovers(const Hardware& hw,Point hub,Point box){
    return hubRange2(hw,hub,box)<2*hw.hubRadius;
}
bool hubLink(const Hardware& hw,Point a,Point b){
    return hypot(double(a.x-b.x),double(a.y-b.y))<=2*hw.hubRadius;
}

struct Board {
    int pad;
    int w,n;
    vector<unsigned char> wall;
    vector<int> surface;
    Board(const Problem& p,const FactoryState& s):pad(p.hw.channels.padding),w(s.width+2*pad),n(w*(s.height+2*pad)),wall(n,1),surface(n,-1){
        for(int y=0;y<s.height;y++)fill_n(wall.begin()+index({0,y}),s.width,uint8_t{0});
    }
    int index(Point p)const{return (p.y+pad)*w+p.x+pad;}
    Point point(int i)const{return {i%w-pad,i/w-pad};}
    void claim(Point p,int id=-2){
        int at=index(p);
        if(wall.at(at))throw Blocked("occupied tile "+to_string(p.x)+","+to_string(p.y)+" ids "+to_string(surface[at])+","+to_string(id));
        wall[at]=1;surface[at]=id;
    }
    void machines(const Problem& p,const FactoryState& s){
        for(int i=0;i<int(s.machines.size());++i){
            auto dim=p.module(i).extent(s.machines[i].turn);
            for(int y=0;y<dim.y;++y)for(int x=0;x<dim.x;++x)claim(s.machines[i].origin+Point{x,y});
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
            if(!outlets.contains(i))claim(s.edge(d,i));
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
                            claim(q);claim(q+delta[d]);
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
        constexpr int inf=100000000;
        vector<int> prev(m,inf),cost(m);
        vector<int> parent(k*m,-1),spans(k*m);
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
            int reach=min(depth-(c.through?4:2),c.fluid?p.hw.pipeReach:p.hw.belts.at(c.tier).span);
            bool open=!c.fluid&&p.hw.belts.at(c.tier).open;
            if(open)reach=1;
            for(int j=0;j<m;j++){
                if(j>=pitch&&(adjacent||best<0||prev[j-pitch]<prev[best]))best=j-pitch;
                cost[j]=inf;
                if((i&&best<0)||!clear(j))continue;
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
                cost[j]=i==0?shift:min(inf,prev[best]+shift);
                parent[i*m+j]=best;
                spans[i*m+j]=length;
            }
            prev.swap(cost);
        }
        int j=int(min_element(prev.begin(),prev.end())-prev.begin());
        if(prev[j]>=inf)throw Blocked("insufficient inlet space");
        for(int i=k-1;i>=0;--i){
            auto& c=*ports[i];c.boundary=s.edge(d,j+1);c.span=spans[i*m+j];
            claim(c.boundary);claim(c.boundary+delta[d]);
            if(c.span>1)claim(c.inlet()-delta[d]);
            if(!c.fluid||!wall[index(c.inlet())])claim(c.inlet());
            if(c.through){claim(s.outlet(c));claim(s.outlet(c)-delta[d]);}
            if(c.span>1)c.marker=s.add(c.boundary+delta[d],"constant-combinator",d,0,c.key);
            j=parent[i*m+j];
        }
        protectGaps(p,s,d);
    }
    void reserveInputs(const Problem& p,FactoryState& s){
        array<vector<Circuit*>,4> ports;
        for(auto& c:s.circuits)if(c.input)ports[c.inward].push_back(&c);
        // A pass-through fixes both ends before perpendicular taps are assigned.
        for(bool first:{true,false})for(int d=0;d<4;++d)
            if((p.repeatAxis==d%2)==first)reserveEdge(p,s,d,ports[d]);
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
        s.provider=s.add(input,"passive-provider-chest");
        s.providerMark=s.add(marker,"constant-combinator");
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
        while(!pending.empty()){
            Point goal=*ranges::min_element(pending,{},gap);
            int before=gap(goal);
            optional<Point> chosen;
            tuple<int,int,int> rank{1,INT_MAX,INT_MAX};
            for(Point pos:sites){
                bool linked=s.roboports.empty()?hubCovers(hw,pos,input):ranges::any_of(s.roboports,[&](int id){
                    return hubLink(hw,pos,s.assets[id].p);
                });
                if(!linked)continue;
                int hits=int(ranges::count_if(pending,[&](Point box){return hubCovers(hw,pos,box);}));
                int next=hubRange2(hw,pos,goal);
                if(!hits&&next>=before)continue;
                int span=hits?max(next,s.roboports.empty()?hubRange2(hw,pos,input):0):next;
                auto score=tuple{-hits,span,distance(pos,input)};
                if(score<rank){rank=score;chosen=pos;}
            }
            if(!chosen)throw Blocked("no connected coverage for startup requesters");
            Point q=*chosen;
            for(int y=0;y<side;++y)for(int x=0;x<side;++x)claim(q+Point{x,y});
            s.roboports.push_back(s.add(q,"roboport"));
            erase_if(pending,[&](Point box){return hubCovers(hw,q,box);});
            erase_if(sites,[&](Point t){return abs(q.x-t.x)<side&&abs(q.y-t.y)<side;});
        }
    }
    // Resolve one witness on failure. The routing grid itself stays compact.
    J occupant(const Problem& p,const FactoryState& s,Point q,const set<int>& starts,int checked)const{
        auto inside=[&](Point a,int size){
            return q.x>=a.x&&q.y>=a.y&&q.x<a.x+size&&q.y<a.y+size;
        };
        if(q.x<0||q.y<0||q.x>=s.width||q.y>=s.height)return "boundary";
        for(int j=0;j<int(s.machines.size());++j){
            auto d=p.module(j).extent(s.machines[j].turn),r=q-s.machines[j].origin;
            if(r.x>=0&&r.y>=0&&r.x<d.x&&r.y<d.y)return {{"machine",j+1},{"line",p.module(j).key}};
        }
        for(auto& a:s.assets)if(inside(a.p,p.hw.side(a.name))||
           (p.hw.twoTiles(a.name)&&q==secondCell(a.p,a.dir)))return {{"device",a.name},{"material",a.net}};
        for(int j=0;j<int(s.tracks.size());++j){
            auto& t=s.tracks[j];
            if(t.dir<0){
                if(ranges::find(t.manifold,q)==t.manifold.end()&&ranges::none_of(t.taps,[&](auto& u){
                    return u.p==q||u.p+t.bypass==q;
                }))continue;
            }else{
                Point first=starts.contains(j)?t.taps.front().p:t.start();
                if(t.mate>=0&&q!=t.feed){
                    if(t.mate<j)continue;
                    first=t.feed+delta[t.entry];
                }
                Point last=t.mate<0&&!t.ordered&&j>=checked?t.taps.back().p:t.end();
                if(distance(first,q)+distance(q,last)!=distance(first,last))continue;
            }
            return {{"track",j},{"group",t.group},{"material",t.key}};
        }
        return inside({0,0},p.hw.supply(s.powerPrototype).front().size)?"supply":"port";
    }
    void reserve(const Problem& p,FactoryState& s,ExitConflicts* conflicts=nullptr,int leaf=-1){
        machines(p,s);
        for(auto& a:s.assets){
            if(a.branchSide)claim(a.other());
            if(p.hw.twoTiles(a.name))claim(secondCell(a.p,a.dir));
            int side=p.hw.side(a.name);
            for(int x=0;x<side;++x)for(int y=0;y<side;++y)claim(a.p+Point{x,y});
        }
        for(auto& link:s.collection.links){
            claim(link.start(s.assets.at(link.from)));
            claim(link.end(s.assets.at(link.to)));
        }
        set<int> starts;
        if(conflicts)for(auto& c:s.circuits)if(!c.fluid&&!c.input)starts.insert(c.tracks.at(0));
        for(int i=0;i<int(s.tracks.size());i++){
            auto& t=s.tracks[i];
            if(t.dir<0){
                for(auto& u:t.taps){
                    claim(u.p);
                    if(t.bypass!=Point{})claim(u.p+t.bypass);
                }
                for(auto q:t.manifold)claim(q);
                continue;
            }
            Point head=starts.contains(i)?t.taps.front().p:t.start();
            if(t.mate>=0){
                claim(t.feed);
                if(t.mate<i)continue;
                head=t.feed+delta[t.entry];
            }
            // Reserve every fixed segment before its reversible exit.
            // This makes a collision with an arm or another row independent
            // of which track happened to be visited first.
            Point last=conflicts&&t.mate<0&&!t.ordered?t.taps.back().p:t.end();
            set<Point> below;
            for(int j=1;j<int(t.taps.size());++j){
                Point a=t.taps[j-1].p,z=t.taps[j].p;
                if(t.tunnel(a,z))for(int k=2;k<distance(a,z)-1;++k)below.insert(a+delta[t.dir]*k);
                if(t.taps[j-1].bridges(t.taps[j]))
                    for(int k=1;k<distance(a,z);++k)below.insert(a+delta[t.dir]*k);
            }
            for(Point q=head;;q=q+delta[t.dir]){
                if(!below.contains(q))claim(q);
                if(q==last)break;
            }
        }
        for(auto& c:s.circuits)if(c.output){
            claim(c.boundary);
            auto q=c.boundary-delta[c.inward];
            if(c.fluid&&p.retention.contains(c.key)){
                Point second=q-delta[c.inward];
                claim(q);claim(second);claim(second-delta[c.inward]);
                c.outletPump=s.add({min(q.x,second.x),min(q.y,second.y)},"pump",c.inward,0,c.key);
                continue;
            }
            auto& tail=s.tracks[c.tracks.back()];
            // The last pickup may also be the penultimate output belt.
            if(!tail.leaveOnTap||tail.end()!=q)claim(q);
        }
        int size=p.hw.supply(s.powerPrototype).front().size;
        for(int y=0;y<size;++y)for(int x=0;x<size;++x)claim({x,y});
        if(conflicts){
            for(int i=0;i<int(s.tracks.size());++i){
                auto& t=s.tracks[i];
                if(t.dir<0||t.ordered||t.mate>=0||t.leaveOnTap||t.separateInlet)continue;
                if(!wall.at(index(t.end()))){claim(t.end());continue;}
                // A priority outlet terminates at its last pickup. It needs
                // no outgoing connection. Review still rejects side feeds.
                if(i==leaf)continue;
                Point opposite=t.taps.front().p-delta[t.dir];
                bool free=!wall.at(index(opposite));
                // With two fixed ends a reversal still requires both cells.
                bool reversible=free&&(starts.contains(i)||t.enterOnTap);
                if(conflicts->ids.empty()||(conflicts->reversible&&!reversible)){
                    conflicts->example={{"material",t.key},{"track",i},{"group",t.group},
                        {"cell",t.end()},{"owner",occupant(p,s,t.end(),starts,i)},
                        {"opposite",opposite},{"reversible",reversible}};
                    if(!free)conflicts->example["opposite_owner"]=occupant(p,s,opposite,starts,i);
                }
                conflicts->ids.push_back(i);
                conflicts->reversible&=reversible;
            }
            if(!conflicts->ids.empty())throw Blocked("occupied exit",-1,conflicts->example.at("material").get<string>());
        }
        for(auto& t:s.tracks)if(t.separateInlet&&t.entry>=0&&t.mate<0){
            Point ahead=t.taps.back().p+delta[t.dir];
            if(!wall.at(index(ahead)))claim(ahead);
        }
        protectOutletGaps(p,s);
        reserveInputs(p,s);
        for(auto& c:s.circuits)if(c.fluid&&c.mouths()>1){
            if(c.outletPump>=0)throw Blocked(Conflict::Capacity,"fluid port capacity",-1,c.key);
            c.parallel.clear();
            int side=c.input?c.inward:(c.inward+2)%4;
            int lane=laneAt(c.boundary,side);
            int left=c.mouths()-1;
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
                for(int j=0;j<=depth;++j)claim(q+delta[side]*j);
                c.parallel.push_back(q);--left;
            }
            if(left)throw Blocked("insufficient boundary space",-1,c.key);
        }
        for(auto& [key,temperature]:p.primingFluids){
            auto circuit=ranges::find(s.circuits,key,&Circuit::key);
            require(circuit!=s.circuits.end()&&circuit->fluid&&circuit->input==0,"invalid priming network");
            auto& taps=s.tracks.at(circuit->tracks.front()).taps;
            int target=taps.front().p.x;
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
            for(int y=0;y<depth;++y)for(int i=-1;i<=side;++i)claim({x+i,y});
            int valve=x+input,control=valve+(input>side/2?-1:1);
            int port=s.add({valve,0},p.hw.pipe,0,0,key);
            int pump=s.add({valve,1},"pump",2,0,key);
            int tank=s.add({x,3},p.hw.tank.name,0,0,key);
            int latch=s.add({control,1},"decider-combinator",0,0,key);
            int marker=s.add({control,0},"constant-combinator",0,0,key);
            int threshold=p.primingCutoff(key);
            s.fills.push_back({key,port,pump,tank,latch,marker,threshold,{x+outlet,depth-1}});
        }
        logistics(p,s);
    }
};

}
