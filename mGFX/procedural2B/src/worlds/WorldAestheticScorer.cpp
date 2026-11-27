#include "mgfx/procedural2B/worlds/WorldAestheticScorer.h"
#include "mgfx/procedural2B/worlds/SeedTournament.h"
#include "mgfx/scene/DynamicInstance.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <sstream>
#include <iomanip>

namespace mgfx::procedural2B::worlds {

namespace {

[[nodiscard]] float rec709Luminance(const math::vec3& rgb) noexcept {
    return std::max(0.0f, 0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z);
}

[[nodiscard]] float saturate(float x) noexcept {
    return std::clamp(x, 0.0f, 1.0f);
}

} // namespace

WorldAestheticScore scoreComposition(
    std::span<const CompositionScoreDomain> domains,
    const ResolvedProc2BBudget& budget,
    const ISpatialKeepoutField* keepout) {
    WorldAestheticScore out{};
    auto fail = [&out](const char* reason) {
        out.passesQualityGate = false;
        out.summary = reason;
        return out;
    };
    if (domains.empty()) {
        return fail("FAILED: empty composition");
    }

    // Accumulate the same inventories as one merged scene, without owning or
    // duplicating any mesh, material, object, or instance data.
    double totalTriangles = 0.0;
    double totalTextureBytes = 0.0;
    double uniqueMeshTris = 0.0;
    std::uint64_t unlitMaterials = 0u;
    std::uint64_t coreMaterials = 0u;
    std::uint64_t extendedMaterials = 0u;
    float minBackdropLum = 100.0f;
    float maxHighlightLum = 0.0f;
    float minClearance = std::numeric_limits<float>::infinity();
    std::array<bool, 4> quadrants{};

    for (const auto& domain : domains) {
        if (domain.world == nullptr) {
            return fail("FAILED: null composition domain");
        }
        const auto& world = *domain.world;
        const auto& r = world.receipt;
        if (!r.sceneValidationPassed || world.scene.meshes.empty() || world.scene.objects.empty()) {
            return fail("FAILED: scene validation failed or empty domain");
        }
        totalTriangles += static_cast<double>(r.totalTriangles);
        totalTextureBytes += static_cast<double>(r.totalTextureBytes);
        unlitMaterials += r.texturedUnlitMaterials;
        coreMaterials += r.corePbrMaterials;
        extendedMaterials += r.extendedPbrMaterials;

        for (const auto& mesh : world.scene.meshes) {
            uniqueMeshTris += static_cast<double>(mesh.indices.size() / 3u);
        }
        for (const auto& mat : world.scene.materials) {
            if (!std::isfinite(mat.baseColorFactor.x) || !std::isfinite(mat.baseColorFactor.y) ||
                !std::isfinite(mat.baseColorFactor.z) || !std::isfinite(mat.emissiveFactor.x) ||
                !std::isfinite(mat.emissiveFactor.y) || !std::isfinite(mat.emissiveFactor.z) ||
                !std::isfinite(mat.emissiveStrength)) {
                return fail("FAILED: non-finite material luminance input");
            }
            const float albedoLum = rec709Luminance(math::vec3(mat.baseColorFactor));
            const float emissiveLum = rec709Luminance(mat.emissiveFactor) *
                std::max(0.0f, mat.emissiveStrength);
            const float totalLum = albedoLum + emissiveLum;
            if (!std::isfinite(totalLum)) return fail("FAILED: non-finite material luminance");
            if (emissiveLum <= 1.0e-3f) {
                minBackdropLum = std::min(minBackdropLum, std::max(0.02f, albedoLum));
            }
            maxHighlightLum = std::max(maxHighlightLum, totalLum);
        }

        const bool fallbackClearance = keepout != nullptr && domain.assessKeepout &&
            !std::isfinite(r.minKeepoutClearanceMeters);
        if (keepout != nullptr && domain.assessKeepout && !fallbackClearance) {
            minClearance = std::min(minClearance, r.minKeepoutClearanceMeters);
        }
        auto observePos = [&](const math::vec3& p) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            if (fallbackClearance) {
                const float clearance = keepout->signedClearance(p);
                if (!std::isfinite(clearance)) return false;
                minClearance = std::min(minClearance, clearance);
            }
            if (std::abs(p.x) >= 0.05f || std::abs(p.z) >= 0.05f) {
                const std::size_t q = (p.x >= 0.0f ? 1u : 0u) | (p.z >= 0.0f ? 2u : 0u);
                quadrants[q] = true;
            }
            return true;
        };
        for (const auto& obj : world.scene.objects) {
            const std::size_t instanceCount = scene::explicitInstanceCount(obj);
            if (instanceCount == 0u) {
                if (!observePos(math::vec3(obj.transform[3])))
                    return fail("FAILED: non-finite object position or keepout clearance");
            } else {
                // Rich records are authoritative when present; legacy transforms are then ignored.
                for (std::size_t i = 0; i < instanceCount; ++i) {
                    const auto& model = !obj.instanceAttributes.empty()
                        ? obj.instanceAttributes[i].model : obj.instanceTransforms[i];
                    if (!observePos(math::vec3((obj.transform * model)[3])))
                        return fail("FAILED: non-finite instance position or keepout clearance");
                }
            }
        }
    }

