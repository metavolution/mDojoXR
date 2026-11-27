#include "SculpturePipelineCoordinator.h"
#include "SculpturePresetLibrary.h"
#include "SculptureSerializer.h"
#include "SculptureStateRecorder.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <vector>
#include <string>

namespace {

int fail(const char* testName, const char* message) {
    std::fprintf(stderr, "[FAIL] %s: %s\n", testName, message);
    return 1;
}

} // namespace

int main() {
    std::printf("===================================================================\n");
    std::printf("[test_sculpture_snapshot_and_live_dispatch] Starting tests...\n");
    std::printf("===================================================================\n");

    // -------------------------------------------------------------------------
    // Test 1: Speed Scaling & Transport Freezing
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] Testing speed multiplier scaling and simulation pause/freeze...\n");
        epi_sculpt::SculpturePipelineCoordinator coordinator;

        if (std::abs(coordinator.speedMultiplier() - 1.0f) > 1.0e-5f) {
            return fail("Test 1", "Initial speed multiplier != 1.0");
        }
        if (coordinator.paused()) {
            return fail("Test 1", "Initial pause state != false");
        }

        coordinator.increaseSpeed(1.5f);
        if (std::abs(coordinator.speedMultiplier() - 1.5f) > 1.0e-4f) {
            return fail("Test 1", "increaseSpeed(1.5) failed to update multiplier");
        }

        coordinator.decreaseSpeed(1.5f);
        if (std::abs(coordinator.speedMultiplier() - 1.0f) > 1.0e-4f) {
            return fail("Test 1", "decreaseSpeed(1.5) failed to restore multiplier");
        }

        coordinator.togglePause();
        if (!coordinator.paused()) {
            return fail("Test 1", "togglePause() failed to set paused state");
        }

        // Updating while paused should not advance simulation time
        const auto frameOpt = coordinator.update(0.05f);
        if (frameOpt.has_value()) {
            if (frameOpt->deltaSeconds != 0.0f) {
                return fail("Test 1", "Paused coordinator emitted non-zero deltaSeconds");
            }
        }

        coordinator.togglePause();
        if (coordinator.paused()) {
            return fail("Test 1", "togglePause() failed to unpause");
        }
        std::printf("  [PASS] Speed scaling and transport freezing verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Learn Mode 6-Stage Bitmask Decomposition & Diagnostic Cycling
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Testing Learn Mode 6-stage bitmask decomposition & diagnostics...\n");
        epi_sculpt::SculpturePipelineCoordinator coordinator;

        // Default: all stages active (0x3F)
        auto telem = coordinator.telemetry();
        if ((telem.activeStageMask & epi_sculpt::learn_mode::kAllStages) != epi_sculpt::learn_mode::kAllStages) {
            return fail("Test 2", "Default stage mask does not have all 6 stages active");
        }

        // Toggle Transform stage (Stage 0)
        coordinator.toggleStage(epi_sculpt::learn_mode::Stage::Transform);
        telem = coordinator.telemetry();
        if (epi_sculpt::learn_mode::enabled(telem.activeStageMask, epi_sculpt::learn_mode::Stage::Transform)) {
            return fail("Test 2", "Transform stage toggle failed to disable stage");
        }
        if (!epi_sculpt::learn_mode::enabled(telem.activeStageMask, epi_sculpt::learn_mode::Stage::Reduce)) {
            return fail("Test 2", "Reduce stage was inadvertently affected by Transform toggle");
        }

        // Cycle diagnostic stage
        coordinator.cycleDiagnosticStage();
        telem = coordinator.telemetry();
        if (telem.activeDiagnosticStage == epi_sculpt::learn_mode::DiagnosticStage::FullPipeline) {
            return fail("Test 2", "cycleDiagnosticStage() did not advance from FullPipeline");
        }

        // Reset learn mode stages
        coordinator.resetLearnModeStages();
        telem = coordinator.telemetry();
        if ((telem.activeStageMask & epi_sculpt::learn_mode::kAllStages) != epi_sculpt::learn_mode::kAllStages) {
            return fail("Test 2", "resetLearnModeStages() failed to restore all 6 stages");
        }

        std::printf("  [PASS] Learn Mode 6-stage bitmask manipulation and diagnostic stages verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: HUD Telemetry Formatting
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Testing formatted HUD telemetry strings...\n");
        epi_sculpt::SculpturePipelineCoordinator coordinator;

        const std::string defaultHud = coordinator.formatHudTelemetry("OpenCL->Vulkan", "Camera0");
        if (defaultHud.find("OpenCL->Vulkan") == std::string::npos || defaultHud.find("Camera0") == std::string::npos) {
            return fail("Test 3", "Default HUD missing pipeline or camera name");
        }
        if (defaultHud.find("1.00x") == std::string::npos) {
            return fail("Test 3", "Default HUD missing speed multiplier");
        }

        // Toggle pause and isolate a stage
        coordinator.togglePause();
        coordinator.toggleStage(epi_sculpt::learn_mode::Stage::Seed);
        const std::string activeHud = coordinator.formatHudTelemetry("OpenCL->Vulkan", "Camera0");
        if (activeHud.find("PAUSED") == std::string::npos) {
            return fail("Test 3", "HUD did not reflect PAUSED status");
        }
        if (activeHud.find("LEARN MODE") == std::string::npos || activeHud.find("Seed(-)") == std::string::npos) {
            std::fprintf(stderr, "HUD: %s\n", activeHud.c_str());
            return fail("Test 3", "HUD did not reflect disabled Seed stage in Learn Mode");
        }

        std::printf("  [PASS] HUD telemetry formatting accurately reflects active pipeline states.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Simultaneous Snapshot Bundling (.png + .world + .epimode)
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Testing simultaneous non-blocking snapshot bundle capture...\n");
        const std::string testDir = "build-ci/test_snapshots";
        std::filesystem::create_directories(testDir);

        epi_sculpt::SculpturePipelineCoordinator coordinator;
        coordinator.setSpeedMultiplier(2.0f);

        // Synthetic 64x64 BGRA test image
        constexpr std::uint32_t kW = 64;
        constexpr std::uint32_t kH = 64;
        std::vector<std::uint8_t> bgraPixels(kW * kH * 4, 128);
        for (std::size_t i = 0; i < bgraPixels.size(); i += 4) {
            bgraPixels[i + 0] = static_cast<std::uint8_t>(i % 256); // B
            bgraPixels[i + 1] = static_cast<std::uint8_t>((i * 3) % 256); // G
            bgraPixels[i + 2] = 200; // R
            bgraPixels[i + 3] = 255; // A
        }

        epi_sculpt::SnapshotPaths paths{};
        const bool success = coordinator.captureSnapshotBundle(
            testDir, kW, kH, bgraPixels.data(), "TestPresetHopf", &paths
        );

        if (!success) {
            return fail("Test 4", "captureSnapshotBundle returned false");
        }

        // Verify that .png, .world, and .epimode were created
        if (!std::filesystem::exists(paths.pngPath)) {
            return fail("Test 4", "Target PNG file was not created");
        }
        if (!std::filesystem::exists(paths.worldPath)) {
            return fail("Test 4", "Target .world file was not created");
        }
        if (!std::filesystem::exists(paths.epimodePath)) {
            return fail("Test 4", "Target .epimode file was not created");
        }

        const auto pngSize = std::filesystem::file_size(paths.pngPath);
        if (pngSize == 0) {
            return fail("Test 4", "Captured PNG file is empty");
        }

        // Deserialize .epimode state and verify exact parity
        epi_sculpt::SculptureWorldState loadedState{};
        std::string loadedPresetName;
        epi_sculpt::SculptureProgramParams loadedParams{};
        std::vector<std::string> loadedRoutes;
        epi_sculpt::SculpturePresentationOwnership loadedOwnership;

        const bool loadSuccess = epi_sculpt::SculptureSerializer::loadEpimodeFromFile(
            paths.epimodePath, loadedState, loadedPresetName, loadedParams, loadedRoutes, &loadedOwnership
        );

        if (!loadSuccess) {
            return fail("Test 4", "Failed to deserialize written .epimode snapshot file");
        }

        if (loadedPresetName != "TestPresetHopf") {
            return fail("Test 4", "Deserialized preset name mismatch");
        }
        if (loadedParams.inner != coordinator.currentParams().inner) {
            return fail("Test 4", "Deserialized params inner map mismatch");
        }

        // Cleanup test directory
        std::filesystem::remove_all(testDir);
        std::printf("  [PASS] Simultaneous PNG, .world, and .epimode bundle captured and verified.\n");
    }

    std::printf("\n===================================================================\n");
    std::printf("[test_sculpture_snapshot_and_live_dispatch] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
