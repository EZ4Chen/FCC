#pragma once

namespace physical {
// Build both rows *before* choosing the shared effects. Each row keeps its
// own tracks, so neither a recipe match nor a shared material is required.
inline vector<int> Mapping::pairBeacons(int depth,const Partition& choice){
    vector<int> consumed(p.owner.size());
    struct Side {
        const Row* row;
        int length;
        vector<string> solids;
        const Pin* fluid;
    };
    vector<Side> sides;
    for(auto& row:graph.rows){
        auto& m=p.module(row.devices.front());
        if(m.beacon<0||!row.via.empty()||(!m.charge.empty()&&m.sharedCharge.empty())||
           !row.suppliers.empty()||m.size<2||m.dimensions.x!=m.dimensions.y||!p.hw.limit(1))continue;
        if(ranges::any_of(row.devices,[&](int i){
            return choice.cuts.contains(i)||(!feeds.shares.empty()&&!feeds.shares[i].empty());
        }))continue;
        Side side{&row,min(depth,32),{},nullptr};
        if(!m.draw.empty()){
            if(m.pins.size()+m.draw.size()<=4&&p.beacons[m.beacon].radius>=3&&row.devices.size()>=4)
                sides.push_back(move(side));
            continue;
        }
        for(auto& x:m.pins){
            if(x.fluid){
                if(side.fluid){side.length=0;break;}
                side.fluid=&x;
            }else side.solids.push_back(x.key);
            double peak=0;
            for(int id:row.devices)peak=max(peak,abs(graph.rate(p,id,x.key)));
            double capacity=x.fluid?p.hw.boundaryRate():p.boundary.at(x.key)>0?
                p.hw.capacity(x.key,p.maxTier,true):p.hw.lane(x.key);
            if(!x.fluid&&graph.carried.contains(x.key)&&graph.carried.at(x.key)>
               (choice.balanced?1.:2.)*capacity+eps)capacity/=2;
            if(peak*side.length>capacity+eps)side.length=int((capacity+eps)/peak);
        }
        // A stream split into single-machine terminals is better served
        // by the independent-cell cover, which can share across four faces.
        if(side.length<2||side.solids.empty()||row.devices.size()<2)continue;
        int outer=min(m.size,p.hw.adjustable?3:2);
        if(int(side.solids.size())>outer+1)continue;
        if(int(side.solids.size())>outer&&side.fluid&&!p.hw.adjustable)continue;
        if(int(side.solids.size())>outer&&p.beacons[m.beacon].radius<3)continue;
        auto cost=[&](const string& key){return abs(graph.rate(p,row.devices.front(),key));};
        stable_sort(side.solids.begin(),side.solids.end(),[&](auto& a,auto& b){return cost(a)>cost(b);});
        sides.push_back(move(side));
    }
    // The fluid line can run directly along its row's sockets. With a
    // fourth solid port, a Bob inserter beside a tower reaches back over
    // the belt and pipe. Assign its base after the tower sites are known.
    auto half=[&](const Side& face,int first,int n)->optional<Bank>{
        const auto& ids=face.row->devices;
        const auto& m=p.module(ids[first]);
        const int z=m.size;
        if(!m.draw.empty())return recycleRow(*face.row,first,n,true);
        auto pins=face.solids;
        string inner;
        if(int(pins.size())>min(z,p.hw.adjustable?3:2)){
            auto it=find_if(pins.rbegin(),pins.rend(),[&](auto& k){return graph.rate(p,ids[first],k)<0;});
            if(it==pins.rend())return {};
            inner=*it;pins.erase(prev(it.base()));
        }
        auto bank=gather(ids,first,n,1,2,pins);
        if(!bank)return {};
        auto& b=*bank;
        // A fully occupied pickup face otherwise seals the supply strip
        // inside a ring of machines, belts and arms. Leave transverse
        // service bays before solving the effects or joining the pipes.
        if(n>=3&&(int(pins.size())==z||choice.spaced.contains(m.first))){
            auto& pole=*ranges::max_element(p.hw.supply(choice.powerPrototype),{},&Hardware::Pole::radius);
            int reach=max(1,int(floor(pole.radius-(pole.size-1)*.5+eps)));
            int pitch=max(1,(2*reach+1)/z);
            int skip=(n%pitch+pitch)/2;
            auto offset=[&](int i){return i<skip?0:pole.size*(1+(i-skip)/pitch);};
            for(int i=0;i<n;++i)b.devices[i].second.origin.y+=offset(i);
            for(auto& a:b.assets)a.p.y+=offset((a.p.y-1)/z);
            for(auto& t:b.tracks)for(int i=0;i<n;++i)t.taps[i].p.y+=offset(i);
            b.size.y+=offset(n-1);
        }
        int edge=b.size.x;
        if(face.fluid){
            auto& pin=*face.fluid;
            int turns=0;
            while(turns<4&&fluidFace(pin.slot,turns,z).x!=z)++turns;
            if(turns==4)return {};
            Track pipe{pin.key,-1,-1,0,{}};
            for(auto& [id,unit]:b.devices){
                unit.turn=turns;
                Point tap=unit.origin+fluidFace(pin.slot,turns,z);
                if(!pipe.taps.empty())for(int y=pipe.taps.back().p.y+1;y<tap.y;++y)
                    pipe.manifold.push_back({edge,y});
                pipe.taps.push_back({id,tap,graph.fluidRate(p,id,pin),-1});
            }
            b.tracks.push_back(move(pipe));
        }
        if(!inner.empty()){
            Track lane{inner,-1,2,0,{}};
            for(auto& [id,unit]:b.devices){
                int y=unit.origin.y+z/2;
                double amount=graph.rate(p,id,inner);
                int arm=-1;
                if(!face.fluid){
                    if(p.hw.limit(1,inner)+eps<abs(amount))return {};
                    double peak=amount*m.cap/graph.load[id];
                    bool intake=peak<0&&p.boundary.at(inner)>0;
                    auto pick=p.hw.beltPick(inner,peak,1,m.filtered.contains(inner),intake?p.maxTier:p.hw.count(),intake);
                    if(pick.rate+eps<abs(peak))return {};
                    arm=int(b.assets.size());
                    b.assets.push_back(Asset::straight({edge,y},pick,1,inner));
                }
                lane.taps.push_back({id,{edge+1,y},amount,arm});
            }
            b.tracks.push_back(move(lane));
        }
        b.size.x+=min(2,p.beacons[m.beacon].radius-1);
        return bank;
    };

    auto placeArms=[&](Bank& joined,int lane,int width){
        for(auto& t:joined.tracks){
            if(t.dir<0||t.taps.empty()||t.taps.front().arm>=0)continue;
            if(width<2)return false;
            int sign=t.taps.front().p.x<lane?1:-1;
            int x=sign>0?lane:lane+width-1;
            vector<bool> taken(joined.size.y);
            for(auto& a:joined.assets)if(a.beacon>=0)
                for(int y=0;y<p.hw.side(a.name);++y)taken.at(a.p.y+y)=true;
            // Solve the base assignment as a bipartite matching. A greedy
            // choice at a row end can strand its neighbour behind a tower.
            vector<vector<Transfer>> options(t.taps.size());
            for(int i=0;i<int(t.taps.size());++i){
                auto& u=t.taps[i];
                auto& m=p.module(u.machine);
                auto& machine=joined.device(u.machine);
                auto pos=machine.origin;
                for(int y=max(0,u.p.y-3);y<=min(joined.size.y-1,u.p.y+3);++y)if(!taken[y]){
                    Transfer match;
                    match.face(p,t.key,{x,y},sign>0?3:1,u.p,pos,m.dimensions,{sign,0},
                               u.amount*machine.capacity(m)/machine.load,m.filtered.contains(t.key));
                    if(match.price!=INT_MAX)options[i].push_back(move(match));
                }
                ranges::sort(options[i],[](const auto& a,const auto& b){
                    return tuple{a.price,-a.capacity,a.arm.p}<tuple{b.price,-b.capacity,b.arm.p};
                });
            }
            vector<int> owner(joined.size.y,-1),seen(joined.size.y,-1);
            auto assign=[&](auto&& self,int i,int iteration)->bool{
                for(auto& o:options[i]){
                    int y=o.arm.p.y;
                    if(seen[y]==iteration)continue;
                    seen[y]=iteration;
                    if(owner[y]<0||self(self,owner[y],iteration)){
                        owner[y]=i;return true;
                    }
                }
                return false;
            };
            for(int i=0;i<int(t.taps.size());++i)if(!assign(assign,i,i))return false;
            for(int y=0;y<joined.size.y;++y)if(owner[y]>=0){
                int i=owner[y];
                auto it=ranges::find_if(options[i],[&](auto& v){return v.arm.p.y==y;});
                it->arm.net=t.key;t.taps[i].arm=int(joined.assets.size());
                joined.assets.push_back(move(it->arm));
            }
        }
        return true;
    };

    auto used=[&](const Side& side)->int&{return consumed[side.row->devices.front()];};
    auto left=[&](const Side& side){return int(side.row->devices.size())-used(side);};
    auto pair=[&](const Side& a,const Side& b,int na,int nb){
        const auto& ma=p.module(a.row->devices.front());
        const auto& mb=p.module(b.row->devices.front());
        if(ma.beacon!=mb.beacon||na+nb>64)return false;
        auto one=half(a,used(a),na);
        if(!one)return false;
        auto two=half(b,used(b)+(&a==&b?na:0),nb);
        if(!two)return false;
        int strip=one->size.x,width=p.beacons[ma.beacon].side;
        int height=max(one->size.y,two->size.y);
        Bank joint;
        joint.append(p,*one,{{0,(height-one->size.y)/2}});
        joint.append(p,*two,{{strip+width,(height-two->size.y)/2},2});
        if(!placeBeacons(p,joint,choice.avoid,true,strip,true)||!placeArms(joint,strip,width))return false;
        if(p.hw.fullHands)assignBatches(joint);
        bindInlets(joint);
        banks.push_back(move(joint));
        used(a)+=na;used(b)+=nb;
        return true;
    };
    for(auto& a:sides){
        if(!left(a))continue;
        if(left(a)<=a.length)for(auto& b:sides){
            if(&a==&b||!left(b)||left(b)>b.length)continue;
            int sa=left(a)*p.module(a.row->devices.front()).size;
            int sb=left(b)*p.module(b.row->devices.front()).size;
            if(abs(sa-sb)<=max(sa,sb)/4&&pair(a,b,left(a),left(b)))break;
        }
        while(left(a)>=4){
            int n=min(2*a.length,left(a));
            if(!pair(a,a,(n+1)/2,n/2))break;
        }
    }
    return consumed;
}
} // namespace physical
