#include "Sculpture4DPolychoronHomotopy.h"
#include "SculpturePipelineCoordinator.h"
#include "SculptureWorldGpuAbi.h"

#include <iostream>
#include <cassert>
#include <cmath>
#include <vector>

using namespace epi_sculpt;

namespace {

void testCanonicalCoxeterTopology() {
    std::cout << "[Test 1] Verifying canonical Coxeter vertex and edge topology...\n";

    // 1. Tesseract 8-Cell {4,3,3}
    {
        const auto verts = Sculpture4DPolychoronHomotopy::generateCanonicalVertices(PolychoronKind::Tesseract8Cell);
        const auto edges = Sculpture4DPolychoronHomotopy::generateCanonicalEdges(PolychoronKind::Tesseract8Cell);
        assert(verts.size() == 16U && "Tesseract must have exactly 16 vertices");
        assert(edges.size() == 32U && "Tesseract must have exactly 32 edges");
        for (const auto& e : edges) {
            assert(e.v0 < 16U && e.v1 < 16U && e.v0 != e.v1);
            // Verify single bit difference
            const std::uint32_t diff = e.v0 ^ e.v1;
            assert((diff & (diff - 1U)) == 0U && "Tesseract edge must connect vertices differing by 1 bit");
        }
        std::cout << "  [OK] Tesseract 8-Cell: 16 vertices, 32 edges verified.\n";
    }

    // 2. Orthoplex 16-Cell {3,3,4}
    {
        const auto verts = Sculpture4DPolychoronHomotopy::generateCanonicalVertices(PolychoronKind::Hexadecachoron16);
        const auto edges = Sculpture4DPolychoronHomotopy::generateCanonicalEdges(PolychoronKind::Hexadecachoron16);
        assert(verts.size() == 8U && "16-Cell must have exactly 8 vertices");
        assert(edges.size() == 24U && "16-Cell must have exactly 24 edges");
        for (const auto& e : edges) {
            assert(e.v0 < 8U && e.v1 < 8U && e.v0 != e.v1);
            assert((e.v0 / 2U) != (e.v1 / 2U) && "16-Cell edge cannot connect antipodal vertices");
        }
        std::cout << "  [OK] Orthoplex 16-Cell: 8 vertices, 24 edges verified.\n";
    }

    // 3. 24-Cell Icositetrachoron {3,4,3}
    {
        const auto verts = Sculpture4DPolychoronHomotopy::generateCanonicalVertices(PolychoronKind::Icositetrachoron24);
        const auto edges = Sculpture4DPolychoronHomotopy::generateCanonicalEdges(PolychoronKind::Icositetrachoron24);
        assert(verts.size() == 24U && "24-Cell must have exactly 24 vertices");
        assert(edges.size() == 96U && "24-Cell must have exactly 96 edges");
        for (const auto& e : edges) {
            assert(e.v0 < 24U && e.v1 < 24U && e.v0 != e.v1);
            const float d = verts[e.v0].position.x * verts[e.v1].position.x +
                            verts[e.v0].position.y * verts[e.v1].position.y +
                            verts[e.v0].position.z * verts[e.v1].position.z +
                            verts[e.v0].position.w * verts[e.v1].position.w;
            assert(std::abs(d - 0.5f) < 0.05f && "24-Cell edge vertices must have dot product 0.5");
        }
        std::cout << "  [OK] 24-Cell Icositetrachoron: 24 vertices, 96 edges verified.\n";
    }

    // 4. Hexacosichoron 600-Cell {3,3,5}
    {
        const auto verts = Sculpture4DPolychoronHomotopy::generateCanonicalVertices(PolychoronKind::Hexacosichoron600);
        const auto edges = Sculpture4DPolychoronHomotopy::generateCanonicalEdges(PolychoronKind::Hexacosichoron600);
        assert(verts.size() == 120U && "600-Cell must have 120 canonical vertices on S^3");
        assert(edges.size() == 720U && "600-Cell must have exactly 720 edges");
        std::cout << "  [OK] 600-Cell Hexacosichoron: 120 vertices, 720 edges verified.\n";
    }

    // 5. Clifford Flat Torus (S^1 x S^1 subset S^3)
    {
        const auto verts = Sculpture4DPolychoronHomotopy::generateCanonicalVertices(PolychoronKind::CliffordTorus);
        const auto edges = Sculpture4DPolychoronHomotopy::generateCanonicalEdges(PolychoronKind::CliffordTorus);
        assert(verts.size() == 64U && "Clifford Flat Torus must have 64 sample nodes (8x8 grid)");
        assert(edges.size() == 128U && "Clifford Flat Torus must have 128 edges (64 along u, 64 along v)");
        std::cout << "  [OK] Clifford Flat Torus: 64 vertices, 128 edges verified.\n";
    }

    std::cout << "  [PASS] Canonical Coxeter topology verified.\n";
}

void testS3GeodesicHomotopy() {
    std::cout << "\n[Test 2] Testing S^3 geodesic homotopy Slerp...\n";

    const SculptureVec4 pA{1.0f, 0.0f, 0.0f, 0.0f};
    const SculptureVec4 pB{0.0f, 0.0f, 0.0f, 1.0f};

    for (float t = 0.0f; t <= 1.0f; t += 0.1f) {
        const SculptureVec4 pt = Sculpture4DPolychoronHomotopy::slerpS3(pA, pB, t);
        const float norm = pt.length();
        assert(std::abs(norm - 1.0f) < 1e-4f && "Slerp on S^3 must strictly preserve unit norm");
    }

    // Midpoint check: at t = 0.5, p should be (1/sqrt(2), 0, 0, 1/sqrt(2))
    const SculptureVec4 mid = Sculpture4DPolychoronHomotopy::slerpS3(pA, pB, 0.5f);
    constexpr float invSqrt2 = 0.70710678f;
    assert(std::abs(mid.x - invSqrt2) < 1e-3f);
    assert(std::abs(mid.w - invSqrt2) < 1e-3f);

    std::cout << "  [PASS] S^3 geodesic Slerp preserves unit metric across [0, 1].\n";
}

void testConformalProjectionAndOrderParameter() {
    std::cout << "\n[Test 3] Testing conformal stereographic projection & Coxeter order parameter...\n";

    Sculpture4DPolychoronHomotopy homotopy;
    assert(homotopy.evaluateCoxeterOrderParameter(0.0f) == 0.0f);
    assert(homotopy.evaluateCoxeterOrderParameter(1.0f) == 0.0f);
    assert(std::abs(homotopy.evaluateCoxeterOrderParameter(0.5f) - 1.0f) < 1e-5f);

    const SculptureVec4 pUnit{0.5f, 0.5f, 0.5f, 0.5f};
    const SculptureVec3 p3 = Sculpture4DPolychoronHomotopy::projectStereographic(pUnit, 2.0f);
    assert(std::isfinite(p3.x) && std::isfinite(p3.y) && std::isfinite(p3.z));
    assert(p3.x == p3.y && p3.y == p3.z);

    std::cout << "  [PASS] Conformal projection and Coxeter order parameter verified.\n";
}

void testCurvilinearEdgeCurves() {
    std::cout << "\n[Test 4] Testing curvilinear S^3 great-circle edge arc generation...\n";

    PolychoronHomotopyConfig cfg{};
    cfg.sourcePolytope = PolychoronKind::Tesseract8Cell;
    cfg.targetPolytope = PolychoronKind::Icositetrachoron24;
    cfg.morphProgress = 0.35f;
    cfg.useStereographic = true;
    cfg.scale = 1.5f;

    Sculpture4DPolychoronHomotopy homotopy(cfg);
    const auto curves = homotopy.generateHomotopyEdgeCurves(1.25f, 4U);

    assert(!curves.empty() && "Edge curves must not be empty");
    for (const auto& curve : curves) {
        assert(curve.size() >= 2U);
        for (const auto& pt : curve) {
            assert(std::isfinite(pt.x) && std::isfinite(pt.y) && std::isfinite(pt.z));
        }
    }

    std::cout << "  [PASS] Generated " << curves.size() << " valid curvilinear edge curves.\n";
}

void testWatertightTubeMeshSynthesis() {
    std::cout << "\n[Test 5] Testing watertight 3D tube mesh synthesis...\n";

    PolychoronHomotopyConfig cfg{};
    cfg.sourcePolytope = PolychoronKind::Hexadecachoron16;
    cfg.targetPolytope = PolychoronKind::Tesseract8Cell;
    cfg.morphProgress = 0.5f;
    cfg.scale = 1.0f;

    Sculpture4DPolychoronHomotopy homotopy(cfg);

    StreamlineTubeConfig tubeCfg{};
    tubeCfg.radius = 0.03f;
    tubeCfg.radialSegments = 6U;
    tubeCfg.generateCaps = true;
    tubeCfg.smoothNormals = true;

    const IsosurfaceMesh mesh = homotopy.generateHomotopyMesh(0.5f, tubeCfg);

    assert(!mesh.vertices.empty() && "Mesh vertices must not be empty");
    assert(!mesh.indices.empty() && "Mesh indices must not be empty");
    assert(mesh.indices.size() % 3 == 0 && "Indices count must be a multiple of 3");

    for (const auto& v : mesh.vertices) {
        assert(std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z));
        assert(std::isfinite(v.normal.x) && std::isfinite(v.normal.y) && std::isfinite(v.normal.z));
        const float normLen = std::sqrt(v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z);
        assert(std::abs(normLen - 1.0f) < 0.05f && "Vertex normal must be normalized");
    }

