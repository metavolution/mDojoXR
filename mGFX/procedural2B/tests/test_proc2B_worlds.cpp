#include <array>
#include <cassert>
#include <cmath>
#include <iostream>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/procedural2B/environment/EcologicalFieldSet.h"
#include "mgfx/procedural2B/environment/StarfieldNebula2B.h"
#include "mgfx/procedural2B/worlds/BioCyberTempleWorld.h"
#include "mgfx/procedural2B/worlds/ForestLichtungWorld.h"
#include "mgfx/procedural2B/worlds/RetroHangarTempleWorld.h"
#include "mgfx/procedural2B/worlds/WorldAestheticScorer.h"
#include "mgfx/procedural2B/worlds/ZenBotanicalDojoWorld.h"
#include "mgfx/scene/AssetValidation.h"

namespace {

using namespace mgfx::procedural2B;
using namespace mgfx::procedural2B::worlds;

void assertZeroErrorZeroWarningScene(const CompiledWorld& w) {
    assert(w.receipt.sceneValidationPassed);
    assert(w.receipt.validationErrorCount == 0u);
    assert(w.receipt.validationWarningCount == 0u);
    assert(!w.receipt.contentSha256.empty());
    assert(!w.scene.meshes.empty());
    assert(!w.scene.materials.empty());
    assert(!w.scene.objects.empty());

    const auto report = mgfx::scene::validateScene(w.scene);
    assert(!report.hasErrors());
}

} // namespace

int main() {
    mgfx::core::TaskGraph taskGraph(4u);
    const BoxDeckKeepoutField keepout({0.0f, -0.58f, -1.60f}, {2.40f, 3.00f, 3.20f});
    const auto medBudget = resolveQualityBudget(PerformanceTier::Med, 1.0f);

    // 1. ZenBotanicalDojoWorld: determinism + aesthetic gate + seed selection:
    {
        ZenBotanicalDojoRecipe zenA{};
        zenA.masterSeed = 0x2B000001ULL;
        zenA.tier = PerformanceTier::Med;
        zenA.featureDensity = 1.0f;

        const auto w1 = compileZenBotanicalDojoWorld(zenA, &keepout, &taskGraph);
        const auto w2 = compileZenBotanicalDojoWorld(zenA, &keepout, &taskGraph);
        assertZeroErrorZeroWarningScene(w1);
        assert(w1.receipt.contentSha256 == w2.receipt.contentSha256);

        const auto score = scoreCompiledWorld(w1, medBudget, &keepout);
        std::cout << "[test_proc2B_worlds] zen: " << score.summary << "\n";
        assert(score.passesQualityGate);
        assert(score.overallScore >= 0.70f);
    }

    // 2. BioCyberTempleWorld: continuous Jedi (0.0) <-> Balanced (0.5) <-> Sith (1.0) morphing:
    {
        std::string prevHash;
        for (float align : {0.0f, 0.5f, 1.0f}) {
            BioCyberTempleRecipe rec{};
            rec.masterSeed = 0x2B000002ULL;
            rec.tier = PerformanceTier::Med;
            rec.featureDensity = 1.0f;
            rec.darkSideAlignment = align;

            const auto w = compileBioCyberTempleWorld(rec, &keepout, &taskGraph);
            assertZeroErrorZeroWarningScene(w);
            assert(w.receipt.contentSha256 != prevHash);
            prevHash = w.receipt.contentSha256;

            const auto score = scoreCompiledWorld(w, medBudget, &keepout);
            std::cout << "[test_proc2B_worlds] biocyber(align=" << align << "): " << score.summary << "\n";
            assert(score.passesQualityGate);
        }
    }

    // 3. RetroHangarTempleWorld + StarfieldNebula2B:
    {
        RetroHangarTempleRecipe rec{};
        rec.masterSeed = 0x2B000003ULL;
        rec.tier = PerformanceTier::Med;
        rec.featureDensity = 1.0f;

        const auto w = compileRetroHangarTempleWorld(rec, &keepout, &taskGraph);
        assertZeroErrorZeroWarningScene(w);
        assert(!w.livingBindings.empty());

        const auto score = scoreCompiledWorld(w, medBudget, &keepout);
        std::cout << "[test_proc2B_worlds] hangar: " << score.summary << "\n";
        assert(score.passesQualityGate);
    }

    // 4. ForestLichtungWorld + EcologicalFieldSet + prefix-stable density scaling:
    {
        ForestLichtungRecipe lowD{};
        lowD.masterSeed = 0x2B000004ULL;
        lowD.tier = PerformanceTier::Med;
        lowD.featureDensity = 0.5f;

        ForestLichtungRecipe highD = lowD;
        highD.featureDensity = 1.4f;

        const auto wLow = compileForestLichtungWorld(lowD, &keepout, &taskGraph);
        const auto wHigh = compileForestLichtungWorld(highD, &keepout, &taskGraph);
        assertZeroErrorZeroWarningScene(wLow);
        assertZeroErrorZeroWarningScene(wHigh);
        assert(wHigh.receipt.totalTriangles > wLow.receipt.totalTriangles);

        const auto score = scoreCompiledWorld(wHigh, resolveQualityBudget(PerformanceTier::Med, 1.4f), &keepout);
        std::cout << "[test_proc2B_worlds] forest: " << score.summary << "\n";
        assert(score.passesQualityGate);
    }

    // 5. WorldAestheticScorer::selectBestWorldSeed across candidate seeds:
    {
        constexpr std::array<std::uint64_t, 2> kSeeds{0x2B1111ULL, 0x2B2222ULL};
        const auto selected = selectBestWorldSeed(
            kSeeds,
            medBudget,
            [&](std::uint64_t seed) {
                BioCyberTempleRecipe rec{};
                rec.masterSeed = seed;
                rec.tier = PerformanceTier::Med;
                rec.featureDensity = 0.9f;
                rec.darkSideAlignment = 0.25f;
                return compileBioCyberTempleWorld(rec, &keepout, &taskGraph);
            },
            &keepout);
        assert(selected.bestSeed == kSeeds[0] || selected.bestSeed == kSeeds[1]);
        assert(selected.bestScore.passesQualityGate);
        assert(selected.bestWorld.receipt.sceneValidationPassed);
    }

    std::cout << "proc2B 4-world synthesis + aesthetic scorer tests: OK\n";
    return 0;
}
