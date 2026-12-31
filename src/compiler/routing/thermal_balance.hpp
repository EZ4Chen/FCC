#pragma once
#include "placement/place.hpp"
#include "search/measure.hpp"
#include <bit>
#include <memory>

namespace physical::heating {
// Reference temperatures are fixed at the exposed pipe tiles. Equal inlet
// temperatures are required within a connected component. In degrees of
// drop from that reference, the passive pipe law is
//   F(i,j) = k * sign(dj-di) * max(0, |dj-di|-gradient).
// On a tree with one source, conservation determines every edge flow.
// On cycles / shared sources solve the monotone node balances, then check
// their physical residual independently. This is a steady-state estimate.
struct Junction {
    Point at;
    int entity,edge=-1,parent=-1,depth=0;
    vector<int> links;
    double load=0,minimum=0,through=0,drop=0;
    int served=0;
    bool source=false;
};
// Counters for ranking inside one optional facility refit. Sweep counts
// are logical; the remaining counters describe the work actually done.
struct ThermalWork {
    Duration solve{},iteration{};
    long long solves=0,multiple=0,components=0,largest=0,iterative=0,sweeps=0,unresolved=0;
    long long logical=0,updates=0,frozen=0,replayed=0,hits=0,limited=0,peakBytes=0;
    void merge(const ThermalWork& b){
        solve+=b.solve;iteration+=b.iteration;solves+=b.solves;multiple+=b.multiple;
        components+=b.components;largest=max(largest,b.largest);iterative+=b.iterative;
        sweeps+=b.sweeps;unresolved+=b.unresolved;logical+=b.logical;updates+=b.updates;
        frozen+=b.frozen;replayed+=b.replayed;hits+=b.hits;limited+=b.limited;
        peakBytes=max(peakBytes,b.peakBytes);
    }
    J report()const{
        return {{"solve_us",micros(solve)},{"iteration_us",micros(iteration)},
                {"solves",solves},{"multiple",multiple},{"components",components},{"largest",largest},
                {"iterative",iterative},{"sweeps",sweeps},{"unresolved",unresolved},
                {"logical_updates",logical},{"updates",updates},{"fixed_skips",frozen},
                {"replayed_updates",replayed},{"component_hits",hits},
                {"truncated_series",limited},{"peak_trace_bytes",peakBytes}};
    }
};

// One review, one single-source pass and at most one multi-source pass.
// Store a contiguous prefix of complete sweeps per component. A full
// buffer only ends recording; subsequent sweeps are always computable.
struct ThermalTrace {
    struct Series {
        vector<uint64_t> key;
        vector<unique_ptr<double[]>> blocks;
        size_t frames=0,perBlock=0;
        bool full=false;
        const double* read(size_t k,size_t width)const{
            if(k>=frames)return nullptr;
            return blocks[k/perBlock].get()+k%perBlock*width;
        }
    };
    vector<Series> series;
    size_t bytes=0,limit=2*1024*1024;
    double* append(Series& s,size_t width){
        if(s.full)return nullptr;
        if(!s.frames)s.perBlock=clamp<size_t>(512/width,1,16);
        if(s.frames%s.perBlock==0){
            size_t count=s.perBlock*width;
            if(count>(limit-bytes)/sizeof(double)){s.full=true;return nullptr;}
            s.blocks.emplace_back(make_unique_for_overwrite<double[]>(count));
            bytes+=count*sizeof(double);
        }
        return s.blocks.back().get()+s.frames++%s.perBlock*width;
    }
};
struct Network {
    vector<Junction> nodes;
    vector<int> order;
    const Hardware::Thermal& pipe;
    double conductance()const{return 60.*pipe.specific/4.;}
    double current(double difference)const{
        return copysign(max(0.,abs(difference)-pipe.gradient)*conductance(),difference);
    }
    double balance(const Junction& u)const{
        double net=-u.load;
        for(int j:u.links)net+=current(u.drop-nodes[j].drop);
        return net;
    }
    // Minimum roots for a connected installation, or feed from every
    // available boundary when the single-source duty cannot be carried.
    void connect(bool multiple){
        order.clear();
        for(auto& u:nodes){
            u.parent=-1;u.depth=0;u.source=false;u.drop=u.through=u.load=u.minimum=0;u.served=0;
        }
        auto seed=[&](int i){
            auto& u=nodes[i];
            u.parent=i;u.source=true;order.push_back(i);
        };
        int cursor=0;
        auto flood=[&](){
            while(cursor<int(order.size())){
                int i=order[cursor++];
                for(int j:nodes[i].links)if(nodes[j].parent<0){
                    nodes[j].parent=i;nodes[j].depth=nodes[i].depth+1;
                    order.push_back(j);
                }
            }
        };
        for(int i=0;i<int(nodes.size());++i)if(nodes[i].edge>=0&&nodes[i].parent<0){
            seed(i);
            if(!multiple)flood();
        }
        flood();
        if(nodes.size()!=order.size())throw Blocked("heat connection");
    }
    // Minimise the local convex energy exactly between consecutive
    // deadband breakpoints. At most four neighbours per cardinal pipe.
    double update(const Junction& u)const{
        array<pair<double,int>,8> events{};
        int count=0,slope=0;
        double rhs=u.load/conductance();
        for(int j:u.links){
            double z=nodes[j].drop;
            rhs+=z-pipe.gradient;++slope;
            events[count++]={z-pipe.gradient,-1};
            events[count++]={z+pipe.gradient,1};
        }
        sort(events.begin(),events.begin()+count);
        for(int i=0;i<count;++i){
            auto [z,sign]=events[i];
            if(slope&&rhs<=slope*z)return max(0.,rhs/slope);
            slope+=sign;rhs+=sign*z;
        }
        return rhs/slope;
    }
    // A component is physical connectivity, not a BFS tree: several
    // inlet trees may be part of the same passive network.
    struct Part {
        vector<int> members,variables;
        bool fixed=false;
        ThermalTrace::Series* series=nullptr;
    };
    vector<Part> partition()const{
        vector<int> owner(nodes.size(),-1);
        vector<Part> parts;
        for(int i:order){
            if(owner[i]<0){
                int id=int(parts.size());
                auto& group=parts.emplace_back().members;
                group.push_back(i);owner[i]=id;
                for(size_t j=0;j<group.size();++j)for(int v:nodes[group[j]].links)
                    if(owner[v]<0){owner[v]=id;group.push_back(v);}
            }
            if(!nodes[i].source)parts[owner[i]].variables.push_back(i);
        }
        return parts;
    }
    // Exact comparison after global load assignment and initialization.
    // Include predecessor and neighbour order, source mask, the projected
    // sweep order and floating-point bits. No tolerance-based matches.
    vector<uint64_t> identity(const Part& part)const{
        vector<uint64_t> key{bit_cast<uint64_t>(pipe.specific),bit_cast<uint64_t>(pipe.gradient),
                             part.members.size()};
        for(int i:part.members){
            auto& u=nodes[i];
            key.insert(key.end(),{uint64_t(i),uint64_t(u.at.x),uint64_t(u.at.y),uint64_t(u.edge),
                uint64_t(u.source),uint64_t(u.parent),uint64_t(u.depth),bit_cast<uint64_t>(u.load),
                bit_cast<uint64_t>(u.drop),u.links.size()});
            key.insert(key.end(),u.links.begin(),u.links.end());
        }
        key.insert(key.end(),part.variables.begin(),part.variables.end());
        return key;
    }
    void prepare(vector<Part>& parts,ThermalTrace& trace,bool multiple,ThermalWork& work)const{
        if(!multiple)trace.series.resize(parts.size());
        for(size_t j=0;j<parts.size();++j){
            auto& part=parts[j];
            if(part.variables.empty()||j>=trace.series.size())continue;
            auto& series=trace.series[j];
            if(!multiple)series.key=identity(part);
            else{
                if(!series.frames||series.key!=identity(part))continue;
                ++work.hits;
            }
            part.series=&series;
        }
    }
    void sweep(Part& part,int k,vector<double>& before,ThermalTrace& trace,bool multiple,ThermalWork& work){
        auto& ids=part.variables;
        if(ids.empty())return;
        long long count=2LL*int(ids.size());
        if(part.fixed){work.frozen+=count;return;}
        auto* series=part.series;
        const double* replay=multiple&&series?series->read(k,ids.size()):nullptr;
        for(size_t j=0;j<ids.size();++j){
            auto& u=nodes[ids[j]];
            before[j]=u.drop;
            u.drop=replay?replay[j]:update(u);
        }
        if(replay)work.replayed+=count;
        else{
            work.updates+=count;
            for(auto it=ids.rbegin();it!=ids.rend();++it)nodes[*it].drop=update(nodes[*it]);
        }
        double* dest=nullptr;
        if(!multiple&&series&&!series->full){
            dest=trace.append(*series,ids.size());
            if(!dest)++work.limited;
        }
        // Test at the end of the entire forward/reverse pair. A small
        // residual alone cannot guarantee unchanged future iterates.
        part.fixed=true;
        for(size_t j=0;j<ids.size();++j){
            double d=nodes[ids[j]].drop;
            if(dest)dest[j]=d;
            if(!isfinite(d)||bit_cast<uint64_t>(before[j])!=bit_cast<uint64_t>(d))part.fixed=false;
        }
    }
    struct Result {J inlets=J::array();double residual=0,peak=0;bool converged=true;};
    using Observe=std::function<void(const Network&,double)>;
    Result solve(ThermalTrace* trace=nullptr,bool multiple=false,ThermalWork* stats=nullptr,
                 const Observe& observe={}){
        Timer solving(stats?&stats->solve:nullptr);
        ThermalWork unused;
        auto& work=stats?*stats:unused;
        ++work.solves;
        work.multiple+=multiple;
        if(trace&&!multiple){trace->series.clear();trace->bytes=0;}
        Result out;
        for(auto& u:nodes)u.through=u.load;
        for(auto it=order.rbegin();it!=order.rend();++it){
            auto& u=nodes[*it];
            if(!u.source)nodes[u.parent].through+=u.through;
        }
        for(int i:order){
            auto& u=nodes[i];
            if(!u.source)u.drop=nodes[u.parent].drop+pipe.gradient+u.through/conductance();
        }
        auto residual=[&](){
            double error=0;
            for(auto& u:nodes)if(!u.source)error+=abs(balance(u));
            return error;
        };
        double total=0;
        for(auto& u:nodes)total+=u.load;
        const double tol=max(.001,total*1.e-7);
        out.residual=residual();
        auto parts=partition();
        work.components+=parts.size();
        int variables=0;
        for(auto& part:parts){
            work.largest=max(work.largest,static_cast<long long>(part.members.size()));
            variables+=int(part.variables.size());
        }
        if(observe)observe(*this,out.residual);
        if(out.residual>tol){
            Timer iteration(stats?&stats->iteration:nullptr);
            ++work.iterative;
            vector<double> before;
            if(trace){
                prepare(parts,*trace,multiple,work);
                before.resize(variables);
            }
            for(int k=0;out.residual>tol&&k<512;++k){
                ++work.sweeps;work.logical+=2LL*variables;
                if(trace){
                    for(auto& part:parts)sweep(part,k,before,*trace,multiple,work);
                }else{
                    work.updates+=2LL*variables;
                    for(int i:order)if(!nodes[i].source)nodes[i].drop=update(nodes[i]);
                    for(auto i=order.rbegin();i!=order.rend();++i)if(!nodes[*i].source)nodes[*i].drop=update(nodes[*i]);
                }
                // Sum individual residuals in original global node order,
                // including unchanged and replayed components.
                out.residual=residual();
                if(observe)observe(*this,out.residual);
            }
            if(trace)work.peakBytes=max(work.peakBytes,static_cast<long long>(trace->bytes));
        }
        out.converged=out.residual<=tol;
        work.unresolved+=!out.converged;
        vector<int> root(nodes.size());
        vector<double> required(nodes.size());
        for(int i:order){
            auto& u=nodes[i];
            root[i]=u.source?i:root[u.parent];
            if(!u.source)nodes[root[i]].served+=u.served;
            if(u.load>0)required[root[i]]=max(required[root[i]],u.minimum+u.drop);
            double incoming=0;
            for(int j:u.links)incoming+=max(0.,current(u.drop-nodes[j].drop));
            u.through=u.source?-balance(u):incoming;
            out.peak=max(out.peak,u.through);
        }
        // Different BFS roots of a single component share a temperature.
        for(auto& part:parts){
            auto& group=part.members;
            double minimum=0,duty=0;
            int supplies=0;
            for(size_t pos=0;pos<group.size();++pos){
                int id=group[pos];
                minimum=max(minimum,required[id]);
                duty+=nodes[id].load;supplies+=int(nodes[id].source);
            }
            // A cut at the supplied boundary is independent of numerical convergence.
            if(duty>supplies*pipe.capacity+tol)throw Blocked(Conflict::Capacity,"heat capacity");
            if(minimum>=pipe.maximum&&out.converged)throw Blocked(Conflict::Capacity,"heat capacity");
            for(int id:group)if(auto& u=nodes[id];u.source&&u.through>0)
                out.inlets.push_back({{"entity_id",u.entity},{"edge",edgeName[u.edge]},
                    {"watts",u.through},{"minimum_temperature",minimum},{"served",u.served}});
        }
        if(out.converged&&out.peak>pipe.capacity+tol)throw Blocked(Conflict::Capacity,"heat capacity");
        return out;
    }
};
}
