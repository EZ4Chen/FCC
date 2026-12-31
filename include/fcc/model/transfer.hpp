#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace fcc::transfer {
// Peak actuator speeds for following a point in a straight moving tile.
// The full tile encloses both lanes. This is a preference for tracking
// margin, never a proof that a slower arm cannot intercept one item.
struct Tracking {
    double rotation,extension; // turns/tick and tiles/tick
    static Tracking tile(double along,double across,double speed){
        // At (x,y), motion along x requires v*|x|/r in extension and
        // v*|y|/r^2 in angular speed. Maximize each over the square:
        // angular speed peaks at the nearest x and |y| closest to |x|.
        const double x=std::max(0.,std::abs(along)-.5),far=std::abs(along)+.5;
        const double y=std::max(0.,std::abs(across)-.5),peak=std::clamp(x,y,std::abs(across)+.5);
        if(!peak)return {std::numeric_limits<double>::infinity(),speed};
        return {speed*peak/((x*x+peak*peak)*2*std::numbers::pi),
                speed*far/std::hypot(far,y)};
    }
    bool fits(double spin,double extend)const{return rotation<=spin&&extension<=extend;}
};
// Service of a hand at its own belt tile. The incoming path may have
// a different bottleneck. A direct inventory transfer has no belt wait.
struct Belt {
    double rate=0;
    int layers=1;
    bool both=false;
    bool operator==(const Belt&)const=default;

    // The one-lane contact has its first stack in reach. A two-lane
    // intake needs replenishment on a moving stream. Round the cumulative
    // duration once, not every inter-stack interval independently.
    double wait(double count)const{
        if(count<=layers||rate<=0)return 0.;
        return std::ceil(60.*(both?count:count-layers)/rate-1.e-9)/60.;
    }
    double cycle(int hand,double swings)const{return 1./swings+wait(hand);}
    double throughput(int hand,double swings)const{
        if(rate<=0)return 0.;
        return std::min(rate,hand/cycle(hand,swings));
    }
};
}
