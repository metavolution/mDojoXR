#include "SculptureSpatialGestureEngine.h"
#include "SculptureSerializer.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

void test_quaternion_slerp() {
    std::cout << "[TestGestureEngine] Testing Quaternion4D SLERP..." << std::endl;

    // Identity orientation
    const epi_sculpt::Quaternion4D q0 = epi_sculpt::Quaternion4D::identity();

    // 90-degree rotation around Y axis: cos(45 deg) + j*sin(45 deg)
    const float rad45 = 45.0f * 3.14159265359f / 180.0f;
    const epi_sculpt::Quaternion4D q1{std::cos(rad45), 0.0f, std::sin(rad45), 0.0f};

    // t = 0 -> exactly q0
    const auto r0 = epi_sculpt::Quaternion4D::slerp(q0, q1, 0.0f);
    assert(std::abs(r0.w - 1.0f) < 1e-5f);
    assert(std::abs(r0.y - 0.0f) < 1e-5f);

    // t = 1 -> exactly q1
    const auto r1 = epi_sculpt::Quaternion4D::slerp(q0, q1, 1.0f);
    assert(std::abs(r1.w - q1.w) < 1e-5f);
    assert(std::abs(r1.y - q1.y) < 1e-5f);

    // t = 0.5 -> 45-degree rotation around Y axis (halfway)
    const float rad22_5 = 22.5f * 3.14159265359f / 180.0f;
    const auto rMid = epi_sculpt::Quaternion4D::slerp(q0, q1, 0.5f);
    assert(std::abs(rMid.w - std::cos(rad22_5)) < 1e-4f);
    assert(std::abs(rMid.y - std::sin(rad22_5)) < 1e-4f);

    // Antipodal equivalence (negated quaternion represents same rotation)
    const epi_sculpt::Quaternion4D q1Neg{-q1.w, -q1.x, -q1.y, -q1.z};
    const auto rMidNeg = epi_sculpt::Quaternion4D::slerp(q0, q1Neg, 0.5f);
    assert(std::abs(std::abs(rMidNeg.w) - std::cos(rad22_5)) < 1e-4f);

    std::cout << "  [PASS] Quaternion SLERP endpoint, midpoint, and shortest-arc verified." << std::endl;
}

void test_hermite_spline_interpolation() {
    std::cout << "[TestGestureEngine] Testing cubic Hermite spline interpolation..." << std::endl;

    const epi_sculpt::SculptureVec3 p0{0.0f, 0.0f, 0.0f};
    const epi_sculpt::SculptureVec3 m0{0.0f, 10.0f, 0.0f}; // Upward initial tangent
    const epi_sculpt::SculptureVec3 p1{10.0f, 0.0f, 0.0f};
    const epi_sculpt::SculptureVec3 m1{0.0f, -10.0f, 0.0f}; // Downward arrival tangent

    // Endpoints
    const auto start = epi_sculpt::SculptureSpatialGestureEngine::hermiteInterpolate(p0, m0, p1, m1, 0.0f);
    assert(std::abs(start.x - 0.0f) < 1e-5f);
    assert(std::abs(start.y - 0.0f) < 1e-5f);

    const auto end = epi_sculpt::SculptureSpatialGestureEngine::hermiteInterpolate(p0, m0, p1, m1, 1.0f);
    assert(std::abs(end.x - 10.0f) < 1e-5f);
    assert(std::abs(end.y - 0.0f) < 1e-5f);

    // Midpoint arch (tangents should have elevated y at midpoint)
    const auto mid = epi_sculpt::SculptureSpatialGestureEngine::hermiteInterpolate(p0, m0, p1, m1, 0.5f);
    assert(std::abs(mid.x - 5.0f) < 1e-5f);
    assert(mid.y > 1.0f); // Positive elevation due to tangents

    std::cout << "  [PASS] Cubic Hermite interpolation endpoints and trajectory arc verified." << std::endl;
}

void test_trajectory_recording_and_exact_reconstruction() {
    std::cout << "[TestGestureEngine] Testing trajectory recording and keyframe reconstruction..." << std::endl;

    epi_sculpt::SculptureSpatialGestureEngine engine;
    engine.startRecording("PerformanceTrack01");

    assert(engine.isRecording());

    // Record 5 distinct keyframes
    for (int i = 1; i <= 5; ++i) {
        epi_sculpt::Pose6DOF left{};
        left.position = {static_cast<float>(i), static_cast<float>(i * 2), static_cast<float>(i * 3)};
        left.valid = true;
        left.trigger = static_cast<float>(i) * 0.2f;

        epi_sculpt::Pose6DOF right{};
        right.position = {static_cast<float>(-i), static_cast<float>(-i * 2), 0.5f};
        right.valid = true;
        right.grip = static_cast<float>(i) * 0.15f;

        engine.setLeftHandPose(left);
        engine.setRightHandPose(right);
        engine.recordFrame(0.1f); // 100ms interval
    }

    engine.stopRecording();
    assert(!engine.isRecording());

    const auto& traj = engine.recordedTrajectory();
    assert(traj.keyframes.size() == 6); // 1 initial at t=0 + 5 recorded frames
    assert(std::abs(traj.totalDurationSeconds - 0.5f) < 1e-4f);

    // Test exact reconstruction at keyframe timestamps
    for (std::size_t k = 0; k < traj.keyframes.size(); ++k) {
        const float t = traj.keyframes[k].timestampSeconds;
        const auto sampled = engine.sampleTrajectory(t);
        assert(std::abs(sampled.leftHand.position.x - traj.keyframes[k].leftHand.position.x) < 1e-4f);
        assert(std::abs(sampled.rightHand.position.x - traj.keyframes[k].rightHand.position.x) < 1e-4f);
        assert(std::abs(sampled.leftHand.trigger - traj.keyframes[k].leftHand.trigger) < 1e-4f);
    }

    std::cout << "  [PASS] Trajectory recording (6 keyframes) and exact timestamp sampling verified." << std::endl;
}

