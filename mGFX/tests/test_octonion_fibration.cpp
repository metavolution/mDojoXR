#include "OctonionAlgebra.h"
#include "SculptureOctonionFibration.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>

namespace {

int fail(const char* testName, const char* message) {
    std::fprintf(stderr, "[FAIL] %s: %s\n", testName, message);
    return 1;
}

constexpr float kTolerance = 1.0e-4f;

bool approxEqual(float a, float b, float tol = kTolerance) noexcept {
    return std::abs(a - b) <= tol;
}

bool octonionApprox(const epi_sculpt::Octonion& a, const epi_sculpt::Octonion& b, float tol = kTolerance) noexcept {
    return approxEqual(a.e0, b.e0, tol) &&
           approxEqual(a.e1, b.e1, tol) &&
           approxEqual(a.e2, b.e2, tol) &&
           approxEqual(a.e3, b.e3, tol) &&
           approxEqual(a.e4, b.e4, tol) &&
           approxEqual(a.e5, b.e5, tol) &&
           approxEqual(a.e6, b.e6, tol) &&
           approxEqual(a.e7, b.e7, tol);
}

float vec3Length(const epi_sculpt::SculptureVec3& v) noexcept {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

} // namespace

int main() {
    using namespace epi_sculpt;

    std::printf("===================================================================\n");
    std::printf("[test_octonion_fibration] Starting verification...\n");
    std::printf("===================================================================\n");

    // Canonical standard basis for 8D octonions
    const Octonion e0(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); // Real unit 1
    const Octonion e1(0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); // i1
    const Octonion e2(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); // i2
    const Octonion e3(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f); // i3
    const Octonion e4(0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f); // i4
    const Octonion e5(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f); // i5
    const Octonion e6(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f); // i6
    const Octonion e7(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f); // i7

    const std::vector<Octonion> imagUnits = {e1, e2, e3, e4, e5, e6, e7};

    // -------------------------------------------------------------------------
    // Test 1: Cayley-Dickson 8D Algebra Invariants & Fano Anti-Commutativity
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] 8D Cayley-Dickson Multiplication & Anti-Commutativity...\n");

        // 1. Identity element: e0 * X == X * e0 == X
        const Octonion x(1.2f, -0.4f, 0.8f, 2.1f, -1.5f, 0.3f, -0.7f, 1.9f);
        if (!octonionApprox(e0 * x, x) || !octonionApprox(x * e0, x)) {
            return fail("Test 1", "e0 is not an algebraic two-sided identity");
        }

        // 2. Imaginary unit squares: e_k^2 == -e0
        const Octonion minusE0 = e0 * (-1.0f);
        for (std::size_t k = 0; k < imagUnits.size(); ++k) {
            const Octonion sq = imagUnits[k].square();
            const Octonion prod = imagUnits[k] * imagUnits[k];
            if (!octonionApprox(sq, minusE0) || !octonionApprox(prod, minusE0)) {
                return fail("Test 1", "Imaginary unit square != -1");
            }
        }

        // 3. Anti-commutativity of distinct imaginary units: e_j * e_k == -(e_k * e_j)
        for (std::size_t j = 0; j < imagUnits.size(); ++j) {
            for (std::size_t k = j + 1; k < imagUnits.size(); ++k) {
                const Octonion jk = imagUnits[j] * imagUnits[k];
                const Octonion kj = imagUnits[k] * imagUnits[j];
                const Octonion sum = jk + kj;
                if (!approxEqual(sum.normSq(), 0.0f, 1.0e-5f)) {
                    return fail("Test 1", "Imaginary units do not anti-commute");
                }
            }
        }

        // 4. Primary quaternion Fano lines: e1 * e2 == e3
        if (!octonionApprox(e1 * e2, e3)) {
            return fail("Test 1", "Fano product e1 * e2 != e3");
        }

