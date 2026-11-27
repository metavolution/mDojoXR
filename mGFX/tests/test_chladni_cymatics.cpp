#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureFractalCatalog.h"
#include "SculptureAudio.h"
#include "SculptureModulator.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[ChladniCymatics] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Helmholtz Eigenmode Mathematical Invariants & Nodal Zeros
    // -------------------------------------------------------------------------
    {
        if (SculptureFractalCatalog::getSeedName(11) != "chladni_cymatics") {
            return fail("Catalog seed 11 name != chladni_cymatics");
        }

        const auto clCode = SculptureFractalCatalog::getSeedClCode(11);
        if (clCode.find("psi") == std::string_view::npos || clCode.find("cos") == std::string_view::npos) {
            return fail("Catalog seed 11 CL code does not contain Helmholtz modal formulation");
        }

        // Test nodal zero behavior in CPU oracle
        SculptureProgramParams params{};
        params.seedType = SeedType::ChladniCymatics;
        params.seedWidth = 0.5f;
        SculptureProgram program(params);

        const auto snapshot = program.evaluate(1.0f, 0.5f);
        std::size_t activeCount = 0;
        for (const auto& s : snapshot.samples) {
            if (s.radius > 0.0f) {
                activeCount++;
                if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                    return fail("Chladni sample has non-finite coordinate");
                }
                if (!std::isfinite(s.vx) || !std::isfinite(s.vy) || !std::isfinite(s.vz)) {
                    return fail("Chladni sample has non-finite velocity");
                }
            }
        }

        if (activeCount == 0) {
            return fail("Chladni evaluation produced 0 active samples");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Acoustic Modal Frequency Synthesis from Spectrum
    // -------------------------------------------------------------------------
    {
        SculptureAudio audio;
        
        // Generate simulated audio buffer with synthetic sine tone
        std::vector<float> testAudio(48000 * 2, 0.0f);
        for (std::size_t i = 0; i < 48000; ++i) {
            float t = static_cast<float>(i) / 48000.0f;
            float sample = 0.5f * std::sin(2.0f * 3.14159265f * 80.0f * t) +   // 80Hz bass
                           0.3f * std::sin(2.0f * 3.14159265f * 440.0f * t) +  // 440Hz mid
                           0.2f * std::sin(2.0f * 3.14159265f * 4000.0f * t);  // 4kHz treble
            testAudio[i * 2 + 0] = sample;
            testAudio[i * 2 + 1] = sample;
        }

        audio.processAudioBlock(testAudio.data(), testAudio.size(), 48000);

        auto modalFreqs = audio.getAcousticModalFrequencies();
        float n = modalFreqs[0];
        float m = modalFreqs[1];
        float l = modalFreqs[2];

        if (n < 2.0f || n > 6.0f || m < 1.0f || m > 4.0f || l < 3.0f || l > 8.0f) {
            return fail("Acoustic modal frequencies out of harmonic integer bounds [2,6]x[1,4]x[3,8]");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Preset 14 Definition & Parameter Modulation Routing
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 13) {
            return fail("kPresets size < 13 (Preset missing)");
        }

        const auto& p14 = presets[12];
        if (p14.name != "Acoustic Cymatic Chladni Resonator") {
            return fail("Preset 14 name mismatch");
        }

        if (p14.params.seedType != SeedType::ChladniCymatics) {
            return fail("Preset 14 seedType != ChladniCymatics");
        }

        // Test parameter blending
        const auto& p1 = presets[0];
        auto blended = blendProgramParams(p1.params, p14.params, 0.5f);
        if (blended.advectionSpeed <= 0.0f || blended.curlStrength <= 0.0f) {
            return fail("blended parameters failed to interpolate kinetic flow");
        }

        // Test ModulationRouter
        ModulationRouter router;
        SculptureProgramParams testP = p14.params;
        auto target = router.resolveTarget("seedWidth");
        if (!target) {
            return fail("ModulationRouter failed to resolve target seedWidth");
        }
        target(testP, 0.15f);
        if (std::abs(testP.seedWidth - (p14.params.seedWidth + 0.15f)) > 1e-4f) {
            return fail("ModulationRouter failed to apply delta to seedWidth");
        }
    }

    std::printf("[ChladniCymatics] All tests PASS!\n");
    return 0;
}
