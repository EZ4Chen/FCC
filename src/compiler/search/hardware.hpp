#pragma once
#include "routing/channel.hpp"
#include "routing/lane_use.hpp"
#include <fcc/economy.hpp>
#include <fcc/model/geometry.hpp>
#include <fcc/model/pipeline.hpp>
#include <fcc/model/retention.hpp>
#include <fcc/model/transfer.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace physical {
using namespace std;
using J=nlohmann::json;
// The text identifies a diagnostic. Search decisions depend on the physical
// constraint and on stable device ids, even before a bank has been built.
enum class Conflict { Other, Capacity, Interface, FluidContact, Pipeline, Beacon, Controls, Freshness };
inline string_view constraintName(Conflict c){
    switch(c){
    case Conflict::Capacity:return "capacity";
    case Conflict::Interface:return "interface";
    case Conflict::FluidContact:return "fluid_contact";
    case Conflict::Pipeline:return "pipeline_extent";
    case Conflict::Beacon:return "beacon";
    case Conflict::Controls:return "controls";
    case Conflict::Freshness:return "freshness";
    default:return "other";
    }
}
// The key is the first receiver. Keep the supplier with the displacement
// so a regrouped row cannot inherit an unrelated contact.
using DirectOffset=array<int,3>; // supplier, dx, dy in the unrotated bank
using SiteKey=tuple<string,int,int>;
using SiteChoices=map<SiteKey,int>;
// Names and device IDs survive regrouping. Record only non-default ranks
// actually installed, and retain the local upper bounds even on failure.
struct SiteDomain {
    SiteChoices requested,used,last;
    int choose(SiteKey key,int count){
        if(count<=1){last.erase(key);used.erase(key);return 0;}
        last[key]=count-1;
        auto it=requested.find(key);
        if(it==requested.end()||it->second<=0||it->second>=count){used.erase(key);return 0;}
        return used[key]=it->second;
    }
    // Factor a permutation into a sequence of selections without replacement.
    // Every ordering has a representation. No factorial table is constructed.
    template<class T>
    bool order(const string& kind,int machine,vector<T>& items){
        bool changed=false;
        for(int i=0;i+1<int(items.size());++i){
            int offset=choose({kind,machine,i},int(items.size())-i);
            if(offset){swap(items[i],items[i+offset]);changed=true;}
        }
        return changed;
    }
};
struct Alternative {
    int first;
    string mode;
    enum Kind { Transfer, Faces, Sockets, Inlets, Offset, ReleaseLanes } kind=Transfer;
    vector<int> slots;
    map<string,int> inlets;
    optional<DirectOffset> contact;
};
struct Blocked : runtime_error {
    int group; string net;
    Conflict conflict=Conflict::Other;
    enum class Flow { None, FixedConflict, Unresolved } flow=Flow::None;
    enum class Orders { Unspecified, FixedStations, KnownConflict, Limited } orders=Orders::Unspecified;
    vector<int> stations;
    int first=-1, count=0;
    int release=-1; // receiver, or the first receiver on a whole failed row
    int thermalMachine=-1; // owner of a heat load isolated by this particular placement
    int directSource=-1; // known only for a particular conflicting hand
    bool terminalMatching=false; // no matching for this particular continuous face
    vector<int> terminalBundles;
    int fieldReceiver=-1;
    vector<Alternative> alternatives;
    vector<int> boundaries;
    SiteChoices sites;
    // Stable machine ids only. Track and bank ids die on a remap.
    // This slice orders sibling proposals, it is never an infeasibility cut.
    set<int> owners;
    SiteChoices dependencies(const SiteChoices& domain)const{
        SiteChoices result;
        for(auto& [axis,last]:domain){
            auto& [kind,id,slot]=axis;
            if(owners.contains(id)||(id>=0&&(id==first||id==release||id==directSource||id==fieldReceiver||
               id==thermalMachine))||(!net.empty()&&kind.ends_with(":"+net)))
                result.emplace(axis,last);
        }
        return result;
    }
    double requiredRate=0,availableRate=0;
    // A reader on the transport path and a placeable circuit device
    // depend on different decisions, even if both report the same tile.
    enum class ControlSite { Equipment, Path } controlSite=ControlSite::Equipment;
    vector<pair<int,int>> controlSites;
    Blocked(string reason,int g=-1,string k=""):runtime_error(reason),group(g),net(k){}
    Blocked(Conflict type,string reason,int g=-1,string k=""):Blocked(move(reason),g,move(k)){conflict=type;}
};
struct PhysicalViolation : runtime_error {using runtime_error::runtime_error;};
inline void require(bool ok,string_view msg){if(!ok)throw PhysicalViolation(string(msg));}

