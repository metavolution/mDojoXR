#include "OctonionAlgebra.h"
#include "SculptureProgram.h"
#include "SculptureGpuAbi.h"
#include "SculpturePresets.h"
#include "SculptureSerializer.h"

#include <cassert>
#include <cmath>
#include <iostream>

namespace {

void test_octonion_non_associativity_and_associator() {
    std::cout << "[TestOctonion] Testing 8D Cayley-Dickson multiplication & non-zero associator..." << std::endl;

    // Construct three non-trivial octonions
    const epi_sculpt::Octonion x(1.0f, 0.5f, -0.2f, 0.3f, 0.4f, -0.1f, 0.2f, -0.3f);
    const epi_sculpt::Octonion y(0.2f, -0.4f, 0.8f, -0.1f, 0.3f, 0.5f, -0.2f, 0.1f);
    const epi_sculpt::Octonion z(0.5f, 0.1f, -0.3f, 0.6f, -0.2f, 0.4f, 0.1f, -0.5f);

    const epi_sculpt::Octonion xy_z = (x * y) * z;
    const epi_sculpt::Octonion x_yz = x * (y * z);
    const epi_sculpt::Octonion assoc = epi_sculpt::Octonion::associator(x, y, z);

    // Physical & mathematical law of Octonions: non-associative ([x,y,z] != 0)
    assert(assoc.normSq() > 1e-4f);
    assert(std::abs(xy_z.e0 - x_yz.e0) > 1e-4f ||
           std::abs(xy_z.e1 - x_yz.e1) > 1e-4f ||
           std::abs(xy_z.e4 - x_yz.e4) > 1e-4f);

    std::cout << "  [PASS] Non-associator confirmed: ||[X, Y, Z]|| = " << assoc.norm() << " > 0." << std::endl;
}

void test_g2_automorphism_invariance() {
    std::cout << "[TestOctonion] Testing G2 Lie automorphism identity g(X * Y) == g(X) * g(Y)..." << std::endl;

    const epi_sculpt::Octonion a(0.8f, 0.2f, -0.5f, 0.1f, 0.3f, -0.2f, 0.4f, -0.1f);
    const epi_sculpt::Octonion b(0.5f, -0.3f, 0.4f, 0.2f, -0.1f, 0.6f, -0.3f, 0.2f);
    constexpr float theta = 0.45f;

    const epi_sculpt::Octonion g_ab = epi_sculpt::Octonion::rotateG2(a * b, theta);
    const epi_sculpt::Octonion ga_gb = epi_sculpt::Octonion::rotateG2(a, theta) * epi_sculpt::Octonion::rotateG2(b, theta);

    // G2 automorphism preserves the octonionic product exactly
    const float diff = (g_ab - ga_gb).norm();
    assert(diff < 1e-4f);

    std::cout << "  [PASS] G2 Lie automorphism verified with residual ||g(ab) - g(a)g(b)|| = " << diff << std::endl;
}

void test_s7_hopf_fibration_projection() {
    std::cout << "[TestOctonion] Testing S^7 -> S^4 -> S^2 Hopf fibration projection..." << std::endl;

    const epi_sculpt::Octonion s(0.5f, 0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f);
    const auto p3 = s.projectTo3D();

    assert(std::isfinite(p3[0]) && std::isfinite(p3[1]) && std::isfinite(p3[2]));
    const float lenP3 = std::sqrt(p3[0] * p3[0] + p3[1] * p3[1] + p3[2] * p3[2]);
    assert(lenP3 > 0.0f && lenP3 < 5.0f);

    std::cout << "  [PASS] 8D -> 3D Hopf projection verified: (" << p3[0] << ", " << p3[1] << ", " << p3[2] << ")" << std::endl;
}

void test_program_evaluation_with_octonion_associator() {
    std::cout << "[TestOctonion] Testing SculptureProgram evaluation with OctonionAssociatorManifold..." << std::endl;

    epi_sculpt::SculptureProgramParams params{};
    params.inner = epi_sculpt::InnerMap::OctonionAssociatorManifold;
    params.seedType = epi_sculpt::SeedType::OctonionFibrationS7;
    params.worldScale = 0.90f;

    epi_sculpt::SculptureProgram program{params};
    const auto snapshot = program.evaluate(2.0f, 0.75f);

    assert(!snapshot.samples.empty());
    for (const auto& sample : snapshot.samples) {
        assert(std::isfinite(sample.x) && std::isfinite(sample.y) && std::isfinite(sample.z));
        assert(std::abs(sample.x) <= 2.46f);
        assert(std::abs(sample.y) <= 2.16f);
        assert(std::abs(sample.z) <= 2.46f);
    }

    std::cout << "  [PASS] Program evaluated across " << snapshot.samples.size() << " samples within domain bounds." << std::endl;
}

void test_gpu_abi_and_preset_26() {
    std::cout << "[TestOctonion] Testing GPU ABI IDs and Preset 26..." << std::endl;

    assert(epi_sculpt::gpu_abi::innerId(epi_sculpt::InnerMap::OctonionAssociatorManifold) == 34U);
    assert(epi_sculpt::gpu_abi::seedId(epi_sculpt::SeedType::OctonionFibrationS7) == 14U);

    const auto presets = epi_sculpt::sculpturePresets();
    assert(presets.size() == 30U);
    const auto& p26 = presets[25];
    assert(p26.name == "8D Octonionic G2 Exceptional Lie Cathedral");
    assert(p26.params.inner == epi_sculpt::InnerMap::OctonionAssociatorManifold);
    assert(p26.params.seedType == epi_sculpt::SeedType::OctonionFibrationS7);

    epi_sculpt::SculptureProgram program{p26.params};
    const auto snapshot = program.evaluate(3.0f, 1.0f);
    for (const auto& sample : snapshot.samples) {
        assert(std::abs(sample.x) <= 2.46f);
        assert(std::abs(sample.y) <= 2.16f);
        assert(std::abs(sample.z) <= 2.46f);
    }

    std::cout << "  [PASS] Preset 26 verified with exact GPU ABI parity." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - 8D OCTONIONIC G2 ALGEBRA VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_octonion_non_associativity_and_associator();
    test_g2_automorphism_invariance();
    test_s7_hopf_fibration_projection();
    test_program_evaluation_with_octonion_associator();
    test_gpu_abi_and_preset_26();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL 8D OCTONIONIC CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
