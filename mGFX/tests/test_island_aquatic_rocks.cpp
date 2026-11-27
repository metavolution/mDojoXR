#include "../../3dEpiSculpTMorph/island01/IslandPopulation.h"
#include "../../3dEpiSculpTMorph/island01/IslandHabitat.h"
#include "../../3dEpiSculpTMorph/island01/IslandWorldRecipe.h"
#include "../../3dEpiSculpTMorph/forest_opus/ForestOpusGeometry.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace island=epi::island01;
void require(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
int main() {
    try {
        for (unsigned variant=0;variant<3;++variant) {
            const auto mesh=epi_sculpt::forest_opus::buildBoulderMesh(0x157A0001u+variant*97u,variant);
            require(!mesh.vertices.empty(),"boulder archetype is empty");
            for (const auto& vertex:mesh.vertices)
                require(vertex.p.y<=island::kAquaticRockMaxLocalY,"aquatic rock height bound no longer covers actual mesh");
        }
        island::IslandWorldRecipe recipe;
        recipe.population.rockDensity=0;
        island::IslandTerrainSurface terrain;
        terrain.samples=2;terrain.envelopeMeters=512;terrain.lakeLevelMeters=4;terrain.oceanLevelMeters=0;
        terrain.cells.resize(4);
        for (auto& c:terrain.cells) {
            c.body=island::IslandBody::Lake;c.height=3;c.substrate=.7f;c.moisture=.5f;
            c.lakeDistance=10;c.oceanDistance=100;
        }
        auto disabled=island::IslandPopulation::build(recipe,terrain);
        require(disabled.error.empty() && disabled.instances.empty(),"disabled underwater feature changed baseline");
        island::IslandTerrainContact contact;
        require(terrain.sample(0,0,contact) && island::sampleIslandHabitat(recipe,contact).rocks==0,
                "ordinary terrestrial habitat must reject underwater contacts");
        auto low=recipe;low.population.aquaticRockDensity=.25;
        auto high=recipe;high.population.aquaticRockDensity=1;
        const auto a=island::IslandPopulation::build(low,terrain),b=island::IslandPopulation::build(high,terrain);
        require(a.error.empty() && b.error.empty() && !a.instances.empty() && b.instances.size()>a.instances.size(),
                "aquatic density did not produce bounded instances");
        require(b.candidateCount==disabled.candidateCount+256 && b.instances.size()<=256,
                "aquatic candidates escaped fixed admission envelope");
        std::unordered_map<std::uint64_t,const island::IslandInstance*> index;
        for(const auto& rock:b.instances) {
            require(rock.layer==island::IslandPopulationLayer::Rock && index.emplace(rock.id,&rock).second,
                    "aquatic layer or identity invalid");
            require(terrain.sample(rock.x,rock.z,contact) && contact.body==island::IslandBody::Lake &&
                    rock.y+rock.scale*island::kAquaticRockMaxLocalY<=recipe.terrain.lakeLevelMeters-.039,
                    "aquatic rock is not rooted below mean lake surface");
        }
        for(const auto& rock:a.instances) {
            const auto found=index.find(rock.id);
            require(found!=index.end() && found->second->x==rock.x && found->second->y==rock.y &&
                    found->second->z==rock.z && found->second->scale==rock.scale && found->second->yaw==rock.yaw,
                    "lower density must be a descriptor-preserving subset");
        }
        auto limited=high;limited.population.candidateLimit=static_cast<std::uint32_t>(disabled.candidateCount);
        require(!island::IslandPopulation::build(limited,terrain).error.empty(),"candidate limit omitted aquatic work");
        for(auto& c:terrain.cells)c.body=island::IslandBody::Ocean;
        require(island::IslandPopulation::build(high,terrain).instances.empty(),"aquatic rocks admitted in ocean");
        for(auto& c:terrain.cells){c.body=island::IslandBody::Lake;c.height=1.9f;}
        require(island::IslandPopulation::build(high,terrain).instances.empty(),"aquatic rocks admitted too deep");
        std::cout<<"Island aquatic-rock contracts passed: "<<a.instances.size()<<" / "<<b.instances.size()<<'\n';
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
