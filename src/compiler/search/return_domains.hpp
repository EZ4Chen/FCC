#pragma once
#include "placement/layout.hpp"
#include "emit/review.hpp"
#include "search/schedule.hpp"

namespace physical::returns {
using Port=retention::Port;
inline bool competing(const retention::Rule& r){
    return !r.grower.empty()&&r.local>eps&&r.fresh>eps&&r.returned&&!r.deficit&&!r.fluid;
}
// Resolve a directed cut on the installed tracks. Divert an entire fresh
// row, never a fractional product of a machine without a physical splitter.
// Subtract the same flow from both sides of the buffer. The parent remains
// available when neither the row nor the two new connections can fit.
inline void branchFresh(const Problem& p,FactoryState& s,const string& key){
    auto& r=p.retention.at(key);
    if(!competing(r)||p.perish.contains(key))throw Blocked("no fresh supply cut",-1,key);
    Circuit *in=nullptr,*out=nullptr;
    Tap *deposit=nullptr,*release=nullptr;
    for(auto& c:s.circuits)if(c.key==key)for(int id:c.tracks){
        auto& t=s.tracks[id];
        if(t.port!=Port::incoming&&t.port!=Port::internal)continue;
        bool entry=t.port==Port::incoming;
        auto& path=entry?in:out;
        if(path||c.network||c.input||c.output||!c.branches.empty()||t.taps.size()!=1)
            throw Blocked("nonlocal supply cut",-1,key);
        path=&c;
        (entry?deposit:release)=&t.taps.front();
    }
    if(!in||!out||deposit->buffer<0||deposit->buffer!=release->buffer)
        throw Blocked("missing supply pair",-1,key);
    int row=-1;
    double best=0;
    for(int id:in->tracks){
        auto& t=s.tracks[id];
        double q=t.rate();
        if(t.mate>=0||t.ordered||q<=eps||q>=min(r.fresh,release->amount)-eps||
           q+deposit->amount>=-eps||ranges::any_of(t.taps,[&](auto& u){
               return u.machine<0||u.amount<=0||p.loops.at(key).producers.contains(p.module(u.machine).key);
           }))continue;
        // Use the order of this candidate, not a prescribed split ratio.
        // Reordering the sources yields a different cut on replay.
        row=id;best=q;break;
    }
    if(row<0)throw Blocked("no independent fresh row",-1,key);
    auto& machines=s.freshConsumers[key];
    for(auto& u:s.tracks[row].taps)machines.insert(u.machine+1);
    for(int id:in->tracks)if(id!=row)for(auto& u:s.tracks[id].taps)
        if(machines.contains(u.machine+1))throw Blocked("split producer contact",-1,key);
    deposit->amount+=best;release->amount-=best;
    std::erase(in->tracks,row);
    out->tracks.insert(out->tracks.begin(),row);
    out->tier=max(out->tier,s.tracks[row].tier);
    for(int i:out->tracks)s.tracks[i].tier=out->tier;
}

// Split an existing, balanced storage cut. A cascade can pass its *real*
// released surplus into another deposit belt. No new external supply,
// synthetic machine, extra initial lot or unconnected inventory is allowed.
inline bool divisible(const Problem& p,const string& key,const retention::Rule& r){
    return !r.grower.empty()&&!r.requested&&!r.fill&&!r.deficit&&!r.fluid&&
           !r.exported&&r.fresh==0&&r.local>eps&&!p.perish.contains(key)&&
           ranges::none_of(p.retention,[&](auto& other){
               return other.first!=key&&other.second.grower==r.grower;
           })&&
           ranges::any_of(p.modules,[&](auto& m){
               return m.key==r.grower&&m.count>1&&m.sharedCharge.contains(key);
           });
}
struct Cut {
    int box=-1,bank=-1,deposit=-1,withdraw=-1;
    map<Port,int> terminals;
    vector<int> producers,receivers;
};
inline optional<Cut> isolate(const Problem& p,const FactoryState& s,const string& key,int target=-1){
    if(!p.retention.contains(key)||!divisible(p,key,p.retention.at(key)))return {};
    Cut cut;
    for(int i=0;i<int(s.circuits.size());++i){
        auto& c=s.circuits[i];
        if(c.key!=key)continue;
        if(c.input||c.output||c.network||(!c.branches.empty()&&!releasedTree(s,c)))return {};
        for(int t:c.tracks){
            auto& track=s.tracks[t];
            if(track.mate>=0||track.bus>=0||track.ordered||track.taps.empty())return {};
            auto& a=track.taps.front();
            if(a.buffer<0||(target>=0&&a.buffer!=target))continue;
            if(track.taps.size()!=1||(cut.box>=0&&cut.box!=a.buffer)||
               !cut.terminals.emplace(track.port,t).second)return {};
            cut.box=a.buffer;cut.bank=track.group;
            if(track.port==Port::incoming)cut.deposit=i;
            if(track.port==Port::recycle)cut.withdraw=i;
        }
    }
    if(cut.deposit<0||cut.withdraw<=cut.deposit||!cut.terminals.contains(Port::internal)||
       cut.terminals.size()!=3||cut.bank<0)return {};
    const auto& a=s.circuits[cut.deposit].tracks;
    const auto& b=s.circuits[cut.withdraw].tracks;
    if(a.back()!=cut.terminals.at(Port::incoming)||b.front()!=cut.terminals.at(Port::recycle))return {};
    cut.producers.assign(a.begin(),a.end()-1);
    cut.receivers.assign(b.begin()+1,b.end());
    for(auto* side:{&cut.producers,&cut.receivers})for(int id:*side)for(auto& u:s.tracks[id].taps)
        if(u.machine<0||u.buffer>=0||p.module(u.machine).key!=p.retention.at(key).grower)return {};
    if(cut.receivers.size()<2||cut.producers.size()<2)return {};
    return cut;
}

// Change the one-shot injection point and staged pickup order without
// changing the material cut. The first lot skips the inlet leg. Subsequent
// waves pay both legs, so optimizing these two decisions differs.
inline J launch(const Problem& p,const FactoryState& s,const string& key){
    if(!isolate(p,s,key))return {};
    auto stores=inventories(p,s);
    auto& v=stores.at({key,0});
    if(!v.pilot||!v.tail||v.boxes.size()!=1)return {};
    J rows=J::array({J{{"material",key},{"boxes",v.boxes},{"growth",true}}});
    measureReturns(p,s,rows);
    auto& r=rows.front();
    if(!r.contains("return_seconds"))return {};
    map<int,double> cycle;
    pair<double,int> best{numeric_limits<double>::infinity(),-1};
    for(auto& trip:r.at("return_seconds")){
        int i=trip.at(0).get<int>()-1;
        if(!v.members.contains(i))continue;
        auto& machine=s.machines.at(i);
        double lag=trip.at(1).get<double>()+1./machine.capacity(p.module(i));
        best=min(best,pair{lag,i});
        cycle[i]=lag+trip.at(2).get<double>();
    }
    if(cycle.size()!=v.members.size()||best.second<0)return {};
    vector<int> order(v.members.begin(),v.members.end());
    ranges::sort(order,{},[&](int i){return tuple{i!=v.tail-1,cycle.at(i),i};});
    return J{{"material",key},{"seed",best.second},{"priority",order}};
}

// Generate a spatial bisection. The trial records machine identities,
// not a grouping of volatile track numbers. Other cuts use the same installer.
inline J propose(const Problem& p,const FactoryState& s,int axis){
    vector<J> proposals;
    for(auto& [key,r]:p.retention){
        auto cut=isolate(p,s,key);
        if(!cut)continue;
        Point home=s.assets.at(cut->box).p;
        vector<pair<int,int>> order;
        for(int i:cut->receivers){
            auto q=s.tracks[i].taps.front().p;
            order.emplace_back(axis%3==0?distance(q,home):axis%3==1?q.x:q.y,i);
        }
        ranges::sort(order);
        if(distance(s.tracks[order.front().second].taps.front().p,home)>
           distance(s.tracks[order.back().second].taps.front().p,home))ranges::reverse(order);
        set<int> group;
        for(size_t i=(order.size()+1)/2;i<order.size();++i)
            for(auto& tap:s.tracks[order[i].second].taps)group.insert(tap.machine);
        proposals.push_back(J{{"material",key},{"upstream",group}});
    }
    return proposals.empty()?J(nullptr):proposals[size_t(axis)%proposals.size()];
}

// A local placement move never changes inventory ownership or other banks.
// Enumerate empty rectangles with a summed-area table. Keep the old socket
// of each unplaced bank reserved. Releasing a socket cannot invalidate a
// previously generated free site. Price the two real interfaces separately.
inline int gather(const Mapping& m,Floorplan& floor,const string& key,bool center){
    struct Member {int id;Point size;vector<pair<Point,double>> pins;};
    vector<Member> members;
    Point source{},sink{};
    int home=-1;
    vector<int> xs,ys;
    for(int i=0;i<int(m.banks.size());++i){
        auto& b=m.banks[i];
        auto& pose=floor.poses[i];
        Member member{i,b.box(pose.turn),{}};
        for(auto& track:b.tracks)if(track.key==key)for(auto& u:track.taps){
            Point at=b.position(pose,u.p);
            if(track.port==Port::recycle){home=i;source=at;}
            if(track.port==Port::incoming)sink=at;
            if(u.machine<0||!m.p.module(u.machine).draw.contains(key))continue;
            member.pins.emplace_back(at-pose.pos,u.amount);
            xs.push_back(at.x);ys.push_back(at.y);
        }
        if(!member.pins.empty())members.push_back(move(member));
    }
    if(home<0||members.empty())return 0;
    ranges::sort(xs);ranges::sort(ys);
    auto& hub=floor.poses.at(home);
    auto box=m.banks.at(home).box(hub.turn);
    Point median{xs[xs.size()/2],ys[ys.size()/2]};
    const int w=floor.width,h=floor.height;
    vector<int> prefix((w+1)*(h+1));
    auto value=[&](int x,int y)->int&{return prefix[y*(w+1)+x];};
    // Fixed rectangles include every other material, not just the
    // machines. An expanded footprint is never inferred from a name.
    auto occupy=[&](Point pos,Point size){
        for(int y=pos.y;y<pos.y+size.y;++y)for(int x=pos.x;x<pos.x+size.x;++x)
            value(x+1,y+1)=1;
    };
    for(int i=0;i<int(m.banks.size());++i){
        auto& pose=floor.poses[i];auto size=m.banks[i].box(pose.turn);
        if(pose.pos.x<0||pose.pos.y<0||pose.pos.x+size.x>w||pose.pos.y+size.y>h)return 0;
        occupy(pose.pos,size);
    }
    for(int y=1;y<=h;++y)for(int x=1;x<=w;++x)
        value(x,y)+=value(x-1,y)+value(x,y-1)-value(x-1,y-1);
    auto empty=[&](int x,int y,Point size){
        int u=x+size.x,v=y+size.y;
        return value(u,v)+value(x,y)==value(u,y)+value(x,v);
    };
    int moved=0;
    if(center){
        Point next=hub.pos;
        auto radius=[&](Point at){return distance(at+Point{box.x/2,box.y/2},median);};
        for(int y=0;y+box.y<=h;++y)for(int x=0;x+box.x<=w;++x)
            if(empty(x,y,box)&&radius({x,y})<radius(next))next={x,y};
        source=source+(next-hub.pos);sink=sink+(next-hub.pos);
        moved+=next!=hub.pos;hub.pos=next;
    }
    vector<pair<Point,Point>> used{{hub.pos,box}};
    auto price=[&](const Member& b,Point at){
        double work=0;
        for(auto [pin,q]:b.pins)work+=abs(q)*distance(pin+at,q>0?sink:source);
        return work;
    };
    ranges::stable_sort(members,{},[&](const Member& b){return -price(b,floor.poses[b.id].pos);});
    // Each orientation has a geometric domain, shared by all equal
    // footprints. No cap on distance or proof of infeasibility here.
    map<pair<int,int>,vector<Point>> sites;
    for(auto& b:members){
        auto size=b.size;
        auto [it,fresh]=sites.try_emplace(pair{size.x,size.y});
        auto& free=it->second;
        if(fresh)for(int y=0;y+size.y<=h;++y)for(int x=0;x+size.x<=w;++x)
            if(empty(x,y,size))free.push_back({x,y});
        auto& pos=floor.poses[b.id].pos;
        auto next=pos;
        double best=price(b,pos);
        erase_if(free,[&](Point q){
            for(auto [p,z]:used)if(q.x+size.x>p.x&&p.x+z.x>q.x&&q.y+size.y>p.y&&p.y+z.y>q.y)return true;
            double cost=price(b,q);
            if(cost<best){next=q;best=cost;}
            return false;
        });
        if(next!=pos){used.emplace_back(next,size);pos=next;++moved;}
    }
    return moved;
}

// One insertion sweep for the minimum latency objective. Inserting a
// stop before j changes its own prefix time and delays every later
// withdrawal by the same delta. Traverse deposits in reverse. Existing
// row orientation and inseparable taps are retained; capacity is checked
// on the actual routed order. O(n^2 + taps), no factorial enumeration.
inline vector<int> insertStops(const FactoryState& s,vector<int> ids,Point hub,bool back){
    struct Stop {int id;Point head,tail;double weight;int span;};
    vector<Stop> stops;
    for(int id:ids){
        auto& row=s.tracks.at(id).taps;
        Stop u{id,row.front().p,row.back().p,0.,0};
        if(back)swap(u.head,u.tail);
        for(size_t i=0;i<row.size();++i){
            u.weight+=abs(row[i].amount);
            if(i)u.span+=distance(row[i-1].p,row[i].p);
        }
        stops.push_back(u);
    }
    ranges::stable_sort(stops,{},[&](const Stop& a){return distance(hub,a.head)/max(a.weight,eps);});
    vector<Stop> path;
    double total=0;
    for(auto& a:stops){
        double suffix=total,best=numeric_limits<double>::infinity();
        int length=0;
        Point prev=hub;
        auto pos=path.end();
        for(auto it=path.begin();; ++it){
            int link=distance(prev,a.head);
            double cost=a.weight*(length+link);
            if(it!=path.end())
                cost+=suffix*(link+a.span+distance(a.tail,it->head)-distance(prev,it->head));
            if(cost<best){pos=it;best=cost;}
            if(it==path.end())break;
            length+=distance(prev,it->head)+it->span;
            prev=it->tail;suffix-=it->weight;
        }
        path.insert(pos,a);total+=a.weight;
    }
    ids.clear();
    for(auto& u:path)ids.push_back(u.id);
    return ids;
}

// Compare oriented paths from the store. Walk deposits backwards so
// that both prefixes represent a delay to/from the same stock reader.
// The last withdrawal is the protected seed. Choosing its position
// jointly with the deposit path changes the startup root without ever
// removing the individual staged gates. No geometric score rejects a site.
inline void sequence(const FactoryState& s,vector<int>& deposits,vector<int>& pickups,Point into,Point out,bool steady=false){
    if(deposits.empty()||pickups.empty())return;
    auto entry=[&](int t,bool back){auto& row=s.tracks[t].taps;return (back?row.back():row.front()).p;};
    auto exit=[&](int t,bool back){return entry(t,!back);};
    auto grow=[&](vector<int> order,Point home,bool back){
        for(auto i=order.begin();i!=order.end();++i){
            auto nearest=min_element(i,order.end(),[&](int a,int b){
                return distance(home,entry(a,back))<distance(home,entry(b,back));
            });
            iter_swap(i,nearest);home=exit(*i,back);
        }
        return order;
    };
    auto supply=grow(deposits,into,true),demand=grow(pickups,out,false);
    auto measure=[&](const vector<int>& order,Point pos,bool back,map<int,double>& delay){
        double path=0,work=0,flow=0;
        for(int i:order){
            auto& row=s.tracks[i].taps;
            for(int j=0;j<int(row.size());++j){
                auto& u=back?row[row.size()-1-j]:row[j];
                path+=distance(pos,u.p);pos=u.p;
                delay[u.machine]+=path;
                work+=abs(u.amount)*path;flow+=abs(u.amount);
            }
        }
        return work/max(eps,flow);
    };
    // One linear sweep per root. Prefix lengths are weighted by actual
    // turnover. Compare one bootstrap round and one production round.
    // The terminal domains contain complete tracks, never split a hand.
    double best=numeric_limits<double>::infinity();
    auto select=[&](const vector<int>& a,vector<int> b){
        map<int,double> back;
        double collect=measure(a,into,true,back);
        for(size_t i=0;i<b.size();++i){
            rotate(b.begin()+i,b.begin()+i+1,b.end());
            map<int,double> send;
            double deliver=measure(b,out,false,send);
            int pilot=s.tracks[b.back()].taps.back().machine;
            double score=collect+deliver+(steady?0.:back[pilot]+send[pilot]);
            if(score<best){
                best=score;deposits.assign(a.rbegin(),a.rend());pickups=b;
            }
            rotate(b.begin()+i,b.end()-1,b.end());
        }
    };
    vector<int> old(deposits.rbegin(),deposits.rend()),before=pickups;
    select(old,before);
    select(supply,demand);
    if(steady){
        select(insertStops(s,supply,into,true),insertStops(s,demand,out,false));
        return;
    }
    // Couple the return direction to the selected tail as well. The
    // nearest pickup is not necessarily the quickest first deposit.
    int root=s.tracks[pickups.back()].taps.back().machine;
    auto seed=ranges::find_if(supply,[&](int id){
        return ranges::any_of(s.tracks[id].taps,[&](auto& u){return u.machine==root;});
    });
    if(seed!=supply.end()&&seed!=supply.begin()){
        rotate(supply.begin(),seed,next(seed));
        select(supply,demand);
    }
}
inline bool reorder(const Problem& p,FactoryState& s,const string& key,bool steady=false){
    auto cut=isolate(p,s,key);
    if(!cut)return false;
    int a=cut->terminals.at(Port::incoming),b=cut->terminals.at(Port::recycle);
    sequence(s,cut->producers,cut->receivers,s.tracks[a].taps.front().p,s.tracks[b].taps.front().p,steady);
    cut->producers.push_back(a);cut->receivers.insert(cut->receivers.begin(),b);
    s.circuits[cut->deposit].tracks=move(cut->producers);
    s.circuits[cut->withdraw].tracks=move(cut->receivers);
    return true;
}

// A physical track cannot be split by changing stock ownership. Take
// the equivalence closure across BOTH deposits and withdrawals. Count
// shared trunk edges on the parent's actual wire tree as a price only.
// No absence of an edge in that witness implies an impossible partition.
inline vector<J> neighbours(const Problem& p,const FactoryState& s,const J& decision){
    string key=decision.at("material");
    auto cut=isolate(p,s,key);
    if(!cut)return {};
    auto base=decision.at("upstream").get<set<int>>();
    map<int,set<int>> tied;
    for(auto side:{&cut->receivers,&cut->producers})for(int t:*side){
        auto& row=s.tracks[t].taps;
        int a=row.front().machine;
        for(auto& u:row){tied[a].insert(u.machine);tied[u.machine].insert(a);}
    }
    vector<set<int>> groups;
    set<int> seen;
    for(auto& [id,_]:tied)if(seen.insert(id).second){
        vector<int> q{id};
        for(size_t k=0;k<q.size();++k)for(int j:tied.at(q[k]))if(seen.insert(j).second)q.push_back(j);
        groups.emplace_back(q.begin(),q.end());
    }
    int root=int(s.machines.size())+1+cut->box;
    map<int,vector<int>> graph;
    for(auto [a,b,c]:s.signals)if(c==1){graph[a].push_back(b);graph[b].push_back(a);}
    vector<int> bfs{root};
    map<int,int> prev{{root,0}};
    for(size_t k=0;k<bfs.size();++k){
        int u=bfs[k];
        for(int j:graph[u])if(prev.emplace(j,u).second)bfs.push_back(j);
    }
    using Counts=array<int,2>;
    map<int,Counts> reach;
    for(auto& [i,_]:tied)for(int u=i+1;u&&prev.contains(u);u=prev.at(u))
        ++reach[u][base.contains(i)];
    // Rank a single transfer in each direction by its incremental
    // overlap, then try their exchange. No quadratic pairing sweep.
    using Choice=tuple<int,int,int>;
    array<optional<Choice>,2> best;
    for(int k=0;k<int(groups.size());++k){
        auto& g=groups[k];
        int side=base.contains(*g.begin());
        if(ranges::any_of(g,[&](int i){return base.contains(i)!=bool(side);})){
            // A geometric cut crosses a tied block. Normalize membership
            // before computing any marginal prices.
            auto repaired=base;
            for(auto& block:groups)if(ranges::any_of(block,[&](int i){return base.contains(i);}))
                repaired.insert(block.begin(),block.end());
            if(repaired.size()==tied.size())repaired=groups.front();
            if(repaired.size()==tied.size())return {};
            return {J{{"material",key},{"upstream",repaired}}};
        }
        map<int,int> changes;
        for(int i:g)for(int u=i+1;u&&prev.contains(u);u=prev.at(u))++changes[u];
        int overlapChange=0;
        for(auto [u,n]:changes){
            auto [l,r]=reach.at(u);
            overlapChange-=l&&r;
            auto count=reach.at(u);
            count[side]-=n;count[1-side]+=n;
            overlapChange+=count[0]&&count[1];
        }
        auto price=Choice{overlapChange,int(g.size()),k};
        if(!best[side]||price<*best[side])best[side]=price;
    }
    vector<J> out;
    auto offer=[&](int mask){
        auto next=base;
        for(int i:{0,1})if(mask&(1<<i)){
            if(!best[i])return;
            for(int id:groups[get<2>(*best[i])])if(i)next.erase(id);else next.insert(id);
        }
        if(next!=base&&!next.empty()&&next.size()<tied.size())
            out.push_back(J{{"material",key},{"upstream",next}});
    };
    if(best[1]&&(!best[0]||*best[1]<*best[0])){offer(2);offer(1);}
    else {offer(1);offer(2);}
    offer(3);
    return out;
}

// The old bank is a normal replayable floor pose. A move displaces no
// other bank and obtains fresh ports, paths, controls and power on bind.
inline bool moveHome(const Mapping& m,const FactoryState& s,const J& decision,Floorplan& floor){
    auto cut=isolate(m.p,s,decision.at("material").get<string>());
    if(!cut)return false;
    auto upstream=decision.at("upstream").get<set<int>>();
    vector<int> xs,ys;
    for(int t:cut->receivers)for(auto& u:s.tracks[t].taps)if(!upstream.contains(u.machine)){
        xs.push_back(u.p.x);ys.push_back(u.p.y);
    }
    if(xs.empty())return false;
    ranges::sort(xs);ranges::sort(ys);
    Point target{xs[xs.size()/2],ys[ys.size()/2]};
    Board space(m.p,s);
    for(int k=0;k<int(floor.poses.size());++k)if(k!=cut->bank){
        auto& a=floor.poses[k];
        auto size=m.banks[k].box(a.turn);
        for(int y=0;y<size.y;++y)for(int x=0;x<size.x;++x){
            auto q=a.pos+Point{x,y};
            if(q.x>=0&&q.y>=0&&q.x<s.width&&q.y<s.height)space.wall[space.index(q)]=1;
        }
    }
    auto& pose=floor.poses.at(cut->bank);
    auto& bank=m.banks.at(cut->bank);
    int best=INT_MAX;
    auto chosen=pose;
    for(int d=0;d<4;d++){
        auto size=bank.box(d);
        for(int y=0;y+size.y<=s.height;++y)for(int x=0;x+size.x<=s.width;++x){
            Pose item{{x,y},d};
            auto at=bank.position(item,bank.assets.front().p);
            int cost=distance(target,at);
            if(cost>=best||at==s.assets[cut->box].p||!space.freeSquare(at-Point{2,2},5,s.width,s.height))continue;
            chosen=item;best=cost;
        }
    }
    if(best==INT_MAX)return false;
    pose=chosen;
    return true;
}

inline int splitPool(const Mapping& map,FactoryState& s,const J& decision,int target){
    auto& p=map.p;
    string key=decision.at("material");
    auto machines=decision.at("upstream").get<set<int>>();
    auto reject=[&]{throw Blocked("unavailable storage cut",-1,key);};
    auto cut=isolate(p,s,key,target);
    J canonical={{"material",key},{"upstream",machines}};
    bool timed=decision.value("cycle_order",false);
    if(timed)canonical["cycle_order"]=true;
    auto aim=decision.value("aim",vector<int>{});
    if(!aim.empty()){
        if(aim.size()!=2||aim[0]<0||aim[1]<0||aim[0]>=s.width||aim[1]>=s.height)reject();
        canonical["aim"]=aim;
    }
    if(!cut||machines.empty()||decision!=canonical)reject();
    const Bank& model=map.banks.at(cut->bank);
    if(model.tracks.size()!=3||model.assets.size()!=4||!model.devices.empty())reject();
    vector<int> supply,demand;
    set<int> seen;
    auto split=[&](vector<int>& from,vector<int>& into){
        double amount=0;
        erase_if(from,[&](int id){
            auto& t=s.tracks.at(id);
            bool move=machines.contains(t.taps.front().machine);
            for(auto& u:t.taps)if(machines.contains(u.machine)!=move)reject();
            if(move){
                for(auto& u:t.taps)seen.insert(u.machine);
                amount+=t.rate();into.push_back(id);
            }
            return move;
        });
        if(into.empty()||from.empty())reject();
        return amount;
    };
    double made=split(cut->producers,supply);
    double draw=-split(cut->receivers,demand);
    double surplus=made-draw;
    if(seen!=machines||draw<=eps||surplus<=eps)reject();
    // Keep the original downstream store. Its charge comes through the
    // upstream release, even when the initial material budget is one batch.
    for(int id:cut->receivers)for(auto& u:s.tracks[id].taps)s.suppliedByReturn.emplace(u.machine,key);
    auto change=[&](Port role,double changeBy){
        auto& q=s.tracks.at(cut->terminals.at(role)).taps.front().amount;
        q+=changeBy;
        if(abs(q)<=eps)reject();
    };
    change(Port::incoming,draw);
    change(Port::recycle,-draw);
    // Project the same measured interface bank near the participating
    // terminals. Leave turn and wire room; actual clearances are rechecked.
    Board board(p,s);
    board.machines(p,s);
    auto mark=[&](Point a){if(a.x>=0&&a.y>=0&&a.x<s.width&&a.y<s.height)board.wall[board.index(a)]=1;};
    for(auto& a:s.assets){
        int n=p.hw.side(a.name);
        for(int y=0;y<n;y++)for(int x=0;x<n;x++)mark(a.p+Point{x,y});
        if(p.hw.twoTiles(a.name))mark(secondCell(a.p,a.dir));
        if(a.branchSide)mark(a.other());
    }
    for(auto& t:s.tracks)for(auto& u:t.taps)mark(u.p);
    vector<int> xs,ys;
    for(auto id:machines){
        auto& m=s.machines.at(id);
        auto size=p.module(id).extent(m.turn);
        xs.push_back(m.origin.x+size.x/2);ys.push_back(m.origin.y+size.y/2);
    }
    ranges::sort(xs);ranges::sort(ys);
    Point median{xs[xs.size()/2],ys[ys.size()/2]};
    int best=INT_MAX;
    Pose chosen{};
    for(int turn=0;turn<4;++turn){
        auto box=model.box(turn);
        for(int y=0;y<=s.height-box.y;y++)for(int x=0;x<=s.width-box.x;x++){
            Pose pose{{x,y},turn};
            Point center=model.position(pose,model.assets.front().p);
            int score=distance(center,median)*3+distance(center,s.assets[cut->box].p);
            if(!aim.empty())score+=5*distance(center,Point{aim[0],aim[1]});
            if(score>=best||!board.freeSquare(center-Point{2,2},5,s.width,s.height))continue;
            best=score;chosen=pose;
        }
    }
    if(best==INT_MAX)reject();
    int first=int(s.tracks.size()),box=int(s.assets.size());
    model.bind(p,s,cut->bank,chosen);
    s.pools.emplace(box,box+1);
    std::map<Port,int> ends;
    for(int id=first;id<int(s.tracks.size());++id){
        auto& t=s.tracks[id];
        ends[t.port]=id;
        t.tier=s.tracks[cut->terminals.at(t.port)].tier;
        t.taps.front().amount=t.port==Port::incoming?-made:t.port==Port::recycle?draw:surplus;
    }
    // Retain the physical seed at the dead end of a short service order.
    auto nearest=[&](vector<int>& ids,Point start,bool upstream){
        for(auto i=ids.begin();i!=ids.end();++i){
            auto j=min_element(i,ids.end(),[&](int a,int b){
                auto rank=[&](int id){auto& t=s.tracks[id];return distance(start,upstream?t.end():t.start());};
                return rank(a)<rank(b);
            });
            iter_swap(i,j);
            auto& t=s.tracks[*i];
            start=upstream?t.start():t.end();
        }
        if(upstream)ranges::reverse(ids);
    };
    if(timed){
        auto optimize=[&](auto& paths,auto& a,auto& b){
            sequence(s,a,b,s.tracks[paths.at(Port::incoming)].taps.front().p,
                           s.tracks[paths.at(Port::recycle)].taps.front().p);
        };
        optimize(ends,supply,demand);
        optimize(cut->terminals,cut->producers,cut->receivers);
    }else{
        nearest(supply,s.assets[box].p,true);
        nearest(demand,s.assets[box].p,false);
    }
    supply.push_back(ends.at(Port::incoming));
    demand.insert(demand.begin(),ends.at(Port::recycle));
    cut->producers.insert(cut->producers.begin(),ends.at(Port::internal));
    cut->producers.push_back(cut->terminals.at(Port::incoming));
    cut->receivers.insert(cut->receivers.begin(),cut->terminals.at(Port::recycle));
    auto& deposit=s.circuits[cut->deposit];
    auto& recycle=s.circuits[cut->withdraw];
    deposit.tracks=move(cut->producers);recycle.tracks=move(cut->receivers);
    s.tracks.at(ends.at(Port::internal)).tier=deposit.tier;
    Circuit a{key,false,deposit.tier,move(supply),0,0,{},{}};
    Circuit b{key,false,recycle.tier,move(demand),0,0,{},{}};
    // Two-lane collection is a property of the new deposit path, not
    // an indivisible inventory. Rederive each lane assignment including
    // the connecting arm. assignPorts and installedLaneLoads independently
    // size/check the resulting paths after reorientation and routing.
    auto lanes=[&](Circuit& c){
        double load=0;
        int sources=0;
        for(int id:c.tracks)if(auto q=s.tracks[id].rate();q>eps){load+=q;++sources;}
        c.laneSupply=sources>1&&load>p.hw.capacity(key,1)+eps;
        if(c.laneSupply)balanceDeposits(p,s,c);
        else{
            int tier=p.hw.tier(key,load);
            if(tier>p.hw.count())throw Blocked(Conflict::Capacity,"inventory belt capacity",-1,key);
            c.tier=max(c.tier,tier);
            for(int id:c.tracks)s.tracks[id].tier=c.tier;
        }
    };
    lanes(a);
    lanes(deposit);
    s.circuits.insert(s.circuits.begin()+cut->deposit,{move(a),move(b)});
    return box;
}

// Split the funded end only. Each new pool supplies exactly its net
// surplus into the previous one, whose release and downstream edges
// remain unchanged. A strict subset at each step ensures termination.
inline void apply(const Mapping& map,FactoryState& s,const J& decision){
    auto root=decision;
    root.erase("refinements");
    int box=splitPool(map,s,root,-1);
    if(!decision.contains("refinements"))return;
    auto& steps=decision.at("refinements");
    require(steps.is_array()&&!steps.empty()&&steps.size()<s.machines.size(),"invalid return refinements");
    for(auto& ids:steps){
        J sub={{"material",root.at("material")},{"upstream",ids},{"cycle_order",true}};
        box=splitPool(map,s,sub,box);
    }
}

// Compute indecomposable sets from both directed station partitions.
// One flow-balanced spatial cut per visit. A failed grouping cannot
// invalidate the preceding signed decision or the other orientation.
inline optional<J> refinePool(const Problem& p,const FactoryState& s,const J& decision){
    string key=decision.at("material");
    int root=-1;
    for(auto& c:s.circuits)if(c.key==key){
        bool funded=false;
        int box=-1;
        for(int id:c.tracks)for(auto& tap:s.tracks[id].taps){
            if(tap.buffer>=0&&s.tracks[id].port==Port::recycle)box=tap.buffer;
            if(tap.machine>=0&&tap.amount<0&&!s.suppliedByReturn.contains({tap.machine,key}))funded=true;
        }
        if(funded&&box>=0)root=box;
    }
    if(root<0)return {};
    auto cut=isolate(p,s,key,root);
    if(!cut)return {};
    map<int,vector<int>> links;
    for(auto side:{&cut->receivers,&cut->producers})for(int id:*side){
        auto& taps=s.tracks[id].taps;
        int first=taps.front().machine;
        for(auto& u:taps){links[first].push_back(u.machine);links[u.machine].push_back(first);}
    }
    map<int,double> flow;
    for(int id:cut->receivers)for(auto& u:s.tracks[id].taps)flow[u.machine]-=u.amount;
    struct Block {vector<int> machines;double x=0,y=0,load=0;};
    vector<Block> blocks;
    set<int> seen;
    double total=0;
    for(auto& [i,_]:links)if(seen.insert(i).second){
        auto& b=blocks.emplace_back();
        b.machines.push_back(i);
        for(size_t j=0;j<b.machines.size();++j){
            int k=b.machines[j];
            for(int v:links.at(k))if(seen.insert(v).second)b.machines.push_back(v);
            auto pt=s.machines[k].origin;
            b.load+=flow[k];b.x+=flow[k]*pt.x;b.y+=flow[k]*pt.y;
        }
        if(b.load<=eps)return {};
        b.x/=b.load;b.y/=b.load;total+=b.load;
    }
    if(blocks.size()<2)return {};
    auto span=[&](auto member){auto [lo,hi]=ranges::minmax_element(blocks,{},member);return (*hi).*member-(*lo).*member;};
    bool horizontal=span(&Block::x)>=span(&Block::y);
    auto home=s.assets.at(root).p;
    auto pos=[&](const Block& b){return horizontal?b.x:b.y;};
    ranges::stable_sort(blocks,{},pos);
    double at=horizontal?home.x:home.y;
    if(abs(pos(blocks.front())-at)<abs(pos(blocks.back())-at))ranges::reverse(blocks);
    set<int> selected;
    double amount=0;
    for(size_t i=0;i+1<blocks.size();++i){
        auto& b=blocks[i];
        if(i&&abs(amount-total/2)<=abs(amount+b.load-total/2))break;
        selected.insert(b.machines.begin(),b.machines.end());amount+=b.load;
    }
    J next=decision;
    next["refinements"].push_back(selected);
    return next;
}
} // namespace physical::returns
