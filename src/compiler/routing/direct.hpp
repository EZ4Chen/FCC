#pragma once
#include "search/state.hpp"
#include "placement/handoffs.hpp"

namespace physical {
// Intersect the two machine footprints translated by a legal pickup/drop
// vector. A point in the intersection is a possible inserter base. Store
// relative coordinates so copies of the same station reuse the search.
struct DirectSites {
    struct Option {
        Asset asset;
        tuple<int,int,double> price;
        double capacity;
        auto rank()const{
            auto& s=asset.stroke;
            int reach=abs(s.from.x)+abs(s.from.y)+abs(s.to.x)+abs(s.to.y);
            return tuple{price,asset.stack,asset.stack?capacity:-capacity,s.active(),s.bias!=Point{},reach,asset.p,asset.name};
        }
    };
    const Problem& p;
    using Key=tuple<Point,Point,Point,double,int,bool,bool>;
    using Cache=map<Key,vector<Option>>;
    // An island tests many partitions of the same immutable hardware.
    // Replay and single-row construction use a private table.
    Cache* shared=nullptr;
    mutable Cache local;
    map<int,int> turns;
    int turn(int id)const{return turns.contains(id)?turns.at(id):0;}
    Point shape(int id)const{return p.module(id).extent(turn(id));}
    const vector<Option>& options(Point a,Point b,Point d,const Shipment& f,bool sharing=false)const{
        double need=f.rate;
        int cap=p.hw.stackCap(f.key);
        bool selective=p.module(f.from).filtered.contains(f.key);
        auto [it,fresh]=(shared?*shared:local).try_emplace({a,b,d,need,cap,sharing,selective});
        if(!fresh)return it->second;
        auto& result=it->second;
        // The nearest pair of footprint cells must be within a measured
        // pickup-to-drop displacement on each axis.
        auto limit=p.moves.span;
        if(d.x>=a.x+limit.x||d.x<=-b.x-limit.x||d.y>=a.y+limit.y||d.y<=-b.y-limit.y)return result;
        map<Point,Option> best;
        for(auto& move:p.moves.options){
            if(move.rate+eps<need||(selective&&!move.arm->filters))continue;
            // A free-running receiver with spare capacity can drain every
            // output before a competing arm moves. Limit that edge's burst
            // first, then prefer the least excess capacity at the same cost.
            int hand=0;
            double frequency=move.rate/move.arm->hand;
            int maximum=min(cap,move.arm->hand);
            double rate=maximum*frequency;
            if(rate+eps<need)continue;
            if(sharing){
                hand=max(1,int(ceil((need-eps)/frequency)));
                if(hand>min(255,maximum))continue;
                rate=hand*frequency;
            }
            auto start=move.from*-1,end=d-move.to;
            int right=min(start.x+a.x,end.x+b.x),bottom=min(start.y+a.y,end.y+b.y);
            for(int x=max(start.x,end.x);x<right;++x)for(int y=max(start.y,end.y);y<bottom;++y){
                Point base{x,y};
                if((x>=0&&y>=0&&x<a.x&&y<a.y)||(x>=d.x&&y>=d.y&&x<d.x+b.x&&y<d.y+b.y))continue;
                auto old=best.find(base);
                if(need>0&&old!=best.end()&&old->second.price<move.arm->cost())continue;
                Option v{{base,move.arm->name,move.dir,0,{},hand},move.arm->cost(),rate};
                v.asset.stroke=move.stroke;
                // A zero request asks for the capacity envelope on each
                // distinct base. Price the actual load only after splitting.
                if(old==best.end()||(!need&&rate!=old->second.capacity?
                   rate>old->second.capacity:v.rank()<old->second.rank()))best[base]=std::move(v);
            }
        }
        for(auto& [_,v]:best)result.push_back(move(v));
        ranges::sort(result,{},&Option::rank);
        return result;
    }
    const Asset* at(const Shipment& f,Point from,Point to,Point base)const{
        auto& list=options(shape(f.from),shape(f.to),to-from,f);
        for(auto& v:list)if(v.asset.p+from==base)return &v.asset;
        return nullptr;
    }
    optional<vector<Shipment>> project(const HandComponent& group,const map<int,Point>& placed,
                                       const HandPorts& ports={},SiteDomain* sites=nullptr)const{
        // Ignore unresolved neighbours and competing claims on a base
        // until matching. Failure of this relaxation proves a cut only
        // for the selected contacts and these relative coordinates.
        return group.project([&](const Shipment& f){
            if(!placed.contains(f.from)||!placed.contains(f.to))return numeric_limits<double>::infinity();
            auto origin=placed.at(f.from),d=placed.at(f.to)-origin;
            auto free=f;free.rate=0;
            double maximum=0;
            vector<double> caps;
            bool choose=sites&&ports.contains(f.key)&&
                (ports.at(f.key).at({f.from,true}).belt||ports.at(f.key).at({f.to,false}).belt);
            for(auto& v:options(shape(f.from),shape(f.to),d,free)){
                auto q=origin+v.asset.p;
                if(ranges::any_of(placed,[&](auto& item){
                    auto relative=q-item.second;
                    auto side=shape(item.first);
                    return min(relative.x,relative.y)>=0&&relative.x<side.x&&relative.y<side.y;
                }))continue;
                maximum+=v.capacity;
                if(choose)caps.push_back(v.capacity);
            }
            if(choose&&!caps.empty()){
                // Select a physical capacity envelope. No percentage grid:
                // the joint flow determines the load between breakpoints.
                ranges::sort(caps,greater{});
                int last=1;
                double sum=caps.front();
                while(last<int(caps.size())&&sum+eps<f.rate)sum+=caps[last++];
                if(last>1&&sum+eps>=f.rate)--last;
                int n=last-sites->choose({"parallel:"+f.key,f.from,f.to},last);
                maximum=accumulate(caps.begin(),caps.begin()+n,0.);
            }
            return maximum;
        },ports);
    }
    // Choose the capacity profile of k distinct bases, not their locations.
    // With k fixed, the i-th largest capacity of any feasible k-subset
    // occurs between the previous selection and n-k+i. Equal values are
    // interchangeable here only. The matching still sees every free tile.
    static vector<double> profile(const Shipment& f,vector<double> caps,SiteDomain* sites){
        ranges::sort(caps,greater{});
        int n=int(caps.size()),k=0;
        double sum=0;
        while(k<n&&(!k||sum+eps<f.rate))sum+=caps[k++];
        if(!k||sum+eps<f.rate)return {};
        if(sites)k+=sites->choose({"hands",f.from,f.to},n-k+1);
        if(!sites||k==1||k==n||caps.front()==caps.back()){caps.resize(k);return caps;}
        vector<double> prefix(n+1);
        partial_sum(caps.begin(),caps.end(),prefix.begin()+1);
        sum=0;
        for(int i=0,start=0;i<k;++i){
            vector<int> choices;
            for(int j=start;j<=n-k+i;++j){
                // Even the fastest remaining bases must cover the deficit.
                if(sum+prefix[j+k-i]-prefix[j]+eps<f.rate)break;
                if(j==start||caps[j]!=caps[j-1])choices.push_back(j);
            }
            if(choices.empty())return {};
            int rank=sites->choose({"capacity:"+to_string(i),f.from,f.to},int(choices.size()));
            start=choices[rank]+1;
            caps[i]=caps[start-1];
            sum+=caps[i];
        }
        caps.resize(k);
        return caps;
    }
    // A full matching is required. Taking each arm's best position greedily
    // could consume the only reachable site of another edge.
    template<class Bank>
    bool install(Bank& b,const vector<Shipment>& flows,SiteDomain* sites=nullptr,bool resize=false,
                 const set<pair<int,string>>& beltPins={})const{
        set<Point> blocked;
        map<int,Point> origin;
        set<int> spare;
        map<pair<int,string>,int> incoming,outgoing;
        for(auto& f:flows){++outgoing[{f.from,f.key}];++incoming[{f.to,f.key}];}
        for(auto& [id,m]:b.devices){
            origin[id]=m.origin;
            if(m.load+eps<m.capacity(p.module(id)))spare.insert(id);
            auto z=p.module(id).extent(m.turn);
            for(int x=0;x<z.x;++x)for(int y=0;y<z.y;++y)blocked.insert(m.origin+Point{x,y});
            for(auto& pin:p.module(id).pins)if(pin.fluid)
                blocked.insert(m.origin+p.module(id).face(pin.slot,m.turn,m.mirrored));
        }
        for(auto& a:b.assets)blocked.insert(a.p);
        for(auto& t:b.tracks){
            if(t.dir<0)return false;
            for(auto& u:t.taps){
                blocked.insert(u.p);
                ++(u.amount>0?outgoing:incoming)[{u.machine,t.key}];
            }
            auto start=t.taps.front().p,end=t.taps.back().p;
            for(int i=1;i<distance(start,end);++i)blocked.insert(start+delta[t.dir]*i);
        }
        vector<vector<Asset>> choices;
        vector<Shipment> jobs;
        vector<int> indices;
        vector<int> order;
        for(auto& f:flows){
            auto a=origin.at(f.from),d=origin.at(f.to)-a;
            bool sharing=((outgoing[{f.from,f.key}]>1||beltPins.contains({f.from,f.key}))&&spare.contains(f.to))||
                         ((incoming[{f.to,f.key}]>1||beltPins.contains({f.to,f.key}))&&spare.contains(f.from));
            auto available=[&](const Option& v){
                Point q=v.asset.p+a;
                return !blocked.contains(q)&&(resize||(q.x>=0&&q.y>=0&&q.x<b.size.x&&q.y<b.size.y));
            };
            auto w=shape(f.from),h=shape(f.to);
            vector<double> capacities;
            // A logical edge may take several physical bases. Count each
            // base once even when several strokes or qualities can reach it.
            if(resize||!ranges::any_of(options(w,h,d,f,sharing),available)){
                auto free=f;free.rate=0;
                for(auto& v:options(w,h,d,free))if(available(v))capacities.push_back(v.capacity);
                capacities=profile(f,move(capacities),resize?sites:nullptr);
                if(capacities.empty())return false;
            }else capacities.push_back(f.rate);
            // Water fill from the smallest hand. Equal shares alone would
            // reject a legal combination of slow and fast strokes.
            double left=f.rate;
            int index=0;
            while(!capacities.empty()){
                auto job=f;
                job.rate=capacities.size()==1?left:min(left/capacities.size(),capacities.back());
                capacities.pop_back();left-=job.rate;
                order.push_back(int(jobs.size()));
                indices.push_back(index++);
                jobs.push_back(job);
                auto& list=choices.emplace_back();
                for(auto& v:options(w,h,d,job,sharing))if(available(v)){
                    auto& arm=list.emplace_back(v.asset);
                    arm.p=arm.p+a;arm.net=f.key;
                }
                if(list.empty())return false;
            }
        }
        ranges::stable_sort(order,{},[&](int i){return choices[i].size();});
        map<Point,int> owner;
        vector<int> selected(jobs.size(),-1);
        vector<bool> fixed(jobs.size());
        auto assign=[&](auto&& self,int edge,set<Point>& visited)->bool{
            if(fixed[edge])return false;
            for(int i=0;i<int(choices[edge].size());++i){
                Point q=choices[edge][i].p;
                if(!visited.insert(q).second)continue;
                auto it=owner.find(q);
                if(it==owner.end()||self(self,it->second,visited)){
                    owner[q]=edge;selected[edge]=i;
                    return true;
                }
            }
            return false;
        };
        for(int i:order){
            set<Point> visited;
            if(!assign(assign,i,visited))return false;
        }
        if(sites){
            // Rank zero is the augmenting-path match. Pin requested bases,
            // then rematch all unpinned arms, allowing joint displacements.
            for(int i:order){
                auto& f=jobs[i];
                auto kind=indices[i]?"arm:"+to_string(indices[i]):"arm";
                int rank=sites->choose({kind,f.from,f.to},int(choices[i].size()));
                if(!rank)continue;
                selected[i]=rank<=selected[i]?rank-1:rank;
                fixed[i]=true;
            }
            if(ranges::any_of(fixed,[](bool v){return v;})){
                owner.clear();
                for(int i:order)if(fixed[i]&&!owner.emplace(choices[i][selected[i]].p,i).second)return false;
                for(int i:order)if(!fixed[i]){
                    set<Point> visited;
                    if(!assign(assign,i,visited))return false;
                }
            }
        }
        for(int i=0;i<int(jobs.size());++i){
            b.direct.push_back({jobs[i],int(b.assets.size())});
            b.assets.push_back(move(choices[i][selected[i]]));
        }
        return true;
    }

