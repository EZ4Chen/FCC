#pragma once
#include <vector>
#include <functional>
#include <string>
// A grade is a real surface/underground prototype pair. Geometry and
// tariffs are independent of its rank in the permitted speed order.
struct ChannelRules {
    // The integer-only DLL API has four fixed grades. The physical
    // compiler builds its own rules from the allowed prototype pairs.
    int layers=4,reach=11,padding=14;
    int span[33]={0,5,7,9,11};
    // Integer edge estimates are for proposing paths only. A zero entry
    // denotes an unavailable quote and is never a free transition.
    bool quoted=false;
    int belt[33]={},mouth[33]={},bound[33]={};
};
struct Request { int a,h,b,end,minLevel,maxLevel,axis,line,band; };
struct Step { int cell,dir,kind,level; };
// A row owns both pickup tiles. It may give up the surface between them by
// taking a complete tunnel on one available layer. A zero level stays above.
struct Crossing { int first,dir,length,minLevel,level=0; bool fixed=false; };
// The first negotiation sweep depends on the static board, then on the
// solutions of earlier requests in order. A changed resource invalidates all
// states whose straight jump or surface step could have inspected that cell.
// No parent cost survives a change to congestion prices in later sweeps.
struct ChannelMemo {
    struct Connection {
        Request request{};
        std::vector<int> expanded;
        std::vector<Step> tiles;
        std::vector<int> resources;
    };
    int stride=0,mode=-1;
    std::vector<unsigned char> wall;
    std::vector<int> locks,openings;
    std::vector<Connection> prefix;
    long long routed=0,reused=0,epochs=0,polished=0,skipped=0;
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
    int bill=-1,bodyArea=0;
    long long work=0;
    std::string unknown;
    std::vector<int> legs;
    // Surface positions occupied only when finishing the installation.
    std::vector<int> sites;
};
// A nonnegative key identifies the leg which opened a reroute. The
// unmodified and tariff-polished installations each occur at most once.
inline constexpr int originalRoute=-2,tariffRoute=-1;
using QuoteRoutes=std::function<ChannelQuote(const std::vector<ChannelPath>&,
                                             const std::vector<Crossing>&,int)>;
struct RouteExchange {
    int probes=0,quoted=0,blocked=0,accepted=0,concessions=0,saving=0;
    int before=-1,after=-1,rescued=0,rejectedCheaper=0;
};
struct Congestion {
    // Best epoch, with one entry per overloaded physical resource.
    int job=-1,excess=-1,peak=0;
    std::vector<int> jobs,resources;
    // History across epochs. Path hits identify the jobs involved and
    // deliberately do not stand in for the amount of excess occupation.
    int hits=0,overloaded=0,worst=0;
    std::vector<int> contention;
};
int routeChannels(int w,int n,const unsigned char *wall,const int *locks,int m,
        Request *jobs,int count,int rounds,int discount,Step *steps,int capacity,int *ends,int *stats,
        Congestion* feedback,std::vector<Crossing>* crossings=nullptr,ChannelMemo* memo=nullptr,const int* guides=nullptr,
        const ChannelRules& rules=ChannelRules{},RouteExchange* exchange=nullptr,
        const QuoteRoutes& quote={},const RouteAccess* access=nullptr);
extern "C" __declspec(dllexport) int solve(int w,int n,const unsigned char *wall,int *locks,int m,
        Request *jobs,int count,int rounds,int discount,Step *steps,int capacity,int *ends,int *stats);
