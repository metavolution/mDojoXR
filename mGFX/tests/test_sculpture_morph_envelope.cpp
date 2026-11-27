#include "SculptureMorphChoreographer.h"
#include "SculpturePipeline.h"
#include "SculpturePipelineCoordinator.h"
#include "SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

void test_spring_critically_damped() {
    std::cout << "[TestMorphEnvelope] Testing critically damped spring dynamics (zeta = 1.0)..." << std::endl;

    const float zeta = 1.0f;
    const float omega_n = 6.0f;

    // t = 0 -> exactly 0.0
    const float x0 = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(0.0f, zeta, omega_n, 0.0f);
    assert(std::abs(x0 - 0.0f) < 1e-6f);

    float maxVal = 0.0f;
    float prevVal = -1.0f;

    // Evaluate over trajectory [0, 2.0] seconds
    for (float t = 0.0f; t <= 2.0f; t += 0.01f) {
        const float val = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(t, zeta, omega_n, 0.0f);
        assert(val >= prevVal - 1e-6f); // Strictly monotonic
        if (val > maxVal) maxVal = val;
        prevVal = val;
    }

    // Must never overshoot 1.0
    assert(maxVal <= 1.0f + 1e-5f);

    // Convergence check at t = 1.5s (for omega_n=6, x(1.5) approx 0.9988, x(2.0) > 0.9999)
    const float xEnd = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(1.5f, zeta, omega_n, 0.0f);
    assert(xEnd > 0.995f);

    std::cout << "  [PASS] Critically damped spring monotonicity and convergence verified (max=" << maxVal << ", end=" << xEnd << ")." << std::endl;
}

void test_spring_underdamped_overshoot_and_decay() {
    std::cout << "[TestMorphEnvelope] Testing underdamped spring oscillation & overshoot (zeta = 0.5)..." << std::endl;

    const float zeta = 0.5f;
    const float omega_n = 6.0f;

    const float x0 = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(0.0f, zeta, omega_n, 0.0f);
    assert(std::abs(x0 - 0.0f) < 1e-6f);

    float peakVal = 0.0f;
    for (float t = 0.0f; t <= 3.0f; t += 0.01f) {
        const float val = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(t, zeta, omega_n, 0.0f);
        if (val > peakVal) peakVal = val;
    }

    // For zeta = 0.5, theoretical peak overshoot is approx 1.163
    assert(peakVal > 1.10f && peakVal < 1.25f);

    // Verify decay towards equilibrium
    const float x3 = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(3.0f, zeta, omega_n, 0.0f);
    assert(std::abs(x3 - 1.0f) < 0.01f);

    std::cout << "  [PASS] Underdamped spring peak overshoot (" << peakVal << ") and decayed equilibrium verified." << std::endl;
}

void test_spring_overdamped_dynamics() {
    std::cout << "[TestMorphEnvelope] Testing overdamped spring dynamics (zeta = 2.0)..." << std::endl;

    const float zeta = 2.0f;
    const float omega_n = 6.0f;

    const float x0 = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(0.0f, zeta, omega_n, 0.0f);
    assert(std::abs(x0 - 0.0f) < 1e-6f);

    float prevVal = 0.0f;
    for (float t = 0.01f; t <= 3.0f; t += 0.01f) {
        const float val = epi_sculpt::SculptureMorphChoreographer::evaluateSpring(t, zeta, omega_n, 0.0f);
        assert(val >= prevVal); // Monotonically increasing
        assert(val <= 1.0f + 1e-6f); // No overshoot
        prevVal = val;
    }

    std::cout << "  [PASS] Overdamped spring non-oscillatory dynamics verified." << std::endl;
}

void test_cubic_bezier_evaluation() {
    std::cout << "[TestMorphEnvelope] Testing cubic Bezier curve evaluation..." << std::endl;

    // Standard CSS ease: cubic-bezier(0.25, 0.1, 0.25, 1.0)
    const float b0 = epi_sculpt::SculptureMorphChoreographer::evaluateCubicBezier(0.0f, 0.25f, 0.10f, 0.25f, 1.00f);
    const float b1 = epi_sculpt::SculptureMorphChoreographer::evaluateCubicBezier(1.0f, 0.25f, 0.10f, 0.25f, 1.00f);

    assert(std::abs(b0 - 0.0f) < 1e-5f);
    assert(std::abs(b1 - 1.0f) < 1e-5f);

    // Symmetric S-Curve EaseInOut: cubic-bezier(0.42, 0.0, 0.58, 1.0)
    const float midVal = epi_sculpt::SculptureMorphChoreographer::evaluateCubicBezier(0.5f, 0.42f, 0.00f, 0.58f, 1.00f);
    assert(std::abs(midVal - 0.5f) < 1e-3f);

    // Monotonicity check
    float prev = 0.0f;
    for (float t = 0.0f; t <= 1.0f; t += 0.02f) {
        const float val = epi_sculpt::SculptureMorphChoreographer::evaluateCubicBezier(t, 0.25f, 0.10f, 0.25f, 1.00f);
        assert(val >= prev - 1e-5f);
        prev = val;
    }

    std::cout << "  [PASS] Cubic Bezier boundary conditions and S-curve symmetry verified." << std::endl;
}

