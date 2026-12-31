#pragma once
#include "search/arrangement.hpp"
#include "routing/heat_domain.hpp"

namespace physical::services {

// A local edit refers to the original slots. Never renumber a belt, arm,
// controller or an installed transport reference to make room for a service.
using Posts=vector<pair<int,Point>>;
struct Site {
    const Problem& p;
    const Trial& base;
    const FactoryState& s;
    Board board;
    Posts posts;
    vector<Point> pipes;
    string pipe;
    vector<int> slots;
    vector<PowerGrid::Load> loads;
    vector<bool> clear;
    int fixed=0;
    set<int> pinned;
    size_t freePosts()const{return posts.size()-pinned.size();}

    Site(const Problem& p,const Trial& t):p(p),base(t),s(t.s),board(p,s),clear(s.width,true){
        board.machines(p,s);
        board.protectGaps(p,s);
        for(int i=0;i<int(s.assets.size());++i){
            auto& a=s.assets[i];
            if(p.hw.pole(a.name)){
                posts.emplace_back(i,a.p);
            }else if(p.hw.thermal.contains(a.name)){
                pipes.push_back(a.p);pipe=a.name;
            }else{
                int n=p.hw.side(a.name);
                for(int y=0;y<n;++y)for(int x=0;x<n;++x)board.claim(a.p+Point{x,y},i);
                if(a.branchSide)board.claim(a.other(),i);
                if(p.hw.twoTiles(a.name))board.claim(secondCell(a.p,a.dir),i);
                fixed=i+1;
                continue;
            }
            slots.push_back(i);
        }
        for(auto& [id,q]:posts){
            int uid=int(s.machines.size())+id+1;
            for(auto& w:s.signals)if(w[0]==uid||w[1]==uid)pinned.insert(id);
            for(auto& w:s.meterWires)if(w[0]==id||w[2]==id)pinned.insert(id);
        }
        // Connector clearance at the top edge, as for compactEntry.
        auto avoid=[&](Point q){
            if(q.y==0)for(int x=max(0,q.x-1);x<=min(s.width-1,q.x+1);++x)clear[x]=false;
        };
        for(auto& c:s.circuits){
            if((c.input&&c.inward==2)||(c.output&&c.inward==0))avoid(c.boundary);
            if(c.through&&c.inward==0)avoid(s.outlet(c));
        }
        // Demand is read from the complete installation, including towers.
        PowerGrid::demand(p,s,[&](auto load){loads.push_back(load);});
    }
    const Hardware::Pole& type(int id)const{return *p.hw.pole(s.assets.at(id).name);}
    bool entry(Point q,const Hardware::Pole& pole)const{
        return q.y>=0&&q.y<=entryDepth(s.height,pole)&&q.x>=0&&q.x<=s.width-pole.size&&
               (q==s.anchor||clear[q.x]);
    }
    bool place(Board& b,int id,Point q)const{
        int n=type(id).size;
        if(base.grid.excluded.contains(q)||!b.freeSquare(q,n,s.width,s.height))return false;
        for(int y=0;y<n;++y)for(int x=0;x<n;++x)b.claim(q+Point{x,y},id);
        return true;
    }
    // The root reserves a socket for the external wire. An unsuccessful
    // greedy tree rejects only this proposal, never the original wiring.
    optional<Wires> tree(const Posts& sites)const{
        int n=int(sites.size());
        if(!n||!entry(sites.front().second,type(sites.front().first)))return {};
        vector<int> degree(n);
        degree[0]=1;
        using Edge=tuple<int64_t,int,int>;
        priority_queue<Edge,vector<Edge>,greater<>> edges;
        auto connect=[&](int i){
            auto& a=type(sites[i].first);
            if(degree[i]>=a.connections)return;
            for(int j=1;j<n;++j)if(!degree[j]){
                auto& b=type(sites[j].first);
                auto d=separation2(center2(sites[i].second,a),center2(sites[j].second,b));
                if(copperLength(d,a,b))edges.emplace(d,i,j);
            }
        };
        connect(0);
        Wires wires;
        while(wires.size()+1<sites.size()){
            if(edges.empty())return {};
            auto [d,i,j]=edges.top();edges.pop();
            if(degree[j]||degree[i]>=type(sites[i].first).connections)continue;
            ++degree[i];++degree[j];wires.push_back({i,j});connect(j);
        }
        return wires;
    }
    bool covered(const Posts& sites)const{
        return ranges::all_of(loads,[&](auto& load){
            return ranges::any_of(sites,[&](auto& v){return load.served(v.second,type(v.first));});
        });
    }
    template<class Offer> void reroot(Offer offer)const{
        if(posts.size()<2||ranges::any_of(pinned,[&](int i){return s.assets[i].p==s.anchor;}))return;
        auto remaining=posts;
        erase_if(remaining,[&](auto& v){return v.second==s.anchor;});
        if(!covered(remaining))return;
        // Try an installed successor before proposing a relocated one.
        for(size_t i=0;i<remaining.size();++i){
            swap(remaining.front(),remaining[i]);
            if(tree(remaining)&&offer(remaining))return;
            swap(remaining.front(),remaining[i]);
        }
        int probes=0;
        for(size_t i=0;i<remaining.size();++i){
            auto next=remaining;
            swap(next[0],next[i]);
            auto& [id,q]=next[0];
            if(pinned.contains(id))continue;
            auto& pole=type(id);
            auto old=q;
            // Project onto the admissible inlet strip without moving
            // other sites. The whole footprint is checked at installation.
            for(int offset=0;offset<s.width;++offset)for(int sign:{1,-1}){
                if(!offset&&sign<0)continue;
                q={old.x+offset*sign,min(old.y,entryDepth(s.height,pole))};
                if(!entry(q,pole)||!board.freeSquare(q,pole.size,s.width,s.height))continue;
                if(++probes>64)return;
                if(!covered(next)||!tree(next))continue;
                if(offer(next))return;
            }
        }
    }
    // A dense asset table has to contain every immutable index. This
    // bound says nothing about an alternative routing or a new numbering.
    bool fitsIndices(int end)const{
        return end>=fixed&&(pinned.empty()||*pinned.rbegin()<end);
    }
    // Repack only service IDs. Joint rebuilds may append service assets. A
    // non-service suffix, e.g. a circuit, cannot move to another index.
    optional<Trial> install(const Posts& next,const vector<Point>& heat,bool joint=false)const{
        if(next.empty()||next.size()+heat.size()>size_t(board.n)||(!heat.empty()&&pipe.empty()))return {};
        if(!joint&&(next.size()>posts.size()||heat.size()>pipes.size()))return {};
        bool same=next==posts;
        int end=int(s.assets.size()-slots.size())+int(next.size())+int(heat.size());
        if(!fitsIndices(end)||(same&&posts.back().first>=end))return {};
        // Only a pole actually carrying a wire has a fixed asset index.
        // Rebuild copper independently. Do not duplicate a pinned relay.
        if(!same)for(int id:pinned){
            if(ranges::count_if(next,[&](auto& v){return v.first==id;})!=1||
               ranges::find(next,pair{id,s.assets[id].p})==next.end())return {};
        }
        Board b=board;
        set<int> unique;
        // In a joint rebuild the id names an allowed prototype, not a
        // scarce physical object. Each copy gets a distinct slot and price.
        for(auto [id,q]:next)if((!joint&&!unique.insert(id).second)||!place(b,id,q))return {};
        for(auto q:heat){
            if(!b.freeSquare(q,1,s.width,s.height))return {};
            b.claim(q);
        }
        if(!covered(next))return {};
        auto links=same?optional<Wires>{base.wires}:tree(next);
        if(!links)return {};
        Trial candidate=base;
        auto& t=candidate.s;
        t.assets.resize(end);
        size_t i=0,j=0;
        auto available=slots;
        for(int slot=int(s.assets.size());slot<end;++slot)available.push_back(slot);
        if(!same&&!pinned.empty()){
            // Asset storage can interleave heat and copper. Leave the
            // discarded tail untouched and keep wire endpoints stable.
            for(size_t k=0;k<next.size();++k)if(pinned.contains(next[k].first)){
                auto it=ranges::find(available,next[k].first);
                iter_swap(available.begin()+k,it);
            }
        }
        for(int slot:available){
            if(same&&slot<int(s.assets.size())&&p.hw.pole(s.assets[slot].name)){
                if(slot>=end)return {};
                continue;
            }
            if(slot>=end)break;
            if(!same&&i<next.size()){
                auto [id,q]=next[i++];
                t.assets[slot]=s.assets[id];t.assets[slot].p=q;
            }else{
                if(j>=heat.size())return {};
                t.assets[slot]=Asset{heat[j++],pipe};
            }
        }
        if(j!=heat.size()||(!same&&i!=next.size()))return {};
        if(!same){
            t.anchor=next.front().second;
            for(auto& edge:*links)for(int& id:edge)id=available[id];
            candidate.wires=move(*links);
            auto& g=candidate.grid;
            g.placed.clear();g.relays=0;
            g.removed+=max(0,int(posts.size())-int(next.size()));
            for(auto [id,q]:next){
                g.placed.push_back(q);
                g.relays+=ranges::none_of(loads,[&](auto& l){return l.served(q,type(id));});
            }
        }
        if(p.lightning)for(auto target:strikeTargets(p,t)){
            if(!ranges::any_of(t.assets,[&](auto& a){
                auto it=p.hw.attractors.find(a.name);
                return it!=p.hw.attractors.end()&&protectedBy(target,a.p,it->second);
            }))return {};
        }
        candidate.value=score(p,t);
        return candidate;
    }
    // Remove a neighbourhood and solve its residual cover with up to
    // two replacement poles. Enumerate sites for an uncovered witness;
    // at least one replacement must serve it. Distinct footprints, roots
    // and links still require the complete installation check.
    template<class Offer> void exchange(Offer offer,bool joint=false)const{
        if(posts.empty()||(!joint&&posts.size()<2)||loads.empty())return;
        if(!freePosts())return;
        if(!pinned.empty()){
            // Bound the neighbourhood without freezing the entire grid.
            // Single-witness loads keep their current pole in this move.
            auto required=pinned;
            for(auto& load:loads){
                int sole=-1;
                for(auto [i,q]:posts)if(load.served(q,type(i))){
                    if(sole>=0){sole=-1;break;}
                    sole=i;
                }
                if(sole>=0)required.insert(sole);
            }
            int probes=0;
            for(auto [i,q]:posts)if(q!=s.anchor&&!required.contains(i)){
                auto next=posts;
                erase_if(next,[&](auto& v){return v.first==i;});
                if(offer(next))return;
                if(++probes==2)break;
            }
            if(freePosts()<2&&pipe.empty())return;
        }
        size_t work=0;
        const size_t limit=max(size_t{32},min(size_t{4096},size_t{1048576}/loads.size()));
        auto search=[&](auto&& self,Posts kept,Posts unused,int count)->void{
            if(++work>limit)return;
            auto gap=ranges::find_if(loads,[&](auto& l){
                return ranges::none_of(kept,[&](auto& v){return l.served(v.second,type(v.first));});
            });
            if(gap==loads.end()){
                for(size_t i=0;i<kept.size();++i)if(entry(kept[i].second,type(kept[i].first))){
                    swap(kept[0],kept[i]);
                    if(offer(kept))return;
                    swap(kept[0],kept[i]);
                }
                return;
            }
            if(!count)return;
            set<string> seen;
            for(auto [id,old]:unused){
                auto& pole=type(id);
                if(!seen.insert(pole.name).second)continue;
                auto rest=unused;
                if(!joint)erase_if(rest,[&](auto v){return v.first==id;});
                auto [lo,hi]=gap->sites(pole,s.width-pole.size+1,s.height-pole.size+1);
                for(int y=lo.y;y<hi.y;++y)for(int x=lo.x;x<hi.x;++x){
                    if(++work>limit)return;
                    Point q{x,y};
                    if(!board.freeSquare(q,pole.size,s.width,s.height)||base.grid.excluded.contains(q))continue;
                    kept.emplace_back(id,q);
                    self(self,kept,rest,count-1);
                    kept.pop_back();
                }
            }
        };
        // Without heat there is no corridor to release. The electrical
        // neighbourhood targets redundant sites, not equal-size moves.
        Posts locked,free;
        for(auto v:posts)(pinned.contains(v.first)?locked:free).push_back(v);
        search(search,locked,free,min(2,int(free.size())-int(pipe.empty())));
        // Replacing one coverage site by a pair can free a heat
        // corridor. No new allowance: use only the remaining site probes.
        if(joint&&!pipe.empty())for(auto [id,q]:free){
            if(work>=limit)break;
            auto kept=posts;
            erase_if(kept,[&](auto v){return v.first==id;});
            search(search,move(kept),free,2);
        }
        if(free.size()<=3)return;
        for(auto [id,q]:free){
            if(work>=limit)break;
            auto byDistance=free;
            ranges::stable_sort(byDistance,{},[&](auto& v){return separation2(q,v.second);});
            Posts local(byDistance.begin(),byDistance.begin()+3);
            byDistance.erase(byDistance.begin(),byDistance.begin()+3);
            byDistance.insert(byDistance.end(),locked.begin(),locked.end());
            search(search,move(byDistance),move(local),2);
        }
    }
};

struct Edit {
    Posts poles;
    vector<Point> pipes;
    Posts moved;
    J write()const{
        J row={{"poles",poles},{"pipes",pipes}};
        if(!moved.empty())row["moved"]=moved;
        return row;
    }
};

struct Improvement {
    Edit edit;
    Trial trial;
};

inline optional<Improvement> refit(const Site& site,heating::FacilityWork& work,bool joint=false){
    const bool reuse=fcc::reuseEnabled();
    heating::RegionMemo memo;
    auto& p=site.p;
    auto& base=site.base;
    auto& s=site.s;
    // Without pipes, reroot drops one pole, the global exchange
    // replaces k by at most min(2,k-1), and the local one replaces
    // three by at most two. A new route gets a new Site and its own
    // bound. Never apply this to a heat edit or to transport search.
    if(site.pipe.empty()&&!site.fitsIndices(int(s.assets.size())-1))return {};
    // One Site fixes all non-service assets, load order, thermal spec,
    // and boundaries. If a mod heats any movable facility, moving it may
    // change the load itself. Never key that case by pipe positions alone.
    // Only the rank is shared: asset IDs must be rebuilt by the audit.
    bool stable=reuse&&!site.pipe.empty()&&p.heat&&ranges::none_of(site.slots,[&](int i){
        return p.heat->loads.contains(p.hw.prototype(s.assets[i].name));
    });
    map<vector<Point>,int> ranks;
    auto quality=[&](const FactoryState& state,const vector<Point>& pipes){
        if(site.pipe.empty())return 0;
        ++work.balances;
        Timer timer(&work.balance);
        if(stable)if(auto it=ranks.find(pipes);it!=ranks.end()){
            ++work.balanceHits;
            return it->second;
        }
        auto balance=heating::review(p,state,nullptr,&work.thermal);
        int result=balance.value("converged",true)?int(balance.at("inlets").size()):INT_MAX;
        if(stable)ranks.emplace(pipes,result);
        return result;
    };
    auto install=[&](const Posts& posts,const vector<Point>& pipes){
        ++work.installs;
        Timer timer(&work.install);
        return site.install(posts,pipes,joint);
    };
    int initial=quality(s,site.pipes);
    auto rank=tuple{initial,base.value,site.posts.size()};
    optional<Improvement> best;
    auto consider=[&](const Posts& posts,const vector<Point>& pipes){
        auto candidate=install(posts,pipes);
        if(!candidate)return false;
        auto& value=candidate->value;
        if(!joint&&(value.bodyArea>base.value.bodyArea||value.bill>base.value.bill||
           value.effort.us>base.value.effort.us))return false;
        try{
            int mouths=quality(candidate->s,pipes);
            auto next=tuple{mouths,value,posts.size()};
            if(mouths==INT_MAX||mouths>initial||next>=rank)return true;
            ++work.audits;
            Timer timer(&work.review);
            review(p,candidate->s,candidate->wires);
            best.emplace(Improvement{{posts,pipes,{}},move(*candidate)});
            rank=move(next);
            return true;
        }catch(const Blocked&){return false;}
    };
    int builds=0;
    auto evaluate=[&](const Posts& posts){
        bool retained=posts!=site.posts&&consider(posts,site.pipes);
        if(site.pipe.empty()||builds>=32)return retained;
        Timer timer(&work.domain);
        auto board=site.board;
        for(auto [id,q]:posts)if(!site.place(board,id,q))return false;
        if(posts!=site.posts&&!site.tree(posts))return false;
        ++builds;++work.boards;
        heating::ReachableHeat graph(p,s,board,p.hw.thermal.at(site.pipe).radius);
        if(!graph.possible)return retained;
        graph.select();
        timer.stop();
        auto proposals=graph.rebuild(memo,work,reuse);
        for(auto& pipes:proposals)
            if(!pipes.empty()&&consider(posts,pipes))retained=true;
        return retained;
    };
    evaluate(site.posts);
    site.reroot(evaluate);
    site.exchange(evaluate,joint);
    if(best){
        if(reuse)++work.retained;
        else best->trial=move(install(best->edit.poles,best->edit.pipes).value());
    }
    return best;
}
// A facility is movable only when its *whole* dependent set remains
// served. Positions are searched on the same free space as the grid.
// Keep the startup spanning tree order as a witness of connectivity.
struct Relocation {
    const Site& site;
    int id;
    Board board;
    vector<Point> exclusive;
    bool hub;
    int side;
    Relocation(const Site& site,int id):site(site),id(id),board(site.board){
        auto& s=site.s;
        auto& hw=site.p.hw;
        auto& a=s.assets.at(id);
        hub=ranges::find(s.roboports,id)!=s.roboports.end();
        require(hub||hw.attractors.contains(a.name),"invalid facility id");
        side=hw.side(a.name);
        for(int y=0;y<side;++y)for(int x=0;x<side;++x){
            int cell=board.index(a.p+Point{x,y});
            require(board.surface.at(cell)==id,"unowned facility");
            board.wall[cell]=0;
        }
        auto needs=[&](Point target){
            if(hub)return ranges::none_of(s.roboports,[&](int i){
                return i!=id&&hubCovers(hw,s.assets[i].p,target);
            });
            return ranges::none_of(s.assets,[&](auto& other){
                auto rod=hw.attractors.find(other.name);
                return &other!=&a&&rod!=hw.attractors.end()&&protectedBy(target,other.p,rod->second);
            });
        };
        if(hub){
            if(s.roboports.front()==id)exclusive.push_back(s.assets.at(s.provider).p);
            for(auto& c:s.charges)if(needs(s.assets[c.box].p))exclusive.push_back(s.assets[c.box].p);
        }else for(auto target:strikeTargets(site.p,s))if(needs(target))exclusive.push_back(target);
    }
    bool allowed(Point q)const{
        auto& s=site.s;
        auto& hw=site.p.hw;
        if(!board.freeSquare(q,side,s.width,s.height))return false;
        if(!hub)return ranges::all_of(exclusive,[&](Point t){
            return protectedBy(t,q,hw.attractors.at(s.assets[id].name));
        });
        if(!ranges::all_of(exclusive,[&](Point t){return hubCovers(hw,q,t);}))return false;
        auto at=[&](int i){return i==id?q:s.assets[i].p;};
        for(auto i=s.roboports.begin()+1;i!=s.roboports.end();++i)
            if(none_of(s.roboports.begin(),i,[&](int j){return hubLink(hw,at(j),at(*i));}))return false;
        return true;
    }
};
inline optional<Improvement> improve(const Site& site,heating::FacilityWork& work,bool joint=false){
    auto best=refit(site,work,joint);
    auto& s=site.s;
    auto& p=site.p;
    if((!p.lightning&&s.roboports.empty())||!site.freePosts()||site.posts.size()<2||joint)return best;
    // Seek one move which releases a single supplier. This is an
    // opportunity score only. Rebuild the demand, tree and heat domain
    // with fresh caches, and keep the original independently eligible.
    optional<pair<int,Point>> moveTo;
    int gain=0;
    for(int id=0;id<int(s.assets.size());++id){
        auto& a=s.assets[id];
        if(!p.hw.attractors.contains(a.name)&&ranges::find(s.roboports,id)==s.roboports.end())continue;
        Relocation domain(site,id);
        auto suppliers=[&](Point q){
            return int(ranges::count_if(site.posts,[&](auto& post){
                return covers(q,post.second,site.type(post.first),domain.side);
            }));
        };
        int prior=suppliers(a.p);
        // Only inspect the union of the existing supply squares.
        for(auto [pole,pos]:site.posts){
            auto& type=site.type(pole);
            int radius=int(ceil(min(double(type.radius),double(max(s.width,s.height)))))+type.size+domain.side;
            for(int y=max(0,pos.y-radius);y<=min(s.height-domain.side,pos.y+radius);++y)
            for(int x=max(0,pos.x-radius);x<=min(s.width-domain.side,pos.x+radius);++x){
                Point q{x,y};
                if(!domain.board.freeSquare(q,domain.side,s.width,s.height))continue;
                int extra=suppliers(q)-prior;
                if(extra<=gain||!domain.allowed(q))continue;
                if(ranges::any_of(site.pipes,[&](Point r){return r.x>=x&&r.x<x+domain.side&&r.y>=y&&r.y<y+domain.side;}))continue;
                if(ranges::any_of(site.posts,[&](auto& post){
                    int n=site.type(post.first).size;
                    Point r=post.second;
                    return r.x+n>x&&r.x<x+domain.side&&r.y+n>y&&r.y<y+domain.side;
                }))continue;
                gain=extra;moveTo=pair{id,q};
            }
        }
    }
    if(moveTo){
        auto moved=site.base;
        moved.s.assets[moveTo->first].p=moveTo->second;
        try{
            Site fresh(p,moved);
            auto candidate=refit(fresh,work);
            if(candidate){
                candidate->edit.moved.push_back(*moveTo);
                auto rank=[&](const Improvement& a){
                    size_t inlets=site.pipe.empty()?0:heating::review(p,a.trial.s).at("inlets").size();
                    return tuple{inlets,a.trial.value,a.edit.poles.size()};
                };
                if(!best||rank(*candidate)<rank(*best))best=move(candidate);
            }
        }catch(const Blocked&){ /* Only this proposed move is obstructed. */ }
    }
    return best;
}
inline void replay(const Problem& p,Trial& trial,const J& edit,bool joint=false){
    Site site(p,trial);
    auto& posts=edit.at("poles");auto& pipes=edit.at("pipes");
    require(posts.is_array()&&posts.size()<=(joint?size_t(site.board.n):site.posts.size())&&
            pipes.is_array()&&pipes.size()<=(joint?size_t(site.board.n):site.pipes.size()),"invalid service counts");
    Edit patch;
    auto point=[&](const J& a){
        require(a.is_array()&&a.size()==2&&a[0].is_number_integer()&&a[1].is_number_integer()&&
                a[0]>=0&&a[0]<site.s.width&&a[1]>=0&&a[1]<site.s.height,"invalid service point");
        return Point{a[0],a[1]};
    };
    for(auto& row:posts){
        require(row.is_array()&&row.size()==2&&row[0].is_number_integer(),"invalid service post");
        int id=row[0];
        require(ranges::any_of(site.posts,[&](auto& v){return v.first==id;}),"unknown service post");
        patch.poles.emplace_back(id,point(row[1]));
    }
    for(auto& q:pipes)patch.pipes.push_back(point(q));
    if(edit.contains("moved")){
        auto& moves=edit.at("moved");
        require(moves.is_array()&&moves.size()==1&&moves[0].size()==2&&moves[0][0].is_number_integer(),"invalid facility move");
        int id=moves[0][0];
        auto q=point(moves[0][1]);
        require(Relocation(site,id).allowed(q),"invalid facility coverage");
        patch.moved.emplace_back(id,q);
        trial.s.assets.at(id).p=q;
    }
    require(patch.write()==edit,"noncanonical service edit");
    auto result=patch.moved.empty()?site.install(patch.poles,patch.pipes,joint):Site(p,trial).install(patch.poles,patch.pipes,joint);
    require(bool(result),"invalid service edit");
    if(!site.pipe.empty())require(heating::review(p,result->s).value("converged",true),"unresolved heat edit");
    trial=move(*result);
}
} // namespace physical::services
