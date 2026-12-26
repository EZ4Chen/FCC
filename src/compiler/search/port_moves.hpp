#pragma once
#include "search/arrangement.hpp"

namespace physical {
// The decision describes a neighbourhood of the physical stations. Its
// parent needs only a mapping and poses, not a feasible serial traversal.
struct PortMove {
    enum Mode { Sections, Parallel, Paired, Ordered } mode;
    string key,other;
    unsigned rank=0;

    static vector<PortMove> offers(const Mapping& m,unsigned rank){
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
        return moves;
    }
};

class PortSketch {
    using Row=vector<int>;
    using Panel=vector<Row>;
    using Device=PortPlan::Device;
    using Link=PortPlan::Link;
    const Problem& p;
    const FactoryState& s;
    const PortMove& choice;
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
        int i=positions[(choice.rank/2)%positions.size()];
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
    static void place(const Problem& p,const FactoryState& s,PortPlan& proposal,int i,Board& board){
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
        Device candidate=d,best=d;
        long long low=LLONG_MAX;
        for(int y=0;y<s.height;++y)for(int x=0;x<s.width;++x)if(free({x,y})){
            candidate.p={x,y};
            for(int turn=0;turn<4;++turn)for(int flip=0;flip<=int(!d.join());++flip){
                candidate.dir=(d.dir+turn)%4;
                candidate.side=flip?-d.side:d.side;
                auto score=rank(candidate);
                if(score<low){best=candidate;low=score;}
            }
        }
        if(low==LLONG_MAX)throw Blocked("no free junction pose");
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
        int a=sep[choice.rank%sep.size()],b=a;
        // Two cuts need three nonempty panels with at least one
        // two-channel panel. Parallel arcs alone can have empty interiors.
        if(!parallel&&row.size()>=1+2+1){
            int alternative=sep[(choice.rank+1)%sep.size()];
            if(along(row[alternative-1])!=along(row[alternative])||choice.rank>0)b=alternative;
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
            if(x.size()!=y.size()||(x.size()==2&&(levels.size()==2||choice.rank%2))){++i;continue;}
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
            int cut=cuts[choice.rank%cuts.size()];
            return Panel{{row.begin(),row.begin()+cut},{row.begin()+cut,row.end()}};
        };
        auto x=split(a),y=split(b);
        if(across(x[0].back())>across(y[0].back()))swap(x,y);
        Point left=center({x[0].back(),y[0].back()}),right=center({x[1].front(),y[1].front()});
        auto third=[](Point z){return Point{z.x/3,z.y/3};};
        int entrance=site(third(left*2+right),true);
        if(across(x[1].front())>across(y[1].front()))swap(x[1],y[1]);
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
        int k=1+int(choice.rank%(n-1));
        OrderedSkeletons domain(n);
        auto spans=domain.at(n,k,(choice.rank/(n-1))%domain.count(n,k));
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
            if((price(alt)<price(old))!=(choice.rank%2==1)){
                auto& a=plan.links[legs[0]];auto& b=plan.links[legs[1]];
                swap(a.to,b.to);swap(a.in,b.in);
            }
        }
    }
    PortSketch(const Problem& problem,const FactoryState& placed,const PortMove& selection):
        p(problem),s(placed),choice(selection){}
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
        auto vector=center(to)-center(from);
        dir=abs(vector.x)>=abs(vector.y)?(vector.x<0?3:1):(vector.y<0?0:2);
        dir=(dir+(choice.rank/3)%4)%4;
        sortAlong(a);sortAlong(b);
        switch(choice.mode){
        case PortMove::Paired:paired(move(a),move(b));break;
        case PortMove::Ordered:ordered(a);break;
        default:sections(a,choice.mode==PortMove::Parallel);break;
        }
        reconnect();
        // Size the sockets against a *complete* feasible flow. Resolve
        // again at binding, since the cheaper grade can move the optimum.
        BeltNetwork flow(p,s,plan);
        for(int i=0;i<int(plan.devices.size());++i){
            auto& v=flow.nodes.at(~i);
            int level=1;
            for(auto& pair:{v.in,v.out})for(int j:pair)if(j>=0)level=max(level,flow.tiers[j]);
            auto& d=plan.devices[i];
            d.name=d.join()?p.hw.belts.at(level).name:distributor(level);
        }
    }
public:
    static void apply(Arrangement& d,const Mapping& m,const PortMove& move,mt19937& random){
        auto state=d.stations(m);
        PortSketch proposal(m.p,state,move);
        proposal.generate();
        d.network=std::move(proposal.plan);
        d.internal.erase(move.key);d.internal.erase(move.other);
        auto bound=d.plan(m,random,0);
        d.orient(m,[&](int id,set<int>& reverse,int local){
            auto& t=bound.tracks.at(id);
            if(t.key!=move.key&&t.key!=move.other)return;
            if((t.dir+2)%4==proposal.dir){
                reverse.insert(local);
                ranges::reverse(t.taps);t.dir=proposal.dir;
            }else reverse.erase(local);
        });
        Board board(m.p,bound);
        ExitConflicts exits;
        board.reserve(m.p,bound,&exits);
        for(int i=0;i<int(d.network.devices.size());++i)place(m.p,bound,d.network,i,board);
    }
};
} // namespace physical
