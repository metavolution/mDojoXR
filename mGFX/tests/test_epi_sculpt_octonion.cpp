#include "OctonionAlgebra.h"
#include "SculptureProgram.h"

#include <cmath>
#include <cstdio>
#include <numbers>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptOctonion] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using epi_sculpt::Octonion;

    // -------------------------------------------------------------------------
    // Test 1: Basis Elements & Fano Plane Multiplication Rules
    // -------------------------------------------------------------------------
    {
        const Octonion one(1, 0, 0, 0, 0, 0, 0, 0);
        const Octonion e1(0, 1, 0, 0, 0, 0, 0, 0);
        const Octonion e2(0, 0, 1, 0, 0, 0, 0, 0);
        const Octonion e3(0, 0, 0, 1, 0, 0, 0, 0);
        const Octonion e4(0, 0, 0, 0, 1, 0, 0, 0);
        const Octonion e5(0, 0, 0, 0, 0, 1, 0, 0);
        const Octonion e6(0, 0, 0, 0, 0, 0, 1, 0);
        const Octonion e7(0, 0, 0, 0, 0, 0, 0, 1);

        // Identity
        if ((one * e1).e1 != 1.0f || (e4 * one).e4 != 1.0f) {
            return fail("e0=1 is not multiplicative identity");
        }

        // e_i^2 = -1
        if ((e1 * e1).e0 != -1.0f || (e4 * e4).e0 != -1.0f || (e7 * e7).e0 != -1.0f) {
            return fail("Imaginary unit basis squares do not equal -1");
        }

        // Fano Triple (1, 2, 3): e1 * e2 = e3, e2 * e1 = -e3
        Octonion e12 = e1 * e2;
        Octonion e21 = e2 * e1;
        if (e12.e3 != 1.0f || e21.e3 != -1.0f) {
            return fail("Fano triple (1, 2, 3) orientation error");
        }

        // Fano Triple (1, 4, 5): e1 * e4 = e5, e4 * e1 = -e5
        Octonion e14 = e1 * e4;
        Octonion e41 = e4 * e1;
        if (e14.e5 != 1.0f || e41.e5 != -1.0f) {
            return fail("Fano triple (1, 4, 5) orientation error");
        }

        // Non-Associativity: (e1 * e2) * e4 != e1 * (e2 * e4)
        // (e1 * e2) * e4 = e3 * e4 = e7
        // e1 * (e2 * e4) = e1 * e6 = -e7
        Octonion leftAssoc = (e1 * e2) * e4;
        Octonion rightAssoc = e1 * (e2 * e4);
        Octonion assoc = Octonion::associator(e1, e2, e4);

        if (leftAssoc.e7 != 1.0f || rightAssoc.e7 != -1.0f) {
            return fail("Non-associative basis products mismatch theoretical values");
        }
        if (assoc.e7 != 2.0f) {
            return fail("Associator [e1, e2, e4] must equal 2 * e7");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Hurwitz Norm Multiplicativity (|X * Y| = |X| * |Y|)
    // -------------------------------------------------------------------------
    {
        Octonion x(1.2f, -0.4f, 0.8f, -0.1f, 0.5f, 0.9f, -0.3f, 0.2f);
        Octonion y(0.7f, 1.1f, -0.6f, 0.4f, -0.8f, 0.2f, 0.5f, -0.9f);

        Octonion prod = x * y;
        float normProd = prod.norm();
        float expectedNorm = x.norm() * y.norm();

        if (std::abs(normProd - expectedNorm) > 1e-4f) {
            return fail("Normed division algebra property |x*y| = |x|*|y| violated");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: G2 Automorphism Invariance (g(x*y) = g(x)*g(y))
    // -------------------------------------------------------------------------
    {
        Octonion x(0.5f, 1.0f, -0.5f, 0.2f, 0.4f, -0.1f, 0.8f, -0.3f);
        Octonion y(-0.2f, 0.8f, 0.3f, -0.6f, 0.5f, 0.7f, -0.4f, 0.1f);
        const float theta = 0.618f;

        Octonion gXY = Octonion::rotateG2(x * y, theta);
        Octonion gX = Octonion::rotateG2(x, theta);
        Octonion gY = Octonion::rotateG2(y, theta);
        Octonion gXgY = gX * gY;

        Octonion diff = gXY - gXgY;
        if (diff.norm() > 1e-4f) {
            return fail("G2 automorphism failed to preserve octonionic multiplication");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: SculptureProgram Reference Oracle with Octonionic Modes
    // -------------------------------------------------------------------------
    {
        // OctonionFeedback
        epi_sculpt::SculptureProgramParams paramsA{};
        paramsA.inner = epi_sculpt::InnerMap::OctonionFeedback;
        epi_sculpt::SculptureProgram programA(paramsA);
        auto snapA = programA.evaluate(0.5f, 0.0f, nullptr);

        std::size_t activeA = 0;
        for (const auto& s : snapA.samples) {
            if (s.radius > 0.0f) {
                if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                    return fail("OctonionFeedback produced non-finite coordinates");
                }
                activeA++;
            }
        }
        if (activeA == 0) {
            return fail("OctonionFeedback produced zero active samples");
        }

        // OctonionCayley
        epi_sculpt::SculptureProgramParams paramsB{};
        paramsB.inner = epi_sculpt::InnerMap::OctonionCayley;
        epi_sculpt::SculptureProgram programB(paramsB);
        auto snapB = programB.evaluate(0.5f, 0.0f, nullptr);

        std::size_t activeB = 0;
        for (const auto& s : snapB.samples) {
            if (s.radius > 0.0f) {
                if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                    return fail("OctonionCayley produced non-finite coordinates");
                }
                activeB++;
            }
        }
        if (activeB == 0) {
            return fail("OctonionCayley produced zero active samples");
        }
    }

    std::printf("[EpiSculptOctonion] All Octonionic G2 Fano tests PASSED successfully.\n");
    return 0;
}
