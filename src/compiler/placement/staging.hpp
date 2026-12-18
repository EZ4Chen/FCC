#pragma once

namespace physical {
// Near the perimeter limit, a hand can spend most of the cycle waiting
// for a belt. Two belt arms can share a faster inventory transfer at
// an empty chest. Check the belt rates and the chest arm independently.
inline optional<Bank> Mapping::stageTransfers(int id,const vector<string>& keys)const{
    auto& m=p.module(id);
    auto [w,h]=m.dimensions;
    bool radial=m.ejection||m.maturation;
    if((!radial&&m.size<3)||!p.buffer.slots||p.centralized||p.inventory||feeds.split(id)||
       !m.draw.empty()||!m.charge.empty()||m.pins.size()!=keys.size())return {};
    struct Lane {string key;double q;Hardware::Pick pick;};
    vector<Lane> boxes,plain;
    int hands=0;
    for(auto& k:keys){
        double capacity=p.hw.capacity(k,p.maxTier,true);
        double q=graph.rate(p,id,k);
        if(!q||(p.perish.contains(k)&&!m.maturation)||p.retention.contains(k)||p.entry(k).through||
           abs(q+p.boundary.at(k))>eps)return {};
        auto arm=p.hw.pick(k,q,1,false,m.filtered.contains(k));
        double belt=p.hw.movingRate(*arm.arm,k,q<0?p.maxTier:p.hw.count(),q<0);
        double lane=q<0?capacity:p.hw.lane(k);
        int runs=max(1,int(ceil(abs(q)/min(2*belt,lane)-eps)));
        hands+=runs*int(ceil(abs(q)/(runs*belt)-eps));
        if(radial?abs(q)<=arm.rate+eps:q>=-capacity-eps){
            if(abs(q)>belt+eps)return {};
            plain.push_back({k,q,arm});
            continue;
        }
        int grab=p.hw.hand(*arm.arm,k);
        // Reserve an interaction tick at each end of the half turns.
        double swing=2*ceil(.5/arm.arm->rotation-eps);
        double transfer=60.*grab/(swing+2);
        // A chest can always offer a full batch. Size both unloading
        // arms for the belt advancing between the first and last drop.
        if(q>0&&arm.arm->bulk)belt=min(belt,60.*grab/(swing+ceil(60.*(grab-1)/lane-eps)));
        int n=int(ceil(abs(q)/min({transfer,2*belt,2*lane})-eps));
        if(n>8)return {};
        for(int i=0;i<n;++i)boxes.push_back({k,q/n,arm});
    }
    int perSide=min({w,h,2});
    if(boxes.empty()||hands<2*(w+h)+int(bool(m.ejection))||int(boxes.size())>4*perSide)return {};
    // Keep the outer positions available for small outputs. Give the
    // busiest remaining belt a second pickup on the free short face.
    int sides=(int(boxes.size())+perSide-1)/perSide;
    ranges::stable_sort(plain,{},&Lane::q);
    if(!radial&&!plain.empty()&&int(plain.size())<=(4-sides)*w&&-plain.front().q>plain.front().pick.rate+eps&&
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
    array<int,4> length{w,h,w,h};
    array<Point,4> start{{{0,-1},{w,0},{w-1,h},{-1,h-1}}};
    auto atFace=[&](int f,int x){return Point{pad,pad}+start[f]+delta[(f+1)%4]*x;};
    array<int,4> occupied{};
    auto begin=[&](int f){return (length[f]-1)/2;};
    for(int j=0;j<int(boxes.size());++j){
        auto& r=boxes[j];
        int f=j/perSide,offset=begin(f)+occupied[f]++;
        bool right=perSide==1||j%2;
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
            r.pick=p.hw.pick(r.key,r.q,2,false,m.filtered.contains(r.key));
        }
        for(int j=0;j<count;++j){
            auto [f,x]=i<nearSlots.size()?nearSlots[i]:farSlots[far++];
            add(r,atFace(f,x),(f+(r.q<0?0:2))%4,(f+(r.q<0?2:0))%4);
        }
    }
    return b;
}
}
