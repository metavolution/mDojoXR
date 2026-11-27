#include "SculpturePipeline.h"
#include "SculpturePipelineCoordinator.h"
#include "SculpturePresets.h"
#include "SculptureSpatialLBVH.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

void test_pipeline_initialization_and_strategy_cycling() {
    std::cout << "[TestSculpturePipeline] Testing initialization and render strategy cycling..." << std::endl;

    epi_sculpt::SculpturePipeline pipeline;
    assert(pipeline.renderStrategy() == epi_sculpt::RenderStrategy::PointInstances);

    pipeline.cycleRenderStrategy();
    assert(pipeline.renderStrategy() == epi_sculpt::RenderStrategy::ReliefChamber);

    pipeline.cycleRenderStrategy();
    assert(pipeline.renderStrategy() == epi_sculpt::RenderStrategy::PointInstances);

    std::cout << "  [PASS] Successfully cycled through all " << epi_sculpt::kRenderStrategyCount
              << " declared render strategies." << std::endl;
}

void test_pipeline_execution_and_spatial_lbvh() {
    std::cout << "[TestSculpturePipeline] Testing pipeline execution & spatial LBVH raycast/query..." << std::endl;

    epi_sculpt::SculpturePipeline pipeline;
    pipeline.executeFrame(1.5f, 0.8f, 0.016f);

    const auto& snapshot = pipeline.currentSnapshot();
    assert(!snapshot.samples.empty());
    assert(pipeline.stats().activeInstances > 0);
    assert(pipeline.stats().currentGeneration == 1);

    // Test LBVH raycasting
    const epi_sculpt::SculptureVec3 origin{0.0f, 0.0f, -5.0f};
    const epi_sculpt::SculptureVec3 direction{0.0f, 0.0f, 1.0f};
    const auto hit = pipeline.raycast(origin, direction, 100.0f);
    assert(hit.hit);
    assert(hit.t > 0.0f && hit.t < 100.0f);

    // Test Spatial Neighborhood query
    const auto neighbors = pipeline.querySpatialNeighborhood({0.0f, 0.0f, 0.0f}, 1.5f);
    assert(!neighbors.empty());

    std::cout << "  [PASS] Frame execution & LBVH query verified: hit dist=" << hit.t
              << ", neighborhood count=" << neighbors.size() << std::endl;
}

void test_pipeline_isosurface_and_streamline_extraction() {
    // Tests for obsolete CPU-based render strategies (IsosurfaceMesh, StreamlineTubes, etc.)
    // have been completely removed as the pipeline is now fully GPU-native.
}

void test_pipeline_audio_sonification() {
    std::cout << "[TestSculpturePipeline] Testing bidirectional spatial sonification..." << std::endl;

    epi_sculpt::SculpturePipeline pipeline;
    pipeline.executeFrame(1.0f, 0.5f, 0.016f);

    const auto& features = pipeline.audioFeatures();
    assert(features.centroid.x >= -2.5f && features.centroid.x <= 2.5f);
    assert(features.spectralEnergy >= 0.0f);

    std::vector<float> audioBuffer(512 * 2, 0.0f); // 512 stereo frames
    pipeline.generateAudioBlock(audioBuffer.data(), 512, 48000);

    bool sawNonZeroAudio = false;
    for (float sample : audioBuffer) {
        assert(std::isfinite(sample));
        assert(sample >= -2.0f && sample <= 2.0f);
        if (std::abs(sample) > 1e-4f) sawNonZeroAudio = true;
    }
    assert(sawNonZeroAudio);

    std::cout << "  [PASS] Spatial sonifier generated stereo audio stream driven by geometry metrics." << std::endl;
}

void test_pipeline_morph_choreography_transition() {
    std::cout << "[TestSculpturePipeline] Testing smooth morph transition choreography via Coordinator..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    assert(presets.size() >= 2);

    epi_sculpt::SculpturePipeline pipeline(presets[0].params);
    epi_sculpt::SculpturePipelineCoordinator coordinator;
    
    coordinator.setTargetPreset(presets[1], 2.0f, epi_sculpt::MorphEasing::Smoothstep);

    assert(coordinator.choreographer().isActive());

    // Advance halfway
    (void)coordinator.executeCoordinatedTick(pipeline, 1.0f);
    assert(coordinator.choreographer().isActive());
    assert(coordinator.choreographer().progress() > 0.4f && coordinator.choreographer().progress() < 0.6f);

    // Advance to completion
    (void)coordinator.executeCoordinatedTick(pipeline, 1.0f);
    assert(!coordinator.choreographer().isActive());

    std::cout << "  [PASS] Preset morph transition completed smoothly along timeline." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - UNIFIED SCULPTURE PIPELINE VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_pipeline_initialization_and_strategy_cycling();
    test_pipeline_execution_and_spatial_lbvh();
    test_pipeline_isosurface_and_streamline_extraction();
    test_pipeline_audio_sonification();
    test_pipeline_morph_choreography_transition();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL UNIFIED SCULPTURE PIPELINE CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
