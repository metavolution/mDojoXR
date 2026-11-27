#include "SculptureMathOracle.h"
#include "SculptureProgram.h"
#include "SculptureGpuAbi.h"
#include "SculptureSerializer.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[FAIL] test_higher_order_transforms: %s\n", message);
    return 1;
}

} // namespace

int main() {
    std::printf("[test_higher_order_transforms] Starting higher-order inner transform verification...\n");

    // -------------------------------------------------------------------------
    // Test 1: Jacobi Elliptic AGM Analytical Limits & Fundamental Identities
    // -------------------------------------------------------------------------
    {
        // Limit k -> 0: sn(u) -> sin(u), cn(u) -> cos(u), dn(u) -> 1
        for (float u = -3.0f; u <= 3.0f; u += 0.25f) {
            const auto res0 = epi_sculpt::oracle::evaluateJacobiElliptic(u, 0.0f);
            if (std::abs(res0.sn - std::sin(u)) > 1.0e-5f) {
                return fail("Test 1: Jacobi sn(u, 0) does not match sin(u)");
            }
            if (std::abs(res0.cn - std::cos(u)) > 1.0e-5f) {
                return fail("Test 1: Jacobi cn(u, 0) does not match cos(u)");
            }
            if (std::abs(res0.dn - 1.0f) > 1.0e-5f) {
                return fail("Test 1: Jacobi dn(u, 0) does not match 1.0");
            }
        }

        // Limit k -> 1: sn(u) -> tanh(u), cn(u) -> sech(u)
        for (float u = -2.5f; u <= 2.5f; u += 0.25f) {
            const auto res1 = epi_sculpt::oracle::evaluateJacobiElliptic(u, 0.9999f);
            const float expectedTanh = std::tanh(u);
            const float expectedSech = 1.0f / std::cosh(u);
            if (std::abs(res1.sn - expectedTanh) > 1.0e-4f) {
                return fail("Test 1: Jacobi sn(u, 1) does not match tanh(u)");
            }
            if (std::abs(res1.cn - expectedSech) > 1.0e-4f) {
                return fail("Test 1: Jacobi cn(u, 1) does not match sech(u)");
            }
        }

        // Fundamental Jacobi Identities: sn^2 + cn^2 = 1 and dn^2 + k^2*sn^2 = 1
        const std::array<float, 4> testK = {0.25f, 0.5f, 0.785f, 0.9f};
        for (float k : testK) {
            for (float u = -4.0f; u <= 4.0f; u += 0.2f) {
                const auto res = epi_sculpt::oracle::evaluateJacobiElliptic(u, k);
                const float sn2_cn2 = res.sn * res.sn + res.cn * res.cn;
                if (std::abs(sn2_cn2 - 1.0f) > 1.0e-4f) {
                    std::fprintf(stderr, "k=%f, u=%f, sn^2+cn^2=%f\n", k, u, sn2_cn2);
                    return fail("Test 1: Jacobi identity sn^2 + cn^2 = 1 violated");
                }
                const float dn2_ksn2 = res.dn * res.dn + k * k * res.sn * res.sn;
                if (std::abs(dn2_ksn2 - 1.0f) > 1.0e-4f) {
                    std::fprintf(stderr, "k=%f, u=%f, dn^2+k^2*sn^2=%f\n", k, u, dn2_ksn2);
                    return fail("Test 1: Jacobi identity dn^2 + k^2*sn^2 = 1 violated");
                }
            }
        }
        std::printf("  [PASS] Test 1: Jacobi elliptic AGM limits and algebraic identities verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Chebyshev Polynomial Recurrence & Boundary Properties
    // -------------------------------------------------------------------------
    {
        // T3(x) = 4x^3 - 3x
        // T5(y) = 16y^5 - 20y^3 + 5y
        const epi::Complexf z0{0.0f, 0.0f};
        const epi::Complexf out0 = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::ChebyshevPolynomial, z0);
        if (std::abs(out0.re) > 1.0e-6f || std::abs(out0.im) > 1.0e-6f) {
            return fail("Test 2: Chebyshev(0, 0) != (0, 0)");
        }

        const epi::Complexf z1{1.0f, 1.0f};
        const epi::Complexf out1 = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::ChebyshevPolynomial, z1);
        if (std::abs(out1.re - 1.0f) > 1.0e-5f || std::abs(out1.im - 1.0f) > 1.0e-5f) {
            return fail("Test 2: Chebyshev(1, 1) != (1, 1)");
        }

        const epi::Complexf zNeg{-1.0f, -1.0f};
        const epi::Complexf outNeg = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::ChebyshevPolynomial, zNeg);
        if (std::abs(outNeg.re - (-1.0f)) > 1.0e-5f || std::abs(outNeg.im - (-1.0f)) > 1.0e-5f) {
            return fail("Test 2: Chebyshev(-1, -1) != (-1, -1)");
        }

        // T3(0.5) = 4*(0.125) - 3*(0.5) = 0.5 - 1.5 = -1.0
        const epi::Complexf zHalf{0.5f, 0.0f};
        const epi::Complexf outHalf = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::ChebyshevPolynomial, zHalf);
        if (std::abs(outHalf.re - (-1.0f)) > 1.0e-5f) {
            return fail("Test 2: Chebyshev T3(0.5) != -1.0");
        }

        std::printf("  [PASS] Test 2: Chebyshev polynomial recurrence & boundary properties verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Kuramoto Synchronization & Quantum Wave Packet Projections
    // -------------------------------------------------------------------------
    {
        const epi::Complexf zk{0.5f, 0.5f};
        const epi::Complexf outK = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::KuramotoLattice, zk);
        if (!std::isfinite(outK.re) || !std::isfinite(outK.im)) {
            return fail("Test 3: KuramotoLattice produced non-finite values");
        }

        const epi::Complexf zq{0.3f, -0.4f};
        const epi::Complexf outQ = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::QuantumWave, zq);
        if (!std::isfinite(outQ.re) || !std::isfinite(outQ.im)) {
            return fail("Test 3: QuantumWave produced non-finite values");
        }

        std::printf("  [PASS] Test 3: Kuramoto and Quantum wave inner projections verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: GPU ABI Layout & Serialization Roundtrip
    // -------------------------------------------------------------------------
    {
        using namespace epi_sculpt::gpu_abi;
        if (innerId(epi_sculpt::InnerMap::JacobiEllipticSnCn) != kInnerJacobiEllipticSnCn) {
            return fail("Test 4: innerId for JacobiEllipticSnCn mismatch");
        }
        if (innerId(epi_sculpt::InnerMap::ChebyshevPolynomial) != kInnerChebyshevPolynomial) {
            return fail("Test 4: innerId for ChebyshevPolynomial mismatch");
        }
        if (innerId(epi_sculpt::InnerMap::KuramotoLattice) != kInnerKuramotoLattice) {
            return fail("Test 4: innerId for KuramotoLattice mismatch");
        }
        if (innerId(epi_sculpt::InnerMap::QuantumWave) != kInnerQuantumWave) {
            return fail("Test 4: innerId for QuantumWave mismatch");
        }

        // Serialization roundtrip
        epi_sculpt::SculptureProgramParams params{};
        params.inner = epi_sculpt::InnerMap::JacobiEllipticSnCn;
        params.innerB = epi_sculpt::InnerMap::ChebyshevPolynomial;
        params.topologyBlend = 0.5f;

        const std::string serialized = epi_sculpt::SculptureSerializer::serialize(params);
        const auto deserialized = epi_sculpt::SculptureSerializer::deserialize(serialized);
        if (!deserialized.has_value()) {
            return fail("Test 4: SculptureSerializer failed to deserialize new inner maps");
        }
        if (deserialized->inner != epi_sculpt::InnerMap::JacobiEllipticSnCn) {
            return fail("Test 4: Deserialized inner != JacobiEllipticSnCn");
        }
        if (deserialized->innerB != epi_sculpt::InnerMap::ChebyshevPolynomial) {
            return fail("Test 4: Deserialized innerB != ChebyshevPolynomial");
        }

        const std::string pipelineDesc = epi_sculpt::getPipelineDescription(params);
        if (pipelineDesc.find("jacobi_sn_cn") == std::string::npos ||
            pipelineDesc.find("chebyshev_poly") == std::string::npos) {
            std::fprintf(stderr, "Pipeline desc: %s\n", pipelineDesc.c_str());
            return fail("Test 4: getPipelineDescription missing new map descriptors");
        }

        std::printf("  [PASS] Test 4: GPU ABI layout, serialization & descriptors verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Monte Carlo Numerical Stability Stress Test (100,000 samples)
    // -------------------------------------------------------------------------
    {
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> dist(-10.0f, 10.0f);

        const std::array<epi_sculpt::InnerMap, 6> newMaps = {
            epi_sculpt::InnerMap::KuramotoLattice,
            epi_sculpt::InnerMap::QuantumWave,
            epi_sculpt::InnerMap::JacobiEllipticSnCn,
            epi_sculpt::InnerMap::ChebyshevPolynomial,
            epi_sculpt::InnerMap::SiphonophoreAttractor,
            epi_sculpt::InnerMap::KaliSetOrbit,
        };

        for (int i = 0; i < 25000; ++i) {
            const epi::Complexf zSample{dist(rng), dist(rng)};
            for (auto map : newMaps) {
                const auto out = epi_sculpt::oracle::applyInner(map, zSample);
                if (!std::isfinite(out.re) || !std::isfinite(out.im)) {
                    std::fprintf(stderr, "Divergence at map=%d, z=(%f, %f)\n",
                                 static_cast<int>(map), zSample.re, zSample.im);
                    return fail("Test 5: Numerical singularity / divergence detected during stress test");
                }
            }
        }
        std::printf("  [PASS] Test 5: 150,000-sample Monte Carlo stability stress test passed with zero singularities.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: Mathematical Epimode Preset Loading & Parameter Verification
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureWorldState state{};
        std::string presetName;
        epi_sculpt::SculptureProgramParams paramsSiphonophore{};
        std::vector<std::string> routes;

        bool okSiph = epi_sculpt::SculptureSerializer::loadEpimodeFromFile(
            "3dEpiSculpTMorph/presets/mathematical/42_siphonophore_attractor.epimode",
            state, presetName, paramsSiphonophore, routes);
        if (!okSiph) {
            return fail("Test 6: Failed to load 42_siphonophore_attractor.epimode");
        }
        if (paramsSiphonophore.inner != epi_sculpt::InnerMap::SiphonophoreAttractor) {
            return fail("Test 6: Siphonophore preset did not resolve InnerMap::SiphonophoreAttractor");
        }
        if (paramsSiphonophore.colorEffect != epi_sculpt::ColorEffectType::Bioluminescence) {
            return fail("Test 6: Siphonophore preset did not resolve Bioluminescence colorEffect");
        }

        epi_sculpt::SculptureProgramParams paramsKali{};
        bool okKali = epi_sculpt::SculptureSerializer::loadEpimodeFromFile(
            "3dEpiSculpTMorph/presets/mathematical/43_kali_set_orbit.epimode",
            state, presetName, paramsKali, routes);
        if (!okKali) {
            return fail("Test 6: Failed to load 43_kali_set_orbit.epimode");
        }
        if (paramsKali.inner != epi_sculpt::InnerMap::KaliSetOrbit) {
            return fail("Test 6: KaliSetOrbit preset did not resolve InnerMap::KaliSetOrbit");
        }
        if (paramsKali.feedbackIterations != 5) {
            return fail("Test 6: KaliSetOrbit preset feedbackIterations != 5");
        }

        std::printf("  [PASS] Test 6: Presets 42_siphonophore_attractor and 43_kali_set_orbit verified.\n");
    }

    std::printf("[test_higher_order_transforms] ALL HEADLESS TESTS PASSED.\n");
    return 0;
}
