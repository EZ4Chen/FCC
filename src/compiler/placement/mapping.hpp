#pragma once
#include "search/state.hpp"
#include "routing/transfer.hpp"
#include "placement/beacons.hpp"
#include "placement/dependencies.hpp"
#include "placement/handoffs.hpp"
#include "routing/inputs.hpp"
#include "routing/lanes.hpp"
#include "routing/lane_pairs.hpp"
#include "routing/direct.hpp"

namespace physical {

// Mapping keeps machine identity and workload independent of the physical rows.
// Each material pin retains exactly the amount not assigned to direct arms.
struct Row {
    vector<int> devices;
    vector<int> suppliers;
    string via;
    vector<Shipment> edges;
    bool coupled()const{return !edges.empty()&&devices.size()!=suppliers.size();}
};

// Stable machine ids, never transient bank indices. A cut starts a new
// row at a device. A released sink is served by a belt instead of direct arms.
struct Topology {
    optional<set<Handoff>> handoffs;
    SiteChoices sites,directOrder;
    map<int,string> transfers,faces;
    map<int,DirectOffset> offsets;
    map<string,int> inlets;
    map<int,vector<int>> sockets;
    BeaconExclusions avoid;
    set<int> cuts,released,gathered;
    int directSink=-1;
    string directKey,feedKey;
    vector<int> feedOrder;
    bool partial=false;
    auto operator<=>(const Topology&) const = default;
};
struct Partition : Topology {
    retention::CycleRegion region;
    set<int> spaced;
    string powerPrototype;
    bool tailQuota=false,supplyTails=false,balanced=false,beaconRows=false,fluidRows=false,headerInlet=false,thermalRows=false;
    // A full pickup face can open service bays even without an explicit
    // spacing request. Both the row cache and a new pole trial use this.
    bool poleGeometry()const{return !spaced.empty()||fluidRows||beaconRows;}
    auto operator<=>(const Partition&) const = default;
};
// For a fixed set of direct commitments, redistribute only the work
// left over for a common output. Each variable is measured in crafts/s.
// At a vertex of sum x=R, 0<=x_i<=room_i at most one x_i is interior
// (otherwise perturb two in opposite directions). Filling in different
// orders reaches every vertex. Belt-only suppliers can take more work
// without exposing another inventory. Fill them first, then the largest
// remaining rooms to minimize the number of nonzero shared residuals.
struct ResidualLoads {
    struct Part {int id;double lower,room;bool shared;};
    vector<Part> parts;
    double total=0,space=0,least=numeric_limits<double>::infinity();
    void add(int id,double lower,double load,double cap){
        if(lower<=0||load<=lower||load>cap)return;
        parts.push_back({id,lower,cap-lower,true});
        total+=load-lower;
        space+=cap-lower;
        least=min(least,cap-lower);
    }
    void spare(int id,double load,double cap){
        if(load>=cap)return;
        parts.push_back({id,load,cap-load,false});
        space+=cap-load;
    }
    bool adjustable()const{return parts.size()>1&&total>eps&&space-total>eps;}
    bool reduces()const{return adjustable()&&space-least>=total;}
    void fill(const string& key,int first,SiteDomain& sites,vector<double>& load){
        ranges::stable_sort(parts,{},[](auto& v){return pair{v.shared,-v.room};});
        sites.order("residual-order:"+key,first,parts);
        double remaining=total;
        for(auto& v:parts){
            double extra=min(remaining,v.room);
            load[v.id]=v.lower+extra;
            remaining-=extra;
        }
    }
};
struct Netlist {
    vector<double> load;
    fcc::logistics::Margins byHand;
    SiteChoices compact,dedicated;
    vector<HandComponent> components;
    vector<Row> rows;
    map<string,int> consumers;
    map<string,double> carried;
    // Each internal boundary is a decision, even if the uncut mapping
    // subsequently fails. Preserve the stable ID on the right of the gap.
    vector<int> boundaries()const{
        vector<int> result,uniform;
        for(auto& row:rows)if(!row.coupled())
            for(size_t j=1;j<row.devices.size();++j){
                int previous=row.devices[j-1],id=row.devices[j];
                (abs(load[previous]-load[id])>eps?result:uniform).push_back(id);
            }
        result.insert(result.end(),uniform.begin(),uniform.end());
        return result;
    }
    vector<int> stationOrder()const{
        vector<int> ids;
        for(auto& group:components)ids.insert(ids.end(),group.devices.begin(),group.devices.end());
        for(auto& row:rows)for(size_t i=0;i<max(row.devices.size(),row.suppliers.size());++i){
            if(i<row.suppliers.size())ids.push_back(row.suppliers[i]);
            if(i<row.devices.size())ids.push_back(row.devices[i]);
        }
        return ids;
    }
    static const Pin& pin(const Problem& p,int id,const string& key){
        auto& pins=p.module(id).pins;
        auto it=ranges::find(pins,key,&Pin::key);
        require(it!=pins.end(),"unknown device pin "+key);
        return *it;
    }
    double rate(const Problem& p,int id,const string& key)const{
        double q=pin(p,id,key).amount*load[id];
        return byHand.residual(id,key,q,eps);
    }
    static bool plainItemFlow(const Problem& p,const Module& m){
        // A net amount alone does not describe a primed loop, a fluid
        // socket, or the filters on a joint product discharge.
        return !p.separate(m)&&!m.ejection&&!m.thermal&&!m.maturation&&!m.launch&&!m.landing&&
               m.draw.empty()&&m.charge.empty()&&
               ranges::none_of(m.pins,[](auto& x){return x.fluid;})&&
               ranges::count_if(m.pins,[](auto& x){return x.amount>0;})==1;
    }
    static bool transferable(const Problem& p,const Module& m){
        return plainItemFlow(p,m)&&m.squareRow()&&!p.moves.options.empty();
    }
    // The equal-row installer has a stronger contract than a graph
    // contact. Other pins of a graph vertex are obligations of its cell.
    static bool contactable(const Problem& p,const Module& m){
        return !p.moves.options.empty()&&!p.separate(m)&&!m.ejection&&!m.thermal&&
            !m.maturation&&!m.launch&&!m.landing&&m.draw.empty()&&m.charge.empty();
    }
    // Expanding the set of endpoints changes interval intersections.
    // Preserve the old intersections as a separate search coordinate.
    static auto contacts(const Problem& p,SiteDomain& order,const set<Handoff>* selected=nullptr){
        bool extended=ranges::any_of(p.modules,[&](auto& m){
            return contactable(p,m)&&!transferable(p,m)&&ranges::any_of(m.pins,[&](auto& pin){
                if(pin.fluid||!p.directMaterial(pin.key))return false;
                auto& material=p.production.material(pin.key);
                auto& peers=pin.amount>0?material.sinks:material.sources;
                return ranges::any_of(peers,[&](int i){
                    auto& port=p.production.ports.at(i);
                    if(port.external()||port.batch<=0)return false;
                    auto& other=p.modules.at(port.step);
                    return other.first!=m.first&&contactable(p,other);
                });
            });
        });
        auto eligible=extended&&order.choose({"pin-domain",0,0},2)?contactable:transferable;
        return handoffFlows(p,eligible,order,selected);
    }
    static bool variable(const Problem& p,const Module& m,const string& key){
        return m.count>=2&&m.beacon<0&&m.stochastic.empty()&&plainItemFlow(p,m)&&
               p.boundary.at(key)==0&&p.directMaterial(key);
    }
    // A count can admit a whole-row interval witness even when uniform
    // loading needs a supplementary belt at each recipient. Compare the
    // residual vector componentwise, never add rates of unrelated items.
    // This orders the two proposals; it cannot establish layout dominance.
    static bool preferWhole(const Problem& p,const Partition& rows){
        if(!rows.partial||rows.handoffs)return false;
        auto other=rows;
        other.partial=false;
        try{
            Netlist whole(p,other);
            if(whole.byHand.totals.empty())return false;
            Netlist uniform(p,rows);
            bool lower=false;
            for(auto& [key,q]:uniform.carried){
                double residual=whole.carried.at(key);
                if(residual>q+eps)return false;
                lower|=residual+eps<q;
            }
            return lower;
        }catch(const Blocked&){
            return false;
        }
    }
    // Paired contacts have their final rates here. Graph contacts can
    // still be projected onto different strokes. Unpairing returns the
    // same volume to both belt pins before station and inlet allocation.
    void residualLoads(const Problem& p,SiteDomain& sites,vector<bool>& mapped){
        set<int> isolate,adjustable;
        for(auto& m:p.modules){
            for(auto& x:m.pins)if(x.amount>0&&variable(p,m,x.key)){
                ResidualLoads work;
                for(int i=m.first;i<m.first+m.count;++i){
                    if(!mapped[i]){work.spare(i,load[i],m.cap);continue;}
                    auto it=byHand.totals.find({i,x.key});
                    if(it==byHand.totals.end()||it->second.sent<=0||rate(p,i,x.key)<=0)continue;
                    work.add(i,it->second.sent/x.amount,load[i],m.cap);
                }
                if(work.total>eps)adjustable.insert(m.first);
                SiteKey site{"residual:"+x.key,m.first,0};
                if(p.competingDraw(x.key)){
                    // A provisional assignment must end with zero shared
                    // sources, even if the work cannot be redistributed.
                    if(!sites.used.contains(site))continue;
                    isolate.insert(m.first);
                }else{
                    if(!work.adjustable())continue;
                    int mode=sites.choose(site,3);
                    if(!mode){
                        if(work.reduces()){compact[site]=1;dedicated[site]=2;}
                        continue;
                    }
                    if(mode==2)isolate.insert(m.first);
                }
                if(work.adjustable())work.fill(x.key,m.first,sites,load);
            }
        }
        if(isolate.empty()&&adjustable.empty())return;
        for(auto& row:rows)if(!row.coupled()){
            size_t keep=0;
            for(auto& f:row.edges){
                int first=p.module(f.from).first;
                // A greedy contraction is just a proposal. Any subset
                // of the remaining pairs can independently be released.
                if((isolate.contains(first)&&rate(p,f.from,f.key)>0)||
                   (adjustable.contains(first)&&sites.choose({"unpair:"+f.key,f.from,f.to},2))){
                    byHand.adjust(f,-f.rate);
                    carried.at(f.key)+=f.rate;
                    mapped[f.from]=mapped[f.to]=false;
                    continue;
                }
                row.suppliers[keep]=f.from;row.devices[keep]=f.to;
                if(&f!=&row.edges[keep])row.edges[keep]=move(f);
                ++keep;
            }
            row.edges.resize(keep);row.devices.resize(keep);row.suppliers.resize(keep);
        }
        erase_if(rows,[](auto& row){return row.edges.empty();});
    }
    // A catalyst appears on two sockets of the same machine. The net
    // identifies the shared pipe, the socket identifies the signed flow.
    double fluidRate(const Problem& p,int id,const Pin& face)const{
        auto& pins=p.module(id).pins;
        auto it=ranges::find_if(pins,[&](const Pin& t){
            return t.fluid&&t.slot==face.slot&&t.key==face.key;
        });
        require(it!=pins.end(),"unknown fluid socket "+face.key);
        return it->amount*load[id];
    }
    // Walk the two ordered supply/demand intervals. Each non-empty
    // intersection becomes one transfer, including both sides of a
    // producer split. Independent connected components can move separately.
    bool connectRows(const Problem& p,const Module& source,const Module& sink,const string& key){
        if(source.count==sink.count||consumers.at(key)!=sink.count||
           source.size!=sink.size||source.pins.size()-1>2||sink.pins.size()-1>2||
           !source.draw.empty()||!sink.draw.empty()||!source.charge.empty()||!sink.charge.empty())return false;
        for(auto* mod:{&source,&sink})for(auto& pin:mod->pins)if(pin.fluid)return false;
        int parts=gcd(source.count,sink.count),n=source.count/parts,m=sink.count/parts;
        if(max(n,m)>p.limit)return false;
        double supply=rate(p,source.first,key),demand=-rate(p,sink.first,key);
        if(abs(n*supply-m*demand)>eps||min(supply,demand)>p.moves.upper+eps)return false;
        for(int part=0;part<parts;++part){
            Row row{{},{},key};
            for(int i=0;i<n;++i)row.suppliers.push_back(source.first+part*n+i);
            for(int j=0;j<m;++j)row.devices.push_back(sink.first+part*m+j);
            int i=0,j=0;
            while(i<n&&j<m){
                double a=(i+1)*supply,b=(j+1)*demand;
                double amount=min(a,b)-max(i*supply,j*demand);
                require(amount>eps,"empty direct connection");
                row.edges.push_back({key,row.suppliers[i],row.devices[j],amount});
                if(a<=b+eps)++i;
                if(b<=a+eps)++j;
            }
            rows.push_back(move(row));
        }
        return true;
    }
    void pairRows(const Problem& p,const Partition& choice,vector<bool>& mapped,SiteDomain& sites){
        // Only the adjacent-row proposal assumes the one-tile aisle.
        // General contacts use the complete measured stroke domain.
        if(p.hw.limit(1)<=0)return;
        // Pair a wide, internal stream before committing to a belt count.
        // Each supplier row has a lower bound from the capacity of its remaining
        // devices and an upper bound from both machines in each pair.
        vector<const Module*> priority;
        for(auto& mod:p.modules)priority.push_back(&mod);
        if(choice.directSink>=0){
            auto first=ranges::find_if(priority,[&](auto m){return m->first==choice.directSink;});
            require(first!=priority.end(),"unknown direct receiver");
            rotate(priority.begin(),first,first+1);
        }
        for(auto* receiver:priority){
            auto& sink=*receiver;
            if(!transferable(p,sink)||mapped[sink.first]||choice.released.contains(sink.first))continue;
            for(auto& x:sink.pins){
                if(sink.first==choice.directSink&&x.key!=choice.directKey)continue;
                double need=-x.amount*sink.crafts;
                if(need<=eps||x.fluid||!p.directMaterial(x.key))continue;
                struct Source {const Module* m; double unit; int n; double lo,hi;};
                vector<Source> src;
                int total=0;
                // A material gives the complete source domain, not a chosen
                // pairing. Only this particular direct proposal needs a
                // plain single-product source with no return withdrawal.
                for(int id:p.production.material(x.key).sources){
                    const auto& port=p.production.ports[id];
                    if(port.external()||port.batch<=0)continue;
                    const auto& a=p.modules[port.step];
                    if(a.first==sink.first||!transferable(p,a)||(!choice.partial&&mapped[a.first]))continue;
                    src.push_back({&a,port.batch,0,0,0});total+=a.count;
                }
                if(src.empty())continue;
                if(src.size()==1&&!mapped[src.front().m->first]&&
                   (!choice.partial||min(total,sink.count)==1)&&connectRows(p,*src.front().m,sink,x.key)){
                    for(auto m:{src.front().m,&sink})fill_n(mapped.begin()+m->first,m->count,true);
                    carried[x.key]-=need;
                    break;
                }
                if(choice.partial){
                    // Do not resize a machine to force an integral ratio.
                    // Pair free stations, leaving the actual difference on
                    // either pin for the common supply/demand allocator.
                    // A hand and a belt pulling from the same inventory
                    // cannot enforce a ratio. Keep competing users on a
                    // measurable feed when a user can draw above its share.
                    const bool competing=p.competingDraw(x.key);
                    int j=sink.first;
                    for(auto& a:src){
                        Row r{{},{},x.key};
                        double peak=p.moves.peak(p.hw.stackCap(x.key),a.m->filtered.contains(x.key));
                        if(peak<=eps)continue;
                        for(int i=a.m->first;i<a.m->first+a.m->count&&j<sink.first+sink.count;++i){
                            if(mapped[i])continue;
                            double supply=a.unit*load[i],withdrawal=-x.amount*load[j];
                            double matched=min(supply,withdrawal);
                            double amount=min(matched,peak);
                            // Adjacent rows have at most one shared column per
                            // cell on the shorter face. For this proposal use
                            // as many bases as still leave a belt residual.
                            // Each smaller envelope remains a separate choice.
                            if(!competing&&matched>peak+eps){
                                int n=min(a.m->size,sink.size);
                                while(n>1&&peak*n+eps>=matched)--n;
                                n-=sites.choose({"parallel:"+x.key,i,j},n);
                                amount=min(matched,n*peak);
                            }
                            if(amount<=eps)continue;
                            if(competing&&!fcc::rates::atMost(supply,amount)){
                                if(!variable(p,*a.m,x.key))continue;
                                SiteKey site{"residual:"+x.key,a.m->first,0};
                                if(!sites.choose(site,2)){
                                    if(a.m->cap-amount/a.unit<=a.m->cap*a.m->count-a.m->crafts)
                                        dedicated[site]=1;
                                    continue;
                                }
                            }
                            r.edges.push_back({x.key,i,j,amount});
                            r.suppliers.push_back(i);r.devices.push_back(j);
                            mapped[i]=true;mapped[j++]=true;
                            carried[x.key]-=amount;
                        }
                        if(!r.edges.empty())rows.push_back(move(r));
                    }
                    if(j!=sink.first)break;
                    continue;
                }
                if(total<sink.count)continue;
                // The unmatched producers can carry the external share.
                // The interval below enforces their actual remaining capacity.
                if(need<=p.hw.lane(x.key)+eps&&p.boundary.at(x.key)==0&&
                   (total!=sink.count||consumers.at(x.key)!=sink.count))continue;
                int left=sink.count;
                for(auto& a:src){a.n=sink.count*a.m->count/total;left-=a.n;}
                stable_sort(src.begin(),src.end(),[&](auto& a,auto& b){
                    return sink.count*a.m->count%total>sink.count*b.m->count%total;
                });
                for(int i=0;i<left;i++)++src[i].n;
                double lo=0,hi=0;
                bool ok=true;
                for(auto& a:src){
                    double available=a.m->crafts*a.unit,cap=a.unit*a.m->cap;
                    a.lo=max(0.,available-(a.m->count-a.n)*cap);
                    a.hi=min(available,a.n*min({cap,-x.amount*sink.cap,p.moves.upper}));
                    if(a.lo>a.hi+eps)ok=false;
                    lo+=a.lo;hi+=a.hi;
                }
                if(!ok||need<lo-eps||need>hi+eps)continue;
                double t=hi-lo>eps?clamp((need-lo)/(hi-lo),0.,1.):0;
                auto flow=[&](auto& a){return a.lo+(a.hi-a.lo)*t;};
                for(auto& a:src)if((a.n&&flow(a)<eps)||
                    (a.n<a.m->count&&a.m->crafts*a.unit-flow(a)<eps))ok=false;
                if(!ok)continue;
                int j=sink.first;
                for(auto& a:src){
                    Row r{{},{},x.key};
                    double q=flow(a);
                    for(int k=0;k<a.m->count;++k){
                        int i=a.m->first+k;
                        if(k>=a.n){load[i]=(a.m->crafts-q/a.unit)/(a.m->count-a.n);continue;}
                        load[i]=q/(a.unit*a.n);load[j]=q/(-x.amount*a.n);
                        mapped[i]=mapped[j]=true;
                        r.edges.push_back({x.key,i,j,q/a.n});
                        r.devices.push_back(j++);r.suppliers.push_back(i);
                    }
                    if(!r.edges.empty())rows.push_back(move(r));
                }
                carried[x.key]-=need;
                break;
            }
        }
        if(choice.directSink>=0&&(rows.empty()||rows.front().via!=choice.directKey||
           rows.front().devices.front()!=choice.directSink))throw Blocked("direct transfer unavailable",-1,choice.directKey);
    }
    explicit Netlist(const Problem& p,const Partition& choice={},SiteDomain* sites=nullptr){
        for(auto& m:p.modules){
            load.insert(load.end(),m.count,m.crafts/m.count);
            for(auto& [key,_]:m.draw)consumers[key]+=m.count;
            for(auto& x:m.pins)if(x.amount<0){
                if(!m.draw.contains(x.key))consumers[x.key]+=m.count;
                if(!x.fluid&&(p.boundary.at(x.key)==0||p.directMaterial(x.key))){
                    // Count a delivery exactly once, regardless of fan-out.
                    auto it=carried.try_emplace(x.key,-p.boundary.at(x.key)).first;
                    it->second-=x.amount*m.crafts;
                }
            }
        }
        vector<bool> mapped(p.owner.size());
        SiteDomain local;
        if(!sites){local.requested=choice.sites;sites=&local;}
        if(choice.handoffs){
            require(choice.directSink<0&&!choice.partial&&choice.released.empty(),"conflicting direct decisions");
            SiteDomain order{choice.directOrder};
            auto flows=contacts(p,order,&*choice.handoffs);
            require(order.used==choice.directOrder,"invalid direct endpoint order");
            components=handoffComponents(p,flows,*choice.handoffs,mapped);
            for(auto& group:components){
                group.extend(*sites,[&](int id,const string& key){return abs(pin(p,id,key).amount)*load[id];});
                for(auto& edge:group.flows){
                    carried[edge.key]-=edge.rate;
                    byHand.adjust(edge,edge.rate);
                }
            }
        }else{
            require(choice.directOrder.empty(),"missing direct edges");
            pairRows(p,choice,mapped,*sites);
            for(auto& row:rows)for(auto& edge:row.edges)byHand.adjust(edge,edge.rate);
            if(choice.partial&&!byHand.totals.empty())residualLoads(p,*sites,mapped);
        }
        // If only the last machine needs a fractional load, one meter can
        // enforce the whole delivery rate. Direct pairs already have per-arm
        // assignments. Keep their allocation and all Planner totals intact.
        if(choice.tailQuota){
            require(p.quota,"tail metering requires delivery pacing");
            for(auto& m:p.modules){
                double tail=m.crafts-(m.count-1)*m.cap;
                if(m.count<2||tail<=eps||tail>=m.cap-eps)continue;
                if(!ranges::any_of(m.pins,[&](auto& pin){
                    return pin.amount>0&&p.boundary.at(pin.key)<0;
                }))continue;
                auto first=mapped.begin()+m.first;
                if(find(first,first+m.count,true)!=first+m.count)continue;
                fill_n(load.begin()+m.first,m.count-1,m.cap);
                load[m.first+m.count-1]=tail;
            }
        }
        // A uniform residual load can hide an exact split across whole
        // suppliers. Concentrate the spare capacity on one free machine
        // of the same operation. Never redistribute a direct commitment.
        if(choice.supplyTails)for(auto& m:p.modules){
            if(m.count<2||m.beacon>=0||!plainItemFlow(p,m))continue;
            if(!ranges::any_of(m.pins,[&](const Pin& x){
                return x.amount>0&&p.boundary.at(x.key)==0&&p.feeds.contains(x.key)&&!p.retention.contains(x.key);
            }))continue;
            vector<int> available;
            double total=0;
            for(int i=m.first;i<m.first+m.count;++i)if(!mapped[i]){
                available.push_back(i);
                total+=load[i];
            }
            if(available.size()<2)continue;
            double tail=total-(available.size()-1)*m.cap;
            if(tail<=eps||tail>=m.cap-eps)continue;
            for(int id:available)load[id]=m.cap;
            load[available.back()]=tail;
        }
        InletPlan::loadTails(p,mapped,load,choice.inlets);
        // Coalesce equal physical interfaces even when speed or productivity
        // differs. Retain each original device's load and per-craft quantities.
        map<vector<string>,int> types;
        for(int i=0;i<int(mapped.size());i++)if(!mapped[i]){
            auto& m=p.module(i);
            vector<string> sig{m.name,m.recipe};
            for(auto& x:m.pins)sig.push_back((x.amount<0?"-":"+")+x.key+
                                            (x.fluid?to_string(x.slot):""));
            if(p.sortQualities)for(auto& [item,parts]:m.rolls)
                for(auto& [grade,_]:parts)sig.push_back("quality:"+item+"/"+grade);
            sort(sig.begin()+2,sig.end());
            if(m.beacon>=0)sig.push_back("beacon:"+to_string(m.beacon)+"/"+to_string(m.beaconCount));
            auto [it,inserted]=types.try_emplace(sig,int(rows.size()));
            if(inserted)rows.emplace_back();
            rows[it->second].devices.push_back(i);
        }
    }
};

struct Pose {
    Point pos{};
    int turn=0;
    set<int> reverse;
    bool operator==(const Pose&) const = default;
};
struct Bank {
    Point size{};
    vector<Point> serviceStrip;
    vector<pair<int,Machine>> devices;
    vector<Asset> assets;
    vector<Track> tracks;
    vector<Direct> direct;
    vector<SortingStage> sorters;
    Collection collection;
    vector<Tap> deposits;
    vector<ChargeSite> charges;
    const Machine& device(int id)const{
        auto it=ranges::find(devices,id,&pair<int,Machine>::first);
        require(it!=devices.end(),"machine outside bank");
        return it->second;
    }
    // Two independently fed rows can face the same strip of towers.
    // Intersect only identical tower footprints, never move a tap through
    // a beacon. Assignment, routing and power are recomputed for the pair.
    bool shareEdge(const Problem& p,const Bank& next,bool rotate){
        if(p.beacons.empty()||devices.empty()||next.devices.empty()||
           !charges.empty()||!next.charges.empty()||!deposits.empty()||!next.deposits.empty())return false;
        int type=p.module(next.devices.front().first).beacon;
        if(type<0||!ranges::is_partitioned(next.assets,[](auto& a){return a.beacon<0;}))return false;
        int side=p.beacons[type].side;
        auto edge=[&](const Bank& b,bool right){
            set<pair<int,int>> strip;
            auto inside=[&](int x,int z=1){return right?x+z>b.size.x-side:x<side;};
            for(auto& [id,m]:b.devices)if(inside(m.origin.x,p.module(id).extent(m.turn).x))return decltype(strip){};
            for(auto q:b.serviceStrip)if(inside(q.x))return decltype(strip){};
            for(auto& a:b.assets)if(inside(a.p.x,p.hw.side(a.name))){
                if(a.beacon<0||p.hw.side(a.name)!=side||a.p.x!=(right?b.size.x-side:0))return decltype(strip){};
                strip.emplace(a.p.y,a.beacon);
            }
            for(auto& t:b.tracks){
                for(auto& u:t.taps)if(inside(u.p.x))return decltype(strip){};
                for(auto q:t.manifold)if(inside(q.x))return decltype(strip){};
                if(t.mate>=0&&t.inletLane<0&&inside(t.feed.x))return decltype(strip){};
                if(t.dir>=0&&!t.taps.empty()&&
                   (inside((t.taps.front().p-delta[t.dir]).x)||inside((t.taps.back().p+delta[t.dir]).x)))
                    return decltype(strip){};
            }
            return strip;
        };
        // Evaluate the actual four edges, including head-to-head rows.
        // Prefer the largest shared strip, then the shorter enclosing side.
        // A join changes neither the arm strokes nor the row flow contract.
        optional<Bank> best;
        pair<int,int> saving{};
        int turns=rotate?4:1;
        for(int a=0;a<turns;++a){
            Bank first;
            first.append(p,*this,{{},a});
            auto row=edge(first,true);
            if(row.empty())continue;
            for(int b=0;b<turns;++b){
                if(first.size.y!=next.box(b).y)continue;
                Bank other;
                other.append(p,next,{{},b});
                if(edge(other,false)!=row)continue;
                int width=first.size.x+other.size.x-side;
                auto score=pair{int(row.size()),-max(width,first.size.y)};
                if(score<=saving)continue;
                saving=score;
                best=first;
                best->append(p,other,{{first.size.x-side,0}},true);
            }
        }
        if(!best)return false;
        *this=move(*best);
        return true;
    }
    Point box(int turn)const{return (turn%2!=0)?Point{size.y,size.x}:size;}
    Point position(const Pose& pose,Point q)const{
        return pose.pos+rotateBy(q,pose.turn)-corner(size,pose.turn);
    }
    Asset placed(const Problem& p,Asset a,const Pose& pose)const{
        int side=p.hw.side(a.name);
        Point original=a.p;
        a.p=position(pose,a.p)+corner({side,side},pose.turn);
        if(p.hw.twoTiles(a.name)){
            Point tail=position(pose,secondCell(original,a.dir));
            a.p={min(a.p.x,tail.x),min(a.p.y,tail.y)};
        }
        a.dir=(a.dir+pose.turn)%4;
        a.stroke=a.stroke.rotate(pose.turn);
        return a;
    }
    Machine placed(const Problem& p,int id,const Machine& m,const Pose& pose)const{
        auto extent=p.module(id).extent(m.turn);
        return {position(pose,m.origin)+corner(extent,pose.turn),(m.turn+pose.turn)%4,m.load,m.hits};
    }
    Track placed(Track t,const Pose& pose,int offset,int first)const{
        if(t.dir>=0){
            if(t.mate>=0){
                t.mate+=first;
                if(t.inletLane<0){t.feed=position(pose,t.feed);t.entry=(t.entry+pose.turn)%4;}
            }
            t.dir=(t.dir+pose.turn)%4;
        }
        if(t.mate<0&&t.entry>=0)t.entry=(t.entry+pose.turn)%4;
        for(auto& tap:t.taps){
            tap.p=position(pose,tap.p);
            if(tap.arm>=0)tap.arm+=offset;
            if(tap.chest>=0)tap.chest+=offset;
            if(tap.buffer>=0)tap.buffer+=offset;
            if(tap.relay>=0)tap.relay+=offset;
            if(tap.sorted>=0)tap.sorted+=offset;
        }
        for(auto& q:t.manifold)q=position(pose,q);
        t.bypass=rotateBy(t.bypass,pose.turn);
        return t;
    }
    void append(const Problem& p,const Bank& next,Pose pose,bool sharedEdge=false){
        for(auto q:next.serviceStrip)serviceStrip.push_back(next.position(pose,q));
        int offset=int(assets.size()),first=int(tracks.size());
        for(auto drop:next.deposits){
            drop.p=next.position(pose,drop.p);
            drop.chest+=offset;drop.arm+=offset;
            deposits.push_back(move(drop));
        }
        for(auto& [id,m]:next.devices)devices.emplace_back(id,next.placed(p,id,m,pose));
        // Towers follow all indexed arms, so removing an identical edge
        // tower leaves every track and direct transfer index intact.
        for(auto& a:next.assets)if(!(sharedEdge&&a.beacon>=0&&a.p.x==0))
            assets.push_back(next.placed(p,a,pose));
        for(auto d:next.direct){d.arm+=offset;direct.push_back(move(d));}
        for(auto& stage:next.sorters)sorters.push_back(stage.shifted(offset));
        collection.append(next.collection,offset);
        for(auto site:next.charges){
            for(auto& a:site.equipment)a=next.placed(p,move(a),pose);
            charges.push_back(move(site));
        }
        for(auto& t:next.tracks)tracks.push_back(next.placed(t,pose,offset,first));
        auto end=pose.pos+next.box(pose.turn);
        size={max(size.x,end.x),max(size.y,end.y)};
    }
    void bind(const Problem& p,FactoryState& s,int group,const Pose& pose)const{
        for(auto q:serviceStrip)s.serviceStrip.push_back(position(pose,q));
        for(auto& [id,m]:devices){
            s.machines[id]=placed(p,id,m,pose);
            s.machines[id].bank=group;
        }
        int offset=int(s.assets.size()),first=int(s.tracks.size());
        for(auto& a:assets){
            s.assets.push_back(placed(p,a,pose));
            s.assets.back().bank=group;
        }
        for(auto a:direct){a.arm+=offset;s.direct.push_back(move(a));}
        for(auto& stage:sorters)s.sorters.push_back(stage.shifted(offset));
        s.collection.append(collection,offset);
        for(auto drop:deposits){
            drop.p=position(pose,drop.p);
            drop.chest+=offset;drop.arm+=offset;
            s.deposits.push_back(drop);
        }
        for(auto& t:tracks){
            s.tracks.push_back(placed(t,pose,offset,first));
            s.tracks.back().group=group;
        }
    }
};

// Put a service strip between complete machines. The distance to
// consecutive strips is bounded by the supply width of a pole.
struct SupplySpacing {
    int first,pitch,width;
    SupplySpacing(const Hardware& hw,int size,int count,const string& prototype={}){
        auto& pole=*ranges::max_element(hw.supply(prototype),{},&Hardware::Pole::radius);
        // Only the covered tiles outside the pole can host consumers.
        int reach=max(0,int(floor(pole.radius-(pole.size-1)*.5+eps)));
        int span=max(1,2*(reach/size));
        int strips=(count+span-1)/span;
        pitch=(count+strips-1)/strips;
        first=max(1,pitch/2);
        width=pole.size;
    }
    // A one-tile service aisle between adjacent footprints gives a
    // cardinal pipe a path to both rows, independent of power pole pitch.
    void heatAisles(){first=pitch=width=1;}
    int offset(int machine)const{
        return machine<first?0:width*(1+(machine-first)/pitch);
    }
};

struct Mapping {
    // Only a non-default socket assignment needs a private view. All
    // placement, flow checks and replay must see that same set of boxes.
    static unique_ptr<Problem> bindPorts(const Problem& base,const Partition& choice){
        if(choice.sockets.empty())return {};
        auto selected=make_unique<Problem>(base);
        for(auto& [id,slots]:choice.sockets){
            require(id>=0&&id<int(base.owner.size()),"unknown fluid machine");
            auto& m=selected->modules[base.owner[id]];
            require(id==m.first&&slots.size()==m.candidates.size()&&slots!=m.slots()&&
                    m.match(slots)==slots,"invalid fluid socket assignment");
            m.bind(slots);
        }
        return selected;
    }
    unique_ptr<Problem> selectedPorts;
    const Problem& p;
    SiteDomain siteDomain;
    struct Bundle {string a,b;bool one;};
    map<int,vector<Bundle>> laneOffers;
    Netlist graph;
    InletPlan feeds;
    DirectSites direct;
    vector<Bank> banks;
    vector<Collection::Link> streams;
    // Build from the remaining taps, after assigning direct hands. A pair
    // already joined in one bank is indivisible in this placement problem.
    Dependencies dependencies(const FactoryState* installed=nullptr,bool prospective=true)const{
        using Pin=Dependencies::Pin;
        Dependencies g(banks.size());
        map<string,vector<Pin>> nets;
        map<pair<string,int>,vector<Pin>> inlets;
        for(int i=0,id=0;i<int(banks.size());++i)for(auto& t:banks[i].tracks){
            int ordinal=0;
            for(auto& u:t.taps){
                Pin tap{i,id,u.amount,ordinal++};
                nets[t.key].push_back(tap);
                if(t.inletGroup>=0)inlets[{t.key,t.inletGroup}].push_back(tap);
            }
            ++id;
        }
        // Before routing, keep potential competition open. After routing,
        // split it at actual supply cuts. A local controller is never a
        // rigid link, even when its input is shared by several banks.
        if(p.signalMode!="none"&&(!p.reserves.empty()||!p.retention.empty()||!p.localFuel.empty()||
                                 !p.primingFluids.empty()||p.requester||!p.feeds.empty()||p.quota)){
            using Role=Dependencies::Role;
            auto control=Dependencies::Kind::Control;
            vector<int> owner(p.owner.size(),-1);
            for(int i=0;i<int(banks.size());++i)for(auto& [id,_]:banks[i].devices)owner.at(id)=i;
            int first=int(owner.size())+1;
            for(int k=0;k<int(p.reserves.size());++k){
                auto& rule=p.reserves[k];
                vector<Pin> pins;
                for(auto& pin:nets[rule.fluid])if(pin.flow>0)
                    pins.push_back({pin.bank,pin.track,0,pin.tap,Role::Source});
                int tank=installed&&k<int(installed->tanks.size())?first+installed->tanks[k]:0;
                pins.push_back({-1,-1,0,-1,Role::Reader,tank});
                for(int id:rule.consumers)pins.push_back({owner.at(id),-1,0,-1,Role::Actuator,id+1});
                g.add(control,rule.fluid,move(pins));
            }
            auto terminals=[&](const string& key,bool external){
                vector<Pin> pins=nets[key];
                for(auto& pin:pins){
                    pin.role=pin.flow>0?Role::Source:Role::Actuator;
                    pin.flow=0;
                }
                g.add(control,key,move(pins),external);
            };
            for(auto& [key,rule]:p.retention)if(!rule.fluid)terminals(key,true);
            for(auto& [key,_]:p.localFuel)terminals(key,true);
            for(auto& [key,_]:p.primingFluids)terminals(key,true);
            if(p.requester)for(auto& module:p.modules)for(auto& [key,_]:module.charge)
                for(int id=module.first;id<module.first+module.count;++id)
                    g.add(control,key,{{owner.at(id),-1,0,-1,Role::Actuator,id+1}},true);
            if(installed){
                for(auto& [id,v]:installed->controls)if(v.pulses>0)
                    g.add(control,p.module(id).key,{{owner.at(id),-1,0,-1,Role::Reader,id+1},
                                                   {owner.at(id),-1,0,-1,Role::Actuator,id+1}},true);
                for(auto& line:installed->circuits)if(p.feeds.contains(line.key)&&!p.retention.contains(line.key)){
                    set<fcc::sharing::Claim> groups;
                    vector<Pin> pins;
                    auto& consumers=p.feeds.at(line.key);
                    if(line.output>0)groups.insert(fcc::sharing::Delivery{line.key});
                    for(int i:line.tracks){
                        auto& track=installed->tracks.at(i);
                        for(int j=0;j<int(track.taps.size());++j){
                            auto& t=track.taps[j];
                            if(t.chest>=0)groups.insert(fcc::sharing::Delivery{line.key});
                            if(t.machine<0)continue;
                            if(t.amount<0){
                                auto use=consumers.find(p.owner.at(t.machine));
                                if(use==consumers.end())continue;
                                groups.insert(installed->serving(t.machine,use->second));
                            }
                            int entity=t.arm>=0?first+t.arm:t.machine+1;
                            pins.push_back({owner.at(t.machine),i,0,j,t.amount>0?Role::Source:Role::Actuator,entity});
                        }
                    }
                    if(groups.size()>1)g.add(control,line.key,move(pins),line.input>0||line.output>0);
                }
            }else if(prospective){
                for(int id:p.deliveryLimits)
                    g.add(control,p.module(id).key,{{owner.at(id),-1,0,-1,Role::Reader,id+1},
                                                   {owner.at(id),-1,0,-1,Role::Actuator,id+1}},true);
                for(auto& [key,_]:p.feeds)if(!p.retention.contains(key))terminals(key,false);
            }
        }
        for(auto& [key,pins]:nets)
            g.add(Dependencies::Kind::Material,key,move(pins),p.boundary.contains(key)&&abs(p.boundary.at(key))>eps);
        for(auto& [port,pins]:inlets)g.add(Dependencies::Kind::Inlet,port.first,move(pins),true);
        for(auto& link:streams)g.add(Dependencies::Kind::Collection,{},{{link.src},{link.dst}});
        return g;
    }
    int clearance;
    bool balanced;
    map<int,string> requested,transfers,faces;
    map<int,DirectOffset> requestedOffsets,offsets;
    set<int> proposedOffsets;
    vector<Alternative> alternatives;
    using CoverSite=tuple<int,int,int>;
    // A different exact cover must omit at least one selected footprint.
    // Exclude it relative to a receiver, so a moved bank keeps the same
    // decision. Re-solving after each exclusion exposes further siblings.
    vector<CoverSite> towerChoices()const{
        vector<CoverSite> choices;
        if(p.beacons.empty())return choices;
        for(auto& b:banks)for(auto& a:b.assets)if(a.beacon>=0){
            auto& tower=p.beacons[a.beacon];
            for(auto& [id,machine]:b.devices){
                auto& m=p.module(id);
                if(m.beacon!=a.beacon||!illuminates(a.p,tower,machine.origin,m.extent(machine.turn)))continue;
                auto offset=a.p-machine.origin;
                choices.emplace_back(id,offset.x,offset.y);
                break;
            }
        }
        return choices;
    }
    // Splitting a row into single machines cannot resolve an overloaded
    // station. The same belt cut then determines how many faces it needs.
    double stationCapacity(const string& key)const{
        return p.boundary.at(key)>0?p.hw.capacity(key,p.maxTier,true):p.hw.lane(key);
    }
    // With no supply headroom, parallel transfers must keep small batches
    // moving on both sides of a receiver. Only use free bases for this
    // cadence. Two items fit the swing window without extra belt advance.
    int faceHands(int id,const string& key,double q,const Hardware::Pick& pick,int slots)const{
        int count=pick.taps(q);
        if(count<slots&&!pick.stack&&!p.tightInputs.empty()&&
           (q<0?p.tightInputs.contains(key):p.outgoing(key)>eps&&ranges::any_of(p.module(id).pins,[&](const Pin& pin){
               return pin.amount<0&&p.tightInputs.contains(pin.key);
           }))){
            double batch=pick.arm->swings*min(2,p.hw.hand(*pick.arm,key));
            count=max(count,int(ceil((abs(q)-eps)/batch)));
        }
        return min(slots,count);
    }
    void portChoices(const Problem& base){
        for(auto& m:p.modules){
            if(m.candidates.empty())continue;
            auto current=m.slots();
            auto original=base.module(m.first).slots();
            set<vector<int>> seen;
            for(int i=0;i<int(m.candidates.size());++i)for(int j:m.candidates[i]){
                if(m.ports[j].slot==current[i])continue;
                auto preferred=current;
                preferred[i]=m.ports[j].slot;
                auto next=m.match(move(preferred),i);
                if(next.empty()||!seen.insert(next).second)continue;
                if(next==original)next.clear();
                alternatives.push_back({m.first,{},Alternative::Sockets,move(next)});
            }
        }
    }
    // The first choice is a starting point. Keep other ways to serve the
    // same device available to a separate, fully routed search branch.
    string transfer(int id,const vector<string>& modes){
        if(modes.size()==1)return modes.front();
        // A specific machine-side decision fully identifies the local path.
        if(auto it=transfers.find(id);it!=transfers.end()&&it->second=="local")transfers.erase(it);
        auto it=requested.find(id);
        auto& selected=it==requested.end()?modes.front():it->second;
        if(ranges::find(modes,selected)==modes.end())throw Blocked(Conflict::Interface,"unavailable transfer",-1,p.module(id).key);
        if(transfers.emplace(id,selected).second){
            // Visit the other local paths before changing the whole feed.
            // In a single-start budget there may be only one remap.
            auto pos=ranges::find_if(alternatives,[&](auto& option){return option.first==id;});
            for(auto& mode:modes)if(mode!=selected)pos=next(alternatives.emplace(pos,id,mode));
        }
        return selected;
    }
    vector<int> pairBeacons(int depth,const Partition& choice);
    // The receiving row must have a single internal fluid demand. The
    // actual face, temperature, stage count and clearance are checked later.
    static bool fluidReceiver(const Problem& p,const Module& m){
        if(m.pins.size()!=1||m.beacon>=0||!m.draw.empty()||!m.charge.empty())return false;
        auto& in=m.pins.front();
        return in.fluid&&in.amount<0&&p.boundary.at(in.key)==0&&!p.retention.contains(in.key)&&
               !p.primingFluids.contains(in.key)&&ranges::none_of(p.reserves,[&](auto& r){return r.fluid==in.key;});
    }
    void pairFluids(vector<int>& paired,int depth,const Partition& choice);
    optional<Bank> recycleRow(const Row& row,int first,int n,bool narrow)const;
    Bank discharge(int id);
    bool collect(const Row& row,int depth,const Partition& choice,bool opposed);
    optional<Bank> relayColumns(int id,const vector<string>& keys)const;
    optional<Bank> stageTransfers(int id,const vector<string>& keys)const;
    void addCharge(Bank& b,int id,const string& key,int amount,int f,Point hand,Point box,Point marker,Point end)const{
        const Hardware::Arm* arm=nullptr;
        for(auto& a:p.hw.arms)if(!a.full&&a.covers(1)&&a.filters>0&&(!p.requester||a.wire>=sqrt(1.25))){
            if(!arm||tuple{a.cost(),a.name}<tuple{arm->cost(),arm->name})arm=&a;
        }
        require(arm!=nullptr,"startup requires a filtered inserter with enough circuit reach");
        Asset sign{marker,p.hw.marker,f,0,key};
        if(p.requester){
            sign={{min(marker.x,end.x),min(marker.y,end.y)},p.hw.decider,f,0,key};
        }
        b.charges.push_back({id,amount,key,{Asset::straight(hand,{arm,1},f,key,1),
                                          Asset{box,p.starterBox(),0,0,key},move(sign)}});
    }
    // A thermal row has a continuous steam side. The perpendicular
    // water taps sit between boilers, with fuel delivered from behind.
    // Coordinates always refer to the actual, unrotated fluid boxes.
    Bank thermalRow(const Row& row,int first,int count)const{
        auto& m=p.module(row.devices[first]);
        bool boiler=!m.fuel.empty()||m.heatSocket.has_value();
        auto dim=m.dimensions;
        int pitch=dim.x+int(boiler);
        Bank b;
        b.size={pitch*count+int(boiler),dim.y+(m.heatSocket?2:boiler?3:1)};
        int top=0;
        for(auto& pin:m.pins)if(pin.fluid){
            auto q=m.face(pin.slot,0);
            if(q.y<0)top=1;
            if(boiler?(pin.amount>0?q.y!=-1:q.x!=-1&&q.x!=dim.x):(q.y!=-1&&q.y!=dim.y))
                throw Blocked("unsupported thermal port arrangement",-1,pin.key);
        }
        for(int j=0;j<count;++j){
            int id=row.devices[first+j];
            auto pos=Point{pitch*j+int(boiler),top};
            b.devices.push_back({id,{pos,0,graph.load[id]}});
            if(m.heatSocket)b.assets.push_back({pos+*m.heatSocket,p.hw.thermal.begin()->first,0,0,{}});
        }
        for(auto& pin:m.pins){
            auto& t=b.tracks.emplace_back(Track{pin.key,-1,pin.fluid?-1:1,0,{}});
            for(auto& [id,d]:b.devices){
                if(pin.fluid){
                    auto q=d.origin+m.face(pin.slot,0);
                    t.taps.push_back({id,q,graph.fluidRate(p,id,pin),-1});
                }else{
                    auto arm=d.origin+Point{dim.x/2,dim.y};
                    double q=graph.rate(p,id,pin.key);
                    t.taps.push_back({id,arm+delta[2],q,int(b.assets.size())});
                    b.assets.push_back(Asset::straight(arm,p.hw.pick(pin.key,q,1),2,pin.key));
                }
            }
        }
        return b;
    }
    Mapping(const Problem& prob,int depth,bool opposed=false,int gap=2,const Partition& choice={},
            DirectSites::Cache* sites=nullptr)
        :selectedPorts(bindPorts(prob,choice)),p(selectedPorts?*selectedPorts:prob),
         siteDomain{choice.sites},graph(p,choice,&siteDomain),
         direct{p,sites},clearance(p.inventory?max(1,gap):gap),balanced(choice.balanced),requested(choice.transfers),
         requestedOffsets(choice.offsets){
        try{
            feeds=InletPlan(p,graph.load,graph.stationOrder(),choice.inlets,choice.feedKey,choice.feedOrder,&siteDomain);
            feeds.propose(p,choice.inlets,alternatives);
            portChoices(prob);
            buildRows(depth,opposed,gap,choice);
            if(p.mixedInputs&&!p.inventory)pairRowsAtBoundary();
            // Only a routed contact can expose the cost/tracking trade.
            // Rebind an explicit choice by material and physical receiver.
            if(!choice.sites.empty())for(auto& b:banks)for(auto& t:b.tracks)for(auto& tap:t.taps){
                if(tap.amount<0&&tap.machine>=0)for(int slot:{0,1}){
                    SiteKey k{"pickup:"+t.key,tap.machine,slot};
                    if(choice.sites.contains(k))siteDomain.choose(move(k),2);
                }
                if(tap.amount>0&&tap.machine>=0){
                    SiteKey k{"merge:"+t.key,tap.machine,0};
                    if(choice.sites.contains(k))siteDomain.choose(move(k),2);
                }
            }
        }catch(Blocked& e){
            e.alternatives=move(alternatives);
            e.boundaries=graph.boundaries();
            e.sites=move(siteDomain.last);
            throw;
        }
    }
    // Pair whole independent withdrawals after grouping. They need not
    // share a recipe or an arm. Keep each logical traversal available and
    // let the physical path interleave the two service orders.
    void pairRowsAtBoundary(){
        map<string,vector<Track*>> candidates;
        set<string> blocked;
        for(auto& bank:banks)for(auto& t:bank.tracks){
            auto& k=t.key;
            if(t.dir<0||p.boundary.at(k)<=eps)continue;
            if(t.mate>=0||t.ordered||t.separateInlet||t.separateOutlet||t.intakeOrder||t.inletGroup>=0||
               p.entry(k).through||p.retention.contains(k)||p.perish.contains(k)||p.localFuel.contains(k)||
               p.outgoing(k)>eps||feeds.counts.contains(k)||p.boundary.at(k)>p.hw.capacity(k,p.maxTier)+eps||
               ranges::any_of(t.taps,[&](auto& u){
                   return u.machine<0||u.arm<0||u.amount>=0||u.buffer>=0||u.relay>=0||u.chest>=0||
                          !p.hw.at(bank.assets.at(u.arm).name).filters;
               }))blocked.insert(k);
            else candidates[k].push_back(&t);
        }
        for(auto& k:blocked)candidates.erase(k);
        vector<pair<string,string>> pairs;
        for(auto a=candidates.begin();a!=candidates.end();++a)for(auto b=next(a);b!=candidates.end();++b){
            if(p.entry(a->first).dir!=p.entry(b->first).dir)continue;
            if(a->second.size()==1&&b->second.size()==1&&
               a->second.front()->taps.size()==1&&b->second.front()->taps.size()==1&&
               a->second.front()->taps.front().machine==b->second.front()->taps.front().machine)continue;
            pairs.emplace_back(a->first,b->first);
        }
        for(int id=0;!pairs.empty();++id){
            int digit=siteDomain.choose({"inlet-bus",0,id},2*int(pairs.size())+1);
            if(digit==1)break;
            if(digit>1)--digit;
            auto [a,b]=pairs.at(digit/2);
            if(digit%2)swap(a,b);
            vector<Track*> stops;
            for(auto& k:{a,b})for(auto* t:candidates.at(k)){
                t->bus=id;t->inletLane=int(k==b);
                stops.push_back(t);
            }
            siteDomain.order("bus-order",id,stops);
            for(int i=0;i<int(stops.size());++i)stops[i]->visitRank=i;
            erase_if(pairs,[&](auto& edge){
                return edge.first==a||edge.second==a||edge.first==b||edge.second==b;
            });
        }
    }
    void buildRows(int depth,bool opposed,int gap,const Partition& choice){
        for(auto& component:graph.components)try{
            auto b=connect(component);
            if(p.hw.adjustable)assignTransfers(b);
            if(p.hw.fullHands)assignBatches(b);
            bindInlets(b);
            if(!placeBeacons(p,b,choice.avoid,opposed))throw Blocked(Conflict::Beacon,"beacon coverage");
            banks.push_back(move(b));
        }catch(Blocked& e){
            e.owners.insert(component.devices.begin(),component.devices.end());
            throw;
        }
        vector<int> paired;
        if(choice.beaconRows&&!p.beacons.empty())paired=pairBeacons(min(p.limit,depth),choice);
        if(choice.fluidRows)pairFluids(paired,min(p.limit,depth),choice);
        for(auto& row:graph.rows)try{
            int begin=paired.empty()?0:paired[row.devices.front()];
            if(begin==int(row.devices.size()))continue;
            auto& m=p.module(row.devices.front());
            if(!begin&&collect(row,min(depth,p.limit),choice,opposed))continue;
            if(p.separate(m))throw Blocked("quality sorting unavailable",-1,m.key);
            if(m.ejection){
                for(;begin<int(row.devices.size());++begin){
                    auto b=discharge(row.devices[begin]);
                    bindInlets(b);
                    if(!placeBeacons(p,b,choice.avoid,opposed))throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
                    banks.push_back(move(b));
                }
                continue;
            }
            // The shared rear belt serves one fuel input only. A machine
            // with additional solid flows needs the ordinary port allocator.
            if(m.thermal&&ranges::all_of(m.pins,[&](auto& pin){
                return pin.fluid||(pin.key==m.fuel&&pin.amount<0);
            })){
                while(begin<int(row.devices.size())){
                    int n=min({depth,p.limit,int(row.devices.size())-begin});
                    for(int j=1;j<n;++j)if(choice.cuts.contains(row.devices[begin+j]))n=j;
                    for(auto& pin:m.pins){
                        double cap=pin.fluid?p.hw.boundaryRate():p.hw.capacity(pin.key,p.maxTier,true);
                        double rate=abs(graph.rate(p,row.devices[begin],pin.key));
                        if(rate*n>cap+eps)n=max(1,int((cap+eps)/rate));
                    }
                    auto b=thermalRow(row,begin,n);
                    bindInlets(b);
                    banks.push_back(move(b));begin+=n;
                }
                continue;
            }
            int liquids=int(count_if(m.pins.begin(),m.pins.end(),[](auto& x){return x.fluid;}));
            // Two sockets on parallel faces can run along the whole row.
            bool parallel=liquids==2&&(m.pins[0].slot/(m.size*2)==m.pins[1].slot/(m.size*2))
                          &&m.pins.size()<=5;
            int length=liquids>1&&!parallel?1:min(depth,p.limit);
            if(!row.via.empty()&&!row.coupled()){
                // A column has one exterior face. A shorter segment can
                // also use its ends. Choose by remaining physical pins.
                if(p.module(row.suppliers.front()).size!=m.size)length=1;
                for(auto& group:{cref(row.devices),cref(row.suppliers)})for(int id:group.get()){
                    int ports=0;
                    for(auto& pin:p.module(id).pins)ports+=abs(graph.rate(p,id,pin.key))>eps;
                    if(ports>1+(p.hw.limit(2)>0)){length=1;break;}
                }
            }
            // Retain the separated header proposal alongside continuous
            // headers. The actual pipe graph decides whether either works.
            if(parallel&&choice.thermalRows)length=1;
            int total=int(row.devices.size());
            if(row.coupled()){
                optional<SupplySpacing> aisle;
                if(choice.thermalRows&&total>1){
                    aisle.emplace(p.hw,m.size,total,choice.powerPrototype);
                    aisle->heatAisles();
                }
                Bank b=build(row,0,total,0,false,opposed,aisle?&*aisle:nullptr);
                if(p.hw.adjustable)assignTransfers(b);
                if(p.hw.fullHands)assignBatches(b);
                bindInlets(b);
                if(!placeBeacons(p,b,choice.avoid,opposed))throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
                banks.push_back(move(b));
                continue;
            }
            if(opposed&&m.beacon<0&&!m.draw.empty()&&row.via.empty()&&!liquids){
                // Only complete, unpartitioned transfers share a row. A
                // flow cut or an independent charge remains a row boundary.
                while(begin+1<total){
                    int n=min(total-begin,length);
                    for(int j=1;j<n;++j)if(choice.cuts.contains(row.devices[begin+j])){n=j;break;}
                    optional<Bank> bank;
                    for(;n>=2;--n)if((bank=recycleRow(row,begin,n,false)))break;
                    if(!bank)break;
                    banks.push_back(move(*bank));
                    begin+=n;
                }
                if(begin==total)continue;
            }
            if(!m.draw.empty()||!m.charge.empty())length=1;
            if(!liquids&&(m.pins.size()>5||(m.pins.size()>4&&m.filtered.size()>1)))length=1;
            // No station may require more than one belt. A direct pair
            // shares its cut, so split both rows at the same device index.
            auto constrain=[&](const vector<int>& ids){
                if(ids.empty())return;
                for(auto& x:p.module(ids.front()).pins){
                    if(x.fluid){
                        if(abs(p.boundary.at(x.key))>p.hw.boundaryRate()+eps){
                            double peak=0;
                            for(int id:ids)peak=max(peak,abs(graph.fluidRate(p,id,x)));
                            if(peak>eps)length=min(length,max(1,int(min(double(length),(p.hw.boundaryRate()+eps)/peak))));
                        }
                        continue;
                    }
                    double limit=stationCapacity(x.key);
                    double peak=0,sum=0;
                    for(int i:ids){
                        double q=abs(graph.rate(p,i,x.key));
                        peak=max(peak,q);sum+=q;
                    }
                    // A long transfer may need to alternate supply with
                    // pickup. Half-lane stations always admit a next stop:
                    // either the next source fits or the next sink is fed.
                    if(graph.carried.contains(x.key)&&
                       graph.carried.at(x.key)>(choice.balanced?1.:2.)*limit+eps)limit/=2;
                    if(sum<=limit+eps)continue;
                    if(peak>limit+eps){
                        if(!row.coupled()){length=1;continue;}
                        throw Blocked(Conflict::Capacity,"single pickup exceeds belt capacity",-1,x.key);
                    }
                    length=min(length,int((limit+eps)/peak));
                }
            };
            constrain(row.devices);constrain(row.suppliers);
            const int firstId=row.devices.front();
            const int items=int(m.pins.size())-liquids;
            const bool individual=!m.squareRow()||!p.hw.limit(1);
            if(individual)length=1;
            const bool ordinary=!individual&&row.via.empty()&&m.draw.empty()&&m.charge.empty()&&!m.maturation;
            const bool hasLong=p.hw.limit(2)>0;
            const bool stacked=ranges::any_of(m.pins,[&](auto& pin){
                return !pin.fluid&&pin.amount>0&&p.hw.layers(pin.key)>1;
            });
            // An upper bound on grouping is not a requirement to line up the
            // whole row. Only two near belts fit along a pair of dry faces.
            if(ordinary&&!hasLong&&items>2)length=1;
            string form;
            if(ordinary&&(items>=2||stacked)){
                if(choice.faces.contains(firstId))form=choice.faces.at(firstId);
                vector<string> modes{""};
                if(total>1&&length>1&&(liquids||items>=3))modes.push_back("individual");
                if(items<=4&&(liquids<=1||parallel)&&(items<=2||hasLong||stacked)&&
                   (liquids||items>=3||stacked))modes.push_back("separate");
                if(m.size>=3&&(liquids||items>2)&&hasLong)modes.push_back("perimeter");
                if(ranges::find(modes,form)==modes.end())throw Blocked(Conflict::Interface,"unavailable face plan",-1,m.key);
                for(auto& candidate:modes)if(candidate!=form)
                    alternatives.push_back({firstId,candidate,Alternative::Faces});
                if(!form.empty())faces[firstId]=form;
            }
            if(form=="individual"||form=="perimeter"||
               (ordinary&&liquids==1&&!hasLong&&items==2&&form!="separate"))length=1;
            if(liquids==1&&m.size>=3&&m.pins.size()>=5){
                // A whole row of terminal consumers can share both pairs
                // of solid lanes alongside a fluid header. build() checks
                // each arm's combined rate. A mixed belt cannot terminate
                // at several rows. Independent cells use three dry faces.
                bool terminal=opposed&&total<=length&&m.pins.size()<=6&&
                    ranges::all_of(m.pins,[&](auto& pin){
                        return pin.fluid||pin.amount>0||graph.consumers.at(pin.key)==total;
                    });
                if(!terminal&&form!="separate")length=1;
            }
            if(!liquids&&m.pins.size()==5&&total>length)length=1;
            bool split=ranges::any_of(row.devices,[&](int id){return choice.cuts.contains(id)||(!feeds.shares.empty()&&!feeds.shares[id].empty());});
            if(!individual&&form.empty()&&!split&&m.beacon<0&&opposed&&liquids==0&&row.via.empty()&&m.size==3&&m.pins.size()==4&&
               total>length&&total<=2*length&&buildOpposed(row))continue;
            int end=begin;
            for(int i=begin,n=total;i<n;){
                // Balance *inside* the requested interval. Balancing the
                // full suffix first silently shortens e.g. [0,L) at n=L+1.
                if(i>=end){
                    end=i+1;
                    while(end<n&&!choice.cuts.contains(row.devices[end]))++end;
                }
                int parts=(end-i+length-1)/length;
                int count=(end-i+parts-1)/parts;
                for(int j=1;j<count;++j)if(feeds.separate(row.devices[i],row.devices[i+j])||
                    (!row.suppliers.empty()&&feeds.separate(row.suppliers[i],row.suppliers[i+j]))){
                    count=j;
                    break;
                }
                auto section=[&](int first,int size,int bundle=0){
                    bool spaced=size>1&&(choice.thermalRows||choice.spaced.contains(m.first));
                    optional<SupplySpacing> space;
                    if(spaced){
                        space.emplace(p.hw,m.size,size,choice.powerPrototype);
                        if(choice.thermalRows)space->heatAisles();
                    }
                    Bank b;
                    try{
                        b=build(row,first,size,liquids,choice.gathered.contains(m.first),opposed,
                                spaced&&!row.via.empty()?&*space:nullptr,bundle);
                    }catch(Blocked& e){
                        e.first=row.devices[first];e.count=size;
                        e.owners.insert(row.devices.begin()+first,row.devices.begin()+first+size);
                        if(!row.suppliers.empty())e.owners.insert(row.suppliers.begin(),row.suppliers.end());
                        throw;
                    }
                    if(p.hw.adjustable)assignTransfers(b);
                    if(p.hw.fullHands||!m.draw.empty())assignBatches(b);
                    bindInlets(b);
                    if(spaced&&row.via.empty()){
                        // The long tracks stretch with the row. Keep a continuous
                        // pipe header and translate each arm with its own machine.
                        int start=b.devices.front().second.origin.y;
                        auto shift=[&](Point& q){
                            q.y+=space->offset(clamp((q.y-start)/m.size,0,size-1));
                        };
                        for(auto& [_,v]:b.devices)shift(v.origin);
                        for(auto& a:b.assets)shift(a.p);
                        for(auto& t:b.tracks){
                            for(auto& u:t.taps)shift(u.p);
                            if(t.mate>=0&&t.inletLane<0)shift(t.feed);
                            if(t.manifold.empty())continue;
                            Point q=t.manifold.front(),end=t.manifold.back();
                            shift(q);shift(end);
                            t.manifold.clear();
                            for(;q.y<=end.y;++q.y)t.manifold.push_back(q);
                        }
                        b.size.y+=space->offset(size-1);
                    }
                    return b;
                };
                // A failed terminal matching is conditional on the row span,
                // reach and the earlier lane reservations. Try the other
                // hand/face assignments on this span before opening a cut.
                // These probes build detached banks, never a routed trial.
                auto assignSection=[&](int first,int size){
                    try{return section(first,size);}
                    catch(const Blocked& e){
                        int id=row.devices[first];
                        if(!e.terminalMatching||!ordinary||!form.empty()||
                           choice.sites.contains({"lanes",id,0}))throw;
                        for(int rank:e.terminalBundles){
                            try{return section(first,size,rank);}
                            catch(const Blocked& probe){
                                if(probe.conflict!=Conflict::Interface&&probe.conflict!=Conflict::Capacity)throw;
                            }
                        }
                        throw;
                    }
                };
                Bank b;
                for(;;){
                    try{b=assignSection(i,count);}
                    catch(const Blocked& e){
                        if(!ordinary||!form.empty()||count<=1||!e.terminalMatching||
                           choice.sites.contains({"lanes",row.devices[i],0}))throw;
                        count=(count+1)/2;
                        continue;
                    }
                    // A flow cut separates belts, not beacon coverage.
                    // Group independent cells before solving the tower sites.
                    if(opposed&&length==1&&m.beacon>=0&&row.via.empty()&&
                       (m.draw.empty()||choice.beaconRows)&&m.charge.empty()&&!choice.spaced.contains(m.first)){
                        int joined=shareCells(b,row,i,min(depth,p.limit),liquids,choice);
                        if(joined>1){count=joined;break;}
                    }
                    if(placeBeacons(p,b,choice.avoid,opposed,-1,choice.beaconRows&&!split))break;
                    if(count==1)throw Blocked(Conflict::Beacon,"beacon coverage",-1,m.key);
                    // A continuous pickup face can leave no tower site for
                    // the middle machines. Keep the two belt sections aligned
                    // and solve their common end before separating the banks.
                    int left=(count+1)/2;
                    if(choice.beaconRows&&p.optimizeBeacons&&!split&&m.beacon>=0&&
                       m.measured.size()>1&&row.via.empty()&&!liquids&&m.draw.empty()&&m.charge.empty()){
                        auto head=assignSection(i,left),tail=assignSection(i+left,count-left);
                        head.append(p,tail,{{0,head.size.y}});
                        if(placeBeacons(p,head,choice.avoid,opposed,-1,true)){
                            b=move(head);
                            break;
                        }
                    }
                    count=left;
                }
                // Release the shared resource before breaking up the row.
                // This is a permutation of offered siblings, not a veto on
                // either the mixed parent or the independent cells.
                if(count>1&&ranges::any_of(b.tracks,[](auto& t){return t.mate>=0;})){
                    auto face=[&](string_view name){
                        return ranges::find_if(alternatives,[&](auto& a){
                            return a.kind==Alternative::Faces&&a.first==firstId&&a.mode==name;
                        });
                    };
                    auto splitRow=face("individual"),release=face("separate");
                    if(release!=alternatives.end()&&splitRow<release)iter_swap(splitRow,release);
                }
                bool join=opposed&&!banks.empty()&&!choice.cuts.contains(row.devices[i])&&
                          banks.back().devices.size()+b.devices.size()<=size_t(min(p.limit,depth));
                if(!join||!banks.back().shareEdge(p,b,choice.beaconRows&&p.optimizeBeacons))banks.push_back(move(b));
                i+=count;
            }
        }catch(Blocked& e){
            if(e.first<0){e.first=row.devices.front();e.count=int(row.devices.size());}
            if(!row.via.empty())e.release=p.module(row.devices.front()).first;
            // The failing row may be competing for a terminal already taken
            // by an earlier row. Try local edits first and keep those siblings.
            stable_partition(alternatives.begin(),alternatives.end(),[&](auto& option){
                if(option.kind==Alternative::Inlets)
                    return option.inlets.contains(e.net)&&option.inlets.at(e.net)!=InletPlan::count(p,e.net,choice.inlets);
                return p.module(option.first).first==p.module(e.first).first;
            });
            throw;
        }
        if(p.inventory){
            collectProducts();
            if(gap==0&&p.hw.chestSide==1)shareSupplies(min(depth,p.limit),choice);
        }
        for(auto& [key,rule]:p.retention)if(!rule.fluid)addInventory(key,rule);
    }
    // Up to four cells can face a common corner. Each retains its own
    // input partitions and track directions. Evaluate tower contacts for
    // the complete bank before exposing it to the factory placer.
    int shareCells(Bank& first,const Row& row,int start,int depth,int liquids,const Partition& choice){
        // Keep both long edges accessible for dense, all-belt cells.
        // Two such columns can still meet at an identical tower strip.
        int columns=!liquids&&first.tracks.size()>=4?1:2;
        int available=min({columns*2,depth,int(row.devices.size())-start});
        if(available<2)return 1;
        auto& m=p.module(row.devices[start]);
        Point pitch=first.size;
        // The individual cell leaves an approach in front of its fluid
        // socket. Face the sockets inward, keeping a clear tile at each.
        int inset=0,left=0,right=0;
        auto origin=first.devices.front().second.origin;
        for(auto& t:first.tracks)if(t.dir<0&&t.manifold.empty()){
            auto q=t.taps.front().p;
            if(liquids==1&&q.y+1==origin.y)inset=max(0,q.y-1);
            left+=q.x<origin.x;
            right+=q.x>=origin.x+m.extent(first.devices.front().second.turn).x;
        }
        auto pose=[&](int index){
            int x=index%columns,y=index/columns;
            // When several fluids share a side, turn the busier side
            // outward so that incompatible outlets do not face each other.
            bool flip=inset?y==0:liquids>1&&(x?left>right:right>left);
            return Pose{{x*pitch.x,y*(pitch.y-2*inset)},flip?2:0};
        };
        Bank joint;
        joint.append(p,first,pose(0));
        int n=1;
        for(;n<available;++n){
            int id=row.devices[start+n];
            if(choice.cuts.contains(id))break;
            auto cell=build(row,start+n,1,liquids,choice.gathered.contains(m.first),true,nullptr);
            if(cell.size!=pitch)break;
            if(p.hw.adjustable)assignTransfers(cell);
            if(p.hw.fullHands||!m.draw.empty())assignBatches(cell);
            bindInlets(cell);
            joint.append(p,cell,pose(n));
        }
        if(n<2||!placeBeacons(p,joint,choice.avoid,true,-1,choice.beaconRows))return 1;
        auto towers=ranges::count_if(joint.assets,[](const Asset& a){return a.beacon>=0;});
        if(towers>=n*m.beaconCount)return 1;
        first=move(joint);
        return n;
    }
    void bindInlets(Bank& b)const{
        if(feeds.shares.empty())return;
        for(auto& t:b.tracks)for(auto& u:t.taps){
            auto& cuts=feeds.get(u.machine,t.key);
            if(cuts.empty())continue;
            if(t.inletGroup<0&&cuts.size()==1)t.inletGroup=cuts.front().inlet;
            if(ranges::find(cuts,t.inletGroup,&InletPlan::Share::inlet)==cuts.end())
                throw Blocked("row crosses inlet partition",-1,t.key);
        }
    }
    // Place storage and every transfer as a real movable bank. Extra boxes
    // are parallel taps of the same material, sharing one stock signal.
    void addInventory(const string& key,const retention::Rule& rule){
        auto ports=rule.ports();
        require(ports.size()>=2&&ports.size()<=4,"invalid storage balance "+key);
        auto rateAt=[&](const auto& arm,retention::Port role){
            bool inlet=role==retention::Port::incoming&&p.boundary.at(key)>0;
            return p.hw.movingRate(arm,key,inlet?p.maxTier:p.hw.count(),inlet);
        };
        auto units=[&](const auto& arm){
            int n=1;
            for(auto [role,rate]:ports)n=max(n,int(ceil((abs(rate)-eps)/rateAt(arm,role))));
            return n;
        };
        const Hardware::Arm* arm=nullptr;
        auto rank=[&](auto& a){return tuple{units(a),a.cost(),-p.hw.beltRate(a,key),a.name};};
        for(auto& a:p.hw.arms)if(!a.full&&a.covers(1)&&a.wire>=1&&(!arm||rank(a)<rank(*arm)))arm=&a;
        if(!arm||!p.buffer.slots||p.buffer.wire<1||!p.hw.slotSizes.contains(key))
            throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
        int capacity=p.hw.hand(*arm,key);
        int count=units(*arm);
        // A controlled outlet still deposits onto a single belt lane per
        // hand. Size the number of release points as well as the storage.
        if(p.outgoing(key)>eps)count=max(count,int(ceil((p.outgoing(key)-eps)/p.hw.lane(key))));
        int64_t size=int64_t(p.hw.slotSizes.at(key))*p.buffer.slots;
        // Keep space for simultaneous fresh deposits, returns and withdrawals.
        // Each extra parallel box adds both storage and active hands.
        int64_t needed=int64_t(max(rule.minimum,rule.protectedCycle()))+max(rule.working,rule.first);
        if(size<=2LL*capacity)throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
        int64_t required=max<int64_t>(count,needed/(size-2LL*capacity)+1);
        if(rule.fill){
            int64_t load=int64_t(rule.fill)+max(rule.working,rule.cycle);
            required=max(required,1+(load-1)/(size-capacity));
        }
        // Whole deposits need to fit on their actual lanes. If two sides
        // cannot carry the producers, partition the incoming stations
        // before placing the controlled pickups. Leave return paths intact.
        vector<double> incoming;
        if(!rule.returned&&rule.exported&&rule.fresh>p.hw.lane(key)+eps){
            vector<Track*> sources;
            for(auto& bank:banks)for(auto& t:bank.tracks)
                if(t.key==key&&t.rate()>eps)sources.push_back(&t);
            double cap=rateAt(*arm,retention::Port::incoming);
            ranges::stable_sort(sources,greater<>(),[](auto t){return t->rate();});
            vector<int> assigned;
            for(auto t:sources){
                double q=t->rate();
                if(q>cap+eps)break;
                auto it=ranges::find_if(incoming,[&](double load){return load+q<=cap+eps;});
                int id=int(it-incoming.begin());
                if(it==incoming.end())incoming.push_back(0.);
                incoming[id]+=q;
                assigned.push_back(id);
            }
            // A first-fit packing can open a third station when two lanes
            // still suffice. Leave those rows together for the real lane solve.
            if(incoming.size()>2&&required<=2&&assigned.size()==sources.size()){
                vector<DepositLoad> loads;
                for(auto t:sources)loads.push_back({t->rate(),0,true});
                if(depositDirections(loads,cap,eps))incoming.clear();
            }
            if(incoming.size()>2&&int64_t(incoming.size())>=required&&assigned.size()==sources.size()&&
               abs(accumulate(incoming.begin(),incoming.end(),0.)-rule.fresh)<=eps){
                required=int64_t(incoming.size());
                for(size_t i=0;i<sources.size();++i)sources[i]->inletGroup=assigned[i];
            }else incoming.clear();
        }
        // Each box alone occupies one tile. Reject impossible banks
        // before allocating a vector proportional to the requested stock.
        if(required>p.maxArea||required>INT_MAX/size)throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
        count=int(required);
        Bank b;
        // Adjacent stations share the longitudinal belt corridors. Only
        // the short faces need a transverse tap and a turn on either side.
        bool cleanup=p.perish.contains(key)&&!p.perish.at(key).result.empty();
        int pitch=ports.size()==4?6:ports.size()==3?(cleanup?5:4):3;
        b.size={7+pitch*(count-1),7};
        bool singleLane=ranges::all_of(ports,[&](auto& entry){return abs(entry.second)<=p.hw.lane(key)+eps;});
        map<retention::Port,int> rails;
        for(int i=0;i<count;++i){
            Point center{3+pitch*i,3};
            int box=int(b.assets.size());
            b.assets.push_back({center,p.buffer.name,0,0,key});
            int face=0;
            for(auto [role,flow]:ports){
                int d=ports.size()==2?2*face++:face++;
                Point axis=delta[d];
                int id=int(b.assets.size());
                double q=incoming.empty()?flow/count:flow*incoming[i]/rule.fresh;
                bool release=role==retention::Port::dispatch||
                             (role==retention::Port::internal&&rule.returned&&!rule.deficit);
                // Small overflow rates need only a single item per hand.
                int hand=0;
                if(release)for(int n=1;n<=min(capacity,255);++n){
                    if(p.hw.movingRate(*arm,key,p.hw.count(),false,n)+eps>=q){hand=n;break;}
                }
                b.assets.push_back(Asset::straight(center+axis,{arm,1},q<0?d:(d+2)%4,key,hand));
                // A single-lane bank can use two continuous rails. On a
                // two-lane bank leave both approaches reversible by station.
                Tap tap{-1,center+axis*2,q,id,-1,box};
                if(singleLane&&d%2==0&&flow<=p.hw.capacity(key,1)+eps){
                    auto [it,added]=rails.emplace(role,int(b.tracks.size()));
                    if(!added){b.tracks[it->second].taps.push_back(tap);continue;}
                }
                auto& t=b.tracks.emplace_back(Track{key,-1,d%2?(d+1)%4:1,0,{tap}});
                t.port=role;
                if(!incoming.empty()&&role==retention::Port::incoming)t.inletGroup=i;
            }
        }
        banks.push_back(move(b));
    }
    int splitDevice(int bank)const{
        const auto& b=banks.at(bank);
        if(b.devices.size()<2)return -1;
        set<int> members;
        for(auto& [id,_]:b.devices)members.insert(id);
        // Paired rows are cut through both sides at the same station.
        for(auto& row:graph.rows){
            if(row.coupled())continue;
            vector<int> ids;
            for(int id:row.devices)if(members.contains(id))ids.push_back(id);
            if(ids.size()>1)return ids[ids.size()/2];
        }
        if(!b.direct.empty())return -1;
        return b.devices[b.devices.size()/2].first;
    }
    // Different end products can draw from the same trunk. Keep the individual
    // machines and chests, merging only compatible input stops. The first belt
    // has a short arm, the two outer belts require long arms.
    void shareSupplies(int depth,const Partition& choice){
        struct Shelf {
            int width=0,height=0;
            vector<int> ids;
            map<string,double> sum,peak;
        };
        vector<Shelf> rows;
        vector<Bank> other;
        for(auto& b:banks){
            if(b.devices.size()!=1||p.module(b.devices.front().first).beacon>=0||choice.cuts.contains(b.devices.front().first)||b.deposits.size()!=1||!b.direct.empty()||
               b.tracks.empty()||b.tracks.size()>3||
               ranges::any_of(b.tracks,[](auto& t){
                    return t.dir<0||t.mate>=0||t.inletGroup>=0||t.taps.size()!=1||t.rate()>=0;
               })){
                other.push_back(move(b));continue;
            }
            int id=b.devices.front().first;
            auto [width,height]=p.module(id).dimensions;
            int best=-1,index=-1;
            Shelf chosen;
            for(int j=-1;j<int(rows.size());j++){
                Shelf a=j<0?Shelf{width}:rows[j];
                if(a.width!=width||int(a.ids.size())>=depth||height<2||width<2)continue;
                int reuse=0;
                bool legal=true;
                for(auto& t:b.tracks){
                    reuse+=a.sum.contains(t.key);
                    a.peak[t.key]=max(a.peak[t.key],-t.rate());
                    double cap=p.hw.capacity(t.key,1,p.boundary.at(t.key)>0);
                    if((a.sum[t.key]-=t.rate())>cap+eps)legal=false;
                }
                if(!legal||a.sum.size()>3||ranges::any_of(a.peak,[&](auto& v){return v.second>p.hw.limit(1,v.first)+eps;})||
                   ranges::count_if(a.peak,[&](auto& v){return v.second>p.hw.limit(2,v.first)+eps;})>1)continue;
                if(reuse>best){best=reuse;index=j;chosen=move(a);}
            }
            if(best<0){other.push_back(move(b));continue;}
            chosen.height+=height;
            chosen.ids.push_back(id);
            if(index<0)rows.push_back(move(chosen));
            else rows[index]=move(chosen);
        }
        banks=move(other);
        for(auto& row:rows){
            auto& b=banks.emplace_back();
            vector<string> keys;
            for(auto& [k,q]:row.peak)keys.push_back(k);
            ranges::stable_sort(keys,[&](auto& a,auto& c){return row.peak.at(a)>row.peak.at(c);});
            for(auto& k:keys)b.tracks.push_back({k,-1,2,0,{}});
            int left=1+min(2,int(keys.size())),right=left+row.width,y=0;
            b.size={right+2+int(keys.size()==3),row.height};
            for(int i=0;i<int(row.ids.size());++i){
                int id=row.ids[i],height=p.module(id).dimensions.y;
                b.devices.push_back({id,{{left,y},0,graph.load[id]}});
                for(auto& pin:p.module(id).pins){
                    double q=graph.rate(p,id,pin.key);
                    int arm=int(b.assets.size());
                    if(q>0){
                        Point box{right+1,y+1};
                        b.assets.push_back(Asset::straight({right,y+1},p.hw.pick(pin.key,q,1,true),3,pin.key));
                        b.assets.push_back({box,p.hw.chest,0,0,pin.key});
                        b.deposits.push_back({id,box,q,arm,arm+1});
                    }else{
                        int k=int(ranges::find(keys,pin.key)-keys.begin());
                        Point a{k==2?right:left-1,y+(k==0?1:i||height==2?0:2)};
                        int dir=k==2?1:3;
                        b.assets.push_back(Asset::straight(a,p.hw.pick(pin.key,q,k?2:1),dir,pin.key));
                        b.tracks.at(k).taps.push_back({id,a+delta[dir]*(k?2:1),q,arm});
                    }
                }
                y+=height;
            }
            if(p.hw.adjustable)assignTransfers(b);
        }
    }
    // Each final machine drops into a local one-slot provider. A product
    // that is also an ingredient stays on the internal net. Its inventory
    // station is a real consumer and competes for the same belt capacity.
    void collectProducts(){
        const string box=p.hw.chest;
        for(auto& b:banks){
            vector<int> ids(b.tracks.size(),-1);
            vector<Track> keep;
            for(int i=0;i<int(b.tracks.size());i++){
                auto& t=b.tracks[i];
                if(!t.ordered&&p.hw.chestSide==1&&p.storage(t.key)>0&&p.outgoing(t.key)==0&&!graph.consumers.contains(t.key)){
                    require(t.dir>=0&&t.mate<0,"only solid goods can enter storage");
                    for(auto u:t.taps){
                        u.chest=int(b.assets.size());
                        b.assets.push_back({u.p,box,0,0,t.key});
                        b.deposits.push_back(u);
                    }
                }else{
                    ids[i]=int(keep.size());
                    keep.push_back(move(t));
                }
            }
            for(auto& t:keep)if(t.mate>=0)t.mate=ids.at(t.mate);
            b.tracks=move(keep);
        }
        for(auto& [key,balance]:p.boundary)if(p.storage(key)>0&&!p.localFuel.contains(key)&&
                (p.hw.chestSide>1||graph.consumers.contains(key)||p.outgoing(key)>0)){
            double q=-p.storage(key);
            int side=p.hw.chestSide;
            int count=max(1,int(ceil(-q/p.hw.lane(key)-eps)));
            for(int j=0;j<count;++j){
                Bank b;
                auto hand=p.hw.beltPick(key,q/count,1,false,p.hw.count(),false,INT_MAX);
                int n=hand.taps(q/count);
                int boxes=(n+side-1)/side;
                b.size={2+side,boxes*side+2};
                auto& t=b.tracks.emplace_back(Track{key,-1,2,0,{}});
                int chest=-1;
                for(int i=0;i<n;++i){
                    if(i%side==0){
                        chest=int(b.assets.size());
                        b.assets.push_back({{2,i+1},box,0,0,key});
                    }
                    int arm=int(b.assets.size());
                    double amount=q/(n*count);
                    b.assets.push_back(Asset::straight({1,i+1},hand,3,key));
                    t.taps.push_back({-1,{0,i+1},amount,arm,chest});
                }
                banks.push_back(move(b));
            }
        }
    }
    // Face two equal-interface rows toward a pair of shared input belts.
    // A near arm on one face corresponds to a long arm on the other. Taps on
    // each common belt are merged in physical order before cut-flow analysis.
    bool buildOpposed(const Row& row){
        auto& ids=row.devices;
        int n=int(ids.size()),left=(n+1)/2;
        auto& mod=p.module(ids.front());
        vector<string> inner,outer;
        for(auto& pin:mod.pins){
            double need=0,peak=0;
            for(int i:ids){
                double q=-graph.rate(p,i,pin.key);
                need+=q;peak=max(peak,q);
            }
            double cap=stationCapacity(pin.key);
            if(peak>cap+eps)return false;
            if(need>0&&need<=cap+eps&&peak<=p.hw.limit(2,pin.key)+eps&&inner.size()<2)inner.push_back(pin.key);
            else outer.push_back(pin.key);
        }
        if(inner.size()!=2)return false;
        if(graph.rate(p,ids[0],outer[0])>0)swap(outer[0],outer[1]);
        Bank b;
        int top=clearance/2;
        b.size={16,left*3+clearance};
        for(auto& key:inner)b.tracks.push_back({key,-1,2,0,{}});
        for(int side=0;side<2;side++){
            for(auto& key:outer)b.tracks.push_back({key,-1,2,0,{}});
            int x=side?10:3,sign=side?-1:1,rows=side?n-left:left;
            for(int i=0;i<rows;i++){
                int id=ids[i+side*left],y=top+3*i;
                b.devices.push_back({id,{{x,y},0,graph.load[id]}});
                for(int k=0;k<4;k++){
                    bool common=k<2;
                    int dir=common?sign:-sign;
                    bool far=common?k!=side:k==3;
                    auto& t=b.tracks[common?k:k+2*side];
                    double rate=graph.rate(p,id,t.key);
                    if(far&&abs(rate)>p.hw.limit(2,t.key)+eps)return false;
                    int ay=y+(far?(i?0:2):1);
                    Point pos{x+(dir<0?-1:3),ay};
                    if(rate>0&&p.hw.layers(t.key)>1&&
                       p.hw.stackLimit(t.key,far?2:1,mod.filtered.contains(t.key))+eps<rate)return false;
                    const bool both=rate<0&&p.boundary.at(t.key)>0;
                    auto arm=p.hw.beltPick(t.key,rate,far?2:1,mod.filtered.contains(t.key),both?p.maxTier:p.hw.count(),both);
                    if(abs(rate)>arm.rate+eps)return false;
                    t.taps.push_back({id,pos+Point{dir*(far?2:1),0},rate,int(b.assets.size())});
                    b.assets.push_back(Asset::straight(pos,arm,(rate>0)==(dir>0)?3:1,t.key));
                }
            }
        }
        for(int i=0;i<2;++i)ranges::sort(b.tracks[i].taps,{},[](auto& t){return t.p.y;});
        if(p.hw.adjustable)assignTransfers(b);
        banks.push_back(move(b));return true;
    }
    // Use the two lanes of an outer belt for a pair of terminal ingredients.
    // The near belt stays independent, including its filter and cleanup site.
    Bank terminalCell(int id,vector<string> keys){
        auto& m=p.module(id);
        if(m.size<3||!m.draw.empty()||!m.charge.empty()||feeds.split(id)||keys.size()>12||
           ranges::any_of(m.pins,[](auto& pin){return pin.fluid;}))
            throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        auto dedicated=[&](auto& k){
            return graph.rate(p,id,k)>0||p.perish.contains(k)||p.entry(k).through||p.retention.contains(k)||graph.consumers.at(k)>1;
        };
        // A different near contact changes both the number of free outer
        // bases and the set of compatible pairs. Rebuild both on each choice.
        siteDomain.order("terminal",id,keys);
        stable_partition(keys.begin()+4,keys.end(),dedicated);
        Bank b;
        int z=m.size,n=int(keys.size());
        b.size={z+8,z+8};
        b.devices.push_back({id,{{4,4},0,graph.load[id]}});
        vector<int> outer;
        for(int face=0;face<4;++face){
            auto& key=keys[face];
            double q=graph.rate(p,id,key);
            bool both=q<0&&p.boundary.at(key)>0;
            auto pick=p.hw.beltPick(key,q,1,m.filtered.contains(key),both?p.maxTier:p.hw.count(),both,z);
            int count=pick.taps(q);
            if(count>z)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
            if(count<z)outer.push_back(face);
            auto& track=b.tracks.emplace_back(Track{key,-1,(face+1)%4,0,{}});
            for(int i=0;i<count;i++){
                auto pos=b.position({{},face},{4+i,3});
                track.taps.push_back({id,pos+delta[face],q/count,int(b.assets.size())});
                b.assets.push_back(Asset::straight(pos,pick,(face+(q>0?2:0))%4,key));
            }
        }
        int lanes=int(outer.size()),paired=n-4-lanes;
        if(paired>lanes)throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        LanePairs domain(n-4);
        for(int i=4;i<n;++i)for(int j=i+1;j<n;++j){
            auto& a=keys[i];auto& c=keys[j];
            if(!dedicated(a)&&!dedicated(c)&&
               Asset::sharedPickup(p.hw,2,a,graph.rate(p,id,a),c,graph.rate(p,id,c)).arm)
                domain.allow(i-4,j-4);
        }
        auto pins=domain.all();
        int bound=domain.maximum(pins);
        if(bound<paired)throw Blocked(Conflict::Interface,"no feasible terminal matching",-1,m.key);
        paired+=siteDomain.choose({"outer-pairs",id,0},bound-paired+1);
        lanes=n-4-paired;
        siteDomain.order("outer-face",id,outer);
        vector<string> ordered(n);
        for(int i=lanes-paired;i<lanes;++i){
            auto pairs=domain.choices(pins,lanes-i);
            auto preferred=ranges::find(pairs,LanePairs::Edge{i,i+paired});
            if(preferred!=pairs.end())iter_swap(preferred,pairs.begin());
            int rank=siteDomain.choose({"outer-pair",id,i},2*int(pairs.size()));
            auto [a,c]=pairs.at(rank/2);
            if(rank%2)swap(a,c);
            ordered[4+i]=keys[4+a];ordered[4+paired+i]=keys[4+c];
            pins=LanePairs::without(move(pins),a,c);
        }
        for(int i=0;i<int(pins.size());++i)ordered[4+i]=keys[4+pins[i]];
        swap_ranges(keys.begin()+4,keys.end(),ordered.begin()+4);
        for(int i=0;i<lanes;++i){
            int face=outer[i];
            Point pos=b.position({{},face},{3+z,3});
            Point tap=pos+delta[face]*2;
            int arm=int(b.assets.size());
            auto& a=keys[4+i];double qa=graph.rate(p,id,a);
            if(i<lanes-paired){
                auto pick=p.hw.beltPick(a,qa,2,m.filtered.contains(a));
                if(abs(qa)>pick.rate+eps)throw Blocked(Conflict::Capacity,"face capacity",-1,a);
                b.assets.push_back(Asset::straight(pos,pick,(face+(qa>0?2:0))%4,a));
                b.tracks.push_back({a,-1,(face+1)%4,0,{{id,tap,qa,arm}}});
                continue;
            }
            auto& c=keys[4+paired+i];double qc=graph.rate(p,id,c);
            auto pick=Asset::sharedPickup(p.hw,2,a,qa,c,qc);
            if(dedicated(a)||dedicated(c)||!pick.arm)throw Blocked(Conflict::Interface,"no feasible terminal pair",-1,m.key);
            b.assets.push_back(Asset::straight(pos,pick,face,a));
            int start=int(b.tracks.size());
            for(int j=0;j<2;++j){
                auto& t=b.tracks.emplace_back(Track{j?c:a,-1,(face+2)%4,0,{{id,tap,j?qc:qa,arm}}});
                t.mate=start+1-j;t.entry=(face+1+j*2)%4;
                t.feed=tap+delta[face]-delta[t.entry];
            }
        }
        return b;
    }
    // A single machine with many distinct ingredients has four exposed
    // faces. Assign independent taps in descending flow order, using the
    // outer belts only after all four near belts have been allocated.
    // Absolute obstacles shared by machine contacts and residual belt
    // stations. A facing neighbour affects ordering only. Its projection
    // onto an entire side is not an occupied resource.
    struct ContactTiles {
        const set<Point>& fixed;
        Point origin;
        unsigned facing;
        int rotation=-1;
        bool blocked(Point q)const{return fixed.contains(origin+q-Point{3,3});}
    };
    // A boundary lane is a choice on the same two withdrawals as a
    // machine-side join. Only combine complete, dedicated external demands.
    // Branch on legal edges and on stopping, never enumerate matchings.
    using InletPairing=map<string,string>;
    InletPairing pairedWithdrawals(const vector<int>& ids,int first,int n,const vector<string>& pins){
        int id=ids[first];
        if(p.inventory)return {};
        for(int i=first;i<first+n;++i){
            auto& m=p.module(ids[i]);
            if(feeds.split(ids[i])||!m.charge.empty()||!m.draw.empty())return {};
        }
        vector<string> eligible;
        for(auto& k:pins){
            double q=0;
            bool draws=true;
            for(int i=first;i<first+n;++i){
                double rate=graph.rate(p,ids[i],k);
                draws&=rate<-eps&&!p.module(ids[i]).filtered.contains(k);
                q+=rate;
            }
            if(!draws||abs(q+p.boundary.at(k))>eps||graph.consumers.at(k)!=n||feeds.counts.contains(k)||
               p.entry(k).through||p.retention.contains(k)||p.perish.contains(k)||
               p.localFuel.contains(k)||p.outgoing(k)>eps||-q>p.hw.capacity(k,p.maxTier)+eps)continue;
            eligible.push_back(k);
        }
        vector<pair<int,int>> edges;
        for(int i=0;i<int(eligible.size());++i)for(int j=i+1;j<int(eligible.size());++j){
            auto& a=eligible[i];auto& b=eligible[j];
            if(p.entry(a).dir!=p.entry(b).dir)continue;
            if(ranges::any_of(p.hw.reaches,[&](int d){
                for(int r=first;r<first+n;++r){
                    int machine=ids[r];
                    if(!Asset::sharedPickup(p.hw,d,a,graph.rate(p,machine,a),b,graph.rate(p,machine,b),p.maxTier).arm)
                        return false;
                }
                return true;
            }))edges.emplace_back(i,j);
        }
        InletPairing pairs;
        while(!edges.empty()){
            int rank=siteDomain.choose({"inlet-pair",id,int(pairs.size())},2*int(edges.size())+1);
            // Rank one always reopens independent feeds, even with many
            // possible pairs. Later stops allow arbitrary partial matchings.
            if(rank==1)break;
            if(rank>1)--rank;
            auto [a,b]=edges.at(rank/2);
            if(rank%2)swap(a,b);
            pairs.emplace(eligible[a],eligible[b]);
            erase_if(edges,[&](auto edge){
                return edge.first==a||edge.second==a||edge.first==b||edge.second==b;
            });
        }
        return pairs;
    }
    Bank cell(int id,const vector<string>& pins,const ContactTiles* contact=nullptr,
              const InletPairing& paired={}){
        auto& m=p.module(id);
        auto staged=paired.empty()&&!contact&&p.hw.limit(1)>0?stageTransfers(id,pins):nullopt;
        vector<string> modes;
        if(pins.size()>8&&pins.size()<=12&&m.squareRow()&&m.size>=3&&p.hw.limit(1)&&p.hw.limit(2)&&
           ranges::none_of(m.pins,[](auto& pin){return pin.fluid;}))
            modes.push_back("mixed");
        if(staged)modes.push_back("staged");
        auto relayed=paired.empty()&&!contact?relayColumns(id,pins):nullopt;
        if(relayed)modes.push_back("relayed");
        Bank b;
        int z=m.size,turn=0;
        for(auto& x:m.pins)if(x.fluid){
            turn=array{0,2,1,3}[x.slot/z];break;
        }
        if(contact&&contact->rotation>=0)turn=contact->rotation;
        Point extent=m.extent(turn);
        b.size=extent+Point{6,6};
        const array<int,4> length{extent.x,extent.y,extent.x,extent.y};
        array<int,4> occupied{},distanceUsed{};
        auto pointOn=[&](int face,Point q){return rotateBy(q,face)-corner(b.box(face),face);};
        for(auto& x:m.pins)if(x.fluid){
            Point port=m.face(x.slot,turn);
            b.tracks.push_back({x.key,-1,-1,0,{{id,Point{3,3}+port,graph.fluidRate(p,id,x),-1}}});
            int f=port.y<0?0:port.x==extent.x?1:port.y==extent.y?2:3;
            occupied[f]=length[f];
        }
        b.devices.push_back({id,{{3,3},turn,graph.load[id]}});
        // Parallel belts across a whole face can seal the middle hands
        // away from heat. For independent terminal flows use the corners,
        // including free corners on a side with a fluid connection.
        vector<pair<Point,int>> sites;
        if(!contact&&p.heat&&p.heat->cold&&pins.size()>4&&m.draw.empty()&&m.charge.empty()&&
           !p.centralized&&min(extent.x,extent.y)>=3&&pins.size()<=8&&ranges::all_of(pins,[&](auto& k){
               double q=graph.rate(p,id,k);
               return abs(q+p.boundary.at(k))<=eps&&!p.entry(k).through&&!p.retention.contains(k)&&
                      abs(q)<=p.hw.limit(1,k)+eps;
           })){
            for(bool last:{false,true})for(int f=0;f<4;++f){
                int offset=last?length[f]-1:0;
                Point a=pointOn(f,{3+offset,2});
                if(ranges::none_of(b.tracks,[&](auto& t){return t.taps.front().p==a;}))
                    sites.emplace_back(a,f);
            }
            if(sites.size()>=pins.size())modes.push_back("corners");
        }
        // A continuous belt needs a clear face. Individual stations can
        // share a face with pipes, using the same free runs as direct links.
        const int wetSpan=accumulate(occupied.begin(),occupied.end(),0);
        const int clearTiles=2*(extent.x+extent.y)-wetSpan;
        int requiredStations=0;
        for(auto& key:pins)requiredStations+=max(1,int(feeds.get(id,key).size()));
        const bool sharedFace=!contact&&m.draw.empty()&&m.charge.empty()&&requiredStations&&
                              int(b.tracks.size())<wetSpan;
        if(!sharedFace||requiredStations<=clearTiles)modes.push_back("independent");
        if(sharedFace)modes.push_back("columns");
        auto mode=!paired.empty()?"columns":!contact?transfer(id,modes):"independent";
        if(mode=="mixed")return terminalCell(id,pins);
        if(mode=="staged")return move(*staged);
        if(mode=="relayed")return move(*relayed);
        if(mode=="corners"){
            auto adjacent=[&](Point q){
                return ranges::any_of(b.tracks,[&](auto& t){return distance(q,t.taps.front().p)==1;});
            };
            stable_partition(sites.begin(),sites.end(),[&](auto& v){return !adjacent(v.first);});
            for(int j=0;j<int(pins.size());++j){
                auto& k=pins[j];
                auto [a,f]=sites[j];
                double q=graph.rate(p,id,k);
                auto pick=p.hw.beltPick(k,q,1,m.filtered.contains(k));
                auto& t=b.tracks.emplace_back(Track{k,-1,(f+(q<0?2:0))%4,0,{}});
                t.separateInlet=q<0;
                t.taps.push_back({id,a+delta[f],q,int(b.assets.size())});
                b.assets.push_back(Asset::straight(a,pick,(f+(q>0?2:0))%4,k));
            }
            return b;
        }
        // Keep continuous faces at rank zero. A station may also choose
        // an individual column, approach and base within its arm stroke.
        const bool discrete=!paired.empty()||(!contact&&mode=="independent"&&m.draw.empty()&&m.charge.empty()&&
            siteDomain.choose({"columns",id,0},2));
        bool columns=contact||mode=="columns"||discrete;
        if(mode=="columns"||discrete)occupied.fill(0); // Actual pipe tiles are tracked in b.tracks.
        auto byReach=pins;
        for(auto& [_,second]:paired)erase(byReach,second);
        if(discrete)ranges::stable_sort(byReach,greater<>(),[&](auto& k){return abs(graph.rate(p,id,k));});
        if(m.draw.empty()&&m.charge.empty())siteDomain.order("perimeter",id,byReach);
        // Choose only distances that the selected devices can actually serve.
        // The primary and outer tracks need distinct reachable pickup tiles.
        auto assign=[&](const string& key,int& part){
            double rate=graph.rate(p,id,key);
            if(auto loop=m.draw.find(key);loop!=m.draw.end()){
                // The drop is upstream of the return arm on one straight
                // two-stop belt. No other consumer can be inserted between.
                while(part<4&&(occupied[part]||length[part]<2))++part;
                if(part>=4)throw Blocked(Conflict::Interface,"no catalyst return face",-1,key);
                int face=part++;
                if(p.retention.contains(key)){
                    // The machine has two different belts. Neither the
                    // returned batch nor its replacement can block the other.
                    double back=loop->second*graph.load[id];
                    for(double q:{rate+back,-back}){
                        Point pos=pointOn(face,{q>0?3:2+length[face],2});
                        int index=int(b.assets.size());
                        b.assets.push_back(Asset::straight(pos,p.hw.pick(key,q,1,true),(face+(q<0?0:2))%4,key));
                        b.tracks.push_back({key,-1,(face+(q>0?3:1))%4,0,{{id,pos+delta[face],q,index}}});
                    }
                    occupied[face]=length[face];
                    return;
                }
                auto& t=b.tracks.emplace_back(Track{key,-1,(face+1)%4,0,{}});
                t.ordered=true;
                double back=loop->second*graph.load[id];
                const bool local=p.localFuel.contains(key);
                for(double q:{(local?0.:rate)+back,-back}){
                    Point pos=pointOn(face,{3+occupied[face]++,2});
                    int index=int(b.assets.size());
                    auto arm=p.hw.pick(key,q,1,true);
                    int hand=local&&back<=arm.arm->swings?1:0;
                    b.assets.push_back(Asset::straight(pos,arm,(face+(q<0?0:2))%4,key,hand));
                    t.taps.push_back({id,pos+delta[face],q,index});
                }
                if(!local)return;
                if(p.storage(key)>0){
                    // Direct inventory transfers need no belt pickup or
                    // unloading time. Size each hand for a legal full swing.
                    const Hardware::Arm* best=nullptr;
                    int n=INT_MAX;
                    for(auto& arm:p.hw.arms)if(!arm.full&&arm.filters&&arm.covers(1)&&arm.wire>0){
                        double speed=p.hw.hand(arm,key)*arm.swings;
                        int count=max(1,int(ceil(p.storage(key)/speed-eps)));
                        if(!best||count<n||(count==n&&arm.cost()<best->cost())){best=&arm;n=count;}
                    }
                    if(!best)throw Blocked("no filtered inserter",-1,key);
                    for(int j=0;j<n;++j){
                        while(part<4&&occupied[part]>=length[part])++part;
                        if(part==4)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
                        auto pos=pointOn(part,{3+occupied[part]++,2});
                        int arm=int(b.assets.size());
                        b.assets.push_back(Asset::straight(pos,{best,1},(part+2)%4,key));
                        auto box=pos+delta[part];
                        b.assets.push_back({box,p.hw.chest,0,0,key});
                        b.deposits.push_back({id,box,p.storage(key)/n,arm,arm+1});
                    }
                    if(occupied[part])++part;
                    rate-=p.storage(key);
                    if(rate<=eps)return;
                }
            }
            double limit=stationCapacity(key);
            bool terminal=abs(p.boundary.at(key)+rate)<=eps&&!p.entry(key).through&&!p.retention.contains(key);
            if(!terminal&&!p.localFuel.contains(key)&&graph.carried.contains(key)&&graph.carried.at(key)>(balanced?1.:2.)*limit+eps)limit/=2;
            const auto& cuts=feeds.get(id,key);
            // Size belts and inserters from the same physical face capacity.
            const bool filtered=m.filtered.contains(key);
            bool intake=rate<0&&p.boundary.at(key)>0;
            auto peer=paired.find(key);
            bool common=peer!=paired.end();
            int height=rate>0?p.hw.layers(key):1;
            vector<int> reaches;
            for(int d:p.hw.reaches)if(ranges::any_of(p.hw.arms,[&](auto& a){
                return a.covers(d)&&(!filtered||a.filters)&&(height>1?p.hw.stacks(a,key):!a.full);
            }))reaches.push_back(d);
            if(reaches.empty())throw Blocked(Conflict::Interface,filtered?"no filtered inserter":"inserter reach",-1,key);
            bool near=reaches.front()==1;
            auto pick=[&](double q,int reach,int slots=1){
                if(common)return Asset::sharedPickup(p.hw,reach,key,q,peer->second,graph.rate(p,id,peer->second),p.maxTier);
                return p.hw.beltPick(key,q,reach,filtered,intake?p.maxTier:p.hw.count(),intake,slots);
            };
            auto choose=[&](double q,int after,int slots){
                Hardware::Pick best{};
                for(int d:reaches)if(d>after){
                    auto next=pick(q,d,slots);
                    if(!best.arm||next.rate>best.rate)best=next;
                    if(next.rate*slots+eps>=abs(q))return next;
                }
                return best;
            };
            // Use the physical columns of the available arm strokes. Each
            // run contains both the bases and the consecutive belt taps.
            struct Run {int face,first,reach,slots,offset;};
            auto occupiedTile=[&](Point q){
                if((contact&&contact->blocked(q))||ranges::find(b.assets,q,&Asset::p)!=b.assets.end())return true;
                for(auto& t:b.tracks)for(auto& tap:t.taps)if(tap.p==q)return true;
                return false;
            };
            auto runs=[&](){
                vector<Run> result;
                for(int d:reaches)for(int f=0;f<4;++f){
                    // depth = d - offset must land inside the machine.
                    int lo=max(0,d-length[(f+1)%4]);
                    for(int offset=lo;offset<=(discrete?d-1:lo);++offset){
                        int width=0;
                        for(int i=length[f];i-->0;){
                            auto q=pointOn(f,{3+i,2-offset});
                            if(occupiedTile(q)||occupiedTile(q+delta[f]*d)){width=0;continue;}
                            result.push_back({f,i,d,++width,offset});
                        }
                    }
                }
                return result;
            };
            int pieces=int(cuts.size()),across=0,radials=0;
            double tail=0;
            // One inlet may reach this machine at more than one face. Its
            // total withdrawal stays fixed even when a long arm needs help.
            set<Point> bases;
            if(cuts.size()<=1){
                double perFace=0;
                if(columns){
                    for(auto& run:runs()){
                        auto arm=pick(rate,run.reach,run.slots);
                        if(!arm.arm)continue;
                        perFace=max(perFace,common?abs(rate):run.slots*arm.rate);
                        if(!common&&cuts.empty())bases.insert(pointOn(run.face,{3+run.first,2-run.offset}));
                    }
                }else for(int f=part;f<8;++f){
                    int side=f%4,slots=length[side]-occupied[side];
                    if(slots<=0)continue;
                    auto candidate=choose(rate,distanceUsed[side],slots);
                    if(candidate.arm)perFace=max(perFace,slots*candidate.rate);
                    if(f>=4&&near&&terminal&&(!intake||!p.centralized)&&distanceUsed[side]==1)
                        perFace=max(perFace,pick(rate,1).rate);
                }
                if(!(perFace>0))throw Blocked(Conflict::Capacity,"face capacity",-1,key);
                limit=min(limit,perFace);
                pieces=max(1,int(ceil(abs(rate)/limit-1e-9)));
                if(!columns&&near&&terminal&&intake&&!p.centralized&&part<4){
                    for(int f=part;f<4;++f)if(!occupied[f])++across;
                    if(across&&pieces>across){
                        // Fill the straight feeds first. Additional inputs
                        // can fit on individual exposed tiles of those faces.
                        tail=-rate-across*limit;
                        auto a=pick(-tail,1);
                        radials=int(ceil(tail/p.hw.movingRate(*a.arm,key,p.maxTier,false)-eps));
                        pieces=across+radials;
                    }
                }
            }
            // Each independent stop needs a distinct base. Extra stops
            // can distribute a single pin over several short free runs.
            // Never change an explicit inlet cut or a shared pickup.
            bool greedy=z>1&&((terminal&&rate>0)||columns||feeds.split(id));
            if(columns&&!common&&cuts.empty()&&!radials&&!p.retention.contains(key)){
                int upper=int(bases.size());
                if(upper>pieces&&abs(rate)>eps*upper){
                    int extra=siteDomain.choose({"stops:"+key,id,0},upper-pieces+1);
                    pieces+=extra;
                    if(extra)greedy=false;
                }
                if(pieces>1&&abs(rate)>limit+eps&&abs(rate)<pieces*limit-eps&&
                   abs(rate)>(pieces-1)*limit+eps&&siteDomain.choose({"share:"+key,id,0},2))
                    greedy=!greedy;
            }
            double left=rate;
            for(int j=0;j<pieces;++j,++part){
                double partRate=cuts.size()<=1?rate/pieces:-cuts[j].rate;
                if(radials)partRate=j<across?-limit:-tail/radials;
                // The near and far reaches need not carry equal amounts.
                // Use the stronger face first, within the track's flow limit.
                if(!radials&&cuts.size()<=1&&pieces>1&&greedy)
                    partRate=copysign(min(limit,abs(left)),left);
                left-=partRate;
                int face=0,count=0,first=0,available=0;
                bool far=false,radial=false;
                int baseOffset=0;
                Hardware::Pick arm{};
                if(columns){
                    struct Socket {Run run;Hardware::Pick hand;int count;bool radial;int blocked=0;};
                    vector<Socket> sockets;
                    for(auto& run:runs()){
                        auto hand=pick(partRate,run.reach,run.slots);
                        if(!hand.arm)continue;
                        if(common){
                            if(pieces==1)sockets.push_back({run,hand,1,true});
                            continue;
                        }
                        int n=pieces==1&&pins.size()<=4?faceHands(id,key,partRate,hand,run.slots):hand.taps(partRate);
                        if(n>run.slots||n*hand.rate+eps<abs(partRate))continue;
                        // An independent single stop can end at the arm. A
                        // tangential belt needs a neighbouring tile to leave.
                        if(!contact&&terminal&&n==1&&(!intake||!p.centralized)&&
                           ((run.reach==1&&cuts.empty())||(discrete&&pieces==max(1,int(cuts.size())))))
                            sockets.push_back({run,hand,n,true});
                        sockets.push_back({run,hand,n,false});
                    }
                    if(sockets.empty())throw Blocked(Conflict::Interface,"no free transfer columns",-1,key);
                    // A clear pickup tile can still trap the next belt
                    // between two other materials. Rank the free approaches
                    // of this run AND the approaches it takes from earlier
                    // tracks. Neither orientation nor a terminal is fixed yet.
                    for(auto& socket:sockets)if(!socket.radial){
                        auto [f,firstSlot,d,slots,offset]=socket.run;
                        auto base=pointOn(f,{3+firstSlot,2-offset});
                        auto head=base+delta[f]*d,step=delta[(f+1)%4];
                        socket.blocked=int(occupiedTile(head-step))+int(occupiedTile(head+step*socket.count));
                        for(auto& t:b.tracks)if(t.dir>=0&&!t.separateInlet){
                            for(int n=0;n<socket.count;++n)for(auto pos:{head+step*n,base+step*n})
                                socket.blocked+=int(pos==t.start()||pos==t.end());
                        }
                    }
                    // Only an ordering heuristic. Keep every rank, even
                    // when a continuous strip leaves little service space.
                    if(discrete)for(auto& v:sockets){
                        auto [f,at,d,slots,offset]=v.run;
                        auto occupiedBase=[&](int i){
                            return (!offset&&i>=at&&i<at+v.count)||occupiedTile(pointOn(f,{3+i,2}));
                        };
                        for(int i=max(1,at-1);i<=min(length[f]-2,at+v.count);++i)
                            if(occupiedBase(i-1)&&occupiedBase(i)&&occupiedBase(i+1))++v.blocked;
                    }
                    ranges::stable_sort(sockets,{},[&](const Socket& v){
                        auto [f,at,d,slots,offset]=v.run;
                        return tuple{v.blocked,contact&&bool(contact->facing&(1u<<f)),contact?int(occupied[f]>0):occupied[f],v.count,d,f,at};
                    });
                    auto& socket=sockets[siteDomain.choose({"tap:"+key,id,j},int(sockets.size()))];
                    face=socket.run.face;first=socket.run.first;available=socket.run.slots;
                    arm=socket.hand;count=socket.count;far=arm.distance>1;
                    radial=socket.radial;baseOffset=socket.run.offset;
                }else for(;part<8;part++){
                    face=part%4;far=part>=4;
                    if(occupied[face]==length[face])continue;
                    if(far&&near&&terminal&&distanceUsed[face]==1&&occupied[face]>0&&cuts.empty()&&(!intake||!p.centralized)){
                        arm=pick(partRate,1);
                        Point tap=pointOn(face,{3+occupied[face],1});
                        bool claimed=ranges::any_of(b.tracks,[&](auto& t){
                            return t.ordered&&(t.start()==tap||t.end()==tap);
                        });
                        if(!claimed&&abs(partRate)<=arm.rate+eps){
                            radial=true;far=false;count=1;break;
                        }
                    }
                    int slots=length[face]-occupied[face];
                    arm=choose(partRate,distanceUsed[face],slots);
                    if(!arm.arm)continue;
                    count=pieces==1&&pins.size()<=4?faceHands(id,key,partRate,arm,slots):min(slots,arm.taps(partRate));
                    if(count>=1&&abs(partRate)<=count*arm.rate+eps)break;
                }
                if(!columns){
                    if(part>=8)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
                    available=length[face]-occupied[face];
                    first=radial?occupied[face]:far?length[face]-count:0;
                }
                // Two high-rate pickups in series do not both see a full
                // belt. A distributed feed can approach from both ends.
                double share=partRate/count;
                bool separate=terminal&&intake&&count==2&&!far&&!p.centralized&&cuts.empty()&&
                              -share>p.hw.movingRate(*arm.arm,key,p.maxTier,true,0,-share*(count-1))+eps;
                if(separate&&available>count){
                    // Preserve the old default at rank zero. Split and
                    // serial contacts have different occupancy and service.
                    bool serial=int(pins.size())<=4+part;
                    if(siteDomain.choose({"parallel:"+key,id,j},2))serial=!serial;
                    if(serial){separate=false;share=partRate/++count;}
                }
                for(int a=0;a<count;a++){
                    if(!a||separate){
                        int turnBy=radial?(intake?2:0):separate&&a?3:1;
                        auto& t=b.tracks.emplace_back(Track{key,-1,(face+turnBy)%4,0,{}});
                        t.separateInlet=separate||(intake&&radial);
                        if(discrete&&radial&&!common){
                            if(intake&&!p.entries.contains(key)&&p.repeatAxis<0)t.entry=t.dir;
                            if(!intake)t.separateOutlet=true;
                        }
                        if(!cuts.empty())t.inletGroup=cuts.size()==1?cuts.front().inlet:cuts[j].inlet;
                    }
                    // A long arm may stand farther from a narrow machine.
                    int offset=columns?baseOffset:max(0,arm.distance-length[(face+1)%4]);
                    Point pos=pointOn(face,{3+first+a,2-offset});
                    int index=int(b.assets.size());
                    b.assets.push_back(Asset::straight(pos,arm,(face+(rate<0?0:2))%4,key));
                    b.tracks.back().taps.push_back({id,pos+delta[face]*arm.distance,share,index});
                    if(common){
                        int head=int(b.tracks.size())-1;
                        Track second=b.tracks.back();
                        second.key=peer->second;
                        second.taps.front().amount=graph.rate(p,id,second.key);
                        b.tracks.back().mate=head+1;b.tracks.back().inletLane=0;
                        second.mate=head;second.inletLane=1;
                        b.tracks.push_back(move(second));
                    }
                }
                occupied[face]+=count;
                distanceUsed[face]=arm.distance;
                if(radial&&occupied[face]<length[face])--part;
            }
        };
        int part=0;
        if(m.draw.empty()&&m.charge.empty()){
            // A distributed inlet competes for the same bases as a split one.
            // A radial tap can reuse the remaining tiles of an occupied face.
            if(!columns&&requiredStations>clearTiles)
                throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
            set<tuple<vector<bool>,int,array<int,4>,array<int,4>,vector<Point>>> failed;
            vector<bool> todo(byReach.size(),true);
            optional<Blocked> reason;
            auto place=[&](auto&& self,size_t remaining,int cursor)->bool{
                if(!remaining)return true;
                vector<Point> cells;
                if(columns){
                    for(auto& a:b.assets)cells.push_back(a.p);
                    for(auto& t:b.tracks)for(auto& u:t.taps)cells.push_back(u.p);
                    ranges::sort(cells);
                }
                if(failed.contains({todo,cursor,occupied,distanceUsed,cells}))return false;
                auto saved=occupied,priorDistances=distanceUsed;
                auto tracks=b.tracks.size(),assets=b.assets.size();
                for(size_t i=0;i<byReach.size();++i)if(todo[i]){
                    int next=cursor;
                    try{
                        assign(byReach[i],next);
                        todo[i]=false;
                        if(self(self,remaining-1,next))return true;
                        todo[i]=true;
                    }catch(const Blocked& e){
                        if(!reason)reason=e;
                    }
                    b.tracks.resize(tracks);
                    b.assets.resize(assets);
                    occupied=saved;distanceUsed=priorDistances;
                }
                failed.emplace(todo,cursor,saved,priorDistances,move(cells));
                return false;
            };
            if(!place(place,byReach.size(),0))throw reason.value();
        }else{
            for(auto& key:byReach)assign(key,part);
        }
        for(auto& [key,amount]:m.charge){
            int f=0;
            while(f<4&&occupied[f])++f;
            if(f>=4){
                // A fluid socket or a partial belt face may still have a
                // free adjacent pickup. Reserve its real tiles, not a side.
                auto free=[&](Point q){
                    return ranges::none_of(b.assets,[&](auto& a){return a.p==q;})&&
                           ranges::none_of(b.tracks,[&](auto& t){
                               // The closed return belt has fixed clearance
                               // at both ends even when its taps are free.
                               if(t.ordered&&(t.start()==q||t.end()==q))return true;
                               return ranges::any_of(t.taps,[&](auto& u){return u.p==q;});
                           })&&
                           ranges::none_of(b.charges,[&](auto& c){return ranges::any_of(c.equipment,[&](auto& a){return a.p==q;});});
                };
                bool placed=false;
                for(int d=0;d<4&&!placed;++d)for(int i=0;i<length[d]&&!placed;++i){
                    auto pos=[&](int x,int y){return pointOn(d,{3+x,y});};
                    auto hand=pos(i,2),box=pos(i,1),mark=pos(i,0),end=pos(i,1);
                    if(p.requester){mark=pos(i?i-1:1,1);end=pos(i?i-1:1,2);}
                    if(!free(hand)||!free(box)||!free(mark)||!free(end))continue;
                    addCharge(b,id,key,amount,d,hand,box,mark,end);
                    placed=true;
                }
                if(!placed)throw Blocked(Conflict::Interface,"no free face for startup charge",-1,key);
                continue;
            }
            occupied[f]=length[f];
            auto point=[&](int x,int y){return pointOn(f,{x,y});};
            Point hand=point(3,2),box=point(3,1),marker=point(4,1);
            addCharge(b,id,key,amount,f,hand,box,marker,point(4,2));
        }
        // Charge only the space used by the installed reach. Merely making
        // an extended inserter available must not grow a short-arm layout.
        Point shift{},end=b.size;
        for(auto& track:b.tracks)for(auto& tap:track.taps){
            shift={max(shift.x,-tap.p.x),max(shift.y,-tap.p.y)};
            end={max(end.x,tap.p.x+1),max(end.y,tap.p.y+1)};
        }
        b.size=end;
        if(shift!=Point{}){
            for(auto& [_,device]:b.devices)device.origin=device.origin+shift;
            for(auto& a:b.assets)a.p=a.p+shift;
            for(auto& track:b.tracks)for(auto& u:track.taps)u.p=u.p+shift;
            for(auto& charge:b.charges)for(auto& a:charge.equipment)a.p=a.p+shift;
            for(auto& deposit:b.deposits)deposit.p=deposit.p+shift;
            b.size=b.size+shift;
        }
        return b;
    }
    Bank connect(HandComponent& group){
        for(int id:group.devices){
            auto& m=p.module(id);
            int orientations=!m.slots().empty()?4:m.dimensions.x!=m.dimensions.y?2:1;
            direct.turns[id]=siteDomain.choose({"contact-turn",id,0},orientations);
        }
        auto ports=group.ports(p,siteDomain,[&](int id,const string& key){
            return abs(Netlist::pin(p,id,key).amount)*graph.load[id];
        });
        auto origins=direct.embed(group,siteDomain,ports);
        auto assigned=direct.project(group,origins,ports,&siteDomain);
        if(!assigned)throw Blocked(Conflict::Interface,"direct contact capacity",-1,group.flows.front().key);
        // Update both ledgers before constructing even the first belt tap.
        for(size_t i=0;i<group.flows.size();++i){
            auto& f=group.flows[i];
            double change=(*assigned)[i].rate-f.rate;
            graph.byHand.adjust(f,change);
            graph.carried[f.key]-=change;
            f.rate=(*assigned)[i].rate;
        }
        map<int,unsigned> facing;
        Bank hands;
        set<Point> fixed;
        set<pair<int,string>> beltPins;
        map<int,vector<string>> pins;
        for(int id:group.devices){
            auto at=origins.at(id);
            hands.devices.push_back({id,{at,direct.turn(id),graph.load[id]}});
            auto side=direct.shape(id);
            for(int x=0;x<side.x;++x)for(int y=0;y<side.y;++y)fixed.insert(at+Point{x,y});
            for(auto& pin:p.module(id).pins)if(!pin.fluid&&graph.rate(p,id,pin.key)!=0){
                pins[id].push_back(pin.key);
                beltPins.emplace(id,pin.key);
            }
        }
        // Reserve every selected pipe approach before any hand or residual
        // belt is installed, including those of a later vertex.
        for(int id:group.devices)for(auto& pin:p.module(id).pins)if(pin.fluid){
            auto tile=origins.at(id)+p.module(id).face(pin.slot,direct.turn(id));
            if(!fixed.insert(tile).second)throw Blocked(Conflict::FluidContact,"occupied fluid approach",-1,pin.key);
        }
        for(auto& f:group.flows){
            auto d=(origins.at(f.to)-origins.at(f.from))*2+direct.shape(f.to)-direct.shape(f.from);
            int face=abs(d.x)>abs(d.y)?(d.x>0?1:3):(d.y>0?2:0);
            facing[f.from]|=1u<<face;
            facing[f.to]|=1u<<((face+2)%4);
        }
        if(!direct.install(hands,group.flows,&siteDomain,true,beltPins))
            throw Blocked(Conflict::Interface,"direct arm assignment",-1,group.flows.front().key);
        for(auto& a:hands.assets)fixed.insert(a.p);
        hands.devices.clear();
        auto members=group.devices;
        siteDomain.order("interfaces",members.front(),members);
        map<int,pair<Bank,Point>> cells;
        Point lo{};
        for(int id:members){
            ContactTiles contact{fixed,origins.at(id),facing.at(id),direct.turn(id)};
            auto part=cell(id,pins[id],&contact);
            auto at=origins.at(id)-part.devices.front().second.origin;
            for(auto& a:part.assets)fixed.insert(at+a.p);
            for(auto& t:part.tracks)for(auto& u:t.taps)fixed.insert(at+u.p);
            lo={min(lo.x,at.x),min(lo.y,at.y)};
            cells.try_emplace(id,move(part),at);
        }
        Bank result;
        for(auto& [_,cell]:cells)result.append(p,cell.first,{cell.second-lo});
        // These assets are already expressed in the component frame.
        // There is no independent cell size or pivot for the hand set.
        for(auto& edge:hands.direct)edge.arm+=int(result.assets.size());
        result.direct=move(hands.direct);
        for(auto& arm:hands.assets){
            arm.p=arm.p-lo;
            result.assets.push_back(move(arm));
        }
        // A cell's construction margin is not an occupied rectangle. The
        // joint bank can release it, or may need to grow for an extended
        // arm. Keep the padded placement as an independent alternative.
        Bounds bounds;
        for(auto& [id,device]:result.devices){
            bounds.include(device.origin,1);
            bounds.include(device.origin+p.module(id).extent(device.turn)-Point{1,1},1);
        }
        for(auto& asset:result.assets)bounds.include(asset.p,p.hw.side(asset.name));
        for(auto& track:result.tracks){
            for(auto& tap:track.taps)bounds.include(tap.p,1);
            if(track.dir<0)continue;
            bounds.include(track.start(),1);
            bounds.include(track.end(),1);
        }
        for(auto& tap:result.deposits)bounds.include(tap.p,1);
        auto padded=bounds;
        padded.include({},1);
        padded.include(result.size-Point{1,1},1);
        if(padded.size()!=bounds.size()&&siteDomain.choose({"margin",group.devices.front(),0},2))
            bounds=padded;
        Bank framed;
        framed.append(p,result,{bounds.lo*-1});
        framed.size=bounds.size();
        return framed;
    }
    // Retain a shared arm as one physical resource. A transfer is sized
    // against the sum of its ingredients at machine nameplate speed.
    void assignTransfers(Bank& b)const{
        struct Job {int machine=-1;Point tap{};double demand=0;bool selective=false,shared=false;};
        vector<Job> jobs(b.assets.size());
        for(auto& t:b.tracks)for(auto& u:t.taps)if(u.arm>=0&&u.machine>=0&&u.relay<0){
            Job& j=jobs.at(u.arm);
            require(j.machine<0||(j.machine==u.machine&&j.tap==u.p),"inconsistent shared arm");
            j.machine=u.machine;j.tap=u.p;
            if(t.mate>=0){
                j.selective=t.selective(b.tracks,u);
                j.shared=!j.selective;
            }
            j.demand+=u.amount*p.module(u.machine).cap/graph.load[u.machine];
        }
        for(int i=0;i<int(jobs.size());++i){
            auto& work=jobs[i];auto& a=b.assets[i];
            if(work.machine<0||work.shared||(a.stroke.active()&&a.stroke.to!=a.stroke.from*-1))continue;
            auto device=ranges::find_if(b.devices,[&](auto& v){return v.first==work.machine;});
            require(device!=b.devices.end(),"machine missing from transfer assignment");
            auto outward=delta[(a.dir+(work.demand>0?2:0))%4];
            Transfer selected;
            selected.face(p,a.net,a.p,a.dir,work.tap,device->second.origin,
                          p.module(work.machine).extent(device->second.turn),outward,work.demand,
                          work.selective||p.module(work.machine).filtered.contains(a.net));
            const auto& old=p.hw.at(a.name);
            const double capacity=a.armRate(p.hw);
            if(selected.price!=INT_MAX&&(capacity+eps<abs(work.demand)||selected.cost<old.cost()||
                                        (selected.cost==old.cost()&&selected.capacity>capacity+eps))){
                selected.arm.net=a.net;
                a=move(selected.arm);
            }
        }
    }

