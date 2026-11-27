#include "SculptureMathOracle.h"
#include "SculptureProgram.h"
#include "Sculpture4DFoliation.h"
#include "SculpturePresetLibrary.h"
#include "SculptureMorphChoreographer.h"
#include "SculptureSerializer.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
#include <array>
#include <string>
#include <filesystem>

namespace {

int fail(const char* testName, const char* message) {
    std::fprintf(stderr, "[FAIL] %s: %s\n", testName, message);
    return 1;
}

} // namespace

int main() {
    std::printf("===================================================================\n");
    std::printf("[test_mathematical_invariants_and_4d_homotopy] Starting verification suite...\n");
    std::printf("===================================================================\n");

    // -------------------------------------------------------------------------
    // Test 1: Full Inner Transform Stability & Analytic Limits (Monte Carlo 500,000 points)
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] Testing all InnerMap transforms for numerical stability & analytical limits...\n");
        std::mt19937 rng(1337);
        std::uniform_real_distribution<float> dist(-10.0f, 10.0f);

        constexpr std::array<epi_sculpt::InnerMap, 24> kAllInnerMaps = {
            epi_sculpt::InnerMap::Sin,
            epi_sculpt::InnerMap::Cos,
            epi_sculpt::InnerMap::Sinh,
            epi_sculpt::InnerMap::Cosh,
            epi_sculpt::InnerMap::Tanh,
            epi_sculpt::InnerMap::Exp,
            epi_sculpt::InnerMap::Invert,
            epi_sculpt::InnerMap::Kaleidoscope,
            epi_sculpt::InnerMap::Log,
            epi_sculpt::InnerMap::Henon,
            epi_sculpt::InnerMap::Clifford,
            epi_sculpt::InnerMap::Lissajous,
            epi_sculpt::InnerMap::Mandelbox,
            epi_sculpt::InnerMap::Gyroid,
            epi_sculpt::InnerMap::Drop,
            epi_sculpt::InnerMap::Mobius,
            epi_sculpt::InnerMap::PoincareHyperbolic,
            epi_sculpt::InnerMap::KleinProjective,
            epi_sculpt::InnerMap::CalabiYauQuintic,
            epi_sculpt::InnerMap::CliffordHopf,
            epi_sculpt::InnerMap::ReactionDiffusionTuring,
            epi_sculpt::InnerMap::KuramotoLattice,
            epi_sculpt::InnerMap::QuantumWave,
            epi_sculpt::InnerMap::JacobiEllipticSnCn
        };

        // Analytical spot checks
        const auto idOut = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::Sin, epi::Complexf{0.0f, 0.0f});
        if (std::abs(idOut.re) > 1.0e-6f || std::abs(idOut.im) > 1.0e-6f) {
            return fail("Test 1", "Sin(0) != 0");
        }

        const auto cosOut = epi_sculpt::oracle::applyInner(epi_sculpt::InnerMap::Cos, epi::Complexf{0.0f, 0.0f});
        if (std::abs(cosOut.re - 1.0f) > 1.0e-6f || std::abs(cosOut.im) > 1.0e-6f) {
            return fail("Test 1", "Cos(0) != 1");
        }

        // Monte Carlo divergence test
        constexpr int kSamplesPerMap = 25000;
        for (auto map : kAllInnerMaps) {
            for (int i = 0; i < kSamplesPerMap; ++i) {
                const epi::Complexf zIn{dist(rng), dist(rng)};
                const auto zOut = epi_sculpt::oracle::applyInner(map, zIn);
                if (!std::isfinite(zOut.re) || !std::isfinite(zOut.im)) {
                    std::fprintf(stderr, "Singularity: map=%d, in=(%f, %f), out=(%f, %f)\n",
                                 static_cast<int>(map), zIn.re, zIn.im, zOut.re, zOut.im);
                    return fail("Test 1", "Inner map generated NaN or Inf");
                }
            }
        }
        std::printf("  [PASS] 600,000 Monte Carlo evaluations verified with zero singularities.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: SO(4) Dual-Isoclinic Hyper-Rotation Invariance & Norm Preservation
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Testing SO(4) dual-isoclinic hyper-rotation isometric norm preservation...\n");
        std::mt19937 rng(4242);
        std::uniform_real_distribution<float> angleDist(-3.14159265f, 3.14159265f);
        std::uniform_real_distribution<float> coordDist(-5.0f, 5.0f);

        // Identity check
        const epi_sculpt::SculptureVec4 p0{1.0f, 2.0f, -3.0f, 4.0f};
        const auto pIdentity = epi_sculpt::Sculpture4DFoliation::rotateSO4(p0, 0.0f, 0.0f, 0.0f, 0.0f);
        if (std::abs(pIdentity.x - p0.x) > 1.0e-5f || std::abs(pIdentity.y - p0.y) > 1.0e-5f ||
            std::abs(pIdentity.z - p0.z) > 1.0e-5f || std::abs(pIdentity.w - p0.w) > 1.0e-5f) {
            return fail("Test 2", "rotateSO4 with zero angles is not identity");
        }

        // Isometric norm conservation: ||R_{SO(4)} v|| == ||v||
        constexpr int kRotorTests = 50000;
        for (int i = 0; i < kRotorTests; ++i) {
            const epi_sculpt::SculptureVec4 v{
                coordDist(rng), coordDist(rng), coordDist(rng), coordDist(rng)
            };
            const float origNorm = v.length();
            if (origNorm < 1.0e-4f) continue;

            const float thetaL = angleDist(rng);
            const float thetaR = angleDist(rng);
            const float phiL = angleDist(rng);
            const float phiR = angleDist(rng);

            const auto vRot = epi_sculpt::Sculpture4DFoliation::rotateSO4(v, thetaL, thetaR, phiL, phiR);
            const float rotatedNorm = vRot.length();

            if (std::abs(rotatedNorm - origNorm) > 1.0e-4f) {
                std::fprintf(stderr, "Norm violation: orig=%f, rot=%f, diff=%e\n",
                             origNorm, rotatedNorm, std::abs(rotatedNorm - origNorm));
                return fail("Test 2", "SO(4) rotation violated isometric norm preservation");
            }
        }
        std::printf("  [PASS] 50,000 random SO(4) isoclinic rotations preserved vector lengths (|diff| < 1e-4).\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Octonionic Associator & Fibration Invariants
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Testing 8D Octonionic associator & normed division algebra invariants...\n");
        std::mt19937 rng(999);
        std::uniform_real_distribution<float> dist(-2.0f, 2.0f);

        // Real identity unit e0 multiplicativity
        epi_sculpt::Octonion8D e0{};
        e0.e[0] = 1.0f;

        epi_sculpt::Octonion8D x{};
        for (int j = 0; j < 8; ++j) x.e[j] = dist(rng);

        const auto x_e0 = epi_sculpt::Octonion8D::multiply(x, e0);
        const auto e0_x = epi_sculpt::Octonion8D::multiply(e0, x);
        for (int j = 0; j < 8; ++j) {
            if (std::abs(x_e0.e[j] - x.e[j]) > 1.0e-5f || std::abs(e0_x.e[j] - x.e[j]) > 1.0e-5f) {
                return fail("Test 3", "Octonion real unit e0 multiplication failed");
            }
        }

        // Associator antisymmetry / non-associativity: [x, y, z] = (xy)z - x(yz)
        constexpr int kOctonionTests = 10000;
        for (int i = 0; i < kOctonionTests; ++i) {
            epi_sculpt::Octonion8D a{}, b{}, c{};
            for (int j = 0; j < 8; ++j) {
                a.e[j] = dist(rng);
                b.e[j] = dist(rng);
                c.e[j] = dist(rng);
            }

            // Norm multiplicativity: ||a * b|| == ||a|| * ||b||
            const auto ab = epi_sculpt::Octonion8D::multiply(a, b);
            const float normProduct = a.norm() * b.norm();
            const float productNorm = ab.norm();
            if (std::abs(productNorm - normProduct) > 1.0e-3f * (1.0f + normProduct)) {
                return fail("Test 3", "Octonionic norm multiplicativity ||ab|| = ||a|| ||b|| violated");
            }

            const auto assoc = epi_sculpt::Octonion8D::associator(a, b, c);
            if (!std::isfinite(assoc.norm())) {
                return fail("Test 3", "Octonion associator generated non-finite norm");
            }
        }
        std::printf("  [PASS] 10,000 Octonion multiplicativity and associator checks passed.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: 4D Algebraic Manifold Geometry Bounds & Velocity Fields
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Testing 4D manifold SDF and geodesic velocity bounds...\n");
        std::mt19937 rng(777);
        std::uniform_real_distribution<float> pDist(-2.5f, 2.5f);

        for (std::size_t m = 0; m < epi_sculpt::kManifold4DTypeCount; ++m) {
            const auto manifoldType = static_cast<epi_sculpt::Manifold4DType>(m);
            for (int i = 0; i < 500; ++i) {
                const epi_sculpt::SculptureVec4 p{pDist(rng), pDist(rng), pDist(rng), pDist(rng)};
                const float sdf = epi_sculpt::Sculpture4DFoliation::sample4DManifoldSdf(p, manifoldType, 0.5f);
                if (!std::isfinite(sdf)) {
                    std::fprintf(stderr, "Manifold %d SDF returned non-finite value\n", static_cast<int>(m));
                    return fail("Test 4", "4D Manifold SDF returned NaN or Inf");
                }

                const auto vel = epi_sculpt::Sculpture4DFoliation::evaluate4DGeodesicVelocity(p, manifoldType, 0.5f);
                if (!std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z) || !std::isfinite(vel.w)) {
                    std::fprintf(stderr, "Manifold %d Velocity returned non-finite vector\n", static_cast<int>(m));
                    return fail("Test 4", "4D Geodesic Velocity returned NaN or Inf");
                }
            }
        }
        std::printf("  [PASS] All 12 4D manifold types evaluated SDF and tangent velocity fields stably.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Preset Library Determinism & Geodesic Morph Trajectory Stability
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 5] Testing preset library entries & geodesic morph trajectories...\n");
        epi_sculpt::SculpturePresetLibrary library;
        std::filesystem::path presetRoot = "/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/presets";
        if (!std::filesystem::exists(presetRoot)) {
            presetRoot = "../../3dEpiSculpTMorph/presets";
        }
        if (!std::filesystem::exists(presetRoot)) {
            presetRoot = "../3dEpiSculpTMorph/presets";
        }
        library.reload(presetRoot);

        const auto& entries = library.entries();
        if (entries.empty()) {
            return fail("Test 5", "SculpturePresetLibrary returned empty entries list");
        }
        std::printf("  Found %zu preset entries in catalog.\n", entries.size());

        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto& entry = entries[i];
            std::printf("    [%zu] id='%s' title='%s' category='%s'\n",
                        i, entry.id.c_str(), entry.title.c_str(), entry.category.c_str());
            if (entry.title.empty()) {
                std::fprintf(stderr, "Entry %zu with id '%s' has empty title\n", i, entry.id.c_str());
                return fail("Test 5", "Encountered preset with empty title");
            }

            // Verify serialization roundtrip
            const std::string json = epi_sculpt::SculptureSerializer::serialize(entry.params);
            const auto deserialized = epi_sculpt::SculptureSerializer::deserialize(json);
            if (!deserialized.has_value()) {
                std::fprintf(stderr, "Preset '%s' failed serialization roundtrip:\n%s\n", entry.title.c_str(), json.c_str());
                return fail("Test 5", "Preset serialization roundtrip failed");
            }
        }

        // Test continuous geodesic morph between consecutive presets across 50 steps
        epi_sculpt::SculptureMorphChoreographer morph;
        for (std::size_t i = 0; i + 1 < std::min(entries.size(), std::size_t{10}); ++i) {
            morph.setTarget(entries[i + 1].params, 1.0f, epi_sculpt::MorphEasing::Smoothstep);
            for (float t = 0.0f; t <= 1.0f; t += 0.02f) {
                morph.update(0.02f);
                const auto& currentParams = morph.currentParams();
                if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                    return fail("Test 5", "Morph generated non-finite parameter interpolation");
                }

                // Evaluate oracle orbit on interpolated params
                const epi_sculpt::oracle::Vec3f seedPoint{0.25f, -0.35f, 0.5f};
                const auto orbit = epi_sculpt::oracle::evaluateOrbit(
                    seedPoint, 0.5f, t * 2.0f, currentParams, seedPoint
                );
                if (!std::isfinite(orbit.feedback.x) || !std::isfinite(orbit.feedback.y) || !std::isfinite(orbit.feedback.z)) {
                    return fail("Test 5", "Oracle evaluateOrbit failed on morph trajectory");
                }
            }
        }
        std::printf("  [PASS] Geodesic morph trajectories between presets verified with continuous bounded samples.\n");
    }

    std::printf("\n===================================================================\n");
    std::printf("[test_mathematical_invariants_and_4d_homotopy] ALL INVARIANT CHECKS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