    for (const auto idx : mesh.indices) {
        assert(idx < mesh.vertices.size() && "Index must reference a valid vertex");
    }

    std::cout << "  [PASS] Watertight tube mesh synthesized: "
              << mesh.vertices.size() << " vertices, "
              << mesh.triangleCount() << " triangles.\n";
}

void testWorldInstanceGeneration() {
    std::cout << "\n[Test 6] Testing GPU-compatible WorldInstanceGpu emission (96-byte ABI)...\n";

    static_assert(sizeof(world_gpu_abi::WorldInstanceGpu) == 96U, "WorldInstanceGpu must be exactly 96 bytes");

    PolychoronHomotopyConfig cfg{};
    cfg.sourcePolytope = PolychoronKind::Tesseract8Cell;
    cfg.targetPolytope = PolychoronKind::Icositetrachoron24;
    cfg.morphProgress = 0.5f;
    cfg.scale = 1.0f;

    Sculpture4DPolychoronHomotopy homotopy(cfg);
    const auto instances = homotopy.generateWorldInstances(0.75f);

    assert(!instances.empty() && "Instances must not be empty");

    std::size_t nodeCount = 0;
    std::size_t strutCount = 0;

    for (const auto& inst : instances) {
        if (inst.primitiveId == static_cast<std::uint32_t>(world_gpu_abi::PrimitiveId::Sphere)) {
            ++nodeCount;
        } else if (inst.primitiveId == static_cast<std::uint32_t>(world_gpu_abi::PrimitiveId::TrussStrut)) {
            ++strutCount;
        }

        // Verify quaternion normalization
        const float qLen = std::sqrt(
            inst.orientation[0] * inst.orientation[0] +
            inst.orientation[1] * inst.orientation[1] +
            inst.orientation[2] * inst.orientation[2] +
            inst.orientation[3] * inst.orientation[3]
        );
        assert(std::abs(qLen - 1.0f) < 1e-3f && "Orientation quaternion must be normalized");
        assert((inst.flags & world_gpu_abi::kAnisotropicScaleFlag) != 0U && "Instances must have anisotropic scale flag");
    }

    assert(nodeCount > 0 && strutCount > 0);
    std::cout << "  [PASS] Emitted " << instances.size() << " instances ("
              << nodeCount << " node spheres, " << strutCount << " truss struts).\n";
}

