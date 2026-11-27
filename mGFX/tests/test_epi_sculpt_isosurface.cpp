#include "SculptureIsosurface.h"
#include "SculpturePresets.h"
#include "SculptureProgram.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[Isosurface] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Synthetic Sphere Isosurface Extraction & Normal Verification
    // -------------------------------------------------------------------------
    {
        const std::uint32_t N = 32;
        std::vector<float> sphereGrid(N * N * N, 0.0f);
        const float radius = 1.0f;

        for (std::uint32_t z = 0; z < N; ++z) {
            float pz = -2.0f + 4.0f * (static_cast<float>(z) / static_cast<float>(N - 1));
            for (std::uint32_t y = 0; y < N; ++y) {
                float py = -2.0f + 4.0f * (static_cast<float>(y) / static_cast<float>(N - 1));
                for (std::uint32_t x = 0; x < N; ++x) {
                    float px = -2.0f + 4.0f * (static_cast<float>(x) / static_cast<float>(N - 1));
                    float dist = std::sqrt(px * px + py * py + pz * pz);
                    float density = std::clamp(1.0f - dist / radius, 0.0f, 1.0f);
                    sphereGrid[x + y * N + z * (N * N)] = density;
                }
            }
        }

        IsosurfaceConfig cfg{};
        cfg.isoLevel = 0.4f;
        cfg.boundsMin = {-2.0f, -2.0f, -2.0f};
        cfg.boundsMax = { 2.0f,  2.0f,  2.0f};

        auto mesh = SculptureIsosurface::extractFromVoxelBuffer(sphereGrid, N, cfg);
        if (mesh.empty() || mesh.triangleCount() < 100) {
            return fail("Sphere voxel extraction produced fewer than 100 triangles");
        }

        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            const auto& v = mesh.vertices[i];
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Sphere vertex coordinate is non-finite");
            }
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z)) {
                return fail("Sphere normal vector is non-finite");
            }
            float normLen = std::sqrt(v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z);
            if (std::abs(normLen - 1.0f) > 0.05f) {
                return fail("Sphere normal vector is not normalized");
            }

            float dist = std::sqrt(v.position.x * v.position.x + v.position.y * v.position.y + v.position.z * v.position.z);
            if (dist < 0.4f || dist > 0.8f) {
                return fail("Sphere vertex radius deviates from expected isosurface level");
            }
        }

        // Validate index integrity
        for (auto idx : mesh.indices) {
            if (idx >= mesh.vertices.size()) {
                return fail("Mesh index out of range of vertex buffer");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Full SculptureProgram Continuous Field Mesh Extraction
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.empty()) {
            return fail("Presets catalog is empty");
        }

        // Test with Preset 0 (Epimorphic Torus Chamber)
        SculptureProgram progTorus(presets[0].params);
        IsosurfaceConfig cfg{};
        cfg.resolution = 20;
        cfg.isoLevel = 0.35f;
        cfg.calculateNormals = true;

        auto torusMesh = SculptureIsosurface::extractMesh(progTorus, 0.5f, 0.5f, {}, cfg);
        if (torusMesh.empty()) {
            return fail("Torus continuous field isosurface extraction returned empty mesh");
        }

        if (torusMesh.aabbMin.x >= torusMesh.aabbMax.x ||
            torusMesh.aabbMin.y >= torusMesh.aabbMax.y ||
            torusMesh.aabbMin.z >= torusMesh.aabbMax.z) {
            return fail("Torus mesh AABB bounds invalid");
        }

        // Test with Preset 15 (Nonlinear Chaos Nexus)
        if (presets.size() >= 16) {
            SculptureProgram progChaos(presets[15].params);
            auto chaosMesh = SculptureIsosurface::extractMesh(progChaos, 0.5f, 0.5f, {}, cfg);
            if (chaosMesh.empty() || chaosMesh.triangleCount() == 0) {
                return fail("Chaos Nexus isosurface extraction returned empty mesh");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Multi-Resolution Grid Scalability & Memory Bounds
    // -------------------------------------------------------------------------
    {
        SculptureProgram prog(sculpturePresets()[0].params);

        IsosurfaceConfig cfgLow{};
        cfgLow.resolution = 12;
        cfgLow.isoLevel = 0.35f;
        auto meshLow = SculptureIsosurface::extractMesh(prog, 0.0f, 0.0f, {}, cfgLow);

        IsosurfaceConfig cfgHigh{};
        cfgHigh.resolution = 24;
        cfgHigh.isoLevel = 0.35f;
        auto meshHigh = SculptureIsosurface::extractMesh(prog, 0.0f, 0.0f, {}, cfgHigh);

        if (meshLow.triangleCount() == 0 || meshHigh.triangleCount() == 0) {
            return fail("Multi-resolution extraction produced 0 triangles");
        }

        if (meshHigh.triangleCount() <= meshLow.triangleCount()) {
            return fail("Higher resolution grid did not increase extracted triangle count");
        }
    }

    std::printf("[Isosurface] All checks PASSED.\n");
    return 0;
}
