#pragma once
#include "reuse.hpp"
#include "routing/thermal_balance.hpp"
#include "search/measure.hpp"

namespace physical::heating {

struct FacilityWork {
    ThermalWork thermal;
    Duration domain{},trees{},install{},balance{},review{};
    long long boards=0,regions=0,hits=0,trials=0,roots=0,pops=0,forks=0;
    long long leaves=0,coverage=0,installs=0,retained=0,balances=0,balanceHits=0,audits=0;
    void merge(const FacilityWork& b){
        thermal.merge(b.thermal);
        domain+=b.domain;trees+=b.trees;install+=b.install;balance+=b.balance;review+=b.review;
        boards+=b.boards;regions+=b.regions;hits+=b.hits;trials+=b.trials;roots+=b.roots;
        pops+=b.pops;forks+=b.forks;leaves+=b.leaves;coverage+=b.coverage;installs+=b.installs;
        retained+=b.retained;balances+=b.balances;balanceHits+=b.balanceHits;audits+=b.audits;
    }
    J report()const{
        return {{"thermal",thermal.report()},{"domain_us",micros(domain)},{"trees_us",micros(trees)},{"install_us",micros(install)},
                {"balance_us",micros(balance)},{"audit_us",micros(review)},
                {"boards",boards},{"regions",regions},{"region_hits",hits},{"logical_trees",trials},
                {"root_searches",roots},{"queue_pops",pops},{"prefix_splits",forks},
                {"leaf_tests",leaves},{"coverage_checks",coverage},{"installs",installs},
                {"retained_installs",retained},{"balance_requests",balances},
                {"balance_hits",balanceHits},{"audits",audits}};
    }
};

// Scoped to one fixed site. This caches an ordered geometric proposal,
// never a heat balance or a feasibility judgement. Keys are compared in
// full. Eviction affects computation only, never the number of probes.
struct RegionMemo {
    map<vector<int>,vector<int>> saved;
    size_t words=0;
    void remember(vector<int> key,const vector<int>& tree,size_t limit){
        size_t size=key.size()+tree.size();
        if(size>limit)return;
        if(words+size>limit){saved.clear();words=0;}
        saved.emplace(move(key),tree);
        words+=size;
    }
};

// Distances and predecessors use compact indices into one connected
// region. Preserve the old N,E,S,W order and strict distance relaxation.
// Local indices cannot escape this board except via a full region key.
struct TreeSearch {
    using Sites=vector<vector<int>>;
    struct State {vector<int> dist,parent,tree;};
    FacilityWork& work;
    bool reuse;
    vector<array<int,4>> edges;
    vector<int> gain,queue;
    vector<unsigned char> installed;
    Sites incident;
    vector<int> covered;

    TreeSearch(FacilityWork& stats,bool enabled,size_t n):
        work(stats),reuse(enabled),edges(n),gain(n),installed(n),incident(n){}

    void spread(State& s){
        for(size_t h=0;h<queue.size();++h){
            int u=queue[h];
            for(int v:edges[u])if(v>=0&&s.dist[v]>s.dist[u]+1){
                s.dist[v]=s.dist[u]+1;s.parent[v]=u;queue.push_back(v);
            }
        }
        work.pops+=queue.size();
        queue.clear();
    }
    void seed(State& s,int root){
        ++work.roots;
        s.dist.assign(edges.size(),INT_MAX);
        s.parent.resize(edges.size());
        s.tree.assign(1,root);
        s.dist[root]=0;queue.push_back(root);
        spread(s);
    }
    void prepare(const Sites& targets){
        for(auto& row:incident)row.clear();
        covered.assign(targets.size(),0);
        for(int i=0;i<int(targets.size());++i)
            for(int u:targets[i])incident[u].push_back(i);
    }
    // Invariant: covered[i] counts installed cells serving this load.
    // Only incident loads can lose their last service on a leaf deletion.
    void trim(vector<int>& tree){
        fill(covered.begin(),covered.end(),0);
        for(int u:tree){
            installed[u]=true;
            for(int i:incident[u])++covered[i];
        }
        for(auto it=tree.rbegin();it!=tree.rend();++it){
            int u=*it;
            if(u==tree.front()||ranges::count_if(edges[u],[&](int v){return v>=0&&installed[v];})!=1)continue;
            ++work.leaves;
            if(ranges::any_of(incident[u],[&](int i){++work.coverage;return covered[i]==1;}))continue;
            installed[u]=false;
            for(int i:incident[u])--covered[i];
        }
        erase_if(tree,[&](int u){return !installed[u];});
        for(int u:tree)installed[u]=false;
    }
    void extend(State& s,int u){
        while(s.dist[u]>0){
            s.tree.push_back(u);s.dist[u]=0;queue.push_back(u);u=s.parent[u];
        }
    }
    // Orders 0/2 and 1/3 differ only on equal-distance sites. Copy the
    // state *before* the first different attachment. Thereafter neither
    // branch can read the other's predecessor tree or pending queue.
    void run(const Sites& sites,int order,const State& start,State& s,State& alt,
             array<vector<int>,4>& result){
        s=start;
        bool split=false;
        auto choose=[&](State& state,const vector<int>& options,bool prefer){
            int best=options.front();
            for(int v:options){
                if(state.dist[v]<state.dist[best]||
                   (prefer&&state.dist[v]==state.dist[best]&&gain[v]>gain[best]))best=v;
            }
            return best;
        };
        for(size_t j=0;j<sites.size();++j){
            auto& options=sites[order%2?sites.size()-1-j:j];
            int u=choose(s,options,order>=2);
            if(reuse){
                int v=choose(split?alt:s,options,true);
                if(!split&&u!=v){alt=s;split=true;++work.forks;}
                if(split){
                    extend(alt,v);
                    if(j+1<sites.size())spread(alt);
                    else queue.clear();
                }
            }
            extend(s,u);
            if(j+1<sites.size())spread(s);
            else queue.clear();
        }
        trim(s.tree);
        result[order]=s.tree;
        if(reuse){
            if(split)trim(alt.tree);
            result[order+2]=split?alt.tree:s.tree;
        }
    }
};
} // namespace physical::heating
