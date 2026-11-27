#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "app/AppOptions.h"
#include "app/AssetPreflightCommand.h"
#include "assets/DojoAssetPreflight.h"
#include "gameplay/GameplayDerivationProvenance.h"
#include "movement/MovementDerivationProvenance.h"
#include "persistence/SessionRunContextWriter.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

// The offline comparison contract must consume receipts emitted by the real
// C++ writers, not only hand-authored Python dictionaries. This fixture keeps
// that join CPU-only: it projects the same selected assets through preflight
// and writes the corresponding app-owned review context without creating a
// Vulkan scene or changing runtime asset policy.
bool writeMatchingSessionContext(const std::filesystem::path& path,
                                 const mdojo::AppOptions& options) {
    const mdojo::AssetPreflightResult room = mdojo::preflightGltfAsset(options.roomAsset);
    const mdojo::AssetPreflightResult saber = mdojo::preflightGltfAsset(options.saberAsset);
    if (!mdojo::assetReadinessRenderable(room.readiness) ||
        !mdojo::assetReadinessRenderable(saber.readiness)) {
        return fail("default assets cannot produce a matching session context");
    }

    mdojo::SessionRunContext context;
    context.gameplayDerivationRevision = mdojo::kGameplayDerivationRevision;
    context.movementDerivationRevision = mdojo::kMovementDerivationRevision;
    std::snprintf(context.sceneRoomAsset, sizeof(context.sceneRoomAsset), "adopted");
    std::snprintf(context.sceneSaberAsset, sizeof(context.sceneSaberAsset), "adopted");
    std::snprintf(context.sceneRoomSurfaceDetail, sizeof(context.sceneRoomSurfaceDetail), "%s",
                  mdojo::assetSurfaceDetailName(
                      mdojo::classifyAssetSurfaceDetail(room.visualCapabilities)));
    std::snprintf(context.sceneSaberSurfaceDetail, sizeof(context.sceneSaberSurfaceDetail), "%s",
                  mdojo::assetSurfaceDetailName(
                      mdojo::classifyAssetSurfaceDetail(saber.visualCapabilities)));
    std::snprintf(context.sceneRoomSourcePathFingerprint,
                  sizeof(context.sceneRoomSourcePathFingerprint), "%016llx",
                  static_cast<unsigned long long>(
                      mdojo::assetSourcePathFingerprint(room.summary.sourcePath)));
    std::snprintf(context.sceneSaberSourcePathFingerprint,
                  sizeof(context.sceneSaberSourcePathFingerprint), "%016llx",
                  static_cast<unsigned long long>(
                      mdojo::assetSourcePathFingerprint(saber.summary.sourcePath)));

    if (!mdojo::writeSessionRunContext(path.string(), context)) {
        return fail("matching session context was not written");
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    mdojo::AppOptions ok;
    if (mdojo::runAssetPreflightCommand(ok) != 0) {
        fail("default asset preflight command failed");
        return 1;
    }

    mdojo::AppOptions missing;
    missing.roomAsset = "/tmp/mdojoxr_missing_room_for_command.glb";
    if (std::filesystem::exists(missing.roomAsset)) {
        std::filesystem::remove(missing.roomAsset);
    }
    if (mdojo::runAssetPreflightCommand(missing) == 0) {
        fail("missing room asset preflight unexpectedly succeeded");
        return 1;
    }

    // The runtime does not adopt a room asset in procedural-room mode, so its
    // preflight must not reject an intentionally unused room path. The saber
    // remains required and is still checked by the same command path.
    mdojo::AppOptions procedural;
    procedural.proceduralRoom = true;
    procedural.roomAsset = missing.roomAsset;
    if (mdojo::runAssetPreflightCommand(procedural) != 0) {
        fail("procedural room preflight should skip the unused room asset");
        return 1;
    }

    // With an optional directory argument, retain both reports so the
    // independent Python JSON contract can inspect exactly what the command
    // emitted. The normal focused C++ contract still cleans up its own path.
    const bool keepReports = argc > 1;
    const std::filesystem::path reportDir = keepReports
        ? std::filesystem::path(argv[1])
        : std::filesystem::path("/tmp/mdojoxr_asset_preflight_report");
    const std::filesystem::path report = reportDir / "default.json";
    std::filesystem::remove_all(reportDir);
    mdojo::AppOptions json;
    json.sceneTheme = mdojo::SceneTheme::Solarpunk;
    json.preflightReportPath = report.string();
    if (mdojo::runAssetPreflightCommand(json) != 0 || !std::filesystem::is_regular_file(report)) {
        fail("JSON asset preflight report was not written");
        return 1;
    }
    std::ifstream reportIn(report);
    const std::string reportText((std::istreambuf_iterator<char>(reportIn)), {});
    if (reportText.find("\"schema\":\"mdojoxr.assetPreflight.v7\"") == std::string::npos ||
        reportText.find("\"role\":\"room\"") == std::string::npos ||
        reportText.find("\"role\":\"saber\"") == std::string::npos ||
        reportText.find("\"visualCapabilities\":{") == std::string::npos ||
        reportText.find("\"surfaceDetail\":\"") == std::string::npos ||
        reportText.find("\"failureCode\":\"") == std::string::npos ||
        reportText.find("\"sourcePathFingerprint\":\"") == std::string::npos) {
        fail("JSON asset preflight report lacks its stable identity fields");
        return 1;
    }
    if (!writeMatchingSessionContext(reportDir / "session-context-default.json", json)) {
        return 1;
    }

    // A failed selected asset still has useful review evidence. Keep its
    // report so the independent Python contract can verify that failure
    // semantics without relying on diagnostic text matching.
    const std::filesystem::path missingReport = reportDir / "missing-room.json";
    missing.preflightReportPath = missingReport.string();
    if (mdojo::runAssetPreflightCommand(missing) == 0 ||
        !std::filesystem::is_regular_file(missingReport)) {
        fail("missing-room JSON asset preflight report was not written");
        return 1;
    }

    const std::filesystem::path proceduralReport = reportDir / "procedural-room.json";
    procedural.preflightReportPath = proceduralReport.string();
    if (mdojo::runAssetPreflightCommand(procedural) != 0 ||
        !std::filesystem::is_regular_file(proceduralReport)) {
        fail("procedural-room JSON asset preflight report was not written");
        return 1;
    }
    mdojo::AppOptions winter = json;
    winter.sceneTheme = mdojo::SceneTheme::Winter;
    winter.preflightReportPath = (reportDir / "winter.json").string();
    if (mdojo::runAssetPreflightCommand(winter) != 0) {
        fail("winter CPU preparation report failed");
        return 1;
    }
    const auto readReport = [](const std::filesystem::path& path) {
        std::ifstream input(path);
        return nlohmann::json::parse(input);
    };
    const auto solarDoc = readReport(report);
    const auto winterDoc = readReport(winter.preflightReportPath);
    const auto& solarStyle = solarDoc["assets"][1]["stylePreparation"];
    const auto& winterStyle = winterDoc["assets"][1]["stylePreparation"];
    if (solarDoc["stylePreparation"]["scope"] != "cpu-only" ||
        winterDoc["stylePreparation"]["deviceCapabilitiesResolved"] != false ||
        winterDoc["stylePreparation"]["theme"] != "winter" ||
        solarStyle.is_null() || winterStyle.is_null() ||
        solarStyle["themeSha256"] == winterStyle["themeSha256"] ||
        solarStyle["surfaceResolutionSha256"] == winterStyle["surfaceResolutionSha256"]) {
        fail("CPU preparation receipt lost theme identity or claimed native admission");
        return 1;
    }
    // Keep assets readable while removing the selected theme/assignments. A
    // style failure must be observable without failing source CPU readiness.
    mdojo::AppOptions rejected = json;
    rejected.assetDir = (reportDir / "missing-style-root").string();
    rejected.preflightReportPath = (reportDir / "rejected-style.json").string();
    if (mdojo::runAssetPreflightCommand(rejected) != 0) {
        fail("optional style rejection changed CPU asset success");
        return 1;
    }
    const auto rejectedDoc = readReport(rejected.preflightReportPath);
    for (const auto& asset : rejectedDoc["assets"]) {
        if (asset["ok"] != true || asset["readiness"] != "renderable" ||
            asset["failureCode"] != "none" ||
            asset["stylePreparation"]["status"] != "rejected" ||
            asset["stylePreparation"]["diagnostic"].get<std::string>().empty()) {
            fail("style rejection receipt confused source readiness and presentation preparation");
            return 1;
        }
    }
    if (!keepReports) std::filesystem::remove_all(reportDir);

    std::printf("asset preflight command contract ok\n");
    return 0;
}
