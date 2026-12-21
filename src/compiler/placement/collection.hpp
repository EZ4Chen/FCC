#pragma once
#include "placement/mapping.hpp"

namespace physical {
// A producer can deliver directly onto a shared line, or have an ordinary
// output arm do so. Ports are measured in the machine's rotated frame.
inline int outletTurn(const Module& m,int side){
    for(int turn=0;turn<4;++turn){
        if(!m.ejection)return side?3:1;
        Point port=rotateBy(*m.ejection,turn)-corner(m.dimensions,turn);
        auto extent=m.extent(turn);
        if(port.x==(side?-1:extent.x)&&port.y>=0&&port.y<extent.y)return turn;
    }
    return -1;
}
inline Mixture productsOf(const Problem& p,const Module& m,double crafts){
    Mixture result;
    for(auto& pin:m.pins)if(pin.amount>0){
        if(m.rolls.contains(pin.key)&&!p.sortQualities)
            result.add({pin.key,{}},0,crafts*pin.amount);
        else if(m.rolls.contains(pin.key)){
            for(auto& [q,prob]:m.rolls.at(pin.key))result.add({pin.key,q},0,crafts*pin.amount*prob);
        }else result.add({pin.key,p.itemQuality(pin.key)},0,crafts*pin.amount);
    }
    return result;
}

// Banks contain only contacts that actually have to line up. A mixed belt
// between banks belongs to the same routing problem as every pure belt.
struct MixedBank {
    const Problem& p;
    const Netlist& graph;
    const Hardware::Belt& belt;
    Bank bank;
    int put(int x,int y,int dir=2,int kind=0){
        int id=int(bank.assets.size());
        bank.collection.belts.push_back(id);
        bank.assets.push_back({{x,y},belt.type(kind),dir,kind,{}});
        return id;
    }
    int feed(const CollectionRow& row){
        auto& ref=p.module(row.devices[0].front());
        auto extent=ref.extent(outletTurn(ref,0));
        auto width=[&](int side){
            if(row.devices[side].empty())return 0;
            return extent.x+!ref.ejection+2*int(row.feed[side].size())+1;
        };
        int x=width(0);
        bank.size.x=x+1+width(1);
        int bottom=0;
        map<int,pair<int,int>> mouths;
        for(int side:{0,1}){
            int sign=side?1:-1,inward=side?1:3;
            vector<int> tracks;
            for(auto& [key,rate]:row.feed[side]){
                int t=int(bank.tracks.size());
                auto& track=bank.tracks.emplace_back(Track{key,-1,2});
                bool external=p.boundary.at(key)>0;
                track.separateInlet=external&&!p.centralized&&!p.entry(key).through;
                if(track.separateInlet&&!p.entries.contains(key)&&p.repeatAxis<0)track.entry=2;
                tracks.push_back(t);
            }
            int top=1;
            for(int id:row.devices[side]){
                auto& m=p.module(id);
                int turn=outletTurn(m,side);
                auto size=m.extent(turn);
                int near=x+sign*(1+!m.ejection);
                Point origin{side?near:near-size.x+1,top};
                int y=top+size.y/2;
                int arm=-1;
                if(m.ejection){
                    auto point=origin+rotateBy(*m.ejection,turn)-corner(m.dimensions,turn);
                    require(point.x==x,"misaligned belt discharge");
                    y=point.y;
                }
                // Two opposing sources may not share one insertion point.
                if(mouths.contains(y)){++origin.y;++y;}
                if(!m.ejection){
                    double total=0;
                    for(auto& pin:m.pins)if(pin.amount>0)total+=pin.amount*m.cap;
                    auto pick=p.hw.mixedPick(total,!m.fuel.empty());
                    // A mixed hand may have just one item. Never rely on
                    // filling it with different products on the same swing.
                    if(pick.arm->swings+eps<total)throw Blocked(Conflict::Capacity,"inserter capacity",-1,m.key);
                    arm=int(bank.assets.size());
                    bank.assets.push_back(Asset::straight({x+sign,y},pick,inward,m.key));
                }
                require(mouths.emplace(y,pair{id,arm}).second,"overlapping belt discharges");
                bank.devices.push_back({id,{origin,turn,graph.load[id]}});
                int reach=0;
                for(int tid:tracks){
                    auto& t=bank.tracks[tid];
                    double q=graph.rate(p,id,t.key);
                    ++reach;
                    auto pick=p.hw.beltPick(t.key,q,reach,m.filtered.contains(t.key),p.maxTier,true);
                    if(pick.rate+eps< -q)throw Blocked(Conflict::Capacity,"inserter capacity",-1,t.key);
                    Point base{near+sign*size.x,origin.y+reach-1};
                    t.taps.push_back({id,base+delta[inward]*reach,q,int(bank.assets.size())});
                    bank.assets.push_back(Asset::straight(base,pick,inward,t.key));
                }
                top=origin.y+size.y;
            }
            bottom=max(bottom,top);
        }
        bank.size.y=bottom+1;
        int outlet=-1;
        for(int y=mouths.begin()->first;y<bottom;++y){
            outlet=put(x,y);
            if(auto it=mouths.find(y);it!=mouths.end())
                bank.collection.sources.push_back({it->second.first,outlet,it->second.second});
        }
        return outlet;
    }

