#include "SculpturePipeline.h"
#include "SculpturePresets.h"

#include <cstdio>
#include <cmath>
#include <vector>
#include <filesystem>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[Pipeline] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    const auto presets = sculpturePresets();
    if (presets.empty()) {
        return fail("Preset catalog is empty");
    }

    // -------------------------------------------------------------------------
    // Test 1: Initialization, Parameter Reflection & Strategy Switching
    // -------------------------------------------------------------------------
    {
        SculpturePipeline pipeline(presets[0].params);
        if (pipeline.renderStrategy() != RenderStrategy::PointInstances) {
            return fail("Default render strategy is not PointInstances");
        }

        pipeline.setRenderStrategy(RenderStrategy::ReliefChamber);
        if (pipeline.renderStrategy() != RenderStrategy::ReliefChamber) {
            return fail("Failed to set render strategy to ReliefChamber");
        }

        pipeline.cycleRenderStrategy();
        if (pipeline.renderStrategy() != RenderStrategy::PointInstances) {
            return fail("cycleRenderStrategy did not advance to PointInstances");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Frame Execution Across Active Render Strategies
    // -------------------------------------------------------------------------
    {
        SculpturePipeline pipeline(presets[15].params); // Preset 16: Chaos Nexus

        // Mode 0: Point Instances
        pipeline.setRenderStrategy(RenderStrategy::PointInstances);
        pipeline.executeFrame(0.5f, 0.5f, 0.016f);
        const auto& snap = pipeline.currentSnapshot();
        if (snap.samples.empty()) {
            return fail("PointInstances strategy produced empty snapshot");
        }
        if (pipeline.stats().activeInstances == 0) {
            return fail("PointInstances active instance count == 0");
        }

        // Test Spatial Audio Feature Extraction & Synthesis
        const auto& audioFeat = pipeline.audioFeatures();
        if (audioFeat.activeCount == 0) {
            return fail("Pipeline failed to extract audio features from frame snapshot");
        }
        std::vector<float> audioSamples(512 * 2, 0.0f);
        pipeline.generateAudioBlock(audioSamples.data(), 512, 48000);
        if (std::abs(audioSamples[0]) > 1.0f) {
            return fail("generateAudioBlock produced invalid sample value");
        }

        // Test Live Audio Signal Context & Spectrum Routing Integration
        pipeline.setAudioSpectrum(0.85f, 0.65f, 0.45f, 0.35f, 0.75f);
        if (std::abs(pipeline.audioContext().bass - 0.65f) > 1e-4f ||
            std::abs(pipeline.audioContext().mid - 0.45f) > 1e-4f ||
            std::abs(pipeline.audioContext().spectralFlux - 0.75f) > 1e-4f) {
            return fail("Pipeline audioContext spectrum mismatch");
        }
        pipeline.executeFrame(0.6f, 0.5f, 0.016f);
        if (std::abs(pipeline.params().audioSpectrum[0] - 0.65f) > 1e-4f ||
            std::abs(pipeline.params().audioSpectrum[1] - 0.45f) > 1e-4f) {
            return fail("Pipeline params audioSpectrum failed to mirror active audio context");
        }

        // Mode 1: Relief Chamber
        pipeline.setRenderStrategy(RenderStrategy::ReliefChamber);
        pipeline.executeFrame(0.5f, 0.5f, 0.016f);
        if (pipeline.stats().activeInstances == 0) {
            return fail("ReliefChamber active instance count == 0");
        }
    }

    std::printf("[Pipeline] All checks PASSED.\n");
    return 0;
}
