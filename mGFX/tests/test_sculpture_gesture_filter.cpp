#include "../3dEpiSculpTMorph/SculptureSpatialGestureFilter.h"
#include <cassert>
#include <iostream>
#include <cmath>

using namespace epi_sculpt;

namespace {

void assertFloatEqual(float actual, float expected, float eps, const std::string& name) {
    if (std::abs(actual - expected) > eps) {
        std::cerr << "[FAIL] Mismatch for " << name 
                  << ": expected " << expected << ", got " << actual 
                  << " (diff = " << std::abs(actual - expected) << ")\n";
        assert(false);
    }
}

} // namespace

int main() {
    std::cout << "[TestSculptureGestureFilter] Starting 2nd-order gesture filter verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Initial State & Neutral Reset
    // -------------------------------------------------------------------------
    {
        SculptureSpatialGestureFilter filter;
        filter.reset();

        Pose6DOF rawLeft{};
        Pose6DOF rawRight{};

        FilteredSpatialHands hands = filter.update(rawLeft, rawRight, 0.016f);
        assert(!hands.leftHand.valid);
        assert(!hands.rightHand.valid);
        assert(hands.recognizedGesture == GestureType::Idle);
        assert(!hands.isEngaged);

        std::cout << "  [PASS] Test 1: Neutral initialization & idle state verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Critically Damped Step Response (No Overshoot)
    // -------------------------------------------------------------------------
    {
        GestureFilterConfig cfg{};
        cfg.naturalFrequency = 20.0f;
        cfg.dampingRatio = 1.0f; // Critical damping
        cfg.deadbandRadius = 0.001f;

        SculptureSpatialGestureFilter filter(cfg);
        filter.reset();

        Pose6DOF stepRight{};
        stepRight.position = SculptureVec3{1.0f, 0.0f, 0.0f}; // 1.0 meter step
        stepRight.valid = true;

        float prevX = 0.0f;
        for (int i = 0; i < 60; ++i) {
            FilteredSpatialHands hands = filter.update(Pose6DOF{}, stepRight, 0.016f);
            const float currentX = hands.rightHand.position.x;
            assert(currentX >= prevX && "Critically damped response must be monotonic");
            assert(currentX <= 1.0001f && "Critically damped response must not overshoot target");
            prevX = currentX;
        }

        assert(prevX > 0.95f && "Filter should converge to target within 60 frames (1s)");
        std::cout << "  [PASS] Test 2: Critically damped monotonic step response verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Deadband Micro-Jitter Suppression
    // -------------------------------------------------------------------------
    {
        GestureFilterConfig cfg{};
        cfg.deadbandRadius = 0.005f; // 5mm deadband

        SculptureSpatialGestureFilter filter(cfg);
        filter.reset();

        // Establish base position
        Pose6DOF baseRight{};
        baseRight.position = SculptureVec3{0.5f, 0.5f, 0.5f};
        baseRight.valid = true;

        for (int i = 0; i < 30; ++i) {
            static_cast<void>(filter.update(Pose6DOF{}, baseRight, 0.016f));
        }

        // Apply high-frequency 2mm jitter (below deadband)
        Pose6DOF jitterRight = baseRight;
        jitterRight.position.x += 0.002f;

        FilteredSpatialHands hands = filter.update(Pose6DOF{}, jitterRight, 0.016f);
        assertFloatEqual(hands.rightHand.position.x, 0.5f, 0.005f, "Jittered position");
        assert(std::abs(hands.rightVelocity.x) < 0.01f && "Velocity must remain near zero in deadband");

        std::cout << "  [PASS] Test 3: Deadband micro-jitter suppression verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Bimanual Conformal Pinch-Scale Recognition
    // -------------------------------------------------------------------------
    {
        SculptureSpatialGestureFilter filter;
        filter.reset();

        Pose6DOF left{};
        left.position = SculptureVec3{-0.2f, 0.0f, 0.5f};
        left.trigger = 0.9f; // Pinch active
        left.valid = true;

        Pose6DOF right{};
        right.position = SculptureVec3{0.2f, 0.0f, 0.5f};
        right.trigger = 0.9f; // Pinch active
        right.valid = true;

        // Engage pinch gesture
        FilteredSpatialHands hands = filter.update(left, right, 0.016f);
        assert(hands.isEngaged);
        assert(hands.recognizedGesture == GestureType::ConformalPinchRotate);

        // Expand hands outward (distance 0.4m -> 0.8m)
        right.position.x = 0.6f;
        for (int i = 0; i < 30; ++i) {
            hands = filter.update(left, right, 0.016f);
        }

        assert(hands.bimanualPinchRatio > 1.5f && "Pinch expansion ratio must be > 1.5x");

        // Apply to sculpture params
        SculptureProgramParams params{};
        params.pre.scaleReal = 1.0f;
        filter.applyToProgramParams(hands, params, 0.016f);

        assert(params.pre.scaleReal > 1.0f && "Pinch expansion must scale params.pre.scaleReal");
        std::cout << "  [PASS] Test 4: Bimanual conformal pinch-scale recognition verified.\n";
    }

    std::cout << "[TestSculptureGestureFilter] ALL 4 VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}
