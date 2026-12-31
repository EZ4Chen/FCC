#pragma once
#include "placement/services.hpp"

namespace physical::services {

// Only connected free cells may contract. A leg is a shared activation
// label, never an edge between two distant pieces of that leg.
struct ReleaseGraph {
    struct Node {int job=-1,cell=-1;vector<int> edges;};
    vector<Node> nodes;
    vector<int> at;
    ReleaseGraph()=default;
    template<class Cells>
    ReleaseGraph(const heating::ReachableHeat& graph,const Cells& cells):
        nodes(graph.regions.size()),at(graph.component){
        auto& b=graph.board;
        // Include enclosed pockets. Releasing a route may open their first
        // connection to a permitted border.
        for(int u=0;u<b.n;++u)if(!b.wall[u]&&at[u]<0){
            int id=int(nodes.size());nodes.emplace_back();
            vector<int> queue{u};at[u]=id;
            for(size_t k=0;k<queue.size();++k)for(int v:graph.neighbours(queue[k]))
                if(!b.wall[v]&&at[v]<0){at[v]=id;queue.push_back(v);}
        }
        int first=int(nodes.size());
        for(int u=0;u<b.n;++u)if(cells[u].owner>=0){
            at[u]=int(nodes.size());
            nodes.push_back({cells[u].owner,u,{}});
        }
        for(int i=first;i<int(nodes.size());++i)for(int v:graph.neighbours(nodes[i].cell)){
            int j=at[v];
            if(j<0||j>=i)continue;
            nodes[i].edges.push_back(j);nodes[j].edges.push_back(i);
        }
    }

    // OR over sites of one load, AND over all loads of a retired region.
    // Breadth first in distinct labels. For the first unsatisfied clause,
    // every completion must open a first blocked node seen from that side.
    // This cut is valid ONLY in the relaxed graph of this goal.
    struct Frontier {
        vector<int> sources;
        vector<vector<int>> loads;
        vector<vector<int>> queue{{}},minimal;
        set<vector<int>> seen{{}};
        size_t head=0;
        set<int> pending;
    };
    // Resume a partially expanded cut before consuming the next label.
    // Never store an entire product of the alternative site sets.
    bool advance(Frontier& f,ChannelQuote& out,int budget)const{
        auto& sources=f.sources;
        auto& loads=f.loads;
        if(sources.empty()||loads.empty())return true;
        vector<int> parent(nodes.size()),walk,targets;
        while(f.head<f.queue.size()||!f.pending.empty()){
            if(out.labels>=budget)return false;
            while(!f.pending.empty()){
                if(out.merges>=4LL*budget)return false;
                ++out.merges;
                int job=*f.pending.begin();f.pending.erase(f.pending.begin());
                auto next=f.queue[f.head-1];
                next.insert(lower_bound(next.begin(),next.end(),job),job);
                if(f.seen.insert(next).second)f.queue.push_back(move(next));
            }
            if(f.head==f.queue.size())break;
            auto jobs=f.queue[f.head++];
            if(ranges::any_of(f.minimal,[&](auto& m){
                ++out.subsetChecks;
                return ranges::includes(jobs,m);
            }))continue;
            ++out.labels;
            auto open=[&](int i){return nodes[i].job<0||ranges::binary_search(jobs,nodes[i].job);};
            fill(parent.begin(),parent.end(),-1);
            walk=sources;
            for(int i:sources)parent[i]=i;
            for(size_t i=0;i<walk.size();++i)for(int v:nodes[walk[i]].edges)
                if(parent[v]<0&&open(v)){parent[v]=walk[i];walk.push_back(v);}
            targets.clear();
            for(auto& sites:loads){
                int nearest=-1;
                for(int i:sites)if(parent[i]>=0){nearest=i;break;}
                if(nearest>=0){targets.push_back(nearest);continue;}
                walk.clear();
                set<int> cut;
                auto visit=[&](int i){
                    if(parent[i]!=-1)return;
                    parent[i]=-2;
                    if(open(i))walk.push_back(i);
                    else cut.insert(nodes[i].job);
                };
                for(int i:sites)visit(i);
                for(size_t i=0;i<walk.size();++i)for(int v:nodes[walk[i]].edges)visit(v);
                f.pending=move(cut);
                break;
            }
            if(targets.size()!=loads.size())continue;
            f.minimal.push_back(jobs);
            if(jobs.size()<2)continue;
            set<int> cells;
            for(int i:targets)while(parent[i]!=i){
                if(nodes[i].job>=0)cells.insert(nodes[i].cell);
                i=parent[i];
            }
            out.releases.push_back({move(jobs),{cells.begin(),cells.end()}});
        }
        return true;
    }
    void propose(vector<int> sources,vector<vector<int>> clauses,ChannelQuote& out,int budget)const{
        Frontier f{move(sources),move(clauses)};
        if(!advance(f,out,budget))out.unfinished=true;
    }
};
} // namespace physical::services
