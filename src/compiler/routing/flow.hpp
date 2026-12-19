#pragma once
#include "search/state.hpp"
#include "routing/lanes.hpp"
#include <deque>
namespace physical {
// Each serial belt is a directed path. Prefix inventory is the exact flow on
// each cut. Interleave sources and sinks before assigning a belt grade.
struct ProductionView {
    const Problem& problem;
    const FactoryState& state;
};
struct Balance {
    int version;
    vector<Shipment> shipments;
    double residual=0,peak=0;
};
// A loader alone can feed both lanes. With an on-belt producer, its
// insertion side must also carry the outstanding upstream material.
bool sharedInlet(const FactoryState& s,const Circuit& c){
    return c.input>0&&!c.fluid&&ranges::any_of(c.tracks,[&](int id){return s.tracks[id].rate()>0;});
}
// Lane identities survive turns and paired underground mouths. A pickup may
// take either side. Past it neither lane can exceed its previous load or
// the remaining combined flow. Only use this envelope on deposits followed
// by withdrawals, never across a mixed belt, side feed or splitter.
void addDeposit(double (&side)[2],const FactoryState& s,const Tap& tap,int dir){
    if(tap.sorted>=0){
        auto& feed=s.assets.at(tap.sorted);
        auto travel=delta[dir],approach=delta[feed.dir];
        int cross=travel.x*approach.y-travel.y*approach.x;
        if(cross>=0)side[0]+=tap.amount;
        if(cross<=0)side[1]+=tap.amount;
        return;
    }
    auto& arm=s.assets.at(tap.arm);
    Point drop=arm.stroke.active()?arm.stroke.bias:delta[arm.dir]*-1;
    Point step=delta[dir];
    int cross=step.x*drop.y-step.y*drop.x;
    // An axial drop can land on either lane. Bound both possible loads,
    // while the combined material balance counts the item only once.
    if(cross<=0)side[0]+=tap.amount;
    if(cross>=0)side[1]+=tap.amount;
}
struct LaneSupply {
    double side[2]{},remaining=0,peak=0;
    bool draining=false;
    double pass(const FactoryState& s,const Tap& u,int dir){
        double before=max(side[0],side[1]);
        if(u.amount>0){
            if(draining)throw Blocked("interleaved lane supply");
            addDeposit(side,s,u,dir);
        }else draining=true;
        remaining+=u.amount;
        if(remaining< -eps)throw Blocked("unsupplied lane");
        for(double& q:side)q=min(q,max(0.,remaining));
        double required=max({before,side[0],side[1]});
        peak=max(peak,required);
        return required;
    }
};
map<Point,double> installedLaneLoads(const Problem& p,const FactoryState& s,const Circuit& c){
    map<Point,const Tap*> ports;
    for(int id:c.tracks)for(auto& u:s.tracks.at(id).taps)
        require(ports.emplace(u.p,&u).second,"duplicate lane tap");
    map<Point,double> loads;
    LaneSupply lane;
    for(int id:c.path){
        auto& a=s.assets.at(id);
        auto it=ports.find(a.p);
        if(it==ports.end())loads[a.p]=max(lane.side[0],lane.side[1]);
        else{
            loads[a.p]=lane.pass(s,*it->second,a.dir);
            ports.erase(it);
        }
    }
    require(ports.empty()&&abs(lane.remaining-c.output)<=eps,"missing lane tap");
    if(lane.peak>p.hw.capacity(c.key,c.tier)+eps)throw Blocked(Conflict::Capacity,"deposit lane capacity",-1,c.key);
    return loads;
}
Balance solve_static(ProductionView v){
    const auto& [p,s]=v;
    Balance result{s.version,{}};
    auto boundary=p.boundary;
    // Relay stock is not external supply or delivery. Carry its producer
    // identities across the storage cut for the independent shipment audit.
    map<string,deque<pair<int,double>>> stock;
    vector<map<string,double>> required(s.machines.size());
    vector<bool> seen(s.tracks.size());
    vector<map<string,double>> returns(s.machines.size());
    for(auto& m:p.modules){
        double total=0;
        for(int i=m.first;i<m.first+m.count;++i){
            double q=s.machines.at(i).load;
            if(!fcc::rates::atMost(q,s.machines[i].capacity(m)))throw Blocked("machine capacity "+m.key);
            total+=q;
            for(auto& pin:m.pins)if(!pin.fluid)required[i][pin.key]+=pin.amount*q;
            for(auto& [k,amount]:m.draw)returns[i][k]=amount*q;
        }
        require(abs(total-m.crafts)<=eps,"module load "+m.key);
    }
    for(const auto& drop:s.deposits){
        auto& key=s.assets.at(drop.chest).net;
        require(drop.amount>0,"invalid delivery to chest");
        if(drop.amount>s.assets.at(drop.arm).armRate(p.hw,true,key)+eps)
            throw Blocked(Conflict::Capacity,"chest inserter capacity",-1,key);
        required.at(drop.machine).at(key)-=drop.amount;
        result.shipments.push_back({key,drop.machine,-1,drop.amount});
        boundary.at(key)+=drop.amount;
    }
    for(const auto& link:s.direct){
        auto& f=link.flow;
        require(f.from!=f.to&&f.rate>0,"invalid direct flow");
        if(f.rate>s.assets.at(link.arm).armRate(p.hw,true)+eps)
            throw Blocked(Conflict::Capacity,"direct inserter capacity",-1,f.key);
        required.at(f.from).at(f.key)-=f.rate;
        required.at(f.to).at(f.key)+=f.rate;
        result.shipments.push_back(f);
    }
    for(auto& c:s.circuits){
        boundary.at(c.key)-=c.input-c.output;
        double cap=p.hw.capacity(c.key,c.tier,(c.input>0&&!sharedInlet(s,c))||c.opposedOutput||c.laneSupply);
        LaneSupply lanes;
        if(c.fluid){
            // A connected pipe is a shared volume. The ordering used by the
            // balance ledger does not define serial cuts as it does on a belt.
            double rate=max(c.input,c.output)/c.mouths();
            if(rate>fluidPortRate+eps)throw Blocked(Conflict::Capacity,"fluid port capacity",-1,c.key);
            result.peak=max(result.peak,rate/fluidPortRate);
            // A tap can serve a series of connected machines. The installed
            // boxes and pipes determine their flows at physical review.
            double net=c.input-c.output;
            for(int id:c.tracks){
                auto& t=s.tracks.at(id);
                require(!seen[id]&&t.key==c.key&&t.dir<0,"invalid fluid header");
                seen[id]=true;
                net+=t.rate();
            }
            result.residual=max(result.residual,abs(net));
            continue;
        }
        double level=0;
        deque<pair<int,double>> sources;
        auto apply=[&](int i,double rate,int group,bool buffered=false){
            level+=rate;
            if(!c.fluid&&level>cap+eps)throw Blocked(Conflict::Capacity,"lane capacity",group,c.key);
            if(c.through&&level>c.input+eps)throw Blocked(Conflict::Capacity,"through belt capacity",group,c.key);
            if(level< -eps)throw Blocked("unsupplied consumer",group,c.key);
            if(!c.fluid)result.peak=max(result.peak,level/cap);
            if(buffered&&rate>0){
                auto& stored=stock[c.key];
                while(rate>1.e-10&&!stored.empty()){
                    auto& [from,remaining]=stored.front();
                    double q=min(rate,remaining);
                    sources.emplace_back(from,q);
                    rate-=q;remaining-=q;
                    if(remaining<1.e-10)stored.pop_front();
                }
                require(rate<=eps,"storage withdrawal exceeds deposits "+c.key);
                return;
            }
            if(rate>0)sources.emplace_back(i,rate);
            while(rate< -1e-10&&!sources.empty()){
                auto& [from,remaining]=sources.front();
                double q=min(-rate,remaining);
                if(buffered)stock[c.key].emplace_back(from,q);
                else result.shipments.push_back({c.key,from,i,q});
                rate+=q;remaining-=q;
                if(remaining<1e-10)sources.pop_front();
            }
        };
        apply(-1,c.input,-1);
        for(int id:c.tracks){
            const auto& t=s.tracks.at(id);
            require(!seen[id]&&t.key==c.key,"duplicate or mismatched track");
            seen[id]=true;
            // A loader supplies two lanes up to the T. After the join this
            // material owns only one lane, at the grade of the shared belt.
            if(t.mate>=0){
                cap=p.hw.capacity(c.key,t.tier);
                if(level>cap+eps)throw Blocked(Conflict::Capacity,"mixed lane capacity",t.group,c.key);
                result.peak=max(result.peak,level/cap);
            }
            if(t.ordered){
                require(!c.fluid&&t.taps.size()==2&&t.taps[0].amount>0&&t.taps[1].amount<0&&
                        t.taps[0].machine==t.taps[1].machine&&
                        t.taps[0].p+delta[t.dir]==t.taps[1].p,"invalid catalyst circuit");
                returns.at(t.taps[0].machine).at(t.key)+=t.taps[1].amount;
            }
            for(auto& tap:t.taps){
                if(c.laneSupply&&lanes.pass(s,tap,t.dir)>p.hw.capacity(c.key,c.tier)+eps)
                    throw Blocked(Conflict::Capacity,"deposit lane capacity",t.group,c.key);
                if(tap.sorted>=0){
                    auto& outlet=s.collection.outlets.at(tap.sorted);
                    require(tap.machine<0&&tap.arm<0&&tap.amount>0&&outlet.key.item==t.key,"invalid sorted supply");
                    double total=0;
                    for(auto [machine,q]:outlet.producers){
                        required.at(machine).at(t.key)-=q;
                        apply(machine,q,t.group);
                        total+=q;
                    }
                    require(abs(total-tap.amount)<=eps,"incomplete collector flow");
                    continue;
                }
                if(!c.fluid){
                    auto& arm=s.assets.at(tap.arm);
                    double armRate=arm.movingRate(p.hw,t.key,t.tier,c.input>0&&t.mate<0&&tap.amount<0);
                    double needed=tap.machine>=0&&s.machines.at(tap.machine).hits>=0?peakRate(p,s,tap):abs(tap.amount);
                    if(needed>armRate+eps)throw Blocked(Conflict::Capacity,"inserter capacity",t.group,t.key);
                }
                if(tap.chest>=0)boundary.at(t.key)-=tap.amount;
                else if(tap.buffer<0){
                    required.at(tap.machine).at(t.key)-=tap.amount;
                    if(!t.ordered&&tap.amount<0&&p.module(tap.machine).draw.contains(t.key))
                        returns.at(tap.machine).at(t.key)+=tap.amount;
                }
                apply(tap.machine,tap.amount,t.group,tap.buffer>=0);
            }
        }
        apply(-1,-c.output,-1);
        result.residual=max(result.residual,abs(level));
    }
    for(auto& [k,items]:stock)for(auto [_,q]:items)result.residual=max(result.residual,abs(q));
    for(auto& r:returns)for(auto& [_,q]:r)result.residual=max(result.residual,abs(q));
    for(auto& r:required)for(auto& [_,q]:r)result.residual=max(result.residual,abs(q));
    for(auto& [_,q]:boundary)result.residual=max(result.residual,abs(q));
    require(result.residual<=eps&&ranges::all_of(seen,[](bool b){return b;}),"material imbalance");
    return result;
}

// A downstream subset can draw more than its mean share, up to installed
// speed or the whole recipe's planned consumption. Count that recipe once.
struct Withdrawals {
    const Problem& p;
    const FactoryState& s;
    map<int,double> planned;
    int row(const Tap& u)const{return u.machine<0?-1:p.owner.at(u.machine);}
    Withdrawals(const Problem& problem,const FactoryState& state,const vector<int>& sinks):p(problem),s(state){
        for(int id:sinks)for(auto& u:s.tracks[id].taps)if(u.amount<0)planned[row(u)]-=u.amount;
    }
    double add(int id,map<int,double>& installed)const{
        double extra=0;
        for(auto& u:s.tracks[id].taps)if(u.amount<0){
            int key=row(u);
            auto& before=installed[key];
            double after=min(planned.at(key),before+peakRate(p,s,u));
            extra+=after-before;before=after;
        }
        return extra;
    }
};
struct SupplyOrder {
    int cost=INT_MAX;
    vector<int> tracks;
};

// For the same bounded station count as the orientation scheduler, a
// visited set fixes the inventory. No relative order of producers or
// consumers is prescribed. Retain the cheapest route to each last stop.
SupplyOrder mixedSupply(const FactoryState& s,const Withdrawals& demand,vector<int> ids,
                        const vector<int>& sinks,double cap,double inlet){
    int sources=(1<<ids.size())-1;
    ids.insert(ids.end(),sinks.begin(),sinks.end());
    int n=int(ids.size()),all=(1<<n)-1;
    vector<double> amount(n),high(n),low(n);
    double residual=inlet;
    for(int i=0;i<n;++i){
        for(auto& tap:s.tracks[ids[i]].taps){
            amount[i]+=tap.amount;
            high[i]=max(high[i],amount[i]);low[i]=min(low[i],amount[i]);
        }
        residual+=amount[i];
    }
    struct Cell {int cost=INT_MAX,previous=-1;};
    vector<Cell> dp((all+1)*n);
    auto at=[&](int used,int i)->Cell&{return dp[used*n+i];};
    for(int used=0;used<all;++used){
        double level=inlet;
        for(int i=0;i<n;++i)if(used&(1<<i))level+=amount[i];
        if(level< -eps||level>cap+eps)continue;
        if((used&sources)==sources){
            map<int,double> installed;
            double remaining=residual;
            for(int i=0;i<n;++i)if(!(used&(1<<i)))remaining+=demand.add(ids[i],installed);
            if(remaining>cap+eps)continue;
        }
        for(int i=0;i<n;++i){
            int bit=1<<i,next=used|bit;
            if(next==used||level+low[i]< -eps||level+high[i]>cap+eps)continue;
            auto& t=s.tracks[ids[i]];
            if(t.mate>=0&&next!=all)continue;
            double after=level+amount[i];
            int penalty=amount[i]<0&&(next&sources)!=sources?int(120./(1.+after)):
                amount[i]>0&&used&&next!=all?int(120./(1.+cap-after)):0;
            auto& dest=at(next,i);
            if(!used)dest.cost=penalty;
            for(int j=0;j<n;++j)if(at(used,j).cost!=INT_MAX){
                int d=at(used,j).cost+distance(s.tracks[ids[j]].end(),t.start())+penalty;
                if(d<dest.cost)dest={d,j};
            }
        }
    }
    SupplyOrder result;
    int last=-1;
    for(int i=0;i<n;++i)if(at(all,i).cost<result.cost){result.cost=at(all,i).cost;last=i;}
    while(last>=0){
        result.tracks.push_back(ids[last]);
        int prev=at(all,last).previous;
        all^=1<<last;last=prev;
    }
    ranges::reverse(result.tracks);
    return result;
}

// On long lines compare bounded orders. Each such DP considers all
// capacity-feasible interleavings of its two sequences.
SupplyOrder orderedSupply(const FactoryState& s,const Withdrawals& demand,
                          const vector<int>& a,const vector<int>& b,double cap,double inlet){
    int n=int(a.size()),m=int(b.size());
    vector<double> supply(n+1),use(m+1);
    supply[0]=inlet;
    auto& t=s.tracks;
    for(int i=0;i<n;i++)supply[i+1]=supply[i]+t[a[i]].rate();
    for(int j=0;j<m;j++)use[j+1]=use[j]-t[b[j]].rate();
    vector<double> suffix(m+1);
    map<int,double> installed;
    for(int j=m-1;j>=0;--j)suffix[j]=suffix[j+1]+demand.add(b[j],installed);
    struct Cell{int cost=100000000,prev=-1;};
    vector<array<Cell,2>> dp((n+1)*(m+1));
    const int stride=m+1;
    auto at=[&](int i,int j,int side)->Cell&{return dp.at(i*stride+j).at(side);};
    at(0,0,0).cost=0;
    for(int i=0;i<=n;++i)for(int j=0;j<=m;++j)for(int side:{0,1}){
        int cost=at(i,j,side).cost;
        if(cost>=100000000)continue;
        for(int k:{0,1}){
            int u=i+(k==0),v=j+(k==1);
            if(u>n||v>m||supply[u]-use[v]< -eps||supply[u]-use[v]>cap+eps)continue;
            // After the final injection an early consumer can starve
            // every remaining station even though the mean fits the lane.
            if(u==n&&supply[n]-use[m]+suffix[v]>cap+eps)continue;
            int d=0;
            if(i+j)d=distance(t[side?b[j-1]:a[i-1]].end(),t[k?b[j]:a[i]].start());
            // Prefer a positive reserve on internal cuts. A nearly empty cut
            // strands consumers when upstream machines overdraw by one batch.
            if(k==1&&u<n)d+=int(120./(1.+supply[u]-use[v]));
            // The dual constraint at an injection is free belt space. A
            // permanently full lane blocks upstream output between swings.
            if(k==0&&i&&v<m)d+=int(120./(1.+cap-supply[u]+use[v]));
            if(cost+d<at(u,v,k).cost)at(u,v,k)={cost+d,side};
        }
    }
    int last=supply.back()>use.back()+eps&&at(n,m,0).cost<at(n,m,1).cost?0:1;
    if(at(n,m,last).prev<0)return {};
    SupplyOrder result;
    result.cost=at(n,m,last).cost;
    for(int side=last;n+m;){
        int prev=at(n,m,side).prev;
        result.tracks.push_back(side?b[--m]:a[--n]);side=prev;
    }
    ranges::reverse(result.tracks);
    return result;
}

vector<int> interleave(const Problem& p,const FactoryState& s,const string& key,vector<int> a,vector<int> b,
                       double cap,double inlet=0){
    double supplied=inlet;
    for(int id:a)supplied+=s.tracks[id].rate();
    if(supplied<=cap+eps){
        a.insert(a.end(),b.begin(),b.end());
        return a;
    }
    Withdrawals demand(p,s,b);
    SupplyOrder best;
    if(a.size()+b.size()<=exactStops)best=mixedSupply(s,demand,a,b,cap,inlet);
    else{
        auto orders=[&](const vector<int>& ids){
            vector<vector<int>> result{ids};
            auto sorted=ids;
            for(int sign:{1,-1}){
                ranges::stable_sort(sorted,{},[&](int i){return sign*abs(s.tracks[i].rate());});
                if(ranges::find(result,sorted)==result.end())result.push_back(sorted);
            }
            return result;
        };
        auto src=orders(a),dst=orders(b);
        for(auto& from:src)for(auto& to:dst){
            auto order=orderedSupply(s,demand,from,to,cap,inlet);
            if(order.cost<best.cost)best=move(order);
        }
    }
    if(!best.tracks.empty())return move(best.tracks);
    const Track* largest=nullptr;
    for(auto& t:s.tracks)if(t.key==key&&t.taps.size()>1&&(!largest||abs(t.rate())>abs(largest->rate())))largest=&t;
    throw Blocked(Conflict::Capacity,"no capacity-feasible supply order",largest?largest->group:-1,key);
}
// Find a balanced boundary made of whole stations. A fractional cut
// requires separate pickups in the mapping, never a cloned track.
vector<int> boundaryCut(const FactoryState& s,const vector<int>& stops,double target){
    auto order=stops;
    auto amount=[&](int id){return abs(s.tracks[id].rate());};
    ranges::stable_sort(order,greater<>(),amount);
    vector<int> take;
    auto match=[&](auto&& self,size_t first,double left)->bool{
        if(left<=eps)return true;
        for(size_t i=first;i<order.size();++i){
            double q=amount(order[i]);
            if(q>left+eps)continue;
            take.push_back(order[i]);
            if(self(self,i+1,left-q))return true;
            take.pop_back();
        }
        return false;
    };
    if(order.size()<=exactStops)match(match,0,target);
    else{
        for(int id:order)if(amount(id)<=target+eps){take.push_back(id);target-=amount(id);}
        if(target>eps)take.clear();
    }
    return take;
}
// The first pass allocates supply. Once the order and orientation of the
// stops are known, project their real access points onto the requested edges.
void boundaryTargets(const Problem& p,FactoryState& s,bool scheduled){
    for(bool input:{false,true}){
        array<vector<Circuit*>,4> edges;
        for(auto& c:s.circuits)if((input?c.input:c.output)>0){
            auto rule=p.entry(c.key);
            c.inward=input?rule.dir:p.outDir(c.key);
            if(input&&!p.centralized&&p.repeatAxis<0&&!p.entries.contains(c.key)){
                auto& header=s.tracks.at(c.tracks.front());
                if(header.entry>=0&&header.mate<0)c.inward=header.entry;
            }
            c.through=input&&rule.through;
            edges[input?c.inward:(c.inward+2)%4].push_back(&c);
        }
        for(int d=0;d<4;++d)if(!edges[d].empty()){
            auto& side=edges[d];
            auto target=[&](Circuit* c){
                auto& t=s.tracks[input?c->tracks.front():c->tracks.back()];
                Point q=!scheduled||c->fluid?t.taps.front().p:input?t.start():t.end();
                return laneAt(q,d);
            };
            ranges::stable_sort(side,{},target);
            int lo=1,end=s.lanes(d)-2;
            if(!input&&!p.surplus.empty()){
                // Keep each material's parallel outlets together, ordered by
                // the median lane of their producers to reduce crossovers.
                auto first=stable_partition(side.begin(),side.end(),[&](auto c){return !p.surplus.contains(c->key);});
                map<string,vector<int>> lanes;
                for(auto it=first;it!=side.end();++it)lanes[(*it)->key].push_back(target(*it));
                stable_sort(first,side.end(),[&](auto a,auto b){
                    auto rank=[&](auto c){
                        auto& l=lanes.at(c->key);
                        return pair{l[l.size()/2],string_view(c->key)};
                    };
                    return rank(a)<rank(b);
                });
                // A horizontal through belt occupies both vertical seams.
                // Use the right end of the free top/bottom edge in that case.
                bool low=d==3&&p.topSurplus;
                if(!low)reverse(first,side.end());
                bool pipe=false;
                for(auto it=first;it!=side.end();++it){
                    auto c=*it;
                    if(pipe&&c->fluid){if(low)++lo;else --end;}
                    if(lo>end)throw Blocked("insufficient surplus space",-1,c->key);
                    c->boundary=s.edge(d,low?lo++:end--);
                    pipe=c->fluid;
                }
                if(first!=side.end()){if(low)++lo;else --end;}
                side.erase(first,side.end());
            }
            int count=int(side.size());
            if(!count)continue;
            int pitch=input&&p.centralized?1:portPitch(end-lo+3,count);
            if(!input&&!p.surplus.empty())pitch=min(pitch,max(1,(end-lo+1)/count));
            int last=lo-1;
            for(int i=0;i<count;i++){
                int hi=end-pitch*(count-i-1);
                if(last+pitch>hi)throw Blocked("insufficient boundary space");
                last=clamp(target(side[i]),last+pitch,hi);
                side[i]->boundary=s.edge(d,last);
            }
        }
    }
}
// Physical layers are guaranteed by each producer, including a chest
// unloading onto a second belt. A direct hand-off never enters this set.
void stackDeposits(const Problem& p,FactoryState& s){
    if(p.hw.beltStacks.empty())return;
    for(auto& t:s.tracks){
        int height=p.hw.layers(t.key);
        if(height==1)continue;
        for(auto& tap:t.taps)if(tap.amount>0){
            if(tap.arm<0)throw Blocked(Conflict::Interface,"stacked deposit requires an inserter",t.group,t.key);
            auto& asset=s.assets.at(tap.arm);
            const auto& old=p.hw.at(asset.name);
            // Primed returns must never wait for the rest of a hand.
            if(t.ordered||p.localFuel.contains(t.key))throw Blocked("stacked return requires full hand",t.group,t.key);
            bool filter=tap.machine>=0&&p.module(tap.machine).filtered.contains(t.key);
            double rate=abs(tap.amount);
            if(asset.stack==height&&p.hw.stacks(old,t.key)&&(!filter||old.filters)&&
               asset.armRate(p.hw,false,t.key)+eps>=rate)continue;
            const Hardware::Arm* best=nullptr;
            for(auto& a:p.hw.arms){
                if(!p.hw.stacks(a,t.key)||(filter&&!a.filters)||
                   (!asset.stroke.active()&&!a.covers(old.reach))||!asset.stroke.legal(a,asset.dir)||
                   asset.stroke.rate(a,height)+eps<rate)continue;
                if(!best||tie(a.weight,a.name)<tie(best->weight,best->name))best=&a;
            }
            if(!best)throw Blocked(Conflict::Capacity,"stack inserter capacity",t.group,t.key);
            // An exact override also allows a four-layer arm to produce
            // two- or three-layer stacks without a partial final drop.
            if(!asset.stroke.active()&&old.reach!=best->reach)
                asset.stroke=Asset::straight(asset.p,{best,old.reach},asset.dir,t.key).stroke;
            asset.name=best->name;
            asset.stack=height;
        }
    }
}
void allocate(const Problem& p,FactoryState& s,int variant){
    stackDeposits(p,s);
    map<string,vector<int>> nets;
    for(int j=0;j<int(s.tracks.size());++j)nets[s.tracks[j].key].push_back(j);
    for(auto& [k,ids]:nets){
        bool fluid=s.tracks[ids.front()].dir<0;
        double boundary=p.boundary.at(k);
        if(boundary<0)boundary=-p.outgoing(k);
        vector<int> src,dst;
        for(int id:ids){
            auto& t=s.tracks[id];
            // A fully returned catalyst never joins a common trunk.
            if(t.ordered&&abs(t.rate())<=eps){
                // The net rate is zero but the entire returned batch crosses
                // a single lane. Never publish the no-such-grade sentinel.
                double rate=t.taps.front().amount;
                int grade=p.hw.tier(k,rate);
                if(grade>p.hw.count()){
                    Blocked blocked(Conflict::Capacity,"catalyst lane capacity",t.group,k);
                    blocked.requiredRate=rate;blocked.availableRate=p.hw.lane(k);
                    throw blocked;
                }
                t.tier=grade;
                s.circuits.push_back({k,false,t.tier,{id},0.,0.,{},{}});
            }else (t.rate()>0?src:dst).push_back(id);
        }
        if(src.empty()&&dst.empty())continue;
        auto order=[&](vector<int>& v){
            int d=boundary>0?p.entry(k).dir:1;
            Point last=s.edge(d,(variant%2!=0)?s.lanes(d):0);
            for(auto i=v.begin();i!=v.end();++i){
                auto cost=[&](int a){return distance(last,s.tracks[a].taps.front().p);};
                iter_swap(i,min_element(i,v.end(),[&](int a,int b){return cost(a)<cost(b);}));
                last=s.tracks[*i].taps.back().p;
            }
        };
        order(src);order(dst);
        auto emit=[&](vector<int> tracks,double input,double output){
            int ceiling=input>0?p.maxTier:p.hw.count();
            bool both=input>0&&ranges::none_of(tracks,[&](int id){
                return s.tracks[id].mate>=0||s.tracks[id].rate()>0;
            });
            double peak=input,total=input;
            for(int i:tracks)for(auto& tap:s.tracks[i].taps){
                total+=tap.amount;peak=max(peak,total);
            }
            int tier=min(ceiling,p.hw.tier(k,peak*1.07,both));
            for(int i:tracks)for(auto& tap:s.tracks[i].taps)if(tap.arm>=0){
                auto& arm=s.assets[tap.arm];
                // Several independent pickups sustain a single fast chest
                // transfer. A tap parallel to a belt end cannot gather as
                // quickly as one across a straight belt.
                if(tap.relay>=0&&abs(tap.amount)>arm.armRate(p.hw,false,k)+eps)tier=ceiling;
                while(tier<ceiling&&abs(tap.amount)>arm.movingRate(p.hw,k,tier,both&&tap.amount<0)+eps)++tier;
            }
            for(int i:tracks)s.tracks[i].tier=tier;
            s.circuits.push_back({k,false,tier,move(tracks),input,output,{},{}});
        };
        auto boundaryBelts=[&](const vector<int>& stations,double cap){
            struct Feed {vector<int> tracks;double rate=0;};
            vector<Feed> feeds;
            for(int id:stations){
                const auto& t=s.tracks[id];double q=abs(t.rate());
                if(q>cap+eps)throw Blocked(Conflict::Capacity,"boundary belt capacity",t.group,k);
                // Local supply follows the station order. In a common strip a
                // later stop can use spare capacity on any earlier feeder.
                size_t next=feeds.size();
                auto fits=[&](const Feed& feed){
                    auto& first=s.tracks[feed.tracks.front()];
                    return !first.separateInlet&&!first.separateOutlet&&feed.rate+q<=cap+eps;
                };
                if(!t.separateInlet&&!t.separateOutlet){
                    if(boundary<0&&p.surplus.contains(k)){
                        for(size_t j=0;j<feeds.size();++j)if(fits(feeds[j])&&
                                (next==feeds.size()||feeds[j].rate>feeds[next].rate))next=j;
                    }else if(next&&fits(feeds.back()))--next;
                }
                if(next==feeds.size())feeds.emplace_back();
                feeds[next].tracks.push_back(id);
                feeds[next].rate+=q;
            }
            for(auto& f:feeds)emit(move(f.tracks),boundary>0?f.rate:0,boundary<0?f.rate:0);
        };
        if(!fluid&&p.retention.contains(k)){
            using Port=retention::Port;
            auto& rule=p.retention.at(k);
            map<Port,vector<int>> groups;
            auto classify=[&](int id){
                auto& t=s.tracks[id];
                if(t.port!=Port::none)return t.port;
                auto& u=t.taps.front();
                if(u.chest>=0)return Port::dispatch;
                const auto& line=p.module(u.machine).key;
                if(u.amount>0)return rule.deficit&&p.loops.at(k).producers.contains(line)?Port::returned:Port::incoming;
                return rule.returned&&!rule.deficit&&p.loops.at(k).withdrawals.contains(line)?Port::recycle:Port::internal;
            };
            for(int id:src)groups[classify(id)].push_back(id);
            for(int id:dst)groups[classify(id)].push_back(id);
            // Emit all deposits before withdrawals. Each side has an
            // independent directed path and capacity, including gross returns.
            auto ports=rule.ports();
            require(groups.size()==ports.size(),"missing inventory connection "+k);
            for(auto [role,q]:ports){
                auto& path=groups.at(role);
                double input=role==Port::incoming?max(0.,boundary):0.;
                double output=role==Port::dispatch?max(0.,-boundary):0.;
                int maxTier=input?p.maxTier:p.hw.count();
                if(role==Port::incoming&&!input&&s.tracks[path.front()].inletGroup>=0){
                    map<int,vector<int>> lanes;
                    for(int id:path)lanes[s.tracks[id].inletGroup].push_back(id);
                    for(auto& [group,stops]:lanes){
                        require(group>=0,"incomplete inventory supply partition");
                        emit(move(stops),0,0);
                    }
                    continue;
                }
                // Keep the same readers and gated arms. Once released, a
                // pure dispatch has the same lane choices as any other sale.
                if(output>p.hw.lane(k)+eps&&abs(q-output)<=eps&&
                   ranges::all_of(path,[&](int id){return s.tracks[id].rate()>0;})){
                    boundaryBelts(path,p.hw.lane(k));
                    continue;
                }
                bool lanes=!input&&!output&&abs(q)>p.hw.capacity(k,1)+eps&&
                    ranges::count_if(path,[&](int id){return s.tracks[id].rate()>0;})>1;
                if(abs(q)>p.hw.capacity(k,maxTier,input>0||lanes)+eps)throw Blocked(Conflict::Capacity,"inventory belt capacity",-1,k);
                int tier=min(maxTier,p.hw.tier(k,abs(q)*(lanes?1.:1.07),input>0||lanes));
                for(int id:path)s.tracks[id].tier=tier;
                s.circuits.push_back({k,false,tier,move(path),input,output,{},{}});
                s.circuits.back().laneSupply=lanes;
            }
            continue;
        }
        if(!fluid&&boundary==0&&dst.size()>1){
            auto full=[&](int id){
                double rate=0;
                for(auto& tap:s.tracks[id].taps){
                    rate+=peakRate(p,s,tap);
                }
                return rate;
            };
            double available=0;
            for(int id:src)available+=full(id);
            // An unregulated consumer can draw its nameplate rate while
            // filling buffers. Put it last if that would drain the whole line.
            stable_partition(dst.begin(),dst.end(),[&](int id){return full(id)<available-eps;});
        }
        if(fluid){
            if(abs(boundary)>fluidPortRate+eps&&(src.empty()||dst.empty())){
                // A boundary consumes one real connection per rated 1200/s.
                // Partition whole headers spatially. Each has a complete
                // balance even without a cross-link to an adjacent header.
                auto& points=src.empty()?dst:src;
                vector<int> group;
                double load=0;
                auto flush=[&]{
                    s.circuits.push_back({k,true,0,move(group),boundary>0?load:0.,boundary<0?load:0.,{},{}});
                    group.clear();load=0;
                };
                for(int id:points){
                    double q=abs(s.tracks[id].rate());
                    if(!group.empty()&&load+q>fluidPortRate+eps)flush();
                    group.push_back(id);load+=q;
                }
                if(!group.empty())flush();
            }else{
                // A shared header has both deposits and withdrawals. Its
                // physical mouths are sized for the net boundary flow.
                src.insert(src.end(),dst.begin(),dst.end());
                s.circuits.push_back({k,true,0,src,max(0.,boundary),max(0.,-boundary),{},{}});
            }
            continue;
        }
        int maxTier=boundary>0?p.maxTier:p.hw.count();
        // The terminal merger delivers just one lane of each ingredient.
        // Size the inlet for that cut as well, before either path is routed.
        bool paired=ranges::any_of(dst,[&](int i){return s.tracks[i].mate>=0;});
        if(paired&&boundary>0&&p.entry(k).through)throw Blocked(Conflict::Interface,"mixed terminal cannot continue",-1,k);
        if(boundary!=0&&!src.empty()&&!dst.empty()&&!paired&&
           ranges::none_of(ids,[&](int id){return s.tracks[id].ordered;})){
            // Only the residual is external. InletPlan marks the physical
            // cuts when the common lane cannot carry it. On a smaller
            // network the other traversal can also try a whole-station cut.
            auto& stops=boundary>0?dst:src;
            vector<int> external;
            if(boundary>0)for(int id:dst)if(s.tracks[id].inletGroup>=0)external.push_back(id);
            if(external.empty()&&((variant&&!p.entry(k).through)||-boundary>p.hw.lane(k)+eps))
                external=boundaryCut(s,stops,abs(boundary));
            if(!external.empty()){
                set<int> marked(external.begin(),external.end());
                erase_if(stops,[&](int id){return marked.contains(id);});
                emit(interleave(p,s,k,src,dst,p.hw.lane(k)),0.,0.);
                src.clear();dst.clear();
                stops=move(external);
            }
        }
        double cap=p.hw.capacity(k,maxTier,boundary>0&&!paired&&src.empty());
        // Alternate traversal proposals may use two independent belts at a
        // lower grade. Split only on complete matched station cuts: neither
        // branch may rely on an imaginary transfer from the other belt.
        if(variant&&boundary==0&&src.size()>1&&dst.size()>1&&
           !p.feeds.contains(k)&&!paired&&ranges::none_of(ids,[&](int id){return s.tracks[id].ordered;})){
            double total=0;
            for(int id:src)total+=s.tracks[id].rate();
            int whole=p.hw.tier(k,total*1.07);
            double a=0,b=0,best=total;
            size_t cutA=0,cutB=0,j=0;
            for(size_t i=1;i<src.size();++i){
                a+=s.tracks[src[i-1]].rate();
                while(j<dst.size()&&b<a-eps)b-=s.tracks[dst[j++]].rate();
                double peak=max(a,total-a);
                if(j<dst.size()&&abs(a-b)<eps&&peak<best&&peak<=cap+eps&&p.hw.tier(k,peak*1.07)<whole){
                    cutA=i;cutB=j;best=peak;
                }
            }
            if(cutA){
                vector<int> left(src.begin(),src.begin()+cutA),right(src.begin()+cutA,src.end());
                left.insert(left.end(),dst.begin(),dst.begin()+cutB);
                right.insert(right.end(),dst.begin()+cutB,dst.end());
                emit(move(left),0,0);emit(move(right),0,0);
                continue;
            }
        }
        if(boundary>0&&!src.empty()){
            if(boundary>cap+eps)throw Blocked(Conflict::Capacity,"shared inlet capacity",-1,k);
            // Reserve the entire continuation on every cut, even where
            // an internal producer replenishes an earlier withdrawal.
            double available=p.entry(k).through?boundary:cap;
            emit(interleave(p,s,k,src,dst,available,boundary),boundary,0);
        }else if(p.centralized&&boundary>cap+eps){
            // The inlet plan was cut at machine withdrawals. Reconstruct
            // its physical branches and derive port rates from their taps.
            if(paired||!src.empty())throw Blocked("invalid balanced inlet",-1,k);
            int n=int(ceil((boundary-eps)/cap));
            vector<vector<int>> groups(n);
            for(int id:dst){
                auto& t=s.tracks[id];
                if(t.inletGroup<0||t.inletGroup>=n)throw Blocked("missing inlet withdrawal",t.group,k);
                groups[t.inletGroup].push_back(id);
            }
            for(auto& group:groups){
                double taken=0;
                for(int id:group)taken-=s.tracks[id].rate();
                require(abs(taken-boundary/n)<eps&&taken<=cap+eps,"unbalanced physical input "+k);
                emit(move(group),taken,0.);
            }
        }else if(boundary<0&&!dst.empty()){
            // A shop can export an intermediate after its local consumers.
            // Every takeoff and the residual outgoing flow share one circuit.
            if(-boundary>cap+eps||paired)throw Blocked(Conflict::Capacity,"shared output capacity",-1,k);
            emit(interleave(p,s,k,src,dst,cap),0,-boundary);
        }else if(boundary!=0)boundaryBelts(boundary>0?dst:src,cap);
        else emit(interleave(p,s,k,src,dst,cap),0,0);
    }
    boundaryTargets(p,s,false);
}
}
