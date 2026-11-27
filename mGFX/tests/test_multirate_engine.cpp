#include "../3dEpiSculpTMorph/SculptureMultirateEngine.h"
#include <cassert>
#include <cmath>
#include <iostream>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestMultirateEngine] Starting variable-rate multirate execution verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Trilinear Interpolation Accuracy Across Grids
    // -------------------------------------------------------------------------
    {
        VoxelGrid3D<float, kQuarterGridDim> quarterGrid{};
        constexpr float invQuarter = 1.0f / static_cast<float>(kQuarterGridDim - 1);

        for (std::size_t z = 0; z < kQuarterGridDim; ++z) {
            float pz = static_cast<float>(z) * invQuarter;
            for (std::size_t y = 0; y < kQuarterGridDim; ++y) {
                float py = static_cast<float>(y) * invQuarter;
                for (std::size_t x = 0; x < kQuarterGridDim; ++x) {
                    float px = static_cast<float>(x) * invQuarter;
                    quarterGrid.at(x, y, z) = px + 2.0f * py + 3.0f * pz; // Linear 3D field
                }
            }
        }

        VoxelGrid3D<float, kFullGridDim> fullGrid{};
        SculptureMultirateEngine::upsampleGrid<kQuarterGridDim, kFullGridDim>(quarterGrid, fullGrid);

        constexpr float invFull = 1.0f / static_cast<float>(kFullGridDim - 1);
        for (std::size_t z = 0; z < kFullGridDim; ++z) {
            float pz = static_cast<float>(z) * invFull;
            for (std::size_t y = 0; y < kFullGridDim; ++y) {
                float py = static_cast<float>(y) * invFull;
                for (std::size_t x = 0; x < kFullGridDim; ++x) {
                    float px = static_cast<float>(x) * invFull;
                    float expected = px + 2.0f * py + 3.0f * pz;
                    float actual = fullGrid.at(x, y, z);
                    assert(std::abs(actual - expected) < 1e-4f && "Trilinear reconstruction must be exact for linear field");
                }
            }
        }

        std::cout << "  [PASS] Trilinear upsampling reconstruction exactness verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Multirate Seed Evaluation & Voxel Savings
    // -------------------------------------------------------------------------
    {
        MultirateConfig config{};
        config.seedDecimationCadence = 1;
        SculptureMultirateEngine engine(config);

        SculptureProgramParams params{};
        params.auxiliaryResolutionScale = StageResolutionScale::Half;
        params.seedType = SeedType::WaveRing;
        params.seedAlpha = 0.8f;
        params.seedWidth = 0.5f;

        VoxelGrid3D<float, kFullGridDim> fullGrid{};
        engine.executeMultirateSeedStage(params, 1.0f, 0, fullGrid);

        const auto& stats = engine.stats();
        assert(stats.totalVoxelsSaved > 0 && "Half-resolution execution must save voxels");
        assert(stats.effectiveCompressionRatio > 1.0f && "Effective compression ratio must be > 1.0");

        // Verify outputs are finite and non-negative
        for (float val : fullGrid.data) {
            assert(std::isfinite(val) && "Seed voxel must be finite");
            assert(val >= 0.0f && "Seed voxel must be non-negative");
        }

        std::cout << "  [PASS] Multirate seed stage voxel savings verified (saved " 
                  << stats.totalVoxelsSaved << " voxels).\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Multirate Atmosphere Stage Evaluation
    // -------------------------------------------------------------------------
    {
        SculptureMultirateEngine engine{};
        SculptureProgramParams params{};
        params.volumetricDensityScale = 1.25f;

        VoxelGrid3D<float, kFullGridDim> fogGrid{};
        engine.executeMultirateAtmosphereStage(params, 2.0f, 0, fogGrid);

        float maxFog = 0.0f;
        for (float val : fogGrid.data) {
            assert(std::isfinite(val) && "Fog voxel must be finite");
            if (val > maxFog) maxFog = val;
        }
        assert(maxFog > 0.0f && "Max fog density must be positive");

        std::cout << "  [PASS] Multirate volumetric atmosphere stage verified.\n";
    }

    std::cout << "[TestMultirateEngine] ALL 3 MULTIRATE VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}
