#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <vector>

namespace physical {
// An axis can depend on every preceding answer. Store a prefix, never
// independent lists of coordinates from differently grouped parents.
struct JointChoices {
    using Rank=std::size_t;
    enum Axis { Structure, DeviceCount, Assignment, Orientation, Socket, Location, Exterior, Graph, Count };
    using Path=std::vector<Rank>;
    struct Range {
        std::shared_ptr<const Path> path;
        Rank depth,next,count;
    };
    struct Trial {
        Axis family=Structure;
        Path path;
        Rank depth=0;
        struct Siblings {Axis family;Rank depth,count;};
        std::vector<Siblings> opened;
        std::uint64_t work=0;
        // One whole path, including joint changes, can be proposed before
        // its lexicographic predecessors. These draws consume a real trial
        // and never consume or overwrite the exact continuation.
        std::optional<std::minstd_rand> draw;
        Rank choose(Axis axis,Rank n,bool preferFirst=true){
            ++work;
            if(!n)throw std::logic_error("empty joint choice");
            if(n==1)return 0;
            if(depth<path.size()){
                if(path[depth]>=n)throw std::logic_error("changed joint parent");
                return path[depth++];
            }
            if(draw){
                // Give the preferred answer additional mass, keeping every
                // other answer possible. No product of cardinalities.
                Rank digit=std::uniform_int_distribution<Rank>(0,n-1)(*draw);
                if(preferFirst&&std::uniform_int_distribution<int>(0,1)(*draw))digit=0;
                path.push_back(digit);++depth;
                return digit;
            }
            opened.push_back({axis,depth++,n});
            path.push_back(0);
            return 0;
        }
    };
    struct Family {
        std::deque<Range> ranges;
        std::uint64_t work=0;
    };
    std::array<Family,Count> families;
    bool first=true;
    bool done()const{
        if(first)return false;
        for(auto& f:families)if(!f.ranges.empty())return false;
        return true;
    }
    // A page is one root-to-leaf path. Service the least worked family
    // and rotate siblings. Cardinalities are never multiplied together.
    Trial take(){
        if(first){first=false;return {};}
        int i=-1;
        for(int j=0;j<Count;++j)if(!families[j].ranges.empty()&&(i<0||families[j].work<families[i].work))i=j;
        auto& q=families.at(i).ranges;
        auto job=std::move(q.front());q.pop_front();
        Trial result{Axis(i)};
        result.path.assign(job.path->begin(),job.path->begin()+job.depth);
        result.path.push_back(job.next);
        if(++job.next<job.count)q.push_back(std::move(job));
        return result;
    }
    void release(Trial&& visit,std::uint64_t downstream){
        families[visit.family].work+=1+visit.work+downstream;
        if(visit.opened.empty())return;
        auto path=std::make_shared<const Path>(std::move(visit.path));
        for(auto& [axis,depth,count]:visit.opened)
            families[axis].ranges.push_back({path,depth,1,count});
    }
};
}
