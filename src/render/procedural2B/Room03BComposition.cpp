#include "render/procedural2B/Room03BComposition.h"

#include <algorithm>
#include <array>
#include <span>
#include <chrono>
#include <utility>
#include <vector>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/worlds/SeedTournament.h"
#include "render/DojoFloor.h"
#include "render/procedural2B/Room03BCompositionDetails.h"
#include "render/procedural2B/Room03BDomains.h"
#include "render/procedural2B/Room03BLighting.h"

#if MGFX_HAS_PROC2B_WORLD_HANGAR && __has_include("mgfx/procedural2B/worlds/RetroHangarTempleWorld.h")
#define MDOJO_ROOM03B_HAS_HANGAR 1
#include "mgfx/procedural2B/worlds/RetroHangarTempleWorld.h"
#endif

#if MGFX_HAS_PROC2B_WORLD_FOREST && __has_include("mgfx/procedural2B/worlds/ForestLichtungWorld.h")
#define MDOJO_ROOM03B_HAS_FOREST 1
#include "mgfx/procedural2B/worlds/ForestLichtungWorld.h"
#endif

namespace mdojo::procedural2B {

using namespace mgfx::procedural2B;
using namespace mdojo::procedural2B::detail;

PerformanceTier selectRoom03BPerformanceTier(
    const Room03BParsedRecipe& parsed,
    const DojoSceneProfile& profile) noexcept {
    if (parsed.explicitTier.has_value()) {
        return *parsed.explicitTier == room03b::Tier::High
            ? PerformanceTier::High : PerformanceTier::Med;
    }
    if (profile.styleTarget == style::SurfaceTarget::Desktop) {
        return PerformanceTier::High;
    }
    return PerformanceTier::Med;
}

Room03BCompiledComposition compileRoom03BComposition(
    std::string_view roomAssetPath,
    const DojoSceneProfile& profile,
    bool allowSelectiveUnlit,
    Room03BCompileMode mode) {
    const auto t0 = std::chrono::steady_clock::now();

    Room03BCompiledComposition out{};
    out.parsed = parseRoom03BRecipe(roomAssetPath);
    out.tier = selectRoom03BPerformanceTier(out.parsed, profile);

    const bool mobileDirect = (profile.styleTarget == style::SurfaceTarget::Mobile);
    ResolvedProc2BBudget totalBudget =
        resolveQualityBudget(out.tier, out.parsed.featureDensity);
    if (!allowSelectiveUnlit) {
        totalBudget.selectiveUnlitArchitecture = false;
    }
    if (mobileDirect || profile.mobileMediumBudget) {
        applyMobileDirectProc2BBudget(
            totalBudget, allowSelectiveUnlit, profile.mobileMediumBudget);
    }
    const auto keepout = makeDojoDeckKeepoutField();
    const auto form = resolveRoom03BFormLanguage(out.parsed);
    const auto baseRig = buildBaseSanctuaryLightRig(form, kDojoDeckY);

    mgfx::core::TaskGraph pool(4u);

    const bool enclosedSanctuaryHull =
        room03BWorldPreset(out.parsed.worldKind).enclosedSanctuaryHull;

    // Partition budget across `floor`, `architecture`, and `garden` while bounding
    // `trianglesPerMeshChunk >= 1536` for fine spatial frustum culling & LRZ sorting:
    ResolvedProc2BBudget floorBudget = totalBudget;
    floorBudget.maxTriangles = std::max(8'000u, totalBudget.maxTriangles / 5u);
    floorBudget.maxTextureBytes = std::max<std::size_t>(2ull * 1024ull * 1024ull, totalBudget.maxTextureBytes / 4u);
    floorBudget.maxExtendedPbrMaterials = 0u;
    floorBudget.trianglesPerMeshChunk = std::max(totalBudget.trianglesPerMeshChunk, 1536u);

    ResolvedProc2BBudget archBudget = totalBudget;
    archBudget.maxTriangles = std::max(16'000u, (totalBudget.maxTriangles * 2u) / 5u);
    archBudget.maxTextureBytes = std::max<std::size_t>(4ull * 1024ull * 1024ull, (totalBudget.maxTextureBytes * 2u) / 5u);
    archBudget.maxExtendedPbrMaterials = (totalBudget.maxExtendedPbrMaterials > 0u)
        ? std::max(1u, totalBudget.maxExtendedPbrMaterials / 2u)
        : 0u;
    archBudget.trianglesPerMeshChunk = std::max(totalBudget.trianglesPerMeshChunk, 1536u);

    ResolvedProc2BBudget gardenBudget = totalBudget;
    gardenBudget.maxTriangles = std::max(16'000u, (totalBudget.maxTriangles * 2u) / 5u);
    gardenBudget.maxTextureBytes = std::max<std::size_t>(4ull * 1024ull * 1024ull, (totalBudget.maxTextureBytes * 7u) / 20u);
    gardenBudget.maxExtendedPbrMaterials = (totalBudget.maxExtendedPbrMaterials > archBudget.maxExtendedPbrMaterials)
        ? (totalBudget.maxExtendedPbrMaterials - archBudget.maxExtendedPbrMaterials)
        : 0u;
    gardenBudget.trianglesPerMeshChunk = std::max(totalBudget.trianglesPerMeshChunk, 1536u);

    // Runtime evaluates one seed. Explicit offline search may evaluate the
    // bounded candidate count requested by the recipe.
    const auto floorParams = makeFloorParamsFromForm(form, enclosedSanctuaryHull);
    const std::uint64_t baseSeed = out.parsed.seed;
    const std::uint32_t candidateCount = mode == Room03BCompileMode::OfflineSearch
        ? out.parsed.seedCandidates : 1u;
    out.candidatesEvaluated = candidateCount;

    struct CandidateDomains {
        CompiledWorld floor;
        CompiledWorld architecture;
        CompiledWorld garden;
    };
    auto synthesizeCandidateDomains = [&](std::uint64_t candSeed) {
        CandidateDomains candidate{};
        auto& outFloor = candidate.floor;
        auto& outArch = candidate.architecture;
        auto& outGarden = candidate.garden;
        Room03BParsedRecipe candParsed = out.parsed;
        candParsed.seed = candSeed;

        auto floorResult = synthesizeRoom03BFloorDomain(
            candSeed, floorBudget, floorParams, baseRig, pool);
        outFloor = std::move(floorResult.world);
        const auto& floorInfo = floorResult.floorInfo;

        if (enclosedSanctuaryHull) {
            auto archRes = synthesizeEnclosed6BayArchitectureDomain(
                candParsed, form, archBudget, baseRig, keepout, pool);
            outArch = std::move(archRes.world);

            outGarden = synthesizeSanctuaryGardenDomain(
                candParsed, form, gardenBudget, floorInfo,
                archRes.archOut.botanicalAnchors, archRes.fullRig,
                keepout, /*enclosedSanctuaryHull=*/true, pool);
        } else {
            // Open/Specialty 2B Worlds (`RetroHangar` / `ForestLichtung`):
            // Anchor world ground slightly below `kDojoDeckY` (-0.016 m) so the owned
            // `DojoCourtFloorSynthesizer` combat pad sits cleanly above with zero Z-fighting!
            bool compiledSpecialty = false;
#if defined(MDOJO_ROOM03B_HAS_HANGAR)
            if (candParsed.worldKind == Room03BWorldKind::RetroHangar) {
                worlds::RetroHangarTempleRecipe hr{};
                hr.worldId = "room03b_hangar_architecture";
                hr.masterSeed = candSeed;
                hr.tier = allowSelectiveUnlit ? out.tier : PerformanceTier::High;
                hr.featureDensity = candParsed.featureDensity;
                hr.floorY = kDojoDeckY - 0.016f;
                hr.centerZ = -2.0f;
                hr.mobileDirectBudget = mobileDirect;
                hr.mobileMediumBudget = profile.mobileMediumBudget;
                hr.allowSelectiveUnlit = allowSelectiveUnlit;
                hr.deckInnerCutoutHalfExtentXZ = {3.85f, 5.55f};
                outArch = worlds::compileRetroHangarTempleWorld(hr, &keepout, &pool);
                compiledSpecialty = true;
            }
#endif
#if defined(MDOJO_ROOM03B_HAS_FOREST)
            if (!compiledSpecialty && candParsed.worldKind == Room03BWorldKind::ForestLichtung) {
                worlds::ForestLichtungRecipe fr{};
                fr.worldId = "room03b_forest_architecture";
                fr.masterSeed = candSeed;
                fr.tier = allowSelectiveUnlit ? out.tier : PerformanceTier::High;
                fr.featureDensity = candParsed.featureDensity;
                fr.floorY = kDojoDeckY - 0.016f;
                fr.centerZ = -2.0f;
                fr.mobileDirectBudget = mobileDirect;
                fr.mobileMediumBudget = profile.mobileMediumBudget;
                fr.allowSelectiveUnlit = allowSelectiveUnlit;
                outArch = worlds::compileForestLichtungWorld(fr, &keepout, &pool);
                compiledSpecialty = true;
            }
#endif
            if (!compiledSpecialty) {
                auto archRes = synthesizeEnclosed6BayArchitectureDomain(
                    candParsed, form, archBudget, baseRig, keepout, pool);
                outArch = std::move(archRes.world);
            }

            // Synthesize 4 corner botanical pedestal anchors outside the compact pad:
            std::vector<environment::BotanicalPocketAnchor> padAnchors;
            for (float sx : {-1.0f, 1.0f}) {
                for (float sz : {-1.0f, 1.0f}) {
                    padAnchors.push_back(environment::BotanicalPocketAnchor{
                        .position = {sx * 5.20f, kDojoDeckY, -2.0f + sz * 5.20f},
                        .facingYawRadians = (sx < 0.0f) ? 0.75f : -0.75f,
                        .maxRadius = 1.05f,
                        .isHeroPedestal = true,
                    });
                }
            }
            outGarden = synthesizeSanctuaryGardenDomain(
                candParsed, form, gardenBudget, floorInfo,
                padAnchors, baseRig, keepout, /*enclosedSanctuaryHull=*/false, pool);
        }
        return candidate;
    };

    std::array<std::uint64_t, 8> seeds{};
    for (std::uint32_t c = 0; c < candidateCount; ++c) {
        seeds[c] = baseSeed + static_cast<std::uint64_t>(c) * 0x9E3779B97F4A7C15ULL;
    }
    auto best = worlds::selectBestCandidate(
        std::span<const std::uint64_t>(seeds.data(), candidateCount),
        synthesizeCandidateDomains,
        [&](const CandidateDomains& candidate) {
            const worlds::CompositionScoreDomain domains[]{
                {&candidate.architecture, true},
                {&candidate.garden, true},
                {&candidate.floor, false}, // Walkable deck is exempt from keepout scoring.
            };
            return worlds::scoreComposition(domains, totalBudget, &keepout);
        });
    out.parsed.seed = best.seed;
    out.floor = std::move(best.candidate.floor);
    out.architecture = std::move(best.candidate.architecture);
    out.garden = std::move(best.candidate.garden);
    out.aestheticScore = std::move(best.score);
    pinRoom03BRecipe(out.parsed, out.tier);

    const double compileMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    sealRoom03BCompositionFacts(out, totalBudget, compileMs);
    return out;
}

} // namespace mdojo::procedural2B
