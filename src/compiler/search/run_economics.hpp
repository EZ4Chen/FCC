#pragma once
#include "routing/transit.hpp"

namespace physical {
// Only an edge-open rectangle is reported. Interior holes, pipes and
// inlet entities cannot be sold as land or used to satisfy max_area.
inline J siteUse(const Problem& p,const FactoryState& s,const Bounds& body){
    auto size=body.size();
    vector<unsigned char> used(size_t(size.x)*size.y);
    auto mark=[&](Point pos,Point extent){
        pos=pos-body.lo;
        for(int y=max(0,pos.y);y<min(size.y,pos.y+extent.y);++y)
            for(int x=max(0,pos.x);x<min(size.x,pos.x+extent.x);++x)used[size_t(y)*size.x+x]=1;
    };
    for(int i=0;i<int(s.machines.size());++i){
        auto& m=s.machines[i];
        mark(m.origin,p.module(i).extent(m.turn));
    }
    for(auto& a:s.assets){
        int n=p.hw.side(a.name);
        mark(a.p,{n,n});
        if(a.branchSide)mark(a.other(),{1,1});
        if(p.hw.twoTiles(a.name))mark(secondCell(a.p,a.dir),{1,1});
    }
    auto result=fcc::economy::spaceUse(size.x,size.y,used);
    result["price_mode"]=p.landMode;
    result["seconds_per_tile"]=p.landPrice;
    return result;
}
inline J runEconomics(const Problem& p,const FactoryState& s,const Bounds& body,
                      const TransitCost& transit,const J& metrics){
    using namespace fcc::economy;
    ServiceGraph graph;
    graph.supply=p.external;
    for(auto& [k,q]:p.orders)graph.outlets[k]=transit.delay(-1,k);
    graph.stages.resize(p.modules.size());
    vector<double> rates(p.modules.size());
    for(int i=0;i<int(s.machines.size());++i){
        auto& m=s.machines[i];
        auto group=p.owner[i];
        rates[group]+=m.load;
        graph.stages[group].cycle+=m.load/m.capacity(p.module(i));
    }
    bool fluid=false;
    for(int i=0;i<int(p.modules.size());++i){
        auto& st=graph.stages[i];
        if(rates[i]>0)st.cycle/=rates[i];
        for(auto& pin:p.modules[i].pins){
            fluid|=pin.fluid;
            if(pin.amount<0)st.inputs[pin.key]=transit.delay(i,pin.key);
            if(pin.amount>0)st.outputs[pin.key]+=pin.amount*rates[i];
        }
    }
    J pools=metrics.contains("return_model")?metrics.at("return_model").at("pools"):J::array();
    auto forecast=graph.estimate(pools,p.productionHorizon);
    if(fluid||p.stochastic||(!s.growth.empty()&&pools.empty()))forecast["complete"]=false;
    if(fluid)forecast["fluid_transit_unmeasured"]=true;
    double deficit=forecast.at("loss_fraction");
    auto bill=variablePurchases(p,s);
    for(auto& [part,n]:p.fixedPlant)bill[part]+=n;
    auto work=p.hw.construction.evaluate(bill);
    // Milli-items represent the flow-weighted mean, not an initial stock
    // or a second charge for the time spent filling the conveyor.
    Bill stock;
    for(auto& [k,q]:transit.pipeline)if(q>0){
        auto n=llround(q*1000);
        if(n>0)stock[{p.prototype(k),p.itemQuality(k)}]+=n;
    }
    auto holding=p.hw.construction.inventory(stock);
    double inFlight=holding.us/1e6;
    string residual=work.unknown;
    if(p.stockRecovery<1&&!holding.unknown.empty())
        residual=J::array({work.unknown,holding.unknown}).dump();
    return {{"horizon",p.productionHorizon},{"manufacturing_seconds",work.us/1e6},
            {"residual",residual},{"site",siteUse(p,s,body)},{"land_seconds",body.area()*p.landPrice},
            {"inventory_seconds",inFlight},{"inventory_recovery",p.stockRecovery},
            {"inventory_recovered_seconds",inFlight*p.stockRecovery},{"inventory_loss_seconds",inFlight*(1-p.stockRecovery)},
            {"inventory_complete",holding.unknown.empty()},{"loss_fraction",deficit},{"forecast",move(forecast)}};
}
}