    // 1. Triangle & Texture VRAM Budget Score:
    const float maxTris = static_cast<float>(std::max<std::uint32_t>(1u, budget.maxTriangles));
    const float maxBytes = static_cast<float>(std::max<std::size_t>(1u, budget.maxTextureBytes));
    out.triangleBudgetUtilization = static_cast<float>(totalTriangles / maxTris);
    out.vramBudgetUtilization = static_cast<float>(totalTextureBytes / maxBytes);
    if (!std::isfinite(out.triangleBudgetUtilization) || !std::isfinite(out.vramBudgetUtilization))
        return fail("FAILED: non-finite budget utilization");

    float triScore = 1.0f;
    if (out.triangleBudgetUtilization > 1.0f) {
        // Smooth penalty above budget ceiling:
        triScore = saturate(1.0f - (out.triangleBudgetUtilization - 1.0f) * 1.5f);
    } else if (out.triangleBudgetUtilization < 0.03f) {
        // Penalize nearly barren worlds:
        triScore = saturate(out.triangleBudgetUtilization / 0.03f);
    }

    float vramScore = 1.0f;
    if (out.vramBudgetUtilization > 1.0f) {
        vramScore = saturate(1.0f - (out.vramBudgetUtilization - 1.0f) * 1.5f);
    }
    out.budgetScore = 0.60f * triScore + 0.40f * vramScore;

    // 2. 3-Class Shader Execution Balance Score:
    if (unlitMaterials > 0u || coreMaterials > 0u || extendedMaterials > 0u) {
        const bool extWithinCap = extendedMaterials <= budget.maxExtendedPbrMaterials;
        if (budget.selectiveUnlitArchitecture) {
            // Quest 3 / Med DirectForward 3-class balance:
            const float hasUnlit = (unlitMaterials > 0u) ? 1.0f : 0.35f;
            const float hasCore = (coreMaterials > 0u) ? 1.0f : 0.40f;
            const float extScore = extWithinCap
                ? ((extendedMaterials > 0u) ? 1.0f : 0.75f)
                : 0.25f;
            out.executionClassScore = saturate(0.40f * hasUnlit + 0.35f * hasCore + 0.25f * extScore);
        } else {
            // Desktop High HdrComposite Stage-3 Clustered PBR:
            const float purePbr = (unlitMaterials == 0u) ? 1.0f : 0.65f;
            const float hasCore = (coreMaterials > 0u) ? 1.0f : 0.30f;
            const float hasHero = (extendedMaterials > 0u && extWithinCap) ? 1.0f : 0.60f;
            out.executionClassScore = saturate(0.40f * purePbr + 0.35f * hasCore + 0.25f * hasHero);
        }
    }

