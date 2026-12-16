#pragma once
#include "search/state.hpp"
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
            require(q>=0&&q<=s.machines[i].capacity(m)+eps,"machine capacity "+m.key);
            total+=q;
            for(auto& pin:m.pins)required[i][pin.key]+=pin.amount*q;
            for(auto& [k,amount]:m.draw)returns[i][k]=amount*q;
        }
        require(abs(total-m.crafts)<=eps,"module load "+m.key);
    }
    for(const auto& drop:s.deposits){
        auto& key=s.assets.at(drop.chest).net;
        require(drop.amount>0,"invalid delivery to chest");
        if(drop.amount>s.assets.at(drop.arm).armRate(p.hw)+eps)
            throw Blocked("chest inserter capacity",-1,key);
        required.at(drop.machine).at(key)-=drop.amount;
        result.shipments.push_back({key,drop.machine,-1,drop.amount});
        boundary.at(key)+=drop.amount;
    }
    for(const auto& link:s.direct){
        auto& f=link.flow;
        require(f.from!=f.to&&f.rate>0,"invalid direct flow");
        if(f.rate>s.assets.at(link.arm).armRate(p.hw,true)+eps)
            throw Blocked("direct inserter capacity",-1,f.key);
        required.at(f.from).at(f.key)-=f.rate;
        required.at(f.to).at(f.key)+=f.rate;
        result.shipments.push_back(f);
    }
    for(auto& c:s.circuits){
        boundary.at(c.key)-=c.input-c.output;
        double cap=p.hw.capacity(c.tier,c.input>0||c.opposedOutput);
        if(c.fluid){
            // A connected pipe is a shared volume. The ordering used by the
            // balance ledger does not define serial cuts as it does on a belt.
            double rate=max(c.input,c.output);
            if(rate>fluidPortRate+eps)throw Blocked("fluid port capacity",-1,c.key);
            result.peak=max(result.peak,rate/fluidPortRate);
        }
        double level=0;
        deque<pair<int,double>> sources;
        auto apply=[&](int i,double rate,int group,bool buffered=false){
            level+=rate;
            if(!c.fluid&&level>cap+eps)throw Blocked("lane capacity",group,c.key);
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
                cap=p.hw.capacity(t.tier);
                if(level>cap+eps)throw Blocked("mixed lane capacity",t.group,c.key);
                result.peak=max(result.peak,level/cap);
            }
            if(t.ordered){
                require(!c.fluid&&t.taps.size()==2&&t.taps[0].amount>0&&t.taps[1].amount<0&&
                        t.taps[0].machine==t.taps[1].machine&&
                        t.taps[0].p+delta[t.dir]==t.taps[1].p,"invalid catalyst circuit");
                returns.at(t.taps[0].machine).at(t.key)+=t.taps[1].amount;
            }
            for(auto& tap:t.taps){
                if(!c.fluid){
                    auto& arm=s.assets.at(tap.arm);
                    double armRate=arm.armRate(p.hw,false,t.key);
                    double needed=tap.machine>=0&&s.machines.at(tap.machine).hits>=0?peakRate(p,s,tap):abs(tap.amount);
                    if(needed>armRate+eps)throw Blocked("inserter capacity",t.group,t.key);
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

// Dynamic programming over ordered source and sink prefixes. Each cell has
// two possible last stations. Capacity is independent of order at that cell.
vector<int> interleave(const Problem& p,const FactoryState& s,const string& key,vector<int> a,vector<int> b,double cap){
    int n=int(a.size()),m=int(b.size());
    vector<double> supply(n+1),use(m+1);
    auto& t=s.tracks;
    for(int i=0;i<n;i++)supply[i+1]=supply[i]+t[a[i]].rate();
    for(int j=0;j<m;j++)use[j+1]=use[j]-t[b[j]].rate();
    // Pool production before any withdrawals wherever lane capacity permits.
    // This preserves reachability when the game redistributes machine loads.
    if(supply.back()<=cap+eps){
        a.insert(a.end(),b.begin(),b.end());
        return a;
    }
    // A contract allocates crafts to a whole process, not to each machine.
    // A subset downstream of a supply cut may therefore run faster than
    // its mean share. Bound it by both its installed capacity and the total
    // planned consumption of its process. A full process is counted once.
    vector<double> suffix(m+1);
    map<int,double> planned,installed;
    for(int id:b)for(auto& tap:t[id].taps)if(tap.amount<0)
        planned[tap.machine<0?-1:p.owner.at(tap.machine)]-=tap.amount;
    for(int j=m-1;j>=0;--j){
        suffix[j]=suffix[j+1];
        for(auto& tap:t[b[j]].taps)if(tap.amount<0){
            int row=tap.machine<0?-1:p.owner.at(tap.machine);
            double& after=installed[row];
            double next=min(planned.at(row),after+peakRate(p,s,tap));
            suffix[j]+=next-after;after=next;
        }
    }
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
    if(at(n,m,last).prev<0){
        int largest=-1;
        for(auto& track:t)if(track.key==key&&track.taps.size()>1&&
                (largest<0||abs(track.rate())>abs(t[largest].rate())))
            largest=int(&track-t.data());
        throw Blocked("no capacity-feasible supply order",largest<0?-1:t.at(largest).group,key);
    }
    vector<int> result;
    for(int side=last;n+m;){
        int prev=at(n,m,side).prev;
        result.push_back(side?b[--m]:a[--n]);side=prev;
    }
    ranges::reverse(result);
    return result;
}
// The first pass allocates supply. Once the order and orientation of the
// stops are known, project their real access points onto the requested edges.
void boundaryTargets(const Problem& p,FactoryState& s,bool scheduled){
    for(bool input:{false,true}){
        array<vector<Circuit*>,4> edges;
        for(auto& c:s.circuits)if((input?c.input:c.output)>0){
            auto rule=p.entry(c.key);
            c.inward=input?rule.dir:p.outDir(c.key);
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
void allocate(const Problem& p,FactoryState& s,int variant){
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
                int grade=p.hw.tier(rate);
                if(grade>p.hw.count()){
                    Blocked blocked("catalyst lane capacity",t.group,k);
                    blocked.requiredRate=rate;blocked.availableRate=p.hw.lane();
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
                if(abs(q)>p.hw.capacity(maxTier,input>0)+eps)throw Blocked("inventory belt capacity",-1,k);
                int tier=min(maxTier,p.hw.tier(abs(q)*1.07,input>0));
                for(int id:path)s.tracks[id].tier=tier;
                s.circuits.push_back({k,false,tier,move(path),input,output,{},{}});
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
            if(abs(boundary)>fluidPortRate+eps){
                // A boundary consumes one real connection per rated 1200/s.
                // Partition whole headers spatially. Each has a complete
                // balance even without a cross-link to an adjacent header.
                if(!src.empty()&&!dst.empty())throw Blocked("mixed fluid boundary exceeds port rating",-1,k);
                auto& points=src.empty()?dst:src;
                vector<int> group;
                double load=0;
                auto flush=[&]{
                    s.circuits.push_back({k,true,0,move(group),boundary>0?load:0.,boundary<0?load:0.,{},{}});
                    group.clear();load=0;
                };
                for(int id:points){
                    double q=abs(s.tracks[id].rate());
                    if(q>fluidPortRate+eps)throw Blocked("header exceeds fluid port rating",s.tracks[id].group,k);
                    if(!group.empty()&&load+q>fluidPortRate+eps)flush();
                    group.push_back(id);load+=q;
                }
                if(!group.empty())flush();
            }else{
                src.insert(src.end(),dst.begin(),dst.end());
                s.circuits.push_back({k,true,0,src,max(0.,boundary),max(0.,-boundary),{},{}});
            }
            continue;
        }
        int maxTier=boundary>0?p.maxTier:p.hw.count();
        // The terminal merger delivers just one lane of each ingredient.
        // Size the inlet for that cut as well, before either path is routed.
        bool paired=ranges::any_of(dst,[&](int i){return s.tracks[i].mate>=0;});
        if(paired&&boundary>0&&p.entry(k).through)throw Blocked("mixed terminal cannot continue",-1,k);
        bool both=boundary>0&&!paired;
        double cap=p.hw.capacity(maxTier,both);
        auto emit=[&](vector<int> tracks,double input,double output){
            double peak=input,total=input;
            for(int i:tracks)for(auto& tap:s.tracks[i].taps){
                total+=tap.amount;peak=max(peak,total);
            }
            int tier=min(maxTier,p.hw.tier(peak*1.07,both));
            for(int i:tracks)s.tracks[i].tier=tier;
            s.circuits.push_back({k,false,tier,move(tracks),input,output,{},{}});
        };
        if(p.centralized&&boundary>cap+eps){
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
            if(-boundary>cap+eps||paired)throw Blocked("shared output capacity",-1,k);
            emit(interleave(p,s,k,src,dst,cap),0,-boundary);
        }else if(boundary!=0){
            struct Feed {vector<int> tracks;double rate=0;};
            vector<Feed> feeds;
            for(int id:boundary>0?dst:src){
                const auto& t=s.tracks[id];double q=abs(t.rate());
                if(q>cap+eps)throw Blocked("boundary belt capacity",t.group,k);
                // Local supply follows the station order. In a common strip a
                // later stop can use spare capacity on any earlier feeder.
                size_t next=feeds.size();
                if(boundary<0&&p.surplus.contains(k)){
                    for(size_t j=0;j<feeds.size();++j)if(feeds[j].rate+q<=cap+eps&&
                            (next==feeds.size()||feeds[j].rate>feeds[next].rate))next=j;
                }else if(next&&feeds.back().rate+q<=cap+eps)--next;
                if(next==feeds.size())feeds.emplace_back();
                feeds[next].tracks.push_back(id);
                feeds[next].rate+=q;
            }
            for(auto& f:feeds)emit(move(f.tracks),boundary>0?f.rate:0,boundary<0?f.rate:0);
        }else emit(interleave(p,s,k,src,dst,cap),0,0);
    }
    boundaryTargets(p,s,false);
}
}
