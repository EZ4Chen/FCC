#pragma once
#include "search/hardware.hpp"
#include <fcc/model/geometry.hpp>
#include "routing/mixture.hpp"
#include <fcc/economy.hpp>
#include <fcc/model/beacons.hpp>
#include <fcc/model/probability.hpp>
#include <fcc/model/logistics.hpp>
#include <fcc/model/rates.hpp>
#include <fcc/model/retention.hpp>
#include <fcc/model/sharing.hpp>
#include <ranges>
#include <random>
#include <set>
#include <numeric>
#include <map>
#include <iostream>
#include <iomanip>
#include <optional>
#include <future>
#include <atomic>
#include <thread>
#include <sstream>
#include <unordered_set>
#include <chrono>
#include <cstdio>

namespace physical {
using namespace std;
constexpr double eps = 1e-6;
// Centers are represented in half tiles. Both ends must reach each other.
inline bool circuitFits(int squared,double a,double b){
    double span=2*min(a,b);
    return span>0&&squared<=span*span+eps;
}
constexpr int inletGap=2;
constexpr int gridLimit=fcc::geometry::gridCells;
struct Point {
    int x=0, y=0;
    auto operator<=>(const Point&) const = default;
    Point operator+(Point p) const {return {x+p.x,y+p.y};}
    Point operator-(Point p) const {return {x-p.x,y-p.y};}
    Point operator*(int k) const {return {x*k,y*k};}
};
constexpr Point delta[]={{0,-1},{1,0},{0,1},{-1,0}};
inline Blocked controlObstruction(string message,string key,initializer_list<Point> sites,
                                  Blocked::ControlSite dependency=Blocked::ControlSite::Equipment){
    Blocked e(Conflict::Controls,move(message),-1,move(key));
    e.controlSite=dependency;
    for(auto q:sites)e.controlSites.emplace_back(q.x,q.y);
    return e;
}
// Index by the direction of travel into the site. Lane numbers increase
// from left to right on a horizontal edge and from top to bottom otherwise.
constexpr array<string_view,4> edgeName={"bottom","left","top","right"};
inline int laneAt(Point q,int dir){return (dir%2!=0)?q.y:q.x;}
inline int edgeDistance(Point q,int d,int w,int h){
    return array{h-1-q.y,q.x,q.y,w-1-q.x}.at(d);
}
inline Point rotateBy(Point p,int turns){
    for(int k=0;k<turns;k++)p={-p.y,p.x};
    return p;
}
inline Point corner(Point size,int turns){
    Point r=rotateBy(size-Point{1,1},turns);
    return {min(0,r.x),min(0,r.y)};
}
inline Point fluidFace(int slot,int turns,int size){
    int k=slot%size;
    Point faces[4]={{k,-1},{k,size},{-1,k},{size,k}};
    return rotateBy(faces[slot/size],turns)-corner({size,size},turns);
}
inline int distance(Point a,Point b){return abs(a.x-b.x)+abs(a.y-b.y);}
inline void to_json(J& j,const Point& p){j=J::array({p.x,p.y});}
struct Pin { string key; double amount; bool fluid; int slot; };
struct Socket {
    int slot;
    string key;
    int box;
    bool accepts,emits,pipe;
    vector<string> categories;
    optional<PipelineBox> pipeline;
    bool fits(const Socket& other)const{
        return ranges::any_of(categories,[&](auto& k){return ranges::find(other.categories,k)!=other.categories.end();});
    }
    int towardMachine(int size,int turn)const{
        return (array{2,0,1,3}[slot/size]+turn)%4;
    }
};
inline J upgradeRequests(const J& machine){
    J requests=J::array();int index=0;
    for(auto& u:machine.at("upgrades")){
        J slots=J::array();
        for(int j=0;j<u.at("count").get<int>();j++)
            slots.push_back({{"inventory",machine.at("inventory")},{"stack",index++}});
        requests.push_back({{"id",{{"name",u.at("name")},{"quality",u.at("quality")}}},
                            {"items",{{"in_inventory",slots}}}});
    }
    return requests;
}
struct Beacon {
    string name,quality;
    int side,radius;
    double watts;
    J requests;
    bool operator==(const Beacon&)const=default;
};
struct Module {
    int beacon=-1,beaconCount=0;
    string key,name,recipe,fuel,quality,recipeQuality;
    int count,size,first;
    Point dimensions{};
    double wire=0;
    bool finished=false,thermal=false,launch=false,landing=false;
    optional<Point> ejection;
    optional<Point> heatSocket;
    double workingTemperature=0;
    Point extent(int turn)const{return turn%2?Point{dimensions.y,dimensions.x}:dimensions;}
    bool squareRow()const{return dimensions.x==dimensions.y&&size>1;}
    Point face(int slot,int turn)const{
        int k=slot%size;
        Point faces[4]={{k,-1},{k,dimensions.y},{-1,k},{dimensions.x,k}};
        return rotateBy(faces[slot/size],turn)-corner(dimensions,turn);
    }
    double crafts,cap,bonus,watts;
    struct Reading {double cap,watts;bool operator==(const Reading&)const=default;};
    map<int,Reading> measured;
    using Field=vector<int>;
    map<Field,Reading> exposure;
    optional<Reading> effect(const Field& field)const{
        if(field.empty())return beacon<0?optional<Reading>{{cap,watts}}:nullopt;
        if(field.front()==beacon&&field.back()==beacon){
            int n=int(field.size());
            if(n==beaconCount||measured.contains(n))return atCoverage(n);
        }else if(beacon<0||ranges::find(field,beacon)!=field.end()){
            auto it=exposure.find(field);
            if(it!=exposure.end())return it->second;
        }
        return nullopt;
    }
    Reading atCoverage(int hits)const{
        return hits<0||hits==beaconCount?Reading{cap,watts}:measured.at(hits);
    }
    vector<Pin> pins;
    vector<Socket> ports,sockets;
    vector<vector<int>> candidates;
    vector<int> slots()const{
        vector<int> result;
        for(auto& pin:pins)if(pin.fluid)result.push_back(pin.slot);
        return result;
    }
    // Fluid pins precede solid pins. Solve all of them together. A change
    // at one pin may need to displace another, even on a different face.
    vector<int> match(vector<int> preferred={},int fixed=-1)const{
        vector<int> order(candidates.size());
        iota(order.begin(),order.end(),0);
        ranges::stable_sort(order,{},[&](int i){return i==fixed?size_t(0):candidates[i].size();});
        vector<int> result(order.size(),-1);
        map<int,int> boxes;
        auto assign=[&](auto&& self,size_t at)->bool{
            if(at==order.size())return true;
            int i=order[at];
            auto options=candidates[i];
            if(!preferred.empty()){
                auto first=ranges::find_if(options,[&](int j){return ports[j].slot==preferred[i];});
                if(first==options.end())return false;
                rotate(options.begin(),first,first+1);
                if(i==fixed)options.resize(1);
            }
            for(int j:options){
                auto& port=ports[j];
                if(ranges::find(result,port.slot)!=result.end())continue;
                auto [it,added]=boxes.emplace(port.box,i);
                if(!added&&pins[it->second].key!=pins[i].key)continue;
                result[i]=port.slot;
                if(self(self,at+1))return true;
                result[i]=-1;
                if(added)boxes.erase(it);
            }
            return false;
        };
        if(!assign(assign,0))result.clear();
        return result;
    }
    void bind(const vector<int>& selected){
        map<int,string> boxes;
        for(size_t i=0;i<selected.size();++i){
            pins[i].slot=selected[i];
            auto it=ranges::find(ports,selected[i],&Socket::slot);
            require(it!=ports.end(),"unknown fluid socket");
            boxes[it->box]=pins[i].key;
        }
        // Keep every connection on each bound box, including through ports.
        sockets.clear();
        for(auto port:ports){
            if(boxes.contains(port.box))port.key=boxes.at(port.box);
            if(!port.key.empty())sockets.push_back(move(port));
        }
    }
    const Socket& socket(int slot)const{
        auto it=ranges::find(sockets,slot,&Socket::slot);
        require(it!=sockets.end(),"missing fluid socket");
        return *it;
    }
    bool single=false,electric=false;
    bool laboratory=false,maturation=false;
    map<string,J> freshness;
    map<string,double> peakBatch;
    map<string,double> draw; // local catalyst withdrawals per craft
    map<string,int> charge;
    set<string> sharedCharge,filtered,stochastic;
    map<string,int> grades;
    map<string,map<string,double>> rolls;
    J requests=J::array();
};
enum class Guidance { Off, CPU, CUDA };
struct Reserve {
    string fluid;
    int minimum;
    vector<int> consumers;
    int release=0;
};
// Endpoints are in the coordinate frame of the arm base, never the
// machine. A lane bias is one representable step of 51/256 of a tile.
struct Stroke {
    Point from{},to{},bias{};
    static constexpr int offset=51;
    static constexpr double step=offset/256.;
    bool active()const{return from!=Point{};}
    bool operator==(const Stroke&) const = default;
    Stroke rotate(int n)const{return {rotateBy(from,n),rotateBy(to,n),rotateBy(bias,n)};}
    bool legal(const Hardware::Arm& a,int direction)const{
        if(!active())return to==Point{}&&bias==Point{};
        return from!=to&&a.accepts(from.x,from.y)&&a.accepts(to.x,to.y)&&
               abs(bias.x)+abs(bias.y)<=1&&
               (a.offset||(bias==delta[direction]*-1&&to==bias*max(abs(to.x),abs(to.y))));
    }
    Point displacement(const Hardware::Arm& a,int dir)const{
        return active()?bias*offset:delta[dir]*(-a.dropOffset);
    }
    // Compare the physical action, including the prototype's signed drop
    // offset. Only an exactly representable action may be re-encoded.
    optional<Stroke> on(const Hardware::Arm& old,const Hardware::Arm& replacement,int dir)const{
        Point a=active()?from:delta[dir]*old.reach;
        Point b=active()?to:a*-1;
        Point d=displacement(old,dir);
        if(a==delta[dir]*replacement.reach&&b==a*-1&&d==Stroke{}.displacement(replacement,dir))
            return Stroke{};
        Stroke explicitMove{a,b,{d.x/offset,d.y/offset}};
        if(explicitMove.bias*offset!=d||!explicitMove.legal(replacement,dir))return nullopt;
        return explicitMove;
    }
    double swings(const Hardware::Arm& a)const{
        if(!active())return a.swings;
        double x=to.x+bias.x*step,y=to.y+bias.y*step;
        double turn=atan2(abs(from.x*y-from.y*x),from.x*x+from.y*y);
        double travel=abs(hypot(x,y)-hypot(double(from.x),double(from.y)));
        // The prototype may have paid for a longer extension. An explicit
        // motion always pays for its own travel and angular displacement.
        double ticks=max({1.,ceil(turn/(2*acos(-1.)*a.rotation)-eps),ceil(travel/a.extension-eps)});
        return 30./ticks;
    }
    double rate(const Hardware::Arm& a,int stack=0)const{
        int hand=stack?stack:a.hand;
        return hand*swings(a);
    }
};
// Enumerate only unlocked actions, once per solve. Both straight prototype
// actions and adjustable vectors participate in the same capacity test.
struct DirectMoves {
    struct Move {
        const Hardware::Arm* arm;
        Point from,to;
        int dir;
        Stroke stroke;
        double rate;
    };
    vector<Move> options;
    Point span{};
    double upper=0;
    // A cut bound, independent of the eventual relative translation.
    // The best unlocked stroke need not carry a full hand of this item.
    double peak(int stack,bool selective)const{
        double result=0;
        for(auto& m:options)if(!selective||m.arm->filters)
            result=max(result,m.rate*min(stack,m.arm->hand)/m.arm->hand);
        return result;
    }
    explicit DirectMoves(const Hardware& hw){
        for(auto& a:hw.arms)if(!a.full){
            auto add=[&](int d,Stroke stroke){
                if(!stroke.legal(a,d))return;
                Point origin=delta[d]*a.reach;
                double rate=stroke.rate(a);
                options.push_back({&a,stroke.active()?stroke.from:origin,stroke.active()?stroke.to:origin*-1,d,stroke,rate});
                auto shift=options.back().to-options.back().from;
                span.x=max(span.x,abs(shift.x));span.y=max(span.y,abs(shift.y));
                upper=max(upper,rate);
            };
            for(int i=0;i<4;++i)add(i,{});
            if(a.rings.empty())continue;
            vector<Point> targets;
            for(int r:a.rings)for(int i=0;i<4;++i){
                Point end=delta[i]*r,side=delta[(i+1)%4];
                targets.push_back(end);
                if(a.diagonal)targets.push_back(end+side*r);
                if(a.free)for(int k=1;k<r;++k){
                    targets.push_back(end+side*k);
                    targets.push_back(end-side*k);
                }
            }
            ranges::sort(targets,{},[](Point q){return pair{q.y,q.x};});
            for(Point from:targets)for(Point to:targets)if(from!=to){
                int dir=abs(to.x)>abs(to.y)?(to.x>0?3:1):(to.y>0?0:2);
                if(a.offset){
                    add(dir,{from,to,{}});
                    for(auto bias:delta)add(dir,{from,to,bias});
                }else add(dir,{from,to,delta[dir]*-1});
            }
        }
    }
};
// An interface outside FCC's placement model is not a failed route.
struct UnsupportedPorts : Blocked {
    string module;
    explicit UnsupportedPorts(const string& id,const string& fluid={}):
        Blocked(fluid.empty()?"unsupported solid faces":"unmapped fluid port",-1,fluid),module(id){}
};
struct Problem {
    const Hardware& hw;
    Hardware::Chest buffer;
    string starterBox()const{return requester?hw.requester:buffer.name;}
    int maxArea=gridLimit;
    DirectMoves moves;
    fcc::production::Graph production;
    Guidance guidance=Guidance::Off;
    bool compareGuides=false;
    vector<Module> modules;
    vector<Beacon> beacons;
    bool optimizeBeacons;
    fcc::economy::Bill machinePurchases;
    vector<Reserve> reserves;
    retention::Loops loops;
    retention::Rules retention,localFuel;
    fcc::sharing::Destinations destinations;
    fcc::sharing::Feeds feeds;
    bool competingItems=false;
    set<int> deliveryLimits;
    map<string,double> primingFluids;
    bool requester=false;
    vector<int> owner;
    map<string,double> boundary;
    struct Life {
        double seconds;
        string result;
        optional<double> entry;
        double limit;
        double supply;
        J hatch;
    };
    map<string,Life> perish;
    bool stochastic=false;
    set<string> limitedInputs;
    set<string> tightInputs;
    // Boundary balance includes both requested and incidental production.
    // Only the latter bypasses storage when a corner has been selected.
    map<string,double> surplus;
    bool sortQualities=false;
    bool separate(const Module& m)const{return sortQualities&&!m.rolls.empty();}
    map<string,string> itemGrades;
    string itemQuality(const string& key)const{
        auto it=itemGrades.find(key);
        return it==itemGrades.end()?"normal":it->second;
    }
    map<string,string> fluidNames;
    map<string,double> fluidTemperatures;
    const string& prototype(const string& key)const{
        auto it=fluidNames.find(key);
        return it==fluidNames.end()?key:it->second;
    }
    bool topSurplus=false;
    int limit, maxTier;
    bool lightning,inventory,quota,centralized;
    struct HeatSupply {
        double process=0,heating=0,capacity=0,maximum=0,gradient=0;
        int radius=0;
        map<string,double> loads;
    };
    optional<HeatSupply> heat;
    string signalMode;
    struct Entry {int dir;bool through;};
    map<string,Entry> entries;
    int repeatAxis=-1;
    // Keep each copy's separate supplies and finished products accessible.
    int productDir()const{return repeatAxis==1?2:1;}
    int outDir(const string& key)const{
        if(repeatAxis==1&&surplus.contains(key))return topSurplus?0:2;
        return productDir();
    }
    double outgoing(const string& key)const{
        if(!inventory)return max(0.,-boundary.at(key));
        auto it=surplus.find(key);
        return it==surplus.end()?0.:it->second;
    }
    double storage(const string& key)const{return max(0.,-boundary.at(key)-outgoing(key));}
    Entry entry(const string& key)const{
        auto it=entries.find(key);
        return it==entries.end()?Entry{productDir(),false}:it->second;
    }
    double fixtureRating=0;
    Problem(const J& ir,const Hardware& profile,const string& boxKey={}):
        hw(profile),moves(profile),production(ir),loops(retention::circulation(production)),
        retention(retention::derive(ir,loops)),feeds(fcc::sharing::feeds(ir,retention,destinations)){
        if(!hw.buffers.empty()){
            auto selected=boxKey.empty()?hw.buffers.begin():ranges::find(hw.buffers,boxKey,&Hardware::Chest::name);
            require(selected!=hw.buffers.end(),"unavailable transfer chest");
            buffer=*selected;
        }else require(boxKey.empty(),"unexpected transfer chest");
        if(ir.contains("optimization"))maxArea=ir.at("optimization").value("max_area",maxArea);
        optimizeBeacons=fcc::beacons::optimize(ir);
        bool joint=optimizeBeacons&&!ir.value("fixed_machines",true);
        auto inletLayout=ir.value("input_layout",string("distributed"));
        require(inletLayout=="distributed"||inletLayout=="centralized","invalid input layout");
        centralized=inletLayout=="centralized";
        lightning=hw.lightningRange>0;
        if(ir.contains("heat")){
            auto& h=heat.emplace();
            h.process=ir.at("heat").at("process");h.heating=ir.at("heat").at("heating");
            h.capacity=hw.heatCapacity;h.maximum=hw.heatMaximum;h.gradient=hw.heatGradient;
            if(h.heating>0){
                h.radius=hw.heatingRadius;
                h.loads=ir.at("hardware").at("heat").at("loads").get<map<string,double>>();
            }
        }
        inventory=ir.at("delivery")=="chest";
        sortQualities=ir.value("sort_qualities",false);
        quota=ir.value("regulation","off")=="quota";
        signalMode=ir.value("signals","auto");
        require(!quota||!inventory,"delivery pacing requires external outlets");
        limit=ir.at("limit");
        maxTier=hw.inputGrade;
        require(!inventory||!hw.chest.empty(),"missing inventory device");
        auto corner=ir.value("surplus_output",string{});
        topSurplus=corner=="top-right";
        require(corner.empty()||topSurplus||corner=="bottom-right","invalid surplus corner");
        for(auto& [k,n]:ir.at("nets").items()){
            require(n.at("kind")!="fluid"||hw.pipeReach>0,"missing fluid devices");
            if(n.at("kind")!="fluid"&&feeds.contains(k)&&!retention.contains(k))competingItems=true;
            if(n.contains("quality"))itemGrades.emplace(k,n.at("quality").get<string>());
            if(n.contains("prototype"))fluidNames.emplace(k,n.at("prototype").get<string>());
            if(n.contains("temperature"))fluidTemperatures.emplace(k,n.at("temperature").get<double>());
            boundary[k]=n.at("supply").get<double>()-n.at("demand").get<double>();
            if(n.contains("spoil")){
                auto& life=n.at("spoil");
                Life info{life.at("ticks").get<double>()/60.,life.value("result",""),nullopt,
                          ir.value("input_limits",J::object()).value(k,numeric_limits<double>::infinity()),n.at("supply"),
                          life.value("hatch",J{})};
                if(ir.contains("freshness")&&ir.at("freshness").contains(k))info.entry=ir.at("freshness").at(k).get<double>();
                perish.emplace(k,move(info));
            }
            if(ir.contains("input_limits")&&ir.at("input_limits").contains(k)){
                limitedInputs.insert(k);
                if(ir.at("input_limits").at(k).get<double>()<=boundary[k]+eps)tightInputs.insert(k);
            }
            if(!corner.empty()&&n.contains("surplus")){
                double q=n.at("surplus");
                require(q>0&&q<=-boundary[k],"invalid surplus quantity "+k);
                surplus.emplace(k,q);
            }
        }
        require(corner.empty()||!surplus.empty(),"no surplus outlets");
        if(ir.contains("input_rules")){
            auto& rules=ir.at("input_rules");
            require(rules.is_object(),"invalid input rules");
            for(auto& [k,v]:rules.items()){
                require(boundary.contains(k)&&boundary.at(k)>0&&v.is_object(),"expected external input");
                auto name=v.at("edge").get<string>();
                auto it=ranges::find(edgeName,name);
                require(it!=edgeName.end()&&v.size()==1u+v.contains("through"),"invalid input edge");
                int dir=int(it-edgeName.begin());
                bool through=v.value("through",false);
                if(through){
                    require(ir.at("nets").at(k).at("kind")=="item","through supply needs a belt");
                    require(repeatAxis<0||repeatAxis==dir%2,"inconsistent repetition axes");
                    repeatAxis=dir%2;
                }
                entries.emplace(k,Entry{dir,through});
            }
            for(auto& [_,rule]:entries)
                require(rule.through||rule.dir%2!=repeatAxis,"ordinary supply blocked by adjacent copy");
        }
        for(auto& v:ir.at("modules")){
            const auto& step=production.steps.at(modules.size());
            Module m{};
            m.bonus=v.at("bonus");
            m.key=step.id;m.name=v.at("machine");m.recipe=v.at("recipe");
            m.quality=v.value("quality","normal");
            m.recipeQuality=v.value("recipe_quality","normal");
            m.count=step.count;m.first=step.first;
            m.dimensions={v.at("size").at(0),v.at("size").at(1)};
            m.size=max(m.dimensions.x,m.dimensions.y);
            auto kind=v.value("machine_type","assembling-machine");
            m.wire=v.value("circuit_reach",hw.circuitReach.contains(m.name)?hw.circuitReach.at(m.name):0.);
            m.finished=v.value("recipe_finished",false);
            m.thermal=kind=="boiler"||kind=="generator";
            if(v.contains("heat")){
                auto& socket=v.at("heat");
                m.heatSocket=Point{socket.at("x"),socket.at("y")}+delta[socket.at("direction").get<int>()/4];
                m.workingTemperature=socket.at("minimum");
            }
            m.maturation=kind=="container";
            m.launch=v.contains("silo")&&v.at("silo").contains("payload");
            m.landing=kind=="cargo-landing-pad";
            if(v.contains("ejection"))m.ejection=Point{v.at("ejection")[0],v.at("ejection")[1]};
            if(m.maturation||m.ejection||kind=="rocket-silo"||m.landing)m.single=true;
            m.crafts=step.crafts;m.cap=v.at("speed").get<double>()/v.at("cycle").get<double>();
            require(m.count>0&&m.count<=4096-int(owner.size()),"machine budget exceeded");
            require(fcc::geometry::fits(m.dimensions.x,m.dimensions.y),
                    "unsupported footprint "+m.name+" "+m.key);
            require(!v.contains("loads")&&!v.contains("locked_loads"),"unsupported load lock "+m.key);
            m.electric=v.value("electric",!v.contains("fuel")&&!m.heatSocket&&!m.landing&&!m.maturation);
            // The FB test supply is sized by the sum of installed nameplate
            // ratings. This reserve is independent of electrical coverage and
            // actual consumption. Burner fuel is accounted as a material port.
            m.watts=v.at("watts");
            fixtureRating+=m.watts*m.count;
            m.requests=upgradeRequests(v);
            if(joint){
                machinePurchases[{m.name,m.quality,true}]+=m.count;
                for(int i=0;i<m.count;++i)fcc::economy::addModules(machinePurchases,m.requests);
            }
            if(v.contains("beacon")){
                auto& b=v.at("beacon");
                Beacon spec{b.at("name"),b.at("quality"),b.at("size").at(0),b.at("radius"),b.at("watts"),upgradeRequests(b)};
                m.beaconCount=b.at("count");
                if(b.contains("profile"))for(auto& r:b.at("profile")){
                    double cap=r.at("speed").get<double>()/v.at("cycle").get<double>(),watts=r.at("watts");
                    int hits=r.at("count");
                    require(hits>=0&&hits<=256&&cap>0&&watts>=0&&m.electric&&!v.contains("fuel")&&
                            m.measured.emplace(hits,Module::Reading{cap,watts}).second,"invalid effect profile");
                }
                require(m.beaconCount>0&&m.beaconCount<=256&&spec.side>=1&&spec.side<=32&&spec.radius>=1&&spec.radius<=64,
                        "invalid beacon footprint or effect count");
                auto it=ranges::find(beacons,spec);
                m.beacon=int(it-beacons.begin());
                if(it==beacons.end())beacons.push_back(move(spec));
            }
            vector<Pin> inputs,outputs;
            m.laboratory=v.value("machine_type","")=="lab";
            const auto& ports=v.at("ports");
            if(v.contains("fuel")){
                const auto& fuel=v.at("fuel");
                m.fuel=fuel.at("net");
                // Even a single residue outlet may also be able to pick up
                // unburnt fuel. Treat the two inventories as distinct sources.
                if(fuel.contains("burnt_result"))m.filtered.insert(fuel.at("burnt_result").get<string>());
            }
            auto socket=[&](const J& f){
                if(f.at("direction")!=0||f.value("connection_type","normal")!="normal")return -1;
                int x=int(floor(f.at("x").get<double>())), y=int(floor(f.at("y").get<double>()));
                int z=m.size;
                if(x>=0&&x<m.dimensions.x&&(y==-1||y==m.dimensions.y))return y<0?x:z+x;
                if(y>=0&&y<m.dimensions.y&&(x==-1||x==m.dimensions.x))return (x<0?2:3)*z+y;
                return -1;
            };
            vector<const J*> definitions;
            map<int,string> filters;
            if(fcc::needsFluidSockets(ir.at("nets"),ports,v))for(auto& f:v.at("fluid_ports")){
                auto pipeline=PipelineBox::socket(f,m.name);
                int slot=socket(f);
                if(slot<0)continue;
                int box=f.at("index");
                const auto& flow=f.at("flow_direction");
                auto filter=f.value("filter",string{});
                if(!filter.empty())require(filters.emplace(box,filter).first->second==filter,"inconsistent fluid filter");
                definitions.push_back(&f);
                m.ports.push_back({slot,filter,box,flow!="output",flow!="input",hw.acceptsPipe(f),
                                   f.value("categories",vector<string>{"default"}),pipeline});
            }
            for(int id:step.ports){
                const auto& end=production.ports[id];
                const auto& p=production.definition(ir,end);
                const auto& material=production.materials[end.material];
                const string& k=material.key;
                bool out=end.source();
                if(p.contains("qualities")){
                    if(sortQualities)stochastic=true;
                    m.grades.emplace(k,int(p.at("qualities").size()));
                    m.rolls[k]=p.at("qualities").get<map<string,double>>();
                }
                if(out&&(p.contains("probability")||p.value("variable_amount",false))){
                    m.stochastic.insert(k);stochastic=true;
                }
                double qty=out?end.batch:-end.batch;
                if(perish.contains(k)){
                    m.filtered.insert(k);
                    if(out){
                        m.freshness[k]=p.value("freshness",J::object());
                        m.peakBatch[k]=fcc::probability::peakBatch(p,m.bonus);
                    }
                    else if(m.laboratory&&boundary.at(k)>0){
                        double extra=qty*(1/perish.at(k).entry.value_or(1.)-1);
                        qty+=extra;boundary.at(k)-=extra*m.crafts;
                    }
                }
                if(material.fluid){
                    auto& options=m.candidates.emplace_back();
                    double temp=ir.at("nets").at(k).value("temperature",25.);
                    for(int j=0;j<int(m.ports.size());++j){
                        auto& f=*definitions[j];
                        auto& port=m.ports[j];
                        string role=f.value("role","input-output");
                        if((filters.contains(port.box)&&filters.at(port.box)!=prototype(k))||
                           temp<f.value("minimum_temperature",-1e100)-eps||temp>f.value("maximum_temperature",1e100)+eps||
                           !(out?port.emits:port.accepts)||
                           (role!="input-output"&&role!=(out?"output":"input")))continue;
                        options.push_back(j);
                    }
                    if(options.empty())throw UnsupportedPorts(m.key,k);
                    stable_partition(options.begin(),options.end(),[&](int j){return m.ports[j].pipe;});
                    m.pins.push_back({k,qty,true,-1});
                    m.single=true;
                }else{
                    auto& side=out?outputs:inputs;
                    auto same=ranges::find(side,k,&Pin::key);
                    if(same==side.end())side.push_back({k,qty,false,0});
                    else same->amount+=qty; // fuel and ingredients can share a pickup
                }
            }
            auto selected=m.match();
            if(selected.size()!=m.candidates.size())throw UnsupportedPorts(m.key,m.pins.back().key);
            m.bind(selected);
            // Send the net surplus downstream. Keep the gross withdrawal as
            // an explicit ordered tap, so both the arm and the cut are sized.
            for(auto& pin:outputs){
                auto back=ranges::find(inputs,pin.key,&Pin::key);
                if(back==inputs.end())continue;
                require(pin.amount+back->amount>=-eps||retention.contains(pin.key),"missing makeup circuit "+pin.key);
                m.draw[pin.key]=-back->amount;
                pin.amount=abs(pin.amount+back->amount)<=eps?0.:pin.amount+back->amount;
                inputs.erase(back);
                m.single=true;
            }
            if(outputs.size()>1)m.single=true;
            bool perishable=ranges::any_of(inputs,[&](auto& pin){return perish.contains(pin.key);})||!m.freshness.empty();
            for(const auto& pin:outputs)
                if(perishable||outputs.size()>1||inventory||m.draw.contains(pin.key)||m.ejection)m.filtered.insert(pin.key);
            int exports=int(ranges::count_if(outputs,[](auto& pin){return pin.amount>0;}));
            bool collectable=exports>1&&inputs.size()<=2&&!perishable&&!inventory&&m.draw.empty()&&
                !hw.splitters.empty()&&m.beacon<0&&m.charge.empty()&&
                ranges::none_of(outputs,[&](auto& pin){return pin.fluid||hw.layers(pin.key)>1;});
            if(!m.ejection&&!collectable&&inputs.size()+outputs.size()>size_t(2*(m.dimensions.x+m.dimensions.y))&&
               !hw.adjustable&&outputs.size()>1)throw UnsupportedPorts(m.key);
            stable_sort(inputs.begin(),inputs.end(),[](auto& a,auto& b){return a.amount<b.amount;});
            if(inputs.size()>=4)m.single=true;
            if(inputs.size()+outputs.size()>2&&hw.limit(2)==0)m.single=true;
            for(int i=0;i<int(inputs.size());++i){inputs[i].slot=i;m.pins.push_back(inputs[i]);}
            for(auto pin:outputs){pin.slot=4;m.pins.push_back(pin);}
            owner.insert(owner.end(),m.count,int(modules.size()));modules.push_back(move(m));
        }
        if(optimizeBeacons){
            map<string,int> sources;
            for(auto& m:modules)if(m.beacon>=0)sources.emplace(m.key,m.beacon);
            for(size_t i=0;i<modules.size();++i){
                auto& v=ir.at("modules").at(i);
                if(!v.contains("exposure"))continue;
                for(auto& sample:v.at("exposure")){
                    Module::Field field;
                    for(auto& [key,n]:sample.at("sources").items()){
                        int k=n.get<int>();
                        require(k>0&&k<=256&&field.size()+k<=256,"invalid beacon mix");
                        field.insert(field.end(),k,sources.at(key));
                    }
                    ranges::sort(field);
                    Module::Reading value{sample.at("speed").get<double>()/v.at("cycle").get<double>(),sample.at("watts")};
                    require(value.cap>0&&value.watts>=0&&modules[i].exposure.emplace(move(field),value).second,"invalid field reading");
                }
            }
        }
        if(ir.contains("startup")){
            requester=ir.value("startup_mode","manual")=="request";
            for(auto& v:ir.at("startup")){
                string key=v.at("material");
                require(boundary.at(key)<=eps,"startup cannot replace a continuous input");
                if(v.at("kind")=="fluid"){
                    require(hw.pumpWatts>0&&hw.tank.size>0&&hw.tank.volume>0&&
                            primingFluids.emplace(key,v.at("temperature").get<double>()).second,"invalid priming inlet");
                }else{
                    // Only solid charges name particular machine instances.
                    // A fluid charge binds to the network after sizing.
                    require(ir.at("fixed_machines")==true,"solid startup needs fixed production");
                    auto it=ranges::find(modules,v.at("line").get<string>(),&Module::key);
                    require(it!=modules.end()&&it->count==v.at("machines")&&
                            (requester?hw.requesterSlots:buffer.slots)>0,"invalid priming chest");
                    int count=v.at("count");
                    if(hw.slotSizes.contains(key)&&count>int64_t(requester?hw.requesterSlots:buffer.slots)*hw.slotSizes.at(key))
                        throw Blocked(Conflict::Capacity,"storage bank capacity",-1,key);
                    require(count>=1&&it->charge.emplace(key,count).second&&
                        (it->draw.contains(key)||ranges::any_of(it->pins,[&](auto& pin){
                            return pin.key==key&&pin.amount<0&&!pin.fluid;
                        })),"invalid priming material");
                    if(v.value("shared",false)){
                        require(it->draw.contains(key)&&ranges::any_of(it->pins,[&](const Pin& pin){
                            return pin.key==key&&pin.amount>eps;
                        }),"shared startup needs a positive solid return");
                        it->sharedCharge.insert(key);
                    }
                    it->single=true;
                }
            }
        }
        if(ir.contains("reserves")){
            require(ir.at("fixed_machines")&&!hw.tank.name.empty()&&ir.at("reserves").is_array()&&!ir.at("reserves").empty(),
                    "fluid reserves require fixed machines and a reading tank");
            set<string> keys;
            for(auto& r:ir.at("reserves")){
                set<int> bound;
                require(r.at("minimum").is_number_integer()&&r.at("consumers").is_array(),"invalid reserve rule");
                Reserve rule{r.at("fluid"),r.at("minimum"),{}};
                require(keys.insert(rule.fluid).second&&rule.minimum>0&&rule.minimum<hw.tank.volume,
                        "duplicate fluid or invalid reserve threshold");
                for(auto& id:r.at("consumers")){
                    auto m=ranges::find(modules,id.get<string>(),&Module::key);
                    require(m!=modules.end()&&hw.circuitReach.contains(m->name)&&
                            ranges::any_of(m->pins,[&](auto& pin){
                                return pin.fluid&&pin.key==rule.fluid&&pin.amount<0;
                            }),"invalid controlled consumer");
                    for(int i=m->first;i<m->first+m->count;i++){
                        require(bound.insert(i).second,"duplicate consumer in reserve");
                        rule.consumers.push_back(i);
                    }
                }
                require(!rule.consumers.empty(),"missing reserve consumers");
                reserves.push_back(move(rule));
            }
        }
        if(quota)for(auto& m:modules)if(ranges::any_of(m.pins,[&](auto& pin){
            return pin.amount>0&&boundary.at(pin.key)<0;
        }))for(int i=m.first;i<m.first+m.count;++i)deliveryLimits.insert(i);
        // An isolated self-fuelling machine can reserve its own fuel on a
        // short return belt. Only the fuel crosses that belt. Sending the
        // entire saleable output through the same station would impose an
        // artificial throughput limit and delay perishable deliveries.
        for(auto& m:modules)if(m.count==1&&m.draw.contains(m.fuel)&&retention.contains(m.fuel)){
            auto& r=retention.at(m.fuel);
            if(signalMode!="none"&&m.size>=2&&r.returned&&!r.deficit&&r.exported&&!r.fill&&
               !r.fresh&&!r.local&&r.minimum>0&&r.minimum<=4&&!m.stochastic.contains(m.fuel)&&
               loops.at(m.fuel).producers.size()==1&&loops.at(m.fuel).withdrawals.size()==1&&
               r.feed<=hw.capacity(m.fuel,1)+eps&&(!inventory||hw.chestSide==1)&&!hw.circuitReach.empty())
                localFuel.insert(retention.extract(m.fuel));
        }
        for(auto& [key,rule]:retention)if(rule.fluid){
            require(hw.pumpPerTick>0&&hw.tank.size>0&&hw.pumpWire>=1,"missing metered outlet hardware");
            auto r=ranges::find(reserves,key,&Reserve::fluid);
            if(r==reserves.end()){
                reserves.push_back({key,0,{}});
                r=prev(reserves.end());
            }
            // Account for the sensor/actuator delay even at rated pump
            // throughput, with consumer-side restrictions taking precedence.
            // The priming pump can deliver the threshold-crossing stroke
            // and three more strokes while its decider latches. None of
            // this one-time charge may be admitted as production.
            int strokes=primingFluids.contains(key)?4:2;
            r->release=max(rule.minimum,r->minimum)+int(ceil(strokes*hw.pumpPerTick));
            require(r->release<hw.tank.volume&&outgoing(key)<=60*hw.pumpPerTick+eps,"outlet reserve or pump capacity");
        }
    }
    int primingCutoff(const string& key)const{
        int level=retention::cutoff(key,loops.at(key),hw.tank.volume,hw.pumpPerTick,retention);
        for(auto& r:reserves)if(r.fluid==key&&r.minimum>0)
            level=min(level,r.minimum);
        const auto& loop=loops.at(key);
        require(level>=loop.working+loop.lot,"insufficient liquid reserve "+key);
        return level;
    }
    const Module& module(int i)const{return modules.at(owner.at(i));}
    // A direct transfer cancels equal flow on two internal pins. A net
    // export stays on the residual network. Imports have their own inlet
    // assignment, and a controlled inventory must see its gross flow.
    bool directMaterial(const string& key)const{
        return boundary.at(key)<=0&&!retention.contains(key)&&!localFuel.contains(key);
    }
    // A downstream fork can keep a claim in feeds even when there is
    // only one physical receiver. Count the gross input ports after the
    // machine counts have been resolved, before selecting any contacts.
    bool contestedSupply(const string& key)const{
        if(boundary.at(key)<0)return true;
        if(!feeds.contains(key))return false;
        const auto& sinks=production.material(key).sinks;
        if(sinks.size()!=1)return sinks.size()>1;
        const auto& sink=production.ports.at(sinks.front());
        return sink.external()||production.steps.at(sink.step).count>1;
    }
    // A direct arm and a belt cannot apportion the same output inventory
    // when a competing consumer can draw above its planned rate.
    bool competingDraw(const string& key)const{
        // An external belt or delivery chest can drain an entire source.
        // A direct arm may still dedicate a producer to a local consumer.
        if(!contestedSupply(key))return false;
        if(boundary.at(key)<0)return true;
        return ranges::any_of(feeds.at(key),[&](const auto& user){
            auto& m=modules.at(user.first);
            return !fcc::rates::atMost(m.cap*m.count,m.crafts);
        });
    }
    // Staging requires a terminal transfer on every pin. A net consumed
    // inside the plant cannot also be a dedicated boundary transfer.
    bool canStage(const Module& m)const{
        if(centralized||inventory||!m.draw.empty()||!m.charge.empty())return false;
        bool boxes=m.ejection||m.maturation;
        for(auto& pin:m.pins){
            if(pin.fluid||pin.amount*boundary.at(pin.key)>=0||retention.contains(pin.key)||
               entry(pin.key).through||(!m.maturation&&perish.contains(pin.key)))return false;
            // A plain terminal only stages a withdrawal larger than a whole
            // inlet belt. The transfer has to match the entire boundary.
            if(pin.amount<0&&boundary.at(pin.key)>hw.capacity(pin.key,maxTier,true))boxes=true;
        }
        return boxes;
    }
    bool usesTransferBoxes()const{
        if(ranges::any_of(retention,[](auto& rule){return !rule.second.fluid;}))return true;
        return ranges::any_of(modules,[&](auto& m){
            return m.ejection||(!requester&&!m.charge.empty())||canStage(m);
        });
    }
    // The current chest already passed the startup capacity checks. A
    // larger version cannot help a plain relay or a sorter with enough slots.
    // Stock control depends on the exact capacity and circuit reach.
    bool coversBuffer(const Hardware::Chest& alternative)const{
        if(hw.prototype(buffer.name)!=hw.prototype(alternative.name)||
           hw.level(buffer.name)>=hw.level(alternative.name))return false;
        if(ranges::any_of(retention,[](auto& rule){return !rule.second.fluid;})&&
           (buffer.slots!=alternative.slots||buffer.wire<alternative.wire))return false;
        for(auto& m:modules)if(m.ejection&&buffer.slots<alternative.slots){
            int outputs=0;
            for(auto& pin:m.pins)if(!pin.fluid&&pin.amount>0)++outputs;
            if(buffer.slots<outputs)return false;
        }
        return true;
    }
};
inline int portPitch(int height,int count){
    if(count<=1)return 3;
    return clamp((height-2)/count,1,3);
}
struct Machine {
    Point origin;
    int turn;
    double load;
    int hits=-1;
    optional<Module::Reading> actual;
    int bank=-1;
    int coverage(const Module& m)const{return hits<0?m.beaconCount:hits;}
    Module::Reading rating(const Module& m)const{return actual?*actual:m.atCoverage(hits);}
    double capacity(const Module& m)const{return rating(m).cap;}
};
struct Asset {
    Point p; string name; int dir,kind; string net; int stack=0;
    // A splitter is anchored at the trunk tile. Its second tile and
    // priority takeoff are on the same side relative to belt travel.
    int branchSide=0; // -1 left, +1 right
    Stroke stroke{};
    int beacon=-1; // index of a measured tower configuration, independent of the owning bank
    int bank=-1;
    static Asset straight(Point base,Hardware::Pick pick,int dir,const string& key,int stack=0){
        Asset a{base,pick.arm->name,dir,0,key,stack?stack:pick.stack};
        if(pick.distance!=pick.arm->reach){
            auto axis=delta[dir];
            a.stroke={axis*pick.distance,axis*(-pick.distance),axis*-1};
            require(a.stroke.legal(*pick.arm,dir),"locked inserter distance");
        }
        return a;
    }
    Point pickup(const Hardware& hw)const{
        return p+(stroke.active()?stroke.from:delta[dir]*hw.at(name).reach);
    }
    Point drop(const Hardware& hw)const{
        return p+(stroke.active()?stroke.to:delta[dir]*(-hw.at(name).reach));
    }
    int handSize(const Hardware& hw,const string& material)const{
        return hw.hand(hw.at(name),material,stack);
    }
    double armRate(const Hardware& hw,const string& material={})const{
        auto& a=hw.at(name);
        require(stroke.legal(a,dir)&&stack>=0&&stack<=min(255,a.hand),"invalid inserter stroke or hand");
        return stroke.rate(a,handSize(hw,material.empty()?net:material));
    }
    double movingRate(const Hardware& hw,const string& key,int grade,bool intake)const{
        const auto& arm=hw.at(name);
        return hw.movingRate(arm,key,grade,intake,stack,0.,stroke.swings(arm));
    }
    int requiredGrade(const Hardware& hw,const string& key,double peak,bool intake,int ceiling)const{
        int grade=1;
        while(grade<ceiling&&peak>movingRate(hw,key,grade,intake)+eps)++grade;
        return grade;
    }
    // One physical hand, two one-lane contacts. Without a belt assignment
    // count only unavoidable strokes. With a tier, estimate saturated
    // service for ranking. Never add both lane bottlenecks to hand time.
    double sharedLoad(const Hardware& hw,const string& a,double qa,const string& b,double qb,int grade=0)const{
        double swings=stroke.swings(hw.at(name));
        auto seconds=[&](const string& k,double rate){
            int n=handSize(hw,k);
            double cycle=grade?hw.contact(k,grade,false).cycle(n,swings):1./swings;
            return abs(rate)*cycle/n;
        };
        return seconds(a,qa)+seconds(b,qb);
    }
    static Hardware::Pick sharedPickup(const Hardware& hw,int reach,const string& a,double qa,
                                       const string& b,double qb,int grade=0){
        Hardware::Pick best{};
        double utilization=0;
        auto rank=[](const Hardware::Arm& arm,double service){
            return tuple{max(0.,service-1.-eps),arm.cost(),service,arm.name};
        };
        for(auto& arm:hw.arms){
            if(arm.full||!arm.covers(reach))continue;
            Hardware::Pick choice{&arm,reach,hw.beltRate(arm,a)};
            auto installed=straight({},choice,1,a);
            if(grade&&(abs(qa)>installed.movingRate(hw,a,grade,false)+eps||
                       abs(qb)>installed.movingRate(hw,b,grade,false)+eps))continue;
            if(installed.sharedLoad(hw,a,qa,b,qb)>1+eps)continue;
            double load=installed.sharedLoad(hw,a,qa,b,qb,grade?grade:hw.count());
            if(!best.arm||rank(arm,load)<rank(*best.arm,utilization)){
                best=choice;utilization=load;
            }
        }
        return best;
    }
    Point other()const{return p+delta[(dir+branchSide+4)%4];}
    bool operator==(const Asset&) const = default;
};
struct Tap {
    int machine; Point p; double amount; int arm; int chest=-1;
    int buffer=-1;
    // This pickup and its partner are the two mouths under a shared field.
    // Machine identity survives rotating a bank and reversing its track.
    int across=-1;
    int relay=-1; // a shared direct arm between a staging chest and this machine
    int sorted=-1; // last physical belt feeding this tap, not an inserter
    int routedTier=0; // A tapped endpoint may belong to a slower, independently routed link.
    bool bridges(const Tap& z)const{
        return machine>=0&&z.machine>=0&&(across==z.machine||z.across==machine);
    }
};
// A reservation identifies a decision in one installation only. The board
// keeps its existing single integer per cell. Nonnegative surface IDs refer
// to live assets, -1/-2/-3 to the border, anonymous locks and pending belts.
struct Reservation {
    enum Kind { Machine, Device, Track, Inlet, Outlet, Approach, Collection, Gap, Power, Count };
    Kind kind;
    int id;
    int stamp()const{return -4-int(kind)-Count*id;}
    static Reservation read(int code){
        if(code>=0)return {Device,code};
        if(code>=-3)return {Count,code};
        int key=-4-code;
        return {Kind(key%Count),key/Count};
    }
    auto operator<=>(const Reservation&)const=default;
};
struct TileConflict {
    Point cell;
    Reservation held,requested;
    auto operator<=>(const TileConflict&)const=default;
};
struct OccupiedTile : Blocked {
    TileConflict clash;
    OccupiedTile(Point q,int first,int second):
        Blocked("occupied tile "+to_string(q.x)+","+to_string(q.y)),
        clash{q,Reservation::read(first),Reservation::read(second)}{}
};
struct ExitConflicts {
    vector<int> ids;
    vector<int> flips;
    J example;
    bool reversible=true;
    optional<TileConflict> tile;
    int reassigned=0;
    bool deferOutlets=false;
    bool pendingOutlets()const{return deferOutlets&&reassigned>0;}
};
struct Track {
    string key;
    int group,dir,tier=0;
    vector<Tap> taps;
    // Two distinct supplies may enter a terminal belt from opposite sides.
    int mate=-1;
    Point feed{};
    int entry=-1; // direction at a shared belt or an interior fluid header
    vector<Point> manifold{};
    // Nonzero for sockets that tunnel straight under the adjacent trunk.
    Point bypass{};
    // For a live connection, the first/last pickup square can be the
    // route endpoint itself. The router then owns that tile, including turns.
    bool enterOnTap=false,leaveOnTap=false,ordered=false;
    retention::Port port=retention::Port::none;
    int inletGroup=-1;
    // Feed dedicated machines, then fractional supplements, then the
    // common tail which takes one integer batch from each feeder.
    int intakeOrder=0;
    // In a three-belt face the long arm stands on the near lane.
    // The two tiles next to the pickups are its underground mouths.
    bool underArms=false;
    bool separateInlet=false,separateOutlet=false;
    bool tunnel(Point a,Point z)const{return underArms&&distance(a,z)>=4;}
    double rate()const{double v=0;for(auto& t:taps)v+=t.amount;return v;}
    bool sortedStart()const{return separateOutlet&&!taps.empty()&&taps.front().sorted>=0;}
    // Ownership in a serial traversal. Only an installed leaf can replace
    // the outgoing routing request with terminal clearance.
    void endpoints(bool in,bool out){
        if(mate>=0)return;
        bool free=!ordered&&taps.front().sorted<0;
        enterOnTap=free&&in;
        // A single stop cannot belong to two independent route searches.
        leaveOnTap=free&&out&&(!in||taps.size()>1);
    }
    Point start()const{return mate>=0?feed:enterOnTap||sortedStart()?taps.front().p:taps.front().p-delta[dir];}
    int heading()const{return mate<0?dir:entry;}
    // Different arms can be staggered on a common pair of lanes. Both
    // logical paths occupy the suffix up to the last physical pickup.
    Point lastPickup(const vector<Track>& tracks)const{
        auto end=taps.back().p;
        if(mate<0)return end;
        auto other=tracks.at(mate).taps.back().p,head=feed+delta[entry];
        return distance(head,other)>distance(head,end)?other:end;
    }
    bool selective(const vector<Track>& tracks,const Tap& tap)const{
        return mate>=0&&ranges::none_of(tracks.at(mate).taps,[&](auto& peer){return peer.arm==tap.arm;});
    }
    Point end()const{return leaveOnTap||separateInlet?taps.back().p:taps.back().p+delta[dir];}
};
struct Branch {
    int track,splitter;
    vector<int> path;
    int count=1;
};
struct Circuit {
    string key;
    bool fluid;
    int tier;
    vector<int> tracks;
    double input,output;
    Point boundary{};
    vector<int> path;
    int marker=-1;
    // A mandatory entrance passes under its signal; it can also cross
    // occupied edge tracks before resurfacing within the chosen tier's reach.
    int span=0;
    bool opposedOutput=false;
    bool laneSupply=false; // upstream deposits with bounded load on each lane
    int inward=1; // direction of travel at the boundary
    bool through=false; // carry unused capacity to the next copy, not a product
    // Both kinds of outlet give a splitter after the last withdrawal an
    // onward destination. Only an actual order contributes demand.
    bool continues()const{return through||output>0;}
    // A leaf serves a contiguous run of whole withdrawal stations.
    vector<Branch> branches;
    vector<int> stations(const Branch& b)const{
        auto it=ranges::find(tracks,b.track);
        require(b.count>0&&tracks.end()-it>=b.count,"invalid supply branch span");
        return {it,it+b.count};
    }
    int outletPump=-1;
    // The boundary rate applies per physical pipe mouth. The same header
    // can serve several mouths even when it terminates at a single machine.
    vector<Point> parallel;
    bool expedited=false;
    // Admissible interval after surplus slots and separators are removed.
    // pitch==0 denotes a fixed outlet or a non-output circuit.
    struct OutletRange {int lo=0,hi=0,pitch=0;} range;
    int mouths(const Hardware& hw)const{
        if(!fluid)return 1;
        auto n=ceil((max(input,output)-eps)/hw.boundaryRate());
        if(n>4096)throw Blocked("insufficient boundary space",-1,key);
        return max(1,int(n));
    }
    const Branch* branchAt(int id)const{
        for(auto& v:branches)if(v.splitter==id)return &v;
        return nullptr;
    }
    Point inlet()const{return boundary+delta[inward]*(span+1);}
    // A topological service order does not imply a serial belt.
    bool network=false;
    vector<int> terminals;
};
using fcc::logistics::Shipment;
// A mixed leg joins two independently placed terminals. In the mapping
// src/dst identify banks and from/to are local asset indices. Once bound,
// they refer to the adjacent tracks and the installed assets.
struct Collection {
    struct Source {int machine,belt,arm;};
    struct Link {
        int src,dst,from,to,tier;
        bool second;
        Point start(const Asset& a)const{return a.p+delta[a.dir];}
        Point end(const Asset& a)const{return (second?a.other():a.p)-delta[a.dir];}
    };
    struct Outlet {
        SortKey key;
        vector<pair<int,double>> producers;
    };
    vector<Source> sources;
    vector<Link> links;
    vector<int> stages;
    vector<int> belts;
    map<int,SortKey> filters;
    map<int,Outlet> outlets;
    template<class Visit>
    void tunnels(const vector<Asset>& assets,Visit visit)const{
        for(size_t i=0;i<belts.size();++i){
            int id=belts[i];
            auto& a=assets.at(id);
            if(a.kind!=1)continue;
            int other=belts.at(++i);
            auto& z=assets.at(other);
            int n=distance(a.p,z.p);
            require(z.kind==2&&z.name==a.name&&z.dir==a.dir&&z.p==a.p+delta[a.dir]*n,
                    "invalid mixed underground pair");
            visit(id,other,n);
        }
    }
    void append(const Collection& next,int offset){
        for(int id:next.stages)stages.push_back(id+offset);
        for(auto [machine,belt,arm]:next.sources)
            sources.push_back({machine,belt+offset,arm<0?-1:arm+offset});
        for(int id:next.belts)belts.push_back(id+offset);
        for(auto& [id,k]:next.filters)filters.emplace(id+offset,k);
        for(auto& [id,v]:next.outlets)outlets.emplace(id+offset,v);
    }
};
struct Direct {Shipment flow; int arm;};
struct SortingStage {
    int machine,box,relay=-1;
    vector<string> reserved;
    SortingStage shifted(int offset)const{
        auto copy=*this;
        copy.box+=offset;
        if(copy.relay>=0)copy.relay+=offset;
        return copy;
    }
};
struct Quota {
    int credit,debit,constant;
    int increment,cost,phase;
};
// One enable input per machine. Every required predicate must hold.
// Keep the logical requirements even before slots and wires are assigned.
struct MachineControl {
    map<int,int> reserves; // reserve index -> red (1) or green (2) input
    double pulses=0;
    bool gated()const{return reserves.size()+(pulses>0)>1;}
    int gate=-1;
    int creditWire=1;
    optional<Quota> clock;
};
struct FeedShare {
    int arrivals,stock,part,total,watermark;
    vector<int> pickups;
    vector<int> deposits;
    string key;
    bool withdrawals=false;
    int ceiling=0;
    bool operator==(const FeedShare&)const=default;
};
struct FeedMeter {
    FeedShare share;
    int credit,debit,gate;
};

// Survives bank renumbering on the next placement. Peak is the busiest
// installed cut of this material, including any reserved through traffic.
struct TransportLoad {
    int circuits=0,conflicts=0;
    double peak=0;
    // Distances are per material. A common tail carries both flows but
    // the separate construction metric still counts its tiles only once.
    int steps=0,ordered=0;
    double work=0;
    void segment(Point a,Point b,double flow){
        int n=distance(a,b);
        steps+=n;
        work+=max(0.,flow)*n;
    }
};
using TransportDemand=map<string,TransportLoad>;

struct ChargeSite {
    int machine,count;
    string key;
    array<Asset,3> equipment;
};
struct Charge {
    int machine,arm,box,indicator,count;
    string key;
};
struct Fill {
    string key;
    int port,pump,tank,indicator,marker,threshold;
    Point tap;
};
struct Cleanup {
    int machine=-1,source=-1,arm=-1;
    string result;
    vector<int> path;
};
struct BeltNetwork;
struct InstalledNetwork;
struct FactoryState {
    int version=0,width=0,height=0;
    fcc::sharing::Consumers destinations;
    fcc::sharing::Claim serving(int id,const fcc::sharing::Claim& declared)const{
        return {declared,destinations,id};
    }
    vector<Machine> machines;
    vector<Point> serviceStrip;
    vector<Asset> assets;
    vector<Track> tracks;
    vector<Cleanup> cleanup;
    J freshness;
    map<string,double> researchScale;
    double researchRate(const Problem& p,const string& key,int to,double rate)const{
        auto scale=researchScale.find(key);
        return scale!=researchScale.end()&&to>=0&&p.module(to).laboratory?rate*scale->second:rate;
    }
    double inletRate(const Problem& p,const Circuit& c)const{
        double rate=c.input;
        if(researchScale.contains(c.key))for(int track:c.tracks)for(auto& u:tracks[track].taps)
            if(u.amount<0)rate+=u.amount-researchRate(p,c.key,u.machine,u.amount);
        return rate;
    }
    vector<Circuit> circuits;
    shared_ptr<const BeltNetwork> network;
    shared_ptr<const InstalledNetwork> installed;
    vector<Shipment> shipments;
    vector<SortingStage> sorters;
    Collection collection;
    vector<Direct> direct;
    vector<Tap> deposits;
    Point anchor{};
    string powerPrototype;
    map<int,MachineControl> controls;
    bool paced(int id)const{
        auto it=controls.find(id);
        return it!=controls.end()&&it->second.pulses>0;
    }
    map<string,array<int,2>> growth; // completion counter and outlet gate
    vector<FeedMeter> meters;
    vector<array<int,4>> meterWires; // asset, connector, asset, connector
    vector<Charge> charges;
    int provider=-1,providerMark=-1;
    vector<int> roboports;
    vector<Fill> fills;
    vector<int> tanks; // One asset per reserve, in contract order.
    vector<array<int,3>> signals; // Two entity numbers and the red/green connector.
    int lanes(int d)const{return (d%2!=0)?height:width;}
    Point edge(int d,int lane)const{
        return array<Point,4>{{{lane,height-1},{0,lane},{lane,0},{width-1,lane}}}.at(d);
    }
    Point outlet(const Circuit& c)const{
        return c.through?edge((c.inward+2)%4,laneAt(c.boundary,c.inward)):c.boundary;
    }
    int addArm(Point p,Hardware::Pick pick,int dir,const string& key){
        int i=int(assets.size());assets.push_back(Asset::straight(p,pick,dir,key));return i;
    }
    int add(Point p,string name,int d=0,int kind=0,string k=""){
        int i=int(assets.size());assets.push_back({p,move(name),d,kind,move(k)});return i;
    }
};
inline double peakRate(const Problem& p,const FactoryState& s,const Tap& u){
    if(u.machine<0)return abs(u.amount);
    auto& device=s.machines.at(u.machine);
    return abs(u.amount)*device.capacity(p.module(u.machine))/device.load;
}
struct Group {int first,n; Point pos{}; int turn=0,variant=0;};
struct EquipmentChange {
    int belts=0,pairs=0,arms=0,poles=0,saving=0,stacks=0;
    SiteChoices siteOptions;
    int tracking=0,limited=0,merges=0;
    map<pair<string,string>,int> replacements;
    void record(const Hardware& hw,const string& from,const string& to,int n=1){
        replacements[{from,to}]+=n;
        saving+=n*(hw.prices.at(from)-hw.prices.at(to));
    }
    J report(const Hardware& hw)const{
        auto part=[&](auto& key){return J{{"name",hw.prototype(key)},{"quality",hw.quality(key)}};};
        J changes=J::array();
        for(auto& [pair,n]:replacements)
            changes.push_back({{"from",part(pair.first)},{"to",part(pair.second)},{"count",n}});
        return {{"belts",belts},{"underground_pairs",pairs},{"arms",arms},{"poles",poles},
                {"stacks",stacks},{"saving",saving},{"changes",move(changes)},
                {"tracking_upgrades",tracking},{"tracking_unconfirmed",limited},{"merge_margin_segments",merges}};
    }
};
struct Draft {
    vector<Group> groups;
    int gap=2;
    double aspect=1;
};
// The tile pitch of a repeated blueprint and the footprint of its working
// plant are different quantities. Keep the pitch as a final tie breaker.
// The integer bill is retained as a routing diagnostic. It is not a price.
struct Score {
    int bodyArea;
    fcc::economy::Effort effort;
    int area,beacons,bill;
    // Item names in the purchase ledger are not an ordering of costs.
    auto order()const{return tie(bodyArea,effort.us,effort.unknown,area,beacons,bill);}
    auto operator<=>(const Score& other)const{return order()<=>other.order();}
    bool operator==(const Score& other)const{return order()==other.order();}
};
inline int towerCount(const Problem& p,const FactoryState& s){
    return p.beacons.empty()?0:int(ranges::count_if(s.assets,[](auto& a){return a.beacon>=0;}));
}
struct Bounds {
    Point lo{INT_MAX,INT_MAX},hi{};
    void include(Point q,int n){
        lo.x=min(lo.x,q.x);lo.y=min(lo.y,q.y);
        hi.x=max(hi.x,q.x+n);hi.y=max(hi.y,q.y+n);
    }
    Point size()const{return hi-lo;}
    int area()const{auto v=size();return v.x*v.y;}
};
inline Point secondCell(Point a,int dir){return a+delta[(dir%2!=0)?1:2];}
inline Bounds machineBounds(const Problem& p,const FactoryState& s){
    Bounds body;
    for(int i=0;i<int(s.machines.size());++i){
        auto& m=s.machines[i];
        body.include(m.origin,1);
        body.include(m.origin+p.module(i).extent(m.turn)-Point{1,1},1);
    }
    return body;
}
struct Footprint {
    Bounds occupied,body,material;
    // Inlet identity comes from the routed circuit. A buried crossing,
    // a fluid port or a constant controlling a clock must never disappear.
    Footprint(const Problem& p,const FactoryState& s,int omit=-1){
        occupied=material=body=machineBounds(p,s);
        vector<unsigned char> input(s.assets.size());
        for(auto& c:s.circuits)if(c.input&&!c.fluid&&c.marker>=0){
            input.at(c.marker)=input.at(c.path.at(0))=input.at(c.path.at(1))=1;
        }
        for(int i=0;i<int(s.assets.size());++i){
            if(i==omit)continue;
            auto& a=s.assets[i];
            bool logistics=!input[i]&&a.name!=p.hw.marker&&!p.hw.twoTiles(a.name)
                          &&a.name!=p.hw.attractor&&!p.hw.pole(a.name);
            auto add=[&](Point q,int n){
                occupied.include(q,n);
                if(!input[i])body.include(q,n);
                if(logistics)material.include(q,n);
            };
            add(a.p,p.hw.side(a.name));
            if(a.branchSide)add(a.other(),1);
            if(p.hw.twoTiles(a.name))add(secondCell(a.p,a.dir),1);
        }
    }
};
inline int installedBill(const Problem& p,const FactoryState& s){
    int bill=0;for(auto& a:s.assets)bill+=p.hw.prices.at(a.name);
    return bill;
}
inline fcc::economy::Bill variablePurchases(const Problem& p,const FactoryState& s){
    auto variable=p.machinePurchases;
    for(auto& a:s.assets){
        auto* tower=a.beacon>=0?&p.beacons.at(a.beacon):nullptr;
        ++variable[{p.hw.prototype(a.name),tower?tower->quality:p.hw.quality(a.name),true}];
        if(tower)fcc::economy::addModules(variable,tower->requests);
    }
    return variable;
}
inline Score score(const Problem& p,const FactoryState& s,int bodyArea){
    auto variable=variablePurchases(p,s);
    auto effort=p.hw.construction.evaluate(variable);
    if(!p.hw.variants.empty())effort.record(variable,p.hw.qualityLevels);
    return {bodyArea,move(effort),s.width*s.height,towerCount(p,s),installedBill(p,s)};
}
inline Score score(const Problem& p,const FactoryState& s){
    return score(p,s,Footprint(p,s).body.area());
}
}
