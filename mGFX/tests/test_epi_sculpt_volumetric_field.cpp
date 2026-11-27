#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculptureGpuAbi.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculptVolumetricField] Starting implicit volumetric density & gradient checks...\n";

    // -------------------------------------------------------------------------
    // Test 1: Density Bounds and Finite Guarantee in [-1, 1]^3
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::Sinh;
        params.reduction = ReductionMode::Torus;
        params.seedType = SeedType::Border;
        params.stageMask = 0x3FU;
        SculptureProgram program(params);

        std::size_t finiteCount = 0;
        const int steps = 11;
        for (int ix = 0; ix < steps; ++ix) {
            float x = -1.0f + 2.0f * static_cast<float>(ix) / static_cast<float>(steps - 1);
            for (int iy = 0; iy < steps; ++iy) {
                float y = -1.0f + 2.0f * static_cast<float>(iy) / static_cast<float>(steps - 1);
                for (int iz = 0; iz < steps; ++iz) {
                    float z = -1.0f + 2.0f * static_cast<float>(iz) / static_cast<float>(steps - 1);
                    SculptureVec3 pos{x, y, z};

                    float density0 = program.sampleDensityField(pos, 1.0f, 0.0f);
                    float density5 = program.sampleDensityField(pos, 1.0f, 0.5f);
                    float density1 = program.sampleDensityField(pos, 1.0f, 1.0f);

                    assert(std::isfinite(density0) && density0 >= 0.0f && density0 <= 1.0f && "Density must be in [0, 1]");
                    assert(std::isfinite(density5) && density5 >= 0.0f && density5 <= 1.0f && "Density must be in [0, 1]");
                    assert(std::isfinite(density1) && density1 >= 0.0f && density1 <= 1.0f && "Density must be in [0, 1]");
                    finiteCount += 3;
                }
            }
        }
        std::cout << "  [PASS] Test 1: Sampled " << finiteCount << " density points; all strictly within [0.0, 1.0].\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Trilinear Voxel Interpolation & Continuous Field Boundary Traversal
    // -------------------------------------------------------------------------
    {
        std::vector<float> syntheticSpatialBuffer(gpu_abi::kVolumeVoxelCount);
        for (std::uint32_t z = 0; z < gpu_abi::kVolumeGridSize; ++z) {
            for (std::uint32_t y = 0; y < gpu_abi::kVolumeGridSize; ++y) {
                for (std::uint32_t x = 0; x < gpu_abi::kVolumeGridSize; ++x) {
                    std::size_t idx = x + y * gpu_abi::kVolumeGridSize + z * (gpu_abi::kVolumeGridSize * gpu_abi::kVolumeGridSize);
                    syntheticSpatialBuffer[idx] = (static_cast<float>(x) / 50.0f) * 0.4f +
                                                  (static_cast<float>(y) / 50.0f) * 0.3f +
                                                  (static_cast<float>(z) / 50.0f) * 0.3f;
                }
            }
        }

        // Test corner and center exact samples
        float v000 = SculptureProgram::trilinearSampleVoxelBuffer(syntheticSpatialBuffer, SculptureVec3{0.0f, 0.0f, 0.0f});
        float vMid = SculptureProgram::trilinearSampleVoxelBuffer(syntheticSpatialBuffer, SculptureVec3{0.5f, 0.5f, 0.5f});
        float v111 = SculptureProgram::trilinearSampleVoxelBuffer(syntheticSpatialBuffer, SculptureVec3{1.0f, 1.0f, 1.0f});

        assert(std::abs(v000 - 0.0f) < 1e-4f && "Corner 0,0,0 must be 0.0");
        assert(std::abs(vMid - 0.5f) < 0.05f && "Center sample must match linear ramp");
        assert(v111 > 0.90f && "Corner 1,1,1 must reach upper range");

        // Continuous traversal without jumps
        SculptureProgramParams params{};
        SculptureProgram program(params);

        float prevDensity = program.sampleDensityField(SculptureVec3{-0.5f, -0.5f, -0.5f}, 1.0f, 0.5f, syntheticSpatialBuffer);
        const int pathSteps = 100;
        for (int i = 1; i <= pathSteps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(pathSteps);
            SculptureVec3 currentPos{-0.5f + t * 1.0f, -0.5f + t * 0.8f, -0.5f + t * 0.6f};
            float curDensity = program.sampleDensityField(currentPos, 1.0f, 0.5f, syntheticSpatialBuffer);
            float delta = std::abs(curDensity - prevDensity);
            assert(delta < 0.15f && "Trilinear continuous traversal must maintain smooth C0 bounds");
            prevDensity = curDensity;
        }

        std::cout << "  [PASS] Test 2: Trilinear spatial voxel interpolation & continuous traversal verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Finite Unit Normal Gradients
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::Sinh;
        SculptureProgram program(params);

        const std::vector<SculptureVec3> testPositions = {
            {0.5f, 0.0f, 0.0f},
            {0.0f, 0.6f, 0.0f},
            {0.3f, 0.4f, 0.5f},
            {-0.4f, 0.2f, -0.3f},
            {0.1f, -0.5f, 0.2f}
        };

        for (const auto& pos : testPositions) {
            SculptureVec3 normal = program.evaluateFieldGradient(pos, 2.0f, 0.5f, 0.005f);
            float len = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
            assert(std::isfinite(normal.x) && std::isfinite(normal.y) && std::isfinite(normal.z));
            assert(std::abs(len - 1.0f) < 1e-4f && "Gradient normal vector must have unit length");
        }
        std::cout << "  [PASS] Test 3: Finite normal unit gradients verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Learn Mode Stage Mask Sensitivity
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams fullParams{};
        fullParams.stageMask = 0x3FU;
        SculptureProgram fullProgram(fullParams);

        SculptureProgramParams bypassedParams{};
        bypassedParams.stageMask = 0x2EU; // Disable Transform (bit 0) and Seed (bit 4)
        SculptureProgram bypassedProgram(bypassedParams);

        SculptureVec3 testPos{0.4f, 0.3f, 0.2f};
        float fullD = fullProgram.sampleDensityField(testPos, 1.0f, 0.5f);
        float bypassedD = bypassedProgram.sampleDensityField(testPos, 1.0f, 0.5f);

        assert(bypassedD < fullD && "Bypassing transform and seed stages must reduce total scalar density");
        std::cout << "  [PASS] Test 4: Learn-mode stageMask density attenuation verified.\n";
    }

    std::cout << "[TestEpiSculptVolumetricField] All volumetric field & gradient tests PASSED!\n";
    return 0;
}
