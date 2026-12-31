#pragma once
#include <array>
#include <map>
#include <string>

namespace physical {
// Material rates belong to a logical path. Its occupation is a separate
// contract on the physical belt. An exclusive path can use one or both
// lanes. A side-loaded path must bind the same side all along its suffix.
struct LaneUse {
    // Transport lines have four stack positions per tile and lane.
    static constexpr int positions=4;
    int station,peer;
    int side;
    static LaneUse pair(int station,int peer,int heading,int incoming){
        int turn=(incoming-heading+4)%4;
        return {station,peer,turn==1?0:turn==3?1:-1};
    }
    static double capacity(double speed,int layers,bool both=false){
        return speed*layers*(both?1.:.5);
    }
    static int stock(int lanes,int layers,bool full){
        return lanes*layers*(full?positions:positions-1);
    }
};
struct SharedBelts {
    struct Passage {
        int station,peer,side;
        std::string key;
    };
    std::map<int,Passage> open;
    int shared=0;
    bool bind(int asset,const std::string& key,LaneUse use,bool reused){
        if(use.side<0||use.side>1||use.peer<0||use.station<0||use.peer==use.station)return false;
        if(!reused)return open.emplace(asset,Passage{use.station,use.peer,use.side,key}).second;
        auto it=open.find(asset);
        if(it==open.end())return false;
        auto& a=it->second;
        if(a.peer!=use.station||a.station!=use.peer||a.side==use.side||a.key==key)return false;
        open.erase(it);++shared;
        return true;
    }
};
}