    // A waiting hand must be able to release a whole sub-batch without
    // a second recipe or a co-rider providing the last item. Never stack
    // onto a belt whose capacity was computed for single items.
    void assignBatches(Bank& b)const{
        for(auto& t:b.tracks){
            if(t.ordered){
                // Return at most one craft per hand. The producer must
                // release its output together, so the last batch can be
                // collected before it passes the withdrawal tile.
                auto& u=t.taps.back();
                auto& a=b.assets.at(u.arm);
                auto& spec=p.hw.at(a.name);
                double lot=p.module(u.machine).draw.at(t.key);
                if(lot<p.hw.hand(spec,t.key)&&lot>=1&&abs(lot-round(lot))<=eps&&
                   a.stroke.rate(spec,int(round(lot)))>=lot*b.device(u.machine).capacity(p.module(u.machine))*1.25)
                    a.stack=int(round(lot));
                continue;
            }
            if(!p.hw.fullHands||t.dir<0||t.mate>=0||p.boundary.at(t.key)<=eps)continue;
            for(auto& u:t.taps)if(u.amount<0&&u.machine>=0){
                auto& m=p.module(u.machine);
                if(m.fuel==t.key)continue;
                double lot=-Netlist::pin(p,u.machine,t.key).amount;
                if(lot<2||abs(lot-round(lot))>eps)continue;
                auto& arm=b.assets.at(u.arm);
                auto& machine=b.device(u.machine);
                double peak=-u.amount*machine.capacity(m)/machine.load;
                if(peak<1.-eps)continue;
                auto& old=p.hw.at(arm.name);
                int batch=0;
                auto divides=[&](int q){return abs(remainder(lot,double(q)))<eps;};
                for(int q=1;q<=min(255,p.hw.hand(old,t.key));++q)if(divides(q))batch=q;
                for(auto& a:p.hw.arms){
                    if(!a.full||a.cost()>old.cost()||(!arm.stroke.active()&&old.reach!=a.reach)||
                       !arm.stroke.legal(a,arm.dir))continue;
                    for(int q=min(255,p.hw.hand(a,t.key));q>batch;--q)if(divides(q)&&arm.stroke.rate(a,q)>=peak*1.25){
                        arm.name=a.name;arm.stack=batch=q;break;
                    }
                }
            }
        }
    }

