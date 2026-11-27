#include <iostream>
#include <type_traits>
#include <utility>

#include "mgfx/Engine.h"
#include "mgfx/RenderOwnershipDrift.h"

static_assert(std::is_same_v<decltype(std::declval<mgfx::Engine&>().config()),
                             const mgfx::Engine::Config&>);

namespace {

mgfx::RenderOwnershipDrift driftFrom(const mgfx::RenderQuality& owned,
                                     const mgfx::RenderQuality& requested) {
    return mgfx::resolveRenderOwnershipDrift(
        requested,
        mgfx::RenderOwnershipSnapshot{
            .postProcess = mgfx::resolvePostProcessOwnership(owned),
            .scene = mgfx::resolveSceneOptionalPassPlan(owned),
            .environmentIbl = mgfx::resolveEnvironmentIblPlan(owned),
            .attachments = mgfx::resolvePresentationAttachmentPlan(owned),
            .shadows = mgfx::resolveShadowOwnershipPlan(owned),
        });
}

mgfx::RenderOwnershipDrift legacyDriftFrom(const mgfx::RenderQuality& owned,
                                           const mgfx::RenderQuality& requested) {
    return mgfx::resolveRenderOwnershipDrift(
        requested,
        mgfx::resolvePostProcessOwnership(owned),
        mgfx::resolveSceneOptionalPassPlan(owned),
        mgfx::resolveEnvironmentIblPlan(owned),
        mgfx::resolvePresentationAttachmentPlan(owned),
        mgfx::resolveShadowOwnershipPlan(owned));
}

bool matches(const mgfx::RenderOwnershipDrift& actual,
             const mgfx::RenderOwnershipDrift& expected) {
    return actual.taaPass == expected.taaPass &&
           actual.bloomPass == expected.bloomPass &&
           actual.environmentIbl == expected.environmentIbl &&
           actual.variableRateShading == expected.variableRateShading &&
           actual.contactShadows == expected.contactShadows &&
           actual.screenSpaceReflections == expected.screenSpaceReflections &&
           actual.clusteredVolumetricFog == expected.clusteredVolumetricFog &&
           actual.opaqueSceneCapture == expected.opaqueSceneCapture &&
           actual.normalGBuffer == expected.normalGBuffer &&
           actual.cascadedShadows == expected.cascadedShadows &&
           actual.shadowAtlas == expected.shadowAtlas &&
           actual.presentationPath == expected.presentationPath;
}

}  // namespace

int main() {
    const mgfx::RenderQuality owned = mgfx::RenderQuality::standard();
    if (driftFrom(owned, owned).any()) {
        std::cerr << "unchanged quality reported ownership drift\n";
        return 1;
    }

    struct Mutation {
        const char* name;
        void (*apply)(mgfx::RenderQuality&);
        mgfx::RenderOwnershipDrift expected;
    };
    const Mutation mutations[] = {
        {"TAA", [](auto& q) { q.antialiasingTAA = true; }, {.taaPass = true, .normalGBuffer = true}},
        {"bloom", [](auto& q) { q.bloomEnabled = false; }, {.bloomPass = true}},
        // Standard is not allowed to acquire environment IBL merely because
        // a caller flips a nominally cheap flag; policy normalizes the request
        // to the existing fail-closed stub route, so ownership does not drift.
        {"environment IBL (Standard fail-closed)", [](auto& q) { q.envIBLEnabled = true; }, {}},
        {"VRS", [](auto& q) { q.variableRateShadingEnabled = true; }, {.variableRateShading = true, .normalGBuffer = true}},
        {"contact shadows", [](auto& q) { q.contactShadowsEnabled = true; }, {.contactShadows = true}},
        {"SSR", [](auto& q) { q.screenSpaceReflectionsEnabled = true; }, {.screenSpaceReflections = true, .normalGBuffer = true}},
        {"froxel fog", [](auto& q) { q.clusteredVolumetricFogEnabled = true; }, {.clusteredVolumetricFog = true}},
        {"refraction", [](auto& q) { q.refractionEnabled = true; }, {.opaqueSceneCapture = true}},
        {"GTAO normal buffer", [](auto& q) { q.ambientOcclusionEnabled = true; q.ambientOcclusionMode = mgfx::AmbientOcclusionMode::GTAO; }, {.normalGBuffer = true}},
        {"cascaded shadows", [](auto& q) { q.shadowsEnabled = false; }, {.cascadedShadows = true, .shadowAtlas = true}},
        {"shadow atlas", [](auto& q) { q.shadowAtlasEnabled = false; }, {.shadowAtlas = true}},
        {"presentation path direct", [](auto& q) { q.bloomEnabled = false; q.presentationPath = mgfx::PresentationPath::DirectForward; }, {.bloomPass = true, .presentationPath = true}},
        // Direct requested while bloom stays on: policy downgrades, no drift.
        {"presentation path direct blocked by bloom", [](auto& q) { q.presentationPath = mgfx::PresentationPath::DirectForward; }, {}},
    };
    for (const Mutation& mutation : mutations) {
        mgfx::RenderQuality requested = owned;
        mutation.apply(requested);
        const mgfx::RenderOwnershipDrift snapshot = driftFrom(owned, requested);
        if (!matches(snapshot, mutation.expected)) {
            std::cerr << mutation.name << " mutation did not report its exact ownership drift\n";
            return 1;
        }
        if (!matches(snapshot, legacyDriftFrom(owned, requested))) {
            std::cerr << mutation.name << " snapshot and compatibility paths diverged\n";
            return 1;
        }
    }

    // Conversely, High owns the real environment path, so removing it is a
    // genuine construction-time ownership change and must be reported.
    const mgfx::RenderQuality highOwned = mgfx::RenderQuality::high();
    mgfx::RenderQuality highWithoutEnvironment = highOwned;
    highWithoutEnvironment.envIBLEnabled = false;
    if (!matches(driftFrom(highOwned, highWithoutEnvironment), {.environmentIbl = true})) {
        std::cerr << "High environment IBL removal did not report ownership drift\n";
        return 1;
    }

    mgfx::RenderQuality motionBlurRequest = owned;
    motionBlurRequest.motionBlurEnabled = true;
    if (driftFrom(owned, motionBlurRequest).any()) {
        std::cerr << "quarantined motion blur incorrectly requires reconstruction\n";
        return 1;
    }

    // Switching tier between High (resolutionDivisor = 2) and Ultra (resolutionDivisor = 1)
    // when contactShadows and screenSpaceReflections are already enabled on both must report
    // ownership drift because the underlying R8_UNORM mask and SSSR dispatch divisors change.
    mgfx::RenderQuality highWithOptional = mgfx::RenderQuality::high();
    highWithOptional.contactShadowsEnabled = true;
    highWithOptional.screenSpaceReflectionsEnabled = true;
    mgfx::RenderQuality ultraWithSameFlags = highWithOptional;
    ultraWithSameFlags.tier = mgfx::QualityTier::Ultra;
    const mgfx::RenderOwnershipDrift divisorDrift = driftFrom(highWithOptional, ultraWithSameFlags);
    if (!divisorDrift.contactShadows || !divisorDrift.screenSpaceReflections) {
        std::cerr << "resolution divisor transition (High 2x -> Ultra 1x) did not report drift\n";
        return 1;
    }
    return 0;
}
