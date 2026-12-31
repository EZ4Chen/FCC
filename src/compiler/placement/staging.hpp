#pragma once

namespace physical {
// Allocate the perimeter by service capacity. One column can either
// touch a belt directly or feed two belt arms through an empty inventory.
// Only the staged pin must be a terminal. Internal flows keep their taps
// and go through the same allocation and routing as other stations.
inline optional<Bank> Mapping::relayColumns(int id,const vector<string>& keys)const{
    auto& m=p.module(id);
    if(!p.buffer.slots||m.ejection||m.maturation||!m.draw.empty()||!m.charge.empty()||
       ranges::any_of(m.pins,[](auto& pin){return pin.fluid;})||
       m.pins.size()!=keys.size()||feeds.split(id))return {};
    auto [w,h]=m.dimensions;
    int perimeter=2*(w+h);
    struct Demand {
        string key;
        double flow;
        Hardware::Pick belt,feed;
        double relay;
        int direct,boxes;
        bool terminal;
    };
    vector<Demand> loads;
    int total=0;
    for(auto& key:keys){
        double q=graph.rate(p,id,key);
        if(!q||p.retention.contains(key)||p.entry(key).through||p.perish.contains(key))return {};
        bool terminal=abs(q+p.boundary.at(key))<=eps;
        bool external=q<0&&p.boundary.at(key)>0;
        bool filter=m.filtered.contains(key);
        if(!ranges::any_of(p.hw.arms,[&](auto& a){return p.hw.usable(a,key,1,filter,q>0?p.hw.layers(key):1);}))return {};
        auto belt=p.hw.beltPick(key,q,1,filter,external?p.maxTier:p.hw.count(),external);
        int taps=belt.taps(q);
        Hardware::Pick feed{};
        double relay=0;
        if(terminal&&q>0&&p.hw.layers(key)==1){
            feed=p.hw.pick(key,q,1,filter);
            double swing=60./feed.arm->swings;
            relay=min(2*belt.rate,60.*p.hw.hand(*feed.arm,key)/(swing+2));
        }
        loads.push_back({key,q,belt,feed,relay,taps,0,terminal});
        total+=taps;
    }
    if(total<=perimeter)return {};
    // Price one saved column at a time. A corner offers one lateral
    // approach, with at most one such relay per face in this proposal.
    constexpr int faceCount=4;
    int boxes=0;
    while(total>perimeter){
        int cost=faceCount+1;
        Demand* best=nullptr;
        for(auto& d:loads)if(d.relay>d.belt.rate+eps){
            double slack=d.direct*d.belt.rate+d.boxes*d.relay-d.flow;
            double gain=d.relay-d.belt.rate;
            if(slack+gain*(faceCount-boxes)+eps<d.belt.rate)continue;
            int n=max(1,int(ceil((d.belt.rate-slack-eps)/gain)));
            if(n<cost&&n<d.direct){best=&d;cost=n;}
        }
        if(!best||boxes+cost>faceCount)return {};
        boxes+=cost;
        best->boxes+=cost;
        best->direct-=cost+1;
        --total;
    }
    Bank b;
    constexpr int pad=5;
    b.size={w+2*pad,h+2*pad};
    b.devices.push_back({id,{{pad,pad},0,graph.load[id]}});
    const array<int,4> length{w,h,w,h};
    array<Point,4> start{{{0,-1},{w,0},{w-1,h},{-1,h-1}}};
    auto base=[&](int f,int x){return Point{pad,pad}+start[f]+delta[(f+1)%4]*x;};
    auto tap=[&](const Demand& d,Point hand,int side,int travel,int relay=-1){
        double share=d.flow/(d.direct*d.belt.rate+d.boxes*d.relay);
        double rate=share*(relay<0?d.belt.rate:d.relay/2);
        auto& t=b.tracks.emplace_back(Track{d.key,-1,travel,0,{}});
        t.separateOutlet=d.terminal&&rate>0;
        t.separateInlet=d.terminal&&rate<0;
        t.taps.push_back({id,hand+delta[side],rate,int(b.assets.size())});
        t.taps.back().relay=relay;
        b.assets.push_back(Asset::straight(hand,d.belt,(side+(rate>0?2:0))%4,d.key));
    };
    int face=0;
    for(auto& d:loads)for(int i=0;i<d.boxes;++i,++face){
        auto hand=base(face,0),box=hand+delta[face];
        int relay=int(b.assets.size()),side=(face+3)%4;
        b.assets.push_back(Asset::straight(hand,d.feed,(face+2)%4,d.key));
        b.assets.push_back({box,p.buffer.name,0,0,d.key});
        tap(d,box+delta[face],face,face,relay);
        tap(d,box+delta[side],side,face,relay);
    }
    ranges::stable_sort(loads,greater{},&Demand::terminal);
    int f=0,x=1;
    for(auto& d:loads)for(int i=0;i<d.direct;++i){
        while(f<faceCount&&x>=length[f]){++f;x=int(f<boxes);}
        if(f>=faceCount)return {};
        tap(d,base(f,x++),f,(f+(d.flow<0?2:0))%4);
    }
    return b;
}

// Near the perimeter limit, a hand can spend most of the cycle waiting
// for a belt. Two belt arms can share a faster inventory transfer at
// an empty chest. Check the belt rates and the chest arm independently.
inline optional<Bank> Mapping::stageTransfers(int id,const vector<string>& keys)const{
    auto& m=p.module(id);
    auto [w,h]=m.dimensions;
    bool radial=m.ejection||m.maturation;
    if(!p.canStage(m)||!p.buffer.slots||feeds.split(id)||m.pins.size()!=keys.size())return {};
    struct Lane {string key;double q;Hardware::Pick pick;};
    vector<Lane> boxes,plain;
    // Each pair needs two lateral approaches on the same face.
    const array<int,4> length{w,h,w,h};
    int available=2*(min(w,2)+min(h,2));
    int hands=0;
    for(auto& k:keys){
        double capacity=p.hw.capacity(k,p.maxTier,true);
        double q=graph.rate(p,id,k);
        if(!q||(p.perish.contains(k)&&!m.maturation)||
           abs(q+p.boundary.at(k))>eps)return {};
        auto arm=p.hw.pick(k,q,1,m.filtered.contains(k));
        double belt=p.hw.movingRate(*arm.arm,k,q<0?p.maxTier:p.hw.count(),q<0);
        double lane=q<0?capacity:p.hw.lane(k);
        int runs=max(1,int(ceil(abs(q)/min(2*belt,lane)-eps)));
        hands+=runs*int(ceil(abs(q)/(runs*belt)-eps));
        if(radial?abs(q)<=belt+eps:q>=-capacity-eps){
            if(abs(q)>belt+eps)return {};
            plain.push_back({k,q,arm});
            continue;
        }
        int grab=p.hw.hand(*arm.arm,k);
        // Reserve an interaction tick at each end of the half turns.
        double swing=60./arm.arm->swings;
        double transfer=60.*grab/(swing+2);
        int n=int(ceil(abs(q)/min({transfer,2*belt,2*lane})-eps));
        if(n>available-int(boxes.size()))return {};
        for(int i=0;i<n;++i)boxes.push_back({k,q/n,arm});
    }
    if(boxes.empty()||hands<2*(w+h)+int(bool(m.ejection)))return {};
    // Keep the outer positions available for small outputs. Give the
    // busiest remaining belt a second pickup on the free short face.
    int sides=0,remaining=int(boxes.size()),free=2*(w+h);
    while(remaining>0){
        remaining-=min(2,length[sides]);
        free-=length[sides++];
    }
    ranges::stable_sort(plain,{},&Lane::q);
    if(!radial&&!plain.empty()&&int(plain.size())<=free&&-plain.front().q>plain.front().pick.rate+eps&&
       abs(plain.back().q)<=p.hw.limit(2,plain.back().key)+eps){
        plain.front().q/=2;
        plain.insert(plain.begin(),plain.front());
    }
    // A lane on the back of this bank has to turn past an entire face.
    // Account for the two lateral approaches of each pair before routing.
    int pad=4+sides;
    Bank b;
    b.size={w+2*pad,h+2*pad};
    b.devices.push_back({id,{{pad,pad},0,graph.load[id]}});
    auto add=[&](const Lane& r,Point hand,int dir,int travel,int relay=-1){
        auto& t=b.tracks.emplace_back(Track{r.key,-1,travel,0,{}});
        t.separateInlet=r.q<0;
        // A belt cannot approach from behind a chest or a long arm
        // reaching over the neighbouring transfer.
        t.separateOutlet=r.q>0&&(relay>=0||r.pick.distance>1);
        double amount=relay<0?r.q:r.q/2;
        Point tap=hand+delta[dir]*(r.q<0?r.pick.distance:-r.pick.distance);
        t.taps.push_back({id,tap,amount,int(b.assets.size())});
        t.taps.back().relay=relay;
        b.assets.push_back(Asset::straight(hand,r.pick,dir,r.key));
    };
    // Pair adjacent chests. Each has an outside and a lateral face. On
    // a single-tile container use one clockwise side tap at each corner.
    array<Point,4> start{{{0,-1},{w,0},{w-1,h},{-1,h-1}}};
    auto atFace=[&](int f,int x){return Point{pad,pad}+start[f]+delta[(f+1)%4]*x;};
    array<int,4> occupied{};
    auto begin=[&](int f){return (length[f]-1)/2;};
    for(int j=0,f=0;j<int(boxes.size());++j){
        auto& r=boxes[j];
        if(occupied[f]==min(2,length[f]))++f;
        int offset=begin(f)+occupied[f]++;
        bool right=length[f]==1||occupied[f]==2;
        int side=(f+(right?1:3))%4,reverse=r.q>0?2:0;
        Point hand=atFace(f,offset),box=hand+delta[f];
        int relay=int(b.assets.size());
        b.assets.push_back(Asset::straight(hand,r.pick,(f+reverse)%4,r.key));
        b.assets.push_back({box,p.buffer.name,0,0,r.key});
        add(r,box+delta[f],(f+reverse)%4,(f+2+reverse)%4,relay);
        // Both output belts leave normal to the face. A lateral exit
        // travelling round the corner could occupy the next pair's tap.
        add(r,box+delta[side],(side+reverse)%4,r.q>0?f:(f+(right?3:2))%4,relay);
    }
    vector<pair<int,int>> nearSlots,farSlots;
    for(int f=0;f<4;++f)for(int x=0;x<length[f];++x){
        int pos=x-begin(f);
        if(!occupied[f]||pos< -1||pos>occupied[f]||(occupied[f]==1&&pos==1))
            nearSlots.emplace_back(f,x);
        else if(pos==-1||pos==occupied[f])farSlots.emplace_back(f,x);
    }
    if(radial)ranges::stable_sort(plain,greater{},[](auto& r){return abs(r.q);});
    if(plain.size()>nearSlots.size()+farSlots.size())return {};
    size_t far=0;
    for(size_t i=0;i<plain.size();++i){
        auto r=plain[i];
        int count=1;
        if(i>=nearSlots.size()){
            double limit=p.hw.limit(2,r.key);
            if(!limit||abs(r.q)>(farSlots.size()-far)*limit+eps)return {};
            count=max(1,int(ceil(abs(r.q)/limit-eps)));
            r.q/=count;
            r.pick=p.hw.pick(r.key,r.q,2,m.filtered.contains(r.key));
        }
        for(int j=0;j<count;++j){
            auto [f,x]=i<nearSlots.size()?nearSlots[i]:farSlots[far++];
            add(r,atFace(f,x),(f+(r.q<0?0:2))%4,(f+(r.q<0?2:0))%4);
        }
    }
    return b;
}
}
