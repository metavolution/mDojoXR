#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureGpuAbi.h"
#include "SculptureParameterRegistry.h"
#include "SculptureModulator.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[KineticFlowAdvection] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: GPU ABI and Reflection Registry Parity
    // -------------------------------------------------------------------------
    {
        static_assert(gpu_abi::kProgramParamsBytes == 224U, "kProgramParamsBytes must be 224");
        static_assert(sizeof(gpu_abi::SculptureProgramParamsGpu) == 224U, "SculptureProgramParamsGpu must be 224 bytes");
        static_assert(offsetof(gpu_abi::SculptureProgramParamsGpu, kineticFlow) == 128U, "kineticFlow offset must be 128");

        SculptureProgramParams params{};
        params.advectionSpeed = 0.75f;
        params.curlStrength = 0.60f;
        params.trailDecay = 0.90f;
        params.kineticViscosity = 0.20f;

        const auto packed = gpu_abi::packProgramParams(params);
        if (packed.byteSize != gpu_abi::kProgramParamsBytes) {
            return fail("Packed byteSize != kProgramParamsBytes");
        }
        if (std::abs(packed.kineticFlow[0] - 0.75f) > 1e-5f ||
            std::abs(packed.kineticFlow[1] - 0.60f) > 1e-5f ||
            std::abs(packed.kineticFlow[2] - 0.90f) > 1e-5f ||
            std::abs(packed.kineticFlow[3] - 0.20f) > 1e-5f) {
            return fail("Packed kineticFlow values mismatch");
        }

        // Verify Reflection registry entries
        bool foundAdvection = false;
        bool foundCurl = false;
        bool foundDecay = false;
        bool foundViscosity = false;
        for (const auto& meta : kFloatParams) {
            if (meta.name == "advectionSpeed") foundAdvection = true;
            if (meta.name == "curlStrength") foundCurl = true;
            if (meta.name == "trailDecay") foundDecay = true;
            if (meta.name == "kineticViscosity") foundViscosity = true;
        }

        if (!foundAdvection || !foundCurl || !foundDecay || !foundViscosity) {
            return fail("Kinetic flow parameters missing from kFloatParams registry");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: CPU Reference Oracle RK2 Streamline Advection & Velocity
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams paramsStatic{};
        paramsStatic.inner = InnerMap::Sinh;
        paramsStatic.seedType = SeedType::TorusKnotPQ;
        paramsStatic.advectionSpeed = 0.0f;
        paramsStatic.curlStrength = 0.0f;

        SculptureProgramParams paramsKinetic = paramsStatic;
        paramsKinetic.advectionSpeed = 0.65f;
        paramsKinetic.curlStrength = 0.50f;
        paramsKinetic.kineticViscosity = 0.15f;
        paramsKinetic.trailDecay = 0.92f;

        SculptureProgram programStatic(paramsStatic);
        SculptureProgram programKinetic(paramsKinetic);

        const auto snapStatic = programStatic.evaluate(1.0f, 0.5f);
        const auto snapKinetic = programKinetic.evaluate(1.0f, 0.5f);

        std::size_t nonZeroVelocities = 0;
        bool hadDisplacement = false;

        for (std::size_t i = 0; i < snapKinetic.samples.size(); ++i) {
            const auto& sk = snapKinetic.samples[i];
            const auto& ss = snapStatic.samples[i];

            if (sk.radius > 0.0f) {
                if (!std::isfinite(sk.x) || !std::isfinite(sk.y) || !std::isfinite(sk.z)) {
                    return fail("Kinetic sample generated non-finite coordinates");
                }
                if (!std::isfinite(sk.vx) || !std::isfinite(sk.vy) || !std::isfinite(sk.vz)) {
                    return fail("Kinetic sample generated non-finite velocity");
                }

                float vMag = std::sqrt(sk.vx * sk.vx + sk.vy * sk.vy + sk.vz * sk.vz);
                if (vMag > 1e-4f) {
                    nonZeroVelocities++;
                }

                float distDiff = std::sqrt((sk.x - ss.x) * (sk.x - ss.x) + 
                                           (sk.y - ss.y) * (sk.y - ss.y) + 
                                           (sk.z - ss.z) * (sk.z - ss.z));
                if (distDiff > 1e-4f) {
                    hadDisplacement = true;
                }
            }
        }

        if (nonZeroVelocities == 0) {
            return fail("Kinetic flow advection produced 0 non-zero velocities");
        }
        if (!hadDisplacement) {
            return fail("Kinetic flow advection did not displace particles relative to static");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Multi-Frame Temporal Feedback Viscous Damping
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::Sinh;
        params.seedType = SeedType::TorusKnotPQ;
        params.advectionSpeed = 0.50f;
        params.curlStrength = 0.40f;
        params.temporalFeedbackBlend = 0.60f;
        params.kineticViscosity = 0.25f;
        params.trailDecay = 0.90f;

        SculptureProgram program(params);
        auto snap0 = program.evaluate(1.0f, 0.5f, nullptr);
        auto snap1 = program.evaluate(1.05f, 0.5f, &snap0);

        std::size_t activeCount = 0;
        for (const auto& s : snap1.samples) {
            if (s.radius > 0.0f) {
                activeCount++;
                if (!std::isfinite(s.vx) || !std::isfinite(s.vy) || !std::isfinite(s.vz)) {
                    return fail("Temporal feedback produced non-finite velocity");
                }
            }
        }

        if (activeCount == 0) {
            return fail("Temporal feedback produced 0 active samples");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Preset 12 Definition & Parameter Modulation Routing
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 11) {
            return fail("kPresets size < 11 (Preset missing)");
        }

        const auto& p12 = presets[10];
        if (p12.name != "Kinetic Flow Streamline Nexus") {
            return fail("Preset 12 name mismatch");
        }

        if (p12.params.advectionSpeed <= 0.0f || p12.params.curlStrength <= 0.0f) {
            return fail("Preset 12 advectionSpeed or curlStrength is non-positive");
        }

        // Test parameter blending
        const auto& p1 = presets[0];
        auto blended = blendProgramParams(p1.params, p12.params, 0.5f);
        float expectedAdvect = p1.params.advectionSpeed * 0.5f + p12.params.advectionSpeed * 0.5f;
        if (std::abs(blended.advectionSpeed - expectedAdvect) > 1e-4f) {
            return fail("blendProgramParams failed to interpolate advectionSpeed");
        }

        // Test ModulationRouter
        ModulationRouter router;
        SculptureProgramParams testP{};
        testP.advectionSpeed = 0.1f;
        auto target = router.resolveTarget("advectionSpeed");
        if (!target) {
            return fail("ModulationRouter failed to resolve target advectionSpeed");
        }
        target(testP, 0.25f);
        if (std::abs(testP.advectionSpeed - 0.35f) > 1e-4f) {
            return fail("ModulationRouter target application failed for advectionSpeed");
        }
    }

    std::printf("[KineticFlowAdvection] All tests PASS!\n");
    return 0;
}
