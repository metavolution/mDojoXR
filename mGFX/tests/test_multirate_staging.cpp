#include "SculptureProgram.h"
#include "SculptureSerializer.h"
#include "SculptureParameterRegistry.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[MultirateStaging] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Auxiliary Voxel Grid Dimension Resolution Mapping
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::StageResolutionScale;
        using epi_sculpt::SculptureProgram;

        if (SculptureProgram::getAuxiliaryVoxelGridDimension(StageResolutionScale::Full) != 50U) {
            return fail("Full grid dimension != 50");
        }
        if (SculptureProgram::getAuxiliaryVoxelGridDimension(StageResolutionScale::Half) != 25U) {
            return fail("Half grid dimension != 25");
        }
        if (SculptureProgram::getAuxiliaryVoxelGridDimension(StageResolutionScale::Quarter) != 12U) {
            return fail("Quarter grid dimension != 12");
        }
        if (SculptureProgram::getAuxiliaryVoxelGridDimension(StageResolutionScale::Eighth) != 6U) {
            return fail("Eighth grid dimension != 6");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Variable-Rate Evaluation & Memory Footprint Scaling
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::StageResolutionScale;
        using epi_sculpt::SculptureProgramParams;
        using epi_sculpt::SculptureProgram;

        SculptureProgramParams paramsFull{};
        paramsFull.outputMode = 1;
        paramsFull.outputModeB = 1;
        paramsFull.auxiliaryResolutionScale = StageResolutionScale::Full;
        SculptureProgram progFull(paramsFull);
        const auto snapFull = progFull.evaluate(1.0f, 0.5f);

        if (snapFull.spatialBuffer.size() != 125000U) {
            return fail("Full snapshot spatialBuffer size != 125,000");
        }

        SculptureProgramParams paramsHalf = paramsFull;
        paramsHalf.auxiliaryResolutionScale = StageResolutionScale::Half;
        SculptureProgram progHalf(paramsHalf);
        const auto snapHalf = progHalf.evaluate(1.0f, 0.5f);

        if (snapHalf.spatialBuffer.size() != 15625U) { // 25^3
            return fail("Half snapshot spatialBuffer size != 15,625");
        }

        SculptureProgramParams paramsQuarter = paramsFull;
        paramsQuarter.auxiliaryResolutionScale = StageResolutionScale::Quarter;
        SculptureProgram progQuarter(paramsQuarter);
        const auto snapQuarter = progQuarter.evaluate(1.0f, 0.5f);

        if (snapQuarter.spatialBuffer.size() != 1728U) { // 12^3
            return fail("Quarter snapshot spatialBuffer size != 1,728");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Trilinear Sampling Across Arbitrary Grid Dimensions
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::SculptureProgram;
        using epi_sculpt::SculptureVec3;

        // Construct synthetic linear field f(x, y, z) = x + 2y + 3z on a 25^3 grid
        const std::uint32_t N = 25U;
        std::vector<float> grid25(N * N * N, 0.0f);
        for (std::uint32_t z = 0; z < N; ++z) {
            for (std::uint32_t y = 0; y < N; ++y) {
                for (std::uint32_t x = 0; x < N; ++x) {
                    const float nx = static_cast<float>(x) / static_cast<float>(N - 1);
                    const float ny = static_cast<float>(y) / static_cast<float>(N - 1);
                    const float nz = static_cast<float>(z) / static_cast<float>(N - 1);
                    grid25[x + y * N + z * N * N] = nx + 2.0f * ny + 3.0f * nz;
                }
            }
        }

        // Sample at normPos = (0.25, 0.50, 0.75)
        const SculptureVec3 queryPos{0.25f, 0.50f, 0.75f};
        const float sampled = SculptureProgram::trilinearSampleVoxelBuffer(grid25, queryPos);
        const float expected = 0.25f + 2.0f * 0.50f + 3.0f * 0.75f; // 0.25 + 1.0 + 2.25 = 3.50

        if (std::abs(sampled - expected) > 1.0e-4f) {
            return fail("Trilinear continuous grid sampler deviated from exact linear field expectation");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Density Field Coupling with Multirate Grid
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::StageResolutionScale;
        using epi_sculpt::SculptureProgramParams;
        using epi_sculpt::SculptureProgram;
        using epi_sculpt::SculptureVec3;

        SculptureProgramParams params{};
        params.outputMode = 1;
        params.outputModeB = 1;
        params.auxiliaryResolutionScale = StageResolutionScale::Half;

        SculptureProgram prog(params);
        const auto snap = prog.evaluate(1.0f, 0.5f);

        const SculptureVec3 testPos{0.0f, 0.2f, -0.1f};
        const float density = prog.sampleDensityField(testPos, 1.0f, 0.5f, snap.spatialBuffer);

        if (std::isnan(density) || std::isinf(density) || density < 0.0f) {
            return fail("sampleDensityField produced invalid density with multirate grid");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Serialization Roundtrip of StageResolutionScale
    // -------------------------------------------------------------------------
    {
        using epi_sculpt::StageResolutionScale;
        using epi_sculpt::SculptureProgramParams;
        using epi_sculpt::SculptureSerializer;

        SculptureProgramParams original{};
        original.auxiliaryResolutionScale = StageResolutionScale::Quarter;

        const std::string serialized = SculptureSerializer::serialize(original);
        const auto deserialized = SculptureSerializer::deserialize(serialized);

        if (!deserialized.has_value()) {
            return fail("SculptureSerializer failed to deserialize multirate params");
        }

        if (deserialized->auxiliaryResolutionScale != StageResolutionScale::Quarter) {
            return fail("auxiliaryResolutionScale corrupted on serialization roundtrip");
        }
    }

    std::printf("[MultirateStaging] PASS: Multirate variable-resolution grid scaling, trilinear interpolation, density coupling, and serialization validated.\n");
    return 0;
}
