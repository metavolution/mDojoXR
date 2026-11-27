#include "mgfx/math/Types.h"
#include "mgfx/math/Projection.h"
#include <iostream>
#include <cmath>
#include <algorithm>

// CPU mirror of shaders/volumetric_fog_inject.comp — must stay 1:1 with the GLSL.
// Complements the accum-side parity test: pins the Henyey-Greenstein Mie phase,
// the froxel-grid -> cluster-grid index flattening used to gather lights, and
// the hoisted column-basis world-position / viewDir reconstruction.

// GLSL uses the truncated literal 3.14159 (NOT full pi) — mirror it exactly.
float fogPhaseMie(float cosAngle) {
    const float g = 0.5f;          // G_SCATTERING
    float g2 = g * g;
    float denom = 1.0f + g2 - 2.0f * g * cosAngle;
    return (1.0f - g2) / (4.0f * 3.14159f * std::pow(denom, 1.5f));
}

// Froxel -> clustered-light cell. De-stubbed alongside the GLSL: the froxel XY
// map linearly to the 16×9 tiles, but Z now uses the SAME log-depth slicing
// light_cull.comp used to build the grid (near/far = 0.1/1000) so a froxel
// gathers the lights that actually reach its depth. Mirrors GLSL
// froxelClusterIndex(uv, viewDepth) 1:1.
//   uv    = (froxelX + 0.5)/160 , (froxelY + 0.5)/90   (froxel-centre, matches shader)
//   depth = froxel-centre view-space linear depth over the fog band [0.1,100]
int fogClusterIndex(int fx, int fy, int fz) {
    const int GX = 160, GY = 90, GZ = 64;
    const int CX = 16,  CY = 9,  CZ = 24;
    const float FOG_ZNEAR = 0.1f, FOG_ZFAR = 100.0f;      // froxel grid band
    const float CL_ZNEAR  = 0.1f, CL_ZFAR  = 1000.0f;     // cluster grid range

    float uvx = (float(fx) + 0.5f) / float(GX);
    float uvy = (float(fy) + 0.5f) / float(GY);
    int ccx = std::min(std::max(int(uvx * float(CX)), 0), CX - 1);
    int ccy = std::min(std::max(int(uvy * float(CY)), 0), CY - 1);

    float zSlice = (float(fz) + 0.5f) / float(GZ);
    float viewDepth = FOG_ZNEAR * std::pow(FOG_ZFAR / FOG_ZNEAR, zSlice);
    float cz = std::log(std::max(viewDepth, CL_ZNEAR) / CL_ZNEAR)
             / std::log(CL_ZFAR / CL_ZNEAR);
    int ccz = std::min(std::max(int(cz * float(CZ)), 0), CZ - 1);

    return ccx + ccy * CX + ccz * CX * CY;
}

