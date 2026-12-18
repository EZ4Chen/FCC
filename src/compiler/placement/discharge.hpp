#pragma once

namespace physical {
// Furnaces with a direct ejection vector put their entire product stream
// into the first bin. Each pair of filtered arms removes its own products.
// The onward inserter excludes completed branches, so a rare byproduct
// cannot disappear into a later bin without a matching outlet.
inline Bank Mapping::discharge(int id)const{
    const auto& m=p.module(id);
    struct Output {string key;double rate;};
    vector<Output> outputs;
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
        auto arm=p.hw.pick(key,q,1,false,true);
        int count=max(1,int(ceil(q/min(arm.rate,p.hw.lane())-eps)));
        if(count>32)throw Blocked("inserter capacity",-1,key);
        for(int j=0;j<count;++j)outputs.push_back({key,q/count});
    }
    if(outputs.empty()||!intake||!m.charge.empty()||feeds.split(id))throw Blocked("unsupported automatic discharge",-1,m.key);
    ranges::stable_sort(outputs,greater{},&Output::rate);
    int height=2*((int(outputs.size())+1)/2);
    Point origin{4-m.ejection->x,height};
    Bank b;
    b.size={max(9,origin.x+m.dimensions.x+3),height+m.dimensions.y+2};
    b.devices.push_back({id,{origin,0,graph.load[id]}});
    // One continuous feeder along the long side, with as many independent
    // pickups as needed. A deficit loop delivers its gross intake here.
    auto pickup=p.hw.pick(input,intake,1,false,m.filtered.contains(input));
    int count=max(1,int(ceil(intake/pickup.rate-eps)));
    if(count>m.dimensions.y||intake>p.hw.capacity(p.maxTier,true)+eps)throw Blocked("inserter capacity",-1,input);
    auto& feed=b.tracks.emplace_back(Track{input,-1,0,0,{}});
    for(int i=0;i<count;++i){
        Point base{origin.x-1,origin.y+m.dimensions.y-1-i};
        feed.taps.push_back({id,base+delta[3],-intake/count,int(b.assets.size())});
        b.assets.push_back(Asset::straight(base,pickup,3,input));
    }
    for(int i=0;i<int(outputs.size());i+=2){
        Point box=origin+*m.ejection+delta[0]*i;
        auto& stage=b.sorters.emplace_back(SortingStage{id,int(b.assets.size())});
        b.assets.push_back({box,"wooden-chest",0,0,m.key});
        set<string> later;
        double onward=0;
        for(int j=i+2;j<int(outputs.size());++j){later.insert(outputs[j].key);onward+=outputs[j].rate;}
        set<string> reserved;
        for(int j=i;j<min(i+2,int(outputs.size()));++j){
            auto& [key,q]=outputs[j];
            int dir=(j%2)?3:1;
            auto base=box+delta[dir];
            auto pick=p.hw.pick(key,q,1,false,true);
            auto& track=b.tracks.emplace_back(Track{key,-1,dir,0,{{id,base+delta[dir],q,int(b.assets.size())}}});
            track.leaveOnTap=true;
            b.assets.push_back(Asset::straight(base,pick,(dir+2)%4,key));
            if(!later.contains(key))reserved.insert(key);
        }
        if(later.empty())continue;
        if(int(later.size()+reserved.size())>p.hw.bufferSlots)throw Blocked("storage bank capacity",-1,m.key);
        const Hardware::Arm* transfer=nullptr;
        for(auto& a:p.hw.arms)if(!a.full&&a.reach==1&&a.filters>=int(reserved.size())){
            double load=0;
            for(int j=i+2;j<int(outputs.size());++j)
                load+=outputs[j].rate/(p.hw.hand(a,outputs[j].key)*a.swings);
            if(load<=1+eps&&(!transfer||a.swings>transfer->swings||
               (a.swings==transfer->swings&&a.hand>transfer->hand)))transfer=&a;
        }
        if(!transfer||onward<=0)throw Blocked("inserter capacity",-1,m.key);
        stage.reserved.assign(reserved.begin(),reserved.end());
        stage.relay=int(b.assets.size());
        b.assets.push_back(Asset::straight(box+delta[0],{transfer,1},2,m.key));
    }
    return b;
}
}
