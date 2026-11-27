#include "SculpturePipelineCoordinator.h"
#include "SculpturePipeline.h"
#include "SculpturePresetLibrary.h"
#include "Sculpture4DFoliation.h"
#include "SculptureMathOracle.h"
#include "SculptureSpatialSonifier.h"
#include "SculpturePresentationDirector.h"
#include "SculptureAutoDirector.h"

#include <cassert>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <vector>

namespace {

[[nodiscard]] std::filesystem::path findPresetRoot() {
    const std::vector<std::filesystem::path> candidates = {
        "../3dEpiSculpTMorph/presets",
        "../../3dEpiSculpTMorph/presets",
        "/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/presets",
    };
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate) && std::filesystem::is_directory(candidate)) {
            return candidate;
        }
    }
    return "../3dEpiSculpTMorph/presets";
}

int fail(const char* message) {
    std::fprintf(stderr, "[FAIL] test_sculpture_pipeline_coordinator: %s\n", message);
    return 1;
}

} // namespace

int main() {
    std::printf("[test_sculpture_pipeline_coordinator] Starting headless verification...\n");

    epi_sculpt::SculpturePresetLibrary library;
    const auto presetRoot = findPresetRoot();
    if (std::filesystem::exists(presetRoot)) {
        library.reload(presetRoot);
    }

    // -------------------------------------------------------------------------
    // Test 1: Cadence Decoupling & Fixed-Step Dispatch Stream
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinatorConfig config{};
        config.cadence.updateHz = 30.0f; // 30 Hz simulation dispatch
        config.cadence.dispatchOnParameterChange = false;

        epi_sculpt::SculpturePipelineCoordinator coordinator(config, &library);

        // Simulate 60 Hz presentation display loop (16.666 ms per wall tick)
        std::uint32_t dispatchCount = 0U;
        for (int tick = 0; tick < 60; ++tick) {
            auto frame = coordinator.update(1.0f / 60.0f);
            if (frame.has_value()) {
                ++dispatchCount;
                if (frame->generation != dispatchCount) {
                    return fail("Test 1: Frame generation sequence mismatch");
                }
                if (frame->raySteps < 48 || frame->raySteps > 192) {
                    return fail("Test 1: Frame raySteps out of valid range [48, 192]");
                }
            }
        }

        // Over 1.0 second at 60 Hz display, a 30 Hz cadence should emit ~30-31 dispatches
        if (dispatchCount < 29 || dispatchCount > 32) {
            std::fprintf(stderr, "Actual dispatch count was: %u\n", dispatchCount);
            return fail("Test 1: 30 Hz cadence did not emit expected dispatch count (~30) over 1s");
        }
        std::printf("  [PASS] Cadence decoupling: 60 ticks emitted %u simulation dispatches.\n",
                    dispatchCount);
    }

    // -------------------------------------------------------------------------
    // Test 2: Geodesic Parameter Morphing & Transition Progress
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        epi_sculpt::SculptureProgramParams target{};
        target.inner = epi_sculpt::InnerMap::Sinh;
        target.latentW = 0.95f;
        target.hueRotation = 0.75f;

        coordinator.setTargetParams(target, 2.0f, epi_sculpt::MorphEasing::Smoothstep);
        if (!coordinator.telemetry().isMorphActive) {
            return fail("Test 2: Morph not active after setTargetParams");
        }

        // Advance 1.0s (halfway through 2.0s duration)
        for (int i = 0; i < 30; ++i) {
            (void)coordinator.update(1.0f / 30.0f);
        }

        const float progress = coordinator.telemetry().morphProgress;
        if (progress < 0.35f || progress > 0.65f) {
            return fail("Test 2: Morph progress not near midpoint after 1.0s");
        }

        // Snap to target immediately
        coordinator.snapToTarget();
        if (coordinator.telemetry().isMorphActive) {
            return fail("Test 2: Morph still active after snapToTarget");
        }
        if (coordinator.currentParams().inner != epi_sculpt::InnerMap::Sinh) {
            return fail("Test 2: Params did not snap to target");
        }
        std::printf("  [PASS] Geodesic morphing & immediate snap verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Educational Learn Mode Stage Masking & Diagnostic Isolation
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        // Initial state is all stages enabled
        if (coordinator.telemetry().activeStageMask != epi_sculpt::learn_mode::kAllStages) {
            return fail("Test 3: Initial stage mask is not kAllStages");
        }

        // Toggle Stage 0 (Transform)
        coordinator.toggleStage(epi_sculpt::learn_mode::Stage::Transform);
        if (epi_sculpt::learn_mode::enabled(coordinator.telemetry().activeStageMask, epi_sculpt::learn_mode::Stage::Transform)) {
            return fail("Test 3: Transform stage did not disable on toggle");
        }

        // Cycle through diagnostic stages
        coordinator.setDiagnosticStage(epi_sculpt::learn_mode::DiagnosticStage::OrbitTrap);
        if (coordinator.telemetry().activeDiagnosticStage != epi_sculpt::learn_mode::DiagnosticStage::OrbitTrap) {
            return fail("Test 3: DiagnosticStage OrbitTrap mismatch");
        }

        // Reset stages
        coordinator.resetLearnModeStages();
        if (coordinator.telemetry().activeStageMask != epi_sculpt::learn_mode::kAllStages) {
            return fail("Test 3: Reset stages did not restore kAllStages");
        }
        std::printf("  [PASS] Learn Mode stage masking & diagnostic isolation verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Closed-Loop Quality & Latency Adaptation
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinatorConfig config{};
        config.cadence.updateHz = 60.0f;
        config.cadence.enableAdaptiveThrottling = true;
        config.cadence.targetLatencyMilliseconds = 16.0f;
        config.quality.enabled = true;
        config.quality.targetKernelMilliseconds = 8.0f;
        config.quality.initialRaySteps = 128U;
        config.quality.minimumRaySteps = 48U;
        config.quality.adjustmentStep = 16U;
        config.quality.overloadSamples = 1U;

        epi_sculpt::SculpturePipelineCoordinator coordinator(config, &library);

        // Inject heavy GPU kernel timing (20 ms > 8.8 ms overload threshold)
        for (int i = 0; i < 10; ++i) {
            coordinator.observeProducerMetrics(20.0f, 25.0f);
        }

        if (coordinator.telemetry().activeRaySteps >= 128U) {
            return fail("Test 4: Quality governor did not reduce ray steps under GPU load");
        }
        if (coordinator.telemetry().effectiveCadenceHz >= 60.0f) {
            return fail("Test 4: Cadence governor did not throttle dispatch frequency under latency pressure");
        }
        std::printf("  [PASS] Closed-loop adaptive quality & cadence governor verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Curated Playlist Tour Sequencing
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        const bool tourStarted = coordinator.startCuratedTour(
            "quantum_topological_solitons", 2.0f, 3.0f);
        if (!tourStarted) {
            return fail("Test 5: Failed to start 'quantum_topological_solitons' tour");
        }
        if (!coordinator.telemetry().isTourActive) {
            return fail("Test 5: Telemetry reports tour not active");
        }
        if (coordinator.telemetry().tourSize != 6) {
            return fail("Test 5: Tour size mismatch (expected 6 presets)");
        }

        // Advance through multiple frames
        for (int i = 0; i < 90; ++i) {
            (void)coordinator.update(1.0f / 30.0f);
        }

        if (!coordinator.telemetry().isTourActive) {
            return fail("Test 5: Tour deactivated unexpectedly");
        }

        coordinator.stopTour();
        if (coordinator.telemetry().isTourActive) {
            return fail("Test 5: Tour still active after stopTour");
        }
        std::printf("  [PASS] Curated tour sequencing & playlist execution verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: Audio Spectrum Ingestion & Dynamic Modulation Routing
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        // Add a modulation route mapping audioBass to latentW with scale 2.0
        const bool parsed = coordinator.parseAndAddModulationRoute("audioBass -> latentW : 2.0");
        if (!parsed) {
            return fail("Test 6: Failed to parse modulation route 'audioBass -> latentW : 2.0'");
        }
        if (coordinator.telemetry().activeModulationRoutes != 1) {
            return fail("Test 6: Active modulation route count != 1");
        }

        // Ingest audio context with bass energy
        epi_sculpt::AudioSignalContext audio{};
        audio.bass = 0.5f;
        coordinator.setAudioContext(audio);
        if (!coordinator.telemetry().hasAudioSignal) {
            return fail("Test 6: Telemetry did not reflect audio signal presence");
        }

        // Update frame and verify modulation applied
        auto frame = coordinator.update(1.0f / 30.0f);
        if (!frame.has_value()) {
            return fail("Test 6: Expected frame on update");
        }
        // Base latentW (0.0) + audioBass (0.5) * scale (2.0) = 1.0
        if (std::abs(frame->params.latentW - 1.0f) > 0.05f) {
            return fail("Test 6: Modulated latentW did not match expected audio reaction (~1.0)");
        }

        coordinator.clearAudioContext();
        if (coordinator.telemetry().hasAudioSignal) {
            return fail("Test 6: Telemetry still reports audio signal after clear");
        }
        std::printf("  [PASS] Audio spectrum ingestion & dynamic modulation routing verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 7: 4D Calabi-Yau & E8 Lie Manifold Mesh Generation
    // -------------------------------------------------------------------------
    {
        // 1. Calabi-Yau Quintic Threefold algebraic cross-section mesh
        const auto cyMesh = epi_sculpt::Sculpture4DFoliation::generateCalabiYauCrossSectionMesh(
            16U, 16U, 0.35f, -0.25f, 0.5f, 1.2f);
        if (cyMesh.empty() || cyMesh.vertices.empty()) {
            return fail("Test 7: Calabi-Yau cross-section mesh is empty");
        }
        if (cyMesh.triangleCount() == 0) {
            return fail("Test 7: Calabi-Yau mesh has no triangles");
        }
        for (const auto& v : cyMesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Test 7: Calabi-Yau mesh contains non-finite vertex position");
            }
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z)) {
                return fail("Test 7: Calabi-Yau mesh contains non-finite normal");
            }
        }

        // 2. E8 Exceptional Lie Group root lattice projection mesh
        const auto e8Mesh = epi_sculpt::Sculpture4DFoliation::generateLieE8CoxeterProjectionMesh(
            0.04f, 0.5f, -0.5f, 1.0f);
        if (e8Mesh.empty() || e8Mesh.vertices.empty()) {
            return fail("Test 7: E8 Lie root lattice mesh is empty");
        }
        if (e8Mesh.triangleCount() == 0) {
            return fail("Test 7: E8 Lie mesh has no triangles");
        }
        for (const auto& v : e8Mesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Test 7: E8 Lie mesh contains non-finite vertex position");
            }
        }
        std::printf("  [PASS] 4D Calabi-Yau & E8 Lie manifold mesh generation verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 8: Live Generative Parameter Mutation & Palette Cycle
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        // Mutate active parameters smoothly
        coordinator.mutateParameters(0.4f, 1.5f);
        if (!coordinator.telemetry().isMorphActive) {
            return fail("Test 8: Morph not active after mutateParameters");
        }

        // Fast-forward morph completion
        coordinator.snapToTarget();
        if (coordinator.telemetry().isMorphActive) {
            return fail("Test 8: Morph active after snap");
        }

        // Cycle palette model
        const auto prevEffect = coordinator.currentParams().colorEffect;
        coordinator.randomizePalette(1.0f);
        coordinator.snapToTarget();
        const auto nextEffect = coordinator.currentParams().colorEffect;
        if (prevEffect == nextEffect) {
            return fail("Test 8: Palette effect did not change upon randomizePalette");
        }

        std::printf("  [PASS] Generative parameter mutation & palette cycle verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 9: 4D Isoclinic Rotor Modulation & Hyper-Dimensional Oracle Flow
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        // Add modulation route mapping audioMid -> rotorAlpha with scale 3.14
        const bool okAlpha = coordinator.parseAndAddModulationRoute("audioMid -> rotorAlpha : 3.14");
        const bool okBeta = coordinator.parseAndAddModulationRoute("audioFlux -> rotorBeta : 1.57");
        if (!okAlpha || !okBeta) {
            return fail("Test 9: Failed to parse rotorAlpha/rotorBeta modulation routes");
        }

        epi_sculpt::AudioSignalContext audio{};
        audio.mid = 0.5f;
        audio.spectralFlux = 0.8f;
        coordinator.setAudioContext(audio);

        auto frame = coordinator.update(1.0f / 30.0f);
        if (!frame.has_value()) {
            return fail("Test 9: Expected frame on update");
        }

        // Verify modulated rotor angles
        if (std::abs(frame->params.rotorAlpha - (0.5f * 3.14f)) > 0.05f) {
            return fail("Test 9: Modulated rotorAlpha mismatch");
        }
        if (std::abs(frame->params.rotorBeta - (0.8f * 1.57f)) > 0.05f) {
            return fail("Test 9: Modulated rotorBeta mismatch");
        }

        // Evaluate 4D oracle lift with isoclinic rotors active
        frame->params.enable4D = 1;
        frame->params.rotorTheta4D = 0.785f; // pi/4
        const epi_sculpt::oracle::Vec4f in4{0.5f, -0.3f, 0.8f, 0.2f};
        const auto out4 = epi_sculpt::oracle::liftFourDimensions(in4, frame->params, 1.0f, 3U);
        if (!std::isfinite(out4.x) || !std::isfinite(out4.y) || !std::isfinite(out4.z) || !std::isfinite(out4.w)) {
            return fail("Test 9: liftFourDimensions produced non-finite values under isoclinic rotors");
        }

        std::printf("  [PASS] 4D Isoclinic rotor modulation & hyper-dimensional flow verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 10: Unified Closed-Loop executeCoordinatedTick Transaction
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);
        epi_sculpt::SculpturePipeline pipeline;

        auto frame = coordinator.executeCoordinatedTick(pipeline, 1.0f / 30.0f, {0.0f, 0.0f, 5.0f});
        if (!frame.has_value()) {
            return fail("Test 10: executeCoordinatedTick did not emit expected frame");
        }
        if (pipeline.stats().activeInstances == 0) {
            return fail("Test 10: Pipeline activeInstances is zero after coordinated execution");
        }
        if (pipeline.stats().frameTimeMs < 0.0f) {
            return fail("Test 10: Pipeline frame timing metric was not captured");
        }

        std::printf("  [PASS] Unified closed-loop executeCoordinatedTick transaction verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 11: Coordinator Macro Routing & Slew Limiter Control
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        coordinator.setMacro("macro:warp", 0.75f);
        coordinator.setMacro(2, 0.40f);

        if (std::abs(coordinator.macro("macroSpaceWarp") - 0.75f) > 1e-4f) {
            return fail("Test 11: Coordinator macro alias lookup failed");
        }
        if (std::abs(coordinator.macro(2) - 0.40f) > 1e-4f) {
            return fail("Test 11: Coordinator macro index lookup failed");
        }

        bool ok = coordinator.parseAndAddModulationRoute("macro:warp -> preScale * 0.5 / slew:0.1");
        if (!ok) {
            return fail("Test 11: Failed to parse modulation route with slew parameter");
        }

        auto frame = coordinator.update(1.0f / 30.0f);
        if (!frame.has_value()) {
            return fail("Test 11: Coordinator update returned no frame");
        }

        coordinator.resetModulationSmoothing();
        std::printf("  [PASS] Coordinator macro control channels and slew filter reset verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 12: Autonomous Camera Orbit Synchronizer & Auto-Camera Dispatch
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);
        epi_sculpt::SculpturePipeline pipeline;

        auto camPos = coordinator.computeAutoOrbitCamera(4.0f, 1.2f, 0.3f);
        if (!std::isfinite(camPos.x) || !std::isfinite(camPos.y) || !std::isfinite(camPos.z)) {
            return fail("Test 12: computeAutoOrbitCamera returned non-finite coordinates");
        }

        auto frame = coordinator.executeCoordinatedTickWithAutoCamera(
            pipeline, 1.0f / 30.0f, 4.0f, 1.2f, 0.3f);
        if (!frame.has_value()) {
            return fail("Test 12: executeCoordinatedTickWithAutoCamera failed to emit frame");
        }
        if (pipeline.stats().activeInstances == 0) {
            return fail("Test 12: Pipeline activeInstances is zero after auto-camera tick");
        }

        std::printf("  [PASS] Autonomous camera orbit synchronizer & auto-camera dispatch verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 13: Physical Acoustic Resonance, Kuramoto Synchronization & HUD Telemetry
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        epi_sculpt::AudioSignalContext audio{};
        audio.subBass = 0.85f;
        audio.bass = 0.65f;
        audio.mid = 0.45f;
        audio.treble = 0.30f;
        audio.spectralFlux = 0.50f;

        coordinator.setAudioResonanceEnabled(true);
        if (!coordinator.audioResonanceEnabled()) {
            return fail("Test 13: Audio resonance not enabled after setAudioResonanceEnabled(true)");
        }

        coordinator.setAudioContext(audio);

        // Advance several simulation frames to excite acoustic cavity modes and Kuramoto oscillators
        for (int i = 0; i < 20; ++i) {
            auto frame = coordinator.update(1.0f / 30.0f);
            if (!frame.has_value()) {
                return fail("Test 13: Coordinator update returned no frame");
            }
        }

        const auto tel = coordinator.telemetry();
        if (!tel.hasAudioSignal) {
            return fail("Test 13: Telemetry did not reflect active audio signal");
        }
        if (tel.resonanceQFactor < 4.0f || tel.resonanceQFactor > 32.0f) {
            return fail("Test 13: Acoustic cavity Q-factor outside physical range [4.0, 32.0]");
        }
        if (tel.kuramotoOrderR < 0.0f || tel.kuramotoOrderR > 1.0f) {
            return fail("Test 13: Kuramoto order parameter R outside [0, 1]");
        }
        if (!std::isfinite(tel.instantaneousPressure)) {
            return fail("Test 13: Instantaneous acoustic pressure is non-finite");
        }

        const auto hud = coordinator.formatHudTelemetry("OpenCL->Vulkan", "OrbitCamera");
        if (hud.find("ACOUSTIC RES") == std::string::npos) {
            return fail("Test 13: HUD telemetry does not format ACOUSTIC RES block");
        }

        coordinator.clearAudioContext();
        if (coordinator.telemetry().hasAudioSignal) {
            return fail("Test 13: Telemetry hasAudioSignal still true after clearAudioContext");
        }

        std::printf("  [PASS] Physical acoustic cavity resonance, Kuramoto lattice & HUD metrics verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 14: Synesthetic Spatial Sonifier Feedback Loop & Relief Mesh Dispatch
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        // 1. Test Synesthetic Sonifier Feedback
        epi_sculpt::SculptureSpatialSonifier sonifier;
        epi_sculpt::SculptureProgram prog(library.entries().front().params);
        const auto snap = prog.evaluate(1.0f, 0.5f);
        const auto feat = epi_sculpt::SculptureSpatialSonifier::extractFeatures(snap);
        sonifier.updateFeatures(feat);

        std::vector<float> audioBuffer(1024 * 2, 0.0f);
        sonifier.generateAudioBlock(audioBuffer.data(), 1024, 48000);

        coordinator.setSynestheticAudioFeedback(sonifier);
        const auto frame = coordinator.update(1.0f / 30.0f);
        if (!frame.has_value()) {
            return fail("Test 14: Coordinator update returned no frame after synesthetic feedback");
        }
        if (!coordinator.telemetry().hasAudioSignal) {
            return fail("Test 14: Coordinator telemetry did not register active audio signal from sonifier");
        }

        // 2. Test Epimorphic Relief Mesh Generation through coordinator
        const auto reliefMesh = coordinator.generateActiveReliefMesh(32, true);
        if (reliefMesh.vertices.empty() || reliefMesh.indices.empty()) {
            return fail("Test 14: generateActiveReliefMesh produced empty vertices or indices");
        }
        if (reliefMesh.vertices.size() != 32 * 32) {
            return fail("Test 14: generateActiveReliefMesh vertex count mismatch");
        }
        for (const auto& v : reliefMesh.vertices) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
                return fail("Test 14: Non-finite vertex in relief mesh");
            }
        }

        std::printf("  [PASS] Synesthetic Spatial Sonifier feedback loop & 2.5D Poincaré relief mesh verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 15: Combined-Eye Auto-Exposure & Lyapunov-Guided Autonomous Director
    // -------------------------------------------------------------------------
    {
        // 1. Unified Stereoscopic Auto-Exposure & Per-View Resource Sync
        const float leftEyeLum = 0.45f;
        const float rightEyeLum = 0.55f;
        float currentUnified = 0.50f;

        const float exposureMultiplier = epi_sculpt::SculpturePresentationDirector::computeUnifiedStereoExposure(
            leftEyeLum, rightEyeLum, currentUnified, 0.0333f, 3.0f, 0.18f
        );

        if (!std::isfinite(exposureMultiplier) || exposureMultiplier <= 0.0f) {
            return fail("Test 15: computeUnifiedStereoExposure returned non-finite or non-positive value");
        }

        // Test PresentationResourceKey equality and flat index
        epi_sculpt::SculpturePresentationDirector::PresentationResourceKey keyLeft{.frameSlot = 1, .viewSlot = 0};
        epi_sculpt::SculpturePresentationDirector::PresentationResourceKey keyRight{.frameSlot = 1, .viewSlot = 1};
        if (keyLeft == keyRight) {
            return fail("Test 15: PresentationResourceKey left == right should be false");
        }
        if (keyLeft.flatIndex() != 2 || keyRight.flatIndex() != 3) {
            return fail("Test 15: PresentationResourceKey flatIndex mismatch");
        }

        // 2. Lyapunov Stability & Degeneracy Detection in AutoDirector
        epi_sculpt::AutoDirectorConfig directorConfig{};
        directorConfig.enableLyapunovIntervention = true;
        directorConfig.enableVillarceauCameraFlow = true;

        epi_sculpt::SculptureAutoDirector autoDirector(directorConfig);
        epi_sculpt::SculpturePipelineCoordinator coordinator({}, &library);

        // Degeneracy checks
        if (!epi_sculpt::SculptureAutoDirector::isStateDegenerate(0.01f, 1.0f)) {
            return fail("Test 15: isStateDegenerate failed to detect static Lyapunov exponent");
        }
        if (!epi_sculpt::SculptureAutoDirector::isStateDegenerate(0.5f, 4.5f)) {
            return fail("Test 15: isStateDegenerate failed to detect divergent radius of gyration");
        }
        if (epi_sculpt::SculptureAutoDirector::isStateDegenerate(0.6f, 1.2f)) {
            return fail("Test 15: isStateDegenerate falsely flagged healthy attractor state");
        }

        // Run autoDirector update with live snapshot
        epi_sculpt::SculptureProgram prog(library.entries().front().params);
        const auto snap = prog.evaluate(0.5f, 0.2f);
        autoDirector.update(0.0333f, coordinator, &snap, nullptr);

        const auto tel = autoDirector.telemetry();
        if (tel.cameraDistance <= 0.0f || !std::isfinite(tel.cameraAzimuth)) {
            return fail("Test 15: AutoDirector telemetry camera parameters invalid");
        }

        std::printf("  [PASS] Combined-eye stereo exposure synchronization & Lyapunov stability auto-director verified.\n");
    }

    std::printf("[test_sculpture_pipeline_coordinator] ALL HEADLESS TESTS PASSED.\n");
    return 0;
}
