#include "SculptureRaymarcher.h"
#include "Sculpture4DFoliation.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[StereoVrFoliation] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    std::printf("[StereoVrFoliation] Starting Stereoscopic VR & Higher-Dimensional Foliation verification...\n");

    // -------------------------------------------------------------------------
    // Test 1: Stereoscopic Eye Rig Ocular Convergence & Optical Parallax
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureRaymarcher;
        using epi_sculpt::SculptureStereoRig;
        using epi_sculpt::StereoEye;
        using epi_sculpt::SculptureVec3;

        SculptureStereoRig rig{
            .interpupillaryDistance = 0.064f, // 64mm IPD
            .focalConvergenceDistance = 2.5f, // 2.5m convergence plane
            .toeInConvergence = true
        };

        const SculptureVec3 camPos{0.0f, 0.0f, 5.0f};
        const SculptureVec3 camTarget{0.0f, 0.0f, 0.0f};
        const SculptureVec3 camUp{0.0f, 1.0f, 0.0f};
        const float fov = 1.04719755f; // 60 degrees in radians
        const float aspect = 1.0f;

        // Center ray (ndcX = 0, ndcY = 0)
        auto rayL = SculptureRaymarcher::generateStereoCameraRay(0.0f, 0.0f, StereoEye::Left, rig, camPos, camTarget, camUp, fov, aspect);
        auto rayR = SculptureRaymarcher::generateStereoCameraRay(0.0f, 0.0f, StereoEye::Right, rig, camPos, camTarget, camUp, fov, aspect);

        // Left eye should be offset left (-X) by 0.032m
        if (std::abs(rayL.origin.x - (-0.032f)) > 1.0e-5f || std::abs(rayL.origin.z - 5.0f) > 1.0e-5f) {
            return fail("Left eye origin offset mismatch");
        }
        // Right eye should be offset right (+X) by 0.032m
        if (std::abs(rayR.origin.x - 0.032f) > 1.0e-5f || std::abs(rayR.origin.z - 5.0f) > 1.0e-5f) {
            return fail("Right eye origin offset mismatch");
        }

        // Trace rays to the convergence distance (2.5m forward, at z = 2.5m)
        // Ray equation: p = origin + direction * t
        // At z = 2.5m:
        const float tL = (2.5f - rayL.origin.z) / rayL.direction.z;
        const float tR = (2.5f - rayR.origin.z) / rayR.direction.z;

        const float hitLx = rayL.origin.x + rayL.direction.x * tL;
        const float hitRx = rayR.origin.x + rayR.direction.x * tR;

        // Convergence invariant: Left and Right rays must intersect at exactly the same focal point
        if (std::abs(hitLx - hitRx) > 1.0e-4f || std::abs(hitLx) > 1.0e-4f) {
            return fail("Stereo rays failed to converge exactly at focal convergence distance");
        }
        std::printf("  [PASS] Stereoscopic optical parallax and focal plane convergence validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: 360-Degree Equirectangular Panoramic Spherical VR Ray Synthesis
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureRaymarcher;
        using epi_sculpt::SculptureVec3;

        const SculptureVec3 camPos{0.0f, 1.0f, 0.0f};
        const SculptureVec3 camFwd{0.0f, 0.0f, -1.0f};
        const SculptureVec3 camUp{0.0f, 1.0f, 0.0f};

        // Center forward (u = 0.5, v = 0.5)
        auto rayFwd = SculptureRaymarcher::generatePanoramicRay(0.5f, 0.5f, camPos, camFwd, camUp);
        if (std::abs(rayFwd.direction.z - (-1.0f)) > 1.0e-4f || std::abs(rayFwd.direction.x) > 1.0e-4f) {
            return fail("Panoramic center ray not aligned with camera forward");
        }

        // Zenith (u = 0.5, v = 0.0) -> +Y
        auto rayZenith = SculptureRaymarcher::generatePanoramicRay(0.5f, 0.0f, camPos, camFwd, camUp);
        if (std::abs(rayZenith.direction.y - 1.0f) > 1.0e-4f || std::abs(rayZenith.direction.z) > 1.0e-4f) {
            return fail("Panoramic zenith ray not aligned with +Y up");
        }

        // Nadir (u = 0.5, v = 1.0) -> -Y
        auto rayNadir = SculptureRaymarcher::generatePanoramicRay(0.5f, 1.0f, camPos, camFwd, camUp);
        if (std::abs(rayNadir.direction.y - (-1.0f)) > 1.0e-4f || std::abs(rayNadir.direction.z) > 1.0e-4f) {
            return fail("Panoramic nadir ray not aligned with -Y down");
        }

        // 90 deg right (u = 0.75, v = 0.5) -> +X
        auto rayRight = SculptureRaymarcher::generatePanoramicRay(0.75f, 0.5f, camPos, camFwd, camUp);
        if (std::abs(rayRight.direction.x - 1.0f) > 1.0e-4f || std::abs(rayRight.direction.z) > 1.0e-4f) {
            return fail("Panoramic 90-degree right ray not aligned with +X");
        }

        std::printf("  [PASS] 360-degree equirectangular spherical VR ray generator validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: 8D Non-Associative Octonionic Cayley-Dickson Algebra & Associator
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::Octonion8D;

        // Basis elements e0..e7
        Octonion8D e1{}, e2{}, e3{}, e4{}, e6{}, e7{};
        e1.e[1] = 1.0f;
        e2.e[2] = 1.0f;
        e3.e[3] = 1.0f;
        e4.e[4] = 1.0f;
        e6.e[6] = 1.0f;
        e7.e[7] = 1.0f;

        // Fano line (1, 2, 3): e1 * e2 = e3
        auto e1_e2 = Octonion8D::multiply(e1, e2);
        if (std::abs(e1_e2.e[3] - 1.0f) > 1.0e-5f || std::abs(e1_e2.norm() - 1.0f) > 1.0e-5f) {
            return fail("Octonionic multiplication e1 * e2 != e3");
        }

        // Anti-commutativity: e2 * e1 = -e3
        auto e2_e1 = Octonion8D::multiply(e2, e1);
        if (std::abs(e2_e1.e[3] - (-1.0f)) > 1.0e-5f) {
            return fail("Octonionic anti-commutativity e2 * e1 != -e3");
        }

        // Non-associativity: [e1, e2, e4] = (e1 e2) e4 - e1 (e2 e4) = e3 e4 - e1 e6 = e7 - (-e7) = 2 e7
        auto assoc = Octonion8D::associator(e1, e2, e4);
        if (std::abs(assoc.e[7] - 2.0f) > 1.0e-5f || std::abs(assoc.norm() - 2.0f) > 1.0e-5f) {
            return fail("Octonionic ternary associator [e1, e2, e4] != 2 e7");
        }

        std::printf("  [PASS] 8D Non-associative Cayley-Dickson octonionic associator [e1, e2, e4] = 2e7 validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: 600-Cell (Hexacosichoron) Regular 4-Polytope Foliation
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::Sculpture4DFoliation;
        using epi_sculpt::Manifold4DType;

        const auto verts = Sculpture4DFoliation::getPolytopeVertices(Manifold4DType::Hexacosichoron600);
        if (verts.size() != 120U) {
            return fail("600-Cell vertex count != 120");
        }

        // Validate all 120 vertices lie on the unit 3-sphere S^3
        for (const auto& v : verts) {
            const float len = v.length();
            if (std::abs(len - 1.0f) > 1.0e-4f) {
                return fail("600-Cell vertex not on unit 3-sphere S^3");
            }
        }

        const auto edges = Sculpture4DFoliation::getPolytopeEdges(Manifold4DType::Hexacosichoron600);
        if (edges.size() != 720U) {
            return fail("600-Cell edge count != 720");
        }

        // Validate all edge lengths equal 1/phi ~ 0.618034
        const float expectedDist = 1.6180339887f - 1.0f; // ~0.618034f
        for (const auto& edge : edges) {
            const auto& v0 = verts[edge.first];
            const auto& v1 = verts[edge.second];
            const float dx = v0.x - v1.x;
            const float dy = v0.y - v1.y;
            const float dz = v0.z - v1.z;
            const float dw = v0.w - v1.w;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz + dw * dw);
            if (std::abs(d - expectedDist) > 1.0e-3f) {
                return fail("600-Cell edge length deviated from 1/phi");
            }
        }

        // Validate 4D manifold mesh generation under SO(4) rotation
        const auto mesh = Sculpture4DFoliation::generatePolytopeMesh(
            Manifold4DType::Hexacosichoron600, 0.04f, 0.2f, 0.4f, 1.0f
        );
        if (mesh.vertices.empty() || mesh.indices.empty() || mesh.triangleCount() == 0) {
            return fail("600-Cell hardware 3D strut mesh generation failed");
        }

        std::printf("  [PASS] 600-Cell (120 vertices, 720 edges) 4D polytope foliation and mesh generation validated.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Continuous Implicit Manifold G-Buffer Multi-Target Synthesis
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureRaymarcher;
        using epi_sculpt::SculptureGBuffer;
        using epi_sculpt::SculptureStereoGBufferPair;
        using epi_sculpt::SculptureStereoRig;
        using epi_sculpt::SculptureVec3;
        using epi_sculpt::SculptureProgram;
        using epi_sculpt::SculptureProgramParams;
        using epi_sculpt::SculptureRaymarchConfig;

        SculptureRaymarchConfig cfg{};
        cfg.maxSteps = 32; // Fast bounded steps for test
        cfg.boundingRadius = 4.0f;
        cfg.enableVolumetricFog = true;
        SculptureRaymarcher raymarcher(cfg);

        SculptureProgramParams params{};
        params.worldScale = 1.0f;
        SculptureProgram program(params);

        const std::uint32_t width = 16U;
        const std::uint32_t height = 16U;
        const SculptureVec3 camPos{0.0f, 0.0f, 4.0f};
        const SculptureVec3 camTarget{0.0f, 0.0f, 0.0f};
        const SculptureVec3 camUp{0.0f, 1.0f, 0.0f};
        const float fov = 1.04719755f;

        const SculptureVec3 prevCamPos{0.05f, 0.0f, 4.0f};
        const SculptureVec3 prevCamTarget{0.0f, 0.0f, 0.0f};

        // Monoscopic G-Buffer
        SculptureGBuffer gBuffer{};
        raymarcher.renderGBuffer(
            width, height, camPos, camTarget, camUp, fov,
            program, 0.0f, 0.0f, gBuffer, {}, 2U, nullptr,
            &prevCamPos, &prevCamTarget
        );

        if (gBuffer.empty()) {
            return fail("Monoscopic G-Buffer is empty");
        }
        if (gBuffer.radiance.size() != width * height * 4U) {
            return fail("G-Buffer radiance channel size mismatch");
        }
        if (gBuffer.depth.size() != width * height) {
            return fail("G-Buffer depth channel size mismatch");
        }
        if (gBuffer.normal.size() != width * height * 4U) {
            return fail("G-Buffer normal channel size mismatch");
        }
        if (gBuffer.velocity.size() != width * height * 2U) {
            return fail("G-Buffer velocity channel size mismatch");
        }
        if (gBuffer.attributes.size() != width * height * 4U) {
            return fail("G-Buffer attributes channel size mismatch");
        }

        // Validate values are finite and depth is positive
        for (std::size_t i = 0; i < gBuffer.depth.size(); ++i) {
            const float z = gBuffer.depth[i];
            if (!std::isfinite(z) || z <= 0.0f) {
                return fail("G-Buffer depth value invalid/non-positive");
            }
        }
        for (float r : gBuffer.radiance) {
            if (!std::isfinite(r)) return fail("G-Buffer radiance contains non-finite values");
        }
        for (float v : gBuffer.velocity) {
            if (!std::isfinite(v)) return fail("G-Buffer velocity contains non-finite values");
        }
        for (float a : gBuffer.attributes) {
            if (!std::isfinite(a)) return fail("G-Buffer attributes contain non-finite values");
        }

        // Stereoscopic VR G-Buffer Pair
        SculptureStereoRig rig{
            .interpupillaryDistance = 0.064f,
            .focalConvergenceDistance = 2.5f,
            .toeInConvergence = true
        };
        SculptureStereoGBufferPair stereoPair{};
        raymarcher.renderStereoGBufferPair(
            width, height, rig, camPos, camTarget, camUp, fov,
            program, 0.0f, 0.0f, stereoPair, {}, 2U, nullptr,
            &prevCamPos, &prevCamTarget
        );

        if (stereoPair.empty() || stereoPair.left.empty() || stereoPair.right.empty()) {
            return fail("Stereo G-Buffer pair is empty");
        }
        if (stereoPair.left.radiance.size() != width * height * 4U ||
            stereoPair.right.radiance.size() != width * height * 4U) {
            return fail("Stereo G-Buffer pair radiance size mismatch");
        }
        if (stereoPair.left.depth.size() != width * height ||
            stereoPair.right.depth.size() != width * height) {
            return fail("Stereo G-Buffer pair depth size mismatch");
        }

        // Validate toe-in parallax velocity invariant for stationary camera
        float maxVelMagnitude = 0.0f;
        for (std::size_t i = 0; i < stereoPair.left.velocity.size(); i += 2) {
            const float vx = stereoPair.left.velocity[i];
            const float vy = stereoPair.left.velocity[i + 1];
            const float mag = std::sqrt(vx * vx + vy * vy);
            if (mag > maxVelMagnitude) maxVelMagnitude = mag;
        }
        if (maxVelMagnitude > 0.1f) {
            return fail("Stationary camera produced non-negligible stereo toe-in velocity");
        }

        std::printf("  [PASS] Implicit Manifold G-Buffer (Radiance, Depth, Normal, Velocity, Attributes) & Stereo Pair validated.\n");
    }

    std::printf("[StereoVrFoliation] ALL TESTS PASSED SUCCESSFULLY!\n");
    return 0;
}
