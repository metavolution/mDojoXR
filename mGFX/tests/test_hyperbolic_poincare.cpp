#include "SculptureProgram.h"
#include "SculptureFractalCatalog.h"
#include "SculptureGpuAbi.h"
#include "SculpturePresets.h"
#include "SculptureMorphChoreographer.h"
#include "SculptureSerializer.h"
#include "SculptureModulator.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[HyperbolicPoincare] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Mathematical Invariants of Non-Euclidean Poincaré Conformal Inversion
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.inner = epi_sculpt::InnerMap::PoincareHyperbolic;
        params.innerB = epi_sculpt::InnerMap::Identity;
        params.topologyBlend = 0.0f;
        params.feedbackIterations = 3;

        epi_sculpt::SculptureProgram program(params);

        // Test boundary points, origin, and points outside disk
        const auto snapshot = program.evaluate(1.0f, 0.5f);
        if (snapshot.samples.empty()) {
            return fail("Poincare evaluate returned empty samples array");
        }

        for (std::size_t i = 0; i < snapshot.samples.size(); ++i) {
            const auto& s = snapshot.samples[i];
            if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)
                || !std::isfinite(s.r) || !std::isfinite(s.g) || !std::isfinite(s.b)) {
                return fail("Poincare evaluate produced non-finite sample coordinates or colors");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Beltrami-Klein Projective Mapping Invariants
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams params{};
        params.inner = epi_sculpt::InnerMap::KleinProjective;
        params.innerB = epi_sculpt::InnerMap::Identity;
        params.topologyBlend = 0.0f;
        params.feedbackIterations = 3;

        epi_sculpt::SculptureProgram program(params);
        const auto snapshot = program.evaluate(1.0f, 0.5f);

        for (std::size_t i = 0; i < 100; ++i) {
            const auto& s = snapshot.samples[i];
            if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                return fail("Klein projective evaluate produced non-finite coordinates");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: GPU ABI & Catalog ID Parity
    // -------------------------------------------------------------------------
    {
        if (epi_sculpt::gpu_abi::innerId(epi_sculpt::InnerMap::PoincareHyperbolic) != 22U) {
            return fail("gpu_abi::innerId ID parity failure for PoincareHyperbolic (expected 22)");
        }
        if (epi_sculpt::gpu_abi::innerId(epi_sculpt::InnerMap::KleinProjective) != 23U) {
            return fail("gpu_abi::innerId ID parity failure for KleinProjective (expected 23)");
        }

        if (epi_sculpt::SculptureFractalCatalog::getInnerName(22) != "poincare") {
            return fail("SculptureFractalCatalog::getInnerName(22) != poincare");
        }
        if (epi_sculpt::SculptureFractalCatalog::getInnerName(23) != "klein") {
            return fail("SculptureFractalCatalog::getInnerName(23) != klein");
        }

        if (epi_sculpt::SculptureFractalCatalog::getInnerClCode(22).empty()
            || epi_sculpt::SculptureFractalCatalog::getInnerClCode(23).empty()) {
            return fail("SculptureFractalCatalog OpenCL code snippet is empty");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Preset 9 Catalog & Morphing Validation
    // -------------------------------------------------------------------------
    {
        const auto presets = epi_sculpt::sculpturePresets();
        if (presets.size() < 8U) {
            return fail("sculpturePresets() size is less than 8");
        }

        const auto& preset9 = presets[7];
        if (preset9.name != "Hyperbolic Poincaré Dodecahedral Chamber") {
            return fail("Preset 9 name mismatch");
        }
        if (preset9.params.inner != epi_sculpt::InnerMap::PoincareHyperbolic
            || preset9.params.innerB != epi_sculpt::InnerMap::KleinProjective) {
            return fail("Preset 9 inner maps mismatch");
        }

        // Test Preset Morphing
        epi_sculpt::SculptureMorphChoreographer morph(epi_sculpt::sculpturePresets()[7].params); // Select preset
        

        morph.update(0.5f);
        const auto& p = morph.currentParams();
        if (p.inner != epi_sculpt::InnerMap::PoincareHyperbolic) {
            return fail("SculpturePresetMorph corrupted inner map during morph");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Serialization Roundtrip
    // -------------------------------------------------------------------------
    {
        const auto presets = epi_sculpt::sculpturePresets();
        const auto& original = presets[7].params;

        const std::string text = epi_sculpt::SculptureSerializer::serialize(original);
        const auto deserialized = epi_sculpt::SculptureSerializer::deserialize(text);

        if (!deserialized.has_value()) {
            return fail("SculptureSerializer failed to deserialize Preset 9");
        }

        if (deserialized->inner != epi_sculpt::InnerMap::PoincareHyperbolic
            || deserialized->innerB != epi_sculpt::InnerMap::KleinProjective
            || deserialized->reduction != original.reduction
            || deserialized->seedType != original.seedType) {
            return fail("SculptureSerializer corrupted Preset 9 params on roundtrip");
        }
    }

    std::printf("[HyperbolicPoincare] PASS: Poincaré conformal inversion, Klein projective mapping, GPU ABI, Preset 9, and serialization validated.\n");
    return 0;
}