    // Embed a connected contact graph. Each new vertex is bounded by the
    // measured pickup/drop displacements of all its placed neighbours.
    // Site ranks are conditional on earlier vertices, so a failed partial
    // embedding can expose a different position for any earlier vertex.
    map<int,Point> embed(const HandComponent& group,SiteDomain& sites,const HandPorts& ports={})const{
        map<int,Point> placed{{group.devices.front(),{}}};
        using Links=vector<const Shipment*>;
        map<int,Links> incident;
        for(auto& f:group.flows){
            incident[f.from].push_back(&f);incident[f.to].push_back(&f);
        }
        auto partner=[](const Shipment& f,int id){return f.from==id?f.to:f.from;};
        auto anchors=[&](int id){
            Links links;
            for(auto* f:incident.at(id))if(placed.contains(partner(*f,id)))links.push_back(f);
            return links;
        };
        // Intersect the relative domains of every already anchored arc.
        // Bounds are necessary only. Test measured strokes and the actual
        // free footprint before accepting any support for a cycle.
        auto domain=[&](int id,const Links& links){
            auto z=shape(id);
            auto other=[&](const Shipment& f){return partner(f,id);};
            Point lo{INT_MIN,INT_MIN},hi{INT_MAX,INT_MAX};
            for(auto* edge:links){
                int n=other(*edge);
                auto a=shape(n);
                auto q=placed.at(n),span=p.moves.span;
                lo={max(lo.x,q.x-z.x+1-span.x),max(lo.y,q.y-z.y+1-span.y)};
                hi={min(hi.x,q.x+a.x-1+span.x),min(hi.y,q.y+a.y-1+span.y)};
            }
            int neighbor=other(*links.front());
            auto a=shape(neighbor);
            vector<pair<tuple<int,int,int>,Point>> positions;
            for(int x=lo.x;x<=hi.x;++x)for(int y=lo.y;y<=hi.y;++y){
                if(ranges::any_of(placed,[&](auto& old){
                    auto q=old.second,side=shape(old.first);
                    return x<q.x+side.x&&x+z.x>q.x&&y<q.y+side.y&&y+z.y>q.y;
                }))continue;
                Point d=(Point{x,y}-placed.at(neighbor))*2+z-a;
                int near=min(abs(d.x),abs(d.y)),far=max(abs(d.x),abs(d.y));
                // Prefer a free tile between aligned faces. Staggered and
                // diagonal contacts remain in the same domain.
                int span=abs(d.x)>=abs(d.y)?z.x+a.x:z.y+a.y;
                positions.emplace_back(tuple{abs(far-(span+2))+near,near,d.y==0?0:1},Point{x,y});
            }
            ranges::sort(positions);
            return positions;
        };
        while(placed.size()<group.devices.size()){
            int id=-1;
            Links links;
            for(int v:group.devices)if(!placed.contains(v)){
                auto fixed=anchors(v);
                if(fixed.size()>links.size()){links=move(fixed);id=v;}
            }
            require(id>=0,"disconnected direct component");
            int neighbor=partner(*links.front(),id);
            auto positions=domain(id,links);
            auto viable=[&](const auto& candidate){
                placed.emplace(id,candidate.second);
                if(!project(group,placed,ports)){
                    placed.erase(id);
                    return false;
                }
                // A vertex that just acquired another anchor must retain
                // at least one simultaneous support. Losing that support
                // rules out this value only, never its incident topology.
                bool possible=ranges::all_of(incident.at(id),[&](const Shipment* f){
                    int v=partner(*f,id);
                    if(placed.contains(v))return true;
                    auto fixed=anchors(v);
                    if(fixed.size()<2)return true;
                    return ranges::any_of(domain(v,fixed),[&](const auto& pt){
                        placed.emplace(v,pt.second);
                        bool ok=project(group,placed,ports).has_value();
                        placed.erase(v);
                        return ok;
                    });
                });
                placed.erase(id);
                return possible;
            };
            auto primary=ranges::find_if(positions,viable);
            if(primary==positions.end())throw Blocked(Conflict::Interface,"no direct contact",-1,links.front()->key);
            positions.erase(positions.begin(),primary);
            int rank=sites.choose({"contact",id,neighbor},int(positions.size()));
            if(rank&&!viable(positions[rank]))
                throw Blocked(Conflict::Interface,"unsupported relative position",-1,links.front()->key);
            placed[id]=positions[rank].second;
        }
        return placed;
    }
};
}
