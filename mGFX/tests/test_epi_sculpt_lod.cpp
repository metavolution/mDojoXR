#include "SculptureRenderBridge.h"
#include "SculpturePipeline.h"

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptLOD] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Exact LOD Tier Calculation & Boundary Rules
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureLodConfig config{};
        config.enableDynamicLod = true;
        config.nearDistance = 4.0f;
        config.farDistance = 12.0f;
        config.cullDistance = 25.0f;
        config.lodBias = 1.0f;

        // Near / full range
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(0.0f, config) != epi_sculpt::SculptureLodTier::LOD0_Full) {
            return fail("Distance 0.0 should be LOD0_Full");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(3.99f, config) != epi_sculpt::SculptureLodTier::LOD0_Full) {
            return fail("Distance 3.99 should be LOD0_Full");
        }

        // Medium range
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(4.0f, config) != epi_sculpt::SculptureLodTier::LOD1_Medium) {
            return fail("Distance 4.0 should be LOD1_Medium");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(11.99f, config) != epi_sculpt::SculptureLodTier::LOD1_Medium) {
            return fail("Distance 11.99 should be LOD1_Medium");
        }

        // Low range
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(12.0f, config) != epi_sculpt::SculptureLodTier::LOD2_Low) {
            return fail("Distance 12.0 should be LOD2_Low");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(24.99f, config) != epi_sculpt::SculptureLodTier::LOD2_Low) {
            return fail("Distance 24.99 should be LOD2_Low");
        }

        // Culled range
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(25.0f, config) != epi_sculpt::SculptureLodTier::LOD_Culled) {
            return fail("Distance 25.0 should be LOD_Culled");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(100.0f, config) != epi_sculpt::SculptureLodTier::LOD_Culled) {
            return fail("Distance 100.0 should be LOD_Culled");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Distance Scaling with lodBias
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureLodConfig config{};
        config.enableDynamicLod = true;
        config.nearDistance = 4.0f;
        config.farDistance = 12.0f;
        config.cullDistance = 25.0f;
        config.lodBias = 2.0f; // Scale all thresholds by 2x (near=8, far=24, cull=50)

        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(7.5f, config) != epi_sculpt::SculptureLodTier::LOD0_Full) {
            return fail("With 2x lodBias, distance 7.5 should be LOD0_Full");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(15.0f, config) != epi_sculpt::SculptureLodTier::LOD1_Medium) {
            return fail("With 2x lodBias, distance 15.0 should be LOD1_Medium");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(30.0f, config) != epi_sculpt::SculptureLodTier::LOD2_Low) {
            return fail("With 2x lodBias, distance 30.0 should be LOD2_Low");
        }
        if (epi_sculpt::SculptureRenderBridge::calculateLodTier(55.0f, config) != epi_sculpt::SculptureLodTier::LOD_Culled) {
            return fail("With 2x lodBias, distance 55.0 should be LOD_Culled");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Batch Rebuilding & Partitioning with Dynamic LOD
    // -------------------------------------------------------------------------
    {
        epi_sculpt::gpu_abi::PackedSculptureSnapshot snapshot{};
        snapshot.frame.generation = 42U;
        snapshot.activeInstanceCount = 7U;

        // Sample 0: at (0, 0, -2) -> dist 2 from origin -> LOD0
        snapshot.samples[0].positionRadius = {0.0f, 0.0f, -2.0f, 0.5f};
        snapshot.samples[0].colorTint = {1.0f, 0.0f, 0.0f, 0.0f};

        // Sample 2: at (0, 6, 0) -> dist 6 from origin -> LOD1
        snapshot.samples[1].positionRadius = {0.0f, 0.0f, 0.0f, -1.0f}; 
        snapshot.samples[3].positionRadius = {0.0f, 0.0f, 0.0f, -1.0f}; 
        snapshot.samples[2].positionRadius = {0.0f, 6.0f, 0.0f, 0.5f};
        snapshot.samples[2].colorTint = {0.0f, 1.0f, 0.0f, 1.0f};

        // Sample 4: at (0, 0, 15) -> dist 15 from origin -> LOD2 (stride 4)
        snapshot.samples[4].positionRadius = {0.0f, 0.0f, 15.0f, 0.5f};
        snapshot.samples[4].colorTint = {0.0f, 0.0f, 1.0f, 2.0f};

        // Sample 5: at (0, 0, 30) -> dist 30 from origin -> LOD_Culled
        snapshot.samples[5].positionRadius = {0.0f, 0.0f, 30.0f, 0.5f};
        snapshot.samples[5].colorTint = {1.0f, 1.0f, 0.0f, 0.0f};

        // Sample 6: invalid radius (-0.5f) -> Dropped
        snapshot.samples[6].positionRadius = {0.0f, 0.0f, 0.0f, -0.5f};
        snapshot.samples[6].colorTint = {1.0f, 1.0f, 1.0f, 0.0f};

        epi_sculpt::SculptureRenderBridge bridge;
        epi_sculpt::InstanceFilterOptions options;
        const mgfx::math::vec3 camPos(0.0f, 0.0f, 0.0f);
        options.cameraPosition = &camPos;
        options.lodConfig.enableDynamicLod = true;
        options.lodConfig.nearDistance = 4.0f;
        options.lodConfig.farDistance = 12.0f;
        options.lodConfig.cullDistance = 25.0f;

        bridge.rebuild(&snapshot, options);

        if (bridge.instanceCount() != 3U) {
            std::printf("DEBUG: instanceCount = %u, culled = %u, dropped = %u\n", bridge.instanceCount(), bridge.culledSampleCount(), bridge.droppedSampleCount());
            const auto& stats = bridge.lodStats();
            std::printf("DEBUG: LOD0 = %u, LOD1 = %u, LOD2 = %u\n", stats.lod0Count, stats.lod1Count, stats.lod2Count);
            return fail("Expected 3 retained instances after LOD filtering");
        }
        if (bridge.culledSampleCount() != 1U) {
            return fail("Expected 1 culled sample due to distance > 25.0");
        }
        if (bridge.droppedSampleCount() != 3U) {
            return fail("Expected 3 dropped samples due to negative radius (2 filler + 1 explicit)");
        }

        const auto& stats = bridge.lodStats();
        if (stats.lod0Count != 1U || stats.lod1Count != 1U || stats.lod2Count != 1U || stats.lodCulledCount != 1U) {
            return fail("LOD stats counts do not match expected partitioning (1 LOD0, 1 LOD1, 1 LOD2, 1 Culled)");
        }
        if (stats.totalActive() != 3U) {
            return fail("LOD stats totalActive mismatch");
        }
        if (std::abs(stats.lod0Ratio() - (1.0f / 3.0f)) > 1e-4f) {
            return fail("LOD0 ratio calculation error");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Pipeline LOD Telemetry Integration
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        epi_sculpt::SculpturePipeline pipeline(params);

        epi_sculpt::SculptureLodConfig lodCfg{};
        lodCfg.enableDynamicLod = true;
        lodCfg.nearDistance = 3.0f;
        lodCfg.farDistance = 8.0f;
        lodCfg.cullDistance = 20.0f;

        pipeline.setLodConfig(lodCfg);
        if (!pipeline.lodConfig().enableDynamicLod || pipeline.lodConfig().nearDistance != 3.0f) {
            return fail("Pipeline LOD configuration setter/getter mismatch");
        }

        pipeline.executeFrame(0.5f, 0.0f, 0.016f);
        const auto& pStats = pipeline.stats();

        if (pStats.activeInstances == 0) {
            return fail("Pipeline executeFrame generated 0 active instances");
        }
        if (pStats.lodStats.totalActive() + pStats.lodStats.lodCulledCount != pStats.activeInstances) {
            return fail("Pipeline LOD stats sum does not match total active instances");
        }
    }

    std::printf("[EpiSculptLOD] All LOD tests PASSED successfully.\n");
    return 0;
}
