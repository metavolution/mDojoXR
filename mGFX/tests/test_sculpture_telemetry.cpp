#include "../3dEpiSculpTMorph/SculptureTelemetry.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

using namespace epi_sculpt;

namespace {

void assertFloatGreaterThan(float actual, float threshold, const std::string& name) {
    if (actual <= threshold) {
        std::cerr << "[FAIL] Metric " << name << " expected > " << threshold 
                  << ", got " << actual << "\n";
        assert(false);
    }
}

void assertFloatEqual(float actual, float expected, float eps, const std::string& name) {
    if (std::abs(actual - expected) > eps) {
        std::cerr << "[FAIL] Mismatch for " << name 
                  << ": expected " << expected << ", got " << actual 
                  << " (diff = " << std::abs(actual - expected) << ")\n";
        assert(false);
    }
}

} // namespace

int main() {
    std::cout << "[TestSculptureTelemetry] Starting 6-stage telemetry probe verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Stage Isolation Verification (Stage Mask Selectivity)
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.pre = ComplexAffine{1.20f, 0.10f, 0.0f, 0.0f};
        params.post = ComplexAffine{0.90f, -0.05f, 0.0f, 0.0f};
        params.inner = InnerMap::Sinh;
        params.seedAlpha = 0.45f;
        params.seedWidth = 0.60f;
        params.hueRotation = 0.25f;

        SculptureProgram program(params);
        auto snapshot = program.evaluate(1.0f, 0.0f);

        // Test Stage 1 Only (0x01)
        params.stageMask = 0x01;
        auto telStage1 = SculptureTelemetryProbe::extract(params, snapshot, 1.0f);
        assertFloatGreaterThan(telStage1.transform.contractionRatio, 0.0f, "Stage1 contractionRatio");
        assertFloatEqual(telStage1.reduction.foldFraction, 0.0f, 1e-6f, "Stage1 disabled reduction foldFraction");
        assertFloatEqual(telStage1.color.meanHueShift, 0.0f, 1e-6f, "Stage1 disabled color hueShift");
        assertFloatEqual(telStage1.seed.injectionPower, 0.0f, 1e-6f, "Stage1 disabled seed injection");

        // Test Stage 5 Only (0x10)
        params.stageMask = 0x10;
        auto telStage5 = SculptureTelemetryProbe::extract(params, snapshot, 1.0f);
        assertFloatEqual(telStage5.transform.contractionRatio, 0.0f, 1e-6f, "Stage5 disabled transform contraction");
        assertFloatGreaterThan(telStage5.seed.injectionPower, 0.0f, "Stage5 seed injectionPower");
        assertFloatGreaterThan(telStage5.seed.activeCoverage, 0.0f, "Stage5 seed activeCoverage");

        std::cout << "  [PASS] Stage isolation & selectivity verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Full 6-Stage Telemetry Across Canonical Presets
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        assert(!presets.empty() && "Preset catalog must not be empty");

        for (std::size_t i = 0; i < std::min<std::size_t>(5, presets.size()); ++i) {
            const auto& preset = presets[i];
            SculptureProgram program(preset.params);
            auto snapshot = program.evaluate(2.5f, 0.0f);

            auto tel = SculptureTelemetryProbe::extract(preset.params, snapshot, 2.5f);
            
            assert(tel.activeStageMask == preset.params.stageMask);
            assertFloatGreaterThan(tel.transform.contractionRatio, 0.0f, std::string(preset.name) + " contractionRatio");
            assert(tel.blend.finiteSampleCount == kSampleCount && "All 16k samples must be finite");
            assertFloatGreaterThan(tel.blend.snapshotRadius, 0.0f, std::string(preset.name) + " snapshotRadius");
            assertFloatGreaterThan(tel.reduction.meanFoldedRadius, 0.0f, std::string(preset.name) + " meanFoldedRadius");
            
            // Multirate and LOD consistency assertions
            assert(tel.multirate.seedScale == preset.params.auxiliaryResolutionScale);
            assert(tel.multirate.seedDivisor >= 1U && tel.multirate.seedDivisor <= 8U);
            assert(tel.multirate.auxiliaryVoxelDimension > 0U && tel.multirate.auxiliaryVoxelDimension <= 50U);
            assertFloatGreaterThan(tel.multirate.effectiveCompressionRatio, 0.0f, "multirate compressionRatio");
            assertFloatEqual(tel.lod.lod0Ratio + tel.lod.lod1Ratio + tel.lod.lod2Ratio, 1.0f, 1e-4f, "LOD ratio sum == 1.0");

            // Performance constraint check: Probe execution must be bounded (< 5000 us)
            assert(tel.probeExecutionTimeUs < 5000.0f && "Telemetry probe execution time must be bounded");
        }

        std::cout << "  [PASS] Full 6-stage telemetry across canonical presets.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Formatting & Diagnostics Output
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.stageMask = 0x3F;
        params.auxiliaryResolutionScale = StageResolutionScale::Half;
        SculptureProgram program(params);
        auto snapshot = program.evaluate(0.5f, 0.0f);

        auto tel = SculptureTelemetryProbe::extract(params, snapshot, 0.5f);
        assert(tel.multirate.seedDivisor == 2U);
        assert(tel.multirate.auxiliaryVoxelDimension == 25U);
        assertFloatEqual(tel.multirate.effectiveCompressionRatio, 8.0f, 1e-3f, "Half scale compression ratio == 8.0");

        std::string summary = SculptureTelemetryProbe::formatSummary(tel);
        assert(!summary.empty() && "Formatted summary must not be empty");
        assert(summary.find("Transform") != std::string::npos);
        assert(summary.find("Reduction") != std::string::npos);
        assert(summary.find("Blend") != std::string::npos);
        assert(summary.find("Multirate") != std::string::npos);
        assert(summary.find("LOD Stats") != std::string::npos);

        std::cout << "  [PASS] Formatted telemetry diagnostics summary:\n" << summary << "\n";
    }

    std::cout << "[TestSculptureTelemetry] ALL 3 TELEMETRY VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}
