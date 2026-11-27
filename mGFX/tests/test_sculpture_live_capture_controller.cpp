#include "SculptureLiveCaptureController.h"
#include "CapturePixelLayout.h"
#include "SculptureSerializer.h"
#include "SculptureWorldProfile.h"

#include <cstdio>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <thread>
#include <atomic>
#include <future>
#include <stdexcept>

namespace {

int fail(const char* testName, const char* message) {
    std::fprintf(stderr, "[FAIL] %s: %s\n", testName, message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    std::printf("===================================================================\n");
    std::printf("[test_sculpture_live_capture_controller] Starting verification...\n");
    std::printf("===================================================================\n");

    const std::string testDir = "snapshots_test_tmp";
    std::filesystem::create_directories(testDir);

    SculptureLiveCaptureController controller(testDir);

    // Layout checks require no huge allocation, filesystem work or GPU.
    static_assert(capturePixelLayoutError(0, 0, 0).empty());
    static_assert(capturePixelLayoutError(7680, 4320, 7680ULL * 4320 * 4).empty());
    static_assert(!capturePixelLayoutError(1, 1, 3).empty());
    static_assert(!capturePixelLayoutError(1, 429496730U, 1717986920ULL).empty());
    static_assert(!capturePixelLayoutError(0, 1, 4).empty());
    static_assert(!capturePixelLayoutError(0, 0, 4).empty());
    static_assert(!capturePixelLayoutError(32768, 32768, 0).empty());
    static_assert(!capturePixelLayoutError(65536, 65536, 0).empty());
    static_assert(!capturePixelLayoutError(0xFFFFFFFFU, 1, 0).empty());
    {
        const auto before = controller.totalCapturesCompleted();
        LiveCaptureRequest invalid;
        invalid.width = invalid.height = 2;
        invalid.bgraPixels.resize(15);
        invalid.directory = testDir + "/must-not-be-created";
        if (controller.enqueueCapture(invalid)
            || controller.outstandingCaptureCount() != 0
            || controller.outstandingPixelBytes() != 0)
            return fail("Layout", "invalid pixels consumed queue budget");
        auto report = controller.writeImmediate(invalid);
        if (report.success || report.error.empty() || !report.paths.pngPath.empty()
            || controller.lastCompletedSnapshot().has_value()
            || controller.totalCapturesCompleted() != before + 1
            || std::filesystem::exists(invalid.directory))
            return fail("Layout", "invalid immediate capture caused side effects");
    }

    // Prepare synthetic test image and parameter state
    constexpr std::uint32_t kWidth = 64U;
    constexpr std::uint32_t kHeight = 64U;
    std::vector<std::uint8_t> bgra(kWidth * kHeight * 4U, 128U); // Gray image

    SculptureProgramParams testParams{};
    testParams.inner = InnerMap::CliffordHopf;
    testParams.reduction = ReductionMode::Torus;
    testParams.seedType = SeedType::Border;
    testParams.latentW = 0.75f;
    testParams.rotorAlpha = 0.45f;
    testParams.worldScale = 1.25f;

    SculptureWorldState worldState{
        .time = 3.14f,
        .morph = 0.65f,
        .cameraAngle = 1.20f
    };

    WorldProfileSummary completedProfile{};
    completedProfile.identity.canonicalPresetId = "authored/test-capture";
    completedProfile.identity.effectiveRecipe.instanceBudget = 21U;
    completedProfile.acceptedGenerationCount = 1U;
    completedProfile.firstGeneration = 7U;
    completedProfile.lastGeneration = 7U;
    completedProfile.kernel.sampleCount = 1U;
    completedProfile.kernel.minimumMilliseconds = 2.0f;
    completedProfile.kernel.meanMilliseconds = 2.0f;
    completedProfile.kernel.maximumMilliseconds = 2.0f;

    // -------------------------------------------------------------------------
    // Test 1: Synchronous Immediate Capture
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] Testing Synchronous Immediate Capture...\n");
        auto req = SculptureLiveCaptureController::makeSpacebarRequest(
            worldState,
            "test_spacebar_preset",
            "rev_1",
            testParams,
            {"LFO1 -> rotorAlpha", "AudioMid -> seedWidth"},
            kWidth,
            kHeight,
            bgra,
            testDir
        );
        req.worldProfileSummary = completedProfile;

        const auto report = controller.writeImmediate(req);
        if (!report.success) {
            return fail("Test 1", "writeImmediate reported failure");
        }

        if (!std::filesystem::exists(report.paths.pngPath)) {
            return fail("Test 1", "PNG file does not exist on disk");
        }
        if (!std::filesystem::exists(report.paths.worldPath)) {
            return fail("Test 1", "World file does not exist on disk");
        }
        if (!std::filesystem::exists(report.paths.epimodePath)) {
            return fail("Test 1", "Epimode file does not exist on disk");
        }
        if (!std::filesystem::exists(report.paths.profilePath)) {
            return fail("Test 1", "Profile provenance file does not exist on disk");
        }
        if (!std::filesystem::exists(report.paths.manifestPath)) {
            return fail("Test 1", "Capture manifest does not exist on disk");
        }
        std::ifstream profile(report.paths.profilePath);
        const std::string profilePayload(
            (std::istreambuf_iterator<char>(profile)), {});
        if (profilePayload.find("preset_id=authored/test-capture\n")
                == std::string::npos
            || profilePayload.find("accepted_generations=1\n")
                == std::string::npos) {
            return fail("Test 1", "Profile provenance payload is incomplete");
        }
        std::ifstream manifest(report.paths.manifestPath);
        const std::string manifestPayload(
            (std::istreambuf_iterator<char>(manifest)), {});
        if (manifestPayload.find("format=epic-capture-bundle-v1\n") != 0U
            || manifestPayload.find("profile="
                + std::filesystem::path(report.paths.profilePath).filename().string()
                + "\n") == std::string::npos) {
            return fail("Test 1", "Capture manifest does not bind profile provenance");
        }
        if (manifestPayload.find("compact_generation=") == std::string::npos
            || manifestPayload.find("world_generation=") == std::string::npos
            || manifestPayload.find("canonical_feedback_generation=") == std::string::npos
            || manifestPayload.find("reduction_id=") == std::string::npos
            || manifestPayload.find("color_effect_id=") == std::string::npos
            || manifestPayload.find("inner_id=") == std::string::npos) {
            return fail("Test 1", "Capture manifest does not bind component and generation provenance");
        }

        // Verify sidecar deserialization
        auto loadedWorld = SculptureSerializer::loadWorldModeFromFile(report.paths.worldPath);
        if (!loadedWorld.has_value()) {
            return fail("Test 1", "Failed to deserialize written .world sidecar");
        }
        if (std::abs(loadedWorld->state.time - worldState.time) > 1e-4f) {
            return fail("Test 1", "Deserialized world state time mismatch");
        }

        std::printf("  [PASS] Synchronous capture verified: %s\n", report.paths.pngPath.c_str());
    }