bool checkHoistedFroxelUnprojectionParity() {
    using namespace mgfx;
    const math::vec3 eye(1.5f, 2.0f, 4.5f);
    const math::vec3 target(-0.5f, 1.6f, -3.0f);
    const math::vec3 up(0.0f, 1.0f, 0.0f);
    const math::mat4 view = math::lookAt(eye, target, up);
    const math::mat4 proj = math::perspectiveVk(math::radians(65.0f), 16.0f / 9.0f, 0.1f, 100.0f);
    const math::mat4 invVP = glm::inverse(proj * view);

    const float Z_NEAR = 0.1f;
    const float Z_FAR  = 100.0f;
    const float EPS    = 1e-4f;

    const auto unprojectNDC = [&](math::vec2 ndcXY, float ndcZ) {
        const math::vec4 wp = invVP * math::vec4(ndcXY.x, ndcXY.y, ndcZ, 1.0f);
        return math::vec3(wp) / wp.w;
    };

    for (int fz : {0, 17, 63}) {
        for (int fy : {0, 44, 89}) {
            for (int fx : {0, 79, 159}) {
                const math::vec2 uv((float(fx) + 0.5f) / 160.0f,
                                    (float(fy) + 0.5f) / 90.0f);
                const math::vec2 ndcXY = uv * 2.0f - 1.0f;
                const float zSlice = (float(fz) + 0.5f) / 64.0f;
                const float linZ = Z_NEAR * std::pow(Z_FAR / Z_NEAR, zSlice);

                // Baseline two-matrix-multiply reconstruction + post-normalize viewDir
                const math::vec3 baseRayDir = glm::normalize(unprojectNDC(ndcXY, 1.0f) - eye);
                const math::vec3 baseFwd    = glm::normalize(unprojectNDC(math::vec2(0.0f), 1.0f) - eye);
                const float baseCosT        = std::max(glm::dot(baseRayDir, baseFwd), 1e-3f);
                const math::vec3 baseWorld  = eye + baseRayDir * (linZ / baseCosT);
                const math::vec3 baseViewDir = glm::normalize(baseWorld - eye);

                // Hoisted column-basis reconstruction + direct viewDirOut
                const math::vec4 centerFarClip = invVP[2] + invVP[3];
                const math::vec3 hoistedFwd = glm::normalize(
                    math::vec3(centerFarClip) / std::max(std::abs(centerFarClip.w), EPS) - eye);
                const math::vec4 rayFarClip =
                    centerFarClip + invVP[0] * ndcXY.x + invVP[1] * ndcXY.y;
                const math::vec3 hoistedRayDir = glm::normalize(
                    math::vec3(rayFarClip) / std::max(std::abs(rayFarClip.w), EPS) - eye);
                const float hoistedCosT = std::max(glm::dot(hoistedRayDir, hoistedFwd), 1e-3f);
                const math::vec3 hoistedWorld = eye + hoistedRayDir * (linZ / hoistedCosT);

                if (glm::length(hoistedWorld - baseWorld) > 1e-4f) return false;
                if (glm::length(hoistedRayDir - baseViewDir) > 1e-5f) return false;
            }
        }
    }
    return true;
}

int main() {
    // Mie phase must be strictly positive across the full angular domain.
    for (int i = 0; i <= 20; ++i) {
        float c = -1.0f + 2.0f * (float(i) / 20.0f);
        if (!(fogPhaseMie(c) > 0.0f)) return 1;
    }

    // Forward-scattering peak: phase strictly decreases from cos=+1 to cos=-1.
    if (!(fogPhaseMie(1.0f) > fogPhaseMie(0.0f))) return 2;
    if (!(fogPhaseMie(0.0f) > fogPhaseMie(-1.0f))) return 3;

    // Exact pin at forward peak: 0.75 / (4*3.14159 * 0.25^1.5) = 0.75/1.570795 ≈ 0.477465.
    if (std::abs(fogPhaseMie(1.0f) - 0.477465f) > 1e-4f) return 4;

    // Froxel -> cluster mapping. Near corner (froxel 0,0,0 ≈ 0.106m) lands in the
    // first cell.
    if (fogClusterIndex(0, 0, 0) != 0) return 5;
    // Far corner (froxel 159,89,63 ≈ 94.7m) -> tile (15,8); depth 94.7m sits in
    // cluster Z-slice 17 of the 0.1..1000m log grid (the fog band tops out at
    // 100m, so it never reaches the far cluster slices) -> 15 + 8*16 + 17*160 = 2591.
    if (fogClusterIndex(159, 89, 63) != 2591) return 6;
    // Every flattened index stays inside the cluster grid [0, 16*9*24).
    if (!(fogClusterIndex(159, 89, 63) < 16 * 9 * 24)) return 7;
    // Monotonic in depth: deeper froxels never map to a shallower cluster slice.
    if (!(fogClusterIndex(80, 45, 0) <= fogClusterIndex(80, 45, 63))) return 8;
    // Hoisted froxel unprojection + viewDir parity with baseline mat4*vec4.
    if (!checkHoistedFroxelUnprojectionParity()) return 9;

    std::cout << "test_postfx_volumetricfog_inject_parity passed\n";
    return 0;
}