    // A filter needs a second face. A final remainder needs only a belt.
    // Reserve a crossing precisely where a surviving lane and the pure
    // takeoff intersect. A single terminal can turn directly toward its edge.
    void separate(const SortStep& step,const vector<vector<int>>& producers,
                  vector<int>& heads,vector<int>& tails){
        const auto& key=step.key;
        auto& track=bank.tracks.emplace_back(Track{key.item,-1,1});
        track.separateOutlet=p.boundary.at(key.item)<0&&!graph.consumers.contains(key.item);
        const int n=int(producers.size());
        const bool direct=track.separateOutlet&&n==1;
        int y=max(1,bank.size.y);
        int x=1;
        int pitch=step.last&&heads.front()<0?1:2;
        for(int i=0;i<n;++i){
            int station=put(x,y);
            bank.collection.stages.push_back(station);
            if(heads[i]<0)heads[i]=station;
            int feeder=station;
            Point tap{x,y+1};
            if(!step.last){
                auto& filter=bank.assets[station];
                filter.name=belt.splitter;
                filter.branchSide=-1;
                bank.collection.filters[station]=key;
                int face=filter.other().x;
                feeder=put(face,y+1,direct?1:2);
                tap=bank.assets[feeder].p+delta[bank.assets[feeder].dir];
            }
            auto& outlet=bank.collection.outlets[feeder];
            outlet.key=key;
            double total=0;
            for(int id:producers[i]){
                double rate=productsOf(p,p.module(id),graph.load[id]).rate(key);
                if(rate>0){outlet.producers.emplace_back(id,rate);total+=rate;}
            }
            auto& contact=track.taps.emplace_back(Tap{-1,tap,total,-1});
            contact.sorted=feeder;
            bool crossing=!step.last&&(i>0||!track.separateOutlet);
            int last=tap.y+int(!step.last&&!direct);
            if(crossing){
                put(x,tap.y-1,2,1);
                tails[i]=put(x,tap.y+1,2,2);
            }else if(!step.last){
                for(int row=y+1;row<=last;++row)tails[i]=put(x,row);
            }
            bank.size.y=max(bank.size.y,last+1);
            bank.size.x=max(bank.size.x,tap.x+2);
            x+=pitch;
        }
    }
};

// The identity of a stream describes its provenance, never its x position.
// Only consecutive cuts sharing the same approaches can share local belts.
// At a junction the next bank gets its own position and orientation.
inline bool sameApproaches(const SortStep& a,const SortStep& b){
    return ranges::equal(a.cuts,b.cuts,[](auto u,auto v){
        return u.stream==v.stream&&v.join<0;
    });
}

inline bool Mapping::collect(const Row& row,int depth,const Partition& choice,bool opposed){
    if(!row.via.empty()||p.inventory||row.devices.empty())return false;
    int first=row.devices.front();
    auto& sample=p.module(first);
    if(sample.beacon>=0||!sample.draw.empty()||!sample.charge.empty())return false;
    int out=0,in=0;
    for(auto& pin:sample.pins){
        if(pin.fluid||p.perish.contains(pin.key)||p.retention.contains(pin.key))return false;
        if(pin.amount>0){
            if(p.hw.layers(pin.key)>1)return false;
            ++out;
        }else ++in;
    }
    bool separate=p.separate(sample);
    if(!in||in>2||(!separate&&out<2)||p.hw.limit(1)<=0||(in==2&&!p.hw.limit(2)))return false;
    int turn=outletTurn(sample,0);
    if(turn<0||sample.extent(turn).y<in)return false;
    int tier=p.hw.count();
    while(tier>0&&(p.hw.belts[tier].splitter.empty()||p.hw.belts[tier].span<2))--tier;
    if(!tier)return false;
    const auto& kit=p.hw.belts[tier];
    const auto& ids=row.devices;
    const int n=int(ids.size());
    map<SortKey,double> rates;
    vector<Mixture> products;
    vector<map<string,double>> inputs;
    for(int id:ids){
        auto& m=p.module(id);
        if(feeds.split(id)||m.beacon>=0||!m.charge.empty()||!m.draw.empty()||
           m.ejection!=sample.ejection||m.dimensions!=sample.dimensions)return false;
        auto& load=inputs.emplace_back();
        for(auto& pin:m.pins)if(pin.amount<0)load[pin.key]=-pin.amount*m.cap/p.hw.layers(pin.key);
        auto& source=products.emplace_back(productsOf(p,m,m.cap));
        if(!source.fits(kit.speed))return false;
        for(auto& [k,part]:source.cargo)rates[k]+=part.rate[0];
    }
    for(auto& mix:products)if(mix.cargo.size()!=rates.size())return false;
    vector<SortKey> order;
    for(auto& [k,_]:rates)order.push_back(k);
    ranges::stable_sort(order,[&](auto& a,auto& b){return rates.at(a)>rates.at(b);});
    bool local=sample.ejection?int(sample.pins.size())<=min(8,2*(sample.dimensions.x+sample.dimensions.y)):
                              sample.pins.size()<=6;
    bool prefer=separate||!local||n>1;
    auto mode=requested.contains(first)?requested.at(first):(prefer?"mix":"local");
    if(mode!="mix"&&!mode.starts_with("mix-")){
        if(separate)return false;
        alternatives.emplace_back(first,"mix");
        if(mode=="local"){
            requested.erase(first);
            if(prefer)transfers[first]="local";
        }
        return false;
    }
    if(local&&!separate)alternatives.emplace_back(first,"local");
    if(mode!="mix"&&mode!="mix-rows"&&mode!="mix-near"&&mode!="mix-wide"&&mode!="mix-groups")
        throw Blocked(Conflict::Interface,"unavailable transfer",-1,sample.key);
    if(mode=="mix-near"){
        ranges::stable_sort(order,[&](auto& a,auto& b){
            return graph.consumers.contains(a.item)>graph.consumers.contains(b.item);
        });
        if(order.size()>2&&graph.consumers.contains(order[0].item)==graph.consumers.contains(order[1].item))
            swap(order[0],order[1]);
    }
    int width=min(depth,p.limit);
    if(mode=="mix-wide")width=max(1,(width+1)/2);
    vector<CollectionRow> rows;
    auto appendRow=[&](int i,int limit){
        int id=ids[i];
        bool start=rows.empty()||choice.cuts.contains(id)||
                   feeds.separate(rows.back().devices[0].front(),id);
        auto insert=[&](){
            auto& line=rows.back();
            return line.output.canDischargeWith(products[i],kit.speed)&&
                   line.add(id,products[i],inputs[i],p.hw.belts[p.maxTier].speed,kit.speed,limit);
        };
        if(!start&&insert())return true;
        rows.emplace_back();
        return insert();
    };
    for(int i=0;i<n;++i)if(!appendRow(i,width))return false;
    // Spread the last partial row instead of paying for sparsely loaded
    // stations. Each physical column still respects the player's row limit.
    if(opposed&&rows.size()>1){
        width=(n+int(rows.size())-1)/int(rows.size());
        rows.clear();
        for(int i=0;i<n;++i)if(!appendRow(i,width))return false;
    }
    // Compete independent local, intermediate and full pooling within
    // the original transfer search. Each row is free to move in all cases.
    // Cut a local pool when the next row would need an extra pure lane.
    // A light final row can share a pool even when full rows cannot.
    vector<int> breaks;
    Mixture pooled;
    for(int i=0;i<int(rows.size());++i){
        if(!pooled.canDischargeWith(rows[i].output,kit.speed)){
            breaks.push_back(i);
            pooled={};
        }
        pooled.merge(rows[i].output);
    }
    bool partial=!breaks.empty()&&breaks.size()+1<rows.size();
    breaks.push_back(int(rows.size()));
    struct Stream {int bank,exit;vector<int> producers;};
    for(int i=0,pool=0;i<int(rows.size());){
        int stop=mode=="mix-rows"?i+1:mode=="mix-groups"?breaks.at(pool++):int(rows.size());
        int len=stop-i;
        vector<CollectionRow> part(rows.begin()+i,rows.begin()+i+len);
        auto plan=sortingPlan(part,order,kit.speed,true);
        if(plan.empty())throw Blocked(Conflict::Capacity,"mixed lane capacity",-1,sample.key);
        map<int,Stream> live;
        for(int j=0;j<len;++j){
            auto& rowPart=part[j];
            MixedBank inlet{p,graph,kit};
            auto& stream=live[j];
            stream.bank=int(banks.size());
            stream.exit=inlet.feed(rowPart);
            for(auto& side:rowPart.devices)
                stream.producers.insert(stream.producers.end(),side.begin(),side.end());
            bindInlets(inlet.bank);
            banks.push_back(move(inlet.bank));
        }
        for(int begin=0;begin<int(plan.size());){
            int end=begin+1;
            const auto& start=plan[begin];
            auto destination=[&](const SortKey& key){
                return graph.consumers.contains(key.item)?-1:p.outDir(key.item);
            };
            while(end<int(plan.size())&&sameApproaches(start,plan[end])&&
                  destination(start.key)==destination(plan[end].key))++end;
            int dest=int(banks.size());
            int count=int(start.cuts.size());
            vector<vector<int>> sources(count);
            vector<int> heads(count,-1),tails(count,-1);
            auto eachInput=[&](auto action){
                for(int j=0;j<count;++j){
                    auto cut=start.cuts[j];
                    action(j,live.at(cut.stream),false);
                    if(cut.join>=0)action(j,live.at(cut.join),true);
                }
            };
            eachInput([&](int j,Stream& stream,bool){
                auto& idsHere=sources[j];
                idsHere.insert(idsHere.end(),stream.producers.begin(),stream.producers.end());
            });
            MixedBank station{p,graph,kit};
            for(int k=begin;k<end;++k)station.separate(plan[k],sources,heads,tails);
            eachInput([&](int j,Stream& stream,bool second){
                const auto& cut=start.cuts[j];
                int grade=p.hw.tier({},second?cut.otherPeak:cut.peak);
                streams.push_back({stream.bank,dest,stream.exit,heads[j],grade,second});
            });
            for(int j=0;j<count;++j){
                auto cut=start.cuts[j];
                if(cut.join>=0)live.erase(cut.join);
                if(plan[end-1].last)live.erase(cut.stream);
                else live.at(cut.stream)={dest,tails[j],move(sources[j])};
            }
            if(!plan[end-1].last)++station.bank.size.y; // mixed routing terminals
            banks.push_back(move(station.bank));
            begin=end;
        }
        require(live.empty(),"unterminated mixed conveyor");
        i=stop;
    }
    transfers[first]=mode;
    if(mode!="mix")alternatives.emplace_back(first,"mix");
    if(partial&&mode!="mix-groups")alternatives.emplace_back(first,"mix-groups");
    if(rows.size()>1&&mode!="mix-rows")alternatives.emplace_back(first,"mix-rows");
    if(n>1&&width>1&&mode!="mix-wide")alternatives.emplace_back(first,"mix-wide");
    if(order.size()>2&&mode!="mix-near")alternatives.emplace_back(first,"mix-near");
    return true;
}
}
