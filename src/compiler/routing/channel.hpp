#pragma once
#include "../reuse.hpp"
#include <limits>
#include <vector>
#include <functional>
#include <string>
#include <stop_token>
// A grade is a real surface/underground prototype pair. Geometry and
// tariffs are independent of its rank in the permitted speed order.
struct ChannelRules {
    int layers,reach=0,padding=0;
    std::vector<int> span;
    // Integer edge estimates are for proposing paths only. A zero entry
    // denotes an unavailable quote and is never a free transition.
    bool quoted=false;
    std::vector<int> belt,mouth,bound;
    explicit ChannelRules(int count):layers(count),span(count+1),belt(count+1),mouth(count+1),bound(count+1){}
    // Standalone channel fixtures. Production supplies the measured grade table.
    ChannelRules():ChannelRules(4){span={0,5,7,9,11};reach=11;padding=14;}
    bool operator==(const ChannelRules&)const=default;
    bool canIndex(int cells)const{
        // Two axes per underground plane, plus the surface and mouth locks.
        return cells>0&&layers>0&&2LL*(1LL+layers)<=std::numeric_limits<int>::max()/cells;
    }
};
struct Request {
    int a,h,b,end,minLevel,maxLevel,axis,line,band;
    // An endpoint shared with a pickup or deposit belongs to the station.
    // Its local load need not be the load of the intervening route.
    int firstLevel=0,lastLevel=0;
    bool operator==(const Request&)const=default;
};
struct Step { int cell,dir,kind,level; };
// A row owns both pickup tiles. It may give up the surface between them by
// taking a complete tunnel on one available layer. A zero level stays above.
struct Crossing {
    int first,dir,length,minLevel,level=0;
    bool fixed=false;
    bool operator==(const Crossing& c)const{
        return first==c.first&&dir==c.dir&&length==c.length&&minLevel==c.minLevel&&level==c.level&&fixed==c.fixed;
    }
};
// Count actual graph searches, including failed paths, repricing and local
// branch negotiations. A reused path expands no states.
struct ChannelRelease {
    std::vector<int> jobs,cells;
    bool operator==(const ChannelRelease&)const=default;
};
struct ChannelWork {
    long long searches=0,expanded=0,splits=0;
    long long replayed=0,epochHits=0,epochReplayed=0;
    long long logical()const{return expanded+replayed;}
    // Included in the totals above, not an independent work allowance.
    long long cutChecks=0,cutExpansions=0;
    long long serviceSearches=0,serviceExpanded=0;
    long long labels=0,unfinished=0,groups=0,extensions=0,jointSearches=0,jointExpanded=0;
    long long merges=0,subsetChecks=0;
    ChannelRelease active;
    std::stop_token stop;
};
// The first negotiation sweep depends on the static board, then on the
// solutions of earlier requests in order. A changed resource invalidates all
// states whose straight jump or surface step could have inspected that cell.
// Later sweeps use a separate, board-local certificate of observed fees.
struct ChannelMemo {
    struct Connection {
        Request request{};
        std::vector<int> expanded;
        std::vector<Step> tiles;
        std::vector<int> resources;
    };
    int stride=0,mode=-1;
    bool guided=false;
    ChannelRules rules{0};
    std::vector<unsigned char> wall;
    std::vector<int> locks,openings;
    std::vector<Connection> prefix;
    ChannelWork work;
    long long lookups=0,reused=0,epochs=0,polished=0,skipped=0;
};
struct ChannelPath {std::vector<Step> tiles;std::vector<int> use;};
// These cells become available only in a priced exchange. Their pipe
// mouths and any displaced equipment are charged by the installation.
struct RouteAccess {
    std::vector<int> passages;
    std::vector<unsigned char> reversible;
};
// All costs here are installed costs, including resized underground pairs,
// power and controls. A negative bill means the layout could not close.
struct ChannelQuote {
    std::vector<ChannelRelease> releases;
    int labels=0;
    long long merges=0,subsetChecks=0;
    bool unfinished=false;
    int bill=-1,bodyArea=0;
    long long work=0;
    std::string unknown;
    std::vector<int> legs;
    // Surface positions occupied only when finishing the installation.
    std::vector<int> sites;
    // Optional surface pressure by routing job, in padded board coordinates.
    // A hint buys no priority during the original channel negotiation.
    std::vector<std::vector<std::pair<int,int>>> pressure;
};
// A nonnegative key identifies the leg which opened a reroute. The
// unmodified and tariff-polished installations each occur at most once.
inline constexpr int originalRoute=-2,tariffRoute=-1;
// Disjoint from the in-place walk's route indices. These trials never
// influence which paths are used for the next search request.
inline constexpr int independentRoute(int j){return originalRoute-1-j;}
using QuoteRoutes=std::function<ChannelQuote(const std::vector<ChannelPath>&,
                                             const std::vector<Crossing>&,int)>;
struct RouteExchange {
    int probes=0,quoted=0,blocked=0,accepted=0,concessions=0,saving=0;
    int before=-1,after=-1,rescued=0,rejectedCheaper=0,independent=0;
};
// Every request in jobs must cross the seam after this column (axis 0)
// or row (axis 1). A collective deficit has no mandatory tile or pair.
struct ChannelCut {
    int axis=-1,seam=0,required=0,available=0;
    std::vector<int> jobs;
    bool violated()const{return required>available;}
};
struct Congestion {
    // Best epoch, with one entry per overloaded physical resource.
    int job=-1,excess=-1,peak=0,initialExcess=-1;
    static constexpr int repairable=10;
    int rounds=0;
    // A forced collision proves a conflict on this fixed board only.
    // Stagnation describes a trend. Exhaustion has no infeasibility proof.
    int forcedResource=-1;
    // Two proven users of the same surface resource. Other participants
    // in the congested epoch need not have a mandatory claim.
    std::vector<int> witness;
    bool extended=false,stalled=false,workLimited=false,roundLimited=false;
    std::vector<int> jobs,resources;
    // One incidence list per resource in the same best epoch. A route
    // touching two congested cells does not merge all other participants.
    std::vector<std::vector<int>> claims;
    // History across epochs. Path hits identify the jobs involved and
    // deliberately do not stand in for the amount of excess occupation.
    int hits=0,overloaded=0,worst=0;
    std::vector<int> contention;
    ChannelCut cut;
};
int routeChannels(int w,int n,const unsigned char *wall,const int *locks,int m,
        Request *jobs,int count,int rounds,int discount,Step *steps,int capacity,int *ends,int *stats,
        Congestion* feedback,std::vector<Crossing>* crossings=nullptr,ChannelMemo* memo=nullptr,const int* guides=nullptr,
        const ChannelRules& rules=ChannelRules{},RouteExchange* exchange=nullptr,
        const QuoteRoutes& quote={},const RouteAccess* access=nullptr,ChannelWork* localWork=nullptr,
        const QuoteRoutes& facilities={});
