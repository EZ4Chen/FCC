#pragma once
#include "routing/channel.hpp"
#include <fcc/economy.hpp>
#include <fcc/model/retention.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace physical {
using namespace std;
using J=nlohmann::json;
// The text identifies a diagnostic. Search decisions depend on the physical
// constraint and on stable device ids, even before a bank has been built.
enum class Conflict { Other, Capacity, Interface, FluidContact, Beacon, Controls, Freshness };
string_view constraintName(Conflict c){
    switch(c){
    case Conflict::Capacity:return "capacity";
    case Conflict::Interface:return "interface";
    case Conflict::FluidContact:return "fluid_contact";
    case Conflict::Beacon:return "beacon";
    case Conflict::Controls:return "controls";
    case Conflict::Freshness:return "freshness";
    default:return "other";
    }
}
struct Alternative {
    int first;
    string mode;
    enum Kind { Transfer, Faces, Sockets } kind=Transfer;
    vector<int> slots;
};
struct Blocked : runtime_error {
    int group; string net;
    Conflict conflict=Conflict::Other;
    int first=-1, count=0;
    int release=-1; // consumer module whose direct partition cannot be built
    vector<Alternative> alternatives;
    double requiredRate=0,availableRate=0;
    Blocked(string reason,int g=-1,string k=""):runtime_error(reason),group(g),net(k){}
    Blocked(Conflict type,string reason,int g=-1,string k=""):Blocked(move(reason),g,move(k)){conflict=type;}
};
void require(bool ok,string_view msg){if(!ok)throw runtime_error(string(msg));}