void test_back_overshoot_and_bounce() {
    std::cout << "[TestMorphEnvelope] Testing BackOvershoot and BounceOut easings..." << std::endl;

    // BackOvershoot should exceed 1.0 near t = 0.8
    float maxOvershoot = 0.0f;
    for (float t = 0.0f; t <= 1.0f; t += 0.01f) {
        const float val = epi_sculpt::SculptureMorphChoreographer::evaluateEasing(t, epi_sculpt::MorphEasing::BackOvershoot);
        if (val > maxOvershoot) maxOvershoot = val;
    }
    assert(maxOvershoot > 1.05f);

    const float backEnd = epi_sculpt::SculptureMorphChoreographer::evaluateEasing(1.0f, epi_sculpt::MorphEasing::BackOvershoot);
    assert(std::abs(backEnd - 1.0f) < 1e-5f);

    // BounceOut endpoints
    const float bounce0 = epi_sculpt::SculptureMorphChoreographer::evaluateEasing(0.0f, epi_sculpt::MorphEasing::BounceOut);
    const float bounce1 = epi_sculpt::SculptureMorphChoreographer::evaluateEasing(1.0f, epi_sculpt::MorphEasing::BounceOut);
    assert(std::abs(bounce0 - 0.0f) < 1e-5f);
    assert(std::abs(bounce1 - 1.0f) < 1e-5f);

    std::cout << "  [PASS] BackOvershoot (max=" << maxOvershoot << ") and BounceOut verified." << std::endl;
}

void test_choreographer_envelope_integration() {
    std::cout << "[TestMorphEnvelope] Testing SculptureMorphChoreographer with underdamped spring envelope..." << std::endl;

    epi_sculpt::SculptureMorphChoreographer choreo;

    epi_sculpt::SculptureProgramParams pA{};
    pA.worldScale = 1.0f;
    epi_sculpt::SculptureProgramParams pB{};
    pB.worldScale = 2.0f;

    epi_sculpt::MorphEnvelopeConfig envConfig{};
    envConfig.easing = epi_sculpt::MorphEasing::SpringUnderdamped;
    envConfig.spring.dampingRatio = 0.4f;
    envConfig.spring.naturalFrequency = 8.0f;
    envConfig.overshootScale = 1.2f;

    choreo.setSource(pA);
    choreo.setTarget(pB, 1.0f, envConfig);

    assert(choreo.isActive());

    float maxWorldScale = 0.0f;
    for (int frame = 0; frame < 60; ++frame) {
        choreo.update(0.01667f);
        const float ws = choreo.currentParams().worldScale;
        if (ws > maxWorldScale) maxWorldScale = ws;
    }

    // Underdamped spring should have caused worldScale to overshoot target 2.0
    assert(maxWorldScale > 2.05f);

    // Step remaining frames to settle
    for (int frame = 0; frame < 60; ++frame) {
        choreo.update(0.01667f);
    }

    assert(!choreo.isActive());
    assert(std::abs(choreo.currentParams().worldScale - 2.0f) < 1e-5f);

    std::cout << "  [PASS] Choreographer dynamic spring overshoot (max=" << maxWorldScale << ") and final settle verified." << std::endl;
}

void test_pipeline_envelope_transition() {
    std::cout << "[TestMorphEnvelope] Testing SculpturePipeline envelope preset transition via Coordinator..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    epi_sculpt::SculpturePipeline pipeline(presets[0].params);
    epi_sculpt::SculpturePipelineCoordinator coordinator;

    epi_sculpt::MorphEnvelopeConfig envConfig{};
    envConfig.easing = epi_sculpt::MorphEasing::CubicBezier;
    envConfig.bezier = {0.25f, 0.1f, 0.25f, 1.0f};

    coordinator.choreographer().setTargetPreset(presets[1], 0.5f, envConfig);
    assert(coordinator.choreographer().isActive());

    for (int i = 0; i < 35; ++i) {
        (void)coordinator.executeCoordinatedTick(pipeline, 0.016f);
    }

    assert(!coordinator.choreographer().isActive());
    assert(coordinator.choreographer().progress() == 1.0f);

    std::cout << "  [PASS] Pipeline envelope transition completed successfully." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - SCULPTURE MORPH ENVELOPE VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_spring_critically_damped();
    test_spring_underdamped_overshoot_and_decay();
    test_spring_overdamped_dynamics();
    test_cubic_bezier_evaluation();
    test_back_overshoot_and_bounce();
    test_choreographer_envelope_integration();
    test_pipeline_envelope_transition();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL MORPH ENVELOPE CHECKS PASSED (100%)" << std::endl;
    std::cout << "========================================================" << std::endl;

    return 0;
}
