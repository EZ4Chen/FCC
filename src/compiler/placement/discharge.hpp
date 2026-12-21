#pragma once

namespace physical {
// A furnace can discharge to a bin or retain products for parallel pickup
// when an inserter occupies the ejection tile. An empty tile spills items.
inline Bank Mapping::discharge(int id){
    const auto& m=p.module(id);
    struct Output {string key;double rate;};
    vector<Output> outputs;
    bool produces=false,sorter=m.freshness.empty()&&p.buffer.slots>0;
    string input;
    double intake=0;
    for(auto& pin:m.pins){
        if(pin.fluid)throw Blocked("unsupported discharge fluid",-1,pin.key);
        auto& key=pin.key;
        double q=graph.rate(p,id,key);
        double back=m.draw.contains(key)?m.draw.at(key)*graph.load[id]:0.;
        if(q<0||back){
            if(!input.empty())throw Blocked("multiple automatic furnace feeds",-1,key);
            input=key;intake=back?back:-q;
        }
        q+=back;
        if(q<=eps)continue;
        produces=true;
        if(!sorter)continue;
        // Only the relay needs a filtered pickup per withdrawal. A missing
        // filter or an oversized relay must not veto independent transfers.
        if(ranges::none_of(p.hw.arms,[&](auto& a){
            return p.hw.usable(a,key,1,true,p.hw.layers(key));
        })){sorter=false;continue;}
        auto arm=p.hw.beltPick(key,q,1,true);
        double needed=max(1.,ceil(q/min(arm.rate,p.hw.lane(key))-eps));
        if(needed+outputs.size()>fcc::geometry::axisLimit){sorter=false;continue;}
        int count=int(needed);
        for(int j=0;j<count;++j)outputs.push_back({key,q/count});
    }
    if(!produces||!intake||!m.charge.empty()||feeds.split(id))throw Blocked("unsupported automatic discharge",-1,m.key);
    ranges::stable_sort(outputs,greater{},&Output::rate);
    auto transferFor=[&](int first,int filters){
        const Hardware::Arm* best=nullptr;
        for(auto& a:p.hw.arms)if(!a.full&&a.reach==1&&a.filters>=filters){
            double load=0;
            for(int j=first;j<int(outputs.size());++j)
                load+=outputs[j].rate/(p.hw.hand(a,outputs[j].key)*a.swings);
            if(load<=1+eps&&(!best||a.cost()<best->cost()))best=&a;
        }
        return best;
    };
    auto pickup=p.hw.pick(input,intake,1,m.filtered.contains(input));
    int count=max(1,int(ceil(intake/pickup.rate-eps)));
    vector<string> modes;
    optional<Bank> staged;
    if(m.freshness.empty()){
        if(m.draw.empty()){
            vector<string> keys;
            for(auto& pin:m.pins)keys.push_back(pin.key);
            staged=stageTransfers(id,keys);
            if(staged)modes.push_back("staged");
        }
        if(sorter&&count<=2*m.dimensions.y&&intake<=p.hw.capacity(input,p.maxTier,true)+eps&&
           (outputs.size()<=2||transferFor(2,0)))modes.push_back("sorter");
    }
    // Every positive product and the incoming feed needs a separate
    // run. A side can admit at most two, even with unlimited arm speed.
    int minRuns=1+int(ranges::count_if(m.pins,[](auto& v){return v.amount>0;}));
    int maxRuns=2*(min(2,m.dimensions.x)+min(2,m.dimensions.y));
    if((m.draw.empty()||!m.freshness.empty())&&minRuns<=maxRuns)
        modes.push_back("parallel");
    if(modes.empty())throw Blocked(Conflict::Capacity,"inserter capacity",-1,input);
    auto mode=transfer(id,modes);
    if(mode=="staged")return move(*staged);
    if(mode=="parallel"){
        // Avoid holding perishable products in a sorting queue. High
        // transfer rates also need independent runs instead of a relay.
        struct Run {string key;double rate;int hands;Hardware::Pick pick;};
        vector<Run> runs;
        set<string> waste;
        for(auto& pin:m.pins)if(auto it=p.perish.find(pin.key);it!=p.perish.end()&&!it->second.result.empty())
            waste.insert(it->second.result);
        auto [w,h]=m.dimensions;
        int slots=2*(w+h)-int(waste.size());
        auto divide=[&](const string& key,double q){
            bool external=q<0&&!p.retention.contains(key)&&p.boundary.at(key)>0;
            auto pick=p.hw.beltPick(key,q,1,m.filtered.contains(key),external?p.maxTier:p.hw.count(),external);
            double speed=pick.rate;
            double limit=external?p.hw.capacity(key,p.maxTier,true):p.hw.lane(key);
            if(q>0||(!p.centralized&&!p.entry(key).through))limit=min(limit,2*speed);
            if(abs(q)>(maxRuns-int(runs.size()))*limit+eps)throw Blocked(Conflict::Capacity,"face capacity",-1,key);
            int n=max(1,int(ceil(abs(q)/limit-eps)));
            int hands=max(1,int(ceil(abs(q)/(speed*n)-eps)));
            for(int j=0;j<n;++j)runs.push_back({key,q/n,hands,pick});
            slots-=n*hands;
        };
        for(auto& pin:m.pins){
            double q=graph.rate(p,id,pin.key);
            if(pin.key==input){
                divide(input,-intake);
                q+=intake;
            }
            if(q>eps)divide(pin.key,q);
        }
        // Keep equal runs if there is room. To free a slot for cleanup,
        // shorten one or more runs and reallocate their exact share.
        for(auto& pin:m.pins){
            double rate=graph.rate(p,id,pin.key);
            if(rate<=0||pin.key==input)continue;
            auto first=ranges::find(runs,pin.key,&Run::key);
            int n=int(ranges::count(runs,pin.key,&Run::key));
            if(n==1||first->hands!=2)continue;
            if(slots<0){
                double speed=p.hw.movingRate(*first->pick.arm,pin.key,p.hw.count(),false);
                double limit=min(2*speed,p.hw.lane(pin.key));
                if(limit<=speed+eps)continue;
                int light=min(-slots,int(floor((n*limit-rate)/(limit-speed)+eps)));
                double total=(n-light)*limit+light*speed;
                for(int j=0;j<n;++j){
                    first[j].hands=j<light?1:2;
                    first[j].rate=rate*(j<light?speed:limit)/total;
                }
                slots+=light;
                continue;
            }
            // Extra perishable belts add waiting stock and each requires
            // its own drain. Preserve pickup capacity on the other runs.
            if(slots<2||int(runs.size())>=maxRuns||p.perish.contains(pin.key)||rate<=n*2*first->pick.rate+eps)continue;
            int spare=slots;
            for(auto& r:runs)if(r.key!=pin.key&&abs(r.rate)>r.hands*r.pick.rate+eps)--spare;
            if(spare<2)continue;
            for(auto it=first;it!=first+n;++it)it->rate=rate/(n+1);
            runs.push_back(*first);
            slots-=2;
        }
        if(slots<0)throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        Bank line;
        Point origin{3,3};
        line.size={w+6,h+6};
        line.devices.push_back({id,{origin,0,graph.load[id]}});
        array<Point,4> start{{{0,-1},{w,0},{w-1,h},{-1,h-1}}};
        array<int,4> size{w,h,w,h},used{},groups{};
        ranges::stable_sort(runs,greater{},[](auto& r){return pair{r.hands,abs(r.rate)};});
        // Each side can have two independent runs pointing outwards.
        // Pack required hands before spending spare slots on throughput.
        vector<int> sides(maxRuns);
        auto assign=[&](auto&& self,int j)->bool{
            if(j==int(runs.size()))return groups[0]>0;
            int n=runs[j].hands;
            for(int k=0;k<2;++k)for(int f=0;f<4;f++)if(groups[f]==k&&used[f]+n<=size[f]){
                sides[j]=f;used[f]+=n;++groups[f];
                if(self(self,j+1))return true;
                used[f]-=n;--groups[f];
            }
            return false;
        };
        if(runs.size()>sides.size()||!assign(assign,0))throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        groups.fill(0);
        for(int j=0;j<int(runs.size());++j){
            auto& run=runs[j];
            int face=sides[j];
            if(slots>0&&used[face]<size[face]&&abs(run.rate)>run.hands*run.pick.rate+eps){
                ++run.hands;++used[face];--slots;
            }
            bool intakeRun=run.rate<0;
            bool reverse=groups[face]++!=0;
            int direction=(face+(reverse==intakeRun?3:1))%4;
            auto& t=line.tracks.emplace_back(Track{run.key,-1,direction,0,{}});
            t.separateInlet=intakeRun&&!p.retention.contains(run.key)&&!p.entry(run.key).through;
            for(int i=0;i<run.hands;++i){
                int offset=reverse?size[face]-1-i:i;
                Point arm=origin+start[face]+delta[(face+1)%4]*offset;
                t.taps.push_back({id,arm+delta[face],run.rate/run.hands,int(line.assets.size())});
                line.assets.push_back(Asset::straight(arm,run.pick,(face+(intakeRun?0:2))%4,run.key));
            }
            if(!intakeRun)ranges::reverse(t.taps);
        }
        if(ranges::find(line.assets,origin+*m.ejection,&Asset::p)==line.assets.end())
            throw Blocked(Conflict::Capacity,"face capacity",-1,m.key);
        return line;
    }
    int height=2*((int(outputs.size())+1)/2);
    Point origin{4-m.ejection->x,height};
    Bank b;
    b.size={max(9,origin.x+m.dimensions.x+3),height+m.dimensions.y+2};
    b.devices.push_back({id,{origin,0,graph.load[id]}});
    // A deficit loop delivers gross intake from the stock bank. Items
    // that cannot stack may require pickups on both long sides.
    for(int j=0;j<count;j+=m.dimensions.y){
        int d=j?1:3;
        auto& feed=b.tracks.emplace_back(Track{input,-1,j?2:0,0,{}});
        for(int i=0;i<min(m.dimensions.y,count-j);++i){
            Point base{origin.x+(j?m.dimensions.x:-1),origin.y+(j?i:m.dimensions.y-1-i)};
            feed.taps.push_back({id,base+delta[d],-intake/count,int(b.assets.size())});
            b.assets.push_back(Asset::straight(base,pickup,d,input));
        }
    }
    for(int i=0;i<int(outputs.size());i+=2){
        Point box=origin+*m.ejection+delta[0]*i;
        auto& stage=b.sorters.emplace_back(SortingStage{id,int(b.assets.size())});
        b.assets.push_back({box,p.buffer.name,0,0,m.key});
        set<string> later;
        double onward=0;
        for(int j=i+2;j<int(outputs.size());++j){later.insert(outputs[j].key);onward+=outputs[j].rate;}
        set<string> reserved;
        for(int j=i;j<min(i+2,int(outputs.size()));++j){
            auto& [key,q]=outputs[j];
            int dir=(j%2)?3:1;
            auto base=box+delta[dir];
            auto pick=p.hw.beltPick(key,q,1,true);
            auto& track=b.tracks.emplace_back(Track{key,-1,dir,0,{{id,base+delta[dir],q,int(b.assets.size())}}});
            track.leaveOnTap=true;
            b.assets.push_back(Asset::straight(base,pick,(dir+2)%4,key));
            if(!later.contains(key))reserved.insert(key);
        }
        if(later.empty())continue;
        if(int(later.size()+reserved.size())>p.buffer.slots)throw Blocked(Conflict::Capacity,"storage bank capacity",-1,m.key);
        auto transfer=transferFor(i+2,int(reserved.size()));
        if(!transfer||onward<=0)throw Blocked(Conflict::Capacity,"inserter capacity",-1,m.key);
        stage.reserved.assign(reserved.begin(),reserved.end());
        stage.relay=int(b.assets.size());
        b.assets.push_back(Asset::straight(box+delta[0],{transfer,1},2,m.key));
    }
    return b;
}
}
