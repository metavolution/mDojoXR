#include "QuaternionAlgebra.h"
#include "SculptureProgram.h"
#include "SculptureGpuAbi.h"
#include "SculptureSerializer.h"
#include "SculptureModulator.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[QuaternionHypercomplex] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Quaternion Hamilton Product & Non-Commutative Algebraic Invariants
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::Quaternion;

        // i = (0, 1, 0, 0), j = (0, 0, 1, 0), k = (0, 0, 0, 1)
        const Quaternion qi(0.0f, 1.0f, 0.0f, 0.0f);
        const Quaternion qj(0.0f, 0.0f, 1.0f, 0.0f);
        const Quaternion qk(0.0f, 0.0f, 0.0f, 1.0f);

        // i * j = k
        const Quaternion qij = qi * qj;
        if (std::abs(qij.w) > 1.0e-6f || std::abs(qij.x) > 1.0e-6f
            || std::abs(qij.y) > 1.0e-6f || std::abs(qij.z - 1.0f) > 1.0e-6f) {
            return fail("Quaternion i * j != k");
        }

        // j * i = -k
        const Quaternion qji = qj * qi;
        if (std::abs(qji.w) > 1.0e-6f || std::abs(qji.x) > 1.0e-6f
            || std::abs(qji.y) > 1.0e-6f || std::abs(qji.z - (-1.0f)) > 1.0e-6f) {
            return fail("Quaternion j * i != -k (non-commutative violation)");
        }

        // i^2 = j^2 = k^2 = -1
        const Quaternion qii = qi * qi;
        const Quaternion qjj = qj * qj;
        const Quaternion qkk = qk * qk;
        if (std::abs(qii.w - (-1.0f)) > 1.0e-6f || std::abs(qjj.w - (-1.0f)) > 1.0e-6f || std::abs(qkk.w - (-1.0f)) > 1.0e-6f) {
            return fail("Quaternion fundamental i^2 = j^2 = k^2 = -1 violated");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Quaternion Exponential, Square & Julia Distance Estimation
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::Quaternion;

        const Quaternion q(1.0f, 0.5f, -0.25f, 0.1f);
        const Quaternion qSq = q.square();
        const Quaternion qMul = q * q;

        if (std::abs(qSq.w - qMul.w) > 1.0e-5f || std::abs(qSq.x - qMul.x) > 1.0e-5f
            || std::abs(qSq.y - qMul.y) > 1.0e-5f || std::abs(qSq.z - qMul.z) > 1.0e-5f) {
            return fail("Quaternion square() does not match Hamilton product q * q");
        }

        // Test Julia step with derivative
        Quaternion z(0.1f, 0.2f, 0.0f, 0.0f);
        Quaternion zPrime(1.0f, 0.0f, 0.0f, 0.0f);
        const Quaternion c(-0.4f, 0.6f, 0.0f, 0.0f);

        for (int iter = 0; iter < 10; ++iter) {
            Quaternion::juliaStep(z, zPrime, c);
        }

        const float dist = Quaternion::distanceEstimate(z, zPrime);
        if (std::isnan(dist) || std::isinf(dist) || dist < 0.0f) {
            return fail("Quaternion Julia distance estimate produced invalid/infinite distance");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: CPU Reference Oracle Evaluation with 4D Hypercomplex Types
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.inner = epi_sculpt::InnerMap::QuaternionJulia;
        params.innerB = epi_sculpt::InnerMap::QuaternionMandelbrot;
        params.seedType = epi_sculpt::SeedType::HyperSphere4D;
        params.seedTypeB = epi_sculpt::SeedType::CrossPolytope4D;
        params.colorEffect = epi_sculpt::ColorEffectType::QuaternionCurvature;
        params.enable4D = 1U;
        params.latentW = 0.25f;
        params.topologyBlend = 0.5f;

        epi_sculpt::SculptureProgram program(params);
        const auto snapshot = program.evaluate(1.0f, 0.5f);

        if (snapshot.samples.empty()) {
            return fail("SculptureProgram evaluate returned empty samples array");
        }

        // Verify finite positions and colors
        for (std::size_t i = 0; i < 100; ++i) {
            const auto& s = snapshot.samples[i];
            if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)
                || !std::isfinite(s.r) || !std::isfinite(s.g) || !std::isfinite(s.b)) {
                return fail("SculptureProgram evaluate produced non-finite sample coordinates or colors");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: GPU ABI Numeric ID Parity
    // -------------------------------------------------------------------------
    {
        if (epi_sculpt::gpu_abi::innerId(epi_sculpt::InnerMap::QuaternionJulia) != 19U
            || epi_sculpt::gpu_abi::innerId(epi_sculpt::InnerMap::QuaternionMandelbrot) != 20U
            || epi_sculpt::gpu_abi::innerId(epi_sculpt::InnerMap::OctonionFeedback) != 21U) {
            return fail("gpu_abi::innerId ID parity failure for quaternion maps");
        }

        if (epi_sculpt::gpu_abi::seedId(epi_sculpt::SeedType::HyperSphere4D) != 8U
            || epi_sculpt::gpu_abi::seedId(epi_sculpt::SeedType::CrossPolytope4D) != 9U) {
            return fail("gpu_abi::seedId ID parity failure for 4D seeds");
        }

        if (epi_sculpt::gpu_abi::colorEffectId(epi_sculpt::ColorEffectType::QuaternionCurvature) != 8U) {
            return fail("gpu_abi::colorEffectId ID parity failure for QuaternionCurvature");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Serialization Roundtrip with Quaternion Parameters
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.inner = epi_sculpt::InnerMap::QuaternionJulia;
        params.seedType = epi_sculpt::SeedType::HyperSphere4D;
        params.colorEffect = epi_sculpt::ColorEffectType::QuaternionCurvature;
        params.latentW = 0.42f;

        const std::string text = epi_sculpt::SculptureSerializer::serialize(params);
        const auto deserialized = epi_sculpt::SculptureSerializer::deserialize(text);

        if (!deserialized.has_value()) {
            return fail("SculptureSerializer failed to deserialize quaternion state");
        }

        if (deserialized->inner != epi_sculpt::InnerMap::QuaternionJulia
            || deserialized->seedType != epi_sculpt::SeedType::HyperSphere4D
            || deserialized->colorEffect != epi_sculpt::ColorEffectType::QuaternionCurvature
            || std::abs(deserialized->latentW - 0.42f) > 1.0e-5f) {
            return fail("SculptureSerializer corrupted quaternion parameters on roundtrip");
        }
    }

    std::printf("[QuaternionHypercomplex] PASS: 4D Quaternion algebra, CPU oracle, GPU ABI, and serialization validated.\n");
    return 0;
}