using fcc::PipelineBox;

struct Hardware {
    struct Belt {
        string name,tunnel,loader;
        double speed,loaderSpeed;
        int span;
        string splitter;
        bool open=false;
        vector<string> distributors;
        const string& type(int kind)const{return kind?tunnel:name;}
    };
    struct Arm {
        string name;
        int reach,weight,filters;
        double watts,swings;
        int hand;
        double rotation,extension;
        bool full=false,diagonal=false,free=false,offset=false;
        vector<int> rings;
        double wire=0;
        int beltStack=1;
        int qualityLevel=0;
        int dropOffset=0; // signed displacement past the target tile centre, in 1/256 tiles
        auto cost()const{return tuple{qualityLevel,weight,watts};}
        bool accepts(int x,int y)const{
            x=abs(x);y=abs(y);
            int r=max(x,y);
            return ranges::binary_search(rings,r)&&(min(x,y)==0||(x==y?diagonal:free));
        }
        bool covers(int distance)const{return distance==reach||accepts(distance,0);}
    };
    struct Pick {
        const Arm* arm;
        int distance;
        double rate;
        int stack=0;
        int taps(double demand)const{
            return max(1,int(ceil((abs(demand)-1.e-6)/rate)));
        }
    };
    struct Pole {
        string name;
        int size,connections,weight;
        double radius,wire;
    };
    vector<Belt> belts{Belt{}};
    vector<Arm> arms;
    set<int> reaches;
    int inputGrade=0;
    struct Chest {string name; int slots=0; double wire=0;};
    vector<Chest> buffers;
    // Use catalogue keys inside the search. Only actual prototypes and
    // their installed quality belong in the blueprint and purchase list.
    map<string,pair<string,string>> variants;
    map<string,int> qualityLevels{{"normal",0}};
    int level(const string& key)const{
        auto it=variants.find(key);
        if(it==variants.end())return 0;
        auto rank=qualityLevels.find(it->second.second);
        return rank==qualityLevels.end()?INT_MAX:rank->second;
    }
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
    int hand(const Arm& a,const string& key,int overrideCount=0)const{
        return min(overrideCount?min(overrideCount,a.hand):a.hand,stackCap(key));
    }
    // Without a belt assignment only the mechanical cycle bounds the hand.
    // Never use the price or the prototype name to infer a transfer rate.
    double beltRate(const Arm& a,const string& key)const{return hand(a,key)*a.swings;}
    bool stacks(const Arm& a,const string& key)const{
        int height=layers(key);
        return a.full&&a.beltStack>=height&&hand(a,key)>=height;
    }
    bool usable(const Arm& a,const string& key,int reach,bool filtered,int height)const{
        return a.covers(reach)&&(!filtered||a.filters)&&(height>1?stacks(a,key):!a.full);
    }
    double stackLimit(const string& key,int reach,bool filtered)const{
        double speed=0;
        for(auto& a:arms)if(stacks(a,key)&&a.covers(reach)&&(!filtered||a.filters))
            speed=max(speed,layers(key)*a.swings);
        return speed;
    }
    fcc::transfer::Belt contact(const string& key,int grade,bool both,double upstream=0)const{
        return {capacity(key,grade,both)-upstream,layers(key),both};
    }
    double movingRate(const Arm& a,const string& key,int grade,bool both,int stack=0,double upstream=0,
                      double swings=0.)const{
        return contact(key,grade,both,upstream).throughput(hand(a,key,stack),swings>0?swings:a.swings);
    }
    bool adjustable=false;
    vector<Pole> poles;
    map<string,int> splitters;
    map<string,int> grades,prices;
    string marker,constant,arithmetic,decider,pump,provider,requester,hub,robot;
    double arithmeticWire=0,constantWire=0;
    struct Attractor {int size;double radius;};
    struct Thermal {double capacity,maximum,gradient,specific;int radius;};
    map<string,Attractor> attractors;
    map<string,Thermal> thermal;
    map<string,double> controlWatts;
    string pipe,buried,chest;
    int chestSide=1,chestSlots=0;
    bool fullHands=false;
    int requesterSlots=0;
    int hubSize=0,providerSlots=0;
    double hubRadius=0,hubWatts=0;
    // An external connection is rated against the selected supply pump.
    // Internal pipes and direct contacts are independent of this contract.
    double boundaryRate()const{
        return pumpPerTick>0?60*pumpPerTick:numeric_limits<double>::infinity();
    }
    double pumpWatts=0,pumpPerTick=0,controlWire=0,pumpWire=0,boxWire=0;
    map<string,double> circuitReach;
    bool twoTiles(const string& name)const{
        return !name.empty()&&(name==arithmetic||name==decider||name==pump);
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
        if(auto it=attractors.find(name);it!=attractors.end())return it->second.size;
        if(name==hub)return hubSize;
        if(name==chest)return chestSide;
        if(auto post=pole(name))return post->size;
        return name==tank.name?tank.size:1;
    }
    bool poweredPort(const string& name)const{
        return arm(name)!=nullptr||beaconSides.contains(name)||name==pump||name==decider||name==hub||attractors.contains(name);
    }
    int pipeReach=0;
    optional<PipelineBox> pipeBox,buriedBox,tankBox;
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
    int inletMarker=0;
    fcc::economy::Book construction;
    // Unit quotes guide individual A* steps. Only a whole installed bill
    // can price shared ingredients and coproducts for actual selection.
    void quoteChannels(){
        using fcc::economy::Micros;
        vector<Micros> belt(belts.size()),mouth(belts.size());
        auto price=[&](const string& name)->Micros{
            auto q=construction.evaluate({{{name,"normal",true},1}});
            return q.unknown.empty()?q.us:0;
        };
        Micros peak=0;
        for(int i=1;i<=channels.layers;++i){
            belt[i]=price(belts[i].name);
            if(belts[i].span)mouth[i]=price(belts[i].tunnel);
            peak=max({peak,belt[i],mouth[i]});
        }
        if(!peak)return;
        channels.quoted=true;
        auto scale=[&](Micros v){return v?max(1,int(llround(min(double(INT_MAX),4096.*v/peak)))):0;};
        if(!marker.empty())inletMarker=scale(price(marker));
        for(int i=channels.layers;i>0;--i){
            channels.belt[i]=scale(belt[i]);
            channels.mouth[i]=scale(mouth[i]);
            int bound=channels.belt[i];
            for(int j=i;j<=channels.layers;++j)if(channels.mouth[j])
                bound=min(bound,2*channels.mouth[j]/(channels.span[j]+1));
            channels.bound[i]=bound;
        }
    }
    Hardware(const J& data,const J& production):channels(int(data.at("belts").size())),construction(production){
        auto& nets=production.at("nets");
        // Grade order is a property of the game, independent of prototype
        // names and speed bonuses. Item and hardware measurements share it.
        for(auto& n:nets)if(n.contains("quality_options"))
            for(auto& [quality,profile]:n.at("quality_options").items())
                if(profile.contains("level"))qualityLevels.emplace(quality,profile.at("level").get<int>());
        if(production.contains("belt_stacks"))beltStacks=production.at("belt_stacks");
        auto unit=[&](const J& v){
            string name=v.at("name");
            if(v.contains("quality")){
                variants[name]={v.at("prototype"),v.at("quality")};
                if(v.contains("quality_level"))qualityLevels.emplace(v.at("quality").get<string>(),v.at("quality_level").get<int>());
            }
            int weight=v.at("weight");
            require(weight>0&&prices.emplace(name,weight).second,"invalid/duplicate device "+name);
            return name;
        };
        require(channels.layers>0,"missing belt layer");
        if(data.contains("circuit_reach"))circuitReach=data.at("circuit_reach");
        for(auto& v:data.at("belts")){
            Belt a{unit(v),v.value("tunnel",""),v.value("loader",""),v.at("speed"),v.value("loader_speed",0.),v.at("span"),
                   v.value("splitter",string{}),v.value("open_inlet",false),v.value("splitters",vector<string>{})};
            require(a.distributors.empty()?a.splitter.empty():a.splitter==a.distributors.front(),
                    "splitter outside measured belt interface");
            int i=int(belts.size());
            require(a.speed>0&&a.speed>=belts.back().speed&&(a.loader.empty()||a.loaderSpeed+1e-6>=a.speed)&&
                    (a.span>=2||(a.span==0&&a.open))&&a.span<=255,"invalid belt or tunnel "+a.name);
            grades[a.name]=i;
            if(a.span){
                require(!a.tunnel.empty()&&prices.emplace(a.tunnel,5*prices.at(a.name)).second,"invalid tunnel "+a.tunnel);
                grades[a.tunnel]=i;
            }
            if(v.contains("wire"))circuitReach[a.name]=v.at("wire");
            for(auto& name:a.distributors){
                auto [it,fresh]=splitters.emplace(name,i);
                if(fresh)require(prices.emplace(name,8*prices.at(a.name)).second,
                                 "splitter duplicates another device "+name);
                else require(abs(belts[it->second].speed-a.speed)<=1e-6&&
                              prices.at(name)==8*prices.at(a.name),"ambiguous splitter "+name);
            }
            channels.span[i]=a.span;
            channels.reach=max(channels.reach,a.span);
            belts.push_back(move(a));
        }
        inputGrade=count();
        const double input=production.value("input_speed",0.);
        if(input)while(inputGrade&&belts.at(inputGrade).speed>input+1.e-6)--inputGrade;
        require(inputGrade>0,"input rate incompatible with allowed belt kits");
        for(auto& v:data.at("arms")){
            double spin=v.at("rotation"),extend=v.at("extension");
            double travel=abs(v.at("drop").at(1).get<double>()+v.at("pickup").at(1).get<double>());
            double ticks=ceil(max(.5/spin,travel/extend)-1.e-9);
            Arm a{unit(v),v.at("reach"),v.at("weight"),v.at("filters"),v.at("watts"),
                  30./max(1.,ticks),v.at("hand"),spin,extend,v.at("full")};
            a.dropOffset=int(lround((v.at("drop").at(1).get<double>()-a.reach)*256.));
            a.beltStack=v.value("belt_stack",1);
            a.qualityLevel=level(a.name);
            a.wire=v.value("wire",0.);
            if(v.contains("vectors")){
                auto& vec=v.at("vectors");
                a.rings=vec.at("rings").get<vector<int>>();
                reaches.insert(a.rings.begin(),a.rings.end());
                a.diagonal=vec.at("diagonal");a.free=vec.at("free");a.offset=vec.at("offset");
                adjustable=true;
            }
            fullHands|=a.full;
            reaches.insert(a.reach);
            require(a.swings>0&&a.hand>0&&a.reach>0,"invalid inserter "+a.name);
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
            require(fcc::geometry::fits(a.size,a.size)&&a.radius>0&&a.wire>0&&a.connections>0,"invalid power pole "+a.name);
            poles.push_back(move(a));
        }
        require(!poles.empty()&&!arms.empty(),"missing power pole or inserter");
        if(!data.at("pipes").empty()){
            pipe=unit(data.at("pipes").at(0));
            buried=unit(data.at("buried_pipes").at(0));
            pipeBox=PipelineBox::read(data.at("pipes").at(0),pipe);
            buriedBox=PipelineBox::read(data.at("buried_pipes").at(0),buried);
            pipeCategories=data.at("pipes").at(0).value("categories",vector<string>{"default"});
            require(acceptsPipe(data.at("buried_pipes").at(0)),"pipe connection categories do not match");
            pipeReach=data.at("buried_pipes").at(0).at("span");
            require(pipeReach>=2&&pipeReach<=255,"invalid underground pipe");
        }
        if(data.contains("tanks")&&!data.at("tanks").empty()){
            auto& t=data.at("tanks").at(0);
            tankBox=PipelineBox::read(t,t.at("name"));
            require(acceptsPipe(t),"tank connection category does not match pipe");
            tank={unit(t),t.at("size").at(0),t.at("volume"),t.at("wire"),t.at("ports")};
            require(fcc::geometry::fits(tank.size,tank.size)&&tank.size%2==1&&tank.size==t.at("size").at(1)&&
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
        ranges::stable_sort(buffers,{},[&](const Chest& a){return level(a.name);});
        for(auto& v:data.at("pumps")){
            pump=unit(v);
            pumpWatts=v.at("watts");pumpWire=v.at("wire");pumpPerTick=v.at("per_tick");
            auto accepts=[&](const J& links){
                return ranges::any_of(links,[&](const J& link){return ranges::find(pipeCategories,link.get<string>())!=pipeCategories.end();});
            };
            require(accepts(v.at("inputs"))&&accepts(v.at("outputs")),"incompatible pump connection category");
        }
        if(data.contains("startup"))for(auto& v:data.at("startup")){
            auto name=unit(v);
            string kind=v.at("kind");
            if(kind=="requester"){
                requester=name;
                requesterSlots=v.at("slots");boxWire=v.value("wire",0.);
                require(requesterSlots>0,"empty priming box");
            }else if(kind=="roboport"){
                hub=name;robot=v.at("robot");
                hubSize=v.at("size").at(0);hubRadius=v.at("radius");hubWatts=v.at("watts");
                require(hubSize>0&&v.at("size")==J{hubSize,hubSize}&&hubRadius>0&&
                        hubWatts>0&&v.at("robots")>0,"invalid roboport");
                continue;
            }else if(kind=="chest"){
                provider=name;providerSlots=v.at("slots");
                require(providerSlots>0,"empty provider chest");
            }else if(kind=="lightning-attractor"){
                int side=v.at("size").at(0);
                require(fcc::geometry::fits(side,side)&&v.at("size")==J{side,side},"invalid lightning footprint");
                attractors.emplace(name,Attractor{side,v.at("radius")});
                continue;
            }else if(kind=="heat-pipe"){
                thermal.emplace(name,Thermal{v.at("capacity"),v.at("maximum"),v.at("gradient"),
                    v.at("specific_heat"),int(floor(v.value("radius",0.)))});
            }else{
                auto wire=v.value("wire",0.);
                if(kind=="constant-combinator"){
                    // An unwired item label does not imply a working clock source.
                    marker=name;
                    if(wire>0){constant=name;constantWire=wire;}
                }
                else if(kind=="arithmetic-combinator"){arithmetic=name;arithmeticWire=wire;}
                else if(kind=="decider-combinator"){decider=name;controlWire=wire;}
                else throw runtime_error("unknown control device "+name);
                circuitReach[name]=wire;
                controlWatts[name]=v.value("watts",0.);
            }
            require(v.at("size")==J{1,twoTiles(name)?2:1},"invalid auxiliary footprint");
        }
        quoteChannels();
        if(!data.at("chests").empty()){
            auto& v=data.at("chests").at(0);
            chest=providerSlots&&v.at("name")==provider?provider:unit(v);
            chestSide=v.at("size").at(0);
            chestSlots=v.at("slots");
            require(fcc::geometry::fits(chestSide,chestSide)&&v.at("size").at(1)==chestSide,"invalid provider size");
        }
        channels.padding=max({14,channels.reach+2,pipeReach+4});
    }
    int count()const{return channels.layers;}
    // Speed is physical belt travel. Stacks multiply the density of
    // this material only, including on a lane shared with another item.
    double capacity(const string& key,int grade,bool both=false)const{
        return LaneUse::capacity(belts.at(grade).speed,layers(key),both);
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
        // The catalog has already removed duplicate selections. Equal
        // copper geometry says nothing about signal reach or installed cost.
        if(poles.size()>1)for(auto& v:poles)options.push_back(v.name);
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
    // A constrained face needs the fewest physical bases that can carry
    // the cut. Compare equipment at that count, including parallel hands.
    Pick selectArm(const string& key,double flow,int reach,bool filtered,int height,
                   int grade,bool both,int slots,bool single=false)const{
        Pick best{};
        auto rank=[&](const Pick& v){
            int n=v.taps(flow);
            int tier=1;
            while(tier<grade&&movingRate(*v.arm,key,tier,both,v.stack)*n+1.e-6<abs(flow))++tier;
            return tuple{n,n>slots?-v.rate:0.,v.arm->qualityLevel,tier,v.arm->cost(),v.arm->reach!=reach,v.arm->name};
        };
        for(auto& a:arms){
            if(!usable(a,key,reach,filtered,height))continue;
            Pick candidate{&a,reach,height>1?height*a.swings:beltRate(a,key),height>1?height:0};
            if(single)candidate.rate=a.swings;
            if(grade)candidate.rate=movingRate(a,key,grade,both,candidate.stack);
            if(!best.arm||rank(candidate)<rank(best))best=candidate;
        }
        if(!best.arm&&height>1)throw Blocked(Conflict::Interface,"stack inserter reach",-1,key);
        if(!best.arm&&filtered)throw Blocked(Conflict::Interface,"no filtered inserter",-1,key);
        if(!best.arm)throw Blocked(Conflict::Interface,"no allowed inserter with reach "+to_string(reach),-1,key);
        return best;
    }
    Pick pick(const string& key,double rate,int reach=1,bool filtered=false)const{
        return selectArm(key,rate,reach,filtered,1,0,false,1);
    }
    Pick mixedPick(double rate,bool filtered)const{
        // A mixed output cannot bank on two items of the same type.
        return selectArm({},rate,1,filtered,1,0,false,1,true);
    }
    // Only deposits have to wait for a complete belt stack.
    Pick beltPick(const string& key,double flow,int reach,bool filtered,int grade=0,bool both=false,int slots=1)const{
        return selectArm(key,flow,reach,filtered,flow>0?layers(key):1,grade?grade:count(),both,slots);
    }
};
}
