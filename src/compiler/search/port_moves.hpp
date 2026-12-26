#pragma once
#include "search/arrangement.hpp"
#include "search/joint_choices.hpp"
#include "search/shared_segment.hpp"

namespace physical {
// The decision describes a neighbourhood of the physical stations. Its
// parent needs only a mapping and poses, not a feasible serial traversal.
struct PortMove {
    enum Mode { Sections, Parallel, Paired, Ordered, Shared } mode;
    string key,other;
    unsigned rank=0;

    static vector<PortMove> offers(const Mapping& m,unsigned rank,vector<string>* stations=nullptr){
        auto& p=m.p;
        if(p.hw.splitters.empty())return {};
        struct Margin {int deposits=0,draws=0;double rate=0;bool fixed=false;};
        map<string,Margin> margins;
        for(auto& bank:m.banks)for(auto& t:bank.tracks){
            if(t.dir<0||!p.boundary.contains(t.key)||p.boundary.at(t.key)!=0||
               p.retention.contains(t.key)||p.perish.contains(t.key))continue;
            auto& a=margins[t.key];
            a.fixed|=t.ordered||t.intakeOrder||t.mate>=0||t.separateInlet||t.separateOutlet||
                     t.port!=retention::Port::none;
            double q=t.rate();
            if(q>0){++a.deposits;a.rate+=q;}
            if(q<0)++a.draws;
        }
        vector<PortMove> moves;
        vector<string> eligible;
        for(auto& [key,a]:margins)if(a.deposits&&a.draws&&!a.fixed){
            // Start a single-root forest at its entrance. When several
            // sources exist, a cut can instead include local injections.
            if(a.deposits==1&&a.draws>1)moves.push_back({Ordered,key,{},rank});
            if(a.deposits+a.draws>2)moves.push_back({Sections,key,{},rank});
            if(a.rate>p.hw.capacity(key,1)||a.deposits+a.draws>2)
                moves.push_back({Parallel,key,{},rank});
            if(a.deposits>1&&a.draws>1)moves.push_back({Ordered,key,{},rank});
            eligible.push_back(key);
        }
        // One cyclic pairing round, not the Cartesian product of all
        // material sites. Each distance becomes available on later poses.
        auto n=eligible.size();
        if(n>1){
            size_t gap=rank%(n/2)+1;
            for(size_t i=0;i<(2*gap==n?n/2:n);++i)
                moves.push_back({Paired,eligible[i],eligible[(i+gap)%n],rank});
        }
        for(auto& [key,a]:margins)if(!a.fixed&&a.deposits>1&&a.draws>1)
            moves.push_back({Shared,key,{},rank});
        if(stations)*stations=std::move(eligible);
        return moves;
    }
};

// A co-located set of hypotheses, owned by one complete mapped parent.
// The ordinary no-device proposal stays with the parent. Each additional
// choice uses one or two as-yet-unclaimed materials. Pair indices are
// decoded lazily rather than storing a dense table of material pairs.
struct PortSpace {
    struct Work {
        long long parents=0,options=0,proposed=0,started=0,installed=0,reviewed=0;
        long long combined=0,moved=0,generation=0,routing=0,prefixes=0,resumed=0;
    };
    vector<string> keys;
    vector<vector<PortMove>> single;
    unsigned seed=0;
    size_t width;
    size_t count=0;
    JointChoices pending;
    struct Proposal {
        JointChoices::Trial visit;
        vector<PortMove> moves;
        uint64_t prepared=0;
        size_t waiting=0;
    };
    optional<Proposal> ready;
    uint64_t spent=0;
    size_t rangesLeft()const{
        size_t n=0;
        for(auto& f:pending.families)n+=f.ranges.size();
        return n;
    }
    void prepare(Work& work){
        if(!count||pending.done())return;
        if(pending.first){++work.parents;work.options+=count;}
        auto& next=ready.emplace();
        next.visit=pending.take();
        next.moves=select(next.visit);
        // A waiting proposal already owns all the siblings of its
        // structural prefix, even before its first physical attempt.
        next.prepared=next.visit.work;
        next.waiting=rangesLeft()+next.visit.opened.size();
        ++work.proposed;
        work.generation+=next.prepared;
        work.prefixes+=next.waiting;
    }
    void complete(Work& work,uint64_t routing){
        work.prefixes-=ready->waiting;
        spent+=1+ready->visit.work+routing;
        work.generation+=ready->visit.work-ready->prepared;
        work.routing+=routing;
        pending.release(std::move(ready->visit),routing);
        ready.reset();
        prepare(work);
    }
    void restart(Work& work){
        pending={};spent=0;ready.reset();
        prepare(work);
    }
    PortSpace(const Mapping& m,unsigned rank,size_t samples):seed(rank),width(samples){
        auto options=PortMove::offers(m,rank,&keys);
        if(keys.empty())return;
        map<string,size_t> index;
        for(size_t i=0;i<keys.size();++i)index[keys[i]]=i;
        single.resize(keys.size());
        count=keys.size()*(keys.size()-1)/2;
        for(auto& move:options)if(move.mode!=PortMove::Paired){
            single.at(index.at(move.key)).push_back(std::move(move));++count;
        }
    }
    vector<PortMove> select(JointChoices::Trial& visit)const{
        vector<PortMove> picked;
        if(!count)return picked;
        auto first=visit.choose(JointChoices::Structure,keys.size()-int(single.back().empty()));
        vector<bool> used(keys.size());
        size_t free=keys.size()-first;
        for(size_t i=first;i<keys.size();++i)if(!used[i]){
            --free;
            size_t solos=single[i].size(),pass=i!=first;
            size_t k=visit.choose(JointChoices::Structure,pass+solos+free);
            if(k<pass)continue;
            k-=pass;
            if(k<solos){picked.push_back(single[i][k]);continue;}
            k=(k-solos+seed)%free;
            size_t j=i+1;
            for(;j<keys.size();++j)if(!used[j]){
                if(!k)break;
                --k;
            }
            used[j]=true;--free;
            picked.push_back({PortMove::Paired,keys[i],keys[j],seed});
        }
        return picked;
    }
};

class PortSketch {
    using Row=vector<int>;
    using Panel=vector<Row>;
    using Device=PortPlan::Device;
    using Link=PortPlan::Link;
    const Problem& p;
    FactoryState& s;
    const PortMove& choice;
    JointChoices::Trial* trial;
    // Rank zero keeps the old proposal. Each decision now has its own
    // digit, so orientation, partition and socket exchanges can co-vary.
    size_t select(JointChoices::Axis kind,size_t count,size_t preferred=0)const{
        size_t value=trial?trial->choose(kind,count):0;
        return !value?preferred:value<=preferred?value-1:value;
    }
    PortPlan plan;
    int dir=0;
    Point point(int id)const{
        if(id<0)return plan.devices.at(~id).p;
        auto& taps=s.tracks.at(id).taps;
        auto sum=taps.front().p+taps.back().p;
        return {sum.x/2,sum.y/2};
    }
    int projection(int id,int axis)const{
        auto d=delta[axis],q=point(id);
        return q.x*d.x+q.y*d.y;
    }
    int along(int id)const{return projection(id,dir);}
    int across(int id)const{return projection(id,(dir+1)%4);}
    Point center(const Row& ids)const{
        long long x=0,y=0;
        for(int id:ids){auto q=point(id);x+=q.x;y+=q.y;}
        auto n=int(ids.size());
        return {int(x/n),int(y/n)};
    }
    void sortAlong(Row& row)const{
        ranges::sort(row,{},[&](int id){return tuple{along(id),-s.tracks[id].rate(),across(id),id};});
    }
    // Rank the gaps, not the powerset of a station group. A section can
    // inject, withdraw or transmit. Its signed balance is solved later.
    Row gaps(const Row& row,bool lateral=false)const{
        Row indices;
        for(int i=1;i<int(row.size());++i)indices.push_back(i);
        auto x=[&](int i){return lateral?across(row[i]):along(row[i]);};
        ranges::sort(indices,{},[&](int i){return pair{x(i-1)-x(i),i};});
        return indices;
    }
    Panel partition(Row row,bool together=false)const{
        if(row.size()<2||together){sortAlong(row);return {move(row)};}
        ranges::sort(row,{},[&](int id){return tuple{across(id),along(id),id};});
        auto positions=gaps(row,true);
        int i=positions[select(JointChoices::Assignment,positions.size(),(choice.rank/2)%positions.size())];
        Panel parts{{row.begin(),row.begin()+i},{row.begin()+i,row.end()}};
        for(auto& side:parts)sortAlong(side);
        return parts;
    }
    string distributor(int tier)const{
        int grade=p.hw.count()+1;
        for(auto& [name,g]:p.hw.splitters)if(g>=tier)grade=min(g,grade);
        if(grade>p.hw.count())throw Blocked(Conflict::Capacity,"no matching distributor",-1,choice.key);
        auto& belt=p.hw.belts.at(grade);
        return belt.distributors.empty()?belt.splitter:belt.distributors[choice.rank%belt.distributors.size()];
    }
    int site(Point at,bool join=false,string filter={}){
        int side=join?0:1;
        int grade=0;
        for(auto& [_,i]:p.hw.splitters)grade=max(grade,i);
        if(side){
            auto n=delta[(dir+1)%4];
            if(s.width<=abs(n.x)||s.height<=abs(n.y))throw Blocked("no distributor footprint");
            at.x=clamp(at.x,max(0,-n.x),s.width-1-max(0,n.x));
            at.y=clamp(at.y,max(0,-n.y),s.height-1-max(0,n.y));
        }
        plan.devices.push_back({at,dir,side,join?p.hw.belts.back().name:distributor(grade),
                                filter.empty()?-1:1,move(filter)});
        return -int(plan.devices.size());
    }
    // Treat each incident socket as an oriented endpoint. Reverse labels
    // on the frozen board rank all poses in one pass per fixed endpoint.
    // The next device is still movable, so its centroid only breaks ties.
    static void place(const Problem& p,const FactoryState& s,PortPlan& proposal,int i,Board& board,
                      JointChoices::Trial* visit){
        auto& node=s.network->nodes.at(~i);
        auto& d=proposal.devices.at(i);
        struct Port {int socket;bool output;Point goal;int label;};
        vector<Port> ports;
        vector<Request> goals;
        for(bool output:{false,true})for(int j:{0,1}){
            int id=(output?node.out:node.in)[j];
            if(id<0)continue;
            auto& e=proposal.links.at(id);
            int other=output?e.to:e.from,slot=output?e.in:e.out;
            if(other<0&&~other>i){
                ports.push_back({j,output,proposal.devices.at(~other).p,-1});
                continue;
            }
            auto [pos,heading]=linkEnd(s,other,slot,!output);
            if(other<0){
                auto& placed=proposal.devices.at(~other);
                pos=placed.mouth(slot,!output);
                heading=placed.facing(slot,!output);
            }
            ports.push_back({j,output,pos,int(goals.size())});
            goals.push_back({-1,0,board.index(pos),output?heading:(heading+2)%4,s.network->tiers[id],
                             e.tier?e.tier:p.hw.count(),-1,0,0});
        }
        vector<int> cost(4*size_t(board.n)*goals.size());
        if(visit)visit->work+=cost.size();
        if(!goals.empty())guide::cpu({board.wall.data(),board.w,p.hw.channels.reach},
            board.n,goals.data(),int(goals.size()),cost.data());
        auto free=[&](Point q){return board.freeSquare(q,1,s.width,s.height);};
        auto rank=[&](const Device& pose){
            if(!free(pose.cell(1)))return LLONG_MAX;
            long long score=distance(pose.p,d.p);
            for(auto& port:ports){
                Point q=pose.mouth(port.socket,port.output);
                if(!free(q)&&(port.label<0||q!=port.goal))return LLONG_MAX;
                if(port.label<0){score+=10*distance(q,port.goal);continue;}
                int h=(pose.facing(port.socket,port.output)+(port.output?0:2))%4;
                score+=cost[4*(port.label*board.n+board.index(q))+h];
            }
            return score;
        };
        auto scan=[&](auto accept){
            Device candidate=d;
            for(int y=0;y<s.height;++y)for(int x=0;x<s.width;++x)if(free({x,y})){
                candidate.p={x,y};
                for(int turn=0;turn<4;++turn)for(int flip=0;flip<=int(!d.join());++flip){
                    candidate.dir=(d.dir+turn)%4;
                    candidate.side=flip?-d.side:d.side;
                    auto score=rank(candidate);
                    if(visit)++visit->work;
                    if(score<LLONG_MAX&&accept(candidate,score))return;
                }
            }
        };
        Device best=d;
        long long low=LLONG_MAX;
        size_t slots=0,preferred=0;
        scan([&](const Device& v,long long score){
            if(score<low){best=v;low=score;preferred=slots;}
            ++slots;
            return false;
        });
        if(!slots)throw Blocked("no free junction pose");
        if(size_t pick=visit?visit->choose(JointChoices::Location,slots):0){
            // Deterministic row order excluding the preferred pose. No
            // board-sized vector of alternatives per queued installation.
            if(pick<=preferred)--pick;
            scan([&](const Device& v,long long){
                if(pick){--pick;return false;}
                best=v;return true;
            });
        }
        d=move(best);
        board.claim(d.p);
        if(d.side)board.claim(d.cell(1));
        for(auto& port:ports){
            Point q=d.mouth(port.socket,port.output);
            if(free(q))board.claim(q);
        }
    }
    void chain(const Row& row){
        for(size_t j=1;j<row.size();++j)plan.links.push_back({row[j-1],0,row[j],0});
    }
    // Attach each channel to the matching face. An empty intermediate
    // channel is an independent arc, including both of its socket indices.
    void stage(const Panel& panel,int before,int after){
        for(int i=0;i<int(panel.size());++i){
            auto& row=panel[i];
            if(row.empty()){plan.links.push_back({before,i,after,i});continue;}
            if(before<0)plan.links.push_back({before,i,row.front(),0});
            chain(row);
            if(after<0)plan.links.push_back({row.back(),0,after,i});
        }
    }
    void sections(const Row& row,bool parallel){
        auto sep=gaps(row);
        if(sep.empty())throw Blocked("no station cut");
        int a=sep[select(JointChoices::Assignment,sep.size(),choice.rank%sep.size())],b=a;
        // Two cuts need three nonempty panels with at least one
        // two-channel panel. Parallel arcs alone can have empty interiors.
        if(!parallel&&row.size()>=1+2+1){
            int alternative=sep[(choice.rank+1)%sep.size()];
            if(along(row[alternative-1])!=along(row[alternative])||choice.rank>0)b=alternative;
            size_t preferred=size_t(ranges::find(sep,b)-sep.begin());
            b=sep[select(JointChoices::Assignment,sep.size(),preferred)];
        }
        if(a>b)swap(a,b);
        vector<Panel> levels;
        levels.push_back(partition({row.begin(),row.begin()+a},parallel));
        if(parallel)levels.emplace_back(2);
        else if(a<b)levels.push_back(partition({row.begin()+a,row.begin()+b}));
        levels.push_back(partition({row.begin()+b,row.end()},parallel));
        // Repeated widths need no component. A new cross-connection is
        // still legal, including when both sides have two occupied ports.
        for(size_t i=1;i<levels.size();){
            auto& x=levels[i-1];auto& y=levels[i];
            if(x.size()!=y.size()||(x.size()==2&&select(JointChoices::Structure,2,levels.size()==2||choice.rank%2))){++i;continue;}
            for(size_t j=0;j<x.size();++j)x[j].insert(x[j].end(),y[j].begin(),y[j].end());
            levels.erase(levels.begin()+i);
        }
        if(levels.size()==1)throw Blocked("serial section");
        int before=0;
        for(size_t i=0;i<levels.size();++i){
            int after=0;
            if(i+1<levels.size()){
                Point target;
                if(parallel){
                    auto a0=point(row[a-1]),b0=point(row[a]);
                    target=a0*int(2-i)+b0*int(1+i);
                    target={target.x/3,target.y/3};
                }else{
                    Row ends;
                    for(auto& leg:levels[i])ends.push_back(leg.back());
                    for(auto& leg:levels[i+1])ends.push_back(leg.front());
                    target=center(ends);
                }
                after=site(target);
            }
            stage(levels[i],before,after);
            before=after;
        }
    }
    void paired(Row a,Row b){
        auto split=[&](const Row& row){
            auto cuts=gaps(row);
            if(cuts.empty())throw Blocked("no shared segment");
            int cut=cuts[select(JointChoices::Assignment,cuts.size(),choice.rank%cuts.size())];
            return Panel{{row.begin(),row.begin()+cut},{row.begin()+cut,row.end()}};
        };
        auto x=split(a),y=split(b);
        if(select(JointChoices::Socket,2,across(x[0].back())>across(y[0].back())))swap(x,y);
        Point left=center({x[0].back(),y[0].back()}),right=center({x[1].front(),y[1].front()});
        auto third=[](Point z){return Point{z.x/3,z.y/3};};
        int entrance=site(third(left*2+right),true);
        if(select(JointChoices::Socket,2,across(x[1].front())>across(y[1].front())))swap(x[1],y[1]);
        int exit=site(third(left+right*2),false,s.tracks[y[1].front()].key);
        stage({x[0],y[0]},0,entrance);
        plan.links.push_back({entrance,0,exit,0});
        stage({x[1],y[1]},exit,0);
    }
    void ordered(const Row& row){
        Row sources,users;
        for(int id:row)(s.tracks[id].rate()>0?sources:users).push_back(id);
        int n=int(users.size());
        if(n<2||sources.empty())throw Blocked("incomplete ordered network");
        int k=1+int(select(JointChoices::DeviceCount,n-1,choice.rank%(n-1)));
        OrderedSkeletons domain(n);
        auto count=domain.count(n,k);
        auto spans=domain.at(n,k,select(JointChoices::Assignment,count,(choice.rank/(n-1))%count));
        chain(sources);
        size_t next=0;
        auto install=[&](auto& self,int a,int b,int parent,int socket)->void{
            while(a<b){
                if(next<spans.size()&&spans[next].first==a){
                    int stop=spans[next++].second;
                    int fork=site(center({parent,users[a],users[stop]}));
                    plan.links.push_back({parent,socket,fork,0});
                    self(self,a,stop,fork,1);
                    parent=fork;socket=0;a=stop;
                }else{
                    int id=users[a++];
                    plan.links.push_back({parent,socket,id,0});
                    parent=id;socket=0;
                }
            }
        };
        install(install,0,n,sources.back(),0);
    }
    // An exchange permutes *inputs*, never source labels or rates.
    // The new assignment still has to pass cycle, flow and routing checks.
    void reconnect(){
        map<int,Row> bySource;
        for(int i=0;i<int(plan.links.size());++i){
            int id=plan.links[i].from;
            if(id<0&&plan.devices[~id].filter.empty())bySource[id].push_back(i);
        }
        for(auto& [id,legs]:bySource)if(legs.size()==2){
            auto& d=plan.devices[~id];
            auto price=[&](const Row& mate){
                int total=0;
                for(int i:{0,1}){
                    auto& from=plan.links[legs[i]];
                    auto& to=plan.links[legs[mate[i]]];
                    auto at=to.to<0?plan.devices[~to.to].mouth(to.in,false):point(to.to);
                    total+=distance(d.mouth(from.out,true),at);
                }
                return total;
            };
            Row old{0,1};
            auto alt=SocketMatch::force({old,old},old,0,1);
            if(select(JointChoices::Socket,2,(price(alt)<price(old))!=(choice.rank%2==1))){
                auto& a=plan.links[legs[0]];auto& b=plan.links[legs[1]];
                swap(a.to,b.to);swap(a.in,b.in);
            }
        }
    }
    PortSketch(const Problem& problem,FactoryState& placed,const PortMove& selection,JointChoices::Trial* visit):
        p(problem),s(placed),choice(selection),trial(visit){}
    void generate(){
        Row a,b,from,to;
        for(int id=0;id<int(s.tracks.size());++id){
            auto& t=s.tracks[id];
            if(t.key!=choice.key&&t.key!=choice.other)continue;
            if(t.taps.empty()||t.dir<0||t.mate>=0||t.ordered)throw Blocked("fixed network station");
            (t.key==choice.key?a:b).push_back(id);
            (t.rate()>0?from:to).push_back(id);
        }
        if(a.empty()||from.empty()||to.empty()||(choice.mode==PortMove::Paired&&b.empty()))
            throw Blocked("missing network margin");
        auto span=center(to)-center(from);
        dir=abs(span.x)>=abs(span.y)?(span.x<0?3:1):(span.y<0?0:2);
        dir=(dir+int(select(JointChoices::Orientation,4,(choice.rank/3)%4)))%4;
        sortAlong(a);sortAlong(b);
        switch(choice.mode){
        case PortMove::Shared:{
            if(from.size()<2||to.size()<2)throw Blocked("no shared trunk");
            auto left=partition(from),right=partition(to);
            int entrance=site(center({left[0].back(),left[1].back()}));
            int exit=site(center({right[0].front(),right[1].front()}));
            stage(left,0,entrance);
            stage(Panel(1),entrance,exit);
            stage(right,exit,0);
            break;
        }
        case PortMove::Paired:paired(move(a),move(b));break;
        case PortMove::Ordered:ordered(a);break;
        default:sections(a,choice.mode==PortMove::Parallel);break;
        }
        reconnect();
        // Open this axis before solving: the original equal split can
        // require a dead arc even though the shared inventory can feed it.
        if(trial)for(auto& key:{choice.key,choice.other})if(!key.empty()){
            InventoryUse owners;
            bool exchangeable=ranges::any_of(s.tracks,[&](auto& t){return t.key==key&&owners.repeated(t);})||
                ranges::any_of(s.direct,[&](auto& hand){return hand.flow.key==key;});
            if(!exchangeable||select(JointChoices::Assignment,2))continue;
            plan.pooled.insert(key);
        }
        // Size the sockets against a *complete* feasible flow. Resolve
        // again at binding, since the cheaper grade can move the optimum.
        BeltNetwork flow(p,s,plan);
        for(int i=0;i<int(plan.devices.size());++i){
            auto& v=flow.nodes.at(~i);
            int level=1;
            for(auto& pair:{v.in,v.out})for(int j:pair)if(j>=0)level=max(level,flow.tiers[j]);
            auto& d=plan.devices[i];
            d.name=d.join()?p.hw.belts.at(level).name:distributor(level);
            if(trial){
                // A load in one solution ranks devices, it is not a
                // minimum over all feasible allocations on this graph.
                vector<string> models{d.name};
                if(d.join()){
                    for(int k=1;k<=p.hw.count();++k)if(k!=level)models.push_back(p.hw.belts[k].name);
                }else for(auto& [name,_]:p.hw.splitters)if(name!=d.name)models.push_back(name);
                d.name=models[select(JointChoices::Socket,models.size())];
            }
        }
        if(trial&&p.hw.count()>1)for(auto& link:plan.links)
            link.tier=int(select(JointChoices::Socket,size_t(p.hw.count())+1));
        // Changing a grade can change the incoming witness. Decide the
        // service projection only after the unconstrained ranking pass.
        if(trial)for(int i=0;i<int(plan.devices.size());++i){
            auto& node=flow.nodes.at(~i);
            if(node.outputs()!=2||node.items.size()!=1)continue;
            auto& key=node.items.begin()->first;
            if(plan.pooled.contains(key)&&p.feeds.contains(key))
                plan.devices[i].equalLoad=select(JointChoices::Assignment,2)!=0;
        }
    }
    // Price adjacent junctions jointly when their other neighbours are
    // stations. Clamping both sites to the box of their contacts cannot
    // increase Manhattan length. Directions and real tiles are checked later.
    static void suggest(PortPlan& plan,const FactoryState& s,JointChoices::Trial& visit){
        for(auto& link:plan.links)if(link.from<0&&link.to<0){
            int x0=s.width,y0=s.height,x1=0,y1=0;
            auto ends=[&](int id,vector<Point>& points){
                auto& node=s.network->nodes.at(id);
                for(auto& sockets:{node.in,node.out})for(int index:sockets)if(index>=0){
                    auto& e=plan.links[index];
                    if(&link==&e)continue;
                    if(e.from<0&&e.to<0)return false;
                    Point q=e.from>=0?linkEnd(s,e.from,e.out,true).first:linkEnd(s,e.to,e.in,false).first;
                    points.push_back(q);
                    x0=min(x0,q.x);y0=min(y0,q.y);x1=max(x1,q.x);y1=max(y1,q.y);
                }
                return !points.empty();
            };
            vector<Point> left,right;
            if(!ends(link.from,left)||!ends(link.to,right)||visit.choose(JointChoices::Location,2))continue;
            int w=x1-x0+1,h=y1-y0+1;
            auto point=[&](int i){return Point{x0+i%w,y0+i/w};};
            auto cost=[&](const auto& ports,int i){
                long long sum=0;
                for(auto q:ports)sum+=distance(q,point(i));
                return sum;
            };
            auto pair=SharedSegment::minimum(w,h,[&](int i){return cost(left,i);},[&](int i){return cost(right,i);});
            visit.work+=size_t(w)*h;
            if(pair.from<0)continue;
            plan.devices[~link.from].p=point(pair.from);
            plan.devices[~link.to].p=point(pair.to);
        }
    }
public:
    static void apply(Arrangement& d,const Mapping& m,const vector<PortMove>& moves,mt19937& random,
                      JointChoices::Trial* visit){
        auto state=d.stations(m);
        stackDeposits(m.p,state);
        PortPlan combined;
        map<string,int> directions;
        for(auto& move:moves){
            PortSketch sketch(m.p,state,move,visit);
            sketch.generate();
            combined.pooled.merge(sketch.plan.pooled);
            int offset=int(combined.devices.size());
            for(auto& item:sketch.plan.devices)combined.devices.push_back(std::move(item));
            for(auto e:sketch.plan.links){
                if(e.from<0)e.from-=offset;
                if(e.to<0)e.to-=offset;
                combined.links.push_back(e);
            }
            for(auto& key:{move.key,move.other})if(!key.empty()){
                if(!directions.emplace(key,sketch.dir).second)throw Blocked("two owners for one station set",-1,key);
                d.internal.erase(key);
                d.external.erase(key);
            }
        }
        d.network=std::move(combined);
        auto bound=d.plan(m,random,0);
        d.orient(m,[&](int id,set<int>& reverse,int local){
            auto& t=bound.tracks.at(id);
            auto it=directions.find(t.key);
            if(it==directions.end())return;
            bool turn=(t.dir+2)%4==it->second;
            if(visit&&visit->choose(JointChoices::Orientation,2))turn=!turn;
            if(turn){
                reverse.insert(local);
                ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
            }else reverse.erase(local);
        });
        Board board(m.p,bound);
        ExitConflicts exits;
        board.reserve(m.p,bound,&exits);
        if(visit)suggest(d.network,bound,*visit);
        for(int i=0;i<int(d.network.devices.size());++i)place(m.p,bound,d.network,i,board,visit);
    }
    static void apply(Arrangement& d,const Mapping& m,const PortMove& move,mt19937& random){
        apply(d,m,vector<PortMove>{move},random,nullptr);
    }
};
} // namespace physical
