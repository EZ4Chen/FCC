#pragma once
#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace physical {
// A(m) + unit * |m - h|_1 + D(h). Only for ranking an unconstrained
// rectangle. The two witnesses are suggestions, never locked tiles.
struct SharedSegment {
    using Cost=long long;
    Cost price=std::numeric_limits<Cost>::max();
    int from=-1,to=-1;

    template<class Entrance,class Exit>
    static SharedSegment minimum(int width,int height,Entrance enter,Exit leave,Cost unit=1){
        using Label=std::pair<Cost,int>;
        if(width<=0||height<=0||width>std::numeric_limits<int>::max()/height)return {};
        int n=width*height;
        std::vector<Label> best;
        best.reserve(n);
        for(int i=0;i<n;++i)best.emplace_back(enter(i),i);
        auto step=[&](int a,int b){
            best[b]=std::min(best[b],Label{best[a].first+unit,best[a].second});
        };
        for(int y=0;y<n;y+=width){
            for(int x=1;x<width;++x)step(y+x-1,y+x);
            for(int x=width-1;x>0;--x)step(y+x,y+x-1);
        }
        for(int i=width;i<n;++i)step(i-width,i);
        for(int i=n-1;i>=width;--i)step(i,i-width);
        SharedSegment result;
        for(int i=0;i<n;++i){
            auto total=best[i].first+leave(i);
            if(total<result.price)result={total,best[i].second,i};
        }
        return result;
    }
};
}
