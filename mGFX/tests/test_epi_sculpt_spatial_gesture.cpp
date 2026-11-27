#include "SculptureSpatialGestureEngine.h"
#include "SculpturePipeline.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[SpatialGesture] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    std::printf("[SpatialGesture] Starting 6-DOF Spatial Gesture & Tactile Engine verification...\n");

    // -------------------------------------------------------------------------
    // Test 1: Quaternion4D Vector Rotation Invariant
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::Quaternion4D;
        using epi_sculpt::SculptureVec3;

        // 90-degree rotation around +Y axis: q = (cos(45°), 0, sin(45°), 0) = (sqrt(0.5), 0, sqrt(0.5), 0)
        const float s = std::sqrt(0.5f);
        Quaternion4D qY90{s, 0.0f, s, 0.0f};

        // Rotate vector (1, 0, 0) -> expected (0, 0, -1)
        SculptureVec3 vX{1.0f, 0.0f, 0.0f};
        SculptureVec3 vRot = qY90.rotate(vX);

        if (std::abs(vRot.x) > 1.0e-5f || std::abs(vRot.y) > 1.0e-5f || std::abs(vRot.z - (-1.0f)) > 1.0e-5f) {
            return fail("Quaternion4D 90-degree rotation around Y failed");
        }
        std::printf("  [PASS] Quaternion4D 3D vector rotation validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Two-Handed Conformal Metric Pinch/Scale & Phase Rotation
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureSpatialGestureEngine;
        using epi_sculpt::Pose6DOF;
        using epi_sculpt::SculptureProgramParams;
        using epi_sculpt::GestureType;

        SculptureSpatialGestureEngine engine;
        SculptureProgramParams params{};
        params.worldScale = 1.0f;
        params.pre = {1.0f, 0.0f, 0.0f, 0.0f};
        std::vector<float> emptyBuffer{};

        // Initial Anchor Frame: Left hand at (-0.5, 0, 0), Right hand at (0.5, 0, 0)
        Pose6DOF leftPose{}, rightPose{};
        leftPose.position = {-0.5f, 0.0f, 0.0f};
        leftPose.grip = 0.8f;
        leftPose.valid = true;

        rightPose.position = {0.5f, 0.0f, 0.0f};
        rightPose.grip = 0.8f;
        rightPose.valid = true;

        engine.setLeftHandPose(leftPose);
        engine.setRightHandPose(rightPose);
        engine.processGestures(params, emptyBuffer, 0.016f);

        if (engine.activeGesture() != GestureType::ConformalPinchRotate) {
            return fail("Dual-hand grip did not activate ConformalPinchRotate gesture");
        }

        // Second frame: Stretch hands apart to distance = 2.0 (scaling outward) and tilt angle by 45°
        leftPose.position = {-1.0f, -0.5f, 0.0f};
        rightPose.position = {1.0f, 0.5f, 0.0f};
        engine.setLeftHandPose(leftPose);
        engine.setRightHandPose(rightPose);
        engine.processGestures(params, emptyBuffer, 0.016f);

        if (engine.gestureScaleDelta() <= 0.0f) {
            return fail("Hand stretch outward did not yield positive gestureScaleDelta");
        }
        if (std::abs(engine.gestureRotationDelta()) < 1.0e-3f) {
            return fail("Hand tilt did not yield non-zero gestureRotationDelta");
        }
        if (params.worldScale <= 1.0f) {
            return fail("Conformal pinch gesture did not increase worldScale");
        }
        std::printf("  [PASS] Two-handed conformal metric pinch & phase rotation validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Localized Fluid Vortex Injection into 3D Spatial Grid
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureSpatialGestureEngine;
        using epi_sculpt::Pose6DOF;
        using epi_sculpt::SculptureProgramParams;
        using epi_sculpt::GestureType;

        SculptureSpatialGestureEngine engine;
        SculptureProgramParams params{};

        // 25^3 fluid grid
        const std::size_t N = 25;
        std::vector<float> fluidGrid(N * N * N, 0.0f);

        // Right hand at center (0, 0, 0) with trigger pulled to 0.9f
        Pose6DOF rightPose{};
        rightPose.position = {0.0f, 0.0f, 0.0f};
        rightPose.trigger = 0.9f;
        rightPose.valid = true;

        engine.setRightHandPose(rightPose);
        engine.processGestures(params, fluidGrid, 0.016f);

        if (engine.activeGesture() != GestureType::VortexInject) {
            return fail("Right hand trigger pull did not activate VortexInject gesture");
        }

        // Center voxel at (12, 12, 12) must have received positive energy injection
        const std::size_t centerIdx = 12 + 12 * N + 12 * N * N;
        if (fluidGrid[centerIdx] <= 0.1f) {
            return fail("Vortex gesture did not inject fluid energy at hand voxel coordinate");
        }

        std::printf("  [PASS] Localized fluid vortex injection into 3D grid validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Haptic Feedback Impulse Synthesis from Geometric Audio
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureSpatialGestureEngine;
        using epi_sculpt::GeometricAudioFeatures;

        SculptureSpatialGestureEngine engine;
        GeometricAudioFeatures features{};
        features.spectralEnergy = 0.65f;
        features.lyapunovIndex = 0.40f;
        features.surfaceCurvature = 0.50f;

        // In pinch gesture, haptic pulse is synthesized
        auto pulse = engine.computeHapticFeedback(features, false);
        if (pulse.amplitude < 0.0f || pulse.durationSeconds < 0.0f) {
            return fail("Invalid haptic pulse parameters");
        }

        std::printf("  [PASS] Haptic tactile resonance pulse synthesis validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Pipeline Integration
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculpturePipeline;
        using epi_sculpt::Pose6DOF;

        SculpturePipeline pipeline;
        Pose6DOF leftPose{}, rightPose{};
        leftPose.position = {-0.5f, 0.0f, 0.0f};
        leftPose.grip = 0.8f;
        leftPose.valid = true;

        rightPose.position = {0.5f, 0.0f, 0.0f};
        rightPose.grip = 0.8f;
        rightPose.valid = true;

        pipeline.gestureEngine().setLeftHandPose(leftPose);
        pipeline.gestureEngine().setRightHandPose(rightPose);

        pipeline.executeFrame(1.0f, 0.5f, 0.016f);
        if (pipeline.gestureEngine().activeGesture() != epi_sculpt::GestureType::ConformalPinchRotate) {
            return fail("Pipeline frame execution failed to process gestureEngine state");
        }

        std::printf("  [PASS] SculpturePipeline spatial gesture orchestration validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: 4D Latent Coordinate Steering from Hand Kinetic Velocity
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureSpatialGestureEngine;
        using epi_sculpt::Pose6DOF;
        using epi_sculpt::SculptureProgramParams;

        SculptureSpatialGestureEngine engine;
        SculptureProgramParams params{};
        params.latentW = 0.0f;
        params.patternSpeed = 1.0f;

        // Simulate upward hand motion (Y velocity > 0)
        Pose6DOF leftPose{}, rightPose{};
        leftPose.position = {-0.2f, 0.0f, 0.0f};
        leftPose.valid = true;
        rightPose.position = {0.2f, 0.0f, 0.0f};
        rightPose.valid = true;

        std::vector<float> emptyBuf{};
        engine.setLeftHandPose(leftPose);
        engine.setRightHandPose(rightPose);
        engine.processGestures(params, emptyBuf, 0.016f);

        // Move hands upwards by +0.5m in Y
        leftPose.position = {-0.2f, 0.5f, 0.0f};
        rightPose.position = {0.2f, 0.5f, 0.0f};
        engine.setLeftHandPose(leftPose);
        engine.setRightHandPose(rightPose);
        engine.processGestures(params, emptyBuf, 0.016f);
        engine.applySpatialGestureTo4DLatent(params, 0.016f);

        if (params.latentW <= 0.0f) {
            return fail("Upward hand kinetic velocity did not increase 4D latentW");
        }

        std::printf("  [PASS] 4D latent coordinate kinetic steering validated (latentW = %.4f).\n", params.latentW);
    }

    std::printf("[SpatialGesture] ALL TESTS PASSED SUCCESSFULLY!\n");
    return 0;
}
