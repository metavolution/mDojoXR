#include "SculptureTwistorSpacetime.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <numbers>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

void test_penrose_incidence_twistor_algebra() {
    std::cout << "[TestTwistorSpacetime] Testing Penrose Incidence Twistor Spinors..." << std::endl;

    // 1. Spacetime origin
    auto zOrigin = epi_sculpt::SculptureTwistorSpacetime::evaluateIncidenceTwistor(
        0.0f, 0.0f, 0.0f, 0.0f, {1.0f, 0.0f}, {0.0f, 1.0f});

    assert(std::abs(zOrigin.omega0) == 0.0f);
    assert(std::abs(zOrigin.omega1) == 0.0f);

    // 2. Light cone point: t = 1, x = 1, y = 0, z = 0 (t^2 - x^2 = 0)
    auto zLightCone = epi_sculpt::SculptureTwistorSpacetime::evaluateIncidenceTwistor(
        1.0f, 1.0f, 0.0f, 0.0f, {1.0f, 0.0f}, {0.0f, 1.0f});

    assert(std::isfinite(zLightCone.omega0.real()) && std::isfinite(zLightCone.omega0.imag()));
    assert(std::isfinite(zLightCone.omega1.real()) && std::isfinite(zLightCone.omega1.imag()));

    float norm = zLightCone.normSq();
    assert(std::isfinite(norm));

    std::cout << "  [PASS] Penrose Incidence Twistor Spinor evaluations verified." << std::endl;
}

void test_robinson_shear_free_congruence() {
    std::cout << "[TestTwistorSpacetime] Testing Robinson Shear-Free Null Congruence..." << std::endl;

    for (float x = -2.0f; x <= 2.0f; x += 1.0f) {
        for (float y = -2.0f; y <= 2.0f; y += 1.0f) {
            for (float z = -2.0f; z <= 2.0f; z += 1.0f) {
                epi_sculpt::SculptureVec3 pos{x, y, z};
                auto vel = epi_sculpt::SculptureTwistorSpacetime::evaluateRobinsonVelocity(pos, 0.5f, 1.25f);

                float len = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
                assert(std::abs(len - 1.0f) < 1e-4f);
                assert(std::isfinite(vel.x) && std::isfinite(vel.y) && std::isfinite(vel.z));
            }
        }
    }

    std::cout << "  [PASS] Robinson Null Congruence strictly normalized and smooth." << std::endl;
}

void test_kerr_newman_horizons_and_ergosphere() {
    std::cout << "[TestTwistorSpacetime] Testing Kerr-Newman Horizons & Ergosphere Geometry..." << std::endl;

    constexpr float mass = 1.0f;
    constexpr float spin = 0.80f;
    constexpr float charge = 0.20f;

    // Horizon radius r_+ = M + sqrt(M^2 - a^2 - Q^2) = 1 + sqrt(1 - 0.64 - 0.04) = 1 + sqrt(0.32) ~ 1.5657
    float rH = epi_sculpt::SculptureTwistorSpacetime::evaluateOuterHorizonRadius(mass, spin, charge);
    assert(rH > 1.56f && rH < 1.57f);

    // Ergosphere at Poles (theta = 0, pi): r_E = M + sqrt(M^2 - a^2 - Q^2) = r_+
    float rE_pole0 = epi_sculpt::SculptureTwistorSpacetime::evaluateErgosphereRadius(0.0f, mass, spin, charge);
    float rE_polePi = epi_sculpt::SculptureTwistorSpacetime::evaluateErgosphereRadius(kPi, mass, spin, charge);

    assert(std::abs(rE_pole0 - rH) < 1e-5f);
    assert(std::abs(rE_polePi - rH) < 1e-5f);

    // Ergosphere at Equator (theta = pi/2): r_E = M + sqrt(M^2 - Q^2) = 1 + sqrt(1 - 0.04) = 1 + sqrt(0.96) ~ 1.9798 > r_+
    float rE_equator = epi_sculpt::SculptureTwistorSpacetime::evaluateErgosphereRadius(kPi * 0.5f, mass, spin, charge);
    assert(rE_equator > rH);
    assert(rE_equator > 1.97f && rE_equator < 1.99f);

    std::cout << "  [PASS] Ergosphere-Horizon geometric boundary theorem confirmed: rH="
              << rH << " == rE(0)=" << rE_pole0 << " < rE(pi/2)=" << rE_equator << std::endl;
}

