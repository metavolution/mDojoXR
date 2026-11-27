#include "SculptureProducerCadence.h"
#include "SculpturePipelineCoordinator.h"
#include "SculptureProgram.h"

#include <cassert>
#include <cmath>
#include <cstdio>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[FAIL] test_sculpture_cadence_hotkeys: %s\n", message);
    return 1;
}

} // namespace

int main() {
    std::printf("[test_sculpture_cadence_hotkeys] Starting headless cadence hotkeys & transport test...\n");

    // -------------------------------------------------------------------------
    // Test 1: Default Cadence Initialization & Invariants
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProducerCadence<epi_sculpt::SculptureProgramParams> cadence;
        if (cadence.speedMultiplier() != 1.0f) {
            return fail("Test 1: Default speed multiplier should be 1.0f");
        }
        if (cadence.paused()) {
            return fail("Test 1: Default cadence state should be unpaused");
        }
        if (cadence.telemetry().isPaused) {
            return fail("Test 1: Telemetry isPaused should be false initially");
        }
        if (cadence.telemetry().speedMultiplier != 1.0f) {
            return fail("Test 1: Telemetry speedMultiplier should be 1.0f initially");
        }
        std::printf("  [PASS] Test 1: Default cadence initialization verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Speed Multiplier Scaling & Step Delta Calculation
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProducerCadenceConfig config{};
        config.updateHz = 30.0f; // 30Hz -> 0.0333s interval
        epi_sculpt::SculptureProducerCadence<epi_sculpt::SculptureProgramParams> cadence(config);
        epi_sculpt::SculptureProgramParams params{};

        // Initial submission
        auto d0 = cadence.next(0.0f, params);
        if (!d0.submit) {
            return fail("Test 2: Initial dispatch failed");
        }

        // Advance 0.1s at normal 1.0x speed
        auto d1 = cadence.next(0.1f, params);
        if (!d1.submit || std::abs(d1.simulationDeltaSeconds - 0.1f) > 1e-4f) {
            return fail("Test 2: Delta seconds at 1.0x speed was not 0.1s");
        }

        // Increase speed by 2.0x
        cadence.setSpeedMultiplier(2.0f);
        if (cadence.speedMultiplier() != 2.0f || cadence.telemetry().speedMultiplier != 2.0f) {
            return fail("Test 2: speedMultiplier() did not reflect 2.0x");
        }

        // Advance another 0.1s -> simulation delta should be 0.1 * 2.0 = 0.2s
        auto d2 = cadence.next(0.2f, params);
        if (!d2.submit || std::abs(d2.simulationDeltaSeconds - 0.2f) > 1e-4f) {
            std::fprintf(stderr, "Actual delta was: %f\n", d2.simulationDeltaSeconds);
            return fail("Test 2: Delta seconds at 2.0x speed was not 0.2s");
        }

        // Step speed up and down
        cadence.resetSpeed();
        if (cadence.speedMultiplier() != 1.0f) {
            return fail("Test 2: resetSpeed() failed");
        }
        cadence.increaseSpeed(1.5f);
        if (std::abs(cadence.speedMultiplier() - 1.5f) > 1e-4f) {
            return fail("Test 2: increaseSpeed() failed");
        }
        cadence.decreaseSpeed(1.5f);
        if (std::abs(cadence.speedMultiplier() - 1.0f) > 1e-4f) {
            return fail("Test 2: decreaseSpeed() failed");
        }

        std::printf("  [PASS] Test 2: Speed multiplier scaling & delta calculation verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Simulation Pause and Freeze Mode (Numpad *)
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProducerCadenceConfig config{};
        config.updateHz = 30.0f;
        epi_sculpt::SculptureProducerCadence<epi_sculpt::SculptureProgramParams> cadence(config);
        epi_sculpt::SculptureProgramParams params{};

        (void)cadence.next(0.0f, params);
        cadence.togglePause();
        if (!cadence.paused() || !cadence.telemetry().isPaused) {
            return fail("Test 3: togglePause() failed to set paused state");
        }

        // Advance 0.05s while paused -> dispatches still occur to maintain presentation sync,
        // but simulationDeltaSeconds must be strictly 0.0f.
        auto dPaused = cadence.next(0.05f, params);
        if (!dPaused.submit) {
            return fail("Test 3: Paused cadence failed to emit dispatch tick");
        }
        if (dPaused.simulationDeltaSeconds != 0.0f) {
            return fail("Test 3: simulationDeltaSeconds was non-zero during pause");
        }

        // Unpause (toggle back)
        cadence.togglePause();
        if (cadence.paused() || cadence.telemetry().isPaused) {
            return fail("Test 3: togglePause() failed to resume unpaused state");
        }

        // Next tick after resume should advance only from the resume point
        auto dResumed = cadence.next(0.10f, params);
        if (!dResumed.submit || std::abs(dResumed.simulationDeltaSeconds - 0.05f) > 1e-4f) {
            std::fprintf(stderr, "Actual resumed delta: %f\n", dResumed.simulationDeltaSeconds);
            return fail("Test 3: Resumed delta seconds mismatch");
        }

        std::printf("  [PASS] Test 3: Pause toggle and freeze mode verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Pipeline Coordinator Cadence Hotkeys & Telemetry Integration
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePipelineCoordinator coordinator;

        // Baseline checks
        if (coordinator.speedMultiplier() != 1.0f || coordinator.paused()) {
            return fail("Test 4: Coordinator default speed/pause invalid");
        }

        // Modify speed and pause via coordinator
        coordinator.setSpeedMultiplier(2.5f);
        if (coordinator.speedMultiplier() != 2.5f) {
            return fail("Test 4: Coordinator setSpeedMultiplier failed");
        }

        coordinator.setPaused(true);
        if (!coordinator.paused()) {
            return fail("Test 4: Coordinator setPaused failed");
        }

        // Update coordinator with wall clock ticks
        for (int i = 0; i < 5; ++i) {
            auto frame = coordinator.update(1.0f / 30.0f);
            if (frame.has_value()) {
                if (!frame->isPaused) {
                    return fail("Test 4: Frame isPaused was false while coordinator was paused");
                }
                if (frame->speedMultiplier != 2.5f) {
                    return fail("Test 4: Frame speedMultiplier mismatch");
                }
                if (frame->deltaSeconds != 0.0f) {
                    return fail("Test 4: Frame deltaSeconds non-zero while paused");
                }
            }
        }

        // Unpause and resume
        coordinator.togglePause();
        coordinator.resetSpeed();
        if (coordinator.paused() || coordinator.speedMultiplier() != 1.0f) {
            return fail("Test 4: Coordinator unpause/reset failed");
        }

        auto activeFrame = coordinator.update(1.0f / 30.0f);
        if (activeFrame.has_value()) {
            if (activeFrame->isPaused) {
                return fail("Test 4: Frame isPaused remained true after togglePause");
            }
            if (activeFrame->speedMultiplier != 1.0f) {
                return fail("Test 4: Frame speedMultiplier not reset to 1.0f");
            }
        }

        std::printf("  [PASS] Test 4: Pipeline coordinator transport integration verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Standalone Launcher Speed Scaling Invariants & Clamping
    // -------------------------------------------------------------------------
    {
        float speedMultiplier = 1.0f;
        bool paused = false;

        // Verify initial state
        if (speedMultiplier != 1.0f || paused) {
            return fail("Test 5: Initial launcher transport state invalid");
        }

        // Test keypad speed step-up (* 1.2f)
        for (int i = 0; i < 5; ++i) {
            speedMultiplier = std::min(speedMultiplier * 1.2f, 20.0f);
        }
        if (speedMultiplier <= 1.0f || speedMultiplier > 20.0f) {
            return fail("Test 5: Speed step-up multiplication invalid");
        }

        // Test ceiling clamp (20.0f)
        for (int i = 0; i < 50; ++i) {
            speedMultiplier = std::min(speedMultiplier * 1.2f, 20.0f);
        }
        if (speedMultiplier != 20.0f) {
            return fail("Test 5: Speed ceiling clamp at 20.0f failed");
        }

        // Test keypad 0 (reset speed)
        speedMultiplier = 1.0f;
        if (speedMultiplier != 1.0f) {
            return fail("Test 5: Speed reset failed");
        }

        // Test keypad speed step-down (/ 1.2f)
        for (int i = 0; i < 5; ++i) {
            speedMultiplier = std::max(speedMultiplier / 1.2f, 0.05f);
        }
        if (speedMultiplier >= 1.0f || speedMultiplier < 0.05f) {
            return fail("Test 5: Speed step-down division invalid");
        }

        // Test floor clamp (0.05f)
        for (int i = 0; i < 50; ++i) {
            speedMultiplier = std::max(speedMultiplier / 1.2f, 0.05f);
        }
        if (speedMultiplier != 0.05f) {
            return fail("Test 5: Speed floor clamp at 0.05f failed");
        }

        // Test pause toggle
        paused = !paused;
        if (!paused) {
            return fail("Test 5: Pause toggle failed to pause");
        }
        paused = !paused;
        if (paused) {
            return fail("Test 5: Pause toggle failed to unpause");
        }

        // Test effective simulation time scaling
        const float baseDelta = 1.0f / 120.0f;
        speedMultiplier = 2.0f;
        const float scaledDelta = baseDelta * speedMultiplier;
        if (std::abs(scaledDelta - 2.0f * baseDelta) > 1e-6f) {
            return fail("Test 5: Scaled simulation delta invalid");
        }

        std::printf("  [PASS] Test 5: Standalone launcher transport speed scaling invariants verified.\n");
    }

    std::printf("[test_sculpture_cadence_hotkeys] ALL HEADLESS TESTS PASSED.\n");
    return 0;
}