        std::printf("  [PASS] Cayley-Dickson multiplication, identity, and anti-commutativity verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Non-Associative Associator [X, Y, Z] & Non-Vanishing Triads
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Non-Associative Associator & Non-Vanishing Fano Triads...\n");

        // 1. Quaternionic subalgebra is associative: [e1, e2, e3] == 0
        const Octonion assocQuat = Octonion::associator(e1, e2, e3);
        if (!approxEqual(assocQuat.normSq(), 0.0f, 1.0e-5f)) {
            return fail("Test 2", "Quaternionic subalgebra associator [e1, e2, e3] is non-zero");
        }

        // 2. Alternativity: [X, X, Y] == 0 and [X, Y, Y] == 0 for any octonions
        const Octonion testA(0.5f, 1.2f, -0.3f, 0.4f, -0.8f, 0.1f, 0.9f, -0.6f);
        const Octonion testB(-0.2f, 0.7f, 1.1f, -0.5f, 0.3f, -1.4f, 0.2f, 0.8f);
        const Octonion altLeft = Octonion::associator(testA, testA, testB);
        const Octonion altRight = Octonion::associator(testA, testB, testB);
        if (!approxEqual(altLeft.norm(), 0.0f, 1.0e-4f) || !approxEqual(altRight.norm(), 0.0f, 1.0e-4f)) {
            return fail("Test 2", "Octonion alternativity failed");
        }

        // 3. Genuine non-associative triad across Cayley-Dickson split:
        // [e1, e2, e4] = (e1 * e2) * e4 - e1 * (e2 * e4)
        // e1 * e2 = e3 => (e1 * e2) * e4 = e3 * e4 = -e7
        // e2 * e4 = -e6 => e1 * (e2 * e4) = e1 * (-e6) = e7
        // [e1, e2, e4] = -e7 - e7 = -2 * e7 != 0!
        const Octonion assocCD = Octonion::associator(e1, e2, e4);
        const float assocNorm = assocCD.norm();
        if (!approxEqual(assocNorm, 2.0f, 1.0e-3f)) {
            std::fprintf(stderr, "Got associator norm: %.5f (expected 2.0)\n", assocNorm);
            return fail("Test 2", "Non-associative triad [e1, e2, e4] did not evaluate to norm 2.0");
        }

        // 4. SculptureOctonionFibration curvature helper
        const float curvature = SculptureOctonionFibration::computeAssociatorCurvature(e1, e2, e4);
        if (!approxEqual(curvature, 2.0f, 1.0e-3f)) {
            return fail("Test 2", "computeAssociatorCurvature returned mismatching norm");
        }

        std::printf("  [PASS] Non-associative triad [e1, e2, e4] = -2*e7 verified (curvature = %.2f).\n", curvature);
    }

    // -------------------------------------------------------------------------
    // Test 3: Norm Multiplicativity (Composition Algebra / Hurwitz Theorem)
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Hurwitz Norm Multiplicativity ||X * Y|| == ||X|| * ||Y||...\n");

        // Ensemble of diverse octonion test pairs
        const std::vector<std::pair<Octonion, Octonion>> testPairs = {
            { Octonion(1, 2, 3, 4, 5, 6, 7, 8), Octonion(8, 7, 6, 5, 4, 3, 2, 1) },
            { Octonion(0.3f, -0.8f, 1.4f, -0.2f, 0.9f, -1.1f, 0.4f, 0.6f), Octonion(-1.2f, 0.5f, -0.3f, 1.8f, -0.4f, 0.2f, -0.9f, 0.1f) },
            { Octonion(0, 1, 0, 0, 1, 0, 0, 0), Octonion(0, 0, 1, 0, 0, 1, 0, 0) },
            { Octonion(2.5f, 0, -1.5f, 0, 0.5f, 0, -0.5f, 0), Octonion(0, 3.2f, 0, -2.1f, 0, 1.1f, 0, -0.4f) }
        };

        for (const auto& [x, y] : testPairs) {
            const Octonion prod = x * y;
            const float prodNorm = prod.norm();
            const float expectedNorm = x.norm() * y.norm();
            if (!approxEqual(prodNorm, expectedNorm, 1.0e-3f)) {
                std::fprintf(stderr, "prodNorm: %.5f, expectedNorm: %.5f\n", prodNorm, expectedNorm);
                return fail("Test 3", "Hurwitz norm multiplicativity violated for octonion pair");
            }
        }