    // -------------------------------------------------------------------------
    // Test 2: Asynchronous Background Queue Capture
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Testing Asynchronous Background Queue Capture...\n");
        const auto req = SculptureLiveCaptureController::makeSpacebarRequest(
            worldState,
            "async_test_preset",
            "rev_2",
            testParams,
            {"LFO2 -> latentW"},
            kWidth,
            kHeight,
            bgra,
            testDir
        );

        std::atomic<bool> completed{false};
        LiveCaptureReport asyncReport{};

        const bool enqueued = controller.enqueueCapture(req, [&](const LiveCaptureReport& rep) {
            asyncReport = rep;
            completed.store(true);
        });

        if (!enqueued) {
            return fail("Test 2", "Failed to enqueue asynchronous capture");
        }

        // Wait up to 2 seconds for worker thread
        for (int i = 0; i < 200 && !completed.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        if (!completed.load()) {
            return fail("Test 2", "Asynchronous capture timed out");
        }
        if (!asyncReport.success) {
            return fail("Test 2", "Asynchronous capture reported failure");
        }
        if (!std::filesystem::exists(asyncReport.paths.pngPath)) {
            return fail("Test 2", "Async PNG file does not exist on disk");
        }
        if (!std::filesystem::exists(asyncReport.paths.manifestPath)) {
            return fail("Test 2", "Async capture manifest does not exist on disk");
        }
        if (!asyncReport.paths.profilePath.empty()) {
            return fail("Test 2", "Capture without a completed profile exposed profile provenance");
        }

        std::printf("  [PASS] Asynchronous capture verified in %.2f ms\n", asyncReport.writeTimeMs);
    }

    // -------------------------------------------------------------------------
    // Test 3: Statistics & Diagnostics
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Testing Statistics & Diagnostics...\n");
        if (controller.totalCapturesEnqueued() < 1U) {
            return fail("Test 3", "totalCapturesEnqueued count is zero");
        }
        if (controller.totalCapturesCompleted() < 2U) {
            return fail("Test 3", "totalCapturesCompleted count is less than 2");
        }
        if (!controller.lastCompletedSnapshot().has_value()) {
            return fail("Test 3", "lastCompletedSnapshot returned empty");
        }

