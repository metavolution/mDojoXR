#include "../../3dEpiSculpTMorph/water/WaterFoamClock.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace w = epi_sculpt::water;
void require(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
int main() {
    const auto held=w::displayedFoamSeconds(12.0,std::nullopt,1.0);
    require(held && *held==12.0,"held observation must retain accepted time");
    require(w::encodedFoamSeconds(*held)==w::encodedFoamSeconds(*w::displayedFoamSeconds(12.0,std::nullopt,1.0)),
            "repeated held observation changed phase input");
    const auto blend=w::displayedFoamSeconds(12.0,8.0,.25);
    require(blend && *blend==9.0,"interpolated observation must use displayed factor");
    require(*w::displayedFoamSeconds(12.0,8.0,0.0)==8.0 &&
            *w::displayedFoamSeconds(12.0,8.0,1.0)==12.0,"observation endpoints differ");
    require(!w::displayedFoamSeconds(12.0,std::nullopt,.25) &&
            !w::displayedFoamSeconds(12.0,13.0,.25) &&
            !w::displayedFoamSeconds(12.0,8.0,1.01) &&
            !w::displayedFoamSeconds(std::numeric_limits<double>::infinity(),{},1.0) &&
            !w::displayedFoamSeconds(12.0,8.0,std::numeric_limits<double>::quiet_NaN()),
            "invalid observations must not acquire a foam clock");
    require(w::encodedFoamSeconds(1000001.0)==1000001.0f &&
            w::encodedFoamSeconds(std::numeric_limits<double>::max())==0.0f,
            "accepted time must not saturate and overflow must remain stable");
    std::cout << "Water foam clock contracts passed\n";
}
