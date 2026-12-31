#pragma once
#include "search/arrangement.hpp"
#include "search/joint_choices.hpp"
#include "search/shared_segment.hpp"
#include "search/open_ports.hpp"
#include "search/transport_graph.hpp"

namespace physical {
// The decision describes a neighbourhood of the physical stations. Its
// parent needs only a mapping and poses, not a feasible serial traversal.
struct PortMove {
    enum Mode { Sections, Parallel, Paired, Ordered, Shared, Free, Revise } mode;
    string key,other;
    unsigned rank=0;
    int station=-1;
    Conflict feedback=Conflict::Other;

    static vector<PortMove> offers(const Mapping& m,unsigned rank,vector<string>* stations=nullptr){
        auto& p=m.p;
        bool hardware=!p.hw.splitters.empty();
        auto margins=TransportSearch::margins(p,m.banks);
        vector<PortMove> moves;
        vector<string> eligible;
        for(auto& [key,a]:margins)if(a.open()){
            // Start a single-root forest at its entrance. When several
            // sources exist, a cut can instead include local injections.
            if(!hardware){eligible.push_back(key);continue;}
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
        if(hardware&&n>1){
            size_t gap=rank%(n/2)+1;
            for(size_t i=0;i<(2*gap==n?n/2:n);++i)
                moves.push_back({Paired,eligible[i],eligible[(i+gap)%n],rank});
        }
        for(auto& [key,a]:margins)if(hardware&&a.deposits>1&&a.draws>1)
            moves.push_back({Shared,key,{},rank});
        for(auto& key:eligible)moves.push_back({Free,key,{},rank});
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
        long long open=0,revised=0,guided=0,explored=0,closed=0,unsolved=0,matched=0;
        long long limited=0,proven=0;
        long long cycles=0,blocks=0,pivots=0;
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
        shared_ptr<const TransportSearch> parent,child;
        shared_ptr<const Arrangement> placement;
        map<string,int> conflicts;
        Conflict feedback=Conflict::Other;
        bool directed=false,constructed=false,revised=false;
    };
    optional<Proposal> ready;
    uint64_t spent=0;
    // A separate stream never modifies the main search RNG. The exact
    // frontier still belongs to the original mapping, not its last child.
    bool pairs=true;
    optional<minstd_rand> samples;
    shared_ptr<const TransportSearch> root,revision;
    shared_ptr<const Arrangement> rootSite,revisionSite;
    vector<PortMove> focus;
    bool scatter=false,registered=false;
    void seedPaths(unsigned source,unsigned version){
        // Some parents get exactly one trial. A complete draw must be
        // possible in that trial as well. Give the preferred path weight
        // proportional to the incumbent sample requirement.
        seed_seq state{source,version,seed};
        samples.emplace(state);
        scatter=uniform_int_distribution<size_t>(0,max<size_t>(1,width))(*samples)==0;
    }
    // One Free choice per material is always present. Only competing
    // terminals, parallel supply or a shared pair warrant the early bus
    // slot ahead of repairing an existing placement. A pure detour still
    // participates in the ordinary scan and can rescue a blocked parent.
    bool distribution()const{return count>keys.size();}
    size_t rangesLeft()const{
        size_t n=0;
        for(auto& f:pending.families)n+=f.ranges.size();
        return n;
    }
    void prepare(Work& work){
        if(!count||pending.done())return;
        if(!exchange(registered,true)){++work.parents;work.options+=count;}
        auto& next=ready.emplace();
        next.parent=root;
        next.placement=rootSite;
        if(samples&&exchange(scatter,false)){
            next.visit.draw.emplace((*samples)());
            if(revision&&!focus.empty()&&!next.visit.choose(JointChoices::Graph,2)){
                next.parent=revision;
                next.placement=revisionSite;
                next.directed=true;
                next.moves=focus;
            }
        }else next.visit=pending.take();
        if(next.moves.empty())next.moves=select(next.visit);
        // A waiting proposal already owns all the siblings of its
        // structural prefix, even before its first physical attempt.
        next.prepared=next.visit.work;
        next.waiting=rangesLeft()+next.visit.opened.size()+size_t(pending.first);
        ++work.proposed;
        work.generation+=next.prepared;
        work.prefixes+=next.waiting;
    }
    void complete(Work& work,uint64_t routing){
        work.open+=ready->constructed;
        work.revised+=ready->revised;
        work.guided+=ready->directed;
        if(ready->child){
            ++work.closed;
            work.matched+=ready->child->reconnections;
            revision=ready->child;
            revisionSite=ready->placement;
            focus.clear();
            for(auto& k:revision->explicitKeys){
                auto it=ready->conflicts.find(k);
                if(it!=ready->conflicts.end())
                    focus.push_back({PortMove::Revise,k,{},seed,it->second,ready->feedback});
            }
            if(focus.empty())for(auto& op:ready->moves)
                for(auto& k:{op.key,op.other})if(!k.empty())
                    focus.push_back({PortMove::Revise,k,{},seed,-1,ready->feedback});
        }
        work.prefixes-=ready->waiting;
        spent+=1+ready->visit.work+routing;
        work.generation+=ready->visit.work-ready->prepared;
        work.routing+=routing;
        if(!ready->visit.draw){
            pending.release(std::move(ready->visit),routing);
            scatter=bool(samples);
        }
        ready.reset();
        prepare(work);
    }
    void restart(Work& work){
        pending={};spent=0;ready.reset();scatter=registered=false;
        root.reset();rootSite.reset();revision.reset();revisionSite.reset();focus.clear();
        prepare(work);
    }
    PortSpace(const Mapping& m,unsigned rank,size_t samples):seed(rank),width(samples){
        auto options=PortMove::offers(m,rank,&keys);
        if(keys.empty())return;
        map<string,size_t> index;
        for(size_t i=0;i<keys.size();++i)index[keys[i]]=i;
        single.resize(keys.size());
        pairs=!m.p.hw.splitters.empty();
        count=pairs?keys.size()*(keys.size()-1)/2:0;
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
            size_t k=visit.choose(JointChoices::Structure,pass+solos+(pairs?free:0));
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
                      JointChoices::Trial* visit,bool fixed){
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
        // A retained pose needs exactly the same footprint and mouth
        // checks. There is no alternative to rank on that board.
        vector<int> cost(fixed?0:4*size_t(board.n)*goals.size());
        if(visit)visit->work+=cost.size();
        if(!cost.empty())guide::cpu({board.wall.data(),board.w,p.hw.channels.reach},
            board.n,goals.data(),int(goals.size()),cost.data());
        auto free=[&](Point q){return board.freeSquare(q,1,s.width,s.height);};
        auto rank=[&](const Device& pose){
            if(!free(pose.cell(1)))return LLONG_MAX;
            long long score=distance(pose.p,d.p);
            for(auto& port:ports){
                Point q=pose.mouth(port.socket,port.output);
                if(!free(q)&&(port.label<0||q!=port.goal))return LLONG_MAX;
                if(fixed)continue;
                if(port.label<0){score+=10*distance(q,port.goal);continue;}
                int h=(pose.facing(port.socket,port.output)+(port.output?0:2))%4;
                score+=cost[4*(port.label*board.n+board.index(q))+h];
            }
            return score;
        };
        auto scan=[&](auto accept){
            if(fixed){
                if(free(d.p)&&rank(d)<LLONG_MAX)accept(d,0);
                return;
            }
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
        auto spans=trial&&trial->draw?
            OrderedSkeletons::draw(n,k,[&](size_t count){return trial->choose(JointChoices::Assignment,count,false);}):
            OrderedSkeletons::prefix(n,k,[&](size_t count){return select(JointChoices::Assignment,count);});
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
    // Re-open a cut across devices and stations. The preferred local
    // swap is just one inexpensive matching. The general choice can
    // change every mate together, including a forced alternating ring.
    void reconnect(TransportSearch& t,const string& key,bool revise){
        auto legs=t.edges(key);
        if(revise&&!legs.empty()&&trial){
            size_t preferred=0;
            auto& g=t.graph;
            if(choice.station>=0)for(size_t i=0;i<legs.size();++i){
                auto& arc=g.arcs[legs[i]];
                if(t.site.at(arc.from)==choice.station||t.site.at(arc.to)==choice.station){
                    preferred=i;break;
                }
            }
            int i=legs[select(JointChoices::Graph,legs.size(),preferred)];
            swap(legs.front(),*ranges::find(legs,i));
            // Keep geometry, reconnect a ring, or release an entire
            // connected subgraph along with its equipment modes.
            bool service=choice.feedback==Conflict::Controls;
            auto mode=select(JointChoices::Graph,3,service?0:2);
            if(!mode)return;
            if(mode==2){
                OpenPorts ports{*trial};
                map<int,Row> adjacent;
                for(int id:legs){
                    auto& arc=g.arcs[id];
                    adjacent[arc.from].push_back(arc.to);
                    adjacent[arc.to].push_back(arc.from);
                }
                Row pending{g.arcs[i].from,g.arcs[i].to};
                set<int> seen,remove;
                for(size_t j=0;j<pending.size();++j){
                    int node=pending[j],at=t.site.at(node);
                    if(at>=0||!seen.insert(node).second)continue;
                    auto& d=t.devices[~at];
                    if(d.join()||!d.filter.empty()||select(JointChoices::Graph,2))continue;
                    remove.insert(node);
                    auto& group=adjacent[node];
                    pending.insert(pending.end(),group.begin(),group.end());
                }
                int slots=p.hw.splitters.empty()?0:s.width*s.height/2;
                t.replace(key,{i},remove,ports,slots,[&](int in,int out){
                    int id=site({s.width/2,s.height/2});
                    return t.device(plan.devices[~id],in,out);
                });
                return;
            }
        }
        if(legs.size()<2)return;
        auto& arcs=t.graph.arcs;
        auto location=[&](int v,int slot,bool output){
            int id=t.site.at(v);
            return id<0?t.devices.at(~id).mouth(slot,output):point(id);
        };
        auto far=[&](int i,int j){
            auto& a=arcs[i];auto& b=arcs[j];
            return distance(location(a.from,a.channel.outlet,true),location(b.to,b.channel.inlet,false));
        };
        if(!revise&&!select(JointChoices::Graph,2)){
            map<int,Row> bySource;
            for(int i:legs)if(t.site.at(arcs[i].from)<0)bySource[arcs[i].from].push_back(i);
            for(auto& [node,ids]:bySource)if(ids.size()==2&&t.devices[~t.site.at(node)].filter.empty()){
                int a=ids[0],b=ids[1];
                bool prefer=(far(a,b)+far(b,a)<far(a,a)+far(b,b))!=(choice.rank%2==1);
                if(select(JointChoices::Socket,2,prefer))t.reconnect(ids,{1,0});
            }
            return;
        }
        size_t n=2;
        while(n<legs.size()&&select(JointChoices::Graph,2))++n;
        for(size_t i=0;i<n;++i)swap(legs[i],legs[i+select(JointChoices::Socket,legs.size()-i)]);
        legs.resize(n);
        Row mate(n);iota(mate.begin(),mate.end(),0);
        vector<Row> allowed(n);
        for(int i=0;i<int(n);++i)for(int j=0;j<int(n);++j)
            if(arcs[legs[i]].from!=arcs[legs[j]].to)allowed[i].push_back(j);
        if(trial)trial->work+=n*n;
        mate=SocketMatch::assign(allowed,move(mate),[&](int i,const Row& candidates,const Row& current){
            auto it=ranges::find(candidates,current[i]);
            if(it==candidates.end())throw Blocked("incompatible parent matching");
            size_t preferred=it-candidates.begin();
            if(revise&&i==0&&candidates.size()>1)preferred=(preferred+1)%candidates.size();
            return candidates[select(JointChoices::Socket,candidates.size(),preferred)];
        },trial?&trial->work:nullptr);
        if(mate.empty())throw Blocked("incompatible socket matching");
        t.reconnect(legs,mate);
    }
    void freeGraph(TransportSearch& t,Row from,Row to){
        int material=p.production.index.at(choice.key);
        t.explicitKeys.insert(choice.key);
        JointChoices::Trial local;
        OpenPorts ports{trial?*trial:local};
        auto centroid=center({from.front(),to.front()});
        // Every ordinary distributor occupies two cells. Only the actual
        // floor bounds the domain. Other equipment can narrow it later.
        int slots=p.hw.splitters.empty()?0:s.width*s.height/2;
        auto gate=[&](int in,int out){
            int id=site(centroid);
            int node=t.device(move(plan.devices[~id]),in,out);
            return t.channel(node,material);
        };
        for(int& id:from)id=t.station.at(id);
        for(int& id:to)id=t.station.at(id);
        if(!ports.build(move(from),move(to),slots,gate,[&](auto a,auto b){
            t.belt(a.node,a.index,b.node,b.index);
        }))throw Blocked("unclosed port frontier");
    }
    // An arbitrary number of disjoint path segments may share a lane
    // pair. Each pair is expanded on the current graph, after rewiring.
    void common(TransportSearch& t,const set<string>& active){
        if(!trial||active.size()<2||p.hw.splitters.empty())return;
        int room=s.width*s.height/3;
        vector<string> keys(active.begin(),active.end());
        for(int i=0;i<room&&select(JointChoices::Graph,2);++i){
            size_t a=select(JointChoices::Assignment,keys.size());
            size_t b=select(JointChoices::Assignment,keys.size()-1);
            b+=b>=a;
            auto left=t.edges(keys[a]),right=t.edges(keys[b]);
            if(left.empty()||right.empty())throw Blocked("no lane segment");
            int x=left[select(JointChoices::Socket,left.size())];
            int y=right[select(JointChoices::Socket,right.size())];
            auto at=Point{s.width/2,s.height/2};
            int entrance=site(at,true),exit=site(at,false,keys[b]);
            t.share(x,y,plan.devices[~entrance],plan.devices[~exit]);
        }
    }
    PortSketch(const Problem& problem,FactoryState& placed,const PortMove& selection,JointChoices::Trial* visit):
        p(problem),s(placed),choice(selection),trial(visit){}
    void generate(TransportSearch& t){
        Row a,b,from,to;
        for(int id=0;id<int(s.tracks.size());++id){
            auto& track=s.tracks[id];
            if(track.key!=choice.key&&track.key!=choice.other)continue;
            if(t.station.at(id)<0)continue;
            (track.key==choice.key?a:b).push_back(id);
            (track.rate()>0?from:to).push_back(id);
        }
        if(a.empty()||from.empty()||to.empty()||(choice.mode==PortMove::Paired&&b.empty()))
            throw Blocked("missing network margin");
        auto span=center(to)-center(from);
        dir=abs(span.x)>=abs(span.y)?(span.x<0?3:1):(span.y<0?0:2);
        dir=(dir+int(select(JointChoices::Orientation,4,(choice.rank/3)%4)))%4;
        sortAlong(a);sortAlong(b);
        if(choice.mode==PortMove::Free)freeGraph(t,from,to);
        else if(choice.mode==PortMove::Revise){
            if(t.edges(choice.key).empty())throw Blocked("missing parent edges");
            t.explicitKeys.insert(choice.key);
        }else{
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
            t.ingest(BeltNetwork(p,s,plan,BeltNetwork::Topology{}));
        }
        for(auto& key:{choice.key,choice.other})if(!key.empty())reconnect(t,key,choice.mode==PortMove::Revise);
        // Open this axis before solving: the original equal split can
        // require a dead arc even though the shared inventory can feed it.
        if(trial)for(auto& key:{choice.key,choice.other})if(!key.empty()){
            t.pooled.erase(key);
            InventoryUse owners;
            bool exchangeable=ranges::any_of(s.tracks,[&](auto& t){return t.key==key&&owners.repeated(t);})||
                ranges::any_of(s.direct,[&](auto& hand){return hand.flow.key==key;});
            if(!exchangeable||select(JointChoices::Assignment,2))continue;
            t.pooled.insert(key);
        }
    }
    // Move a lane boundary through a withdrawal, or commute a
    // separator with two forks. No rates or customer shares are fixed.
    // The unchanged parent and the zero digit retain the shorter span.
public:
    static void extend(const Problem& p,const FactoryState& s,PortPlan& plan,JointChoices::Trial& visit,
                       const set<string>& fixed){
        if(ranges::none_of(plan.devices,[](auto& d){return d.join();}))return;
        struct Move {int edge;int fork=-1;};
        for(;;){
            BeltNetwork net(p,s,plan,BeltNetwork::Topology{});
            vector<Move> moves;
            for(auto& [id,v]:net.nodes)if(id<0&&v.items.size()==2){
                if(ranges::any_of(v.items,[&](auto& item){return fixed.contains(item.first);}))continue;
                auto& d=net.device(id);
                bool before=d.join();
                if(!before&&d.filter.empty())continue;
                for(int edge:before?v.in:v.out){
                    auto& link=plan.links.at(edge);
                    int station=before?link.from:link.to;
                    if(station<0)continue;
                    auto& at=net.nodes.at(station);
                    if(at.inputs()&&at.outputs()&&s.tracks[station].rate()<0&&at.items.size()==1)
                        moves.push_back({edge});
                }
                if(before)continue;
                auto fork=[&](int edge){
                    int i=plan.links[edge].to;
                    auto& node=net.nodes.at(i);
                    return i<0&&node.inputs()==1&&node.outputs()==2&&node.items.size()==1&&
                           net.device(i).filter.empty()&&!net.device(i).equalLoad;
                };
                if(fork(v.out[0])&&fork(v.out[1]))moves.push_back({v.out[0],v.out[1]});
            }
            if(moves.empty())return;
            visit.work+=plan.links.size();
            size_t digit=visit.choose(JointChoices::Graph,moves.size()+1);
            if(!digit)return;
            auto [edge,fork]=moves[digit-1];
            auto& link=plan.links[edge];
            if(fork>=0){
                // F -> (A0,A1), (B0,B1) becomes a mixed fork and
                // one physical filter on each output. Preserve sockets.
                int root=link.from,a=link.to,b=plan.links[fork].to;
                auto& f=plan.devices[~root];
                for(int k:{a,b}){
                    plan.devices[~k].filter=f.filter;
                    plan.devices[~k].priority=f.priority;
                }
                f.filter.clear();f.priority=-1;
                auto& x=plan.links[net.nodes.at(a).out[1]];
                auto& y=plan.links[net.nodes.at(b).out[0]];
                swap(x.to,y.to);swap(x.in,y.in);
                if(visit.choose(JointChoices::Socket,2)){
                    auto& other=plan.links[net.nodes.at(b).out[1]];
                    swap(x.to,other.to);swap(x.in,other.in);
                }
            }else if(link.to<0){
                // P -> T -> join -> Q becomes P -> join -> T -> Q.
                int tap=link.from,join=link.to;
                auto& upstream=plan.links[net.nodes.at(tap).in[0]];
                auto& downstream=plan.links[net.nodes.at(join).out[0]];
                upstream.to=join;upstream.in=link.in;
                link={join,0,tap,0};
                downstream.from=tap;
            }else{
                int filter=link.from,tap=link.to;
                auto& upstream=plan.links[net.nodes.at(filter).in[0]];
                auto& downstream=plan.links[net.nodes.at(tap).out[0]];
                upstream.to=tap;
                downstream.from=filter;downstream.out=link.out;
                link={tap,0,filter,0};
            }
            // Every move absorbs a previously single-material station
            // or two pure forks. The finite graph bounds the iteration.
        }
    }
private:
    set<int> hardware(const set<string>& service,const set<string>& fixed){
        // Size the sockets against a *complete* feasible flow. Resolve
        // again at binding, since the cheaper grade can move the optimum.
        PortPlan previous;
        if(!fixed.empty())previous=plan;
        for(auto& d:plan.devices){
            d.equalLoad=false;
            if(d.join())d.name=p.hw.belts.back().name;
            else{
                auto best=ranges::max_element(p.hw.splitters,{},[](const auto& entry){return entry.second;});
                if(best==p.hw.splitters.end())throw Blocked("no available distributor");
                d.name=best->first;
            }
        }
        for(auto& link:plan.links)link.tier=0;
        if(trial)extend(p,s,plan,*trial,fixed);
        BeltNetwork flow(p,s,plan);
        set<int> retained;
        for(int i=0;i<int(plan.devices.size());++i){
            auto& v=flow.nodes.at(~i);
            if(fixed.contains(v.items.begin()->first)){
                plan.devices[i]=previous.devices[i];
                retained.insert(i);
                continue;
            }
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
        for(size_t j=0;j<plan.links.size();++j){
            if(fixed.contains(flow.streams[j].begin()->first))plan.links[j].tier=previous.links[j].tier;
            else if(trial&&p.hw.count()>1)plan.links[j].tier=int(select(JointChoices::Socket,size_t(p.hw.count())+1));
        }
        // Changing a grade can change the incoming witness. Decide the
        // service projection only after the unconstrained ranking pass.
        if(trial)for(int i=0;i<int(plan.devices.size());++i){
            auto& node=flow.nodes.at(~i);
            if(retained.contains(i)||node.outputs()!=2||node.items.size()!=1)continue;
            auto& key=node.items.begin()->first;
            plan.devices[i].equalLoad=select(JointChoices::Assignment,2,service.contains(key))!=0;
        }
        return retained;
    }
    // Price adjacent junctions jointly when their other neighbours are
    // stations. Clamping both sites to the box of their contacts cannot
    // increase Manhattan length. Directions and real tiles are checked later.
    static void suggest(PortPlan& plan,const FactoryState& s,JointChoices::Trial& visit,const set<int>& fixed){
        for(auto& link:plan.links)if(link.from<0&&link.to<0){
            if(fixed.contains(~link.from)||fixed.contains(~link.to))continue;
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
                      JointChoices::Trial* visit,PortSpace::Proposal* ticket=nullptr){
        auto state=d.stations(m);
        stackDeposits(m.p,state);
        auto parent=ticket?ticket->parent:nullptr;
        if(!parent){
            vector<string> keys;
            PortMove::offers(m,0,&keys);
            if(!d.network.empty())state.network=make_shared<const BeltNetwork>(m.p,state,d.network,BeltNetwork::Topology{});
            parent=TransportSearch::capture(m.p,state,set<string>(keys.begin(),keys.end()));
        }
        auto choices=moves;
        set<string> active,release,service;
        for(auto& op:choices){
            // Every serial circuit is itself an editable parent. A Free
            // choice may open a local cut or rebuild the entire material.
            if(op.mode==PortMove::Free&&visit&&!parent->edges(op.key).empty()&&
               visit->choose(JointChoices::Graph,2))op.mode=PortMove::Revise;
            for(auto& key:{op.key,op.other})if(!key.empty()){
                if(!parent->editable.contains(key))throw Blocked("fixed network station",-1,key);
                if(!active.insert(key).second)throw Blocked("two owners for one station set",-1,key);
                if(op.mode!=PortMove::Revise)release.insert(key);
                if(op.feedback==Conflict::Controls)service.insert(key);
            }
        }
        auto edited=make_shared<TransportSearch>(*parent);
        edited->reconnections=0;
        if(!release.empty())release=edited->release(move(release));
        // A cut through a shared resource opens the other material too.
        // Keep both ways to discharge that obligation: a new port graph
        // on this parent, or an ordinary traversal in the binding below.
        for(auto& key:release)if(!active.contains(key)){
            if(visit&&visit->choose(JointChoices::Exterior,2))continue;
            active.insert(key);
            choices.push_back({PortMove::Free,key});
        }
        map<string,int> directions;
        for(auto& op:choices){
            // Releasing one side of a shared cut releases both. Recover
            // the other obligation by rebuilding it on this same graph.
            if(op.mode==PortMove::Revise&&release.contains(op.key))op.mode=PortMove::Free;
            PortSketch sketch(m.p,state,op,visit);
            if(ticket){
                ticket->constructed|=op.mode==PortMove::Free;
                ticket->revised|=op.mode==PortMove::Revise;
            }
            sketch.generate(*edited);
            for(auto& key:{op.key,op.other})if(!key.empty())directions[key]=sketch.dir;
        }
        PortSketch binding(m.p,state,moves.front(),visit);
        binding.dir=directions.at(moves.front().key);
        binding.common(*edited,active);
        binding.plan=edited->project();
        if(ticket)ticket->child=edited;
        // Only the closed graph selects capacities and runs the joint
        // projection. Keep a fresh binding state: ranking may change arms.
        auto fixed=edited->explicitKeys;
        for(auto& key:edited->coupled(active))fixed.erase(key);
        if(!fixed.empty()&&visit&&visit->choose(JointChoices::Exterior,2))fixed.clear();
        auto retained=binding.hardware(service,fixed);
        d.network=std::move(binding.plan);
        for(auto& key:edited->explicitKeys){
            d.internal.erase(key);
            d.external.erase(key);
        }
        auto original=d;
        bool preserve=!original.chains.empty()&&(!visit||!visit->choose(JointChoices::Exterior,2));
        auto bound=d.plan(m,random,0,nullptr,preserve?&original:nullptr);
        if(preserve)for(auto& [idx,branch]:original.supplyForks){
            auto& key=bound.tracks.at(branch.track).key;
            if(edited->station.at(branch.track)<0||(!edited->explicitKeys.contains(key)&&!release.contains(key)))
                d.supplyForks.emplace(idx,branch);
        }
        d.orient(m,[&](int id,set<int>& reverse,int local){
            auto& t=bound.tracks.at(id);
            auto it=directions.find(t.key);
            if(it==directions.end()||edited->station.at(id)<0)return;
            bool turn=(t.dir+2)%4==it->second;
            if(visit&&visit->choose(JointChoices::Orientation,2))turn=!turn;
            if(turn){
                reverse.insert(local);
                ranges::reverse(t.taps);t.dir=(t.dir+2)%4;
            }else reverse.erase(local);
        });
        Board board(m.p,bound);
        ExitConflicts exits;
        if(d.supplyForks.empty())board.reserve(m.p,bound,&exits);
        else reserveBranches(m.p,bound,board,d.supplyForks,exits);
        if(visit)suggest(d.network,bound,*visit,retained);
        for(int i=0;i<int(d.network.devices.size());++i)
            place(m.p,bound,d.network,i,board,visit,retained.contains(i));
        if(ticket){
            // Compact away removed devices and bind the actual modes,
            // poses and grades, never the temporary pricing model.
            auto next=TransportSearch::capture(m.p,bound,edited->editable,&d.network,d.supplyForks);
            next->reconnections=edited->reconnections;
            ticket->child=move(next);
        }
    }
    static void apply(Arrangement& d,const Mapping& m,const PortMove& move,mt19937& random){
        apply(d,m,vector<PortMove>{move},random,nullptr);
    }
};
} // namespace physical