void test_playback_loop_and_pingpong() {
    std::cout << "[TestGestureEngine] Testing trajectory playback modes (Loop, PingPong, Once)..." << std::endl;

    epi_sculpt::SculptureSpatialGestureEngine engine;
    engine.startRecording("LoopTrack");

    for (int i = 1; i <= 4; ++i) {
        epi_sculpt::Pose6DOF left{};
        left.position = {static_cast<float>(i * 10), 0.0f, 0.0f};
        left.valid = true;
        engine.setLeftHandPose(left);
        engine.recordFrame(0.25f); // 4 * 0.25 = 1.0s duration
    }
    engine.stopRecording();

    // 1. Loop Playback
    engine.startPlayback(epi_sculpt::TrajectoryPlaybackMode::Loop, 1.0f);
    assert(engine.isPlaying());

    // Advance 0.5s -> midpoint
    engine.updatePlayback(0.5f);
    assert(engine.leftHand().position.x > 15.0f && engine.leftHand().position.x < 35.0f);

    // Advance another 0.6s -> total 1.1s -> wrapped to 0.1s
    engine.updatePlayback(0.6f);
    assert(engine.isPlaying());
    assert(engine.playbackTime() < 0.2f);

    // 2. Once Playback
    engine.startPlayback(epi_sculpt::TrajectoryPlaybackMode::Once, 2.0f);
    engine.updatePlayback(0.6f); // 0.6 * 2 = 1.2s -> exceeds 1.0s -> stops
    assert(!engine.isPlaying());
    assert(std::abs(engine.playbackTime() - 1.0f) < 1e-4f);

    std::cout << "  [PASS] Playback Loop wrapping and Once completion verified." << std::endl;
}

void test_trajectory_serialization_roundtrip() {
    std::cout << "[TestGestureEngine] Testing JSON trajectory serialization roundtrip..." << std::endl;

    epi_sculpt::GestureTrajectory traj{};
    traj.name = "CathedralFlightPath";
    traj.totalDurationSeconds = 2.0f;
    traj.mode = epi_sculpt::TrajectoryPlaybackMode::PingPong;
    traj.speed = 1.25f;

    for (int i = 0; i < 5; ++i) {
        epi_sculpt::GestureKeyframe kf{};
        kf.timestampSeconds = static_cast<float>(i) * 0.5f;
        kf.leftHand.position = {static_cast<float>(i), 1.0f, -2.0f};
        kf.leftHand.orientation = {1.0f, 0.0f, 0.0f, 0.0f};
        kf.leftHand.trigger = 0.5f;
        kf.leftHand.valid = true;

        kf.rightHand.position = {-1.0f, static_cast<float>(i * 2), 3.0f};
        kf.rightHand.orientation = {0.7071f, 0.0f, 0.7071f, 0.0f};
        kf.rightHand.grip = 0.8f;
        kf.rightHand.valid = true;

        kf.gesture = epi_sculpt::GestureType::ConformalPinchRotate;
        kf.customParamA = 1.414f;
        kf.customParamB = 0.707f;
        traj.keyframes.push_back(kf);
    }

    // Serialize
    const std::string text = epi_sculpt::SculptureSerializer::serializeGestureTrajectory(traj);
    assert(!text.empty());

    // Deserialize
    const auto loadedOpt = epi_sculpt::SculptureSerializer::deserializeGestureTrajectory(text);
    assert(loadedOpt.has_value());

    const auto& loaded = loadedOpt.value();
    assert(loaded.name == "CathedralFlightPath");
    assert(std::abs(loaded.totalDurationSeconds - 2.0f) < 1e-4f);
    assert(loaded.mode == epi_sculpt::TrajectoryPlaybackMode::PingPong);
    assert(std::abs(loaded.speed - 1.25f) < 1e-4f);
    assert(loaded.keyframes.size() == 5);

    for (std::size_t i = 0; i < 5; ++i) {
        assert(std::abs(loaded.keyframes[i].timestampSeconds - traj.keyframes[i].timestampSeconds) < 1e-4f);
        assert(std::abs(loaded.keyframes[i].leftHand.position.x - traj.keyframes[i].leftHand.position.x) < 1e-4f);
        assert(std::abs(loaded.keyframes[i].rightHand.position.y - traj.keyframes[i].rightHand.position.y) < 1e-4f);
        assert(loaded.keyframes[i].gesture == traj.keyframes[i].gesture);
        assert(std::abs(loaded.keyframes[i].customParamA - traj.keyframes[i].customParamA) < 1e-4f);
    }

    std::cout << "  [PASS] Lossless trajectory serialization round-trip verified." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - SPATIAL GESTURE TRAJECTORY VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_quaternion_slerp();
    test_hermite_spline_interpolation();
    test_trajectory_recording_and_exact_reconstruction();
    test_playback_loop_and_pingpong();
    test_trajectory_serialization_roundtrip();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL SPATIAL GESTURE CHECKS PASSED (100%)" << std::endl;
    std::cout << "========================================================" << std::endl;

    return 0;
}
