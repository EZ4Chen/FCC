#pragma once
#include "search/arrangement.hpp"
#include "search/domain.hpp"

namespace physical {
// A path through the ordered row intervals is uniquely specified by the
// subset of its internal gaps. Counts, gaps and the other mapping choices
// have the same frozen parent. No installation is needed to visit a child.
struct PartitionDomain {
    struct Inlet {string key; int minimum;};
    vector<Inlet> inlets;
    vector<int> gaps;
    vector<Handoff> edges;
    vector<SiteKey> local;
    vector<Mapping::CoverSite> towers;
    bool preferGraph=false,reorder=false,rootPending=false;
    DecisionProduct product;
    Arrangement root;
    PartitionDomain(const Problem& p,const Arrangement& origin,const InletPlan::Ranges& ranges,
                    const vector<int>& boundaries,const SiteChoices& sites,const vector<Handoff>& handoffs,
                    const vector<Mapping::CoverSite>& covers={}){
        root.depth=p.limit;root.opposed=origin.opposed;root.gap=origin.gap;
        root.batchInputs=origin.batchInputs;root.expedited=origin.expedited;
        root.partition=origin.partition;
        if(!sites.empty()||!covers.empty()){
            root.depth=origin.depth;
            for(auto& [key,last]:sites){
                local.push_back(key);
                product.axis(last);
            }
            towers=covers;
            for(size_t i=0;i<towers.size();++i)product.axis(1);
            return;
        }
        root.partition.cuts.clear();root.partition.inlets.clear();
        if(p.limit>1)for(int id:boundaries){
            gaps.push_back(id);
            product.axis(1);
        }
        for(auto& [key,range]:ranges){
            // Rank zero means automatic. Distributed groups can also
            // explicitly realise the capacity minimum with equal shares.
            int minimum=max(1,InletPlan::minimum(p,key,p.maxTier)-int(!p.centralized));
            int upper=min(range.slots,gridLimit);
            if(minimum>=upper)continue;
            inlets.push_back({key,minimum});
            product.axis(upper-minimum);
        }
        if(!root.partition.handoffs&&!handoffs.empty()){
            set<int> incident;
            for(auto& edge:handoffs){
                auto& [key,from,to]=edge;
                for(int id:{from,to})preferGraph|=!incident.insert(id).second;
                edges.push_back(edge);product.axis(1);
            }
        }
        // The all-zero vector can be new when normalizing an already
        // split parent. Only skip it if that exact parent was tried.
        rootPending=!product.done()&&(origin.depth!=root.depth||
                    !origin.partition.cuts.empty()||!origin.partition.inlets.empty());
    }
    bool done()const{return product.done()&&!rootPending;}
    bool next(Arrangement& d){
        if(product.next())d=at(product.value);
        else if(rootPending){rootPending=false;d=root;}
        else return false;
        return true;
    }
    Arrangement at(const vector<size_t>& values)const{
        auto d=root;
        for(size_t i=0;i<local.size();++i)if(values[i]){
            auto& sites=reorder?d.partition.directOrder:d.partition.sites;
            int rank=int(values[i]);
            if(sites.contains(local[i])&&rank<=sites.at(local[i]))--rank;
            if(rank)sites[local[i]]=rank;
            else sites.erase(local[i]);
        }
        for(size_t i=0;i<towers.size();++i)if(values[local.size()+i]){
            auto [id,x,y]=towers[i];
            d.partition.avoid[id].insert({x,y});
        }
        for(size_t j=0;j<gaps.size();++j)if(values[j])d.partition.cuts.insert(gaps[j]);
        for(size_t i=0;i<inlets.size();++i)if(values[gaps.size()+i]){
            auto& [key,minimum]=inlets[i];
            d.partition.inlets[key]=minimum+int(values[gaps.size()+i]);
        }
        if(!edges.empty()){
            size_t start=gaps.size()+inlets.size();
            set<Handoff> selected;
            for(size_t i=0;i<edges.size();++i)if(values[start+i])selected.insert(edges[i]);
            if(!selected.empty()||!d.partition.directOrder.empty())bind(d,move(selected));
        }
        return d;
    }
    static void bind(Arrangement& d,set<Handoff> selected){
        auto& part=d.partition;
        part.handoffs=move(selected);
        part.directSink=-1;part.directKey.clear();part.released.clear();
        part.partial=false;part.offsets.clear();part.sites.clear();
    }
    static PartitionDomain permutations(const Problem& p,const Arrangement& origin,const SiteChoices& orders){
        PartitionDomain domain(p,origin,{},{},orders,{});
        domain.root.partition={};
        domain.root.depth=p.limit;
        domain.reorder=true;
        return domain;
    }
    // Each newly reached order exposes its own edge subset domain. Form
    // it before trying the complete graph, even if that graph cannot fit.
    static PartitionDomain reorderEdges(const Problem& p,Arrangement& d,SiteChoices* revealed=nullptr){
        SiteDomain order{d.partition.directOrder};
        vector<Handoff> edges;
        for(auto& [edge,_]:Netlist::contacts(p,order))edges.push_back(edge);
        d.partition.directOrder=move(order.used);
        if(revealed)*revealed=move(order.last);
        PartitionDomain subsets(p,d,{},{},{},edges);
        bind(d,{edges.begin(),edges.end()});
        return subsets;
    }
};
}
