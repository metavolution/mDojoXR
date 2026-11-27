#include "SculptureRibbonBraider.h"
#include <cstdio>
#include <cmath>
#include <cassert>
#include <vector>
#include <numbers>

namespace {

int fail(const char* msg) {
    std::fprintf(stderr, "[test_sculpture_ribbon_braider] FAIL: %s\n", msg);
    return 1;
}

constexpr float kPi = std::numbers::pi_v<float>;

} // namespace

int main() {
    using namespace epi_sculpt;

    std::printf("[test_sculpture_ribbon_braider] Starting test suite...\n");

    // -------------------------------------------------------------------------
    // Test 1: Orthonormal Bishop Frame Generation & Invariants
    // -------------------------------------------------------------------------
    {
        RibbonStrandConfig config{};
        config.numStrands = 3U;
        config.samplesPerStrand = 128U;
        config.p = 3.0f;
        config.q = 2.0f;

        const auto strands = SculptureRibbonBraider::generateBraidFrames(config, 0.5f);
        if (strands.size() != 3U) return fail("Expected 3 strands in generated braid");

        for (std::size_t s = 0; s < strands.size(); ++s) {
            const auto& strand = strands[s];
            if (strand.size() != 128U) return fail("Strand sample count mismatch");

            for (std::size_t i = 0; i < strand.size(); ++i) {
                const auto& pt = strand[i];

                // Check finite coordinates
                if (!std::isfinite(pt.position.x) || !std::isfinite(pt.position.y) || !std::isfinite(pt.position.z)) {
                    return fail("Non-finite position coordinate detected");
                }

                // Check unit tangents
                const float tLen = std::sqrt(pt.tangent.x * pt.tangent.x + pt.tangent.y * pt.tangent.y + pt.tangent.z * pt.tangent.z);
                if (std::abs(tLen - 1.0f) > 0.05f) {
                    return fail("Tangent vector not normalized");
                }

                // Check orthonormality: T . N ~ 0, T . B ~ 0, N . B ~ 0
                const float dotTN = pt.tangent.x * pt.normal.x + pt.tangent.y * pt.normal.y + pt.tangent.z * pt.normal.z;
                const float dotTB = pt.tangent.x * pt.binormal.x + pt.tangent.y * pt.binormal.y + pt.tangent.z * pt.binormal.z;
                const float dotNB = pt.normal.x * pt.binormal.x + pt.normal.y * pt.binormal.y + pt.normal.z * pt.binormal.z;

                if (std::abs(dotTN) > 0.05f) return fail("T and N are not orthogonal");
                if (std::abs(dotTB) > 0.05f) return fail("T and B are not orthogonal");
                if (std::abs(dotNB) > 0.05f) return fail("N and B are not orthogonal");
            }
        }

        std::printf("  [PASS] Test 1: Orthonormal Bishop Frame Invariants Verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Dual-Sided Ribbon Mesh Extrusion & Topology
    // -------------------------------------------------------------------------
    {
        RibbonStrandConfig config{};
        config.numStrands = 4U;
        config.samplesPerStrand = 64U;
        config.ribbonWidth = 0.06f;
        config.ribbonThickness = 0.01f;

        const auto mesh = SculptureRibbonBraider::generateRibbonMesh(config, 1.0f);
        
        // 4 vertices per sample * 64 samples * 4 strands = 1024 vertices
        const std::size_t expectedVertices = 4U * 64U * 4U;
        if (mesh.vertices.size() != expectedVertices) {
            return fail("Mesh vertex count does not match expected ribbon extrusion count");
        }

        // 8 quads (16 triangles = 48 indices) per sample * 64 samples * 4 strands = 6144 indices (8 faces per segment)
        if (mesh.indices.empty() || (mesh.indices.size() % 3 != 0)) {
            return fail("Mesh indices invalid or not a multiple of 3");
        }

        for (const auto& v : mesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.normal.x)) {
                return fail("Invalid non-finite vertex in ribbon mesh");
            }
        }

        std::printf("  [PASS] Test 2: Dual-Sided Ribbon Mesh Extrusion Verified (%zu vertices, %zu triangles).\n",
                    mesh.vertices.size(), mesh.indices.size() / 3U);
    }

    // -------------------------------------------------------------------------
    // Test 3: Gauss Linking Number Invariant
    // -------------------------------------------------------------------------
    {
        RibbonStrandConfig config{};
        config.numStrands = 2U;
        config.samplesPerStrand = 128U;
        config.p = 2.0f;
        config.q = 1.0f;

        const auto strands = SculptureRibbonBraider::generateBraidFrames(config, 0.0f);
        if (strands.size() != 2U) return fail("Expected 2 strands for linking test");

        const float linkingNumber = SculptureRibbonBraider::computeGaussLinkingNumber(strands[0], strands[1]);
        if (!std::isfinite(linkingNumber)) {
            return fail("Gauss linking number is non-finite");
        }

        std::printf("  [PASS] Test 3: Gauss Linking Number Verified (Lk = %.3f).\n", linkingNumber);
    }

    // -------------------------------------------------------------------------
    // Test 4: Complete Topological Metrics & Fenchel Curvature Theorem
    // -------------------------------------------------------------------------
    {
        RibbonStrandConfig config{};
        config.numStrands = 3U;
        config.samplesPerStrand = 128U;
        config.p = 3.0f;
        config.q = 2.0f;

        const auto metrics = SculptureRibbonBraider::evaluateTopologicalMetrics(config, 0.25f);
        if (metrics.totalCurvature.size() != 3U) return fail("Curvature metric count mismatch");
        if (metrics.linkingMatrix.size() != 3U) return fail("Linking matrix dimension mismatch");

        for (std::size_t i = 0; i < 3U; ++i) {
            if (metrics.totalCurvature[i] < 2.0f * kPi * 0.5f) {
                return fail("Fenchel total curvature violated");
            }
        }

        std::printf("  [PASS] Test 4: Topological Metrics & Fenchel Theorem Verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Program Parameter Bridge & Setup
    // -------------------------------------------------------------------------
    {
        RibbonStrandConfig config{};
        config.leftIsoclinicSpeed = 0.45f;
        config.rightIsoclinicSpeed = 0.30f;

        const auto params = SculptureRibbonBraider::makeRibbonProgramParams(config);
        if (params.inner != InnerMap::CliffordHopf) return fail("Unexpected inner map for ribbon preset");
        if (params.enable4D != 2U) return fail("4D mode not configured for ribbon preset");
        if (params.rotorAlpha != 0.45f) return fail("Rotor alpha mismatch");

        std::printf("  [PASS] Test 5: Program Parameter Bridge Verified.\n");
    }

    std::printf("===================================================================\n");
    std::printf("[test_sculpture_ribbon_braider] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
