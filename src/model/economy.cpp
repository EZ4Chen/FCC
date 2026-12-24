#include <fcc/language.hpp>
#include <fcc/economy.hpp>
#include <cmath>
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
        check((name.starts_with("item/")||name.starts_with("fluid/"))&&name.size()<=1024&&
              isfinite(q)&&q>0&&q<=1e12,fcc::tr("采集配方的物料或数量无效","Invalid material or quantity in an acquisition recipe"));
        rows.emplace(name,q);
    }
    return rows;
}
struct Process {
    string name,device;
    Amounts in,out;
    double seconds;
};
struct Usage {
    double seconds=0;
    Amounts raw;
    map<string,double> steps;
};

// For net products A, work c and demand b, minimize c*x subject to
// A*x >= b and x >= 0. Surplus is allowed, not credited a second time.
// The dual maximizes b*y with A' y <= c. It starts feasible at zero,
// including zero-time recipes. Nonbasic slack prices recover process runs.
class Program {
    vector<const Process*> rows;
    map<string,int> products;
    vector<int> basic,freeId;
    vector<double> table,rhs,reward,units;
    int n=0,m=0;
    double* row(int i){return table.data()+size_t(i)*n;}
    static constexpr double eps=1e-10;
    void pivot(int i,int j){
        auto* p=row(i);
        double inv=1/p[j];
        p[j]=1;
        for(int l=0;l<n;++l)p[l]*=inv;
        rhs[i]*=inv;
        auto update=[&](double* target,double scale){
            target[j]=0;
            for(int l=0;l<n;++l)target[l]-=scale*p[l];
        };
        for(int k=0;k<m;++k)if(k!=i){
            auto* r=row(k);
            if(abs(r[j])<=1e-14)continue;
            rhs[k]=max(0.,rhs[k]-r[j]*rhs[i]);
            update(r,r[j]);
        }
        update(reward.data(),reward[j]);
        swap(basic[i],freeId[j]);
    }
    void optimize(){
        // Switch to Bland's ordering for degenerate bases.
        for(int step=0;step<32*(n+m)+256;++step){
            const bool bland=step>=2*(n+m);
            int j=-1;
            for(int l=0;l<n;++l)if(reward[l]>eps&&(j<0||
                    (bland?freeId[l]<freeId[j]:reward[l]>reward[j])))j=l;
            if(j<0)return;
            int i=-1;
            double ratio=0;
            for(int k=0;k<m;++k)if(row(k)[j]>eps){
                double q=rhs[k]/row(k)[j];
                if(i<0||q<ratio||(q==ratio&&basic[k]<basic[i])){i=k;ratio=q;}
            }
            check(i>=0,fcc::tr("采集配方无法满足建造清单","Acquisition recipes cannot satisfy the construction list"));
            pivot(i,j);
        }
        throw invalid_argument(fcc::tr("采集工时求解未收敛","Acquisition time solver did not converge"));
    }
    // In the final dictionary a column for a nonbasic process slack
    // is a column of the inverse basis. Use it once on the residuals of
    // both binding systems (prices and runs), evaluated in original units.
    void refineBasis(const Amounts& demand){
        vector<double> balance(n),cost(n);
        for(auto& [key,q]:demand)balance[products.at(key)]=q;
        vector<double> price(n);
        for(int i=0;i<m;++i)if(basic[i]<n)price[basic[i]]=rhs[i]*units[basic[i]];
        for(int j=0;j<n;++j)if(freeId[j]>=n){
            auto& p=*rows[freeId[j]-n];
            cost[j]=p.seconds;
            auto account=[&](int k,double q){
                balance[k]+=q*reward[j];
                cost[j]-=q*price[k];
            };
            for(auto& [key,q]:p.out)if(auto t=products.find(key);t!=products.end())account(t->second,q);
            for(auto& [key,q]:p.in)account(products.at(key),-q);
        }
        for(int i=0;i<m;++i)if(basic[i]<n){
            double residual=balance[basic[i]]*units[basic[i]];
            for(int j=0;j<n;++j)if(freeId[j]>=n){
                reward[j]-=row(i)[j]*residual;
                rhs[i]+=row(i)[j]*cost[j];
            }
            rhs[i]=max(0.,rhs[i]);
        }
    }
public:
    Program(const vector<Process>& processes,const map<string,vector<int>>& makers,const Amounts& demand){
        // Backward slice only after forward reachability. A closed catalyst
        // loop cannot bootstrap itself merely by cancelling its inputs.
        vector<string> keys;
        auto add=[&](const string& key){
            if(products.emplace(key,int(keys.size())).second)keys.push_back(key);
        };
        for(auto& [key,_]:demand)add(key);
        vector<bool> seen(processes.size());
        for(size_t k=0;k<keys.size();++k){
            auto it=makers.find(keys[k]);
            if(it==makers.end())continue;
            for(auto id:it->second)if(!seen[id]){
                seen[id]=true;
                const auto& p=processes[id];
                rows.push_back(&p);
                for(auto& [key,_]:p.in)add(key);
            }
        }
        check(keys.size()<=4096&&rows.size()*keys.size()<=(4u<<20),fcc::tr("建造配方关联矩阵超过求解范围","Construction recipe matrix exceeds solver limits"));
        n=int(keys.size());m=int(rows.size());
        basic.resize(m);freeId.resize(n);
        iota(basic.begin(),basic.end(),n);
        iota(freeId.begin(),freeId.end(),0);
        table.resize(size_t(m)*n);rhs.resize(m);reward.resize(n);
        for(int i=0;i<m;++i){
            auto& p=*rows[i];
            rhs[i]=p.seconds;
            for(auto& [key,q]:p.out)if(auto t=products.find(key);t!=products.end())row(i)[t->second]=q;
            for(auto& [key,q]:p.in)row(i)[products.at(key)]-=q;
        }
        for(auto& [key,q]:demand)reward[products.at(key)]=q;
        // Scale each material and its demand together. Its reported
        // shadow price must be converted back to the original unit.
        units.assign(n,0.);
        for(int i=0;i<m;++i)for(int j=0;j<n;++j)units[j]=max(units[j],abs(row(i)[j]));
        for(int j=0;j<n;++j){
            units[j]=units[j]>0?1./units[j]:1.;
            reward[j]*=units[j];
        }
        for(int i=0;i<m;++i)for(int j=0;j<n;++j)row(i)[j]*=units[j];
        optimize();
        refineBasis(demand);
    }
    Usage verify(const Amounts& demand,bool details)const{
        Usage result;
        vector<double> net(n),scale(n);
        for(int j=0;j<n;++j)if(freeId[j]>=n&&reward[j]<0){
            auto& p=*rows[freeId[j]-n];
            double runs=-reward[j];
            result.seconds+=p.seconds*runs;
            if(details&&runs>eps){
                result.steps[p.name]+=runs;
                if(p.seconds>0)for(auto& [key,q]:p.out)result.raw[key]+=runs*q;
            }
            for(auto& [key,q]:p.out)if(auto it=products.find(key);it!=products.end()){
                net[it->second]+=runs*q;
                scale[it->second]+=runs*q;
            }
            for(auto& [key,q]:p.in)net[products.at(key)]-=runs*q;
        }
        // Certify both the resource balance and the recovered objective.
        vector<double> prices(n);
        for(int k=0;k<m;++k)if(basic[k]<n)prices[basic[k]]=rhs[k]*units[basic[k]];
        double dual=0;
        for(auto& [key,q]:demand){
            dual+=prices[products.at(key)]*q;
            net[products.at(key)]-=q;
        }
        for(auto* p:rows){
            double cost=p->seconds,value=0;
            for(auto& [key,q]:p->in)cost+=prices[products.at(key)]*q;
            for(auto& [key,q]:p->out)if(auto it=products.find(key);it!=products.end())value+=prices[it->second]*q;
            check(value<=cost+1e-7*(1+cost),fcc::tr("建造配方影子价格复核失败","Construction recipe shadow prices failed verification"));
        }
        for(int j=0;j<n;++j)check(net[j]>=-1e-7*(1+scale[j]),fcc::tr("建造清单物料平衡复核失败","Construction list material balance failed verification"));
        check(isfinite(result.seconds)&&result.seconds>=0&&result.seconds<9e9&&
              abs(dual-result.seconds)<=1e-7*(1+result.seconds),fcc::tr("采集工时最优性复核失败","Acquisition time failed optimality verification"));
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

struct Book::Catalog {
    map<string,pair<string,int>> placing;
    vector<Process> processes;
    map<string,vector<int>> makers;
    string planet;
    bool captured;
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
            if(p.contains("worlds")&&!p.at("worlds").value(planet,false))continue;
            auto seconds=p.value("seconds",0.);
            auto in=amounts(p.at("inputs")),out=amounts(p.at("outputs"));
            check(isfinite(seconds)&&seconds>=0&&seconds<=1e9&&(seconds>0||!in.empty()),
                  fcc::tr("采集工时或配方输入无效","Invalid acquisition time or recipe input"));
            if(!out.empty())processes.push_back({id,p.value("device",""),move(in),move(out),seconds});
        }
        // Mineable and pumpable local resources are the accounting
        // boundary. Expanding *through* a resource lets a zero-power-price
        // conversion cycle manufacture arbitrary ore or water for free.
        set<string> raw;
        for(auto& p:processes)if(p.seconds>0)for(auto& [key,_]:p.out)raw.insert(key);
        for(auto& p:processes)if(!p.seconds)
            erase_if(p.out,[&](auto& e){return raw.contains(e.first);});
        set<string> available;
        vector<bool> ready(processes.size());
        bool changed=true;
        while(changed){
            changed=false;
            for(int i=0;i<int(processes.size());++i)if(!ready[i]){
                auto& p=processes[i];
                if(!ranges::all_of(p.in,[&](auto& e){return available.contains(e.first);}))continue;
                ready[i]=true;
                for(auto& [key,q]:p.out){
                    if(auto it=p.in.find(key);it!=p.in.end()&&it->second>=q)continue;
                    makers[key].push_back(i);
                    changed|=available.insert(key).second;
                }
            }
        }
    }
    Estimate quote(const Bill& bill,bool details)const{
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
            string key="item/"+part.name;
            const char* reason=!captured?"no_catalog":part.entity?"no_placement":
                part.quality!="normal"?"quality":!makers.contains(key)?"no_supply":nullptr;
            if(reason){
                auto line=item(part,n);
                line["reason"]=reason;
                result.unknown.push_back(move(line));
            }else demand[key]+=double(n);
        }
        if(!result.unknown.empty())result.effort.unknown=result.unknown.dump();
        if(!demand.empty())result.usage=Program(processes,makers,demand).verify(demand,details);
        result.effort.us=llround(result.usage.seconds*1e6);
        return result;
    }
};