    // 3. Luminance & Sacred-Highlight Contrast Score:
    if (minBackdropLum > 50.0f) minBackdropLum = 0.15f;
    out.luminanceContrastRatio = maxHighlightLum / std::max(0.02f, minBackdropLum);
    if (!std::isfinite(out.luminanceContrastRatio)) return fail("FAILED: non-finite luminance contrast");
    // Ideal meditative/cyber-temple chiaroscuro contrast is >= 3.5x:
    out.luminanceContrastScore = saturate((out.luminanceContrastRatio - 1.0f) / 4.0f);

    // 4. SpatialKeepoutField Clearance Health:
    if (!std::isfinite(minClearance) || keepout == nullptr) {
        out.keepoutClearanceScore = 1.0f;
    } else if (minClearance >= 0.0f) {
        out.keepoutClearanceScore = 1.0f;
    } else {
        // Intrusion into keepout volume sharply degrades score:
        out.keepoutClearanceScore = saturate(1.0f + minClearance * 0.75f);
    }

    // 5. Spatial Rhythm & Instancing Amplification Score:
    out.instancingAmplification = (uniqueMeshTris > 0.0)
        ? static_cast<float>(totalTriangles / uniqueMeshTris)
        : 1.0f;
    if (!std::isfinite(out.instancingAmplification)) return fail("FAILED: non-finite instancing amplification");
    std::uint32_t populatedQuadrants = 0u;
    for (bool populated : quadrants) {
        if (populated) ++populatedQuadrants;
    }
    const float quadrantBalance = static_cast<float>(populatedQuadrants) / 4.0f;
    const float instBonus = saturate(0.55f + 0.45f * std::min(1.0f, (out.instancingAmplification - 1.0f) / 1.2f));
    out.spatialRhythmScore = saturate(0.60f * quadrantBalance + 0.40f * instBonus);

    // Weighted overall aesthetic & performance fitness:
    out.overallScore = saturate(
        0.26f * out.budgetScore +
        0.22f * out.executionClassScore +
        0.18f * out.luminanceContrastScore +
        0.20f * out.keepoutClearanceScore +
        0.14f * out.spatialRhythmScore);

    out.passesQualityGate =
        out.triangleBudgetUtilization <= 1.15f &&
        out.vramBudgetUtilization <= 1.05f &&
        out.keepoutClearanceScore >= 0.70f &&
        out.overallScore >= 0.65f;

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << "overall=" << out.overallScore
        << " [budget=" << out.budgetScore
        << " (tri=" << (out.triangleBudgetUtilization * 100.0f) << "%"
        << ", vram=" << (out.vramBudgetUtilization * 100.0f) << "%)"
        << " exec=" << out.executionClassScore
        << " contrast=" << out.luminanceContrastScore << " (" << out.luminanceContrastRatio << "x)"
        << " keepout=" << out.keepoutClearanceScore
        << " rhythm=" << out.spatialRhythmScore << " (inst=" << out.instancingAmplification << "x)]"
        << (out.passesQualityGate ? " PASS" : " WARN");
    out.summary = oss.str();
    out.valid = true;
    return out;
}

WorldAestheticScore scoreCompiledWorld(
    const CompiledWorld& world,
    const ResolvedProc2BBudget& budget,
    const ISpatialKeepoutField* keepout) {
    const CompositionScoreDomain domain{&world};
    return scoreComposition(std::span<const CompositionScoreDomain>(&domain, 1u), budget, keepout);
}

SelectedWorldSeedResult selectBestWorldSeed(
    std::span<const std::uint64_t> candidateSeeds,
    const ResolvedProc2BBudget& budget,
    const std::function<CompiledWorld(std::uint64_t)>& generator,
    const ISpatialKeepoutField* keepout) {
    auto selected = selectBestCandidate(candidateSeeds, generator,
        [&](const CompiledWorld& candidate) {
            return scoreCompiledWorld(candidate, budget, keepout);
        });
    return {selected.seed, std::move(selected.score), std::move(selected.candidate)};
}

} // namespace mgfx::procedural2B::worlds
