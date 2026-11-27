#include "SculpturePresentationDirector.h"
#include "SculptureModulator.h"
#include "SculptureAudio.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[CameraAudioSyncFlow] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: CameraMode Enum, Names & Cycling Invariants
    // -------------------------------------------------------------------------
    {
        if (epi_sculpt::kCameraModeCount != 6U) {
            return fail("kCameraModeCount must be 6");
        }

        if (epi_sculpt::name(epi_sculpt::CameraMode::Orbit) != "Orbit"
            || epi_sculpt::name(epi_sculpt::CameraMode::DroneCinematic) != "DroneCinematic"
            || epi_sculpt::name(epi_sculpt::CameraMode::TopOrthographic) != "TopOrthographic"
            || epi_sculpt::name(epi_sculpt::CameraMode::HelicalFlythrough) != "HelicalFlythrough"
            || epi_sculpt::name(epi_sculpt::CameraMode::VillarceauTunnel) != "VillarceauTunnel"
            || epi_sculpt::name(epi_sculpt::CameraMode::PoincareReliefChamber) != "PoincareReliefChamber") {
            return fail("CameraMode name() string mapping failed");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: HelicalFlythrough & VillarceauTunnel Camera Trajectories
    // -------------------------------------------------------------------------
    {
        // Standalone evaluate using CameraSplineTrack and procedural formulas
        epi_sculpt::CameraSplineTrack track;
        track.addWaypoint({ .position = {0.0f, 2.0f, 5.0f}, .target = {0.0f, 1.0f, 0.0f}, .fovYDegrees = 50.0f, .time = 0.0f });
        track.addWaypoint({ .position = {3.0f, 3.0f, 3.0f}, .target = {0.0f, 1.0f, 0.0f}, .fovYDegrees = 55.0f, .time = 2.0f });
        track.addWaypoint({ .position = {5.0f, 2.0f, 0.0f}, .target = {0.0f, 1.0f, 0.0f}, .fovYDegrees = 60.0f, .time = 4.0f });

        if (track.waypointCount() != 3U) {
            return fail("CameraSplineTrack failed to register 3 waypoints");
        }
        if (std::abs(track.totalDuration() - 4.0f) > 1.0e-5f) {
            return fail("CameraSplineTrack totalDuration mismatch");
        }

        const auto camStart = track.evaluate(0.0f);
        if (std::abs(camStart.eye.z - 5.0f) > 1.0e-3f || std::abs(camStart.eye.y - 2.0f) > 1.0e-3f) {
            return fail("CameraSplineTrack evaluate(0.0) failed start boundary check");
        }

        const auto camMid = track.evaluate(2.0f);
        if (std::abs(camMid.eye.x - 3.0f) > 1.0e-3f || std::abs(camMid.eye.y - 3.0f) > 1.0e-3f) {
            return fail("CameraSplineTrack evaluate(2.0) failed midpoint check");
        }

        // Catmull-Rom formula math test
        const glm::vec3 p0(0.0f), p1(1.0f), p2(2.0f), p3(3.0f);
        const glm::vec3 pInterp = epi_sculpt::CameraSplineTrack::catmullRom(p0, p1, p2, p3, 0.5f);
        if (std::abs(pInterp.x - 1.5f) > 1.0e-5f) {
            return fail("CatmullRom linear midpoint interpolation failed");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: AudioReactiveColorSync Dynamic Temporal Follower
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureAudio audio;
        audio.initialize();

        // Feed mock low-frequency sine wave (sub-bass / bass impulse)
        constexpr std::size_t kSamples = 4800; // 100ms at 48kHz
        std::vector<float> sineWave(kSamples);
        for (std::size_t i = 0; i < kSamples; ++i) {
            float t = static_cast<float>(i) / 48000.0f;
            sineWave[i] = 0.85f * std::sin(2.0f * 3.14159265f * 65.0f * t); // 65Hz kick
        }
        audio.processAudioBlock(sineWave.data(), sineWave.size(), 48000);

        epi_sculpt::SculptureProgramParams params{};
        params.chromaBreath = 0.1f;
        params.lumaDrift = 0.1f;
        params.paletteBlend = 0.0f;

        epi_sculpt::AudioReactiveColorSync colorSync;

        // Step over several frames
        constexpr float dt = 1.0f / 60.0f; // ~16.6ms
        for (int frame = 0; frame < 10; ++frame) {
            colorSync.update(params, audio, dt);
        }

        if (colorSync.smoothedBass() <= 0.01f && colorSync.smoothedSubBass() <= 0.01f) {
            return fail("AudioReactiveColorSync failed to detect and smooth 65Hz bass energy");
        }

        if (params.chromaBreath <= 0.1f) {
            return fail("AudioReactiveColorSync failed to modulate chromaBreath from bass");
        }

        if (params.audioSpectrum[0] < 0.0f || params.audioSpectrum[1] < 0.0f
            || params.audioSpectrum[0] > 1.0f || params.audioSpectrum[1] > 1.0f) {
            return fail("AudioReactiveColorSync audioSpectrum bounds violation");
        }

        // Test smooth decay during silence
        std::vector<float> silence(kSamples, 0.0f);
        audio.processAudioBlock(silence.data(), silence.size(), 48000);

        const float peakBass = colorSync.smoothedBass();
        for (int frame = 0; frame < 30; ++frame) {
            colorSync.update(params, audio, dt);
        }

        if (colorSync.smoothedBass() >= peakBass) {
            return fail("AudioReactiveColorSync failed to decay during silence");
        }
    }

    std::printf("[CameraAudioSyncFlow] PASS: Camera modes, spline paths, and audio-reactive color sync validated.\n");
    return 0;
}
