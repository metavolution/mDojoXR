#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureGpuAbi.h"
#include "SculptureFractalCatalog.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[CalabiYauKnot] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Calabi-Yau & Octonion GPU ABI and Catalog Parity
    // -------------------------------------------------------------------------
    {
        if (gpu_abi::innerId(InnerMap::CalabiYauQuintic) != 24U) {
            return fail("CalabiYauQuintic GPU ABI innerId != 24");
        }
        if (gpu_abi::innerId(InnerMap::OctonionCayley) != 25U) {
            return fail("OctonionCayley GPU ABI innerId != 25");
        }
        if (gpu_abi::seedId(SeedType::TorusKnotPQ) != 10U) {
            return fail("TorusKnotPQ GPU ABI seedId != 10");
        }

        if (SculptureFractalCatalog::getInnerName(24) != "calabi_yau") {
            return fail("Catalog inner name for 24 != calabi_yau");
        }
        if (SculptureFractalCatalog::getInnerName(25) != "octonion_cayley") {
            return fail("Catalog inner name for 25 != octonion_cayley");
        }
        if (SculptureFractalCatalog::getSeedName(10) != "torus_knot_pq") {
            return fail("Catalog seed name for 10 != torus_knot_pq");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Calabi-Yau Algebraic Math Oracle Evaluation
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::CalabiYauQuintic;
        params.innerB = InnerMap::OctonionCayley;
        params.seedType = SeedType::TorusKnotPQ;
        params.enable4D = 1U;

        SculptureProgram program(params);
        const auto snapshot = program.evaluate(1.0f, 0.5f);

        std::size_t activeCount = 0;
        for (const auto& s : snapshot.samples) {
            if (s.radius > 0.0f) {
                if (std::isnan(s.x) || std::isnan(s.y) || std::isnan(s.z)) {
                    return fail("Calabi-Yau evaluation generated NaN coordinates");
                }
                activeCount++;
            }
        }

        if (activeCount == 0) {
            return fail("Calabi-Yau evaluation generated 0 active samples");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Preset 11 Existence and Barycentric Blending
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 10) {
            return fail("kPresets size < 10 (Preset missing)");
        }

        const auto& p11 = presets[9];
        if (p11.name != "Calabi-Yau Quintic Knot Manifold") {
            return fail("Preset 11 name mismatch");
        }

        // Test Barycentric Simplex Blending between Preset 8, 9, 10
        std::array<SculptureBarycentricBlender::WeightedPreset, 3> weighted = {{
            {.params = presets[7].params, .weight = 0.25f},
            {.params = presets[8].params, .weight = 0.25f},
            {.params = presets[9].params, .weight = 0.50f}
        }};

        const auto blended = SculptureBarycentricBlender::blend(weighted);

        // Dominant choice (0.50 weight) should be CalabiYauQuintic
        if (blended.inner != InnerMap::CalabiYauQuintic) {
            return fail("Barycentric dominant inner map != CalabiYauQuintic");
        }

        if (std::isnan(blended.volumetricDensityScale) || blended.volumetricDensityScale <= 0.0f) {
            return fail("Barycentric blended volumetric density scale is invalid");
        }
    }

    std::printf("[CalabiYauKnot] PASS: Calabi-Yau quintic, Octonion Cayley, Torus knot (p,q), and Barycentric blending validated.\n");
    return 0;
}
