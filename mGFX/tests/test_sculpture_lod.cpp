#include "SculptureLodEngine.h"
#include "SculpturePipeline.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

void test_lod_engine_metric_evaluation() {
    std::cout << "[TestLODEngine] Testing LOD distance metric evaluation..." << std::endl;

    epi_sculpt::SculptureLodConfig cfg{};
    cfg.enableDynamicLod = true;
    cfg.nearDistance = 4.0f;
    cfg.farDistance = 12.0f;
    cfg.cullDistance = 25.0f;
    cfg.lodBias = 1.0f;

    epi_sculpt::SculptureBoundingVolume bounds{};
    bounds.center = {0.0f, 0.0f, 0.0f};
    bounds.boundingRadius = 2.0f;
    bounds.valid = true;

    // 1. Near: Camera at (0, 0, 2) -> distance 2.0 -> LOD0_Full
    const auto lodNear = epi_sculpt::SculptureLodEngine::evaluateLod(bounds, {0.0f, 0.0f, 2.0f}, cfg);
    assert(lodNear.tier == epi_sculpt::SculptureLodTier::LOD0_Full);
    assert(lodNear.sampleStride == 1U);
    assert(std::abs(lodNear.radiusCompScale - 1.0f) < 1e-4f);
    assert(lodNear.isVisible);

    // 2. Medium: Camera at (0, 0, 6) -> distance 6.0 -> LOD1_Medium
    const auto lodMed = epi_sculpt::SculptureLodEngine::evaluateLod(bounds, {0.0f, 0.0f, 6.0f}, cfg);
    assert(lodMed.tier == epi_sculpt::SculptureLodTier::LOD1_Medium);
    assert(lodMed.sampleStride == 2U);
    assert(std::abs(lodMed.radiusCompScale - 1.41421356f) < 1e-4f);
    assert(lodMed.isVisible);

    // 3. Far: Camera at (0, 0, 16) -> distance 16.0 -> LOD2_Low
    const auto lodFar = epi_sculpt::SculptureLodEngine::evaluateLod(bounds, {0.0f, 0.0f, 16.0f}, cfg);
    assert(lodFar.tier == epi_sculpt::SculptureLodTier::LOD2_Low);
    assert(lodFar.sampleStride == 4U);
    assert(std::abs(lodFar.radiusCompScale - 2.0f) < 1e-4f);
    assert(lodFar.isVisible);

    // 4. Culled: Camera at (0, 0, 30) -> distance 30.0 -> LOD_Culled
    const auto lodCulled = epi_sculpt::SculptureLodEngine::evaluateLod(bounds, {0.0f, 0.0f, 30.0f}, cfg);
    assert(lodCulled.tier == epi_sculpt::SculptureLodTier::LOD_Culled);
    assert(lodCulled.sampleStride == 0U);
    assert(!lodCulled.isVisible);

    std::cout << "  [PASS] LOD tier classification across all 4 distance bands verified." << std::endl;
}

void test_density_preserving_sample_decimation() {
    std::cout << "[TestLODEngine] Testing density-preserving sample decimation..." << std::endl;

    std::vector<epi_sculpt::SculptureSample> samples(1000);
    const float baseRadius = 0.1f;
    for (std::size_t i = 0; i < 1000; ++i) {
        samples[i].x = static_cast<float>(i) * 0.01f;
        samples[i].radius = baseRadius;
    }

    // Initial total cross-sectional area: 1000 * pi * r^2
    const double initialArea = 1000.0 * 3.141592653589793 * (baseRadius * baseRadius);

    // LOD1 Decimation (stride 2)
    epi_sculpt::LodEvaluationResult lod1{};
    lod1.tier = epi_sculpt::SculptureLodTier::LOD1_Medium;
    lod1.sampleStride = 2U;
    lod1.radiusCompScale = std::sqrt(2.0f);
    lod1.isVisible = true;

    const auto decimated1 = epi_sculpt::SculptureLodEngine::decimateSamples(samples, lod1);
    assert(decimated1.size() == 500);
    double area1 = 0.0;
    for (const auto& s : decimated1) {
        area1 += 3.141592653589793 * (s.radius * s.radius);
    }
    assert(std::abs(area1 - initialArea) < 1e-3);

    // LOD2 Decimation (stride 4)
    epi_sculpt::LodEvaluationResult lod2{};
    lod2.tier = epi_sculpt::SculptureLodTier::LOD2_Low;
    lod2.sampleStride = 4U;
    lod2.radiusCompScale = 2.0f;
    lod2.isVisible = true;

    const auto decimated2 = epi_sculpt::SculptureLodEngine::decimateSamples(samples, lod2);
    assert(decimated2.size() == 250);
    double area2 = 0.0;
    for (const auto& s : decimated2) {
        area2 += 3.141592653589793 * (s.radius * s.radius);
    }
    assert(std::abs(area2 - initialArea) < 1e-3);

    std::cout << "  [PASS] Conservation of optical cross-sectional area under decimation verified." << std::endl;
}

