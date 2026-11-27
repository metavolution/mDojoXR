#include "SculptureKnotHomotopy.h"
#include "SculptureProgram.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[KnotHomotopy] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: 4D Clifford Torus S^3 Embedding & Invariants
    // -------------------------------------------------------------------------
    {
        for (float t = 0.0f; t < 6.28318f; t += 0.2f) {
            Quaternion q = SculptureKnotHomotopy::evaluateKnot4D(t, 3.0f, 2.0f, 0.5f);
            float nsq = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
            if (std::abs(nsq - 1.0f) > 1e-4f) {
                return fail("4D Clifford knot does not reside on unit 3-sphere S^3");
            }
        }

        // Test periodic closure: q(0) == q(2*pi)
        Quaternion q0 = SculptureKnotHomotopy::evaluateKnot4D(0.0f, 3.0f, 2.0f, 0.0f);
        Quaternion q2Pi = SculptureKnotHomotopy::evaluateKnot4D(6.2831853f, 3.0f, 2.0f, 0.0f);
        if (std::abs(q0.w - q2Pi.w) > 1e-3f || std::abs(q0.x - q2Pi.x) > 1e-3f) {
            return fail("Knot periodic closure violated at t=2*pi");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Conformal Stereographic Inversion Roundtrip (S^3 <-> R^3)
    // -------------------------------------------------------------------------
    {
        const SculptureVec3 pTest{1.2f, -0.8f, 0.5f};
        const float scale = 2.5f;

        Quaternion qProj = SculptureKnotHomotopy::inverseStereographicProject(pTest, scale);
        SculptureVec3 pRestored = SculptureKnotHomotopy::stereographicProject(qProj, scale);

        if (std::abs(pTest.x - pRestored.x) > 1e-4f ||
            std::abs(pTest.y - pRestored.y) > 1e-4f ||
            std::abs(pTest.z - pRestored.z) > 1e-4f) {
            return fail("Stereographic inverse roundtrip mismatch");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Frenet-Serret Orthonormal Frame & Differential Invariants
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig config{};
        config.p = 3.0f; // Trefoil knot
        config.q = 2.0f;
        config.sampleCount = 128U;

        const auto trajectory = SculptureKnotHomotopy::generateTrajectory(config, 0.0f);
        if (trajectory.size() != 128U) {
            return fail("Trajectory size mismatch");
        }

        for (const auto& f : trajectory) {
            // Unit vector lengths
            float lenT = std::sqrt(f.tangent.x * f.tangent.x + f.tangent.y * f.tangent.y + f.tangent.z * f.tangent.z);
            float lenN = std::sqrt(f.normal.x * f.normal.x + f.normal.y * f.normal.y + f.normal.z * f.normal.z);
            float lenB = std::sqrt(f.binormal.x * f.binormal.x + f.binormal.y * f.binormal.y + f.binormal.z * f.binormal.z);

            if (std::abs(lenT - 1.0f) > 1e-3f || std::abs(lenN - 1.0f) > 1e-3f || std::abs(lenB - 1.0f) > 1e-3f) {
                return fail("Frenet frame vectors not normalized");
            }

            // Orthogonality
            float dotTN = f.tangent.x * f.normal.x + f.tangent.y * f.normal.y + f.tangent.z * f.normal.z;
            float dotTB = f.tangent.x * f.binormal.x + f.tangent.y * f.binormal.y + f.tangent.z * f.binormal.z;
            float dotNB = f.normal.x * f.binormal.x + f.normal.y * f.binormal.y + f.normal.z * f.binormal.z;

            if (std::abs(dotTN) > 1e-3f || std::abs(dotTB) > 1e-3f || std::abs(dotNB) > 1e-3f) {
                return fail("Frenet frame vectors not mutually orthogonal");
            }

            // Right-handed orientation: T x N = B
            SculptureVec3 crossTN{
                f.tangent.y * f.normal.z - f.tangent.z * f.normal.y,
                f.tangent.z * f.normal.x - f.tangent.x * f.normal.z,
                f.tangent.x * f.normal.y - f.tangent.y * f.normal.x
            };
            float dotCrossB = crossTN.x * f.binormal.x + crossTN.y * f.binormal.y + crossTN.z * f.binormal.z;
            if (std::abs(dotCrossB - 1.0f) > 1e-3f) {
                return fail("Frenet frame is not right-handed orthonormal");
            }

            // Curvature bounds
            if (f.curvature < 0.0f || !std::isfinite(f.curvature)) {
                return fail("Curvature must be non-negative and finite");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Gauss Linking Number Invariant on Dual Braided (1,1) Clifford Fibers
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig configA{};
        configA.p = 1.0f;
        configA.q = 1.0f;
        configA.phaseOffset = 0.0f;
        configA.sampleCount = 128U;

        KnotHomotopyConfig configB{};
        configB.p = 1.0f;
        configB.q = 1.0f;
        configB.phaseOffset = 3.14159265358979323846f; // Antipodal Clifford fiber
        configB.sampleCount = 128U;

        const auto curveA = SculptureKnotHomotopy::generateTrajectory(configA, 0.0f);
        const auto curveB = SculptureKnotHomotopy::generateTrajectory(configB, 0.0f);

        float lk = SculptureKnotHomotopy::computeGaussLinkingNumber(curveA, curveB);

        // Dual intertwined Clifford fibers have exact unit topological linking number |Lk| = 1.0
        if (std::abs(std::abs(lk) - 1.0f) > 0.08f) {
            std::fprintf(stderr, "Calculated Lk = %f\n", lk);
            return fail("Gauss linking number between linked Clifford fibers != 1.0");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Watertight Tubular Mesh & Snapshot Generation
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig config{};
        config.p = 3.0f;
        config.q = 2.0f;
        config.sampleCount = 64U;
        config.radialSegments = 12U;
        config.tubeRadius = 0.05f;

        // Snapshot generation
        SculptureSnapshot snapshot = SculptureKnotHomotopy::generateSnapshot(config, 0.0f, 0.5f);
        std::size_t activeCount = 0;
        for (std::size_t i = 0; i < 64U; ++i) {
            const auto& s = snapshot.samples[i];
            if (s.radius > 0.0f) {
                if (!std::isfinite(s.r) || !std::isfinite(s.g) || !std::isfinite(s.b)) {
                    return fail("Invalid sample color");
                }
                activeCount++;
            }
        }
        if (activeCount != 64U) {
            return fail("Active sample count mismatch");
        }

        // Tube mesh generation
        IsosurfaceMesh mesh = SculptureKnotHomotopy::generateTubeMesh(config, 0.0f);
        std::size_t expectedVertices = 64U * 12U;
        std::size_t expectedIndices = 64U * 12U * 6U;

        if (mesh.vertices.size() != expectedVertices) {
            return fail("Tubular mesh vertex count mismatch");
        }
        if (mesh.indices.size() != expectedIndices) {
            return fail("Tubular mesh triangle index count mismatch");
        }
    }

    // -------------------------------------------------------------------------
    // Test 6: 4D Geodesic Flow Field Advection & S^3 Unit Sphere Invariants
    // -------------------------------------------------------------------------
    {
        const std::array<Manifold4DType, 5> testManifolds = {
            Manifold4DType::CliffordTorus,
            Manifold4DType::HopfFibrationS3,
            Manifold4DType::SeifertHyperbolicSoliton,
            Manifold4DType::LieE8CoxeterProjection,
            Manifold4DType::CalabiYauQuinticThreefold
        };

        for (auto manifold : testManifolds) {
            for (float t = 0.0f; t < 6.28318f; t += 0.5f) {
                Quaternion qBase = SculptureKnotHomotopy::evaluateKnot4D(t, 3.0f, 2.0f, 0.0f);
                Quaternion qAdv = SculptureKnotHomotopy::advectKnotPoint4D(qBase, manifold, 1.0f, 0.25f);

                float nsq = qAdv.w * qAdv.w + qAdv.x * qAdv.x + qAdv.y * qAdv.y + qAdv.z * qAdv.z;
                if (std::abs(nsq - 1.0f) > 1e-4f) {
                    return fail("Advected 4D knot point violates unit S^3 constraint");
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 7: Advected Frenet-Serret Orthonormality & Finite 3D Projections
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig flowConfig{};
        flowConfig.p = 3.0f;
        flowConfig.q = 2.0f;
        flowConfig.sampleCount = 64U;
        flowConfig.radialSegments = 12U;
        flowConfig.foliationManifold = Manifold4DType::SeifertHyperbolicSoliton;
        flowConfig.geodesicFlowSpeed = 0.15f;

        const auto trajectory = SculptureKnotHomotopy::generateTrajectory(flowConfig, 1.25f);
        if (trajectory.size() != 64U) {
            return fail("Advected trajectory size mismatch");
        }

        for (const auto& f : trajectory) {
            if (!std::isfinite(f.position.x) || !std::isfinite(f.position.y) || !std::isfinite(f.position.z)) {
                return fail("Non-finite position in advected trajectory");
            }

            float lenT = std::sqrt(f.tangent.x * f.tangent.x + f.tangent.y * f.tangent.y + f.tangent.z * f.tangent.z);
            float lenN = std::sqrt(f.normal.x * f.normal.x + f.normal.y * f.normal.y + f.normal.z * f.normal.z);
            float lenB = std::sqrt(f.binormal.x * f.binormal.x + f.binormal.y * f.binormal.y + f.binormal.z * f.binormal.z);

            if (std::abs(lenT - 1.0f) > 1e-3f || std::abs(lenN - 1.0f) > 1e-3f || std::abs(lenB - 1.0f) > 1e-3f) {
                return fail("Advected Frenet frame vectors not normalized");
            }

            float dotTN = f.tangent.x * f.normal.x + f.tangent.y * f.normal.y + f.tangent.z * f.normal.z;
            float dotTB = f.tangent.x * f.binormal.x + f.tangent.y * f.binormal.y + f.tangent.z * f.binormal.z;
            float dotNB = f.normal.x * f.binormal.x + f.normal.y * f.binormal.y + f.normal.z * f.binormal.z;

            if (std::abs(dotTN) > 1e-3f || std::abs(dotTB) > 1e-3f || std::abs(dotNB) > 1e-3f) {
                return fail("Advected Frenet frame vectors not mutually orthogonal");
            }
        }

        // Test tubular mesh under active geodesic flow advection
        IsosurfaceMesh mesh = SculptureKnotHomotopy::generateTubeMesh(flowConfig, 1.25f);
        if (mesh.vertices.size() != 64U * 12U || mesh.indices.size() != 64U * 12U * 6U) {
            return fail("Advected tubular mesh dimensions mismatch");
        }
    }

    // -------------------------------------------------------------------------
    // Test 8: Topological Invariants & Fenchel's Theorem (K_tot >= 2*pi)
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig config{};
        config.p = 3.0f; // Trefoil knot
        config.q = 2.0f;
        config.sampleCount = 128U;

        const auto trajectory = SculptureKnotHomotopy::generateTrajectory(config, 0.0f);
        const auto invariants = SculptureKnotHomotopy::computeTopologicalInvariants(trajectory);

        if (!invariants.isFenchelSatisfied) {
            std::fprintf(stderr, "Total Curvature = %f (expected >= %f)\n",
                         invariants.totalCurvature, 6.2831853f);
            return fail("Fenchel's theorem violated (K_tot < 2*pi)");
        }
        if (invariants.totalArcLength <= 0.0f || !std::isfinite(invariants.totalArcLength)) {
            return fail("Invalid total arc length");
        }
        if (invariants.maxCurvature <= 0.0f || !std::isfinite(invariants.maxCurvature)) {
            return fail("Invalid max curvature");
        }
    }

    // -------------------------------------------------------------------------
    // Test 9: Multi-Strand Braiding (3-Strand & 5-Strand)
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig baseConfig{};
        baseConfig.p = 2.0f;
        baseConfig.q = 3.0f;
        baseConfig.sampleCount = 64U;

        const auto braid3 = SculptureKnotHomotopy::generateMultiStrandBraid(baseConfig, 3U, 0.5f, 0.2f);
        if (braid3.size() != 3U) {
            return fail("3-strand braid strand count mismatch");
        }
        for (const auto& strand : braid3) {
            if (strand.size() != 64U) {
                return fail("Strand trajectory sample count mismatch");
            }
        }

        // Verify strands are spatially separated by phase
        float dist01 = std::sqrt(
            std::pow(braid3[0][0].position.x - braid3[1][0].position.x, 2.0f) +
            std::pow(braid3[0][0].position.y - braid3[1][0].position.y, 2.0f) +
            std::pow(braid3[0][0].position.z - braid3[1][0].position.z, 2.0f));
        if (dist01 < 0.05f) {
            return fail("Braided strands collapsed onto each other");
        }
    }

    // -------------------------------------------------------------------------
    // Test 10: Multi-Strand Snapshot Generation
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig baseConfig{};
        baseConfig.p = 3.0f;
        baseConfig.q = 2.0f;
        baseConfig.sampleCount = 128U;
        baseConfig.tubeRadius = 0.05f;

        SculptureSnapshot snapshot = SculptureKnotHomotopy::generateMultiStrandSnapshot(
            baseConfig, 4U, 1.0f, 0.5f, 0.1f);

        std::size_t activeCount = 0;
        for (std::size_t i = 0; i < kSampleCount; ++i) {
            const auto& s = snapshot.samples[i];
            if (s.radius > 0.0f) {
                if (!std::isfinite(s.r) || !std::isfinite(s.g) || !std::isfinite(s.b)) {
                    return fail("Non-finite multi-strand sample color");
                }
                activeCount++;
            }
        }
        if (activeCount == 0) {
            return fail("Multi-strand snapshot produced 0 active samples");
        }
    }

    // -------------------------------------------------------------------------
    // Test 11: 3D Ribbon / Strip Mesh Generation
    // -------------------------------------------------------------------------
    {
        KnotHomotopyConfig config{};
        config.p = 3.0f;
        config.q = 2.0f;
        config.sampleCount = 64U;

        IsosurfaceMesh ribbon = SculptureKnotHomotopy::generateRibbonMesh(config, 0.10f, 2.0f, 0.5f);
        if (ribbon.vertices.size() != 64U * 2U) {
            return fail("Ribbon mesh vertex count mismatch (expected 64*2)");
        }
        if (ribbon.indices.size() != 64U * 6U) {
            return fail("Ribbon mesh triangle index count mismatch (expected 64*6)");
        }

        for (const auto& v : ribbon.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Non-finite vertex in ribbon mesh");
            }
            float normLen = std::sqrt(v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z);
            if (std::abs(normLen - 1.0f) > 1e-3f) {
                return fail("Ribbon surface normal not normalized");
            }
        }
    }

    std::printf("[KnotHomotopy] All Clifford (p,q) Torus Knot Homotopy tests PASSED successfully.\n");
    return 0;
}
