#pragma once

namespace physical {
// Near the perimeter limit, a hand can spend most of the cycle waiting
// for a belt. Two external pickups can supply a single, faster transfer
// from an empty chest. The actual belt rates and chest arm are audited
// independently. This layout serves separate, unshared terminal feeds.
inline optional<Bank> Mapping::stageInputs(int id,const vector<string>& keys)const{
    auto& m=p.module(id);
    int z=m.size;
    if(z<3||!p.hw.bufferSlots||p.centralized||p.inventory||feeds.split(id)||
       !m.draw.empty()||!m.charge.empty()||m.pins.size()!=keys.size())return {};
    struct Lane {string key;double q;Hardware::Pick pick;};
    vector<Lane> boxes,plain;
    int hands=0;
    double capacity=p.hw.capacity(p.maxTier,true);
    for(auto& k:keys){
        double q=graph.rate(p,id,k);
        if(!q||p.perish.contains(k)||p.retention.contains(k)||p.entry(k).through||
           abs(q+p.boundary.at(k))>eps)return {};
        auto arm=p.hw.pick(k,q,1,false,m.filtered.contains(k));
        double belt=p.hw.movingRate(*arm.arm,k,q<0?p.maxTier:p.hw.count(),q<0);
        hands+=int(ceil(abs(q)/belt-eps));
        if(q>=-capacity-eps){
            if(abs(q)>belt+eps)return {};
            plain.push_back({k,q,arm});
            continue;
        }
        double transfer=p.hw.hand(*arm.arm,k)*arm.arm->swings;
        int n=int(ceil(-q/min(transfer,2*belt)-eps));
        if(n>8)return {};
        for(int i=0;i<n;++i)boxes.push_back({k,q/n,arm});
    }
    if(boxes.empty()||hands<4*z||boxes.size()>8)return {};
    // Keep the outer positions available for small outputs. Give the
    // busiest remaining belt a second pickup on the free short face.
    int pairs=(int(boxes.size())+1)/2;
    ranges::stable_sort(plain,{},&Lane::q);
    if(!plain.empty()&&int(plain.size())<=(4-pairs)*z&&-plain.front().q>plain.front().pick.rate+eps&&
       abs(plain.back().q)<=p.hw.limit(2,plain.back().key)+eps){
        plain.front().q/=2;
        plain.insert(plain.begin(),plain.front());
    }
    // A lane on the back of this bank has to turn past an entire face.
    // Account for the two lateral approaches of each pair before routing.
    int pad=4+pairs;
    Bank b;
    b.size={z+2*pad,z+2*pad};
    b.devices.push_back({id,{{pad,pad},0,graph.load[id]}});
    auto add=[&](const Lane& r,Point hand,int dir,int travel,int relay=-1){
        auto& t=b.tracks.emplace_back(Track{r.key,-1,travel,0,{}});
        t.separateInlet=r.q<0;
        double amount=relay<0?r.q:r.q/2;
        Point tap=hand+delta[dir]*(r.q<0?r.pick.distance:-r.pick.distance);
        t.taps.push_back({id,tap,amount,int(b.assets.size())});
        t.taps.back().relay=relay;
        b.assets.push_back(Asset::straight(hand,r.pick,dir,r.key));
    };
    // Pair adjacent chests. Each has a free outside and lateral face.
    // Stagger the pairs around the machine so adjacent sides can route.
    for(int j=0;j<int(boxes.size());++j){
        auto& r=boxes[j];
        int f=j/2,side=(f+(j%2?1:3))%4;
        Point hand=b.position({{},f},{pad+z-2+j%2,pad-1}),box=hand+delta[f];
        int relay=int(b.assets.size());
        b.assets.push_back(Asset::straight(hand,r.pick,f,r.key));
        b.assets.push_back({box,"wooden-chest",0,0,r.key});
        add(r,box+delta[f],f,(f+2)%4,relay);
        add(r,box+delta[side],side,(f+(j%2?3:2))%4,relay);
    }
    for(int i=0;i<int(plain.size());++i){
        auto r=plain[i];
        int f=pairs+i/z,x=i%z;
        if(f>=4){
            // A long hand reaches over the lateral feeder and picks up
            // from inside the machine without displacing an input arm.
            f=i-(4-pairs)*z;
            if(f>=pairs||abs(r.q)>p.hw.limit(2,r.key)+eps)return {};
            r.pick=p.hw.pick(r.key,r.q,2,false,m.filtered.contains(r.key));
            x=z-3;
        }
        add(r,b.position({{},f},{pad+x,pad-1}),(f+(r.q<0?0:2))%4,(f+(r.q<0?2:0))%4);
    }
    return b;
}
}
