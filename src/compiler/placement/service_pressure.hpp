#pragma once
#include "placement/release.hpp"

namespace physical::services {

// Project installed surface assets back to their routing decisions. Use
// the actual padded coordinates of this board, never an entity's net name:
// two legs of the same material need not occupy the same resources.
struct Dependencies {
    struct Cell {int owner=-1,heat=0,power=0;};
    ChannelQuote plan;
    vector<Cell> cells;
    vector<vector<int>> legs;
    Dependencies(const Board& board,const FactoryState& s,const Routing& routes):
        cells(board.n),legs(routes.legs.size()){
        for(int j=0;j<int(legs.size());++j){
            auto& link=routes.legs[j];
            // A station still needs its endpoints. Underground interiors
            // do not consume surface space; only installed mouths count.
            for(int i=link.begin+1;i<link.end-1;++i){
                int u=board.index(s.assets.at(i).p);
                if(board.surface[u]!=i)continue;
                cells[u].owner=j;
                legs[j].push_back(u);
            }
        }
    }
    // The board already omits replaceable pipes and poles. Mark both
    // physical bridges and the less obvious case where a different region
    // can *serve* a load without ever joining its former pipe component.
    // This is a marginal opportunity, not a certificate of savings.
    void thermal(const Problem& p,const FactoryState& s,const Board& board,int radius){
        heating::ReachableHeat graph(p,s,board,radius);
        if(!graph.possible||graph.regions.size()<2)return;
        // Two selected components need not both be mandatory. A load
        // with two isolated border choices may still need another inlet.
        graph.select();
        if(ranges::count_if(graph.regions,[](auto& r){return r.selected;})<2)return;
        for(auto& path:legs)for(int u:path){
            int distinct[4],n=0;
            for(int v:graph.neighbours(u)){
                int c=graph.component[v];
                if(c>=0&&graph.regions[c].forced&&std::find(distinct,distinct+n,c)==distinct+n)
                    distinct[n++]=c;
            }
            cells[u].heat=max(0,n-1);
        }
        auto demand=heating::loads(p,s,radius);
        if(legs.size()>1){
            ReleaseGraph links(graph,cells);
            int budget=8*int(ceil(sqrt(double(legs.size()))));
            for(int c=0;c<int(graph.regions.size());++c){
                auto& r=graph.regions[c];
                if(!r.selected)continue;
                if(plan.labels>=budget){plan.unfinished=true;break;}
                vector<int> sources;
                for(int j=0;j<int(graph.regions.size());++j)
                    if(c!=j&&graph.regions[j].selected)sources.push_back(j);
                vector<vector<int>> clauses;
                for(int i:r.targets){
                    vector<int> sites;
                    demand[i].each(s,[&](Point q){
                        int node=links.at[board.index(q)];
                        if(node>=0)sites.push_back(node);
                    });
                    ranges::sort(sites);
                    sites.erase(unique(sites.begin(),sites.end()),sites.end());
                    if(!ranges::any_of(sites,[&](int j){return ranges::binary_search(sources,j);}))
                        clauses.push_back(move(sites));
                }
                links.propose(move(sources),move(clauses),plan,budget);
            }
        }
        if(graph.mandatory<2)return; // retain the original single-leg domain
        for(size_t i=0;i<demand.size();++i){
            auto& load=demand[i];
            if(load.watts<=0)continue;
            auto& sites=graph.options[i];
            int c=graph.component[sites.front()];
            if(!ranges::all_of(sites,[&](int u){return graph.component[u]==c;}))continue;
            load.each(s,[&](Point q){
                int u=board.index(q);
                if(cells[u].owner<0||int(s.machines.size())+1+board.surface[u]==load.entity)return;
                for(int v:graph.neighbours(u)){
                    int other=graph.component[v];
                    if(other>=0&&other!=c&&graph.regions[other].forced){
                        ++cells[u].heat;
                        break;
                    }
                }
            });
        }
    }
    // Compare covered loads at blocked and open origins of *the same*
    // installed pole type. Rectangle differences count a multi-tile load
    // once. Footprints requiring a second leg are not single-leg moves.
    void electrical(const Site& site){
        if(!site.freePosts()||site.posts.size()<2||site.loads.empty())return;
        auto& b=site.board;
        auto& s=site.s;
        set<string> seen;
        vector<int> gain(b.n);
        vector<pair<int,int>> blocked;
        for(auto [id,pos]:site.posts){
            if(site.pinned.contains(id))continue;
            auto& pole=site.type(id);
            if(!seen.insert(pole.name).second)continue;
            int cols=s.width-pole.size+1,rows=s.height-pole.size+1;
            fill(gain.begin(),gain.end(),0);
            for(auto& load:site.loads){
                auto [lo,hi]=load.sites(pole,cols,rows);
                if(lo.x>=hi.x||lo.y>=hi.y)continue;
                ++gain[b.index(lo)];++gain[b.index(hi)];
                --gain[b.index({lo.x,hi.y})];--gain[b.index({hi.x,lo.y})];
            }
            int best=0;
            blocked.clear();
            for(int y=0;y<rows;++y)for(int x=0;x<cols;++x){
                Point q{x,y};
                int u=b.index(q);
                gain[u]+=gain[u-1]+gain[u-b.w]-gain[u-b.w-1];
                if(!gain[u]||site.base.grid.excluded.contains(q))continue;
                // Replacing two posts by one also requires a valid root.
                if(site.posts.size()==2&&(gain[u]!=int(site.loads.size())||!site.entry(q,pole)))continue;
                int leg=-1;
                for(int j=0;j<pole.size&&leg!=-2;++j)for(int i=0;i<pole.size;++i){
                    int v=u+j*b.w+i;
                    if(!b.wall[v])continue;
                    int owner=cells[v].owner;
                    if(owner<0){leg=-2;break;}
                    leg=owner;
                }
                if(leg==-1)best=max(best,gain[u]);
                if(leg>=0)blocked.emplace_back(u,gain[u]);
            }
            for(auto [u,n]:blocked)if(n>best){
                // The whole footprint is one conjunction. Keep the original
                // single-leg pressure independent of multi-leg proposals.
                set<int> owners;
                vector<int> sites;
                for(int j=0;j<pole.size;++j)for(int i=0;i<pole.size;++i){
                    int v=u+j*b.w+i;
                    if(cells[v].owner>=0){owners.insert(cells[v].owner);sites.push_back(v);}
                }
                if(owners.size()>1)
                    plan.releases.push_back({{owners.begin(),owners.end()},move(sites)});
                else for(int v:sites)cells[v].power=max(cells[v].power,n-best);
            }
        }
    }
};

inline ChannelQuote hints(const Problem& p,const Trial& t,long long* heat=nullptr,long long* power=nullptr){
    ChannelQuote quote;
    if(t.routed.legs.empty())return quote;
    Site site(p,t);
    Dependencies map(site.board,t.s,t.routed);
    if(!site.pipe.empty())map.thermal(p,t.s,site.board,p.hw.thermal.at(site.pipe).radius);
    map.electrical(site);
    quote=move(map.plan);
    auto& releases=quote.releases;
    ranges::stable_sort(releases,[](auto& a,auto& b){
        if(a.jobs.size()!=b.jobs.size())return a.jobs.size()<b.jobs.size();
        return tie(a.jobs,a.cells)<tie(b.jobs,b.cells);
    });
    releases.erase(unique(releases.begin(),releases.end()),releases.end());
    quote.pressure.resize(map.legs.size());
    for(size_t j=0;j<map.legs.size();++j)for(int u:map.legs[j]){
        auto& c=map.cells[u];
        if(heat&&c.heat)++*heat;
        if(power&&c.power)++*power;
        if(c.heat||c.power)quote.pressure[j].emplace_back(u,c.heat+c.power);
    }
    return quote;
}
} // namespace physical::services
