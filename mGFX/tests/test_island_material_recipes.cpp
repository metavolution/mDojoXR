#include "island01/IslandMaterialRecipes.h"
#include "island01/IslandMaterialAdapter.h"

#include <iostream>
#include <stdexcept>

namespace island=epi::island01;
namespace {
void require(bool value,const char* message) {
    if(!value)throw std::runtime_error(message);
}
}

int main() try {
    island::IslandWorldRecipe world;
    world.seed=42;
    const auto ground=island::makeSurfaceMaterialRecipe(world,island::IslandMaterialFamily::Vegetation);
    const auto card=island::makeSurfaceMaterialRecipe(world,island::IslandMaterialFamily::FoliageCard);
    const auto bank=island::makeSurfaceMaterialRecipe(world,island::IslandMaterialFamily::BankFoliageCard);
    require(ground.generatorVersion==4 && card.generatorVersion==4 && bank.generatorVersion==4,
            "current material generator version was not applied");
    require(island::validateMaterialRecipe(ground).empty() && island::validateMaterialRecipe(card).empty() &&
            island::validateMaterialRecipe(bank).empty(),"current material recipe rejected");
    auto legacy=ground;legacy.generatorVersion=3;
    require(island::validateMaterialRecipe(legacy).empty() &&
            island::natureMaterialRecipe(legacy).generatorVersion==3,
            "legacy mip policy must remain explicit through shared bake admission");
    auto old=ground;old.generatorVersion=2;
    require(!island::validateMaterialRecipe(old).empty(),"v2 material recipe must not silently use v3 output");
    bool rejected=false;
    try {(void)island::materialGeneratePush(old,512);}catch(const std::invalid_argument&){rejected=true;}
    require(rejected,"bake admission accepted an old material generator");
    auto unsupportedWorld=world;unsupportedWorld.material.generatorVersion=2;
    const auto unsupported=island::makeSurfaceMaterialRecipe(unsupportedWorld,island::IslandMaterialFamily::Vegetation);
    require(unsupported.generatorVersion==2 && !island::validateMaterialRecipe(unsupported).empty(),
            "world material revision must reach bake admission instead of silently becoming v3");
    rejected=false;
    try {(void)island::materialGeneratePush(unsupported,512);}catch(const std::invalid_argument&){rejected=true;}
    require(rejected,"world material revision bypassed bake admission");
    require(ground.hue==card.hue && ground.hue==bank.hue &&
            ground.seed!=card.seed && card.seed!=bank.seed,
            "vegetation families must share authored hue and retain independent seed streams");
    const auto medium=island::materialGeneratePush(ground,512),high=island::materialGeneratePush(ground,1024);
    require(medium.seed==high.seed && medium.tileMeters==high.tileMeters && medium.grainMeters==high.grainMeters &&
            medium.hue==high.hue && medium.family==high.family,
            "texture resolution changed material identity or physical scale");
    for (std::uint32_t family=0;family<=6;++family) {
        const auto islandRecipe=island::makeSurfaceMaterialRecipe(world,static_cast<island::IslandMaterialFamily>(family));
        const auto sharedRecipe=island::natureMaterialRecipe(islandRecipe);
        const auto a=island::materialGeneratePush(islandRecipe,512);
        const auto b=mgfx::nature::materialGeneratePush(sharedRecipe,512);
        require(a.extent==b.extent && a.seed==b.seed && a.family==b.family &&
                a.tileMeters==b.tileMeters && a.grainMeters==b.grainMeters && a.hue==b.hue,
                "shared generator must receive the exact existing island push values");
    }
    std::cout<<"Island material recipe version and physical-scale contracts passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"Island material recipe contract failed: "<<e.what()<<'\n';return 1;
}
