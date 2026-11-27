#include <cstdio>
#include <string>

#include "assets/DojoAssetCpuLoad.h"
#include "render/DojoSceneAssetStatus.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::AssetCpuSummary renderableSummary() {
    mdojo::AssetCpuSummary summary;
    summary.sourcePath = "synthetic.glb";
    summary.hasBounds = true;
    summary.meshCount = 1;
    summary.triangleCount = 12;
    return summary;
}

bool checkRenderableCanReachAdoption() {
    mdojo::CpuAssetLoadResult loaded;
    loaded.summary = renderableSummary();
    loaded.readiness = mdojo::AssetReadiness::Renderable;

    const mdojo::CpuAssetAdoptionPlan plan = mdojo::planCpuAssetAdoption(loaded);
    if (!plan.hasCpuScene || !plan.shouldAdopt) {
        return fail("renderable CPU asset must be eligible for adoption");
    }
    if (plan.readiness != loaded.readiness) {
        return fail("adoption plan must preserve the renderable readiness verdict");
    }
    return true;
}

bool checkNonRenderablePreservesFallback() {
    mdojo::CpuAssetLoadResult loaded;
    loaded.summary = renderableSummary();
    loaded.summary.triangleCount = 0;
    loaded.readiness = mdojo::AssetReadiness::NonRenderable;

    const mdojo::CpuAssetAdoptionPlan plan = mdojo::planCpuAssetAdoption(loaded);
    if (!plan.hasCpuScene) {
        return fail("non-renderable asset should retain its CPU scene evidence");
    }
    if (plan.shouldAdopt) {
        return fail("non-renderable asset must not reach GPU adoption");
    }
    // The plan intentionally carries only the adoption decision; the loader's
    // canonical evidence remains available to its runtime owner unchanged.
    if (loaded.summary.triangleCount != 0) {
        return fail("non-renderable loader evidence was unexpectedly changed");
    }
    return true;
}

bool checkTerminalFailuresStayDistinct() {
    for (const mdojo::AssetReadiness readiness : {
             mdojo::AssetReadiness::Missing,
             mdojo::AssetReadiness::LoadFailed,
         }) {
        mdojo::CpuAssetLoadResult loaded;
        loaded.summary = renderableSummary();
        loaded.readiness = readiness;
        const mdojo::CpuAssetAdoptionPlan plan = mdojo::planCpuAssetAdoption(loaded);
        if (plan.hasCpuScene || plan.shouldAdopt) {
            return fail("missing and load-failed assets must not retain/adopt a CPU scene");
        }
        if (plan.readiness != readiness) {
            return fail("adoption plan must preserve the terminal readiness verdict");
        }
    }
    return true;
}

