#include "SculptureProgram.h"
#include "SculptureGpuAbi.h"
#include "SculptureRenderBridge.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptVelocity] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Zero Velocity on Simulation Pause (dt == 0)
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.patternSpeed = 0.1f;
        epi_sculpt::SculptureProgram program(params);

        auto frame0 = program.evaluate(1.0f, 0.0f, nullptr);
        auto framePaused = program.evaluate(1.0f, 0.0f, &frame0); // Identical time -> dt = 0

        std::size_t validCount = 0;
        for (std::size_t i = 0; i < framePaused.samples.size(); ++i) {
            const auto& s = framePaused.samples[i];
            if (s.radius <= 0.0f) continue;
            validCount++;

            float speed = std::sqrt(s.vx * s.vx + s.vy * s.vy + s.vz * s.vz);
            if (speed > 1e-4f) {
                return fail("Paused simulation generated non-zero velocity vector");
            }
            if (!std::isfinite(s.vx) || !std::isfinite(s.vy) || !std::isfinite(s.vz)) {
                return fail("Paused simulation produced non-finite velocity");
            }
        }
        if (validCount == 0) {
            return fail("No active samples in paused evaluation");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Finite Derivative & Motion Velocity over Delta Time
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.patternSpeed = 0.2f;
        epi_sculpt::SculptureProgram program(params);

        const float t0 = 1.0f;
        const float dt = 0.0166667f; // ~60fps step
        auto frame0 = program.evaluate(t0, 0.0f, nullptr);
        auto frame1 = program.evaluate(t0 + dt, 0.0f, &frame0);

        std::size_t nonZeroVelocities = 0;
        for (std::size_t i = 0; i < frame1.samples.size(); ++i) {
            const auto& s1 = frame1.samples[i];
            const auto& s0 = frame0.samples[i];
            if (s1.radius <= 0.0f || s0.radius <= 0.0f) continue;

            if (!std::isfinite(s1.vx) || !std::isfinite(s1.vy) || !std::isfinite(s1.vz)) {
                return fail("Non-finite velocity vector detected");
            }

            float expectedVx = (s1.x - s0.x) / dt;
            float expectedVy = (s1.y - s0.y) / dt;
            float expectedVz = (s1.z - s0.z) / dt;

            // In absence of curl advection, instantaneous velocity must match displacement / dt
            if (std::abs(s1.vx - expectedVx) > 1e-3f ||
                std::abs(s1.vy - expectedVy) > 1e-3f ||
                std::abs(s1.vz - expectedVz) > 1e-3f) {
                return fail("Sample velocity does not match analytical (p1 - p0) / dt");
            }

            float speed = std::sqrt(s1.vx * s1.vx + s1.vy * s1.vy + s1.vz * s1.vz);
            if (speed > 1e-5f) {
                nonZeroVelocities++;
            }
        }

        if (nonZeroVelocities == 0) {
            return fail("Dynamic animation produced zero motion velocities across consecutive frames");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Kinetic Flow & Curl Coupling with Viscous Damping
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.curlStrength = 1.0f;
        params.advectionSpeed = 0.5f;
        params.kineticViscosity = 0.2f;
        params.trailDecay = 0.9f;
        epi_sculpt::SculptureProgram program(params);

        const float t0 = 2.0f;
        const float dt = 0.0166667f;
        auto frame0 = program.evaluate(t0, 0.0f, nullptr);
        auto frame1 = program.evaluate(t0 + dt, 0.0f, &frame0);

        for (std::size_t i = 0; i < frame1.samples.size(); ++i) {
            const auto& s = frame1.samples[i];
            if (s.radius <= 0.0f) continue;

            if (!std::isfinite(s.vx) || !std::isfinite(s.vy) || !std::isfinite(s.vz) || !std::isfinite(s.vw)) {
                return fail("Kinetic flow advection produced non-finite velocity component");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: GPU ABI Velocity Packing Integrity
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureSample sample{};
        sample.x = 1.0f; sample.y = 2.0f; sample.z = 3.0f; sample.radius = 0.5f;
        sample.r = 0.2f; sample.g = 0.4f; sample.b = 0.6f; sample.a = 1.0f;
        sample.nx = 0.0f; sample.ny = 1.0f; sample.nz = 0.0f; sample.nw = 0.8f;
        sample.vx = 4.25f; sample.vy = -1.75f; sample.vz = 0.5f; sample.vw = 4.625f;

        auto gpuSample = epi_sculpt::gpu_abi::packSample(sample);
        if (gpuSample.velocity[0] != 4.25f ||
            gpuSample.velocity[1] != -1.75f ||
            gpuSample.velocity[2] != 0.5f ||
            gpuSample.velocity[3] != 4.625f) {
            return fail("gpu_abi::packSample corrupted 4D velocity vector");
        }
    }

    std::printf("[EpiSculptVelocity] All velocity tests PASSED successfully.\n");
    return 0;
}