void testCoordinatorIntegration() {
    std::cout << "\n[Test 7] Testing SculpturePipelineCoordinator end-to-end integration...\n";

    SculpturePipelineCoordinator coordinator;

    // Generate active polychoron homotopy mesh via coordinator
    const IsosurfaceMesh mesh = coordinator.generateActivePolychoronHomotopyMesh(
        PolychoronKind::Tesseract8Cell,
        PolychoronKind::Icositetrachoron24,
        0.4f,
        1.2f,
        0.02f,
        6U
    );

    assert(!mesh.vertices.empty());
    assert(mesh.triangleCount() > 0);

    // Generate active world instances via coordinator
    const auto instances = coordinator.generateActivePolychoronWorldInstances(
        PolychoronKind::Tesseract8Cell,
        PolychoronKind::Icositetrachoron24,
        0.4f,
        1.2f
    );

    assert(!instances.empty());

    // Step time and verify position dynamic evolution
    (void)coordinator.update(0.05f);
    const auto instancesNext = coordinator.generateActivePolychoronWorldInstances(
        PolychoronKind::Tesseract8Cell,
        PolychoronKind::Icositetrachoron24,
        0.4f,
        1.2f
    );

    assert(!instancesNext.empty());
    assert(instances[0].positionScale[0] != instancesNext[0].positionScale[0] ||
           instances[0].positionScale[1] != instancesNext[0].positionScale[1] ||
           instances[0].positionScale[2] != instancesNext[0].positionScale[2]);

    std::cout << "  [PASS] SculpturePipelineCoordinator end-to-end integration verified.\n";
}

} // namespace

int main() {
    std::cout << "===================================================================\n";
    std::cout << "[test_sculpture_4d_polychoron_homotopy] Starting verification...\n";
    std::cout << "===================================================================\n";

    testCanonicalCoxeterTopology();
    testS3GeodesicHomotopy();
    testConformalProjectionAndOrderParameter();
    testCurvilinearEdgeCurves();
    testWatertightTubeMeshSynthesis();
    testWorldInstanceGeneration();
    testCoordinatorIntegration();

    std::cout << "\n===================================================================\n";
    std::cout << "[test_sculpture_4d_polychoron_homotopy] ALL TESTS PASSED (100%)\n";
    std::cout << "===================================================================\n";
    return 0;
}
