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

// Independent rows keep their own feed and lane limits. Their discharge
// ports line up with a common set of movable, perpendicular collectors.
struct CollectionGrid {
    const Problem& p;
    const Netlist& graph;
    const Hardware::Belt& belt;
    Bank bank;
    struct Column {
        int x,until;
        vector<int> machines;
        vector<int> parents;
    };
    map<int,Column> columns;
    int bottom=0;
    int put(int x,int y,int dir=2,int kind=0){
        int id=int(bank.assets.size());
        bank.collection.belts.push_back(id);
        bank.assets.push_back({{x,y},belt.type(kind),dir,kind,{}});
        return id;
    }
    void feed(const CollectionRow& row,int index){
        int sample=row.devices[0].front();
        auto& ref=p.module(sample);
        auto extent=ref.extent(outletTurn(ref,0));
        int inputs=int(row.feed[0].size());
        int half=extent.x+!ref.ejection+2*inputs+2;
        int x=bank.size.x+half;
        auto& column=columns[index];
        column.x=x;
        bank.size.x=x+half+1;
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
            int top=4;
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
                    auto pick=p.hw.pick({},total);
                    // A mixed hand may have just one item. Never rely on
                    // filling it with different products on the same swing.
                    if(pick.arm->swings+eps<total)throw Blocked("inserter capacity",-1,m.key);
                    arm=int(bank.assets.size());
                    bank.assets.push_back(Asset::straight({x+sign,y},pick,inward,m.key));
                }
                require(mouths.emplace(y,pair{id,arm}).second,"overlapping belt discharges");
                bank.devices.push_back({id,{origin,turn,graph.load[id]}});
                column.machines.push_back(id);
                int reach=0;
                for(int tid:tracks){
                    auto& t=bank.tracks[tid];
                    double q=graph.rate(p,id,t.key);
                    ++reach;
                    auto pick=p.hw.pick(t.key,-q,reach,false,m.filtered.contains(t.key));
                    if(pick.rate+eps< -q)throw Blocked("inserter capacity",-1,t.key);
                    Point base{near+sign*size.x,origin.y+reach-1};
                    t.taps.push_back({id,base+delta[inward]*reach,q,int(bank.assets.size())});
                    bank.assets.push_back(Asset::straight(base,pick,inward,t.key));
                }
                top=origin.y+size.y;
            }
            bottom=max(bottom,top+2);
        }
        for(int y=mouths.begin()->first;y<=mouths.rbegin()->first;++y){
            int cell=put(x,y);
            if(auto it=mouths.find(y);it!=mouths.end()){
                bank.collection.sources.push_back({it->second.first,cell,it->second.second});
                column.parents.push_back(cell);
            }
        }
        column.until=mouths.rbegin()->first+1;
    }

    void sort(const vector<SortStep>& program){
        for(auto& [_,c]:columns)for(int y=c.until;y<bottom;++y)put(c.x,y);
        int y=bottom;
        for(auto& step:program){
            auto& key=step.key;
            auto& track=bank.tracks.emplace_back(Track{key.item,-1,1});
            track.separateOutlet=p.boundary.at(key.item)<0&&!graph.consumers.contains(key.item);
            // Converge onto the unused input of the next filter. Every
            // surviving belt keeps its own lane identities through both turns.
            bool joining=ranges::any_of(step.cuts,[](auto v){return v.join>=0;});
            if(joining){
                for(auto [i,j]:step.cuts)if(j>=0){
                    auto& a=columns.at(i);
                    auto& b=columns.at(j);
                    for(int x=b.x;x>a.x+1;--x)put(x,y,3);
                    put(a.x+1,y);
                    a.machines.insert(a.machines.end(),b.machines.begin(),b.machines.end());
                    a.parents.insert(a.parents.end(),b.parents.begin(),b.parents.end());
                    columns.erase(j);
                }
                for(auto& [_,c]:columns)put(c.x,y);
                ++y;
            }
            set<int> closed;
            for(auto [i,j]:step.cuts){
                auto& c=columns.at(i);
                int x=c.x;
                int stage=int(bank.assets.size());
                bank.collection.stages.push_back({stage,move(c.parents)});
                c.parents={stage};
                if(step.last)closed.insert(i);
                else{
                    int id=put(x,y);
                    auto& splitter=bank.assets[id];
                    splitter.name=belt.splitter;splitter.branchSide=-1;
                    bank.collection.filters[id]=key;
                    ++x;
                }
                if(step.last)put(x,y);
                int end=put(x,y+1);
                auto& outlet=bank.collection.outlets[end];
                outlet.key=key;
                double total=0;
                for(int id:c.machines){
                    auto& m=p.module(id);
                    double rate=productsOf(p,m,graph.load[id]).rate(key);
                    if(rate>0){outlet.producers.emplace_back(id,rate);total+=rate;}
                }
                auto& tap=track.taps.emplace_back(Tap{-1,{x,y+2},total,-1});
                tap.sorted=end;
            }
            for(int i:closed)columns.erase(i);
            int lo=track.taps.front().p.x-1,hi=track.taps.back().p.x+1;
            for(auto& [i,c]:columns){
                bool split=ranges::any_of(step.cuts,[&](auto cut){return cut.column==i;});
                if(!split)put(c.x,y);
                if(c.x>=lo&&c.x<=hi){
                    put(c.x,y+1,2,1);put(c.x,y+3,2,2);
                }else for(int k=1;k<=3;++k)put(c.x,y+k);
            }
            y+=4;
        }
        require(columns.empty(),"unterminated mixed belt");
        bank.size.y=y+1;
    }
};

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
    if(mode!="mix"&&mode!="mix-rows"&&mode!="mix-near"&&mode!="mix-wide")
        throw Blocked("unavailable transfer",-1,sample.key);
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
    auto cut=[&](int i,int limit){
        int id=ids[i];
        bool start=rows.empty()||choice.cuts.contains(id)||
                   feeds.separate(rows.back().devices[0].front(),id);
        auto insert=[&](){return rows.back().add(id,products[i],inputs[i],
            p.hw.belts[p.maxTier].speed,kit.speed,limit);};
        if(!start&&insert())return true;
        rows.emplace_back();
        return insert();
    };
    for(int i=0;i<n;++i)if(!cut(i,width))return false;
    // Spread the last partial row instead of paying for sparsely loaded
    // stations. Each physical column still respects the player's row limit.
    if(opposed&&rows.size()>1){
        width=(n+int(rows.size())-1)/int(rows.size());
        rows.clear();
        for(int i=0;i<n;++i)if(!cut(i,width))return false;
    }
    vector<Bank> built;
    for(int i=0;i<int(rows.size());){
        int len=min(32,int(rows.size())-i);
        for(;;){
            vector<CollectionRow> part(rows.begin()+i,rows.begin()+i+len);
            auto plan=sortingPlan(part,order,kit.speed,mode!="mix-rows");
            if(!plan.empty()){
                CollectionGrid grid{p,graph,kit};
                for(int j=0;j<len;++j)grid.feed(part[j],j);
                grid.sort(plan);
                bindInlets(grid.bank);
                built.push_back(move(grid.bank));
                break;
            }
            if(len==1)return false;
            len=(len+1)/2;
        }
        i+=len;
    }
    transfers[first]=mode;
    if(mode!="mix")alternatives.emplace_back(first,"mix");
    if(rows.size()>1&&mode!="mix-rows")alternatives.emplace_back(first,"mix-rows");
    if(n>1&&width>1&&mode!="mix-wide")alternatives.emplace_back(first,"mix-wide");
    if(order.size()>2&&mode!="mix-near")alternatives.emplace_back(first,"mix-near");
    for(auto& b:built)banks.push_back(move(b));
    return true;
}
}