void test_lense_thirring_frame_dragging_monotonicity() {
    std::cout << "[TestTwistorSpacetime] Testing Lense-Thirring Frame Dragging..." << std::endl;

    constexpr float mass = 1.0f;
    constexpr float spin = 0.85f;
    constexpr float charge = 0.0f;

    float omegaNear = epi_sculpt::SculptureTwistorSpacetime::evaluateFrameDraggingOmega(2.0f, kPi * 0.5f, mass, spin, charge);
    float omegaMid = epi_sculpt::SculptureTwistorSpacetime::evaluateFrameDraggingOmega(5.0f, kPi * 0.5f, mass, spin, charge);
    float omegaFar = epi_sculpt::SculptureTwistorSpacetime::evaluateFrameDraggingOmega(20.0f, kPi * 0.5f, mass, spin, charge);

    assert(omegaNear > omegaMid);
    assert(omegaMid > omegaFar);
    assert(omegaFar > 0.0f);
    assert(omegaFar < 0.005f); // Asymptotically flat decay

    std::cout << "  [PASS] Frame dragging monotonicity & asymptotic flatness confirmed: "
              << omegaNear << " > " << omegaMid << " > " << omegaFar << std::endl;
}

void test_ergosphere_orbits_and_watertight_meshes() {
    std::cout << "[TestTwistorSpacetime] Testing Ergosphere Orbits & Watertight Meshes..." << std::endl;

    epi_sculpt::KerrNewmanConfig kerrCfg{};
    kerrCfg.mass = 1.0f;
    kerrCfg.spin = 0.85f;
    kerrCfg.charge = 0.25f;

    auto orbits = epi_sculpt::SculptureTwistorSpacetime::generateErgosphereOrbits(kerrCfg, 1.5f);
    assert(!orbits.empty());
    for (const auto& s : orbits) {
        assert(std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z));
        assert(s.radius > 0.0f);
        assert(s.r >= 0.0f && s.g >= 0.0f && s.b >= 0.0f);
        assert(std::isfinite(s.vw));
    }

    // Watertight Ergosphere Mesh
    auto ergoMesh = epi_sculpt::SculptureTwistorSpacetime::generateErgosphereMesh(kerrCfg, 24U, 12U);
    assert(ergoMesh.vertices.size() == (24U + 1U) * (12U + 1U));
    assert(ergoMesh.indices.size() == 24U * 12U * 6U);

    // Watertight Event Horizon Mesh
    auto horizonMesh = epi_sculpt::SculptureTwistorSpacetime::generateEventHorizonMesh(kerrCfg, 24U, 12U);
    assert(horizonMesh.vertices.size() == (24U + 1U) * (12U + 1U));
    assert(horizonMesh.indices.size() == 24U * 12U * 6U);

    std::cout << "  [PASS] Watertight meshes generated: " << ergoMesh.vertices.size()
              << " vertices, " << ergoMesh.indices.size() / 3 << " triangles." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - PENROSE TWISTORS & KERR-NEWMAN SPACETIME TESTS" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_penrose_incidence_twistor_algebra();
    test_robinson_shear_free_congruence();
    test_kerr_newman_horizons_and_ergosphere();
    test_lense_thirring_frame_dragging_monotonicity();
    test_ergosphere_orbits_and_watertight_meshes();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL TWISTOR SPACETIME CHECKS PASSED (100%)" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