    // Match one arm per track to distinct base tiles along a single face.
    // Up to three tracks can be reached from that face. The freed side
    // is part of the packing decision, before power, pin and path search.
    optional<Bank> gather(const vector<int>& ids,int first,int n,int top,int gap,
                          const vector<string>& solids)const{
        int z=p.module(ids[first]).size,ports=int(solids.size());
        if(ports<1||ports>min(3,z))return {};
        Bank b;
        b.size={z+1+ports,z*n+gap};
        for(auto& k:solids)b.tracks.push_back({k,-1,2,0,{}});
        for(int i=0;i<n;++i){
            int id=ids[first+i],y=top+z*i;
            Point origin{1+ports,y};
            b.devices.push_back({id,{origin,0,graph.load[id]}});
            vector<vector<Transfer>> candidates(ports,vector<Transfer>(z));
            for(int k=0;k<ports;++k){
                auto& receiver=p.module(id);
                double cap=receiver.cap;
                // A shared strip may select a lower measured rating. Keep
                // the arm face open until the actual coverage and peak
                // transfer are known. mixCoverage checks every final hand.
                bool adjustableField=p.optimizeBeacons&&receiver.beacon>=0&&receiver.measured.size()>1;
                if(adjustableField)for(auto& [hits,v]:receiver.measured)
                    if(hits&&fcc::rates::atMost(graph.load[id],v.cap))cap=min(cap,v.cap);
                double load=graph.rate(p,id,solids[k])*cap/graph.load[id];
                int d=load<0?3:1;
                bool filter=p.module(id).filtered.contains(solids[k]);
                for(int slot=0;slot<z;++slot){
                    auto& option=candidates[k][slot];
                    if(!p.hw.adjustable){
                        for(auto& arm:p.hw.arms)if(!arm.full&&arm.reach==k+1&&(!filter||arm.filters>0)){
                            bool intake=load<0&&p.boundary.at(solids[k])>0;
                            double rate=p.hw.movingRate(arm,solids[k],intake?p.maxTier:p.hw.count(),intake);
                            if(rate+eps<abs(load)||!option.better(arm,rate))continue;
                            option.price=arm.weight;option.cost=arm.cost();option.capacity=rate;
                            option.arm=Asset::straight({ports,y+slot},{&arm,k+1,rate},d,solids[k]);
                            option.tap={ports-k-1,y+slot};
                        }
                    }else for(int at=0;at<z;++at)
                        option.face(p,solids[k],{ports,y+slot},d,{ports-k-1,y+at},origin,{z,z},{-1,0},load,filter);
                }
            }
            int best=INT_MAX;
            double speed=0;
            array<int,3> taken{},winner{};
            auto match=[&](auto&& self,int k,int price,double rate)->void{
                if(k==ports){
                    if(price<best||(price==best&&rate>speed+eps)){
                        best=price;speed=rate;winner=taken;
                    }
                    return;
                }
                for(int j=0;j<z;++j){
                    auto& v=candidates[k][j];
                    if(v.price==INT_MAX||price+v.price>best||find(taken.begin(),taken.begin()+k,j)!=taken.begin()+k)continue;
                    taken[k]=j;
                    self(self,k+1,price+v.price,rate+v.capacity);
                }
            };
            match(match,0,0,0.);
            if(best==INT_MAX)return {};
            for(int k=0;k<ports;++k){
                auto& v=candidates[k][winner[k]];
                v.arm.net=solids[k];
                b.tracks[k].taps.push_back({id,v.tap,graph.rate(p,id,solids[k]),int(b.assets.size())});
                b.assets.push_back(move(v.arm));
            }
        }
        return b;
    }
    Bank build(const Row& row,int first,int n,int liquids,bool gathered,bool opposed,
               const SupplySpacing* spacing=nullptr,int bundleRank=0){
        Bank b;
        const auto& ids=row.devices;
        auto& m=p.module(ids[first]);
        int z=m.size;
        int gap=liquids>1&&n==1?4:(z==2||n==1||m.pins.size()>4)?2:clearance;
        if(p.inventory&&n==1&&z>=3&&m.pins.size()<=4&&liquids<=1)gap=clearance;
        int top=gap/2;
        const int stations=row.coupled()?int(max(ids.size(),row.suppliers.size())):n;
        b.size.y=z*stations+gap+(spacing?spacing->offset(stations-1):0);
        auto count=[&](const vector<int>& devices){return row.coupled()?int(devices.size()):n;};
        // Centre unequal columns on a common pitch. The gaps are available
        // to outside bases, power poles and other routes.
        auto yAt=[&](const vector<int>& devices,int i){
            return top+int(round(z*((i+.5)*stations/count(devices)-.5)))+(spacing?spacing->offset(i):0);
        };
        auto addArm=[&](Point q,int d,const string& key,Hardware::Pick choice){
            int id=int(b.assets.size());b.assets.push_back(Asset::straight(q,choice,d,key));return id;
        };
        auto makeTrack=[&](const string& key,int dir)->Track&{
            b.tracks.push_back({key,-1,dir,0,{}});return b.tracks.back();
        };
        auto keys=[&](const vector<int>& devices){
            vector<string> pins;
            auto load=[&](const string& key){
                double peak=0;
                for(int i=first;i<first+count(devices);i++)peak=max(peak,abs(graph.rate(p,devices[i],key)));
                return peak;
            };
            for(auto& x:p.module(devices[first]).pins)
                if(!x.fluid&&(x.key!=row.via||load(x.key)>0))pins.push_back(x.key);
            stable_sort(pins.begin(),pins.end(),[&](auto& a,auto& other){return load(a)>load(other);});
            return pins;
        };
        auto put=[&](const vector<int>& devices,int left,int turn){
            for(int i=0;i<count(devices);i++){
                int id=devices[first+i];
                b.devices.push_back({id,{{left,yAt(devices,i)},turn,graph.load[id]}});
            }
        };
        // Each face has a near belt and a second belt reached by a long arm.
        auto belt=[&](const vector<int>& devices,int left,int sign,int offset,const string& key,
                       int shift=0,int reserve=0,bool selective=false){
            int x=sign<0?left-1:left+z;
            const auto& portions=feeds.get(devices[first],key);
            if(count(devices)==1&&portions.size()>1){
                if(portions.size()>2||z<2)throw Blocked(Conflict::Interface,"shared supply face",-1,key);
                int id=devices[first],d=sign<0?3:1;
                for(int j=0;j<2;++j){
                    Point base{x,yAt(devices,0)+(j?z-1:0)};
                    auto& part=portions[j];
                    auto arm=p.hw.pick(key,part.rate,offset,p.module(id).filtered.contains(key));
                    if(arm.rate+eps<part.rate||ranges::find(b.assets,base,&Asset::p)!=b.assets.end())
                        throw Blocked(Conflict::Interface,"shared supply pickup",-1,key);
                    auto& track=makeTrack(key,j?2:0);
                    track.inletGroup=part.inlet;
                    track.taps.push_back({id,base+Point{sign*offset,0},-part.rate,addArm(base,d,key,arm)});
                }
                return;
            }
            auto& track=makeTrack(key,2);
            for(int i=0;i<count(devices);i++){
                int id=devices[first+i];
                int y=yAt(devices,i)+(offset==2?(z==3&&i==0&&(count(devices)>1||top==0)?2:0):1)+shift;
                double q=graph.rate(p,id,key);
                if(q==0)continue; // a neighbor, not this machine, needs the residual belt
                int d=sign<0?3:1;
                // Split a high-rate transfer over distinct adjacent taps.
                // Each arm owns its own pickup/drop tile and share of the cut.
                int base=yAt(devices,i);
                vector<int> slots;
                for(int yy=base;yy<base+z;yy++)
                    if(ranges::find(b.assets,Point{x,yy},&Asset::p)==b.assets.end()&&
                       ranges::none_of(b.tracks,[&](auto& t){
                           return t.dir<0&&ranges::find(t.taps,Point{x,yy},&Tap::p)!=t.taps.end();
                       }))slots.push_back(yy);
                bool both=!selective&&q<0&&p.boundary.at(key)>0;
                int available=max(0,int(slots.size())-reserve);
                auto pick=p.hw.beltPick(key,q,offset,selective||p.module(id).filtered.contains(key),
                                        both?p.maxTier:p.hw.count(),both,available);
                double capacity=pick.rate;
                int arms=faceHands(id,key,q,pick,available);
                // Before committing several bases (or rejecting this row),
                // try a single angled stroke on the same machine face. Size
                // it for peak demand, not the average load of a partial row.
                if(p.hw.adjustable&&(arms>1||abs(q)>capacity+eps)){
                    Transfer single;
                    double peak=q*p.module(id).cap/graph.load[id];
                    for(int slot:slots)for(int at=base;at<base+z;++at)
                        single.face(p,key,{x,slot},q<0?d:(d+2)%4,{x+sign*offset,at},
                                    {left,base},{z,z},{sign,0},peak,selective||p.module(id).filtered.contains(key));
                    if(single.price!=INT_MAX&&(single.price<=arms*pick.arm->weight||abs(q)>arms*capacity+eps)){
                        single.arm.net=key;
                        track.taps.push_back({id,single.tap,q,int(b.assets.size())});
                        b.assets.push_back(move(single.arm));
                        continue;
                    }
                }
                if(arms<1||abs(q)>arms*capacity+eps)throw Blocked(Conflict::Capacity,"inserter capacity",-1,key);
                stable_sort(slots.begin(),slots.end(),[&](int a,int c){return abs(a-y)<abs(c-y);});
                slots.resize(arms);
                ranges::sort(slots);
                for(int slot:slots){
                    int arm=addArm({x,slot},q<0?d:(d+2)%4,key,pick);
                    track.taps.push_back({id,{x+sign*offset,slot},q/arms,arm});
                }
            }
        };
        auto face=[&](const vector<int>& devices,int left,int sign,const vector<string>& facePins){
            require(facePins.size()<=2,"too many ports on face");
            for(int k=0;k<int(facePins.size());k++)belt(devices,left,sign,k+1,facePins[k]);
        };
        struct SharedInput {
            array<string,2> keys;
            vector<Hardware::Pick> pickups;
        };
        int pairIndex=0;
        auto pairInputs=[&](vector<string>& remaining,int needed=1){
            // A shared pickup must carry both ingredients. Keep high-volume
            // inputs on a near arm unless both can be served by the long arm.
            // Other rows may withdraw upstream. Reserve at most one
            // mixed tail per material and never put a mixed stop inside
            // the prefix interleaving required by an overloaded trunk.
            set<int> owners;
            auto terminal=[&](const string& k){
                if(graph.rate(p,ids[first],k)>=0||p.entry(k).through||p.outgoing(k)>0||p.retention.contains(k)||feeds.counts.contains(k))return false;
                if(graph.consumers.at(k)==n)return true;
                if(graph.carried.contains(k)&&graph.carried.at(k)>p.hw.lane(k)+eps)return false;
                for(auto& bank:banks)for(auto& t:bank.tracks)if(t.key==k&&t.mate>=0){
                    for(auto& tap:t.taps)if(tap.machine>=0)owners.insert(tap.machine);
                    return false;
                }
                return true;
            };
            set<string> available;
            for(auto& key:remaining)if(terminal(key))available.insert(key);
            LanePairs domain(int(remaining.size()));
            map<LanePairs::Edge,vector<Hardware::Pick>> hands;
            for(int a=0;a<int(remaining.size());a++)if(available.contains(remaining[a])){
                for(int c=a+1;c<int(remaining.size());c++)if(available.contains(remaining[c])){
                    const auto& one=remaining[a];
                    const auto& two=remaining[c];
                    vector<Hardware::Pick> pickups;
                    for(int i=first;i<first+n;++i){
                        auto pick=Asset::sharedPickup(p.hw,2,one,graph.rate(p,ids[i],one),
                                                       two,graph.rate(p,ids[i],two));
                        if(!pick.arm)break;
                        pickups.push_back(pick);
                    }
                    if(int(pickups.size())==n){
                        domain.allow(a,c);
                        hands.emplace(LanePairs::Edge{a,c},move(pickups));
                    }
                }
            }
            auto options=domain.choices(domain.all(),needed);
            if(options.empty()){
                // A previous row owns a scarce terminal. Reopen that
                // decision, even if a shorter local span can also work.
                if(!owners.empty())for(auto& prior:graph.rows){
                    if(!prior.via.empty()||ranges::none_of(prior.devices,[&](int id){return owners.contains(id);}))continue;
                    int owner=prior.devices.front();
                    if(ranges::any_of(alternatives,[&](auto& a){
                        return a.first==owner&&a.kind==Alternative::Faces&&a.mode=="perimeter";
                    })&&ranges::none_of(alternatives,[&](auto& a){
                        return a.first==owner&&a.kind==Alternative::ReleaseLanes;
                    }))alternatives.insert(alternatives.begin(),{owner,"perimeter",Alternative::ReleaseLanes,prior.devices});
                }
                Blocked failure(Conflict::Interface,"no feasible terminal pair",-1,m.key);
                failure.terminalMatching=true;
                if(auto it=laneOffers.find(ids[first]);it!=laneOffers.end()&&needed==1){
                    int rank=0;
                    for(auto& pair:it->second){
                        ++rank;
                        if(available.contains(pair.a)&&available.contains(pair.b))failure.terminalBundles.push_back(rank);
                    }
                }
                throw failure;
            }
            ranges::stable_sort(options,{},[&](auto edge){
                return int(graph.consumers.at(remaining[edge.first])>n)+int(graph.consumers.at(remaining[edge.second])>n);
            });
            int rank=siteDomain.choose({"terminal-pair",ids[first],pairIndex++},2*int(options.size()));
            auto [ia,ic]=options[rank/2];
            SharedInput mixed{{remaining[ia],remaining[ic]},move(hands.at({ia,ic}))};
            if(rank%2)swap(mixed.keys[0],mixed.keys[1]);
            remaining.erase(remaining.begin()+ic);
            remaining.erase(remaining.begin()+ia);
            return mixed;
        };
        auto commonBelt=[&](const SharedInput& mixed,int left,int sign,int offset){
            int start=int(b.tracks.size()),armX=sign<0?left-1:left+z;
            int x=armX+2*sign;
            for(int k=0;k<2;k++){
                auto& t=makeTrack(mixed.keys[k],2);
                t.mate=start+1-k;t.entry=k?3:1;t.feed={x+2*k-1,top-1};
                for(int i=0;i<n;i++){
                    int id=ids[first+i],y=top+z*i+offset;
                    int arm=k?b.tracks[start].taps[i].arm:addArm({armX,y},sign<0?3:1,mixed.keys[0],mixed.pickups[i]);
                    t.taps.push_back({id,{x,y},graph.rate(p,id,t.key),arm});
                }
            }
        };
        auto solids=keys(ids);
        InletPairing inlets;
        if(p.mixedInputs&&row.via.empty()&&!liquids){
            inlets=pairedWithdrawals(ids,first,n,solids);
            if(!inlets.empty()&&n==1)return cell(ids[first],solids,nullptr,inlets);
        }
        auto needsSplit=[&](int id,const vector<string>& pins){
            return ranges::any_of(pins,[&](const string& k){
                return abs(graph.rate(p,id,k))>stationCapacity(k)+eps;
            });
        };
        if(n==1&&row.via.empty()&&(m.maturation||!m.squareRow()||!p.hw.limit(1)||needsSplit(ids[first],solids)))return cell(ids[first],solids);
        const auto selected=faces.find(ids.front());
        const string_view form=selected==faces.end()?string_view{}:string_view(selected->second);
        // Select which logical inputs occupy a pair of lanes independently
        // of which machine face, reach and pickup will serve them. Rank zero
        // keeps the existing set of independent tracks.
        vector<Bundle> options;
        if(row.via.empty()&&m.draw.empty()&&m.charge.empty()&&form!="perimeter"&&!feeds.split(ids[first])&&solids.size()<=5){
            vector<string> eligible;
            for(auto& k:solids){
                if(p.entry(k).through||p.outgoing(k)>eps||p.retention.contains(k))continue;
                double load=0;
                for(int j=first;j<first+n;++j){
                    double rate=graph.rate(p,ids[j],k);
                    if(rate>=0||feeds.get(ids[j],k).size()>1){load=0;break;}
                    load-=rate;
                }
                if(load<=eps||load>p.hw.lane(k)+eps)continue;
                for(auto& peer:eligible){
                    if(z>=2&&ranges::any_of(p.hw.arms,[](auto& a){return !a.full&&a.filters>0;}))
                        options.push_back({peer,k,false});
                    if(!m.filtered.contains(k)&&!m.filtered.contains(peer))options.push_back({peer,k,true});
                }
                eligible.push_back(k);
            }
        }
        int rank=bundleRank?bundleRank:siteDomain.choose({"lanes",ids[first],0},int(options.size())+1);
        if(!bundleRank){
            if(!options.empty())laneOffers[ids[first]]=options;
            else laneOffers.erase(ids[first]);
        }
        map<string,Bundle> bundles;
        if(rank){
            const auto& pair=options[rank-1];
            bundles.emplace(pair.a,pair);
            if(top<1){++top;++b.size.y;}
        }else{
            int index=0;
            for(auto& [a,peer]:inlets){
                bool one=z<2||!siteDomain.choose({"inlet-hands",ids[first],index++},2);
                bundles.emplace(a,Bundle{a,peer,one});
            }
        }
        for(auto& [_,pair]:bundles)erase(solids,pair.b);
        if(bundles.empty()&&n==1&&row.via.empty()&&(form=="perimeter"||
           (form!="separate"&&solids.size()>size_t(liquids==1?1:2)&&p.hw.limit(2)==0&&m.draw.empty()&&m.charge.empty())))
            return cell(ids[first],solids);
        if(bundles.empty()&&form.empty()&&gathered&&liquids==0&&row.via.empty()&&m.draw.empty()&&!feeds.split(ids[first]))
            if(auto one=gather(ids,first,n,top,gap,solids))return move(*one);
        if(!m.draw.empty()||!m.charge.empty()){
            require(n==1,"a startup point belongs to exactly one machine");
            stable_partition(solids.begin(),solids.end(),[&](auto& k){return m.draw.contains(k);});
            return cell(ids[first],solids);
        }
        if(n==1&&row.via.empty()&&z>=3&&feeds.split(ids[first]))return cell(ids[first],solids);
        // Allocate by reach, not item identity. Each face has up to two
        // independent belts. A pipe can cross both if its buried span and
        // the remaining inserter bases permit it. Keep the actual socket
        // free when assigning the hands. There are at most 4! permutations.
        if(row.via.empty()&&!liquids&&solids.size()<=4){
            // A dedicated external feed can take recipe-sized batches.
            // A shared feed must keep its place in the pickup order.
            // At equal rates favour a final drop that can clear every craft.
            for(int i=2;i<int(solids.size());++i){
                auto& out=solids[i];
                double rate=graph.rate(p,ids[first],out);
                if(rate<=0||p.outgoing(out)<=0||m.stochastic.contains(out)||graph.consumers.contains(out))continue;
                auto handles=[&](const string& key,int reach,double swings){
                    return ranges::any_of(p.hw.arms,[&](const auto& a){
                        return !a.full&&a.covers(reach)&&a.swings+eps>=swings&&
                               p.hw.movingRate(a,key,key==out?p.hw.count():p.maxTier,key!=out)+eps>=rate&&(!m.filtered.contains(key)||a.filters>0);
                    });
                };
                if(handles(out,2,m.cap)||!handles(out,1,m.cap))continue;
                for(int j=1;j>=0;--j){
                    auto& in=solids[j];
                    if(abs(graph.rate(p,ids[first],in)+rate)>eps||p.boundary.at(in)<=0||
                       graph.consumers.at(in)!=1||!handles(in,2,0))continue;
                    swap(in,out);break;
                }
            }
        }
        if(form=="separate"||!bundles.empty()){
            if(solids.size()>4)throw Blocked(Conflict::Interface,"face capacity",-1,m.key);
            int turn=liquids?array{3,1,0,2}[m.pins.front().slot/z]:0;
            array<const Pin*,2> wet{};
            for(auto& pin:m.pins)if(pin.fluid){
                auto socket=fluidFace(pin.slot,turn,z);
                int side=socket.x<0?0:1;
                if((socket.x!=-1&&socket.x!=z)||wet[side])
                    throw Blocked(Conflict::Interface,"fluid face conflicts with pickups",-1,m.key);
                wet[side]=&pin;
            }
            vector<int> order(solids.size());
            iota(order.begin(),order.end(),0);
            // A far-only arm can require an empty near belt position.
            // Empty slots are interchangeable, so there are still at most 4! orders.
            if(ranges::any_of(solids,[&](auto& k){return graph.rate(p,ids[first],k)>0&&p.hw.layers(k)>1;}))
                order.resize(4,int(solids.size()));
            bool specified=siteDomain.order("face",ids[first],order);
            int height=b.size.y;
            do{
                b=Bank{};
                int lanes[2]{},hands[2]{};
                for(int i=0;i<int(order.size());++i)if(order[i]<int(solids.size())){
                    lanes[i%2]=i/2+1;
                    ++hands[i%2];
                    if(auto it=bundles.find(solids[order[i]]);it!=bundles.end()&&!it->second.one)++hands[i%2];
                }
                if(hands[0]+int(wet[0]!=nullptr)>z||hands[1]+int(wet[1]!=nullptr)>z)continue;
                if((wet[0]&&lanes[0]+1>p.hw.pipeReach)||(wet[1]&&lanes[1]+1>p.hw.pipeReach))continue;
                auto width=[&](int side){return 1+lanes[side]+2*int(wet[side]!=nullptr);};
                int left=width(0);
                b.size={left+z+width(1),height};
                put(ids,left,turn);
                for(int side:{0,1})if(wet[side]){
                    auto& pin=*wet[side];
                    auto q=fluidFace(pin.slot,turn,z);
                    int span=1+lanes[side],sign=side?1:-1;
                    auto& t=makeTrack(pin.key,-1);
                    if(lanes[side])t.bypass={sign*span,0};
                    int x=left+q.x+sign*(lanes[side]?span+1:1);
                    for(int y=top+q.y;y<=top+q.y+z*(n-1);++y)t.manifold.push_back({x,y});
                    for(int j=0;j<n;++j){
                        int id=ids[first+j];
                        t.taps.push_back({id,Point{left,top+j*z}+q,graph.fluidRate(p,id,pin),-1});
                    }
                }
                try{
                    for(int i=0;i<int(order.size());++i)if(order[i]<int(solids.size())){
                        int side=i%2,reach=i/2+1;
                        int sign=side?1:-1;
                        auto& key=solids[order[i]];
                        auto found=bundles.find(key);
                        if(found==bundles.end()){
                            belt(ids,left,sign,reach,key,0,lanes[side]-reach);
                            continue;
                        }
                        int start=int(b.tracks.size()),base=side?left+z:left-1,x=base+reach*sign;
                        auto* bundle=&found->second;
                        if(bundle->one){
                            makeTrack(key,2);makeTrack(bundle->b,2);
                            for(int j=0;j<n;++j){
                                int id=ids[first+j],y=yAt(ids,j);
                                double q=graph.rate(p,id,key),v=graph.rate(p,id,bundle->b);
                                auto pick=Asset::sharedPickup(p.hw,reach,key,q,bundle->b,v,rank?p.hw.count():p.maxTier);
                                while(y<yAt(ids,j)+z&&(ranges::find(b.assets,Point{base,y},&Asset::p)!=b.assets.end()||
                                      (wet[side]&&y-yAt(ids,j)==fluidFace(wet[side]->slot,turn,z).y)))++y;
                                if(!pick.arm||y==yAt(ids,j)+z)throw Blocked(Conflict::Interface,"shared pickup",-1,key);
                                int arm=addArm({base,y},side?1:3,key,pick);
                                b.tracks[start].taps.push_back({id,{x,y},q,arm});
                                b.tracks[start+1].taps.push_back({id,{x,y},v,arm});
                            }
                        }else{
                            belt(ids,left,sign,reach,key,0,lanes[side]-reach+1,true);
                            belt(ids,left,sign,reach,bundle->b,0,lanes[side]-reach,true);
                        }
                        for(int j=0;j<2;++j){
                            auto& track=b.tracks[start+j];
                            track.mate=start+1-j;track.entry=j?3:1;
                            if(rank)track.feed={x+2*j-1,top-1};
                            else{
                                track.inletLane=j;
                                track.inletOffset=max(0,track.taps.front().p.y-b.tracks[track.mate].taps.front().p.y);
                            }
                        }
                    }
                    return b;
                }catch(const Blocked& e){
                    if(e.conflict!=Conflict::Capacity&&e.conflict!=Conflict::Interface)throw;
                }
            }while(!specified&&next_permutation(order.begin(),order.end()));
            throw Blocked(Conflict::Interface,"face capacity",-1,m.key);
        }
        if(n==1&&row.via.empty()&&liquids>=2&&z>=3&&solids.size()>4)return cell(ids[first],solids);
        if(n==1&&liquids==1&&z>=3&&(solids.size()>=4||(!solids.empty()&&
           (abs(graph.rate(p,ids[first],solids.front()))>min(p.hw.lane(solids.front())/2,p.hw.limit(1,solids.front())*z)+eps||
            (solids.size()>1&&abs(graph.rate(p,ids[first],solids[1]))>p.hw.limit(2,solids[1])+eps)))))
            return cell(ids[first],solids);
        if(n==1&&!liquids&&!solids.empty()&&row.via.empty()&&z>=3&&
           (solids.size()>4||abs(graph.rate(p,ids[first],solids.front()))>p.hw.limit(1,solids.front())+eps||
            (solids.size()>2&&abs(graph.rate(p,ids[first],solids[2]))>p.hw.limit(2,solids[2])+eps)))
            return cell(ids[first],solids);
        if(!row.via.empty()){
            auto sources=keys(row.suppliers);
            int supplier=row.suppliers[first],span=p.module(supplier).size;
            int a=int(sources.size())+1,c=a+span+1;
            bool perimeter=n==1&&!row.coupled()&&(span!=z||max(sources.size(),solids.size())>size_t(1+(p.hw.limit(2)>0))||
                           feeds.split(supplier)||feeds.split(ids[first])||form=="perimeter"||
                           needsSplit(supplier,sources)||needsSplit(ids[first],solids));
            if(perimeter){
                // Assemble two independently solved perimeters around a
                // common contact. All other faces remain available to belts.
                b={};
                Point from{0,max(0,(z-span)/2)},to{span+1,max(0,(span-z)/2)};
                set<Point> fixed;
                for(auto [at,side]:{pair{from,span},pair{to,z}})
                    for(int x=0;x<side;++x)for(int y=0;y<side;++y)fixed.insert(at+Point{x,y});
                ContactTiles inletSide{fixed,from,1u<<1},outletSide{fixed,to,1u<<3};
                auto left=cell(supplier,sources,&inletSide);
                auto offset=from-left.devices.front().second.origin;
                for(auto& arm:left.assets)fixed.insert(offset+arm.p);
                for(auto& t:left.tracks)for(auto& tap:t.taps)fixed.insert(offset+tap.p);
                auto right=cell(ids[first],solids,&outletSide);
                c=left.devices.front().second.origin.x+span+1;
                b.append(p,left,{{0,max(0,(z-span)/2)}});
                b.append(p,right,{{c-right.devices.front().second.origin.x,max(0,(span-z)/2)}});
            }else{
                put(row.suppliers,a,0);put(ids,c,0);
                face(row.suppliers,a,-1,sources);face(ids,c,1,solids);
                b.size.x=c+z+1+int(solids.size());
            }
            vector<Shipment> edges;
            if(row.coupled())edges=row.edges;
            else edges.assign(row.edges.begin()+first,row.edges.begin()+first+n);
            optional<Bank> best,chosen;
            tuple<int,int,double> score{INT_MAX,INT_MAX,0.};
            int receiver=ids[first];
            auto wanted=requestedOffsets.find(receiver);
            vector<DirectOffset> contacts;
            DirectOffset preferred{};
            // Try the common aisle, touching sides and staggered columns.
            // Every port on the moving side follows the corresponding body.
            auto tryPair=[&](Point shift){
                Bank candidate=b;
                candidate.size.x+=shift.x;
                for(auto& [_,v]:candidate.devices)if(v.origin.x>=c)v.origin=v.origin+shift;
                for(auto& arm:candidate.assets)if(arm.p.x>=c)arm.p=arm.p+shift;
                for(auto& t:candidate.tracks)for(auto& u:t.taps)if(u.p.x>=c)u.p=u.p+shift;
                if(!direct.install(candidate,edges,p.hw.adjustable?nullptr:&siteDomain))return;
                int cost=0;
                double slack=0;
                for(auto& link:candidate.direct){
                    auto& arm=candidate.assets[link.arm];
                    cost+=p.hw.at(arm.name).weight;
                    slack+=(arm.stack?-1:1)*arm.armRate(p.hw)/link.flow.rate;
                }
                int area=candidate.size.x*candidate.size.y;
                auto rank=opposed?tuple{cost,area,-slack}:tuple{area,cost,-slack};
                DirectOffset contact{supplier,shift.x,shift.y};
                if(p.hw.adjustable)contacts.push_back(contact);
                if(wanted!=requestedOffsets.end()&&wanted->second==contact)chosen=candidate;
                if(rank<score){score=rank;preferred=contact;best=move(candidate);}
            };
            tryPair({});
            if(p.hw.adjustable){
                tryPair({-1,0});
                if(gap>=2&&!perimeter){
                    for(int dy:{-1,1}){
                        tryPair({-1,dy});
                        tryPair({0,dy});
                    }
                }
            }
            if(!best)throw Blocked(Conflict::Interface,"unreachable direct transfers",-1,row.via);
            if(!p.hw.adjustable)return move(*best);
            // A beacon trial can shorten this row and rebuild it. Only the
            // contacts of the final section belong to its external boundary.
            if(!proposedOffsets.insert(receiver).second){
                offsets.erase(receiver);
                erase_if(alternatives,[&](auto& v){return v.kind==Alternative::Offset&&v.first==receiver;});
            }
            auto alignment=chosen?wanted->second:preferred;
            if(alignment!=preferred)offsets[receiver]=alignment;
            for(auto& contact:contacts)if(contact!=alignment){
                Alternative option{receiver,{},Alternative::Offset};
                if(contact!=preferred)option.contact=contact;
                alternatives.push_back(move(option));
            }
            // Price contacts with their default matching. Reassign arm
            // bases on the selected contact alone, preserving its offset.
            auto& winner=chosen?*chosen:*best;
            winner.assets.resize(winner.assets.size()-winner.direct.size());
            winner.direct.clear();
            if(!direct.install(winner,edges,&siteDomain))
                throw Blocked(Conflict::Interface,"direct arm assignment",-1,row.via);
            return move(winner);
        }else if(liquids==2&&n>1){
            // Each fluid owns a header parallel to the machine row. A socket
            // crosses the first header (or a near belt) using two pipe ends.
            auto& firstPin=m.pins[0];auto& secondPin=m.pins[1];
            int turn=array{3,1,0,2}[firstPin.slot/z];
            auto a=fluidFace(firstPin.slot,turn,z),c=fluidFace(secondPin.slot,turn,z);
            bool together=c.x<0;
            bool mixed=solids.size()==3;
            if(together&&mixed)throw Blocked(Conflict::Interface,"shared fluid face has too many pickups",-1,m.key);
            SharedInput pair;
            if(mixed)pair=pairInputs(solids);
            auto near=[&](int k){
                for(int i=first;i<first+n;++i)
                    if(abs(graph.rate(p,ids[i],solids[k]))>p.hw.limit(2,solids[k])+eps)return true;
                return false;
            };
            bool leftNear=together||(!solids.empty()&&near(0));
            bool rightNear=!together&&!mixed&&solids.size()>1&&near(1);
            int left=leftNear?4:solids.empty()?2:3;
            int right=together?1+int(solids.size()):rightNear||mixed?4:solids.size()>1?3:2;
            b.size.x=left+z+right;
            put(ids,left,turn);
            auto header=[&](const Pin& wet,Point socket,bool cross){
                int side=socket.x<0?-1:1;
                auto& t=makeTrack(wet.key,-1);
                if(cross)t.bypass={2*side,0};
                int x=left+socket.x+side*(cross?3:1);
                for(int y=top+socket.y;y<=top+socket.y+z*(n-1);++y)t.manifold.push_back({x,y});
                for(int i=0;i<n;++i){
                    int id=ids[first+i];
                    t.taps.push_back({id,Point{left,top+z*i}+socket,graph.fluidRate(p,id,wet),-1});
                }
            };
            header(firstPin,a,!together&&leftNear);
            header(secondPin,c,together||rightNear);
            if(together)face(ids,left,1,solids);
            else{
                if(mixed)commonBelt(pair,left,1,c.y==1?2:1);
                for(int k=0;k<int(solids.size());k++){
                    int sign=k?1:-1,offset=(k?rightNear:leftNear)?1:2;
                    if((k?rightNear:leftNear)){belt(ids,left,k?1:-1,1,solids[k]);continue;}
                    auto& lane=makeTrack(solids[k],2);
                    for(int i=0;i<n;i++){
                        int id=ids[first+i];
                        double q=graph.rate(p,id,solids[k]);
                        Point pos{left+(sign<0?-1:z),top+z*i+((k?c.y:a.y)==1?0:1)};
                        auto arm=p.hw.beltPick(solids[k],q,offset,m.filtered.contains(solids[k]));
                        int aid=addArm(pos,(q>0)==(sign>0)?3:1,solids[k],arm);
                        lane.taps.push_back({id,pos+Point{sign*offset,0},q,aid});
                    }
                }
            }
        }else if(liquids==1){
            // The pipe occupies the left face. A 2x2 device still has two
            // pickup positions on the other side, including the no-belt case.
            require(solids.size()<=(z==2?2u:5u),"unsupported wet face "+m.key);
            auto wet=*ranges::find(m.pins,true,&Pin::fluid);
            int turn=array{3,1,0,2}[wet.slot/z];
            int left=solids.size()==5?4:solids.size()>=3?3:2;
            put(ids,left,turn);
            Point socket=fluidFace(wet.slot,turn,z);
            auto& t=makeTrack(wet.key,-1);
            for(int y=top+socket.y;y<=top+socket.y+z*(n-1);y++)t.manifold.push_back({left-2,y});
            for(int i=0;i<n;i++){
                int id=ids[first+i];
                t.taps.push_back({id,Point{left,top+z*i}+socket,graph.fluidRate(p,id,wet),-1});
            }
            bool shared=solids.size()>=4;
            if(shared){
                auto pair=pairInputs(solids,solids.size()==5?2:1);
                commonBelt(pair,left,1,1);
            }
            if(shared&&solids.size()==3){
                auto pair=pairInputs(solids);
                commonBelt(pair,left,-1,socket.y==1?2:1);
            }else if(solids.size()==3||(shared&&solids.size()==2)){
                auto key=solids.back();solids.pop_back();
                auto& lane=makeTrack(key,2);
                for(int i=0;i<n;i++){
                    int id=ids[first+i];double q=graph.rate(p,id,key);
                    int y=top+z*i+(socket.y==1?(i==0&&n>1?2:0):1);
                    int arm=addArm({left-1,y},q<0?3:1,key,p.hw.beltPick(key,q,2,m.filtered.contains(key)));
                    lane.taps.push_back({id,{left-3,y},q,arm});
                }
            }
            if(shared){
                belt(ids,left,1,1,solids[0],1);
                b.size.x=left+z+4;
            }else{
                face(ids,left,1,solids);b.size.x=left+z+1+int(solids.size());
            }
        }else if(solids.size()==5){
            // A terminal pair can share the two lanes without a separator.
            auto mixed=pairInputs(solids);
            int left=4;
            put(ids,left,0);
            b.size.x=left+z+3;
            face(ids,left,1,{solids[0],solids[2]});
            belt(ids,left,-1,1,solids[1],1);
            commonBelt(mixed,left,-1,1);
        }else{
            require((liquids||!solids.empty())&&solids.size()<=4,"unsupported device");
            vector<string> a,c;
            for(int i=0;i<int(solids.size());i++)((i%2!=0)?c:a).push_back(solids[i]);
            int turn=0;
            for(;turn<4;++turn){
                bool blocked=false;
                for(auto& pin:m.pins)if(pin.fluid){
                    auto q=fluidFace(pin.slot,turn,z);
                    if((q.x<0&&!a.empty())||(q.x==z&&!c.empty()))blocked=true;
                }
                if(!blocked)break;
            }
            if(turn==4)throw Blocked(Conflict::Interface,"fluid face conflicts with pickups",-1,m.key);
            int left=max(liquids?2:1,1+int(a.size()));
            put(ids,left,turn);face(ids,left,-1,a);face(ids,left,1,c);
            b.size.x=left+z+max(liquids?2:1,1+int(c.size()));
            for(auto& x:m.pins)if(x.fluid){
                auto& t=makeTrack(x.key,-1);
                t.taps.push_back({ids[first],Point{left,top}+fluidFace(x.slot,turn,z),
                                  graph.fluidRate(p,ids[first],x),-1});
            }
        }
        return b;
    }
};
}

#include "placement/recycle_rows.hpp"
#include "placement/discharge.hpp"
#include "placement/collection.hpp"
#include "placement/staging.hpp"
#include "placement/beacon_rows.hpp"
#include "placement/fluid_rows.hpp"