Book::Book(const Json& ir):data(make_shared<Catalog>(ir)){}
bool Book::captured()const{return data->captured;}
Effort Book::evaluate(const Bill& bill)const{return data->quote(bill,false).effort;}

// Keep the actual purchase counts separate from the known mining subtotal.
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
Json Book::describe(const Json& entities,size_t fixed,const Json& changes)const{
    check(entities.is_array()&&fixed<=entities.size(),fcc::tr("蓝图设备清单无效","Invalid blueprint equipment list"));
    Bill all,variable;
    for(size_t i=0;i<entities.size();++i){
        auto& entity=entities.at(i);
        auto add=[&](Bill& b){
            ++b[{entity.at("name").get<string>(),entity.value("quality","normal"),true}];
            if(entity.contains("items"))addModules(b,entity.at("items"));
        };
        add(all);
        if(i>=fixed)add(variable);
    }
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
        sources.push_back({{"source",p.name},{"device",p.device},{"runs",runs},{"seconds",runs*p.seconds}});
    }
    return {{"planet",data->planet},{"captured",data->captured},{"items",move(total.parts)},
            {"unpriced",move(total.unknown)},{"variable_unpriced",move(layout.unknown)},
            {"raw",total.usage.raw},{"sources",move(sources)},{"processes",total.usage.steps},
            {"total_us",total.effort.us},{"variable_us",layout.effort.us},{"sizing_saved_us",saving}};
}
Json Balance::report(int a,const Effort& work,double shape,double items,double lost)const{
    auto loss=get<0>(rank(a,work,shape,items,lost));
    Json result={{"min_body_area",area},{"min_variable_us",priced()?Json(cost):Json(nullptr)},
            {"comparable",comparable},{"area_loss",double(a-area)/area},
            {"cost_loss",priced()?Json(double(work.us-cost)/cost):Json(nullptr)},{"shape_loss",shape},{"max_loss",loss}};
    if(exposure||lost){
        result["min_exposure_fraction"]=exposure;
        result["exposure_loss"]=lost-exposure;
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
    // A complete bill already includes the machines, towers and both sets
    // of modules. A cheaper, smaller plant must survive even if it moved a
    // purchase from belts to a tower. With incomparable prices, fewer
    // towers alone cannot justify any number of extra transport devices.
    const auto& base=options.front().effort;
    if(options.front().machines&&ranges::any_of(options,[&](const auto& v){
        return !v.effort.comparable(base)||!v.effort.us;
    })){
        erase_if(order,[&](size_t id){
            auto& v=options[id];
            return ranges::any_of(options,[&](auto& other){
                return other.machines<=v.machines&&other.towers<=v.towers&&
                       other.infrastructure<=v.infrastructure&&other.serviceAtMost(v)&&
                       (other.machines<v.machines||other.towers<v.towers);
            });
        });
    }
    auto eligible=order;
    erase_if(order,[&](size_t id){
        auto& v=options[id];
        if(v.effort.purchases.empty()||(v.effort.unknown.empty()&&v.effort.us))return false;
        return ranges::any_of(eligible,[&](size_t other){
            auto& w=options[other];
            return w.body<=v.body&&w.serviceAtMost(v)&&w.effort.fewerPremium(v.effort);
        });
    });
    stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){
        auto key=[](auto& v){return tuple{v.body,v.effort.us,v.shape,v.holding,v.exposure,!v.effort.unknown.empty(),v.tieBreak()};};
        return key(options[a])<key(options[b]);
    });
    // The known subtotal of an incomplete bill is a lower bound. When a
    // fully priced installation already wins at that bound on both axes,
    // the missing price cannot affect either ideal or the recommendation.
    vector<size_t> full;
    erase_if(order,[&](size_t id){
        auto& v=options[id];
        if(v.effort.unknown.empty())full.push_back(id);
        else if(ranges::any_of(full,[&](auto i){
            return options[i].effort.us<=v.effort.us&&options[i].serviceAtMost(v);
        }))return true;
        result.balance.include(v.body,v.effort,v.holding,v.exposure);
        return false;
    });
    if(admissible)*admissible=order;
    auto& balance=result.balance;
    // A missing price removes the cost axis, not the other trade-offs.
    // In particular a compact installation can remain a useful parent
    // even if a different layout wins on in-flight stock.
    if(!balance.priced())stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){
        auto key=[](const auto& v){return tuple{v.body,v.shape,v.holding,v.exposure,!v.effort.unknown.empty(),v.tieBreak()};};
        return key(options[a])<key(options[b]);
    });
    auto rank=[&](size_t id){
        auto& v=options[id];
        return tuple{balance.rank(v.body,v.effort,v.shape,v.holding,v.exposure),
                     !balance.priced()&&!v.effort.unknown.empty(),v.tieBreak()};
    };
    for(auto id:order){
        auto& v=options[id];
        // Area order is monotone. A smaller plant dominates this one
        // only if its bill and its shape deviation are also no worse.
        if(ranges::any_of(result.frontier,[&](auto i){
            return (!balance.priced()||options[i].effort.us<=v.effort.us)&&options[i].serviceAtMost(v);
        }))continue;
        if(result.frontier.empty()||rank(id)<rank(result.winner))result.winner=id;
        result.frontier.push_back(id);
    }
    return result;
}
} // namespace fcc::economy