void test_adaptive_isosurface_and_raymarch_scaling() {
    std::cout << "[TestLODEngine] Testing adaptive isosurface grid and raymarch step scaling..." << std::endl;

    const std::uint32_t baseRes = 32;
    assert(epi_sculpt::SculptureLodEngine::calculateAdaptiveIsosurfaceResolution(baseRes, epi_sculpt::SculptureLodTier::LOD0_Full) == 32);
    assert(epi_sculpt::SculptureLodEngine::calculateAdaptiveIsosurfaceResolution(baseRes, epi_sculpt::SculptureLodTier::LOD1_Medium) == 24);
    assert(epi_sculpt::SculptureLodEngine::calculateAdaptiveIsosurfaceResolution(baseRes, epi_sculpt::SculptureLodTier::LOD2_Low) == 16);
    assert(epi_sculpt::SculptureLodEngine::calculateAdaptiveIsosurfaceResolution(baseRes, epi_sculpt::SculptureLodTier::LOD_Culled) == 0);

    epi_sculpt::SculptureRaymarchConfig rmCfg{};
    rmCfg.maxSteps = 128;
    rmCfg.volumetricSteps = 32;

    const auto rmMed = epi_sculpt::SculptureLodEngine::calculateAdaptiveRaymarchConfig(rmCfg, epi_sculpt::SculptureLodTier::LOD1_Medium);
    assert(rmMed.maxSteps == 64);
    assert(rmMed.volumetricSteps == 16);

    const auto rmLow = epi_sculpt::SculptureLodEngine::calculateAdaptiveRaymarchConfig(rmCfg, epi_sculpt::SculptureLodTier::LOD2_Low);
    assert(rmLow.maxSteps == 32);
    assert(rmLow.volumetricSteps == 8);

    const auto rmCulled = epi_sculpt::SculptureLodEngine::calculateAdaptiveRaymarchConfig(rmCfg, epi_sculpt::SculptureLodTier::LOD_Culled);
    assert(rmCulled.maxSteps == 0);
    assert(rmCulled.volumetricSteps == 0);

    std::cout << "  [PASS] Adaptive Isosurface grid & raymarch step decimation verified." << std::endl;
}

void test_pipeline_lod_view_integration() {
    std::cout << "[TestLODEngine] Testing SculpturePipeline dynamic LOD camera view integration..." << std::endl;

    epi_sculpt::SculpturePipeline pipeline;
    epi_sculpt::SculptureLodConfig cfg{};
    cfg.enableDynamicLod = true;
    cfg.nearDistance = 4.0f;
    cfg.farDistance = 10.0f;
    cfg.cullDistance = 25.0f;
    pipeline.setLodConfig(cfg);

    // 1. Near View: (0, 0, 2) -> LOD0
    pipeline.executeFrameWithView(0.0f, 0.0f, 0.016f, {0.0f, 0.0f, 2.0f});
    assert(pipeline.currentLod().tier == epi_sculpt::SculptureLodTier::LOD0_Full);
    const std::size_t fullInstances = pipeline.stats().activeInstances;
    assert(fullInstances > 10000);

    // 2. Medium View: (0, 0, 6) -> LOD1 (half instances)
    pipeline.executeFrameWithView(0.0f, 0.0f, 0.016f, {0.0f, 0.0f, 6.0f});
    assert(pipeline.currentLod().tier == epi_sculpt::SculptureLodTier::LOD1_Medium);
    assert(pipeline.stats().activeInstances == fullInstances / 2);

    // 3. Far View: (0, 0, 15) -> LOD2 (quarter instances)
    pipeline.executeFrameWithView(0.0f, 0.0f, 0.016f, {0.0f, 0.0f, 15.0f});
    assert(pipeline.currentLod().tier == epi_sculpt::SculptureLodTier::LOD2_Low);
    assert(pipeline.stats().activeInstances == fullInstances / 4);

    // 4. Culled View: (0, 0, 35) -> LOD_Culled (zero instances)
    pipeline.executeFrameWithView(0.0f, 0.0f, 0.016f, {0.0f, 0.0f, 35.0f});
    assert(pipeline.currentLod().tier == epi_sculpt::SculptureLodTier::LOD_Culled);
    assert(pipeline.stats().activeInstances == 0);

    std::cout << "  [PASS] Pipeline dynamic LOD view-distance scaling verified across all tiers." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - DYNAMIC DISTANCE-ADAPTIVE LOD VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_lod_engine_metric_evaluation();
    test_density_preserving_sample_decimation();
    test_adaptive_isosurface_and_raymarch_scaling();
    test_pipeline_lod_view_integration();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL LOD CHECKS PASSED (100%)" << std::endl;
    std::cout << "========================================================" << std::endl;

    return 0;
}
