#pragma once

namespace physical {
// Match output and input faces before reserving pipe cells. Each column
// keeps its own load. Only a through box can feed another column or stage.
void Mapping::pairFluids(vector<int>& paired,int depth,const Partition& choice){
    paired.resize(p.owner.size());
    auto freeRow=[&](const Row& row){
        int id=row.devices.front();
        auto& m=p.module(id);
        return !paired[id]&&row.via.empty()&&m.beacon<0&&m.draw.empty()&&m.charge.empty()&&
               !choice.released.contains(m.first)&&!choice.spaced.contains(m.first);
    };
    for(auto& src:graph.rows)if(freeRow(src)){
        int first=src.devices.front(),count=int(src.devices.size());
        auto& a=p.module(first);
        for(auto& out:a.pins){
            if(paired[first]||!out.fluid||out.amount<=0||p.boundary.at(out.key)!=0||
               p.retention.contains(out.key)||p.primingFluids.contains(out.key)||
               ranges::any_of(p.reserves,[&](auto& r){return r.fluid==out.key;}))continue;
            auto& face=a.socket(out.slot);
            int turn=(6-face.towardMachine(a.size,0))%4;
            auto dim=a.extent(turn);
            const Pin *cross=nullptr,*item=nullptr;
            bool eligible=true;
            for(auto& v:a.pins)if(&v!=&out){
                auto& target=v.fluid?cross:item;
                if(target||v.amount>=0||v.key==out.key)eligible=false;
                target=&v;
            }
            if(!eligible)continue;
            int y=0;
            bool through=false;
            if(cross){
                auto& inlet=a.socket(cross->slot);
                auto left=ranges::find_if(a.sockets,[&](auto& s){
                    return s.box==inlet.box&&s.accepts&&s.pipe&&s.towardMachine(a.size,turn)==1;
                });
                if(left==a.sockets.end())continue;
                y=a.face(left->slot,turn).y;
                through=left->emits&&ranges::any_of(a.sockets,[&](auto& s){
                    return s.box==left->box&&s.accepts&&s.emits&&s.fits(*left)&&
                           a.face(s.slot,turn)==Point{dim.x,y};
                });
                if(count>1&&!ranges::any_of(a.sockets,[&](auto& s){
                    return s.box==left->box&&s.emits&&s.pipe&&s.fits(*left)&&
                           a.face(s.slot,turn)==Point{dim.x,y};
                }))continue;
            }
            for(auto& dst:graph.rows){
                if(&src==&dst||!freeRow(dst)||dst.devices.size()%count)continue;
                int stages=int(dst.devices.size())/count;
                if(stages>depth)continue;
                auto& z=p.module(dst.devices.front());
                if(z.pins.size()!=1)continue;
                auto& in=z.pins.front();
                if(!in.fluid||in.key!=out.key||in.amount>=0)continue;
                auto& input=z.socket(in.slot);
                if(!face.emits||!input.accepts||!face.fits(input))continue;
                int rotation=(4-input.towardMachine(z.size,0))%4;
                auto size=z.extent(rotation);
                int offset=a.face(out.slot,turn).x-z.face(input.slot,rotation).x;
                if(stages>1&&!ranges::any_of(z.sockets,[&](auto& s){
                    return s.box==input.box&&s.emits&&s.fits(input)&&
                           z.face(s.slot,rotation)==Point{z.face(input.slot,rotation).x,-1};
                }))continue;
                bool exact=true;
                for(int col=0;col<count;++col){
                    double net=graph.fluidRate(p,src.devices[col],out);
                    for(int i=0;i<stages;++i){
                        int id=dst.devices[col*stages+i];
                        net+=graph.fluidRate(p,id,in);
                        if(i&&choice.cuts.contains(id))exact=false;
                    }
                    if(abs(net)>eps)exact=false;
                }
                if(!exact)continue;
                int pitch=max(dim.x,offset+size.x)-min(0,offset);
                for(int start=0;start<count;){
                    int n=min(count-start,depth/stages);
                    double solid=0,liquid=0;
                    for(int j=0;j<n;++j){
                        int id=src.devices[start+j];
                        if(item)solid-=graph.rate(p,id,item->key);
                        if(cross)liquid-=graph.fluidRate(p,id,*cross);
                        if(j&&((item&&solid>p.hw.capacity(item->key,p.maxTier,true)+eps)||liquid>fluidPortRate+eps||
                               choice.cuts.contains(id)||choice.cuts.contains(dst.devices[(start+j)*stages])))n=j;
                    }
                    SupplySpacing spaces(p.hw,pitch,n,choice.powerPrototype);
                    Bank bank;
                    int top=stages*size.y;
                    // A gap already contains the connection between two
                    // through boxes. Feed that segment from the perpendicular
                    // edge without leaving a redundant pipe at the row end.
                    bool header=choice.headerInlet&&cross&&through&&n>1&&(spaces.first<n||pitch>dim.x)&&
                        p.boundary.at(cross->key)>0&&(!p.entries.contains(cross->key)||
                        p.entry(cross->key).dir%2==0)&&!p.centralized&&p.repeatAxis<0;
                    int pad=max(int(cross&&!header),-offset);
                    Track water{cross?cross->key:"",-1,-1},supply{item?item->key:"",-1,1};
                    int end=0;
                    for(int j=0;j<n;++j){
                        int id=src.devices[start+j];
                        int x=pad+j*pitch+spaces.offset(j);
                        if(j&&spaces.offset(j)>spaces.offset(j-1)){
                            int gap=x+min(0,offset)-spaces.width;
                            for(int k=0;k<top+dim.y;++k)bank.serviceStrip.push_back({gap,k});
                        }
                        bank.devices.push_back({id,{{x,top},turn,graph.load[id]}});
                        for(int i=0;i<stages;++i){
                            int next=dst.devices[(start+j)*stages+i];
                            bank.devices.push_back({next,{{x+offset,top-(i+1)*size.y},rotation,graph.load[next]}});
                        }
                        if(cross){
                            if(!j)water.taps.push_back({id,{x-1,top+y},0.,-1});
                            else for(int k=end;k<x;++k){
                                if(header&&water.entry<0&&k==x-1){
                                    water.taps.front().machine=id;
                                    water.taps.front().p={k,top+y};
                                    water.entry=2;
                                }else water.manifold.push_back({k,top+y});
                            }
                            water.taps.front().amount+=graph.fluidRate(p,id,*cross);
                        }
                        if(item){
                            double rate=graph.rate(p,id,item->key);
                            Point arm{x+dim.x/2,top+dim.y};
                            supply.taps.push_back({id,arm+delta[2],rate,int(bank.assets.size())});
                            bank.assets.push_back(Asset::straight(arm,p.hw.pick(item->key,rate,1),2,item->key));
                        }
                        end=x+dim.x;
                    }
                    bank.size={end+max(0,offset+size.x-dim.x),top+dim.y+(item?2:0)};
                    if(cross)bank.tracks.push_back(move(water));
                    if(item)bank.tracks.push_back(move(supply));
                    bindInlets(bank);
                    banks.push_back(move(bank));start+=n;
                }
                paired[first]=count;
                paired[dst.devices.front()]=int(dst.devices.size());
                break;
            }
        }
    }
}
}
