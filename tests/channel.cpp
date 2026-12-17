#include "routing/channel.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace std;
constexpr int width=40,n=width*width,a=width*18+18,b=a+1;
void check(vector<int> cells,int excess,int resources,int peak,int hits,vector<Crossing> crossings={},vector<int> locks={}){
    vector<Request> jobs;
    for(int cell:cells)jobs.push_back({cell,1,cell,1,1,1,-1,0,0});
    array<unsigned char,n> wall{};
    int stats[4]{};
    vector<int> ends(jobs.size());
    vector<Step> steps(jobs.size());
    Congestion feedback;
    int rc=routeChannels(width,n,wall.data(),locks.data(),int(locks.size()),jobs.data(),int(jobs.size()),1,1,steps.data(),int(steps.size()),
                         ends.data(),stats,&feedback,&crossings);
    if(rc!=(excess?-2:int(jobs.size()))||stats[2]!=excess||feedback.excess!=excess||
       int(feedback.resources.size())!=resources||feedback.peak!=peak||feedback.hits!=hits||
       feedback.overloaded!=resources||feedback.worst!=peak)
        throw runtime_error("resource excess and path incidence disagree");
}
void jointPassage(bool allow){
    // A single producer faces away from the sink. A straight pipe cuts
    // the entire direct corridor. Only the intervening tile can be freed.
    array<unsigned char,n> wall;
    wall.fill(1);
    for(int y=-2;y<=2;++y)for(int x=-2;x<=8;++x)wall[a+x+y*width]=0;
    for(int y=-1;y<=1;++y)wall[a+3+y*width]=1;
    Request job{a,3,a+6,1,1,1,-1,0,0};
    RouteAccess access{{a+3},{1}};
    ChannelRules rules;
    rules.quoted=true;rules.reach=1;rules.layers=1;rules.padding=12;
    rules.belt[1]=rules.bound[1]=100;
    RouteExchange exchange;
    auto quote=[&](const auto& paths,const auto&,int leg){
        ChannelQuote result;
        result.bill=int(paths.at(0).tiles.size());result.legs.push_back(result.bill);
        result.work=result.bill+(!allow&&leg>=0?100:0);
        return result;
    };
    int stats[4]{},end=0;
    array<Step,64> steps;
    int size=routeChannels(width,n,wall.data(),nullptr,0,&job,1,5,45,steps.data(),int(steps.size()),
        &end,stats,nullptr,nullptr,nullptr,nullptr,rules,&exchange,quote,&access);
    if(size<7||size!=end||exchange.probes!=1||exchange.accepted!=int(allow)||(size==7)!=allow)
        throw runtime_error("joint crossing must use the installed quote");
    for(int i=0;i<size;++i)if(allow?(steps[i].cell!=a+i||steps[i].dir!=1):steps[i].cell==a+3)
        throw runtime_error("pipe or source orientation leaked across proposals");
}
}
int main(){
    try{
        check({a,b},0,0,0,0);
        jointPassage(true);jointPassage(false);
        check({a,a},1,1,1,2);
        check({a,a,a,a},3,1,3,4);
        check({a,a,b,b},2,2,1,4);
        check({a},1,1,1,1,{{a-1,1,2,1,0,true}});
        check({},1,1,1,0,{}, {n+a,n+a});
        check({},1,1,1,0,{{a-width,2,2,1,1,true}},{n+a});
        check({b},1,1,1,0,{{a-1,1,2,1,0,true},{a-width,2,2,1,0,true}});
    }catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
}
