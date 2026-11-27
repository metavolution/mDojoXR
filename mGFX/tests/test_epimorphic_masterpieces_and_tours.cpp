#include "SculpturePresetLibrary.h"
#include "SculptureMorphChoreographer.h"
#include "SculptureMathOracle.h"
#include "SculptureSerializer.h"

#include <cassert>
#include <cstdio>
#include <vector>
#include <string>
#include <filesystem>

namespace {

int fail(const char* testName, const char* message) {
    std::fprintf(stderr, "[FAIL] %s: %s\n", testName, message);
    return 1;
}

} // namespace

int main() {
    std::printf("===================================================================\n");
    std::printf("[test_epimorphic_masterpieces_and_tours] Starting verification...\n");
    std::printf("===================================================================\n");

    epi_sculpt::SculpturePresetLibrary library;
    std::filesystem::path presetRoot = "/mnt/cstore/store/code/epiC/3dEpiSculpTMorph/presets";
    if (!std::filesystem::exists(presetRoot)) {
        presetRoot = "../../3dEpiSculpTMorph/presets";
    }
    if (!std::filesystem::exists(presetRoot)) {
        presetRoot = "../3dEpiSculpTMorph/presets";
    }
    const bool reloadOk = library.reload(presetRoot);
    if (!reloadOk) {
        return fail("Preset Loading", "Failed to reload preset directory");
    }

    std::printf("Catalog loaded %zu presets.\n", library.entries().size());

    // -------------------------------------------------------------------------
    // Test 1: Verify New Presets Exist & Are Authored On Disk
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 1] Verifying presence and validity of new 2.5D/3.5D/4D presets...\n");
        const std::vector<std::string> newPresets = {
            "authored/dimensional/31_hopf_clifford_instanton",
            "authored/dimensional/32_noncommutative_calabi_yau_3fold",
            "authored/cosmological/33_schwarzschild_ergosphere_vortex",
            "authored/kinetic/34_turing_chladni_cymatic_resonance",
            "authored/dimensional/35_hyperbolic_canopy_sheets",
            "authored/dimensional/36_exponential_starburst_cascade",
            "authored/kinetic/37_four_dimensional_rose_homotopy",
            "authored/cosmological/38_logarithmic_spiral_vortex",
            "authored/dimensional/46_octonionic_cayley_dickson_fibration",
            "authored/dimensional/47_non_abelian_yang_mills_monopole",
            "authored/dimensional/48_hyperbolic_poincare_soliton_lattice",
            "authored/kinetic/49_bioluminescent_morphogenetic_wave_front",
            "authored/cosmological/50_chladni_nodal_cymatic_resonator",
            "authored/dimensional/51_quaternionic_mandelbulb_foliation",
            "authored/dimensional/52_klein_bottle_non_orientable_immersion",
            "authored/dimensional/53_lie_e8_weyl_chamber_reflections",
            "authored/kinetic/54_kuramoto_lattice_sync_attractor",
            "authored/cosmological/55_hyperbolic_beltrami_pseudosphere_vortex",
            "authored/dimensional/56_quaternionic_ribbon_braid_foliation",
            "authored/dimensional/57_boys_surface_non_orientable_homotopy",
            "authored/dimensional/58_roman_surface_cross_cap_singularity",
            "authored/kinetic/59_hopf_fibration_soliton_lattice",
            "authored/dimensional/60_lie_g2_exceptional_holonomy_manifold",
            "authored/cosmological/61_quaternionic_calabi_yau_3fold",
            "authored/cosmological/62_super_helical_twistor_string_cavity"
        };

        for (const auto& id : newPresets) {
            const auto* asset = library.find(id);
            if (!asset) {
                std::fprintf(stderr, "Missing expected preset: %s\n", id.c_str());
                return fail("Test 1", "Preset not found in library");
            }
            if (!asset->authoredOnDisk) {
                return fail("Test 1", "Preset not marked as authoredOnDisk");
            }
            if (asset->title.empty()) {
                return fail("Test 1", "Preset has empty title");
            }

            // Verify orbit evaluation on initial parameters
            const epi_sculpt::oracle::Vec3f seed{0.2f, 0.3f, -0.1f};
            const auto orbit = epi_sculpt::oracle::evaluateOrbit(seed, 0.5f, 1.0f, asset->params, seed);
            if (!std::isfinite(orbit.feedback.x) || !std::isfinite(orbit.feedback.y) || !std::isfinite(orbit.feedback.z)) {
                return fail("Test 1", "Oracle orbit generated non-finite feedback for preset");
            }
            std::printf("  [OK] %s (inner=%d, innerB=%d, 4D=%u)\n",
                        asset->title.c_str(),
                        static_cast<int>(asset->params.inner),
                        static_cast<int>(asset->params.innerB),
                        asset->params.enable4D);
        }
        std::printf("  [PASS] All 25 authored masterpieces verified and mathematically bounded.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: Build and Step Curated "epimorphic_masterpieces" Tour
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 2] Building and stepping 'epimorphic_masterpieces' curated tour...\n");
        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourOk = library.buildCuratedTour(choreographer, "epimorphic_masterpieces", 2.0f, 3.0f);
        if (!tourOk) {
            return fail("Test 2", "buildCuratedTour('epimorphic_masterpieces') failed");
        }

        if (choreographer.playlistSize() != 11) {
            std::fprintf(stderr, "Expected 11 items in tour, got %zu\n", choreographer.playlistSize());
            return fail("Test 2", "Playlist size mismatch for 'epimorphic_masterpieces'");
        }

        choreographer.startPlaylist();
        if (!choreographer.isPlaylistActive()) {
            return fail("Test 2", "Choreographer playlist failed to start");
        }

        // Step through 200 ticks across the tour
        for (int step = 0; step < 200; ++step) {
            choreographer.update(0.05f);
            const auto& currentParams = choreographer.currentParams();
            if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                return fail("Test 2", "Choreographer produced non-finite parameters during tour");
            }
        }

        std::printf("  [PASS] Stepped through 'epimorphic_masterpieces' tour across 200 frames without divergence.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: Build and Step Curated "hyperdimensional_master_horizons" Tour
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 3] Building and stepping 'hyperdimensional_master_horizons' curated tour...\n");
        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourOk = library.buildCuratedTour(choreographer, "hyperdimensional_master_horizons", 2.0f, 3.0f);
        if (!tourOk) {
            return fail("Test 3", "buildCuratedTour('hyperdimensional_master_horizons') failed");
        }

        if (choreographer.playlistSize() != 8) {
            std::fprintf(stderr, "Expected 8 items in tour, got %zu\n", choreographer.playlistSize());
            return fail("Test 3", "Playlist size mismatch for 'hyperdimensional_master_horizons'");
        }

        choreographer.startPlaylist();
        if (!choreographer.isPlaylistActive()) {
            return fail("Test 3", "Choreographer playlist failed to start");
        }

        // Step through 200 ticks across the tour
        for (int step = 0; step < 200; ++step) {
            choreographer.update(0.05f);
            const auto& currentParams = choreographer.currentParams();
            if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                return fail("Test 3", "Choreographer produced non-finite parameters during tour");
            }
        }

        std::printf("  [PASS] Stepped through 'hyperdimensional_master_horizons' tour across 200 frames without divergence.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Build and Step Curated "hyperdimensional_polytope_frontiers" Tour
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 4] Building and stepping 'hyperdimensional_polytope_frontiers' curated tour...\n");
        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourOk = library.buildCuratedTour(choreographer, "hyperdimensional_polytope_frontiers", 2.0f, 3.0f);
        if (!tourOk) {
            return fail("Test 4", "buildCuratedTour('hyperdimensional_polytope_frontiers') failed");
        }

        if (choreographer.playlistSize() != 5) {
            std::fprintf(stderr, "Expected 5 items in tour, got %zu\n", choreographer.playlistSize());
            return fail("Test 4", "Playlist size mismatch for 'hyperdimensional_polytope_frontiers'");
        }

        choreographer.startPlaylist();
        if (!choreographer.isPlaylistActive()) {
            return fail("Test 4", "Choreographer playlist failed to start");
        }

        // Step through 200 ticks across the tour
        for (int step = 0; step < 200; ++step) {
            choreographer.update(0.05f);
            const auto& currentParams = choreographer.currentParams();
            if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                return fail("Test 4", "Choreographer produced non-finite parameters during tour");
            }
        }

        std::printf("  [PASS] Stepped through 'hyperdimensional_polytope_frontiers' tour across 200 frames without divergence.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Build and Step Curated "hyperdimensional_weyl_mandelbulb_frontiers" Tour
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 5] Building and stepping 'hyperdimensional_weyl_mandelbulb_frontiers' curated tour...\n");
        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourOk = library.buildCuratedTour(choreographer, "hyperdimensional_weyl_mandelbulb_frontiers", 2.0f, 3.0f);
        if (!tourOk) {
            return fail("Test 5", "buildCuratedTour('hyperdimensional_weyl_mandelbulb_frontiers') failed");
        }

        if (choreographer.playlistSize() != 6) {
            std::fprintf(stderr, "Expected 6 items in tour, got %zu\n", choreographer.playlistSize());
            return fail("Test 5", "Playlist size mismatch for 'hyperdimensional_weyl_mandelbulb_frontiers'");
        }

        choreographer.startPlaylist();
        if (!choreographer.isPlaylistActive()) {
            return fail("Test 5", "Choreographer playlist failed to start");
        }

        // Step through 200 ticks across the tour
        for (int step = 0; step < 200; ++step) {
            choreographer.update(0.05f);
            const auto& currentParams = choreographer.currentParams();
            if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                return fail("Test 5", "Choreographer produced non-finite parameters during tour");
            }
        }

        std::printf("  [PASS] Stepped through 'hyperdimensional_weyl_mandelbulb_frontiers' tour across 200 frames without divergence.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: Build and Step Curated "hyperdimensional_soliton_frontiers" Tour
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 6] Building and stepping 'hyperdimensional_soliton_frontiers' curated tour...\n");
        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourOk = library.buildCuratedTour(choreographer, "hyperdimensional_soliton_frontiers", 2.0f, 3.0f);
        if (!tourOk) {
            return fail("Test 6", "buildCuratedTour('hyperdimensional_soliton_frontiers') failed");
        }

        if (choreographer.playlistSize() != 6) {
            std::fprintf(stderr, "Expected 6 items in tour, got %zu\n", choreographer.playlistSize());
            return fail("Test 6", "Playlist size mismatch for 'hyperdimensional_soliton_frontiers'");
        }

        choreographer.startPlaylist();
        if (!choreographer.isPlaylistActive()) {
            return fail("Test 6", "Choreographer playlist failed to start");
        }

        // Step through 200 ticks across the tour
        for (int step = 0; step < 200; ++step) {
            choreographer.update(0.05f);
            const auto& currentParams = choreographer.currentParams();
            if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                return fail("Test 6", "Choreographer produced non-finite parameters during tour");
            }
        }

        std::printf("  [PASS] Stepped through 'hyperdimensional_soliton_frontiers' tour across 200 frames without divergence.\n");
    }

    // -------------------------------------------------------------------------
    // Test 7: Verify Canonical 200-Series Authored Presets (Priorities 1..10)
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 7] Verifying presence and validity of canonical 200-series presets...\n");
        const std::vector<std::string> canonicalPresets = {
            "authored/dimensional/200_neon_bubblesphere",
            "authored/dimensional/201_kuramoto_lattice",
            "authored/dimensional/202_clifford_hopf",
            "authored/dimensional/203_golden_phyllotaxis",
            "authored/dimensional/204_rossler_lanterns",
            "authored/dimensional/205_cell120_hologram",
            "authored/dimensional/206_ammann_beenker",
            "authored/dimensional/207_chladni_membrane",
            "authored/dimensional/208_lichtenberg_forest",
            "authored/dimensional/209_gyroid_maze",
            "authored/dimensional/210_hypercube_tesseract"
        };

        for (const auto& id : canonicalPresets) {
            const auto* asset = library.find(id);
            if (!asset) {
                std::fprintf(stderr, "Missing expected 200-series preset: %s\n", id.c_str());
                return fail("Test 7", "Preset not found in library");
            }
            if (!asset->authoredOnDisk) {
                return fail("Test 7", "Preset not marked as authoredOnDisk");
            }
            if (asset->title.empty()) {
                return fail("Test 7", "Preset has empty title");
            }

            // Verify orbit evaluation on initial parameters
            const epi_sculpt::oracle::Vec3f seed{0.15f, -0.25f, 0.35f};
            const auto orbit = epi_sculpt::oracle::evaluateOrbit(seed, 0.5f, 1.0f, asset->params, seed);
            if (!std::isfinite(orbit.feedback.x) || !std::isfinite(orbit.feedback.y) || !std::isfinite(orbit.feedback.z)) {
                return fail("Test 7", "Oracle orbit generated non-finite feedback for preset");
            }
            std::printf("  [OK] %s (inner=%d, 4D=%u, worldRecipe=%d)\n",
                        asset->title.c_str(),
                        static_cast<int>(asset->params.inner),
                        asset->params.enable4D,
                        static_cast<int>(asset->worldRecipe.generator));
        }
        std::printf("  [PASS] All 11 canonical 200-series presets verified and mathematically bounded.\n");
    }

    // -------------------------------------------------------------------------
    // Test 8: Build and Step Curated "canonical_3d_world_suite" Tour
    // -------------------------------------------------------------------------
    {
        std::printf("\n[Test 8] Building and stepping 'canonical_3d_world_suite' curated tour...\n");
        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourOk = library.buildCuratedTour(choreographer, "canonical_3d_world_suite", 2.0f, 3.0f);
        if (!tourOk) {
            return fail("Test 8", "buildCuratedTour('canonical_3d_world_suite') failed");
        }

        if (choreographer.playlistSize() != 11) {
            std::fprintf(stderr, "Expected 11 items in tour, got %zu\n", choreographer.playlistSize());
            return fail("Test 8", "Playlist size mismatch for 'canonical_3d_world_suite'");
        }

        choreographer.startPlaylist();
        if (!choreographer.isPlaylistActive()) {
            return fail("Test 8", "Choreographer playlist failed to start");
        }

        // Step through 220 ticks across the tour
        for (int step = 0; step < 220; ++step) {
            choreographer.update(0.05f);
            const auto& currentParams = choreographer.currentParams();
            if (!std::isfinite(currentParams.latentW) || !std::isfinite(currentParams.topologyBlend)) {
                return fail("Test 8", "Choreographer produced non-finite parameters during tour");
            }
        }

        std::printf("  [PASS] Stepped through 'canonical_3d_world_suite' tour across 220 frames without divergence.\n");
    }

    std::printf("\n===================================================================\n");
    std::printf("[test_epimorphic_masterpieces_and_tours] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