bool checkSceneAssetStatusPreservesFallbackMeaning() {
    using mdojo::AssetReadiness;

    mdojo::DojoSceneAssetStatus adopted =
        mdojo::resolveDojoSceneAssetStatus(true, true, AssetReadiness::Renderable, false,
                                           true, AssetReadiness::Renderable, false);
    if (adopted.room != mdojo::DojoRoomAssetState::Adopted ||
        adopted.saber != mdojo::DojoSaberAssetState::Adopted) {
        return fail("adopted scene assets lost their runtime status");
    }
    if (std::string(mdojo::assetFailureCodeName(
            mdojo::dojoRoomAssetFailureCode(adopted.room))) != "none" ||
        std::string(mdojo::assetFailureCodeName(
            mdojo::dojoSaberAssetFailureCode(adopted.saber))) != "none") {
        return fail("adopted scene assets reported a failure code");
    }
    if (std::string(mdojo::dojoSceneSurfaceDetailName(
            adopted.roomSurfaceDetailAvailable, adopted.roomSurfaceDetail)) != "not-available") {
        return fail("unconfirmed adopted status must not invent surface detail");
    }
    adopted.roomSurfaceDetail = mdojo::AssetSurfaceDetail::MaterialFactors;
    adopted.roomSurfaceDetailAvailable = true;
    if (std::string(mdojo::dojoSceneSurfaceDetailName(
            adopted.roomSurfaceDetailAvailable, adopted.roomSurfaceDetail)) != "material-factors") {
        return fail("confirmed adopted scene detail was not named for review");
    }
    char hudStatus[64] = {};
    if (mdojo::dojoSceneAssetStatusHasFallback(adopted) ||
        !mdojo::formatDojoSceneAssetStatus(adopted, hudStatus, sizeof(hudStatus)) ||
        std::string(hudStatus) != "SCENE ROOM:GLTF SABER:GLTF") {
        return fail("adopted scene asset HUD provenance is wrong");
    }

    const mdojo::DojoSceneAssetStatus proceduralReady =
        mdojo::resolveDojoSceneAssetStatus(false, false, AssetReadiness::Missing, false,
                                           true, AssetReadiness::Renderable, false);
    if (mdojo::dojoSceneAssetStatusHasFallback(proceduralReady) ||
        !mdojo::formatDojoSceneAssetStatus(proceduralReady, hudStatus, sizeof(hudStatus)) ||
        std::string(hudStatus) != "SCENE ROOM:PROC SABER:GLTF") {
        return fail("intentional procedural room was misclassified as a fallback");
    }

    const mdojo::DojoSceneAssetStatus requested =
        mdojo::resolveDojoSceneAssetStatus(false, false, AssetReadiness::Missing, false,
                                           false, AssetReadiness::Missing, false);
    if (requested.room != mdojo::DojoRoomAssetState::ProceduralRequested ||
        requested.saber != mdojo::DojoSaberAssetState::MissingFallback) {
        return fail("intentional procedural room must not erase missing saber provenance");
    }

    const mdojo::DojoSceneAssetStatus fallback =
        mdojo::resolveDojoSceneAssetStatus(true, false, AssetReadiness::Renderable, false,
                                           false, AssetReadiness::Renderable, false);
    if (fallback.room != mdojo::DojoRoomAssetState::ProceduralFallback ||
        std::string(mdojo::dojoRoomAssetStateName(fallback.room)) != "procedural-fallback" ||
        std::string(mdojo::dojoSaberAssetStateName(fallback.saber)) != "procedural-fallback") {
        return fail("failed asset adoption must report the procedural fallback");
    }

    const mdojo::DojoSceneAssetStatus roomGpuFallback =
        mdojo::resolveDojoSceneAssetStatus(true, false, AssetReadiness::Renderable, true,
                                           true, AssetReadiness::Renderable, false);
    if (roomGpuFallback.room != mdojo::DojoRoomAssetState::GpuAdoptionFallback ||
        roomGpuFallback.saber != mdojo::DojoSaberAssetState::Adopted ||
        std::string(mdojo::dojoRoomAssetStateName(roomGpuFallback.room)) !=
            "gpu-adoption-fallback") {
        return fail("room GPU adoption failure must remain distinct from CPU fallback");
    }
    if (std::string(mdojo::assetFailureCodeName(
            mdojo::dojoRoomAssetFailureCode(roomGpuFallback.room))) !=
            "gpu-adoption-failed") {
        return fail("GPU fallback did not retain its stable failure code");
    }

    const mdojo::DojoSceneAssetStatus saberGpuFallback =
        mdojo::resolveDojoSceneAssetStatus(true, true, AssetReadiness::Renderable, false,
                                           false, AssetReadiness::Renderable, true);
    if (saberGpuFallback.room != mdojo::DojoRoomAssetState::Adopted ||
        saberGpuFallback.saber != mdojo::DojoSaberAssetState::GpuAdoptionFallback ||
        std::string(mdojo::dojoSaberAssetStateName(saberGpuFallback.saber)) !=
            "gpu-adoption-fallback") {
        return fail("saber GPU adoption failure must remain distinct from CPU fallback");
    }

    const mdojo::DojoSceneAssetStatus cpuFallbacks =
        mdojo::resolveDojoSceneAssetStatus(true, false, AssetReadiness::Missing, false,
                                           false, AssetReadiness::NonRenderable, false);
    if (cpuFallbacks.room != mdojo::DojoRoomAssetState::MissingFallback ||
        cpuFallbacks.saber != mdojo::DojoSaberAssetState::NonRenderableFallback ||
        std::string(mdojo::dojoRoomAssetStateName(cpuFallbacks.room)) != "missing-fallback" ||
        std::string(mdojo::dojoSaberAssetStateName(cpuFallbacks.saber)) !=
            "non-renderable-fallback") {
        return fail("CPU missing and non-renderable states must remain distinct");
    }
    if (!mdojo::dojoSceneAssetStatusHasFallback(cpuFallbacks) ||
        !mdojo::formatDojoSceneAssetStatus(cpuFallbacks, hudStatus, sizeof(hudStatus)) ||
        std::string(hudStatus) != "SCENE ROOM:MISSING SABER:INVALID") {
        return fail("fallback scene asset HUD provenance is wrong");
    }
    if (std::string(mdojo::assetFailureCodeName(
            mdojo::dojoRoomAssetFailureCode(cpuFallbacks.room))) != "source-missing" ||
        std::string(mdojo::assetFailureCodeName(
            mdojo::dojoSaberAssetFailureCode(cpuFallbacks.saber))) !=
            "source-non-renderable") {
        return fail("CPU fallback did not retain its stable failure codes");
    }
    char tooSmall[8] = {};
    if (mdojo::formatDojoSceneAssetStatus(cpuFallbacks, tooSmall, sizeof(tooSmall))) {
        return fail("scene asset HUD provenance accepted truncated output");
    }

    const mdojo::DojoSceneAssetStatus loadFailed =
        mdojo::resolveDojoSceneAssetStatus(true, false, AssetReadiness::LoadFailed, false,
                                           true, AssetReadiness::Renderable, false);
    if (loadFailed.room != mdojo::DojoRoomAssetState::LoadFailedFallback ||
        std::string(mdojo::dojoRoomAssetStateName(loadFailed.room)) !=
            "load-failed-fallback") {
        return fail("CPU load failure must remain distinct from other fallbacks");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkRenderableCanReachAdoption()) return 1;
    if (!checkNonRenderablePreservesFallback()) return 1;
    if (!checkTerminalFailuresStayDistinct()) return 1;
    if (!checkSceneAssetStatusPreservesFallbackMeaning()) return 1;
    std::printf("asset adoption contract ok\n");
    return 0;
}