struct Hardware {
    struct Belt {
        string name,tunnel,loader;
        double speed,loaderSpeed;
        int span;
        string splitter;
        bool open=false;
        const string& type(int kind)const{return kind?tunnel:name;}
    };
    struct Arm {
        string name;
        int reach,weight,filters;
        double rate,watts,swings;
        int hand;
        bool bulk;
        double rotation,extension;
        bool full=false,diagonal=false,free=false,offset=false;
        int spans=0;
        double wire=0;
        int beltStack=1;
        bool accepts(int x,int y)const{
            x=abs(x);y=abs(y);
            int r=max(x,y);
            return r>=1&&r<=3&&(spans&(1<<r))&&(min(x,y)==0||(x==y?diagonal:free));
        }
        bool covers(int distance)const{return distance==reach||accepts(distance,0);}
    };
    struct Pick {
        const Arm* arm;
        int distance;
        double rate;
        int stack=0;
        // Prefer spare pickup capacity, up to the available bases. Callers
        // still have to check the actual rate or fit an angled stroke.
        int taps(double demand,int slots)const{
            return min(slots,int(ceil(abs(demand)/min(4.8,rate)-1e-9)));
        }
    };
    struct Pole {
        string name;
        int size,connections,weight;
        double radius,wire;
    };
    vector<Belt> belts{Belt{}};
    vector<Arm> arms;
    struct Chest {string name; int slots=0; double wire=0;};
    vector<Chest> buffers;
    // Use catalogue keys inside the search. Only actual prototypes and
    // their installed quality belong in the blueprint and purchase list.
    map<string,pair<string,string>> variants;
    const string& prototype(const string& key)const{
        auto it=variants.find(key);
        return it==variants.end()?key:it->second.first;
    }
    string quality(const string& key)const{
        auto it=variants.find(key);
        return it==variants.end()?"normal":it->second.second;
    }
    // One swing carries at most a single stack of the transported item.
    // Only caps below an available hand can change the physical search.
    map<string,int> stackCaps;
    map<string,int> slotSizes;
    map<string,int> beltStacks;
    int layers(const string& key)const{
        auto it=beltStacks.find(key);
        return it==beltStacks.end()?1:it->second;
    }
    int stackCap(const string& key)const{
        auto it=stackCaps.find(key);
        return it==stackCaps.end()?INT_MAX:it->second;
    }
    int hand(const Arm& a,const string& key)const{return min(a.hand,stackCap(key));}
    double beltRate(const Arm& a,const string& key)const{return min(a.rate,hand(a,key)*a.swings);}
    bool stacks(const Arm& a,const string& key)const{
        int height=layers(key);
        return a.full&&a.beltStack>=height&&hand(a,key)>=height;
    }
    double stackLimit(const string& key,int reach,bool filtered)const{
        double speed=0;
        for(auto& a:arms)if(stacks(a,key)&&a.covers(reach)&&(!filtered||a.filters))
            speed=max(speed,min(a.rate,layers(key)*a.swings));
        return speed;
    }
    // A bulk inserter can gather from both lanes of a full intake. An
    // unloading arm deposits onto one lane. Two items fit in the drop
    // window during the swing. The remaining items need belt advance.
    double movingRate(const Arm& a,const string& key,int grade,bool intake,int stack=0,double upstream=0)const{
        int n=min(stack?stack:a.hand,stackCap(key));
        if(!a.bulk||a.full||a.reach!=1||n<4)return min(a.rate,n*a.swings);
        double stream=capacity(key,grade,intake)-upstream;
        if(stream<=0)return 0;
        double ticks=2*ceil(.5/a.rotation-1.e-9)+ceil(60.*(intake?n:n-2)/stream-1.e-9);
        return min(n*a.swings,60.*n/ticks);
    }
    bool adjustable=false;
    vector<Pole> poles;
    map<string,int> splitters;
    map<string,int> grades,prices{{"constant-combinator",1},{"arithmetic-combinator",2},{"lightning-rod",0},{"heat-pipe",1}};
    string pipe,buried,chest;
    int chestSide=1,chestSlots=0;
    bool fullHands=false;
    int requesterSlots=0;
    int hubSize=0,providerSlots=0;
    double hubRadius=0,hubWatts=0;
    double pumpWatts=0,pumpPerTick=0,controlWire=0,pumpWire=0,boxWire=0;
    map<string,double> circuitReach;
    bool twoTiles(const string& name)const{
        return name=="arithmetic-combinator"||name=="decider-combinator"||name=="pump";
    }
    struct Tank {
        string name;
        int size=0;
        double volume=0,wire=0;
        vector<array<int,3>> ports;
        // Top and bottom sockets on a tank in its blueprint orientation.
        int socketX(int dir)const{
            for(auto [x,y,d]:ports)if(d==dir)return size/2+x;
            throw runtime_error("tank lacks a vertical priming socket");
        }
    } tank;
    map<string,int> beaconSides;
    int side(const string& name)const{
        if(auto it=beaconSides.find(name);it!=beaconSides.end())return it->second;
        if(name=="roboport")return hubSize;
        if(name==chest)return chestSide;
        if(auto post=pole(name))return post->size;
        return name==tank.name?tank.size:1;
    }
    bool poweredPort(const string& name)const{
        return arm(name)!=nullptr||beaconSides.contains(name)||name=="pump"||name=="decider-combinator"||name=="roboport";
    }
    int pipeReach=0;
    vector<string> pipeCategories;
    bool acceptsPipe(const J& port)const{
        auto matches=[&](const string& category){
            return ranges::find(pipeCategories,category)!=pipeCategories.end();
        };
        if(!port.contains("categories"))return matches("default");
        for(auto& category:port.at("categories"))if(matches(category.get<string>()))return true;
        return false;
    }
    ChannelRules channels;
    fcc::economy::Book construction;
    // Unit quotes guide individual A* steps. Only a whole installed bill
    // can price shared ingredients and coproducts for actual selection.
    void quoteChannels(){
        using fcc::economy::Micros;
        array<Micros,33> belt{},mouth{};
        auto price=[&](const string& name)->Micros{
            auto q=construction.evaluate({{{name,"normal",true},1}});
            return q.unknown.empty()?q.us:0;
        };
        Micros peak=0;
        for(int i=1;i<=channels.layers;++i){
            belt[i]=price(belts[i].name);
            mouth[i]=price(belts[i].tunnel);
            peak=max({peak,belt[i],mouth[i]});
        }
        if(!peak)return;
        channels.quoted=true;
        auto scale=[&](Micros v){return v?max(1,int(llround(4096.*v/peak))):0;};
        for(int i=channels.layers;i>0;--i){
            channels.belt[i]=scale(belt[i]);
            channels.mouth[i]=scale(mouth[i]);
            int bound=channels.belt[i];
            for(int j=i;j<=channels.layers;++j)if(channels.mouth[j])
                bound=min(bound,2*channels.mouth[j]/(channels.span[j]+1));
            channels.bound[i]=bound;
        }
    }
    Hardware(const J& data,const J& production):construction(production){
        auto& nets=production.at("nets");
        if(production.contains("belt_stacks"))beltStacks=production.at("belt_stacks");
        auto unit=[&](const J& v){
            string name=v.at("kind")=="startup-pump"?"pump":v.at("name").get<string>();
            if(v.contains("quality"))variants[name]={v.at("prototype"),v.at("quality")};
            int weight=v.at("weight");
            require(weight>0&&weight<1000&&prices.emplace(name,weight).second,"invalid/duplicate device "+name);
            return name;
        };
        channels.reach=0;
        channels.layers=int(data.at("belts").size());
        require(channels.layers>0&&channels.layers<=32,"invalid belt layer count");
        if(data.contains("circuit_reach"))circuitReach=data.at("circuit_reach");
        for(auto& v:data.at("belts")){
            Belt a{unit(v),v.at("tunnel"),v.at("loader"),v.at("speed"),v.at("loader_speed"),v.at("span"),
                   v.value("splitter",string{}),v.value("open_inlet",false)};
            int i=int(belts.size());
            require(a.speed>0&&a.speed>=belts.back().speed&&a.loaderSpeed+1e-6>=a.speed&&
                    (a.span>=2||(a.span==0&&a.open))&&a.span<=255,"invalid belt or tunnel "+a.name);
            require(prices.emplace(a.tunnel,5*prices.at(a.name)).second,"duplicate tunnel "+a.tunnel);
            grades[a.name]=grades[a.tunnel]=i;
            if(v.contains("wire"))circuitReach[a.name]=v.at("wire");
            if(!a.splitter.empty()){
                auto [it,fresh]=splitters.emplace(a.splitter,i);
                if(fresh)require(prices.emplace(a.splitter,8*prices.at(a.name)).second,
                                 "splitter duplicates another device "+a.splitter);
                else require(abs(belts[it->second].speed-a.speed)<=1e-6&&
                             prices.at(a.splitter)==8*prices.at(a.name),"ambiguous splitter "+a.splitter);
            }
            channels.span[i]=a.span;
            channels.reach=max(channels.reach,a.span);
            belts.push_back(move(a));
        }
        quoteChannels();
        for(auto& v:data.at("arms")){
            double spin=v.at("rotation"),extend=v.at("extension");
            Arm a{unit(v),v.at("reach"),v.at("weight"),v.at("filters"),0,v.at("watts"),
                  60*spin,v.at("hand"),v.at("bulk"),spin,extend,v.at("full")};
            a.beltStack=v.value("belt_stack",1);
            a.wire=v.value("wire",0.);
            if(v.contains("vectors")){
                auto& vec=v.at("vectors");
                a.spans=(vec.at("short")==true?2:0)|(vec.at("long")==true?4:0)|(vec.at("extended")==true?8:0);
                require(a.spans&(1<<a.reach),"invalid custom inserter reach");
                a.diagonal=vec.at("diagonal");a.free=vec.at("free");a.offset=vec.at("offset");
                adjustable=true;
            }
            // At most one full round trip per revolution. Belt tracking,
            // extension and partial pickup reduce the engineering allowance.
            // Only a game measurement certifies the actual rate.
            double factor=a.bulk?8.:a.reach==2?5.:a.weight==1?(.8/.35):4.;
            a.rate=min(a.swings*a.hand,factor*min(spin/.04,extend/.1));
            fullHands|=a.full;
            require(a.rate>0&&(a.reach==1||a.reach==2),"invalid inserter "+a.name);
            arms.push_back(move(a));
        }
        int largest=0;
        for(auto& a:arms)largest=max(largest,a.hand);
        for(auto& [key,net]:nets.items())if(net.contains("stack_size")){
            int size=net.at("stack_size");
            require(net.at("kind")=="item"&&size>0&&net.at("stack_size")==size,"invalid stack size "+key);
            slotSizes[key]=retention::slotSize(production,key);
            if(size<largest)stackCaps.emplace(key,size);
        }
        for(auto& v:data.at("poles")){
            Pole a{unit(v),v.at("size").at(0),v.at("connections"),v.at("weight"),v.at("radius"),v.at("wire")};
            require(a.size>=1&&a.size<=2&&a.radius>0&&a.wire>0&&a.connections>0,"invalid power pole "+a.name);
            poles.push_back(move(a));
        }
        require(!poles.empty()&&limit(1)>0,"missing power pole or short inserter");
        if(!data.at("pipes").empty()){
            pipe=unit(data.at("pipes").at(0));
            buried=unit(data.at("buried_pipes").at(0));
            pipeCategories=data.at("pipes").at(0).value("categories",vector<string>{"default"});
            require(acceptsPipe(data.at("buried_pipes").at(0)),"pipe connection categories do not match");
            pipeReach=data.at("buried_pipes").at(0).at("span");
            require(pipeReach>=2&&pipeReach<=255,"invalid underground pipe");
        }
        if(data.contains("tanks")&&!data.at("tanks").empty()){
            auto& t=data.at("tanks").at(0);
            require(acceptsPipe(t),"tank connection category does not match pipe");
            tank={unit(t),t.at("size").at(0),t.at("volume"),t.at("wire"),t.at("ports")};
            require(tank.size>=1&&tank.size<=15&&tank.size%2==1&&tank.size==t.at("size").at(1)&&
                    tank.volume>0&&tank.wire>0&&!tank.ports.empty(),"invalid signal tank");
            for(auto [x,y,d]:tank.ports){
                int r=tank.size/2;
                require(d>=0&&d<=12&&d%4==0&&max(abs(x),abs(y))<=r&&
                        array{-y,x,y,-x}[d/4]==r,"invalid fluid socket");
            }
        }
        for(auto& v:data.at("buffers")){
            auto name=unit(v);
            require(v.at("size")==J{1,1}&&v.at("slots")>0,"invalid transfer chest");
            buffers.push_back({name,v.at("slots"),v.value("wire",0.)});
        }
        for(auto& v:data.at("pumps")){
            unit(v);
            pumpWatts=v.at("watts");pumpWire=v.at("wire");pumpPerTick=v.at("per_tick");
            auto accepts=[&](const J& links){
                return ranges::any_of(links,[&](const J& link){return ranges::find(pipeCategories,link.get<string>())!=pipeCategories.end();});
            };
            require(accepts(v.at("inputs"))&&accepts(v.at("outputs")),"incompatible pump connection category");
        }
        if(data.contains("startup"))for(auto& v:data.at("startup")){
            auto name=unit(v);
            if(v.at("kind")=="startup-box"){
                require(v.at("slots")>0,"empty priming box");
                require(name=="requester-chest","expected requester chest");
                requesterSlots=v.at("slots");boxWire=v.value("wire",0.);
            }else if(name=="roboport"){
                hubSize=v.at("size").at(0);hubRadius=v.at("radius");hubWatts=v.at("watts");
                require(hubSize>0&&hubSize<=15&&v.at("size")==J{hubSize,hubSize}&&hubRadius>0&&
                        hubWatts>0&&v.at("robots")>0,"invalid roboport");
                continue;
            }else if(name=="passive-provider-chest"){
                providerSlots=v.at("slots");
                require(providerSlots>0,"empty provider chest");
            }else{
                require(name=="decider-combinator","invalid priming device");
                controlWire=v.at("wire");
            }
            require(v.at("size")==J{1,twoTiles(name)?2:1},"invalid priming footprint");
        }
        if(!data.at("chests").empty()){
            auto& v=data.at("chests").at(0);
            chest=providerSlots&&v.at("name")=="passive-provider-chest"?"passive-provider-chest":unit(v);
            chestSide=v.at("size").at(0);
            chestSlots=v.at("slots");
            require(chestSide>=1&&chestSide<=15&&v.at("size").at(1)==chestSide,"invalid provider size");
        }
        channels.padding=max({14,channels.reach+2,pipeReach+4});
    }
    int count()const{return channels.layers;}
    // Speed is physical belt travel. Stacks multiply the density of
    // this material only, including on a lane shared with another item.
    double capacity(const string& key,int grade,bool both=false)const{
        return belts.at(grade).speed*layers(key)*(both?1.:.5);
    }
    double lane(const string& key)const{return capacity(key,count());}
    int tier(const string& key,double rate,bool both=false)const{
        for(int i=1;i<=count();++i)if(rate<=capacity(key,i,both)+1e-8)return i;
        return count()+1;
    }
    const Arm* arm(const string& name)const{
        for(auto& a:arms)if(a.name==name)return &a;
        return nullptr;
    }
    const Pole* pole(const string& name)const{
        for(auto& v:poles)if(v.name==name)return &v;
        return nullptr;
    }
    // A free placement can mix all enabled prototypes. A competing
    // placement may reserve sites for a single, explicitly enabled type.
    span<const Pole> supply(const string& name)const{
        if(name.empty())return poles;
        auto selected=pole(name);
        require(selected!=nullptr,"power prototype outside device list");
        return {selected,1};
    }
    vector<string> powerOptions()const{
        vector<string> options;
        if(poles.size()>1)for(auto& v:poles){
            // The hardware catalog is ordered by price, then name.
            if(ranges::any_of(options,[&](auto& name){
                auto& w=*pole(name);
                return w.radius==v.radius&&w.size==v.size&&w.wire==v.wire&&w.connections==v.connections;
            }))continue;
            options.push_back(v.name);
        }
        return options;
    }
    const Arm& at(const string& name)const{
        auto a=arm(name);
        require(a!=nullptr,"inserter outside device list "+name);
        return *a;
    }
    double limit(int reach,const string& key={})const{
        double rate=0;
        for(auto& a:arms)if(!a.full&&a.covers(reach))rate=max(rate,beltRate(a,key));
        return rate;
    }
    Pick pick(const string& key,double rate,int reach=1,bool economy=false,bool filtered=false)const{
        rate=abs(rate);
        auto rank=[&](const Arm& a){
            // Prefer high pickup headroom for busy single-lane transfers.
            bool regular=reach==1&&!economy;
            double capacity=beltRate(a,key);
            bool undersized=capacity+1e-6<rate;
            return tuple{undersized,undersized?-capacity:0.,regular&&rate>1.7&&!a.bulk,
                         regular&&a.weight==1,a.weight,-capacity,a.reach!=reach,a.name};
        };
        const Arm* best=nullptr;
        for(auto& a:arms)if(!a.full&&a.covers(reach)&&(!filtered||a.filters>0)&&(!best||rank(a)<rank(*best)))best=&a;
        if(!best&&filtered)throw Blocked(Conflict::Interface,"no filtered inserter",-1,key);
        if(!best)throw Blocked(Conflict::Interface,"no allowed inserter with reach "+to_string(reach),-1,key);
        return {best,reach,beltRate(*best,key)};
    }
    // Signed flow is positive only for a real deposit on the belt.
    // Pickups from a stacked belt need not wait for a full hand.
    Pick beltPick(const string& key,double flow,int reach,bool filtered)const{
        int height=layers(key);
        if(flow<=0||height==1)return pick(key,flow,reach,false,filtered);
        Pick best{};
        auto rank=[&](const Pick& v){
            bool small=v.rate+1.e-6<flow;
            return tuple{small,small?-v.rate:0.,v.arm->weight,-v.rate,v.arm->name};
        };
        for(auto& a:arms)if(stacks(a,key)&&a.covers(reach)&&(!filtered||a.filters)){
            Pick candidate{&a,reach,min(a.rate,height*a.swings),height};
            if(!best.arm||rank(candidate)<rank(best))best=candidate;
        }
        if(!best.arm)throw Blocked(Conflict::Interface,"stack inserter reach",-1,key);
        return best;
    }
};
}
