#pragma once
#include <fcc/language.hpp>
#include <fcc/model.hpp>

namespace fcc::probability {
// One product entry. All entries in the same normal or productivity
// completion use the same shared variate, but distinct independent rolls.
struct Moments {
    double mean=0, second=0;
    double variance()const{return max(0.,second-mean*mean);}
};
struct Draw {
    double low=0,high=0,extra=0,ignored=0;
    double independent=1,begin=0,end=1;
    double chance()const{return independent*(end-begin);}
    bool variable()const{return low!=high||extra!=0;}
    J encode()const{
        return {{"min",low},{"max",high},{"extra",extra},{"ignored",ignored},
                {"independent",independent},{"from",begin},{"to",end}};
    }
    static Draw read(const J& v){
        keys(v,{"min","max","extra","ignored","independent","from","to"},fcc::tr("随机产出","Random output"));
        Draw d{v.at("min"),v.at("max"),v.at("extra"),v.at("ignored"),
               v.at("independent"),v.at("from"),v.at("to")};
        ensure(d.high>=d.low&&d.low>=0&&d.high+d.extra>0&&isfinite(d.high)&&
               (d.low==d.high||(floor(d.low)==d.low&&floor(d.high)==d.high))&&
               d.extra>=0&&d.extra<1&&d.ignored>=0&&isfinite(d.ignored)&&
               d.independent>0&&d.independent<=1&&d.begin>=0&&d.end<=1&&d.end>d.begin,
               fcc::tr("随机产出范围或概率无效","Invalid random output range or probability"));
        return d;
    }
    // Conditional on both probability tests passing. A uniform integer
    // quantity is truncated at zero after deducting the catalyst allowance.
    Moments conditional(bool bonus)const{
        double cut=bonus?ignored:0;
        double a=low==high?low:max(low,floor(cut)+1);
        double n=max(0.,high-a+1),weight=n/(high-low+1);
        double avg=max(0.,(a+high)/2-cut);
        double mean=weight*avg;
        double second=weight*(avg*avg+max(0.,n*n-1)/12.);
        return {mean+extra,second+(2*mean+1)*extra};
    }
    Moments moments(bool bonus)const{
        auto m=conditional(bonus);
        return {m.mean*chance(),m.second*chance()};
    }
    double covariance(const Draw& other,bool bonus)const{
        double joint=independent*other.independent*max(0.,min(end,other.end)-max(begin,other.begin));
        return (joint-chance()*other.chance())*conditional(bonus).mean*other.conditional(bonus).mean;
    }
    template<class Random>
    double sample(bool bonus,double shared,Random& uniform)const{
        if(shared<begin||shared>=end||(independent<1&&uniform()>=independent))return 0.;
        double q=low==high?low:low+floor(uniform()*(high-low+1));
        return max(0.,q-(bonus?ignored:0))+(extra>0&&uniform()<extra);
    }
};
inline bool randomPin(const J& pin){return pin.contains("probability")||pin.value("variable_amount",false);}
inline vector<Draw> distribution(const J& pin,double bonus){
    vector<Draw> out;
    if(pin.contains("draws")){
        auto& rolls=pin.at("draws");
        ensure(rolls.is_array()&&!rolls.empty(),fcc::tr("缺少单次产出分布","Missing per-craft output distribution"));
        for(auto& v:rolls)out.push_back(Draw::read(v));
    }else{
        // A production IR may declare a single independent fixed lot.
        ensure(!pin.value("variable_amount",false),fcc::tr("随机数量必须提供完整产出分布 ","Random quantities need a complete output distribution for ")+str(pin.at("net")));
        double p=pin.value("probability",1.),exempt=pin.value("exempt",0.)/p;
        double lot=exempt+(pin.at("amount").get<double>()/p-exempt)/(1.+bonus);
        out.push_back({lot,lot,0.,exempt,p});
    }
    return out;
}
// Extremes must be possible on a single shared roll. Disjoint intervals
// cannot be added together, even for two entries of the same product.
inline pair<double,double> limits(const vector<Draw>& draws,bool bonus){
    set<double> cuts={0.};
    for(auto& d:draws){cuts.insert(d.begin);if(d.end<1.)cuts.insert(d.end);}
    double minimum=numeric_limits<double>::infinity(),maximum=0;
    for(auto point:cuts){
        double lo=0,hi=0;
        for(auto& d:draws)if(point>=d.begin&&point<d.end){
            double exempt=bonus?d.ignored:0;
            if(d.independent==1.)lo+=max(0.,d.low-exempt);
            hi+=max(0.,d.high-exempt)+(d.extra>0);
        }
        minimum=min(minimum,lo);
        maximum=max(maximum,hi);
    }
    return {minimum,maximum};
}
inline double peakBatch(const J& pin,double bonus){
    auto draws=distribution(pin,bonus);
    return limits(draws,false).second+ceil(bonus-1.e-10)*limits(draws,true).second;
}
inline void validate(const J& pin,double bonus){
    auto draws=distribution(pin,bonus);
    bool variable=false;
    double base=0.,productive=0.;
    for(auto& d:draws){
        base+=d.moments(false).mean;
        productive+=d.moments(true).mean;
        variable|=d.variable()||(draws.size()>1&&d.chance()<1);
    }
    auto same=[](double x,double y){return abs(x-y)<=1.e-9*max({1.e-12,abs(x),abs(y)});};
    ensure(same(base+bonus*productive,pin.at("amount"))&&
           same(max(0.,base-productive),pin.value("exempt",0.))&&
           same(draws.size()==1?draws.front().chance():1.,pin.value("probability",1.))&&
           variable==pin.value("variable_amount",false),fcc::tr("单次分布与量化产量或概率不符 ","Per-craft distribution disagrees with planned output or probability for ")+str(pin.at("net")));
}

constexpr double standard=.99999;
inline double reliability(const J& ir){
    auto target=ir.value("reliability",standard);
    ensure(target>0&&target<1,fcc::tr("冷启动成功概率必须大于 0 且小于 100%","Cold start probability must be greater than 0 and less than 100%"));
    return target;
}
// Exact binomial tail. Sum away from the mode to avoid underflow, using
// the upper tail when the requested quantile is below the mean wait.
inline double success(int n,int lots,double p){
    if(n<lots)return 0.;
    if(lots==1)return -expm1(n*log1p(-p));
    bool upper=n*p<lots;
    int k=upper?lots:lots-1;
    double term=exp(lgamma(n+1.)-lgamma(k+1.)-lgamma(n-k+1.)+k*log(p)+(n-k)*log1p(-p));
    double sum=term;
    while(upper?k<n:k>0){
        term*=upper?(n-k)*p/((k+1.)*(1.-p)):k*(1.-p)/((n-k+1.)*p);
        if(sum+term==sum)break;
        sum+=term;
        k+=upper?1:-1;
    }
    return clamp(upper?sum:1.-sum,0.,1.);
}
inline int startupRolls(int lots,double p,double target){
    ensure(lots>0&&p>0&&p<1&&target>0&&target<1,fcc::tr("概率启动参数无效","Invalid parameters for a probabilistic start"));
    int lo=lots-1,hi=1000000000;
    ensure(success(hi,lots,p)>=target,fcc::tr("概率启动所需缓冲超过可计量范围","Required startup buffer exceeds the supported range"));
    while(lo+1<hi){
        int mid=lo+(hi-lo)/2;
        if(success(mid,lots,p)>=target)hi=mid;else lo=mid;
    }
    return hi;
}
inline void sizeBuffer(J& fill,double target){
    int lots=fill.at("successes");
    double chance=fill.at("chance");
    int n=startupRolls(lots,chance,target);
    double space=n*fill.at("per_roll").get<double>();
    ensure(space>=1&&space<=1.e9,fcc::tr("概率启动缓冲过大","The startup buffer for random outputs is too large"));
    fill["rolls"]=n;
    fill["required"]=int(space);
    fill["target"]=target;
    fill["success"]=success(n,lots,chance);
}
}
