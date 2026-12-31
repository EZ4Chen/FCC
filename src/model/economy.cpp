#include <fcc/language.hpp>
#include <fcc/economy.hpp>
#include <cmath>
#include <interfaces/highs_c_api.h>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <vector>

namespace fcc::economy {
using namespace std;
namespace {
using Amounts=map<string,double>;
void check(bool yes,const char* why){if(!yes)throw invalid_argument(why);}
Amounts amounts(const Json& items){
    check(items.is_object()||items.empty(),fcc::tr("采集配方的物流清单无效","Invalid material list in an acquisition recipe"));
    Amounts rows;
    for(auto& [name,v]:items.items()){
        const double q=v.get<double>();
        check((name.starts_with("item/")||name.starts_with("fluid/")||name.starts_with("quality/"))&&name.size()<=1024&&
              isfinite(q)&&q>0&&q<=1e12,fcc::tr("采集配方的物料或数量无效","Invalid material or quantity in an acquisition recipe"));
        rows.emplace(name,q);
    }
    return rows;
}
struct Process {
    string name,device;
    Amounts in,out;
    double seconds;
    bool extraction=true;
    string module,site;
};
struct Usage {
    double seconds=0;
    double extraction=0;
    Amounts raw;
    map<string,double> steps;
};

// One column per reachable process mode. For net outputs A, work c
// and the exact graded bill b, minimize c*x subject to A*x >= b, x >= 0.
// Only b changes between layouts. The matrix and solver basis belong to
// this catalogue, never to the save, another planet or another Mod set.
class Program {
    unique_ptr<void,decltype(&Highs_destroy)> solver{Highs_create(),Highs_destroy};
    vector<const Process*> columns;
    map<string,HighsInt> keys;
    vector<HighsInt> start,index;
    vector<double> net,units,upper;
    static void ok(HighsInt status){
        check(status==kHighsStatusOk,fcc::tr("建造工时求解失败","Construction work solver failed"));
    }
public:
    Program(const vector<Process>& processes,const vector<bool>& ready){
        auto h=solver.get();
        check(h!=nullptr,fcc::tr("建造工时求解器初始化失败","Cannot initialize construction solver"));
        ok(Highs_setBoolOptionValue(h,"output_flag",false));
        ok(Highs_setIntOptionValue(h,"threads",1));
        ok(Highs_setStringOptionValue(h,"solver","simplex"));
        ok(Highs_setDoubleOptionValue(h,"primal_feasibility_tolerance",1e-9));
        ok(Highs_setDoubleOptionValue(h,"dual_feasibility_tolerance",1e-9));
        ok(Highs_setDoubleOptionValue(h,"small_matrix_value",1e-12));
        vector<double> cost;
        for(size_t i=0;i<processes.size();++i)if(ready[i]){
            auto& p=processes[i];
            Amounts balance=p.out;
            for(auto& [key,q]:p.in)balance[key]-=q;
            if(!ranges::any_of(balance,[](auto& v){return v.second>0;}))continue;
            columns.push_back(&p);
            cost.push_back(p.seconds);
            start.push_back(HighsInt(index.size()));
            for(auto& [key,q]:balance)if(q!=0){
                auto [it,fresh]=keys.emplace(key,HighsInt(keys.size()));
                if(fresh)units.push_back(0.);
                auto k=it->second;
                units[k]=max(units[k],abs(q));
                index.push_back(k);
                net.push_back(q);
            }
        }
        start.push_back(HighsInt(index.size()));
        auto matrix=net;
        for(size_t i=0;i<net.size();++i)matrix[i]/=units[index[i]];
        vector<double> zero(columns.size()),limit(columns.size(),Highs_getInfinity(h)),initial(keys.size());
        upper.assign(keys.size(),Highs_getInfinity(h));
        ok(Highs_passLp(h,HighsInt(columns.size()),HighsInt(keys.size()),HighsInt(net.size()),
            kHighsMatrixFormatColwise,kHighsObjSenseMinimize,0,cost.data(),zero.data(),limit.data(),
            initial.data(),upper.data(),start.data(),index.data(),matrix.data()));
    }
    Usage solve(const Amounts& demand,bool details){
        auto h=solver.get();
        vector<double> lower(keys.size()),runs(columns.size()),price(keys.size());
        for(auto& [key,q]:demand){
            auto k=keys.at(key);
            lower[k]=q/units[k];
        }
        ok(Highs_changeRowsBoundsByRange(h,0,HighsInt(keys.size()-1),lower.data(),upper.data()));
        ok(Highs_run(h));
        check(Highs_getModelStatus(h)==kHighsModelStatusOptimal,
            fcc::tr("建造清单未取得最优工时","No optimal construction work certificate"));
        ok(Highs_getSolution(h,runs.data(),nullptr,nullptr,price.data()));

        // Check the primal bill and dual price certificate independently,
        // in the original units, including unused routes and all coproducts.
        Usage result;
        vector<double> flow(keys.size()),scale(keys.size());
        double dual=0;
        for(size_t k=0;k<price.size();++k){
            check(price[k]>=-1e-7,fcc::tr("建造影子价格为负","Negative construction shadow price"));
            price[k]=max(0.,price[k])/units[k];
            dual+=lower[k]*units[k]*price[k];
        }
        for(size_t j=0;j<columns.size();++j){
            auto& p=*columns[j];
            check(runs[j]>=-1e-7,fcc::tr("建造加工次数为负","Negative construction process count"));
            double x=max(0.,runs[j]),cost=p.seconds,value=0;
            for(auto i=start[j];i<start[j+1];++i){
                auto k=index[i];
                flow[k]+=x*net[i];
                if(net[i]>0){value+=price[k]*net[i];scale[k]+=x*net[i];}
                else cost-=price[k]*net[i];
            }
            check(value<=cost+1e-7*(1+cost),fcc::tr("建造配方影子价格复核失败","Construction recipe shadow prices failed verification"));
            result.seconds+=x*p.seconds;
            if(details&&x>0){
                result.steps[p.name]=x;
                if(p.extraction){
                    result.extraction+=x*p.seconds;
                    for(auto& [key,q]:p.out)result.raw[key]+=x*q;
                }
            }
        }
        for(size_t k=0;k<flow.size();++k)
            check(flow[k]>=lower[k]*units[k]-1e-7*(1+scale[k]),
                  fcc::tr("建造清单物料平衡复核失败","Construction list material balance failed verification"));
        check(isfinite(result.seconds)&&result.seconds>=0&&result.seconds<9e9&&
              abs(dual-result.seconds)<=1e-7*(1+result.seconds),fcc::tr("建造工时最优性复核失败","Construction work failed optimality verification"));
        return result;
    }
};

struct Estimate {
    Effort effort;
    Json parts=Json::array(),unknown=Json::array();
    Usage usage;
};
Json item(const Part& p,int64_t count){
    return {{"name",p.name},{"quality",p.quality},{"count",count}};
}
} // namespace

void addModules(Bill& bill,const Json& requests){
    for(auto& request:requests){
        const auto& id=request.at("id");
        auto& q=bill[{id.at("name").get<string>(),id.value("quality","normal")}];
        for(auto& slot:request.at("items").at("in_inventory"))q+=slot.value("count",1);
    }
}

static string gradeKey(const string& name,const string& quality){
    return quality=="normal"?"item/"+name:"quality/"+quality+"/"+name;
}

struct Book::Catalog {
    map<string,pair<string,int>> placing;
    vector<Process> processes;
    set<string> available;
    vector<bool> ready;
    mutable mutex guard;
    mutable map<Amounts,Micros> prices;
    mutable unique_ptr<Program> program;
    string planet;
    bool captured;
    // Manufacturing only. With zero transport work, global balances
    // eliminate the transfer variables. The recipe and machine must still
    // share at least one legal site for each individual process.
    string origin(const Json& recipe,const Json& device)const{
        auto legal=[](const Json& v,const string& world){
            return !v.contains("worlds")||(v.at("worlds").contains(world)&&v.at("worlds").at(world)==true);
        };
        if(legal(recipe,planet)&&legal(device,planet))return planet.empty()?"*":planet;
        auto& restricted=recipe.contains("worlds")?recipe:device;
        for(auto& [world,value]:restricted.at("worlds").items())
            if(value==true&&legal(recipe,world)&&legal(device,world))return world;
        return {};
    }
    void workshop(const Json& work){
        const auto& rolls=work.at("rolls");
        for(auto& [name,r]:work.at("recipes").items()){
            for(auto& [quality,g]:r.at("grades").items()){
                auto in=amounts(g.at("inputs"));
                auto& ports=g.at("outputs");
                check(!in.empty()&&ports.is_array(),fcc::tr("加工配方端口无效","Invalid workshop ports"));
                size_t index=0;
                for(auto& mode:r.at("variants")){
                    ++index;
                    auto site=origin(r,mode);
                    if(site.empty())continue;
                    auto seconds=mode.at("seconds").get<double>();
                    auto& yields=mode.at("amounts");
                    check(seconds>0&&seconds<=1e9&&yields.is_array()&&yields.size()==ports.size(),
                          fcc::tr("加工工时或产量无效","Invalid workshop time or yield"));
                    Amounts out;
                    for(size_t i=0;i<ports.size();++i){
                        const auto& port=ports.at(i);
                        auto key=port.at("key").get<string>();
                        double q=yields.at(i);
                        check(q>=0&&q<=1e12&&(key.starts_with("item/")||key.starts_with("fluid/")||key.starts_with("quality/")),
                              fcc::tr("加工产物无效","Invalid workshop product"));
                        if(q==0)continue;
                        if(!mode.contains("roll")||!port.contains("grade")){out[key]+=q;continue;}
                        auto base=port.at("grade").get<string>();
                        auto prefix=gradeKey("",base);
                        check(key.starts_with(prefix),fcc::tr("产物品质不匹配","Inconsistent product quality"));
                        const auto& dist=rolls.at(mode.at("roll").get<size_t>()-1).at(base);
                        double sum=0;
                        for(auto& [grade,v]:dist.items()){
                            double probability=v;
                            check(probability>=0&&probability<=1,fcc::tr("品质概率无效","Invalid quality probability"));
                            if(probability>0)out[gradeKey(key.substr(prefix.size()),grade)]+=q*probability;
                            sum+=probability;
                        }
                        check(abs(sum-1)<1e-8,fcc::tr("品质概率之和无效","Quality distribution is not normalized"));
                    }
                    if(!out.empty())processes.push_back({"craft/"+name+"/"+quality+"/"+to_string(index),
                        mode.at("device"),in,move(out),seconds,false,mode.value("module",""),move(site)});
                }
            }
        }
    }
    explicit Catalog(const Json& ir):planet(ir.value("planet","")),captured(ir.contains("construction")){
        if(!captured)return;
        auto& doc=ir.at("construction");
        check(doc.is_object()&&doc.at("placing").is_object()&&doc.at("processes").is_object()&&
            doc.at("processes").size()<=65536,fcc::tr("游戏建造数据无效","Invalid in-game construction data"));
        for(auto& [key,v]:doc.at("placing").items()){
            auto count=v.at("count").get<double>();
            check(count>=1&&count<=1000000&&floor(count)==count,fcc::tr("建造物品数量无效","Invalid construction item count"));
            placing.emplace(key,pair{v.at("name").get<string>(),int(count)});
        }
        for(auto& [id,p]:doc.at("processes").items()){
            if(doc.contains("work")&&id.starts_with("craft/"))continue;
            auto site=origin(p,Json::object());
            if(site.empty())continue;
            auto seconds=p.value("seconds",0.);
            auto in=amounts(p.at("inputs")),out=amounts(p.at("outputs"));
            check(isfinite(seconds)&&seconds>=0&&seconds<=1e9&&(seconds>0||!in.empty()),
                  fcc::tr("采集工时或配方输入无效","Invalid acquisition time or recipe input"));
            if(!out.empty())processes.push_back({id,p.value("device",""),move(in),move(out),seconds,seconds>0,{},move(site)});
        }
        if(doc.contains("work"))workshop(doc.at("work"));
        // Only measured work may credit returned raw material. Untimed
        // conversions cannot bypass the extraction boundary for free.
        set<string> raw;
        for(auto& p:processes)if(p.extraction)for(auto& [key,_]:p.out)raw.insert(key);
        for(auto& p:processes)if(!p.extraction&&p.seconds==0)
            erase_if(p.out,[&](auto& e){return raw.contains(e.first);});
        // Closed catalyst loops cannot bootstrap themselves.
        ready.resize(processes.size());
        bool changed=true;
        while(changed){
            changed=false;
            for(int i=0;i<int(processes.size());++i)if(!ready[i]){
                auto& p=processes[i];
                if(!ranges::all_of(p.in,[&](auto& e){return available.contains(e.first);}))continue;
                ready[i]=true;
                for(auto& [key,q]:p.out){
                    if(auto it=p.in.find(key);it!=p.in.end()&&it->second>=q)continue;
                    changed|=available.insert(key).second;
                }
            }
        }
    }
    Estimate quote(const Bill& bill,bool details,double units=1)const{
        Estimate result;
        if(!captured&&!details)return result;
        Bill items;
        for(auto& [part,n]:bill){
            auto it=placing.find(part.name);
            if(part.entity&&it!=placing.end())items[{it->second.first,part.quality}]+=n*it->second.second;
            else items[part]+=n;
        }
        Amounts demand;
        for(auto& [part,n]:items){
            if(details)result.parts.push_back(item(part,n));
            string key=gradeKey(part.name,part.quality);
            const char* reason=!captured?"no_catalog":part.entity?"no_placement":
                available.contains(key)?nullptr:part.quality!="normal"?"quality":"no_supply";
            if(reason){
                auto line=item(part,n);
                line["reason"]=reason;
                result.effort.missing[part]+=n;
                result.unknown.push_back(move(line));
            }else demand[key]+=double(n)/units;
        }
        if(!result.unknown.empty())result.effort.unknown=result.unknown.dump();
        if(!demand.empty()){
            lock_guard lock(guard);
            // The normalized order is local to this immutable catalog.
            // Missing lines stay on the caller's bill, never in the cache.
            if(!details)if(auto it=prices.find(demand);it!=prices.end()){
                result.effort.us=it->second;
                return result;
            }
            if(!program)program=make_unique<Program>(processes,ready);
            result.usage=program->solve(demand,details);
            if(!details&&prices.size()<4096)prices.emplace(demand,llround(result.usage.seconds*1e6));
        }
        result.effort.us=llround(result.usage.seconds*1e6);
        return result;
    }
};

Book::Book(const Json& ir):data(make_shared<Catalog>(ir)){}
bool Book::captured()const{return data->captured;}
Effort Book::inventory(const Bill& milliItems)const{return data->quote(milliItems,false,1000).effort;}
Effort Book::evaluate(const Bill& bill)const{return data->quote(bill,false).effort;}

// Keep the actual purchase counts separate from the known construction subtotal.
// A quality with no measured level can cancel only against itself.
void Effort::record(const Bill& bill,const map<string,int>& levels){
    purchases.clear();
    for(const auto& [part,count]:bill)if(count){
        auto level=levels.find(part.quality);
        string key=(part.entity?"entity/":"item/")+part.name;
        bool known=level!=levels.end()&&level->second>=0;
        if(!known)key="unranked/"+part.quality+"/"+key;
        purchases.emplace_back(move(key),known?level->second:0,count);
    }
    ranges::sort(purchases,greater<>{});
}
bool Effort::fewerPremium(const Effort& other)const{
    if(purchases.empty()||other.purchases.empty()||(comparable(other)&&us))return false;
    // For every prototype and quality threshold require no more units at
    // or above it. A saved legendary hand cannot pay for another machine.
    size_t i=0,j=0;
    bool saved=false;
    while(i<purchases.size()||j<other.purchases.size()){
        if(j==other.purchases.size())return false;
        auto& key=get<0>(other.purchases[j]);
        if(i<purchases.size()&&get<0>(purchases[i])>key)return false;
        int64_t margin=0;
        auto level=[&](const Purchases& list,size_t index){
            return index<list.size()&&get<0>(list[index])==key?get<1>(list[index]):-1;
        };
        for(int q;(q=max(level(purchases,i),level(other.purchases,j)))>=0;){
            while(level(other.purchases,j)==q)margin+=get<2>(other.purchases[j++]);
            while(level(purchases,i)==q)margin-=get<2>(purchases[i++]);
            if(margin<0)return false;
            if(q>0&&margin>0)saved=true;
        }
    }
    return saved;
}
Bill purchases(const Json& entities,size_t first){
    check(entities.is_array()&&first<=entities.size(),fcc::tr("蓝图设备清单无效","Invalid blueprint equipment list"));
    Bill bill;
    for(size_t i=first;i<entities.size();++i){
        auto& entity=entities.at(i);
        ++bill[{entity.at("name").get<string>(),entity.value("quality","normal"),true}];
        if(entity.contains("items"))addModules(bill,entity.at("items"));
    }
    return bill;
}
Json Book::describe(const Json& entities,size_t fixed,const Json& changes)const{
    auto all=purchases(entities);
    auto variable=fixed?purchases(entities,fixed):all;
    auto total=data->quote(all,true),layout=data->quote(variable,true);
    // Reverse only the recorded substitutions on the selected geometry.
    // Quote the whole factory again so shared ingredients are debited once.
    Json saving=nullptr;
    if(!changes.empty()){
        auto before=all;
        auto part=[](const Json& v){return Part{v.at("name"),v.at("quality"),true};};
        for(auto& change:changes){
            auto to=part(change.at("to"));
            int count=change.at("count");
            check(count>0&&before[to]>=count,fcc::tr("设备调整与蓝图不一致","Equipment changes differ from the blueprint"));
            if(!(before[to]-=count))before.erase(to);
        }
        for(auto& change:changes)before[part(change.at("from"))]+=change.at("count").get<int>();
        if(data->captured){
            auto prior=evaluate(before);
            if(prior.comparable(total.effort))saving=prior.us-total.effort.us;
        }
    }
    Json sources=Json::array();
    for(auto& p:data->processes)if(p.seconds>0&&total.usage.steps.contains(p.name)){
        double runs=total.usage.steps.at(p.name);
        sources.push_back({{"source",p.name},{"planet",p.site},{"device",p.device},{"extraction",p.extraction},{"module",p.module},{"runs",runs},{"seconds",runs*p.seconds}});
    }
    return {{"planet",data->planet},{"manufacturing_only",true},{"captured",data->captured},{"items",move(total.parts)},
            {"unpriced",move(total.unknown)},{"variable_unpriced",move(layout.unknown)},
            {"raw",total.usage.raw},{"sources",move(sources)},{"processes",total.usage.steps},
            {"extraction_us",llround(total.usage.extraction*1e6)},
            {"processing_us",total.effort.us-llround(total.usage.extraction*1e6)},
            {"total_us",total.effort.us},{"variable_us",layout.effort.us},{"sizing_saved_us",saving}};
}
Effort::Effort(Micros work,string key,Purchases parts):us(work),unknown(move(key)),purchases(move(parts)){
    if(!unknown.starts_with("["))return;
    for(auto& line:Json::parse(unknown)){
        Part p{line.at("name"),line.at("quality"),line.at("reason")=="no_placement"};
        missing[p]+=line.at("count").get<int64_t>();
    }
}
bool Effort::noMoreMissing(const Effort& other)const{
    if(unknown.empty()||unknown==other.unknown)return true;
    if(missing.empty())return false;
    for(auto& [part,n]:missing){
        auto it=other.missing.find(part);
        if(it==other.missing.end()||it->second<n)return false;
    }
    return true;
}
// A store releases its net production after filling working and transit
// inventory. Independent pools contribute in proportion to net output.
// Different materials have no exchange rate: use the worst service loss.
optional<double> startupLoss(const Json& pools,double horizon){
    if(!(horizon>0)||pools.empty())return nullopt;
    map<string,pair<double,double>> grouped;
    for(auto& row:pools){
        if(!row.contains("fill_seconds")||!row.at("fill_seconds").is_number())return nullopt;
        double ready=row.at("fill_seconds"),rate=row.at("net_per_second");
        if(!isfinite(ready)||ready<0||!isfinite(rate)||rate<=0)return nullopt;
        auto& [lost,total]=grouped[row.at("material").get<string>()];
        lost+=rate*min(ready,horizon);
        total+=rate;
    }
    double seconds=0;
    for(auto& [key,v]:grouped)seconds=max(seconds,v.first/v.second);
    return seconds;
}
optional<double> measuredLoss(const Json& q,double horizon){
    if(!(horizon>0)||q.value("truncated",true)||(q.contains("restart")&&q.at("restart").value("truncated",false))||
       q.value("requested",0)<=0||
       q.value("steady",0)!=q.at("requested"))return nullopt;
    double seconds=q.value("seconds",0.);
    if(!(seconds>0)||!q.contains("phases")||q.at("phases").size()!=q.at("requested").get<size_t>())return nullopt;
    double total=0;
    for(auto& phase:q.at("phases")){
        double elapsed=phase.value("window_start",-1.),start=phase.value("startup_loss_seconds",-1.),
               steady=phase.value("steady_loss_seconds",-1.);
        // The startup deficit is not the elapsed startup time. Only the
        // interval after the window opens can accrue steady-state losses.
        // Without a prefix measurement a shorter run is unresolved.
        if(!(elapsed>=0&&elapsed<=horizon&&start>=0&&steady>=0))return nullopt;
        if(phase.contains("outlet_service")&&!phase.at("outlet_service").empty()){
            double worst=0;
            for(auto& delivered:phase.at("outlet_service")){
                double cold=delivered.at(0),window=delivered.at(1);
                worst=max(worst,max(0.,elapsed-cold)+(horizon-elapsed)*clamp(1.-window/seconds,0.,1.));
            }
            total+=worst;
        }else total+=min(elapsed,start)+(horizon-elapsed)*min(1.,steady/seconds);
    }
    return total/horizon/q.at("phases").size();
}
// Sweep cumulative rate changes. A stage starts fractions of its nominal
// capacity as the corresponding input fractions become available. The
// proportional sharing assumption is a forecast, never a feasibility cut.
Json ServiceGraph::estimate(const Json& pools,double horizon)const{
    using Wave=map<double,double>; // time -> additional fraction
    struct Stream {
        double capacity=0;
        int pending=0;
        vector<int> users;
        Wave wave;
    };
    map<string,Stream> streams;
    map<string,Wave> growth;
    set<string> uncertain;
    for(auto& row:pools){
        string key=row.at("material");
        if(!row.contains("fill_seconds")||!row.at("fill_seconds").is_number()){
            uncertain.insert(key);continue;
        }
        double rate=row.at("net_per_second");
        if(rate>0)growth[key][row.at("fill_seconds").get<double>()]+=rate;
    }
    for(auto& [key,w]:growth){
        double total=0;
        for(auto [t,r]:w)total+=r;
        for(auto& [t,r]:w)r/=total;
    }
    for(auto& [k,q]:supply)if(q>0){
        auto& s=streams[k];s.capacity+=q;s.wave[0]+=q;
    }
    vector<int> missing(stages.size()),order;
    vector<double> finish(stages.size());
    for(int i=0;i<int(stages.size());++i){
        auto& st=stages[i];
        for(auto& [k,delay]:st.inputs){streams[k].users.push_back(i);++missing[i];}
        for(auto& [k,r]:st.outputs)if(r>0){auto& s=streams[k];s.capacity+=r;++s.pending;}
        if(!missing[i])order.push_back(i);
    }
    auto complete=[&](Stream& s){
        if(s.pending||s.capacity<=0)return;
        for(auto& [t,r]:s.wave)r/=s.capacity;
        for(int j:s.users)if(!--missing[j])order.push_back(j);
    };
    for(auto& [key,s]:streams)complete(s);
    // Pointwise min of two nondecreasing normalized step functions.
    auto join=[](const Wave& a,const Wave& b,double delay){
        Wave result;
        auto x=a.begin(),y=b.begin();
        double l=0,r=0,prev=0;
        while(x!=a.end()||y!=b.end()){
            double t;
            if(y==b.end()||(x!=a.end()&&x->first<=y->first+delay)){
                t=x->first;l+=x++->second;
            }else{t=y->first+delay;r+=y++->second;}
            double level=min(l,r);
            if(level>prev){result[t]+=level-prev;prev=level;}
        }
        return result;
    };
    for(size_t n=0;n<order.size();++n){
        int i=order[n];
        auto& st=stages[i];
        Wave input{{0,1}};
        for(auto& [k,t]:st.inputs)input=join(input,streams.at(k).wave,t);
        double ready=input.empty()?0:input.rbegin()->first;
        finish[i]=ready+st.cycle;
        for(auto& [k,r]:st.outputs)if(r>0){
            auto& s=streams.at(k);
            // The fill curve includes the catalyst's first craft. Do
            // not charge it again. Its other inputs still have to arrive.
            if(auto g=growth.find(k);g!=growth.end()){
                Wave wave;
                for(auto [t,v]:g->second)wave[t+ready]+=v;
                for(auto [t,v]:join(input,wave,0))s.wave[t]+=v*r;
            }else for(auto [t,v]:input)s.wave[t+st.cycle]+=v*r;
            --s.pending;complete(s);
        }
    }
    Json result={{"basis","proportional_flow"},{"complete",!outlets.empty()&&uncertain.empty()}};
    double last=0,loss=0;
    for(auto& [k,d]:outlets){
        auto& s=streams[k];
        if(s.pending||s.wave.empty()){
            result["complete"]=false;result["unresolved"].push_back(k);continue;
        }
        double end=s.wave.rbegin()->first+d,served=0;
        for(auto [t,r]:s.wave)served+=r*max(0.,horizon-t-d);
        served=clamp(served,0.,horizon);
        result["effective_seconds"][k]=served;
        result["full_rate_seconds"][k]=end;
        last=max(last,end);loss=max(loss,1.-served/horizon);
    }
    // Backward latest-arrival pass on the acyclic part. Shared edges
    // receive the tightest deadline. Slacks are not additive.
    map<string,double> deadline;
    auto tighten=[&](const string& k,double at){
        auto [it,fresh]=deadline.emplace(k,at);
        if(!fresh)it->second=min(it->second,at);
    };
    for(auto& [k,d]:outlets)if(!streams[k].pending)tighten(k,last-d);
    for(auto it=order.rbegin();it!=order.rend();++it){
        auto& st=stages[*it];
        double slack=numeric_limits<double>::infinity();
        for(auto& [k,r]:st.outputs)if(r>0&&deadline.contains(k))
            slack=min(slack,deadline.at(k)-(growth.contains(k)?finish[*it]-st.cycle+growth.at(k).rbegin()->first:finish[*it]));
        if(isfinite(slack))for(auto& [k,t]:st.inputs)
            tighten(k,finish[*it]-st.cycle+slack-t);
    }
    for(auto& [k,t]:deadline)if(!streams[k].wave.empty()){
        double slack=max(0.,t-streams[k].wave.rbegin()->first);
        result["slack_seconds"][k]=slack;
        if(slack<=1e-8)result["critical"].push_back(k);
    }
    result["loss_fraction"]=loss;
    return result;
}

Json spaceUse(int width,int height,const vector<unsigned char>& occupied){
    check(width>0&&height>0&&size_t(width)*height==occupied.size(),"Invalid footprint");
    int best=0,used=0;
    Json rect;
    // The maximum anchored at a given edge is the largest rectangle in
    // the histogram of free depths perpendicular to that edge.
    for(int side=0;side<4;++side){
        bool vertical=side%2;
        int n=vertical?height:width,m=vertical?width:height;
        vector<pair<int,int>> stack;
        for(int i=0;i<=n;++i){
            int depth=0;
            if(i<n)while(depth<m){
                int j=side<2?depth:m-1-depth;
                if(occupied[vertical?i*width+j:j*width+i])break;
                ++depth;
            }
            int from=i;
            while(!stack.empty()&&stack.back().second>depth){
                auto [start,h]=stack.back();stack.pop_back();from=start;
                if((i-start)*h<=best)continue;
                best=(i-start)*h;
                int j=side<2?0:m-h;
                rect={vertical?j:start,vertical?start:j,vertical?h:i-start,vertical?i-start:h};
            }
            if(depth&&(stack.empty()||stack.back().second<depth))stack.emplace_back(from,depth);
        }
    }
    for(auto v:occupied)used+=v!=0;
    return {{"occupied_tiles",used},{"free_tiles",width*height-used},{"edge_rectangle",rect},{"edge_tiles",best}};
}
Run Run::read(const Json& row){
    if(!row.contains("economics"))return {};
    auto& e=row.at("economics");
    return {e.at("horizon"),e.at("manufacturing_seconds"),e.at("land_seconds"),e.at("inventory_loss_seconds"),
            e.at("loss_fraction"),e.at("residual")};
}
Json Balance::report(const Candidate& v)const{
    auto a=v.body;
    auto& work=v.effort;
    auto shape=v.shape,items=v.holding,lost=v.exposure;
    auto loss=get<0>(rank(v));
    auto cost=reference(work);
    bool complete=cost&&work.unknown.empty();
    Json result={{"min_body_area",area},{"min_variable_us",complete?Json(cost):Json(nullptr)},
            {"comparable",references.size()==1},{"cost_classes",references.size()},{"area_loss",double(a-area)/area},
            {"cost_loss",complete?Json(double(work.us-cost)/cost):Json(nullptr)},{"shape_loss",shape},{"max_loss",loss}};
    if(v.run.horizon){
        result.erase("max_loss");
        result["objective"]="work_per_effective_second";
        result["production_horizon"]=v.run.horizon;
        result["economic_scope"]=v.residual().empty()?"complete":"known_work_only";
        result["investment_seconds"]=v.run.investment();
        result["estimated_effective_seconds"]=v.run.horizon*(1-v.run.loss);
        if(v.run.investment()&&v.run.loss<1)result["work_per_effective_second"]=v.run.unit(v.run.loss);
    }
    result["known_us"]=work.us;
    result["cost_scope"]=complete?"manufacturing":cost?"common_missing_bill":"unresolved";
    if(!complete&&cost){
        result["min_known_us"]=cost;
        result["known_work_loss"]=double(work.us-cost)/cost;
    }
    if(exposure||lost){
        result["min_exposure_fraction"]=exposure;
        result["exposure_loss"]=lost-exposure;
    }
    if(v.returnDelay>0){
        result["min_estimated_startup_loss_fraction"]=returnDelay;
        result["estimated_startup_loss_fraction"]=v.returnDelay;
    }
    if(holding||items){
        result["min_holding_items"]=holding;
        result["holding_loss"]=delayLoss(items);
        result["holding_tiebreak"]=true;
    }
    return result;
}
Selection select(const vector<Candidate>& options,vector<size_t>* admissible){
    check(!options.empty(),fcc::tr("没有可供比较的完整布局","No complete layouts to compare"));
    Selection result;
    vector<size_t> order(options.size());
    iota(order.begin(),order.end(),0);
    auto excluded=[&](size_t id,size_t by,const char* why){
        if(admissible)result.excluded.emplace(id,std::pair{by,why});
        return true;
    };
    // A complete bill already includes the machines, towers and both sets
    // of modules. A cheaper, smaller plant must survive even if it moved a
    // purchase from belts to a tower. With incomparable prices, fewer
    // towers alone cannot justify any number of extra transport devices.
    if(!options.front().run.horizon&&options.front().machines&&ranges::all_of(options,[](const auto& v){
        return v.effort.unknown.empty()&&!v.effort.us;
    })){
        erase_if(order,[&](size_t id){
            auto& v=options[id];
            return ranges::any_of(options,[&](auto& other){
                return other.machines<=v.machines&&other.towers<=v.towers&&
                       other.infrastructure<=v.infrastructure&&other.serviceAtMost(v)&&
                       (other.machines<v.machines||other.towers<v.towers)&&
                       excluded(id,size_t(&other-options.data()),"equipment_count");
            });
        });
    }
    stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){
        auto key=[](auto& v){return tuple{v.body,v.effort.us,v.shape,v.holding,v.exposure,v.returnDelay,!v.effort.unknown.empty(),v.tieBreak()};};
        return key(options[a])<key(options[b]);
    });
    if(admissible)*admissible=order;
    auto& balance=result.balance;
    // Keep every physically admissible witness for observations. A static
    // comparison cannot establish dominance under actual scheduling.
    for(auto id:order){
        auto& v=options[id];
        balance.include(v.body,v.effort,v.holding,v.exposure,v.returnDelay);
        if(ranges::any_of(result.frontier,[&](auto i){return options[i].atMost(v);}))continue;
        // Equal-area, equal-work rows can arrive in either residual order.
        erase_if(result.frontier,[&](auto i){return v.atMost(options[i]);});
        result.frontier.push_back(id);
    }
    auto rank=[&](size_t id,bool useWork){
        auto& v=options[id];
        // Unpriced grades are a tie preference only, never a price proof.
        int64_t premium=0;
        if(!v.effort.unknown.empty())
            for(auto& [key,level,n]:v.effort.purchases)if(level>0)premium+=n;
        return tuple{balance.rank(v,false,useWork),!v.residual().empty(),premium,v.tieBreak()};
    };
    // First compare within a common residual bill. Across representatives
    // the price term cancels from neither side, so use only shared axes.
    map<string,size_t> leaders;
    for(auto id:result.frontier){
        auto [it,added]=leaders.emplace(options[id].residual(),id);
        if(!added&&rank(id,true)<rank(it->second,true))it->second=id;
    }
    result.winner=ranges::min_element(leaders,{},[&](const auto& kv){return rank(kv.second,false);})->second;
    return result;
}
} // namespace fcc::economy
