#include "Sculpture4DFoliation.h"

#include <cstdio>
#include <cmath>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[4DFoliation] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: SO(4) Isoclinic Norm Preservation & Orthogonality
    // -------------------------------------------------------------------------
    {
        SculptureVec4 v{0.5f, -0.3f, 0.8f, 0.2f};
        float origLen = v.length();

        for (int i = 0; i < 36; ++i) {
            float thetaL = static_cast<float>(i) * 0.17453f;
            float thetaR = static_cast<float>(i) * -0.2618f;
            SculptureVec4 rot = Sculpture4DFoliation::rotateSO4(v, thetaL, thetaR);

            float rotLen = rot.length();
            if (std::abs(rotLen - origLen) > 1e-5f) {
                return fail("SO(4) rotation did not preserve Euclidean vector length");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Conformal Stereographic S^3 -> R^3 Projection
    // -------------------------------------------------------------------------
    {
        // Equator points (w = 0)
        SculptureVec4 pEquator{1.0f, 0.0f, 0.0f, 0.0f};
        SculptureVec3 p3D = Sculpture4DFoliation::projectStereographic(pEquator, 1.0f);
        if (std::abs(p3D.x - 1.0f) > 0.01f || std::abs(p3D.y) > 0.01f || std::abs(p3D.z) > 0.01f) {
            return fail("Equator stereographic projection coordinate error");
        }

        // South pole (w = -1) -> factor = 1 / 2 = 0.5
        SculptureVec4 pSouth{0.0f, 0.8f, 0.0f, -1.0f};
        SculptureVec3 pSouth3D = Sculpture4DFoliation::projectStereographic(pSouth, 1.0f);
        if (std::abs(pSouth3D.y - 0.4f) > 0.01f) {
            return fail("South pole stereographic projection scale error");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: 4D Manifold Signed Distance Fields
    // -------------------------------------------------------------------------
    {
        SculptureVec4 pCenter{0.0f, 0.0f, 0.0f, 0.0f};
        float dClifford = Sculpture4DFoliation::sample4DManifoldSdf(pCenter, Manifold4DType::CliffordTorus, 0.0f);
        float dTesseract = Sculpture4DFoliation::sample4DManifoldSdf(pCenter, Manifold4DType::Tesseract8Cell, 0.0f);
        float d16Cell = Sculpture4DFoliation::sample4DManifoldSdf(pCenter, Manifold4DType::Hexadecachoron16, 0.0f);
        float d24Cell = Sculpture4DFoliation::sample4DManifoldSdf(pCenter, Manifold4DType::Icositetrachoron24, 0.0f);
        float dK3 = Sculpture4DFoliation::sample4DManifoldSdf(pCenter, Manifold4DType::CalabiYauK3, 0.0f);

        if (!std::isfinite(dClifford) || !std::isfinite(dTesseract) ||
            !std::isfinite(d16Cell) || !std::isfinite(d24Cell) || !std::isfinite(dK3)) {
            return fail("4D Manifold SDF returned non-finite distance");
        }

        if (dTesseract >= 0.0f) {
            return fail("Origin should be strictly inside Tesseract hypercube (SDF < 0)");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: 4D Regular Polytope Lattices & Edge Graphs
    // -------------------------------------------------------------------------
    {
        auto tVerts = Sculpture4DFoliation::getPolytopeVertices(Manifold4DType::Tesseract8Cell);
        auto tEdges = Sculpture4DFoliation::getPolytopeEdges(Manifold4DType::Tesseract8Cell);
        if (tVerts.size() != 16 || tEdges.size() != 32) {
            return fail("Tesseract vertex (16) or edge (32) count mismatch");
        }

        auto cVerts = Sculpture4DFoliation::getPolytopeVertices(Manifold4DType::Hexadecachoron16);
        auto cEdges = Sculpture4DFoliation::getPolytopeEdges(Manifold4DType::Hexadecachoron16);
        if (cVerts.size() != 8 || cEdges.size() != 24) {
            return fail("16-Cell vertex (8) or edge (24) count mismatch");
        }

        auto iVerts = Sculpture4DFoliation::getPolytopeVertices(Manifold4DType::Icositetrachoron24);
        if (iVerts.size() != 24) {
            return fail("24-Cell vertex count != 24");
        }

        auto h600Verts = Sculpture4DFoliation::getPolytopeVertices(Manifold4DType::Hexacosichoron600);
        if (h600Verts.size() != 120) {
            return fail("600-Cell vertex count != 120");
        }

        auto h120Verts = Sculpture4DFoliation::getPolytopeVertices(Manifold4DType::Hecatonicosachoron120);
        if (h120Verts.size() != 600) {
            return fail("120-Cell vertex count != 600");
        }

        float d120 = Sculpture4DFoliation::sample4DManifoldSdf(SculptureVec4{0.0f, 0.0f, 0.0f, 0.0f}, Manifold4DType::Hecatonicosachoron120, 0.0f);
        if (!std::isfinite(d120)) {
            return fail("120-Cell SDF returned non-finite distance");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Audio-Reactive SO(4) Rotor Modulation & Norm Preservation
    // -------------------------------------------------------------------------
    {
        SculptureVec4 p{0.577f, -0.577f, 0.577f, 0.0f};
        const float origLen = p.length();

        Sculpture4DFoliation::AudioReactive4DRotors audio{
            .bassEnergy = 0.85f,
            .midEnergy = 0.45f,
            .highEnergy = 0.90f,
            .spectralFlux = 0.70f
        };

        for (int frame = 0; frame < 60; ++frame) {
            float time = static_cast<float>(frame) * 0.016667f;
            SculptureVec4 rot = Sculpture4DFoliation::evaluateAudioReactiveSO4(p, time, audio, 1.0f);
            float rotLen = rot.length();
            if (std::abs(rotLen - origLen) > 1e-4f) {
                return fail("Audio-reactive SO(4) rotor did not preserve 4D vector norm");
            }
            if (!std::isfinite(rot.x) || !std::isfinite(rot.y) || !std::isfinite(rot.z) || !std::isfinite(rot.w)) {
                return fail("Audio-reactive SO(4) rotor produced non-finite coordinates");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 6: 4D (p, q) Hopf Torus Knot Mesh Generation
    // -------------------------------------------------------------------------
    {
        // (2, 3) Trefoil knot on S^3
        auto trefoilMesh = Sculpture4DFoliation::generateHopfTorusKnotMesh(
            2U, 3U, 64U, 0.04f, 0.5f, 0.3f, 1.5f);

        if (trefoilMesh.vertices.empty() || trefoilMesh.indices.empty()) {
            return fail("Trefoil Hopf knot mesh generation produced empty vertex/index buffer");
        }
        if (trefoilMesh.vertices.size() != 64U * 6U) {
            return fail("Trefoil Hopf knot vertex count != 64 * 6");
        }
        if (trefoilMesh.indices.size() != 64U * 6U * 6U) {
            return fail("Trefoil Hopf knot index count != 64 * 6 * 6");
        }

        for (const auto& v : trefoilMesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Trefoil Hopf knot vertex has non-finite position");
            }
            float nLenSq = v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z;
            if (std::abs(nLenSq - 1.0f) > 0.05f) {
                return fail("Trefoil Hopf knot vertex normal is not unit length");
            }
        }

        // (3, 5) Torus knot on S^3
        auto knot35 = Sculpture4DFoliation::generateHopfTorusKnotMesh(
            3U, 5U, 128U, 0.025f, 0.0f, 0.0f, 1.0f);
        if (knot35.vertices.size() != 128U * 6U) {
            return fail("(3,5) Torus knot vertex count mismatch");
        }
    }

    // -------------------------------------------------------------------------
    // Test 7: Linked Villarceau Circle Foliation Mesh
    // -------------------------------------------------------------------------
    // Test 7: Linked Villarceau Circle Foliation Mesh
    // -------------------------------------------------------------------------
    {
        auto villarceauFoliation = Sculpture4DFoliation::generateVillarceauFoliationMesh(
            8U, 32U, 0.03f, 0.2f, -0.4f, 1.2f);

        if (villarceauFoliation.vertices.size() != 8U * 32U * 6U) {
            return fail("Villarceau foliation vertex count != 8 * 32 * 6");
        }
        if (villarceauFoliation.indices.size() != 8U * 32U * 6U * 6U) {
            return fail("Villarceau foliation index count != 8 * 32 * 6 * 6");
        }
        if (villarceauFoliation.aabbMin.x >= villarceauFoliation.aabbMax.x ||
            villarceauFoliation.aabbMin.y >= villarceauFoliation.aabbMax.y ||
            villarceauFoliation.aabbMin.z >= villarceauFoliation.aabbMax.z) {
            return fail("Villarceau foliation invalid AABB bounding volume");
        }
    }

    // -------------------------------------------------------------------------
    // Test 8: Orientable Seifert 2-Manifold Mesh
    // -------------------------------------------------------------------------
    {
        auto seifertMesh = Sculpture4DFoliation::generateSeifertSurfaceMesh(
            2U, 3U, 16U, 64U, 0.35f, -0.25f, 1.35f);

        if (seifertMesh.vertices.empty() || seifertMesh.indices.empty()) {
            return fail("Seifert surface mesh generation produced empty vertex/index buffer");
        }
        if (seifertMesh.vertices.size() != (16U + 1U) * (64U + 1U)) {
            return fail("Seifert surface vertex count mismatch");
        }
        if (seifertMesh.indices.size() != 16U * 64U * 12U) {
            return fail("Seifert surface double-sided index count mismatch");
        }
        for (const auto& v : seifertMesh.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Seifert surface vertex contains non-finite position");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 9: Octonionic G2 Exceptional Fibration Ribbon Mesh
    // -------------------------------------------------------------------------
    {
        auto g2Fibration = Sculpture4DFoliation::generateOctonionicG2FibrationMesh(
            6U, 32U, 0.05f, 0.4f, 0.2f, 1.5f, 1.25f);

        if (g2Fibration.vertices.empty() || g2Fibration.indices.empty()) {
            return fail("Octonionic G2 fibration produced empty buffers");
        }
        if (g2Fibration.vertices.size() != 6U * 32U * 2U) {
            return fail("Octonionic G2 fibration vertex count != 6 * 32 * 2");
        }
        if (g2Fibration.indices.size() != 6U * (32U - 1U) * 6U) {
            return fail("Octonionic G2 fibration index count mismatch");
        }
    }

    std::printf("[4DFoliation] All checks PASSED.\n");
    return 0;
}
