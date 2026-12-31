#include "placement/transport.hpp"
#include <numeric>

namespace physical {
namespace {
using Status=CapacityFlow::Projection;
using Edge=CapacityFlow::Edge;
using Work=CapacityFlow::Work;
using Coeff=std::map<int,double>;
constexpr double roundoff=64*std::numeric_limits<double>::epsilon();

struct Components {
    std::vector<int> rep;
    explicit Components(int n):rep(n,-1){}
    int root(int u){return rep[u]<0?u:rep[u]=root(rep[u]);}
    bool join(int a,int b){
        a=root(a);b=root(b);
        if(a==b)return false;
        if(rep[a]>rep[b])std::swap(a,b);
        rep[a]+=rep[b];rep[b]=a;
        return true;
    }
};

// Sparse dictionary: diagonal*x_basic = rhs - a*x_nonbasic. The initial
// zero objective is dual feasible, so restore primal feasibility first.
// Then maximise the common positive fraction. Bland's order breaks ties.
// Tolerances are for scaled pivots only; audit the actual rates separately.
struct Dictionary {
    struct Row {
        int basic;
        double rhs;
        Coeff a;
        double diagonal=1.;
        // Delay division until extraction. Divide by powers of two only,
        // so a cancellation at the zero-support boundary stays exact for
        // representable products. A row never needs a dense tableau.
        void normalize(){
            double largest=std::max(diagonal,std::abs(rhs));
            for(auto [j,x]:a)largest=std::max(largest,std::abs(x));
            if(!(diagonal>0)||!std::isfinite(largest)){diagonal=0;return;}
            double scale=std::scalbn(1.,std::ilogb(largest));
            diagonal/=scale;rhs/=scale;
            for(auto& [_,v]:a)v/=scale;
        }
        void substitute(const Row& pivot,int in){
            auto it=a.find(in);
            if(it==a.end())return;
            double q=it->second;
            a.erase(it);
            rhs=rhs*pivot.diagonal-q*pivot.rhs;
            diagonal*=pivot.diagonal;
            for(auto& [_,x]:a)x*=pivot.diagonal;
            for(auto [j,v]:pivot.a){
                auto& x=a[j];
                double product=q*v;
                x-=product;
                if(std::abs(x)<=roundoff*std::abs(product))a.erase(j);
            }
            normalize();
        }
    };
    std::vector<Row> rows;
    Work& work;
    bool finite=true;
    int next;
    explicit Dictionary(Work& w,int columns):work(w),next(columns){}
    void add(Coeff a,double b){
        double scale=std::abs(b);
        for(auto [_,q]:a)scale=std::max(scale,std::abs(q));
        if(!std::isfinite(scale)){finite=false;return;}
        if(!scale)return;
        scale=std::scalbn(1.,std::ilogb(scale));
        for(auto& [_,q]:a)q/=scale;
        rows.push_back({next++,b/scale,std::move(a)});
    }
    Status solve(std::vector<double>& solution){
        if(!finite)return Status::Unresolved;
        ++work.blocks;
        Row cost{-1,0,{}};
        auto pivot=[&](Row& out,int in){
            ++work.pivots;
            double scale=out.a.at(in);
            out.a.erase(in);
            out.a.emplace(out.basic,out.diagonal);
            out.basic=in;
            out.diagonal=std::abs(scale);
            if(scale<0){
                out.rhs=-out.rhs;
                for(auto& [j,q]:out.a)q=-q;
            }
            out.normalize();
            if(!(out.diagonal>0))return false;
            for(auto& row:rows)if(&row!=&out){
                row.substitute(out,in);
                if(!(row.diagonal>0))return false;
            }
            cost.substitute(out,in);
            return cost.diagonal>0;
        };
        for(;;){
            Row* out=nullptr;
            for(auto& r:rows)if(r.rhs < -roundoff*r.diagonal&&(!out||r.basic<out->basic))out=&r;
            if(!out)break;
            auto it=std::find_if(out->a.begin(),out->a.end(),[](auto& t){return t.second < -roundoff;});
            if(it==out->a.end()){
                for(auto [_,v]:out->a)if(v<0)return Status::Unresolved;
                return Status::Infeasible;
            }
            if(!pivot(*out,it->first))return Status::Unresolved;
        }
        // Column zero is lambda. It may have entered during phase one.
        cost.a[0]=-1;
        for(auto& r:rows)if(!r.basic)cost.substitute(r,0);
        for(;;){
            auto it=std::find_if(cost.a.begin(),cost.a.end(),[](auto& t){return t.second < -roundoff;});
            if(it==cost.a.end())break;
            int in=it->first;
            Row* out=nullptr;
            double ratio=0;
            for(auto& r:rows){
                auto p=r.a.find(in);
                if(p==r.a.end()||p->second<=roundoff)continue;
                double bound=std::max(0.,r.rhs)/p->second;
                if(!out||bound<ratio||(bound==ratio&&r.basic<out->basic)){
                    out=&r;ratio=bound;
                }
            }
            if(!out||!pivot(*out,in))return Status::Unresolved;
        }
        for(auto& r:rows)if(r.basic<int(solution.size()))solution[r.basic]=r.rhs/r.diagonal;
        if(!std::isfinite(cost.rhs)||!(cost.diagonal>0)||cost.rhs< -roundoff*cost.diagonal)return Status::Unresolved;
        if(!std::isfinite(solution[0])||solution[0]<0)return Status::Unresolved;
        return solution[0]>0?Status::Feasible:Status::Infeasible;
    }
};

struct Constraint {
    Coeff motion;
    // Motion coefficients use physical units. The RHS and the strict
    // service fraction use the local unit of this row.
    double bound,scale,unit;
    bool equality,strict;
    bool satisfied()const{
        if(!std::isfinite(bound)||!std::isfinite(scale))return false;
        if(strict)return bound>0;
        const double tolerance=scale*1.e-12;
        return equality?std::abs(bound)<=tolerance:bound>=-tolerance;
    }
};
struct Link {
    Edge e;
    int to;
    Coeff motion;
    double scale;
    bool required=false;
};
struct Block {
    std::vector<int> columns;
    std::vector<const Constraint*> rows;
    bool solve=false;
};
} // namespace

CapacityFlow::Projection CapacityFlow::project(const std::vector<Limit>& limits,
                                              const std::vector<Edge>& positive,Work* stats){
    // The current max flow already satisfies conservation. Work only on
    // its affine hull, never on a fixed list of producer / consumer paths.
    Work local;
    auto& work=stats?*stats:local;
    auto terms=[&](const Limit& rule,auto value){
        double unit=0.;
        for(auto [e,_]:rule.terms)unit=std::max(value(e),unit);
        if(!unit)unit=1.;
        double lhs=std::max(0.,-rule.bound/unit),rhs=std::max(0.,rule.bound/unit);
        for(auto [edge,q]:rule.terms){
            double term=q*(value(edge)/unit);
            if(term>=0)lhs+=term;
            else rhs-=term;
        }
        return Constraint{{},rhs-lhs,std::min(lhs,rhs),unit,rule.equality,false};
    };
    auto valid=[&](auto value){
        for(auto& rule:limits)if(!terms(rule,value).satisfied())return false;
        for(auto e:positive)if(!(value(e)>0))return false;
        return true;
    };
    if(valid([&](Edge e){return amount(e);}))return Status::Feasible;
    int n=int(graph.size());
    Components forest(n);
    std::vector<Link> links;
    std::vector<std::vector<int>> ids(n),tree(n);
    std::vector<int> chords;
    for(int i=0;i<n;++i)ids[i].resize(graph[i].size());
    auto include=[&](Edge e){
        auto& arc=graph.at(e.from).at(e.index);
        auto& id=ids[e.from][e.index];
        if(id||e.from==source||e.from==sink||arc.to==source||arc.to==sink)return;
        id=int(links.size())+1;
        ids[arc.to][arc.back]=-id;
        double current=amount(e);
        // Scale by physical capacity, never by a tiny residual left by
        // the augmenting-path order (possibly one ulp of the total).
        links.push_back({e,arc.to,{},current+arc.room});
        if(forest.join(e.from,arc.to)){
            tree[e.from].push_back(id);
            tree[arc.to].push_back(-id);
        }else chords.push_back(id);
    };
    // Give a required edge its physical orientation even when its tail
    // has a larger id. A reverse residual is never another physical link.
    for(auto e:positive){
        include(e);
        int id=ids[e.from][e.index];
        if(id>0)links[id-1].required=true;
        else if(id<0)return Status::Unresolved;
        else if(!(amount(e)>0))return Status::Infeasible;
    }
    for(int i=0;i<n;++i)for(int j=0;j<int(graph[i].size());++j)include({i,j});
    if(chords.empty())return Status::Infeasible;
    work.cycles+=chords.size();

    // One circulation per non-tree edge. Walk just the two paths to the
    // lowest common ancestor. Bridges have no terms and cost no LP rows.
    std::vector<int> depth(n,-1),up(n),pending;
    for(int i=0;i<n;++i)if(depth[i]<0){
        depth[i]=0;pending={i};
        for(size_t j=0;j<pending.size();++j){
            int u=pending[j];
            for(int id:tree[u]){
                auto& link=links[std::abs(id)-1];
                int v=id>0?link.to:link.e.from;
                if(depth[v]>=0)continue;
                up[v]=id;depth[v]=depth[u]+1;
                pending.push_back(v);
            }
        }
    }
    int rank=int(chords.size());
    Components depends(rank);
    std::vector<double> scale(rank,std::numeric_limits<double>::infinity());
    for(int j=0;j<rank;++j){
        double traffic=0;
        auto visit=[&](Link& link,int sign){
            if(!link.motion.empty())depends.join(j,link.motion.begin()->first);
            link.motion.emplace(j,sign);
            if(link.scale>0)scale[j]=std::min(scale[j],link.scale);
            traffic=std::max(traffic,amount(link.e));
        };
        auto& chord=links[chords[j]-1];
        visit(chord,1);
        int a=chord.e.from,b=chord.to;
        while(a!=b){
            bool left=depth[a]>=depth[b];
            int& u=left?a:b;
            int id=up[u];
            auto& link=links[std::abs(id)-1];
            visit(link,(id>0)==left?1:-1);
            u=id>0?link.e.from:link.to;
        }
        if(traffic>0)scale[j]=std::min(scale[j],traffic);
        if(!std::isfinite(scale[j]))scale[j]=1.;
    }

    std::vector<Constraint> conditions;
    for(auto& limit:limits){
        auto row=terms(limit,[&](Edge e){return amount(e);});
        for(auto [edge,q]:limit.terms){
            int id=ids[edge.from][edge.index];
            if(id)for(auto [j,v]:links[std::abs(id)-1].motion)
                row.motion[j]+=(id>0?q:-q)*v;
        }
        std::erase_if(row.motion,[](auto& entry){return !entry.second;});
        for(auto [j,_]:row.motion)depends.join(j,row.motion.begin()->first);
        conditions.push_back(std::move(row));
    }
    for(auto& link:links){
        auto e=link.e;
        double available=graph[e.from][e.index].room,q=amount(e);
        if(link.motion.empty()){
            if(link.required&&!(q>0))return Status::Infeasible;
            continue;
        }

        double service=q;
        for(auto [j,_]:link.motion)service=std::max(service,scale[j]);
        conditions.push_back({link.motion,available/service,(q+available)/service,service,false,false});
        auto& row=conditions.emplace_back(Constraint{link.motion,q/service,1.,service,false,link.required});
        for(auto& [_,v]:row.motion)v=-v;
    }
    std::map<int,Block> blocks;
    for(int j=0;j<rank;++j)blocks[depends.root(j)].columns.push_back(j);
    for(auto& row:conditions){
        if(!std::isfinite(row.bound)||!std::isfinite(row.scale))return Status::Unresolved;
        if(row.motion.empty()){
            if(!row.satisfied())return Status::Infeasible;
            continue;
        }
        auto& b=blocks[depends.root(row.motion.begin()->first)];
        b.rows.push_back(&row);
        b.solve|=!row.satisfied();
    }

    std::vector<int> index(rank);
    std::vector<double> shift(rank);
    for(auto& [_,b]:blocks)if(b.solve){
        int columns=1;
        for(int j:b.columns){index[j]=columns;columns+=2;}
        Dictionary lp(work,columns);
        lp.add({{0,1.}},1.);
        for(auto* row:b.rows){
            Coeff a;
            for(auto [j,q]:row->motion){
                a[index[j]]=q*(scale[j]/row->unit);
                a[index[j]+1]=-q*(scale[j]/row->unit);
            }
            if(row->strict)a[0]=row->scale;
            if(row->equality){
                auto other=a;
                for(auto& [col,q]:other)q=-q;
                lp.add(std::move(other),-row->bound);
            }
            lp.add(std::move(a),row->bound);
        }
        std::vector<double> x(columns);
        auto result=lp.solve(x);
        if(result!=Status::Feasible)return result;
        for(int j:b.columns)shift[j]=scale[j]*(x[index[j]]-x[index[j]+1]);
    }
    // Validate on physical capacities and the original equations before
    // committing any new rate. A failed numerical audit proves no cut.
    std::vector<double> flow,capacity,in(n),out(n);
    for(auto& link:links){
        auto e=link.e;
        double change=0,magnitude=0;
        for(auto [j,q]:link.motion){
            change+=q*shift[j];
            magnitude+=std::abs(q*shift[j]);
        }
        double before=amount(e),cap=before+graph[e.from][e.index].room,after=before+change;
        // A positive last bit produced by cancellation does not certify
        // positive support. This error scale shrinks with the local rates.
        if(link.required&&after>0&&after<=roundoff*magnitude)return Status::Unresolved;
        if(after<0&&fcc::rates::atMost(-change,before))after=0;
        if(!fcc::rates::atMost(after,cap))return Status::Unresolved;
        after=std::min(after,cap);
        flow.push_back(after);capacity.push_back(cap);
        in[e.from]+=before;out[e.from]+=after;
        in[link.to]+=after;out[link.to]+=before;
    }
    for(int i=0;i<n;++i)if(!fcc::rates::balanced(in[i],0.,out[i]))return Status::Unresolved;
    if(!valid([&](Edge e){
        int id=ids[e.from][e.index];
        return id? (id>0?flow[id-1]:capacity[-id-1]-flow[-id-1]):amount(e);
    }))return Status::Unresolved;
    for(size_t i=0;i<links.size();++i){
        auto e=links[i].e;
        auto& a=graph[e.from][e.index];
        graph[a.to][a.back].room=flow[i];
        a.room=capacity[i]-flow[i];
    }
    return Status::Feasible;
}
} // namespace physical
