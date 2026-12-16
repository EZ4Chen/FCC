#pragma once

namespace physical {
// A buffered conversion needs two physical taps per recycled material,
// even for a zero net port. Share those directed belts along the whole
// row, keeping the same distinct stock readers and metering arms.
optional<Bank> Mapping::recycleRow(const Row& row,int first,int n,bool narrow)const{
    const auto& m=p.module(row.devices[first]);
    const int z=m.size;
    if(n<2||z<3||m.draw.empty()||!row.via.empty()||!row.suppliers.empty())return {};
    if(!m.charge.empty()&&(narrow||m.charge.size()!=1||m.sharedCharge.empty()))return {};
    struct Port {string key;double amount;};
    vector<Port> ports;
    for(auto& pin:m.pins){
        if(pin.fluid)return {};
        double q=pin.amount;
        if(auto it=m.draw.find(pin.key);it!=m.draw.end()){
            if(!p.retention.contains(pin.key))return {};
            ports.push_back({pin.key,-it->second});
            q+=it->second;
        }
        if(abs(q)>eps)ports.push_back({pin.key,q});
    }
    if(ports.size()<2||ports.size()>4)return {};
    ranges::stable_sort(ports,[](auto& a,auto& b){return abs(a.amount)>abs(b.amount);});
    bool bridge=narrow&&ports.size()==4;
    if(bridge&&(z!=3||p.hw.channels.reach<3))return {};
    int top=m.charge.empty()?1:2;
    int left=bridge?4:ports.size()>2?3:2;
    int right=narrow?min(2,p.beacons[m.beacon].radius-1):ports.size()>3?3:2;
    if(right<2)return {};
    Bank b;
    b.size={left+z+right,top*2+n*z+int(bridge&&n%2)};
    for(int i=0;i<n;++i){
        int id=row.devices[first+i];
        if(m.first!=p.module(id).first||feeds.split(id))return {};
        int y=top+z*i+int(bridge&&n%2&&i==n-1);
        b.devices.push_back({id,{{left,y},0,graph.load[id]}});
    }
    // Give the two largest gross flows a short swing. The outer
    // two use long hands. A shared tower strip needs a free inner face,
    // so its fourth port reaches across two belts on the outer face.
    for(int k=0;k<int(ports.size());++k){
        auto& [key,lot]=ports[k];
        bool inner=k==1||(k==3&&!bridge),outermost=k==3&&bridge;
        int reach=k<2?1:2,sign=inner?1:-1;
        bool filter=m.filtered.contains(key);
        if(!ranges::any_of(p.hw.arms,[&](auto& a){
            return !a.full&&a.covers(reach)&&(!filter||a.filters>0)&&p.hw.beltRate(a,key)+eps>=abs(lot)*m.cap;
        }))return {};
        auto pick=p.hw.pick(key,lot*m.cap,reach,false,filter);
        auto& t=b.tracks.emplace_back(Track{key,-1,2,0,{}});
        t.underArms=bridge&&k==0;
        int x=inner?left+z:left-1-int(outermost);
        for(int i=0;i<n;++i){
            auto& [id,d]=b.devices[i];
            bool back=i%2||i==n-1;
            int slot=k<2?z/2:0;
            if(bridge&&k==2)slot=1;
            if(t.underArms)slot=back?z-1:0;
            if(outermost)slot=back?0:z-1;
            Point a{x,d.origin.y+slot};
            int dir=inner?1:3;
            if(lot>0)dir=(dir+2)%4;
            t.taps.push_back({id,a+Point{sign*reach,0},lot*d.load,int(b.assets.size())});
            b.assets.push_back(Asset::straight(a,pick,dir,key));
        }
        if(abs(t.rate())>p.hw.lane()+eps)return {};
    }
    // Either end can be the final pickup after chain ordering. Emit
    // just the chosen end once the direction of every belt is known.
    for(auto& [key,count]:m.charge)for(int end:{0,1}){
        auto& [id,d]=end?b.devices.back():b.devices.front();
        int hand=end?d.origin.y+z:d.origin.y-1;
        int box=hand+(end?1:-1);
        addCharge(b,id,key,count,end?2:0,{left,hand},{left,box},{left+1,box},{left+1,hand});
    }
    return b;
}
} // namespace physical