        std::printf("  [PASS] Norm multiplicativity strictly preserved across all test pairs.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Exceptional G2 Automorphism Invariance
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Exceptional G2 Automorphism Invariance g(X * Y) == g(X) * g(Y)...\n");

        const Octonion x(0.6f, 0.3f, -0.7f, 0.2f, -0.5f, 0.8f, -0.1f, 0.4f);
        const Octonion y(-0.4f, 0.5f, 0.2f, -0.8f, 0.1f, -0.6f, 0.7f, -0.3f);

        // Verify across multiple G2 rotation angles theta
        constexpr std::size_t kThetaSteps = 16;
        for (std::size_t i = 0; i < kThetaSteps; ++i) {
            const float theta = static_cast<float>(i) * (6.2831853f / static_cast<float>(kThetaSteps));
            const Octonion gXY = Octonion::rotateG2(x * y, theta);
            const Octonion gX_gY = Octonion::rotateG2(x, theta) * Octonion::rotateG2(y, theta);

            if (!octonionApprox(gXY, gX_gY, 1.0e-3f)) {
                return fail("Test 4", "G2 rotation does not preserve octonion multiplication algebra");
            }
        }

        std::printf("  [PASS] G2 exceptional Lie automorphism preserves product across full rotation circle.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: S^7 -> S^4 -> R^3 Hopf-Like Submersion & Fiber Trajectory
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 5] S^7 -> S^4 -> R^3 Submersion & Fiber Point Evaluation...\n");

        // 1. Projection of canonical unit octonions
        const SculptureVec3 p0 = SculptureOctonionFibration::projectOctonionHopf(e0, 2.0f);
        if (!std::isfinite(p0.x) || !std::isfinite(p0.y) || !std::isfinite(p0.z)) {
            return fail("Test 5", "projectOctonionHopf produced non-finite coordinates for e0");
        }

        // 2. Evaluate specific fiber points along S^7
        const Octonion base(0.5f, 0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f);
        for (int step = 0; step < 8; ++step) {
            const float phi = static_cast<float>(step) * (3.14159265f / 4.0f);
            const OctonionFiberPoint pt = SculptureOctonionFibration::evaluateFiberPoint(base, phi, 0.3f, 0.4f, 2.2f);

            if (!std::isfinite(pt.position.x) || !std::isfinite(pt.position.y) || !std::isfinite(pt.position.z)) {
                return fail("Test 5", "evaluateFiberPoint produced non-finite position");
            }
            if (!std::isfinite(pt.tangent.x) || !std::isfinite(pt.tangent.y) || !std::isfinite(pt.tangent.z)) {
                return fail("Test 5", "evaluateFiberPoint produced non-finite tangent");
            }
            if (vec3Length(pt.tangent) < 1.0e-4f) {
                return fail("Test 5", "evaluateFiberPoint produced degenerate tangent vector");
            }
            if (!std::isfinite(pt.associatorCurvature) || pt.associatorCurvature < 0.0f) {
                return fail("Test 5", "evaluateFiberPoint produced invalid associator curvature");
            }
        }

        std::printf("  [PASS] Submersion coordinates, tangent vectors, and curvature validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: Foliation Streamline Loops & Watertight Tube Mesh Generation
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 6] Foliation Streamlines & Watertight Tube Mesh Generation...\n");

        OctonionFibrationConfig config{};
        config.numHyperShells = 2U;
        config.fibersPerShell = 6U;
        config.pointsPerFiber = 32U;
        config.g2RotationRate = 0.3f;
        config.associatorGain = 0.5f;
        config.projectionScale = 2.0f;
        config.tubeRadius = 0.02f;
        config.radialSegments = 6U;
        config.closeLoops = true;

        // 1. Generate streamlines
        const auto streamlines = SculptureOctonionFibration::generateFoliationStreamlines(config, 1.0f);
        if (streamlines.size() != config.numHyperShells * config.fibersPerShell) {
            return fail("Test 6", "Streamline count does not match numHyperShells * fibersPerShell");
        }

        const std::size_t expectedPts = config.pointsPerFiber + (config.closeLoops ? 1U : 0U);
        for (const auto& line : streamlines) {
            if (line.size() != expectedPts) {
                return fail("Test 6", "Streamline point resolution mismatch");
            }
            for (const auto& p : line) {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                    return fail("Test 6", "Streamline point contains non-finite coordinate");
                }
            }
        }

        // 2. Generate tube mesh
        const IsosurfaceMesh mesh = SculptureOctonionFibration::generateFoliationMesh(config, 1.0f);
        if (mesh.vertices.empty() || mesh.indices.empty()) {
            return fail("Test 6", "generateFoliationMesh produced empty geometry");
        }
        for (const auto& v : mesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Test 6", "Mesh vertex position contains non-finite coordinate");
            }
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z)) {
                return fail("Test 6", "Mesh vertex normal contains non-finite coordinate");
            }
        }
        for (const auto idx : mesh.indices) {
            if (idx >= mesh.vertices.size()) {
                return fail("Test 6", "Mesh index exceeds vertex array size");
            }
        }

        std::printf("  [PASS] Streamlines (%zu loops) and tube mesh (%zu vertices, %zu triangles) generated correctly.\n",
                    streamlines.size(), mesh.vertices.size(), mesh.triangleCount());
    }

    std::printf("\n===================================================================\n");
    std::printf("[test_octonion_fibration] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
