#include "island01/IslandGeometryLibrary.h"
#include <stdexcept>
#include <iostream>

using epi::island01::IslandGeometryLibrary;
using epi::island01::IslandPopulationLayer;

static void require(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}

int main() {
    try {
        IslandGeometryLibrary library;
        for (unsigned variant=0;variant<3;++variant) {
            const auto near=library.get(IslandPopulationLayer::EmergentGrass,variant,true);
            const auto card=library.get(IslandPopulationLayer::EmergentGrass,variant,false);
            const auto accent=library.emergentAccent(variant);
            require(accent==library.emergentAccent(variant+3),"accent cache identity changed");
            require(accent->vertices.size()==72 && accent->triangleCount()==36,"unexpected accent geometry");
            // Each detailed plane has seven 14-vertex blades followed by the
            // 24 vertices for the stalks and seed heads retained at distance.
            for (unsigned plane=0;plane<3;++plane) for (unsigned i=0;i<24;++i) {
                const auto& a=accent->vertices[plane*24+i];
                const auto& b=near->vertices[plane*122+98+i];
                require(a.p.x==b.p.x && a.p.y==b.p.y && a.p.z==b.p.z &&
                        a.n.x==b.n.x && a.n.y==b.n.y && a.n.z==b.n.z &&
                        a.uv.x==b.uv.x && a.uv.y==b.uv.y &&
                        a.c.x==b.c.x && a.c.y==b.c.y && a.c.z==b.c.z,
                        "coarse stalk differs from detailed stalk");
                require(a.p.x>=card->boundsMin.x && a.p.x<=card->boundsMax.x &&
                        a.p.y>=card->boundsMin.y && a.p.y<=card->boundsMax.y &&
                        a.p.z>=card->boundsMin.z && a.p.z<=card->boundsMax.z,
                        "accent exceeds card envelope");
            }
        }
        std::cout << "emergent geometry contract passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
