#pragma once
#include "routing/controls.hpp"
#include "routing/flow.hpp"
#include "routing/reservoir.hpp"
#include "routing/transit.hpp"

namespace physical {

// A pickup consumes its whole hand at once. Keep integer credits in units
// of 1/denominator of an item, allowing for two outstanding full swings.
inline pair<int,int> shareRatio(double fraction,int hands){
    int limit=int(INT_MAX/(4LL*hands+16));
    // Continued fractions preserve exact small splits such as 1/10 and
    // 5/59, without introducing an arbitrary decimal time base.
    int a=0,b=1,c=1,d=0;
    for(double x=fraction;;){
        if(d&&x>(limit-b)/d)break;
        int k=int(x);
        int n=k*c+a,q=k*d+b;
        a=c;b=d;c=n;d=q;
        if(abs(fraction*q-n)<=1.e-10)break;
        x=1./(x-k);
    }
    if(c<=0||c>=d||abs(double(c)/d-fraction)>1.e-10)
        throw Blocked(Conflict::Controls,"unrepresentable pickup share");
    return {c,d};
}

// Bind the abstract policy to readers. Count each arrival exactly once.
// A single belt cut is cheaper. Where sources and withdrawals interleave,
// the input mouth and the producer arms form the incoming cut instead.
inline vector<FeedShare> feedShares(const Problem& p,const FactoryState& s){
    vector<FeedShare> result;
    if(p.feeds.empty())return result;
    for(auto& line:s.circuits){
        fcc::sharing::Passage graph;
        auto plan=withdrawalPlan(p,s,line,line.network?&graph:nullptr);
        if(plan.demands.size()<2)continue;
        if(line.network&&graph.separated(line.path))continue;
        auto logic=allocation(plan,line,p.signalMode);
        // One physical splitter cannot alternate one lane and prioritize
        // the other. A local 50/50 witness alone cannot waive its meters.
        if(logic.rule==Distribution::Balanced&&!line.itinerary.empty()&&!equalTakeoffs(p,s,line))
            logic=plan.control(line.tracks,{},p.signalMode);
        if(logic.meter.empty())continue;
        if(p.signalMode=="none")throw Blocked(Conflict::Controls,"shared feed requires signals",-1,line.key);
        if(p.hw.controlWire<=0||p.hw.arithmeticWire<=0)throw Blocked(Conflict::Controls,"missing pickup control",-1,line.key);
        auto& path=line.path;
        map<Point,int> order;
        for(int i=0;i<int(path.size());++i){
            order[s.assets[path[i]].p]=i;
            auto mark=[&](auto& self,int splitter)->void{
                if(auto leaf=line.branchAt(splitter))for(int id:leaf->path){
                    auto& a=s.assets[id];order[a.p]=i;
                    if(a.branchSide)self(self,id);
                }
            };
            if(s.assets[path[i]].branchSide)mark(mark,path[i]);
        }
        int first=int(path.size()),producer=-1;
        for(int id:line.tracks)for(auto& u:s.tracks[id].taps){
            int at=order.at(u.p);
            if(u.amount>0)producer=max(producer,at);
            else first=min(first,at);
        }
        auto readable=[&](int i){
            auto& a=s.assets.at(path.at(i));
            return !a.kind&&!a.branchSide&&p.hw.circuitReach.contains(a.name);
        };
        auto reader=[&](int begin,int end){
            for(int i=begin;i<=end;++i)if(readable(i))return path[i];
            return -1;
        };
        // Tail inventory may be waiting on a different ingredient. It
        // cannot be picked up upstream. Release the whole set of accounts
        // only when backpressure reaches the common side of the first cut.
        int earliest=line.network?max(producer+1,graph.commonSuffix(path)):0;
        int stock=first;
        while(stock>=earliest&&!readable(stock))--stock;
        if(stock<earliest)throw controlObstruction("no shared belt stock sensor",line.key,
                                           {s.assets.at(path.at(first)).p},Blocked::ControlSite::Path);
        // Count as close as possible to the first contested pickup.
        // Prefer a complete belt tile of lead for the two logic stages.
        int sensor=-1;
        for(int i=stock-1;i>producer&&i>=earliest;--i)if(readable(i)){sensor=path[i];break;}
        vector<int> deposits;
        // A through belt can carry arbitrary additional flow to the next
        // plant. Credit the sum of local withdrawals, never the inlet.
        // This also leaves protected release hands under their sole owner.
        bool local=line.through||p.retention.contains(line.key);
        if(local){
            for(auto& [_,group]:plan.demands)for(auto& w:group.withdrawals)if(w.arm>=0)deposits.push_back(w.arm);
            ranges::sort(deposits);
            deposits.erase(unique(deposits.begin(),deposits.end()),deposits.end());
            if(deposits.empty())throw Blocked(Conflict::Controls,"no local withdrawal cut",-1,line.key);
            sensor=deposits.front();
        }else if(sensor<0){
            int start=stock-1;
            for(auto& w:plan.sources)if(w.station>=0){
                if(w.arm<0)throw Blocked(Conflict::Controls,"unmeasurable supply deposit",-1,line.key);
                deposits.push_back(w.arm);
                for(auto& u:s.tracks[w.station].taps)if(u.amount>0)start=min(start,order.at(u.p)-1);
            }
            ranges::sort(deposits);
            deposits.erase(unique(deposits.begin(),deposits.end()),deposits.end());
            if(line.input>0)sensor=reader(0,start);
            else if(!deposits.empty())sensor=deposits.front();
            if(sensor<0)throw Blocked(Conflict::Controls,"no shared belt measurement span",-1,line.key);
        }
        set<int> readers(deposits.begin(),deposits.end());
        readers.insert(sensor);
        DirectedSupply measured;
        if(!local)measured=BeltSpan(p,s,line).graph(p,s,line,readers);
        for(auto& goal:logic.meter){
            auto& g=plan.demands.at(goal);
            vector<int> arms;
            for(auto& w:g.withdrawals)if(w.arm>=0)arms.push_back(w.arm);
            ranges::sort(arms);
            arms.erase(unique(arms.begin(),arms.end()),arms.end());
            int hands=0;
            for(int arm:arms){
                for(auto& track:s.tracks)if(track.key!=line.key&&
                   ranges::any_of(track.taps,[&](auto& tap){return tap.arm==arm;}))
                    throw Blocked("pickup also serves another material",-1,line.key);
                auto& a=s.assets.at(arm);
                hands+=a.handSize(p.hw,line.key);
            }
            auto [part,all]=shareRatio(g.rate/plan.total,hands);
            bool shared=ranges::any_of(line.tracks,[&](int id){
                auto& t=s.tracks[id];
                return t.inletLane>=0||(t.mate>=0&&order.at(t.feed+delta[t.entry])<=stock);
            });
            int lanes=!shared&&(line.input>0||line.opposedOutput||line.laneSupply)?2:1;
            int watermark=LaneUse::stock(lanes,p.hw.layers(line.key),true);
            double flight=measured.outstanding(readers,{arms.begin(),arms.end()});
            result.push_back({sensor,path[stock],part,all,watermark,move(arms),deposits,line.key,local});
            result.back().ceiling=DirectedSupply::creditLimit(hands,all,flight);
        }
    }
    return result;
}

// Relays are actual installed poles. Keep the pickup pulses, the belt
// pulses and the inventory reading on isolated networks, including on
// sites that also have a return loop or reserve wiring.
using MeterWire=array<int,4>;
inline ReservePin meterPin(const Problem& p,const FactoryState& s,int i){
    auto& a=s.assets.at(i);
    if(p.hw.twoTiles(a.name))return {meterCenter2(a.p,a.dir),p.hw.circuitReach.at(a.name)};
    if(auto arm=p.hw.arm(a.name))return {a.p*2+Point{1,1},arm->wire};
    auto it=p.hw.circuitReach.find(a.name);
    if(it==p.hw.circuitReach.end())throw Blocked("missing circuit reach",-1,a.name);
    auto n=p.hw.side(a.name);
    return {a.p*2+Point{n,n},it->second};
}
inline vector<MeterWire> feedWires(PowerGrid grid,vector<array<int,2>>& copper){
    auto& p=grid.p;
    auto& s=grid.s;
    vector<MeterWire> wires;
    if(s.meters.empty())return wires;
    int first=int(s.machines.size())+1;
    array<set<int>,2> taken;
    for(auto [a,b,k]:s.signals){
        taken.at(k-1).insert(a-first);
        taken.at(k-1).insert(b-first);
    }
    auto pin=[&](int i){return meterPin(p,s,i);};
    auto connect=[&](int start,int color,vector<int> targets,string material,bool output=false){
        auto& used=taken[color-1];
        // Every terminal can relay this signal. Only poles may be used
        // between terminals. Claim only the paths that reach a terminal.
        vector<int> nodes{start};
        nodes.insert(nodes.end(),targets.begin(),targets.end());
        if(!output&&!used.insert(start).second)throw Blocked("overlapping belt sensors");
        for(int i:targets)if(!used.insert(i).second)throw Blocked("overlapping pickup signals");
        for(int i=0;i<int(s.assets.size());++i)
            if(p.hw.pole(s.assets[i].name)&&p.hw.circuitReach.contains(s.assets[i].name)&&!used.contains(i))
                nodes.push_back(i);
        vector<ReservePin> points;
        for(int i:nodes)points.push_back(pin(i));
        // Circuit connectors have their own reach. Copper pole degree
        // does not bound the number of red or green connections here.
        vector<int> tree{0};
        int left=int(targets.size());
        while(left){
            vector<int> parent(nodes.size(),-1),queue=tree;
            for(int j:tree)parent[j]=j;
            int end=-1;
            for(size_t i=0;i<queue.size()&&end<0;i++){
                int a=queue[i];
                for(int b=1;b<int(nodes.size());++b){
                    if(parent[b]>=0||!points[a].reaches(points[b]))continue;
                    parent[b]=a;
                    if(b<=int(targets.size())){end=b;break;}
                    queue.push_back(b);
                }
            }
            if(end<0){
                // Also expand backwards through unused poles. Only bridge
                // the gap between components that actually need to meet.
                vector<int> other;
                for(int i=1;i<=int(targets.size());++i)if(parent[i]<0){
                    other.push_back(i);parent[i]=-2;
                }
                tuple<int64_t,int,int> closest{INT64_MAX,-1,-1};
                for(size_t i=0;i<other.size();++i){
                    int x=other[i];
                    for(int y=0;y<int(nodes.size());++y){
                        if(parent[y]>=0)closest=min(closest,tuple{separation2(points[x].center2,points[y].center2),x,y});
                        else if(parent[y]==-1&&points[x].reaches(points[y])){
                            other.push_back(y);parent[y]=-2;
                        }
                    }
                }
                auto [gap,a,b]=closest;
                int id=grid.bridge(points[a],points[b],copper);
                if(id<0)throw controlObstruction("pickup signal out of reach",material,
                                                {s.assets[nodes[a]].p,s.assets[nodes[b]].p});
                nodes.push_back(id);points.push_back(pin(id));
                continue;
            }
            for(int j=end;parent[j]!=j;j=parent[j]){
                int a=parent[j];
                wires.push_back({nodes[a],color+(output&&!a?2:0),nodes[j],color});
                tree.push_back(j);used.insert(nodes[j]);
            }
            --left;
        }
    };
    map<int,vector<int>> sources,stocks;
    for(auto& m:s.meters){
        auto& incoming=sources[m.share.arrivals];
        if(incoming.empty())for(int id:m.share.deposits)if(id!=m.share.arrivals)incoming.push_back(id);
        incoming.push_back(m.credit);
        stocks[m.share.stock].push_back(m.gate);
        for(int i:{m.credit,m.debit,m.gate}){
            if(!pin(i).reaches(pin(m.gate)))throw Blocked("pickup counter span");
            wires.push_back({i,3,m.gate,1});
        }
        // A green wire carries both the enable signal (virtual X) and
        // the actual item pulse. The debit reads only the material.
        auto arms=m.share.pickups;
        arms.push_back(m.debit);
        connect(m.gate,2,move(arms),m.share.key,true);
    }
    for(auto& [id,targets]:sources)connect(id,1,targets,s.assets[id].net);
    for(auto& [id,targets]:stocks)connect(id,2,targets,s.assets[id].net);
    return wires;
}

inline void placeFeedMeters(const Problem& p,FactoryState& s,Board& board,bool planPower){
    auto shares=feedShares(p,s);
    if(shares.empty())return;
    auto powered=controlSpace(p,s,board);
    struct Slot {Point a,b,center;int dir;};
    vector<Slot> slots;
    auto clear=[&](Point q){return !board.wall[board.index(q)];};
    for(int y=0;y<s.height;++y)for(int x=0;x<s.width;++x)for(int d:{0,1}){
        Point a{x,y},b=secondCell(a,d);
        if(clear(a)&&clear(b)&&(planPower||powered.contains(a)||powered.contains(b)))
            slots.push_back({a,b,meterCenter2(a,d),d});
    }
    auto open=[&](const Slot& a){return clear(a.a)&&clear(a.b);};
    auto overlap=[](const Slot& a,const Slot& b){return a.a==b.a||a.a==b.b||a.b==b.a||a.b==b.b;};
    auto span=2*min(p.hw.arithmeticWire,p.hw.controlWire);
    for(auto& share:shares){
        Point center=s.assets.at(share.pickups.front()).p*2+Point{1,1};
        Point sensor=meterPin(p,s,share.stock).center2;
        auto box=Footprint(p,s).body;
        auto rank=[&](const Slot& a){
            auto bounds=box;bounds.include(a.a,1);bounds.include(a.b,1);
            int reach=planPower?max(distance(a.center,center),distance(a.center,sensor)):distance(a.center,center);
            return tuple{bounds.area(),reach,distance(a.center,center),a.a,a.dir};
        };
        ranges::sort(slots,{},rank);
        auto put=[&](const Slot& slot,const string& name){
            board.claim(slot.a);board.claim(slot.b);
            return s.add(slot.a,name,slot.dir);
        };
        auto place=[&]{
            for(auto& gate:slots)if(open(gate)){
                vector<const Slot*> nearby;
                for(auto& slot:slots){
                    if(!open(slot)||overlap(slot,gate)||length2(slot.center,gate.center)>span*span)continue;
                    for(auto prior:nearby)if(!overlap(*prior,slot)){
                        int a=put(*prior,p.hw.arithmetic),b=put(slot,p.hw.arithmetic);
                        s.meters.push_back({move(share),a,b,put(gate,p.hw.decider)});
                        return;
                    }
                    nearby.push_back(&slot);
                }
            }
            throw controlObstruction("no powered pickup counter site",s.assets[share.arrivals].net,
                                     {s.assets[share.arrivals].p,s.assets[share.stock].p});
        };
        place();
    }
}

// Long links need a relay near each terminal even if the nearest power
// source is a substation beyond the terminal's circuit wire range.
inline vector<ReservePin> meterRelays(const Problem& p,const FactoryState& s){
    set<int> terminals;
    auto link=[&](int a,int b){
        if(meterPin(p,s,a).reaches(meterPin(p,s,b)))return;
        terminals.insert(a);terminals.insert(b);
    };
    for(auto& m:s.meters){
        link(m.share.arrivals,m.credit);
        for(int id:m.share.deposits)link(id,m.credit);
        link(m.share.stock,m.gate);
        for(int id:m.share.pickups)link(m.gate,id);
    }
    vector<ReservePin> result;
    for(int id:terminals)result.push_back(meterPin(p,s,id));
    return result;
}

inline void reviewFeedMeters(const Problem& p,const FactoryState& s,set<int>& used){
    auto shares=feedShares(p,s);
    require(shares.size()==s.meters.size(),"wrong pickup counter count");
    for(size_t i=0;i<shares.size();++i){
        auto& m=s.meters[i];
        require(shares[i]==m.share,"pickup counter does not match physical demand");
        for(int j:{m.credit,m.debit,m.gate}){
            auto& a=s.assets.at(j);
            require(a.name==(j==m.gate?p.hw.decider:p.hw.arithmetic)&&
                    used.insert(j).second&&(a.dir==0||a.dir==1),"bad pickup counter");
            require(ranges::any_of(s.assets,[&](const Asset& e){
                auto pole=p.hw.pole(e.name);
                return pole&&(covers(a.p,e.p,*pole)||covers(secondCell(a.p,a.dir),e.p,*pole));
            }),"unpowered pickup counter");
        }
    }
    // A later entry-pole move can create a different shortest path.
    // Verify the installed wires and their isolated terminals directly.
    using Pin=pair<int,int>;
    map<Pin,set<Pin>> graph;
    for(auto [a,i,b,j]:s.meterWires){
        Pin u{a,i},v{b,j};
        require(i>=1&&i<=4&&j>=1&&j<=2&&(i-1)%2==j-1&&u!=v&&
                meterPin(p,s,a).reaches(meterPin(p,s,b))&&graph[u].insert(v).second&&
                graph[v].insert(u).second,
                "invalid pickup wire");
    }
    int first=int(s.machines.size())+1;
    for(auto [a,b,k]:s.signals)
        require(!graph.contains({a-first,k})&&!graph.contains({b-first,k}),"pickup signal on reserve network");
    auto check=[&](set<Pin> pins){
        vector<Pin> todo{*pins.begin()};
        while(!todo.empty()){
            auto u=todo.back();todo.pop_back();
            auto it=graph.find(u);
            if(it==graph.end())continue;
            if(p.hw.pole(s.assets[u.first].name))require(u.second<=2,"invalid relay pin");
            else require(pins.erase(u)==1,"foreign signal on pickup network");
            todo.insert(todo.end(),it->second.begin(),it->second.end());
            graph.erase(it);
        }
        require(pins.empty(),"disconnected pickup network");
    };
    map<Pin,set<Pin>> sensors;
    for(auto& m:s.meters){
        sensors[{m.share.arrivals,1}].insert({m.credit,1});
        for(int id:m.share.deposits)sensors[{m.share.arrivals,1}].insert({id,1});
        sensors[{m.share.stock,2}].insert({m.gate,2});
        check({{m.credit,3},{m.debit,3},{m.gate,1},{m.gate,3}});
        set<Pin> pickups{{m.gate,4},{m.debit,2}};
        for(int id:m.share.pickups)pickups.insert({id,2});
        check(move(pickups));
    }
    for(auto& [pin,targets]:sensors){targets.insert(pin);check(move(targets));}
    require(graph.empty(),"unused pickup wire");
}

inline void emitFeedMeters(const Problem& p,const FactoryState& s,int first,J& layout){
    if(s.meters.empty())return;
    auto& entities=layout.at("entities");
    const J value={{"type","virtual"},{"name","signal-X"}};
    auto control=[&](int id)->J&{return entities.at(first+id-1)["control_behavior"];};
    for(auto& m:s.meters){
        const auto& q=m.share;
        auto& key=q.key;
        J item={{"type","item"},{"name",key},{"quality",p.itemQuality(key)}};
        if(!ranges::binary_search(q.deposits,q.arrivals))
            control(q.arrivals)={{"circuit_read_hand_contents",true},{"circuit_contents_read_mode",0}};
        control(q.stock)={{"circuit_read_hand_contents",true},{"circuit_contents_read_mode",1}};
        for(int id:q.deposits){
            J pulse={{"circuit_read_hand_contents",true},{"circuit_hand_read_mode",0}};
            if(q.withdrawals&&entities.at(first+id-1).contains("control_behavior")&&
               control(id).value("circuit_enabled",false))continue;
            require(!entities.at(first+id-1).contains("control_behavior")||control(id)==pulse,"deposit already controlled");
            control(id)=move(pulse);
        }
        for(auto [id,factor]:{pair{m.credit,q.part},pair{m.debit,-q.total}})
            control(id)["arithmetic_conditions"]={{"first_signal",item},{"operation","*"},
                {"second_constant",factor},{"output_signal",value}};
        J ids=J::array();
        for(int id:q.pickups){
            ids.push_back(first+id);
            require(!entities.at(first+id-1).contains("control_behavior")||(q.withdrawals&&
                    !control(id).contains("circuit_condition")&&control(id).value("circuit_hand_read_mode",-1)==0),
                    "pickup already controlled");
            // Zero is open. Never set a hand limit or an external rate.
            control(id)={{"circuit_enabled",true},{"circuit_read_hand_contents",true},
                {"circuit_hand_read_mode",0},{"circuit_condition",{
                    {"first_signal",value},{"constant",-1},{"comparator",">"}}}};
        }
        // Clear both stale debt and surplus credit. A blocked product
        // cannot claim an unlimited catch-up burst when it reopens.
        control(m.gate)["decider_conditions"]={
            {"conditions",J::array({
                J{{"first_signal",item},{"comparator","<"},{"constant",q.watermark}},
                J{{"first_signal",value},{"comparator","<"},{"constant",q.ceiling},{"compare_type","and"}}})},
            {"outputs",J::array({J{{"signal",value},{"copy_count_from_input",true}}})}};
        layout["feed_shares"].push_back({{"item",key},{"arrivals",first+q.arrivals},{"stock",first+q.stock},
            {"part",q.part},{"total",q.total},{"watermark",q.watermark},{"ceiling",q.ceiling},{"pickups",move(ids)},
            {"credit",first+m.credit},{"debit",first+m.debit},{"gate",first+m.gate}});
        for(int id:q.deposits)layout["feed_shares"].back()[q.withdrawals?"withdrawals":"deposits"].push_back(first+id);
    }
    for(auto [a,i,b,j]:s.meterWires)layout["feed_wires"].push_back({first+a,i,first+b,j});
}
}
