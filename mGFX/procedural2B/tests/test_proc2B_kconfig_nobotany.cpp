#include <cassert>
#include <iostream>

#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/procedural2B/worlds/ForestLichtungWorld.h"
#include "mgfx/procedural2B/worlds/ZenBotanicalDojoWorld.h"
#include "mgfx/scene/AssetValidation.h"

static_assert(MGFX_HAS_PROC2B_BOTANY == 0,
              "Kconfig toggle test requires MGFX_HAS_PROC2B_BOTANY == 0");

int main() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::worlds;

    const BoxDeckKeepoutField keepout({0.0f, -0.58f, -1.60f}, {2.40f, 3.00f, 3.20f});

    ZenBotanicalDojoRecipe zenRec{};
    zenRec.masterSeed = 0x2B990001ULL;
    zenRec.tier = PerformanceTier::Med;
    zenRec.featureDensity = 1.0f;
    const auto zenWorld = compileZenBotanicalDojoWorld(zenRec, &keepout, nullptr);
    assert(zenWorld.receipt.sceneValidationPassed);
    assert(zenWorld.receipt.validationErrorCount == 0u);
    assert(zenWorld.receipt.validationWarningCount == 0u);

    ForestLichtungRecipe forestRec{};
    forestRec.masterSeed = 0x2B990002ULL;
    forestRec.tier = PerformanceTier::Med;
    forestRec.featureDensity = 1.0f;
    const auto forestWorld = compileForestLichtungWorld(forestRec, &keepout, nullptr);
    assert(forestWorld.receipt.sceneValidationPassed);
    assert(forestWorld.receipt.validationErrorCount == 0u);
    assert(forestWorld.receipt.validationWarningCount == 0u);

    std::cout << "proc2B Kconfig MGFX_PROC2B_BOTANY=OFF compile & link independence test: OK\n";
    return 0;
}