        std::printf("  [PASS] Statistics verified (Enqueued: %lu, Completed: %lu)\n",
                    static_cast<unsigned long>(controller.totalCapturesEnqueued()),
                    static_cast<unsigned long>(controller.totalCapturesCompleted()));
    }

    // -------------------------------------------------------------------------
    // Test 4: Custom Tag Ingestion and Filename Provenance
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Testing Custom Tag Ingestion and Path Provenance...\n");
        auto reqTagged = SculptureLiveCaptureController::makeSpacebarRequest(
            worldState,
            "tagged_preset",
            "rev_tagged",
            testParams,
            {},
            kWidth,
            kHeight,
            bgra,
            testDir,
            "performance_take_alpha"
        );

        const auto taggedReport = controller.writeImmediate(reqTagged);
        if (!taggedReport.success) {
            return fail("Test 4", "writeImmediate with customTag failed");
        }
        if (taggedReport.paths.pngPath.find("tagged_preset_performance_take_alpha") == std::string::npos) {
            return fail("Test 4", "customTag not reflected in generated pngPath");
        }
        if (!std::filesystem::exists(taggedReport.paths.pngPath) || !std::filesystem::exists(taggedReport.paths.manifestPath)) {
            return fail("Test 4", "tagged artifacts missing on disk");
        }

        // Test without presetName but with customTag
        auto untaggedPresetReq = SculptureLiveCaptureController::makeSpacebarRequest(
            worldState,
            "",
            "",
            testParams,
            {},
            kWidth,
            kHeight,
            bgra,
            testDir,
            "solo_session_42"
        );
        const auto reportSolo = controller.writeImmediate(untaggedPresetReq);
        if (!reportSolo.success) {
            return fail("Test 4", "writeImmediate with empty preset and customTag failed");
        }
        if (reportSolo.paths.pngPath.find("snapshot_solo_session_42_") == std::string::npos) {
            return fail("Test 4", "customTag not reflected in snapshot path with empty preset");
        }
        std::printf("  [PASS] Custom tag verified: %s\n", taggedReport.paths.pngPath.c_str());
    }

    // Hold the worker inside its callback: this deterministically tests active
    // task accounting, not a race against how quickly the filesystem writes.
    for (bool countLimit : {false, true}) {
        SculptureLiveCaptureController bounded(testDir,
            {countLimit ? 1U : 4U, countLimit ? 1024U : 16U});
        LiveCaptureRequest request;
        request.directory = testDir;
        request.width = request.height = 1;
        request.bgraPixels.resize(4, 255);
        request.bgraPixels.reserve(16); // charge retained storage, not just size
        std::promise<void> entered, release;
        auto enteredFuture = entered.get_future();
        auto releaseFuture = release.get_future();
        if (!bounded.enqueueCapture(std::move(request), [&](const auto&) {
            entered.set_value();
            releaseFuture.wait();
            throw std::runtime_error("intentional callback failure");
        })) return fail("Budget", "first request rejected");
        if (enteredFuture.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
            release.set_value();
            return fail("Budget", "worker did not enter callback");
        }
        LiveCaptureRequest extra;
        extra.directory = testDir;
        extra.width = extra.height = 1;
        extra.bgraPixels.resize(4, 255);
        const bool accountingOk = bounded.pendingCaptureCount() == 0
            && bounded.outstandingCaptureCount() == 1
            && bounded.outstandingPixelBytes() == 16;
        const bool rejected = !bounded.enqueueCapture(extra);
        release.set_value(); // Never leave a blocked worker on test failure.
        if (!accountingOk || !rejected || bounded.rejectedCaptureCount() != 1)
            return fail("Budget", "active task escaped budget");
        for (int i = 0; i < 500 && bounded.outstandingCaptureCount(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (bounded.outstandingCaptureCount() || bounded.outstandingPixelBytes())
            return fail("Budget", "callback exception leaked reservation");
        std::promise<bool> saved;
        auto savedFuture = saved.get_future();
        if (!bounded.enqueueCapture(extra, [&](const auto& report) { saved.set_value(report.success); }))
            return fail("Budget", "budget not reusable");
        if (savedFuture.wait_for(std::chrono::seconds(5)) != std::future_status::ready
            || !savedFuture.get()) return fail("Budget", "worker did not survive callback failure");
    }
    {
        SculptureLiveCaptureController disabled(testDir, {0, 0});
        if (disabled.enqueueCapture({}) || disabled.totalCapturesEnqueued() != 0)
            return fail("Budget", "zero limits did not close admission");
    }

    // Cleanup temporary test directory
    try {
        std::filesystem::remove_all(testDir);
    } catch (...) {}

    std::printf("===================================================================\n");
    std::printf("[test_sculpture_live_capture_controller] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
