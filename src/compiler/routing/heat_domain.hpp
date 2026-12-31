#pragma once
#include "routing/heat.hpp"
#include "routing/heat_trees.hpp"

namespace physical::heating {

// Fixed blocked cells, fixed pipe profile. Components use cardinal
// adjacency. Each demand has an independent set of legal heating sites,
// possibly spanning several components, including diagonal coverage.
struct ReachableHeat {
    const Board& board;
    vector<int> component;
    struct Region {vector<int> roots,cells,targets;bool forced=false,selected=false;};
    vector<Region> regions;
    vector<vector<int>> options;
    int mandatory=0;
    bool possible=true;
    auto neighbours(int i)const{
        return array{i-board.w,i+1,i+board.w,i-1};
    }
    ReachableHeat(const Problem& p,const FactoryState& s,const Board& b,int radius):
        board(b),component(b.n,-1){
        for(int d=0;d<4;++d)if(p.repeatAxis!=d%2)
            for(int lane=0;lane<s.lanes(d);++lane){
                int u=b.index(s.edge(d,lane));
                if(b.wall[u])continue;
                if(component[u]<0){
                    int c=int(regions.size());
                    auto& q=regions.emplace_back().cells;
                    q.push_back(u);component[u]=c;
                    for(size_t i=0;i<q.size();++i)for(int v:neighbours(q[i]))
                        if(!b.wall[v]&&component[v]<0){
                            component[v]=c;q.push_back(v);
                        }
                }
                regions[component[u]].roots.push_back(u);
            }
        for(auto& demand:loads(p,s,radius)){
            int id=int(options.size());
            auto& sites=options.emplace_back();
            int only=-1;
            demand.each(s,[&](Point q){
                int i=b.index(q),c=component[i];
                if(c<0)return;
                sites.push_back(i);
                auto& targets=regions[c].targets;
                if(targets.empty()||targets.back()!=id)targets.push_back(id);
                if(only==-1)only=c;
                else if(only!=c)only=-2;
            });
            if(sites.empty()){possible=false;return;}
            // A load with one possible component forces that component,
            // irrespective of placement order. Never apply across boards.
            if(only>=0){
                auto& r=regions[only];
                r.selected=true;
                if(demand.watts>0&&!r.forced){r.forced=true;++mandatory;}
            }
        }
    }
    // Completing the set cover is heuristic. Its size is NOT a lower bound.
    void select(){
        vector<bool> covered(options.size());
        auto mark=[&](const Region& r){for(int i:r.targets)covered[i]=true;};
        for(auto& r:regions)if(r.selected)mark(r);
        for(;;){
            int gain=0;Region* best=nullptr;
            for(auto& r:regions)if(!r.selected){
                int n=0;for(int i:r.targets)n+=!covered[i];
                if(n>gain){gain=n;best=&r;}
            }
            if(!best)break;
            best->selected=true;mark(*best);
        }
    }
    // Build one rooted tree per chosen region. Try alternate entry tiles
    // and terminal orders, sharing the already laid paths at zero cost.
    // These are proposals only. Recheck the actual adjacent pipe graph,
    // including incidental loops, with the steady-state solver.
    vector<vector<int>> assign(bool share)const{
        if(!possible)return {};
        vector<int> depth(board.n,-1),queue;
        // Two independent proposals. Nearness to a mandatory service
        // site can be more useful than nearness to a fresh border inlet.
        if(share)for(auto& sites:options){
            int c=component[sites.front()];
            if(regions[c].selected&&ranges::all_of(sites,[&](int u){return component[u]==c;}))
                for(int u:sites)if(depth[u]<0){depth[u]=0;queue.push_back(u);}
        }
        for(auto& r:regions)if(r.selected&&(!share||!r.forced))
            for(int root:r.roots)if(depth[root]<0){depth[root]=0;queue.push_back(root);}
        for(size_t i=0;i<queue.size();++i)for(int v:neighbours(queue[i]))
            if(component[v]>=0&&depth[v]<0){
                depth[v]=depth[queue[i]]+1;queue.push_back(v);
            }
        vector<vector<int>> assigned(regions.size());
        for(int i=0;i<int(options.size());++i){
            int best=-1;
            for(int u:options[i])if(depth[u]>=0){
                auto rank=[&](int v){return pair{depth[v],share?regions[component[v]].cells.size():size_t{}};};
                if(best<0||rank(u)<rank(best))best=u;
            }
            if(best<0)return vector<vector<int>>(regions.size());
            assigned[component[best]].push_back(i);
        }
        return assigned;
    }
    // Complete both global assignments on the current board before
    // considering any cached local tree. A single moved pole can join
    // components or reassign loads arbitrarily far from that pole.
    array<vector<Point>,2> rebuild(RegionMemo& memo,FacilityWork& work,bool reuse)const{
        array<vector<Point>,2> result;
        if(!possible)return result;
        Timer elapsed(&work.trees);
        auto first=assign(false),second=assign(true);
        vector<int> local(board.n,-1),gain(board.n);
        for(auto& sites:options)for(int u:sites)++gain[u];
        for(int c=0;c<int(regions.size());++c){
            auto& r=regions[c];
            if(first[c].empty()&&second[c].empty())continue;
            for(int i=0;i<int(r.cells.size());++i)local[r.cells[i]]=i;
            size_t probes=min(r.roots.size(),max(size_t(1),size_t(65536)/r.cells.size()));
            optional<TreeSearch> search;
            vector<TreeSearch::State> initial;
            TreeSearch::State scratch,s,alt;
            array<vector<int>,4> ordered;
            for(int mode:{0,1}){
                auto& ids=mode?second[c]:first[c];
                if(ids.empty())continue;
                ++work.regions;
                work.trials+=4*probes;
                TreeSearch::Sites targets;
                targets.reserve(ids.size());
                for(int id:ids){
                    auto& sites=targets.emplace_back();
                    for(int u:options[id])if(component[u]==c)sites.push_back(local[u]);
                }
                ranges::stable_sort(targets,{},&vector<int>::size);
                // Cells in BFS order fix local indices and adjacency.
                // Include even unassigned loads' contribution to gain.
                vector<int> key;
                if(reuse){
                    key.push_back(board.w);
                    auto append=[&](const vector<int>& v){
                        key.push_back(int(v.size()));key.insert(key.end(),v.begin(),v.end());
                    };
                    append(r.cells);append(r.roots);
                    for(int u:r.cells)key.push_back(gain[u]);
                    for(auto& sites:targets)append(sites);
                    if(auto hit=memo.saved.find(key);hit!=memo.saved.end()){
                        ++work.hits;
                        for(int i:hit->second)result[mode].push_back(board.point(r.cells[i]));
                        continue;
                    }
                }
                if(!search){
                    auto& solver=search.emplace(work,reuse,r.cells.size());
                    for(int i=0;i<int(r.cells.size());++i){
                        int u=r.cells[i];
                        solver.gain[i]=gain[u];
                        int d=0;
                        for(int v:neighbours(u))solver.edges[i][d++]=component[v]==c?local[v]:-1;
                    }
                    if(reuse)initial.resize(probes);
                }
                search->prepare(targets);
                vector<int> best;
                for(size_t k=0;k<probes;++k){
                    int root=local[r.roots[k*r.roots.size()/probes]];
                    auto& start=reuse?initial[k]:scratch;
                    for(int order=0;order<(reuse?2:4);++order){
                        if(!reuse||start.tree.empty())search->seed(start,root);
                        search->run(targets,order,start,s,alt,ordered);
                    }
                    // Commit in the original order even though evaluation
                    // paired 0 with 2 and 1 with 3. First equal size wins.
                    for(auto& tree:ordered)if(best.empty()||tree.size()<best.size())best=tree;
                }
                for(int i:best)result[mode].push_back(board.point(r.cells[i]));
                if(reuse)memo.remember(move(key),best,32ULL*board.n);
            }
        }
        return result;
    }
};
} // namespace physical::heating
