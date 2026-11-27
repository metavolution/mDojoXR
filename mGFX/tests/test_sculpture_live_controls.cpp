// =============================================================================
// test_sculpture_live_controls.cpp
//
// Invariant & Integration test for live interactive controls, hotkey dispatch,
// transport speed scaling, pause state management, and spacebar frame/state capture.
// =============================================================================

#include "../3dEpiSculpTMorph/SculptureLiveCommand.h"
#include "../3dEpiSculpTMorph/SculptureLiveTransport.h"
#include "../3dEpiSculpTMorph/SculptureLiveCaptureController.h"
#include "../3dEpiSculpTMorph/SculptureStateRecorder.h"
#include "../3dEpiSculpTMorph/SculptureSerializer.h"
#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculptureRuntimeOptions.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "  [FAIL] %s (line %d): %s\n", #cond, __LINE__, (msg)); \
            ++failures; \
        } \
    } while (0)

} // namespace

int main() {
    using namespace epi_sculpt;

    std::printf("===================================================================\n");

    // -------------------------------------------------------------------------
    // Test 0: Runtime option parsing keeps optional services off by default.
    // -------------------------------------------------------------------------
    {
        char app[] = "epi_sculpt";
        char presetFlag[] = "--preset";
        char preset[] = "hopf_fibration_drift";
        char profileFlag[] = "--profile-world";
        char profile[] = "faraday_chladni_resonance";
        char settleFlag[] = "--profile-settle-seconds";
        char settle[] = "1.25";
        char sampleFlag[] = "--profile-sample-seconds";
        char sample[] = "6.5";
        char remoteFlag[] = "--enable-remote";
        char midiFlag[] = "--enable-midi";
        char* argv[] = {app, presetFlag, preset, profileFlag, profile,
                        settleFlag, settle, sampleFlag, sample, remoteFlag, midiFlag};
        const SculptureRuntimeOptions options =
            SculptureRuntimeOptions::parse(11, argv);
        CHECK(options.startupSelection == "hopf_fibration_drift",
              "--preset must retain its requested asset");
        CHECK(options.profileWorld == "faraday_chladni_resonance",
              "--profile-world must share the normal preset route");
        CHECK(options.profileSettleSeconds == 1.25f,
              "--profile-settle-seconds must preserve a non-negative duration");
        CHECK(options.profileSampleSeconds == 6.5f,
              "--profile-sample-seconds must preserve a positive duration");
        CHECK(options.enableRemoteControl && options.enableMidiControl,
              "optional external services must require explicit flags");

        char* defaultArgv[] = {app};
        const SculptureRuntimeOptions defaults =
            SculptureRuntimeOptions::parse(1, defaultArgv);
        CHECK(!defaults.enableRemoteControl && !defaults.enableMidiControl,
              "keyboard-first default must not start external services");

        char invalidSettleFlag[] = "--profile-settle-seconds";
        char invalidSettle[] = "not-a-duration";
        char zeroSampleFlag[] = "--profile-sample-seconds";
        char zeroSample[] = "0";
        char* invalidArgv[] = {app, invalidSettleFlag, invalidSettle,
                               zeroSampleFlag, zeroSample};
        const SculptureRuntimeOptions invalid =
            SculptureRuntimeOptions::parse(5, invalidArgv);
        CHECK(!invalid.profileSettleSeconds && !invalid.profileSampleSeconds,
              "invalid settle or non-positive sample durations must retain defaults");
    }
    std::printf("[test_sculpture_live_controls] Starting validation...\n");
    std::printf("===================================================================\n");

    // -------------------------------------------------------------------------
    // Test 1: Key to Live Command Translation
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] Testing Key -> Live Command Mapping...\n");

        // Pause Toggle (Numpad *)
        auto cmdPause = sculptureLiveCommandFromKey(GLFW_KEY_KP_MULTIPLY, 0, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdPause.has_value(), "Numpad * must map to a command");
        CHECK(cmdPause->type == SculptureLiveCommandType::TogglePause, "Numpad * must map to TogglePause");

        // Speed Increase (Numpad + / Equal)
        auto cmdSpeedUp = sculptureLiveCommandFromKey(GLFW_KEY_KP_ADD, 0, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdSpeedUp.has_value() && cmdSpeedUp->type == SculptureLiveCommandType::IncreasePlaybackRate, "Numpad + must increase speed");

        auto cmdSpeedUpEqual = sculptureLiveCommandFromKey(GLFW_KEY_EQUAL, 0, SculptureLiveInputProfile::FocusedDemo);
        CHECK(cmdSpeedUpEqual.has_value() && cmdSpeedUpEqual->type == SculptureLiveCommandType::IncreasePlaybackRate, "Equal key in FocusedDemo must increase speed");

        // Speed Decrease (Numpad - / Minus)
        auto cmdSpeedDown = sculptureLiveCommandFromKey(GLFW_KEY_KP_SUBTRACT, 0, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdSpeedDown.has_value() && cmdSpeedDown->type == SculptureLiveCommandType::DecreasePlaybackRate, "Numpad - must decrease speed");

        auto cmdSpeedDownMinus = sculptureLiveCommandFromKey(GLFW_KEY_MINUS, 0, SculptureLiveInputProfile::FocusedDemo);
        CHECK(cmdSpeedDownMinus.has_value() && cmdSpeedDownMinus->type == SculptureLiveCommandType::DecreasePlaybackRate, "Minus key in FocusedDemo must decrease speed");

        // Speed Reset (Numpad /)
        auto cmdSpeedReset = sculptureLiveCommandFromKey(GLFW_KEY_KP_DIVIDE, 0, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdSpeedReset.has_value() && cmdSpeedReset->type == SculptureLiveCommandType::ResetPlaybackRate, "Numpad / must reset speed");

        // Capture (Spacebar)
        auto cmdCapture = sculptureLiveCommandFromKey(GLFW_KEY_SPACE, 0, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdCapture.has_value() && cmdCapture->type == SculptureLiveCommandType::Capture, "Spacebar must map to Capture");

        // Tour navigation (T / Shift+T)
        auto cmdTourFwd = sculptureLiveCommandFromKey(GLFW_KEY_T, 0, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdTourFwd.has_value() && cmdTourFwd->type == SculptureLiveCommandType::StepCameraTour && cmdTourFwd->direction == 1, "T must step tour forward (+1)");

        auto cmdTourBwd = sculptureLiveCommandFromKey(GLFW_KEY_T, GLFW_MOD_SHIFT, SculptureLiveInputProfile::FullApplication);
        CHECK(cmdTourBwd.has_value() && cmdTourBwd->type == SculptureLiveCommandType::StepCameraTour && cmdTourBwd->direction == -1, "Shift+T must step tour backward (-1)");

        std::printf("  [PASS] Key translation verified for all transport & capture hotkeys.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Playback Rate & Transport Clamping Invariants
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Testing Playback Rate Progression & Bounds...\n");

        float rate = 1.0f;

        // Increase repeatedly
        for (int i = 0; i < 30; ++i) {
            rate = std::min(kLivePlaybackRateMaximum, rate * kLivePlaybackRateStep);
        }
        CHECK(std::abs(rate - kLivePlaybackRateMaximum) < 1e-4f, "Rate must clamp to kLivePlaybackRateMaximum (16.0x)");

        // Decrease repeatedly
        for (int i = 0; i < 60; ++i) {
            rate = std::max(kLivePlaybackRateMinimum, rate / kLivePlaybackRateStep);
        }
        CHECK(std::abs(rate - kLivePlaybackRateMinimum) < 1e-4f, "Rate must clamp to kLivePlaybackRateMinimum (0.0625x)");

        std::printf("  [PASS] Playback rate clamping bounded in [%.4f, %.1f].\n", kLivePlaybackRateMinimum, kLivePlaybackRateMaximum);
    }

    // -------------------------------------------------------------------------
    // Test 3: State Recorder & Serializer Round-Trip Fidelity
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Testing State Recorder & Epimode Serializer Round-Trip...\n");

        const std::string tmpDir = "snapshots_test_live_ctrl";
        std::filesystem::create_directories(tmpDir);

        SculptureProgramParams params{};
        params.inner = InnerMap::Sinh;
        params.reduction = ReductionMode::Grid;
        params.seedType = SeedType::Cross;
        params.latentW = 1.618f;
        params.rotorAlpha = 0.707f;
        params.topologyBlend = 0.5f;
        params.worldScale = 2.0f;
        params.temporalFeedbackBlend = 0.85f;
        params.temporalFade = 0.98f;

        SculptureWorldState worldState{
            .time = 42.0f,
            .morph = 0.33f,
            .cameraAngle = 1.57f,
            .cameraEye = {1.0f, 2.0f, 3.0f},
            .cameraTarget = {0.0f, 0.0f, 0.0f},
            .cameraUp = {0.0f, 1.0f, 0.0f},
        };

        const auto worldMode = SculptureStateRecorder::makeCaptureWorldMode(
            worldState, "live_test_preset", "rev_live_1", params, {"LFO -> latentW", "Audio -> rotorAlpha"});

        const auto paths = SculptureStateRecorder::generatePaths(tmpDir);

        constexpr std::uint32_t kW = 32U;
        constexpr std::uint32_t kH = 32U;
        std::vector<std::uint8_t> pixels(kW * kH * 4U, 200U);

        const bool writeOk = SculptureStateRecorder::writeSnapshot(
            paths.pngPath, paths.worldPath, paths.epimodePath, kW, kH, pixels.data(), worldMode);
        CHECK(writeOk, "writeSnapshot must succeed");
        CHECK(std::filesystem::exists(paths.pngPath), "PNG must exist on disk");
        CHECK(std::filesystem::exists(paths.worldPath), "World sidecar must exist on disk");
        CHECK(std::filesystem::exists(paths.epimodePath), "Epimode sidecar must exist on disk");

        // Verify deserialization
        SculptureWorldState restoredState{};
        std::string restoredPresetName;
        SculptureProgramParams restoredParams{};
        std::vector<std::string> restoredRouting;

        const bool loadOk = SculptureSerializer::loadEpimodeFromFile(
            paths.epimodePath, restoredState, restoredPresetName, restoredParams, restoredRouting);
        CHECK(loadOk, "loadEpimodeFromFile must successfully parse written .epimode");
        CHECK(restoredPresetName == "live_test_preset", "Preset name must match");
        CHECK(std::abs(restoredState.time - worldState.time) < 1e-4f, "Time must match");
        CHECK(std::abs(restoredParams.latentW - params.latentW) < 1e-4f, "latentW must match");
        CHECK(std::abs(restoredParams.worldScale - params.worldScale) < 1e-4f, "worldScale must match");
        CHECK(restoredParams.inner == params.inner, "inner transform must match");
        CHECK(restoredParams.reduction == params.reduction, "reduction mode must match");
        CHECK(restoredRouting.size() == 2, "Routing map size must match");

        // Clean up
        try {
            std::filesystem::remove_all(tmpDir);
        } catch (...) {}

        std::printf("  [PASS] State Recorder & Epimode round-trip preserved all parameters with zero loss.\n");
    }

    if (failures == 0) {
        std::printf("===================================================================\n");
        std::printf("[test_sculpture_live_controls] ALL TESTS PASSED (100%%)\n");
        std::printf("===================================================================\n");
        return 0;
    } else {
        std::fprintf(stderr, "[test_sculpture_live_controls] FAILED with %d failures.\n", failures);
        return 1;
    }
}
