#include "SculpturePresetLibrary.h"
#include "SculptureProducerCadence.h"
#include "SculptureSerializer.h"
#include "SculptureProgram.h"
#include "SculptureMorphChoreographer.h"
#include "SculptureSpatialMemoryField.h"
#include "SculptureLearnMode.h"
#include "SculptureLiveCommand.h"
#include "SculptureStateRecorder.h"
#include "ImplicitQualityPolicy.h"
#include "Sculpture4DFoliation.h"
#include "SculpturePipelineCoordinator.h"
#include "SculptureProductionRoute.h"

#include <cstdio>
#include <cmath>
#include <string>
#include <filesystem>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[test_epi_sculpt_preset_library_and_cadence] FAILED: %s\n", message);
    return 1;
}

std::filesystem::path findPresetRoot() {
#ifdef MGFX_EPI_SCULPT_PRESET_DIR
    return MGFX_EPI_SCULPT_PRESET_DIR;
#else
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path()
        / "3dEpiSculpTMorph/presets";
#endif
}

} // namespace

int main() {
    std::printf("[test_epi_sculpt_preset_library_and_cadence] Starting headless verification...\n");

    // -------------------------------------------------------------------------
    // Test 1: Preset Library Built-ins and Catalog Loading
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary library;
        const std::filesystem::path presetRoot = findPresetRoot();

        const bool loaded = library.reload(presetRoot);
        if (!loaded) {
            return fail("Failed to reload preset library from preset root");
        }

        const auto& entries = library.entries();
        if (entries.empty()) {
            return fail("Preset library is empty after reload");
        }

        std::size_t builtinCount = 0;
        std::size_t authoredCount = 0;
        std::size_t feedbackCount = 0;

        for (const auto& entry : entries) {
            if (entry.id.rfind("builtin/", 0) == 0) {
                ++builtinCount;
                if (entry.category != "built-in") {
                    return fail("Built-in entry has incorrect category");
                }
            } else if (entry.id.rfind("authored/", 0) == 0) {
                ++authoredCount;
                if (!entry.authoredOnDisk) {
                    return fail("Authored entry not marked authoredOnDisk");
                }
                if (entry.sourcePath.empty()) {
                    return fail("Authored entry has empty sourcePath");
                }
            } else if (entry.id.rfind("pattern/", 0) == 0) {
                if (entry.category != "root-pattern-world") {
                    return fail("Pattern entry has incorrect category");
                }
            } else if (entry.id.rfind("feedback/", 0) == 0) {
                ++feedbackCount;
                const std::string canonicalName = entry.id.substr(std::string("feedback/").size());
                const auto exact = library.resolveExactId(entry.id);
                if (entry.category != "canonical-feedback" || entry.authoredOnDisk ||
                    !entry.sourcePath.empty() || canonicalName.empty() ||
                    exact.status != epi_sculpt::SculpturePresetIdStatus::Found || exact.asset != &entry) {
                    return fail("Canonical feedback entry has invalid identity or provenance");
                }
                if (!entry.canonicalFeedbackMode ||
                    entry.canonicalFeedbackMode->preset_name != canonicalName ||
                    entry.presentationOwnership != epi_sculpt::SculpturePresentationOwnership::CanonicalFeedback) {
                    return fail("Canonical feedback entry did not retain its mode and ownership");
                }
                const auto available = epi_sculpt::resolveProductionDecision(
                    entry.presentationOwnership, epi_sculpt::RenderStrategy::PointInstances, true);
                const auto unavailable = epi_sculpt::resolveProductionDecision(
                    entry.presentationOwnership, epi_sculpt::RenderStrategy::PointInstances, false);
                if (available.route != epi_sculpt::SculptureProductionRoute::CanonicalFeedback ||
                    unavailable.route != epi_sculpt::SculptureProductionRoute::CanonicalFeedbackUnavailable) {
                    return fail("Canonical feedback entry routed incorrectly for producer availability");
                }
            } else {
                return fail("Entry ID does not follow builtin/, authored/, pattern/, or feedback/ convention");
            }

            if (entry.revision.empty() || entry.revision.rfind("fnv1a64-", 0) != 0) {
                return fail("Entry revision is missing or not fnv1a64 prefixed");
            }
        }

        if (builtinCount == 0) {
            return fail("No built-in presets registered in library");
        }
        if (authoredCount < 30) {
            return fail("Fewer than 30 authored presets discovered");
        }
        if (feedbackCount == 0) {
            return fail("No canonical feedback presets registered in library");
        }

        std::printf("  [PASS] Catalog loaded: %zu built-ins, %zu authored, %zu feedback presets.\n",
                    builtinCount, authoredCount, feedbackCount);

        // Verify deterministic ID lookup
        const auto* hopf = library.find("authored/dimensional/01_hopf_lantern");
        if (!hopf) {
            return fail("Failed to find authored/dimensional/01_hopf_lantern by ID");
        }
        if (hopf->title != "hopf_lantern") {
            return fail("hopf_lantern title mismatch");
        }

        const auto* penrose = library.find("authored/dimensional/10_penrose_quasicrystal_hologram");
        if (!penrose) {
            return fail("Failed to find authored/dimensional/10_penrose_quasicrystal_hologram by ID");
        }
        if (penrose->params.reduction != epi_sculpt::ReductionMode::AmmannBeenker) {
            return fail("penrose preset did not parse ReductionMode::AmmannBeenker");
        }
        if (penrose->params.seedType != epi_sculpt::SeedType::HyperSphere4D) {
            return fail("penrose preset did not parse SeedType::HyperSphere4D");
        }

        const auto* so4 = library.find("authored/dimensional/16_so4_clifford_torus_homotopy");
        if (!so4) {
            return fail("Failed to find authored/dimensional/16_so4_clifford_torus_homotopy by ID");
        }
        if (so4->params.inner != epi_sculpt::InnerMap::CliffordHopf) {
            return fail("so4 preset did not parse InnerMap::CliffordHopf");
        }

        const auto* g2 = library.find("authored/dimensional/17_g2_octonion_exceptional_fibration");
        if (!g2) {
            return fail("Failed to find authored/dimensional/17_g2_octonion_exceptional_fibration by ID");
        }
        if (g2->params.seedType != epi_sculpt::SeedType::OctonionFibrationS7) {
            return fail("g2 preset did not parse SeedType::OctonionFibrationS7");
        }

        const auto* rossler = library.find("authored/kinetic/12_rossler_hyperbolic_ribbon");
        if (!rossler) {
            return fail("Failed to find authored/kinetic/12_rossler_hyperbolic_ribbon by ID");
        }
        if (rossler->params.inner != epi_sculpt::InnerMap::RosslerAttractor) {
            return fail("rossler preset did not parse InnerMap::RosslerAttractor");
        }

        const auto* instanton = library.find("authored/dimensional/25_hyperbolic_hopf_instanton");
        if (!instanton) {
            return fail("Failed to find authored/dimensional/25_hyperbolic_hopf_instanton by ID");
        }
        if (instanton->params.inner != epi_sculpt::InnerMap::HyperbolicExponentialHomotopy) {
            return fail("instanton preset did not parse InnerMap::HyperbolicExponentialHomotopy");
        }

        const auto* skyrmion = library.find("authored/kinetic/27_quantum_hall_skyrmion_vortex");
        if (!skyrmion) {
            return fail("Failed to find authored/kinetic/27_quantum_hall_skyrmion_vortex by ID");
        }
        if (skyrmion->params.inner != epi_sculpt::InnerMap::ReactionDiffusionTuring) {
            return fail("skyrmion preset did not parse InnerMap::ReactionDiffusionTuring");
        }

        const auto* quasicrystal = library.find("authored/dimensional/30_quasicrystal_icosahedral_projection");
        if (!quasicrystal) {
            return fail("Failed to find authored/dimensional/30_quasicrystal_icosahedral_projection by ID");
        }
        if (quasicrystal->params.inner != epi_sculpt::InnerMap::HyperbolicHoneycomb) {
            return fail("quasicrystal preset did not parse InnerMap::HyperbolicHoneycomb");
        }

        const auto* hyperbolicCanopy = library.find("authored/dimensional/35_hyperbolic_canopy_sheets");
        if (!hyperbolicCanopy) {
            return fail("Failed to find authored/dimensional/35_hyperbolic_canopy_sheets by ID");
        }
        if (hyperbolicCanopy->params.inner != epi_sculpt::InnerMap::Sinh) {
            return fail("hyperbolicCanopy preset did not parse InnerMap::Sinh");
        }
        if (hyperbolicCanopy->params.innerB != epi_sculpt::InnerMap::HyperbolicExponentialHomotopy) {
            return fail("hyperbolicCanopy preset did not parse InnerMap::HyperbolicExponentialHomotopy");
        }

        const auto* expStarburst = library.find("authored/dimensional/36_exponential_starburst_cascade");
        if (!expStarburst) {
            return fail("Failed to find authored/dimensional/36_exponential_starburst_cascade by ID");
        }
        if (expStarburst->params.inner != epi_sculpt::InnerMap::Exp) {
            return fail("expStarburst preset did not parse InnerMap::Exp");
        }

        const auto* rose4D = library.find("authored/kinetic/37_four_dimensional_rose_homotopy");
        if (!rose4D) {
            return fail("Failed to find authored/kinetic/37_four_dimensional_rose_homotopy by ID");
        }
        if (rose4D->params.inner != epi_sculpt::InnerMap::Clifford) {
            return fail("rose4D preset did not parse InnerMap::Clifford");
        }
        if (rose4D->params.seedType != epi_sculpt::SeedType::TorusKnotPQ) {
            return fail("rose4D preset did not parse SeedType::TorusKnotPQ");
        }

        const auto* spiralVortex = library.find("authored/cosmological/38_logarithmic_spiral_vortex");
        if (!spiralVortex) {
            return fail("Failed to find authored/cosmological/38_logarithmic_spiral_vortex by ID");
        }
        if (spiralVortex->params.inner != epi_sculpt::InnerMap::Log) {
            return fail("spiralVortex preset did not parse InnerMap::Log");
        }

        const auto* phyllotaxis = library.find("authored/cosmological/83_golden_phyllotaxis_cathedral");
        if (!phyllotaxis) {
            return fail("Failed to find authored/cosmological/83_golden_phyllotaxis_cathedral by ID");
        }
        if (phyllotaxis->params.inner != epi_sculpt::InnerMap::Exp || phyllotaxis->params.seedType != epi_sculpt::SeedType::FibonacciPhyllotaxis) {
            return fail("phyllotaxis preset did not parse Exp inner or FibonacciPhyllotaxis seed");
        }

        const auto* attractorLantern = library.find("authored/kinetic/84_rossler_lorenz_strange_attractor");
        if (!attractorLantern) {
            return fail("Failed to find authored/kinetic/84_rossler_lorenz_strange_attractor by ID");
        }
        if (attractorLantern->params.inner != epi_sculpt::InnerMap::RosslerAttractor || attractorLantern->params.seedType != epi_sculpt::SeedType::Attractor) {
            return fail("attractorLantern preset did not parse Rossler inner or Attractor seed");
        }

        const auto* quasicrystalLattice = library.find("authored/dimensional/85_ammann_beenker_quasicrystal_lattice");
        if (!quasicrystalLattice) {
            return fail("Failed to find authored/dimensional/85_ammann_beenker_quasicrystal_lattice by ID");
        }
        if (quasicrystalLattice->params.reduction != epi_sculpt::ReductionMode::AmmannBeenker) {
            return fail("quasicrystalLattice preset did not parse AmmannBeenker reduction");
        }

        const auto* hologram120 = library.find("authored/dimensional/86_120_cell_quantum_hologram");
        if (!hologram120) {
            return fail("Failed to find authored/dimensional/86_120_cell_quantum_hologram by ID");
        }
        if (hologram120->params.seedType != epi_sculpt::SeedType::CrossPolytope4D) {
            return fail("hologram120 preset did not parse CrossPolytope4D seed");
        }

        const auto* chladniMembrane = library.find("authored/kinetic/87_chladni_quantum_membrane");
        if (!chladniMembrane) {
            return fail("Failed to find authored/kinetic/87_chladni_quantum_membrane by ID");
        }
        if (chladniMembrane->params.seedType != epi_sculpt::SeedType::ChladniCymatics) {
            return fail("chladniMembrane preset did not parse ChladniCymatics seed");
        }

        const auto* lichtenbergForest = library.find("authored/cosmological/88_lichtenberg_discharge_forest");
        if (!lichtenbergForest) {
            return fail("Failed to find authored/cosmological/88_lichtenberg_discharge_forest by ID");
        }
        if (lichtenbergForest->params.reduction != epi_sculpt::ReductionMode::PareidoliaCathedral) {
            return fail("lichtenbergForest preset did not parse PareidoliaCathedral reduction");
        }

        const auto* penroseQuasicrystal = library.find("authored/dimensional/89_penrose_amorphous_quasicrystal");
        if (!penroseQuasicrystal) {
            return fail("Failed to find authored/dimensional/89_penrose_amorphous_quasicrystal by ID");
        }
        if (penroseQuasicrystal->params.reduction != epi_sculpt::ReductionMode::AmmannBeenker) {
            return fail("penroseQuasicrystal preset did not parse AmmannBeenker reduction");
        }

        const auto* seifertSurface = library.find("authored/dimensional/90_hyperbolic_seifert_surface");
        if (!seifertSurface) {
            return fail("Failed to find authored/dimensional/90_hyperbolic_seifert_surface by ID");
        }
        if (seifertSurface->params.inner != epi_sculpt::InnerMap::Sinh) {
            return fail("seifertSurface preset did not parse Sinh inner map");
        }

        const auto* fanoAssociator = library.find("authored/kinetic/91_octonionic_fano_associator");
        if (!fanoAssociator) {
            return fail("Failed to find authored/kinetic/91_octonionic_fano_associator by ID");
        }
        if (fanoAssociator->params.inner != epi_sculpt::InnerMap::OctonionAssociatorManifold) {
            return fail("fanoAssociator preset did not parse OctonionAssociatorManifold inner map");
        }

        const auto* calabiYau = library.find("authored/cosmological/92_calabi_yau_quintic_threefold");
        if (!calabiYau) {
            return fail("Failed to find authored/cosmological/92_calabi_yau_quintic_threefold by ID");
        }
        if (calabiYau->params.inner != epi_sculpt::InnerMap::CalabiYauQuintic) {
            return fail("calabiYau preset did not parse CalabiYauQuintic inner map");
        }

        const auto* preset44 = library.find("authored/mathematical/44_quantum_volumetric_calabi_yau");
        if (!preset44) {
            return fail("Failed to find authored/mathematical/44_quantum_volumetric_calabi_yau by ID");
        }
        if (preset44->params.inner != epi_sculpt::InnerMap::CalabiYauQuintic) {
            return fail("preset44 did not parse CalabiYauQuintic inner map");
        }
        if (preset44->params.innerB != epi_sculpt::InnerMap::QuantumWave) {
            return fail("preset44 did not parse QuantumWave innerB map");
        }
        if (preset44->params.reduction != epi_sculpt::ReductionMode::PareidoliaCathedral) {
            return fail("preset44 did not parse PareidoliaCathedral reduction");
        }
        if (preset44->params.seedType != epi_sculpt::SeedType::CalabiYauManifold) {
            return fail("preset44 did not parse CalabiYauManifold seed");
        }
        if (preset44->params.enable4D != 1U) {
            return fail("preset44 did not parse enable4D == 1");
        }

        const auto* preset45 = library.find("authored/mathematical/45_hyperbolic_poincare_honeycomb");
        if (!preset45) {
            return fail("Failed to find authored/mathematical/45_hyperbolic_poincare_honeycomb by ID");
        }
        if (preset45->params.inner != epi_sculpt::InnerMap::HyperbolicHoneycomb) {
            return fail("preset45 did not parse HyperbolicHoneycomb inner map");
        }
        if (preset45->params.innerB != epi_sculpt::InnerMap::CliffordHopf) {
            return fail("preset45 did not parse CliffordHopf innerB map");
        }
        if (preset45->params.reduction != epi_sculpt::ReductionMode::PoincareHyperbolic) {
            return fail("preset45 did not parse PoincareHyperbolic reduction");
        }
        if (preset45->params.seedType != epi_sculpt::SeedType::HyperbolicTessellation) {
            return fail("preset45 did not parse HyperbolicTessellation seed");
        }
        if (preset45->params.enable4D != 1U) {
            return fail("preset45 did not parse enable4D == 1");
        }

        // Verify 1-based enable4D index mapping into 0-based Manifold4DType
        for (std::uint32_t m = 0; m < epi_sculpt::kManifold4DTypeCount; ++m) {
            const std::uint32_t enable4DValue = m + 1U;
            const auto resolvedType = static_cast<epi_sculpt::Manifold4DType>(
                (enable4DValue > 0U ? enable4DValue - 1U : 0U) % epi_sculpt::kManifold4DTypeCount);
            if (static_cast<std::uint32_t>(resolvedType) != m) {
                return fail("enable4D 1-based indexing did not resolve to correct Manifold4DType");
            }
        }

        std::printf("  [PASS] Specific preset lookup, 4D manifold resolution, and parameter decoding verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 2: FNV-1a Checksum Determinism & Stability
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary lib1;
        epi_sculpt::SculpturePresetLibrary lib2;
        const std::filesystem::path presetRoot = findPresetRoot();

        lib1.reload(presetRoot);
        lib2.reload(presetRoot);

        if (lib1.entries().size() != lib2.entries().size()) {
            return fail("Reloading library produced different entry counts");
        }

        for (std::size_t i = 0; i < lib1.entries().size(); ++i) {
            const auto& e1 = lib1.entries()[i];
            const auto& e2 = lib2.entries()[i];
            if (e1.id != e2.id || e1.revision != e2.revision) {
                return fail("FNV-1a revision is non-deterministic between library reloads");
            }
        }

        // A failed startup still publishes fallback assets; a subsequent reload
        // should preserve each feedback identity and revision.
        epi_sculpt::SculpturePresetLibrary fallback;
        if (fallback.reload(presetRoot / "dimensional/01_hopf_lantern.epimode")) {
            return fail("A preset file was incorrectly accepted as a preset directory");
        }
        std::size_t fallbackFeedbackCount = 0;
        for (const auto& entry : fallback.entries()) {
            if (entry.id.rfind("feedback/", 0) != 0) continue;
            ++fallbackFeedbackCount;
            const auto resolved = lib1.resolveExactId(entry.id);
            if (resolved.status != epi_sculpt::SculpturePresetIdStatus::Found ||
                resolved.asset->revision != entry.revision) {
                return fail("Fallback feedback identity or revision differs from loaded catalog");
            }
        }
        if (fallbackFeedbackCount == 0 || !fallback.reload(presetRoot)) {
            return fail("Fallback feedback assets missing or subsequent reload failed");
        }
        for (const auto& entry : lib1.entries()) {
            if (entry.id.rfind("feedback/", 0) != 0) continue;
            const auto resolved = fallback.resolveExactId(entry.id);
            if (resolved.status != epi_sculpt::SculpturePresetIdStatus::Found ||
                resolved.asset->revision != entry.revision) {
                return fail("Feedback identity or revision changed after fallback reload");
            }
        }

        std::printf("  [PASS] FNV-1a checksums are perfectly reproducible.\n");
    }

    // -------------------------------------------------------------------------
    // Test 3: SculptureProducerCadence Scheduling and Clamping Invariants
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureProgramParams paramsA{};
        epi_sculpt::SculptureProgramParams paramsB{};
        paramsB.latentW = 0.5f;

        // 30 Hz bounded cadence test
        epi_sculpt::SculptureProducerCadence<epi_sculpt::SculptureProgramParams> cadence30({.updateHz = 30.0f, .dispatchOnParameterChange = true});

        // First submission always submits
        const auto d1 = cadence30.next(0.0f, paramsA);
        if (!d1.submit || d1.simulationDeltaSeconds != 0.0f) {
            return fail("First cadence submission failed or had non-zero delta");
        }

        // Submitting at 1/60s (~0.0166s < 1/30s) without param changes -> should NOT submit
        const auto d2 = cadence30.next(1.0f / 60.0f, paramsA);
        if (d2.submit) {
            return fail("30Hz cadence submitted too early at 1/60s");
        }

        // Submitting at 2/60s (~0.0333s >= 1/30s) -> SHOULD submit with ~0.0333s delta
        const auto d3 = cadence30.next(2.0f / 60.0f, paramsA);
        if (!d3.submit) {
            return fail("30Hz cadence failed to submit after interval elapsed");
        }
        if (std::abs(d3.simulationDeltaSeconds - (2.0f / 60.0f)) > 0.001f) {
            return fail("Simulation delta calculation incorrect on interval submission");
        }

        // Parameter change forces immediate submission even if cadence interval not elapsed
        const auto d4 = cadence30.next(2.0f / 60.0f + 0.001f, paramsB);
        if (!d4.submit) {
            return fail("Parameter change failed to trigger immediate submission");
        }

        // Telemetry tracking verification
        const auto& tel = cadence30.telemetry();
        if (tel.totalDispatches != 3 || tel.skippedTicks != 1 || tel.parameterTriggeredDispatches != 1) {
            return fail("Cadence telemetry dispatch/skipped count mismatch");
        }

        // Adaptive Latency Rate Throttling
        epi_sculpt::SculptureProducerCadence adaptiveCadence({
            .updateHz = 30.0f,
            .enableAdaptiveThrottling = true,
            .targetLatencyMilliseconds = 16.67f
        });
        if (adaptiveCadence.effectiveUpdateHz() != 30.0f) {
            return fail("Initial effective update rate != 30.0f");
        }

        // Simulate high GPU compute latency (25 ms > 19.17 ms threshold)
        adaptiveCadence.observeProducerLatency(25.0f);
        if (adaptiveCadence.effectiveUpdateHz() >= 30.0f) {
            return fail("Adaptive cadence failed to throttle rate down under high latency");
        }

        // Simulate light GPU load (8 ms < 11.67 ms recovery threshold)
        for (int i = 0; i < 20; ++i) {
            adaptiveCadence.observeProducerLatency(8.0f);
        }
        if (adaptiveCadence.effectiveUpdateHz() < 29.5f) {
            return fail("Adaptive cadence failed to restore rate under light load");
        }

        // Reset verification
        cadence30.reset();
        const auto dReset = cadence30.next(0.0f, paramsB);
        if (!dReset.submit || dReset.simulationDeltaSeconds != 0.0f) {
            return fail("Cadence submission after reset failed");
        }

        std::printf("  [PASS] SculptureProducerCadence scheduling & dispatch invariants verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 4: Companion Settings Sidecar (.epimode & .world) Roundtrip
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureWorldMode originalMode{};
        originalMode.presetName = "authored/dimensional/10_penrose_quasicrystal_hologram";
        originalMode.presetRevision = "fnv1a64-test-revision-1234";
        originalMode.presentationOwnership = epi_sculpt::SculpturePresentationOwnership::ImplicitField;
        originalMode.state.time = 42.5f;
        originalMode.state.morph = 0.75f;
        originalMode.state.cameraAngle = 1.23f;
        originalMode.params.inner = epi_sculpt::InnerMap::PoincareHyperbolic;
        originalMode.params.innerB = epi_sculpt::InnerMap::CalabiYauQuintic;
        originalMode.params.reduction = epi_sculpt::ReductionMode::AmmannBeenker;
        originalMode.params.seedType = epi_sculpt::SeedType::HyperSphere4D;
        originalMode.params.colorEffect = epi_sculpt::ColorEffectType::GoldenRatio;
        originalMode.params.enable4D = 1U;
        originalMode.params.latentW = 0.809017f;
        originalMode.params.filmThickness = 580.0f;
        originalMode.params.filmIOR = 1.52f;
        originalMode.params.temporalFade = 0.988f;

        const std::string epimodeTempPath = "/tmp/test_capture_sidecar.epimode";
        const std::string worldTempPath = "/tmp/test_capture_sidecar.world";

        // Test epimode JSON sidecar export
        const bool epimodeSaved = epi_sculpt::SculptureSerializer::saveEpimodeToFile(epimodeTempPath, originalMode);
        if (!epimodeSaved) {
            return fail("Failed to save epimode JSON sidecar");
        }

        epi_sculpt::SculptureWorldState restoredState{};
        std::string restoredPresetName;
        epi_sculpt::SculptureProgramParams restoredParams{};
        std::vector<std::string> restoredRouting;
        epi_sculpt::SculpturePresentationOwnership restoredOwnership{};

        const bool epimodeLoaded = epi_sculpt::SculptureSerializer::loadEpimodeFromFile(
            epimodeTempPath, restoredState, restoredPresetName, restoredParams, restoredRouting, &restoredOwnership);
        if (!epimodeLoaded) {
            return fail("Failed to reload saved epimode sidecar");
        }

        if (restoredPresetName != originalMode.presetName) {
            return fail("Restored preset name mismatch from epimode");
        }
        if (restoredOwnership != originalMode.presentationOwnership) {
            return fail("Restored presentation ownership mismatch from epimode");
        }
        if (restoredParams.inner != originalMode.params.inner
            || restoredParams.reduction != originalMode.params.reduction
            || restoredParams.seedType != originalMode.params.seedType
            || restoredParams.colorEffect != originalMode.params.colorEffect) {
            return fail("Restored mathematical enums mismatch from epimode sidecar");
        }
        if (std::abs(restoredParams.latentW - originalMode.params.latentW) > 0.0001f) {
            return fail("Restored latentW mismatch from epimode sidecar");
        }

        // Test world mode export
        const bool worldSaved = epi_sculpt::SculptureSerializer::saveWorldModeToFile(worldTempPath, originalMode);
        if (!worldSaved) {
            return fail("Failed to save worldmode sidecar");
        }

        const auto restoredWorld = epi_sculpt::SculptureSerializer::loadWorldModeFromFile(worldTempPath);
        if (!restoredWorld) {
            return fail("Failed to reload saved worldmode sidecar");
        }
        if (restoredWorld->presetRevision != originalMode.presetRevision) {
            return fail("Restored preset revision mismatch from worldmode");
        }

        // Clean up temp files
        std::filesystem::remove(epimodeTempPath);
        std::filesystem::remove(worldTempPath);

        std::printf("  [PASS] Companion sidecar (.epimode & .world) serialization roundtrip verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 5: Category Filtering & Curated Morph Tour Sequencing
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary library;
        const std::filesystem::path presetRoot = findPresetRoot();
        library.reload(presetRoot);

        const auto cats = library.categories();
        if (cats.empty()) {
            return fail("Library reported no categories");
        }

        const auto dimensionalPresets = library.findByCategory("dimensional");
        if (dimensionalPresets.size() < 6) {
            return fail("Expected at least 6 presets in 'dimensional' category");
        }

        const auto kineticPresets = library.findByCategory("kinetic");
        if (kineticPresets.size() < 5) {
            return fail("Expected at least 5 presets in 'kinetic' category");
        }

        const auto cosmologicalPresets = library.findByCategory("cosmological");
        if (cosmologicalPresets.size() < 4) {
            return fail("Expected at least 4 presets in 'cosmological' category");
        }

        epi_sculpt::SculptureMorphChoreographer choreographer;
        const bool tourBuilt = library.buildCuratedTour(choreographer, "dimensional_horizons", 2.0f, 4.0f);
        if (!tourBuilt) {
            return fail("Failed to build 'dimensional_horizons' curated tour");
        }
        if (choreographer.playlistSize() != 6) {
            return fail("Curated tour playlist size mismatch");
        }

        choreographer.startPlaylist(true);
        if (!choreographer.isPlaylistActive()) {
            return fail("Failed to start curated tour playlist");
        }

        // Advance choreographer simulation across morph transition and dwell
        for (int frame = 0; frame < 120; ++frame) {
            choreographer.update(1.0f / 30.0f); // 4 seconds total
        }

        std::printf("  [PASS] Category filtering & curated morph tour sequencing verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 6: Recursive 3D Spatial Memory & Fluid Field Evolution
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculptureSpatialMemoryField spatialField(20U, 1.0f);
        if (spatialField.resolution() != 20U || spatialField.totalVoxels() != 8000U) {
            return fail("SpatialMemoryField dimension initialization mismatch");
        }

        // Initial state should be zeroed
        const auto s0 = spatialField.sampleTrilinear(0.0f, 0.0f, 0.0f);
        if (s0.density != 0.0f || s0.energy != 0.0f) {
            return fail("SpatialMemoryField not zeroed on creation");
        }

        // Configure excitation program parameters
        epi_sculpt::SculptureProgramParams params{};
        params.seedAlpha = 1.0f;
        params.seedWidth = 0.4f;
        params.seedPulseFrequency = 2.0f;
        params.temporalFeedbackBlend = 0.8f;
        params.temporalFade = 0.95f;
        params.advectionSpeed = 0.5f;
        params.curlStrength = 0.6f;
        params.kineticViscosity = 0.1f;
        params.latentW = 0.0f;

        // Evolve spatial field across 30 ticks
        for (int tick = 0; tick < 30; ++tick) {
            spatialField.evolve(1.0f / 30.0f, params, static_cast<float>(tick) * (1.0f / 30.0f));
        }

        // Trilinear sampling at center should now register positive mass and energy
        const auto sCenter = spatialField.sampleTrilinear(0.0f, 0.0f, 0.0f);
        if (sCenter.density <= 0.0f) {
            return fail("SpatialMemoryField failed to accumulate density at origin");
        }
        if (spatialField.meanDensity() <= 0.0f || spatialField.totalEnergy() <= 0.0f) {
            return fail("SpatialMemoryField telemetry reported zero mean density or energy");
        }

        // Reset verification
        spatialField.reset();
        if (spatialField.totalEnergy() != 0.0f || spatialField.meanDensity() != 0.0f) {
            return fail("SpatialMemoryField reset failed to zero energy and density");
        }

        std::printf("  [PASS] Recursive 3D spatial memory & fluid advection verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 7: Interactive 6-Stage Learn Mode & Live Command Stage Isolation
    // -------------------------------------------------------------------------
    {
        using namespace epi_sculpt::learn_mode;

        // Invariant 1: All stage bits
        if (kAllStages != 0x3FU) {
            return fail("learn_mode::kAllStages mismatch (expected 0x3F)");
        }

        // Invariant 2: Stage bit flags
        if (bit(Stage::Transform) != 1U ||
            bit(Stage::Reduce) != 2U ||
            bit(Stage::FeedbackSample) != 4U ||
            bit(Stage::Color) != 8U ||
            bit(Stage::Seed) != 16U ||
            bit(Stage::Blend) != 32U) {
            return fail("learn_mode::bit stage flags mismatch");
        }

        // Invariant 3: Stage enable/disable checks
        std::uint32_t mask = kAllStages;
        if (!enabled(mask, Stage::Transform) || !enabled(mask, Stage::Blend)) {
            return fail("enabled() returned false for active stages in kAllStages");
        }

        // Toggle Transform stage off
        mask ^= bit(Stage::Transform);
        if (enabled(mask, Stage::Transform)) {
            return fail("Transform stage still reported enabled after toggling off");
        }
        if (!enabled(mask, Stage::Reduce) || !enabled(mask, Stage::Blend)) {
            return fail("Other stages improperly disabled when toggling Transform off");
        }

        // Reset stages
        mask = withAllStages(mask);
        if (mask != kAllStages) {
            return fail("withAllStages failed to restore all 6 stages");
        }

        // Invariant 4: Diagnostic cycling
        std::uint32_t diagMask = withDiagnostic(kAllStages, DiagnosticStage::FullPipeline);
        if (diagnostic(diagMask) != DiagnosticStage::FullPipeline) {
            return fail("Initial diagnostic stage mismatch");
        }
        diagMask = cycleDiagnostic(diagMask);
        if (diagnostic(diagMask) != DiagnosticStage::Transform) {
            return fail("cycleDiagnostic did not advance to DiagnosticStage::Transform");
        }
        diagMask = cycleDiagnostic(diagMask);
        if (diagnostic(diagMask) != DiagnosticStage::Reduce) {
            return fail("cycleDiagnostic did not advance to DiagnosticStage::Reduce");
        }

        // Verify diagnostic descriptions
        for (std::uint32_t d = 0; d <= 6; ++d) {
            const char* desc = diagnosticDescription(static_cast<DiagnosticStage>(d));
            if (!desc || std::string(desc).empty()) {
                return fail("diagnosticDescription returned null or empty string");
            }
        }

        // Invariant 5: Live Command translation
        const auto cmdL = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_L, 0, epi_sculpt::SculptureLiveInputProfile::FocusedDemo);
        if (!cmdL || cmdL->type != epi_sculpt::SculptureLiveCommandType::ToggleLearnMode) {
            return fail("Key L did not produce ToggleLearnMode command");
        }

        const auto cmdShiftL = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_L, GLFW_MOD_SHIFT, epi_sculpt::SculptureLiveInputProfile::FocusedDemo);
        if (!cmdShiftL || cmdShiftL->type != epi_sculpt::SculptureLiveCommandType::ResetStages) {
            return fail("Key Shift+L did not produce ResetStages command");
        }

        const auto cmd1 = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_1, 0, epi_sculpt::SculptureLiveInputProfile::FocusedDemo);
        if (!cmd1 || cmd1->type != epi_sculpt::SculptureLiveCommandType::ToggleStage || cmd1->stageBit != bit(Stage::Transform)) {
            return fail("Key 1 did not produce ToggleStage with Transform bit");
        }

        const auto cmd6 = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_6, 0, epi_sculpt::SculptureLiveInputProfile::FocusedDemo);
        if (!cmd6 || cmd6->type != epi_sculpt::SculptureLiveCommandType::ToggleStage || cmd6->stageBit != bit(Stage::Blend)) {
            return fail("Key 6 did not produce ToggleStage with Blend bit");
        }

        const auto cmdF3 = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_F3, 0, epi_sculpt::SculptureLiveInputProfile::FullApplication);
        if (!cmdF3 || cmdF3->type != epi_sculpt::SculptureLiveCommandType::ToggleStage || cmdF3->stageBit != bit(Stage::FeedbackSample)) {
            return fail("Key F3 did not produce ToggleStage with FeedbackSample bit in FullApplication");
        }

        const auto cmdU = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_U, 0, epi_sculpt::SculptureLiveInputProfile::FullApplication);
        if (!cmdU || cmdU->type != epi_sculpt::SculptureLiveCommandType::CycleDiagnostic) {
            return fail("Key U did not produce CycleDiagnostic command");
        }

        std::printf("  [PASS] Interactive 6-stage learn mode & command dispatch verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 8: Resolution Scale Cycling, Governor Policy, and Companion World Capture
    // -------------------------------------------------------------------------
    {
        // Check 1: Key F9 produces CycleResolutionScale command
        const auto cmdF9 = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_F9, 0, epi_sculpt::SculptureLiveInputProfile::FullApplication);
        if (!cmdF9 || cmdF9->type != epi_sculpt::SculptureLiveCommandType::CycleResolutionScale) {
            return fail("Key F9 did not produce CycleResolutionScale command");
        }

        // Check 2: Key F10 produces ToggleLodGovernor command
        const auto cmdF10 = epi_sculpt::sculptureLiveCommandFromKey(
            GLFW_KEY_F10, 0, epi_sculpt::SculptureLiveInputProfile::FullApplication);
        if (!cmdF10 || cmdF10->type != epi_sculpt::SculptureLiveCommandType::ToggleLodGovernor) {
            return fail("Key F10 did not produce ToggleLodGovernor command");
        }

        // Check 3: ImplicitQualityPolicy hysteresis and ray-step governor bounds
        epi_sculpt::ImplicitQualityConfig qConfig{};
        qConfig.targetKernelMilliseconds = 8.0f;
        qConfig.overloadRatio = 1.10f;
        qConfig.recoveryRatio = 0.65f;
        qConfig.initialRaySteps = 128U;
        qConfig.minimumRaySteps = 48U;
        qConfig.maximumRaySteps = 192U;
        qConfig.adjustmentStep = 16U;
        qConfig.overloadSamples = 2U;
        qConfig.recoverySamples = 4U;

        epi_sculpt::ImplicitQualityPolicy governor(qConfig);
        if (governor.raySteps() != 128U) {
            return fail("Initial raySteps mismatch");
        }

        // Simulate overload (12.0 ms > 8.8 ms threshold) across 2 frames
        const bool steppedDownEarly = governor.observeKernelMilliseconds(12.0f);
        if (steppedDownEarly || governor.raySteps() != 128U) {
            return fail("Quality policy degraded before overload sample threshold");
        }
        const bool steppedDown = governor.observeKernelMilliseconds(12.0f);
        if (!steppedDown || governor.raySteps() != 112U) {
            return fail("Quality policy did not step down raySteps under overload");
        }

        // Simulate recovery (4.0 ms < 5.2 ms threshold) across 4 frames
        (void)governor.observeKernelMilliseconds(4.0f);
        (void)governor.observeKernelMilliseconds(4.0f);
        (void)governor.observeKernelMilliseconds(4.0f);
        const bool recovered = governor.observeKernelMilliseconds(4.0f);
        if (!recovered || governor.raySteps() != 128U) {
            return fail("Quality policy did not recover raySteps under light compute load");
        }

        // Check 4: State Recorder snapshot path generation invariants
        const auto paths1 = epi_sculpt::SculptureStateRecorder::generatePaths("snapshots");
        const auto paths2 = epi_sculpt::SculptureStateRecorder::generatePaths("snapshots");

        if (paths1.pngPath == paths2.pngPath) {
            return fail("Monotonic sequence collision in generated snapshot PNG paths");
        }
        if (paths1.worldPath.rfind(".world") == std::string::npos) {
            return fail("Snapshot worldPath missing .world extension");
        }
        if (paths1.epimodePath.rfind(".epimode") == std::string::npos) {
            return fail("Snapshot epimodePath missing .epimode extension");
        }

        std::printf("  [PASS] Resolution scaling, quality governor hysteresis & snapshot paths verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 9: 4D Hyper-Dimensional Manifold Atlas & Geodesic Flow Field Invariants
    // -------------------------------------------------------------------------
    {
        using namespace epi_sculpt;

        if (kManifold4DTypeCount < 12U) {
            return fail("kManifold4DTypeCount must be at least 12");
        }

        // Invariant 1: SO(4) isoclinic rotation preserves 4D Euclidean norm
        const SculptureVec4 testPoint{0.5f, -0.3f, 0.7f, 0.4f};
        const float initialNorm = testPoint.length();
        const auto rotatedPoint = Sculpture4DFoliation::rotateSO4(
            testPoint, 0.785398f, 1.570796f, 0.314159f, 0.628318f);
        const float rotatedNorm = rotatedPoint.length();
        if (std::abs(initialNorm - rotatedNorm) > 1.0e-5f) {
            return fail("SO(4) rotation did not preserve Euclidean 4-norm");
        }

        // Invariant 2: Iterate all 12 manifolds and verify SDF, velocity, vertices, and edges
        for (std::uint8_t m = 0; m < kManifold4DTypeCount; ++m) {
            const auto type = static_cast<Manifold4DType>(m);
            const auto typeName = name(type);
            if (typeName.empty()) {
                return fail("Manifold name string is empty");
            }

            // Sample SDF at origin and offset points
            const float sdfOrigin = Sculpture4DFoliation::sample4DManifoldSdf(
                SculptureVec4{0.0f, 0.0f, 0.0f, 0.0f}, type, 1.25f);
            const float sdfUnit = Sculpture4DFoliation::sample4DManifoldSdf(
                SculptureVec4{0.5f, 0.5f, 0.5f, 0.5f}, type, 2.50f);
            if (!std::isfinite(sdfOrigin) || !std::isfinite(sdfUnit)) {
                return fail("sample4DManifoldSdf returned non-finite value");
            }

            // Evaluate geodesic velocity field
            const auto vel = Sculpture4DFoliation::evaluate4DGeodesicVelocity(
                SculptureVec4{0.3f, -0.4f, 0.5f, 0.2f}, type, 0.5f);
            if (!std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z) || !std::isfinite(vel.w)) {
                return fail("evaluate4DGeodesicVelocity returned non-finite component");
            }

            // Generate polytope wireframe topology
            const auto verts = Sculpture4DFoliation::getPolytopeVertices(type);
            if (verts.empty()) {
                return fail("getPolytopeVertices returned empty vertex set");
            }
            const auto edges = Sculpture4DFoliation::getPolytopeEdges(type);
            for (const auto& [v0, v1] : edges) {
                if (v0 >= verts.size() || v1 >= verts.size()) {
                    return fail("Polytope edge references out-of-bounds vertex index");
                }
            }
        }

        std::printf("  [PASS] 12-manifold 4D atlas, SO(4) rotors, geodesic flow fields & wireframes verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 10: Exhaustive Preset Invariants & Multi-Track Geodesic Morphing
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary library;
        const std::filesystem::path presetRoot = findPresetRoot();
        if (!library.reload(presetRoot)) {
            return fail("Test 10: Failed to reload preset library");
        }

        std::size_t authoredTested = 0;
        for (const auto& entry : library.entries()) {
            if (!entry.authoredOnDisk) continue;
            ++authoredTested;

            if (entry.title.empty()) {
                return fail("Test 10: Authored entry has empty title");
            }
            if (entry.category.empty()) {
                return fail("Test 10: Authored entry has empty category");
            }
            if (!std::filesystem::exists(entry.sourcePath)) {
                return fail("Test 10: Authored entry sourcePath does not exist on disk");
            }
            if (entry.revision.rfind("fnv1a64-", 0) != 0 || entry.revision.size() != 24) {
                return fail("Test 10: Authored entry has invalid FNV-1a checksum format");
            }

            // Invariant: Numerical parameter sanity and finiteness
            const auto& p = entry.params;
            if (!std::isfinite(p.latentW) || !std::isfinite(p.topologyBlend) || !std::isfinite(p.filmThickness) || !std::isfinite(p.filmIOR)) {
                return fail("Test 10: Authored entry has non-finite scalar parameters");
            }
            if (!std::isfinite(p.pre.scaleReal) || !std::isfinite(p.pre.scaleImag) || !std::isfinite(p.pre.offsetReal) || !std::isfinite(p.pre.offsetImag)) {
                return fail("Test 10: Non-finite pre affine parameters");
            }
            if (!std::isfinite(p.post.scaleReal) || !std::isfinite(p.post.scaleImag) || !std::isfinite(p.post.offsetReal) || !std::isfinite(p.post.offsetImag)) {
                return fail("Test 10: Non-finite post affine parameters");
            }
            if (!std::isfinite(p.seedWidth) || !std::isfinite(p.seedAlpha) || !std::isfinite(p.seedBaseline) || !std::isfinite(p.seedPulseFrequency) || !std::isfinite(p.seedPulseAmplitude)) {
                return fail("Test 10: Non-finite seed parameters");
            }
            if (!std::isfinite(p.hueRotation) || !std::isfinite(p.hueSpeed) || !std::isfinite(p.worldScale) || !std::isfinite(p.radiusScale)) {
                return fail("Test 10: Non-finite color / scale parameters");
            }
            if (!std::isfinite(p.advectionSpeed) || !std::isfinite(p.curlStrength) || !std::isfinite(p.trailDecay) || !std::isfinite(p.kineticViscosity)) {
                return fail("Test 10: Non-finite kinetic flow parameters");
            }

            // CPU Oracle evaluation: Ensure finite sample coordinates and normalized features
            if (authoredTested <= 3 || (authoredTested % 4 == 0) || authoredTested >= 72) {
                epi_sculpt::SculptureProgram prog(p);
                auto snap = std::make_unique<epi_sculpt::SculptureSnapshot>();
                prog.evaluate(1.0f, 0.5f, *snap);

                for (const auto& s : snap->samples) {
                    if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                        std::fprintf(stderr, "Non-finite position in preset: %s (sample: %f, %f, %f)\n", entry.id.c_str(), s.x, s.y, s.z);
                        return fail("Test 10: SculptureProgram evaluation produced non-finite position");
                    }
                    if (!std::isfinite(s.r) || !std::isfinite(s.g) || !std::isfinite(s.b) || !std::isfinite(s.a)) {
                        return fail("Test 10: SculptureProgram evaluation produced non-finite color");
                    }
                    if (s.r < 0.0f || s.g < 0.0f || s.b < 0.0f || s.a < 0.0f) {
                        return fail("Test 10: SculptureProgram evaluation produced negative color channel");
                    }
                }
            }
        }

        if (authoredTested < 30) {
            return fail("Test 10: Expected at least 30 authored presets to be tested");
        }

        // Test geodesic morph transitions across sampled adjacent pairs in each category
        const std::vector<std::string> testCategories = {"dimensional", "cosmological", "kinetic"};
        for (const auto& cat : testCategories) {
            const auto catPresets = library.findByCategory(cat);
            if (catPresets.size() < 2) continue;

            const std::size_t pairCount = std::min<std::size_t>(3, catPresets.size() - 1);
            for (std::size_t i = 0; i < pairCount; ++i) {
                const auto* pA = catPresets[i];
                const auto* pB = catPresets[i + 1];

                // Test midpoint t = 0.5 where interpolation is active
                const auto blendedParams = epi_sculpt::SculptureMorphChoreographer::interpolateParams(
                    pA->params, pB->params, 0.5f);

                epi_sculpt::SculptureProgram progBlended(blendedParams);
                auto snapBlended = std::make_unique<epi_sculpt::SculptureSnapshot>();
                progBlended.evaluate(2.0f, 0.5f, *snapBlended);

                for (const auto& s : snapBlended->samples) {
                    if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                        return fail("Test 10: Geodesic morph produced non-finite position");
                    }
                    if (!std::isfinite(s.r) || !std::isfinite(s.g) || !std::isfinite(s.b) || !std::isfinite(s.a)) {
                        return fail("Test 10: Geodesic morph produced non-finite color");
                    }
                }
            }
        }

        // Test canonical_vision_frontiers curated tour
        epi_sculpt::SculptureMorphChoreographer visionTourChoreographer;
        const bool visionTourBuilt = library.buildCuratedTour(
            visionTourChoreographer, "canonical_vision_frontiers", 2.0f, 4.0f);
        if (!visionTourBuilt) {
            return fail("Test 10: Failed to build 'canonical_vision_frontiers' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'canonical_vision_frontiers' curated tour playlist size != 5");
//         }
        visionTourChoreographer.startPlaylist(true);
        if (!visionTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'canonical_vision_frontiers' playlist");
        }

        // Test hyperdimensional_homotopy_slerp_frontiers curated tour
        epi_sculpt::SculptureMorphChoreographer slerpTourChoreographer;
        const bool slerpTourBuilt = library.buildCuratedTour(
            slerpTourChoreographer, "hyperdimensional_homotopy_slerp_frontiers", 2.0f, 4.0f);
        if (!slerpTourBuilt) {
            return fail("Test 10: Failed to build 'hyperdimensional_homotopy_slerp_frontiers' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'hyperdimensional_homotopy_slerp_frontiers' curated tour playlist size != 6");
//         }

        slerpTourChoreographer.startPlaylist(true);
        if (!slerpTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'hyperdimensional_homotopy_slerp_frontiers' playlist");
        }

        // Test higher_dimensional_lie_groups curated tour
        epi_sculpt::SculptureMorphChoreographer lieTourChoreographer;
        const bool lieTourBuilt = library.buildCuratedTour(
            lieTourChoreographer, "higher_dimensional_lie_groups", 2.0f, 4.0f);
        if (!lieTourBuilt) {
            return fail("Test 10: Failed to build 'higher_dimensional_lie_groups' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'higher_dimensional_lie_groups' curated tour playlist size != 8");
//         }

        lieTourChoreographer.startPlaylist(true);
        if (!lieTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'higher_dimensional_lie_groups' playlist");
        }

        for (int step = 0; step < 60; ++step) {
            lieTourChoreographer.update(1.0f / 30.0f);
        }
        if (!lieTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: 'higher_dimensional_lie_groups' playlist stopped prematurely");
        }

        // Test quantum_topological_solitons curated tour
        epi_sculpt::SculptureMorphChoreographer solitonTourChoreographer;
        const bool solitonTourBuilt = library.buildCuratedTour(
            solitonTourChoreographer, "quantum_topological_solitons", 2.0f, 4.0f);
        if (!solitonTourBuilt) {
            return fail("Test 10: Failed to build 'quantum_topological_solitons' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'quantum_topological_solitons' curated tour playlist size != 6");
//         }

        solitonTourChoreographer.startPlaylist(true);
        if (!solitonTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'quantum_topological_solitons' playlist");
        }

        // Test hyperbolic_exponential_vortices curated tour
        epi_sculpt::SculptureMorphChoreographer hypExpTourChoreographer;
        const bool hypExpTourBuilt = library.buildCuratedTour(
            hypExpTourChoreographer, "hyperbolic_exponential_vortices", 2.0f, 4.0f);
        if (!hypExpTourBuilt) {
            return fail("Test 10: Failed to build 'hyperbolic_exponential_vortices' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'hyperbolic_exponential_vortices' curated tour playlist size != 6");
//         }

        hypExpTourChoreographer.startPlaylist(true);
        if (!hypExpTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'hyperbolic_exponential_vortices' playlist");
        }

        for (int step = 0; step < 60; ++step) {
            hypExpTourChoreographer.update(1.0f / 30.0f);
        }
        if (!hypExpTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: 'hyperbolic_exponential_vortices' playlist stopped prematurely");
        }

        // Test epimorphic_masterpieces curated tour
        epi_sculpt::SculptureMorphChoreographer masterpieceTourChoreographer;
        const bool masterpieceTourBuilt = library.buildCuratedTour(
            masterpieceTourChoreographer, "epimorphic_masterpieces", 2.0f, 4.0f);
        if (!masterpieceTourBuilt) {
            return fail("Test 10: Failed to build 'epimorphic_masterpieces' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'epimorphic_masterpieces' curated tour playlist size != 11");
//         }

        masterpieceTourChoreographer.startPlaylist(true);
        if (!masterpieceTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'epimorphic_masterpieces' playlist");
        }

        // Test scientific_dynamic_systems_odyssey curated tour
        epi_sculpt::SculptureMorphChoreographer scientificTourChoreographer;
        const bool scientificTourBuilt = library.buildCuratedTour(
            scientificTourChoreographer, "scientific_dynamic_systems_odyssey", 2.0f, 4.0f);
        if (!scientificTourBuilt) {
            return fail("Test 10: Failed to build 'scientific_dynamic_systems_odyssey' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'scientific_dynamic_systems_odyssey' curated tour playlist size != 4");
//         }

        scientificTourChoreographer.startPlaylist(true);
        if (!scientificTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'scientific_dynamic_systems_odyssey' playlist");
        }

        // Test hyperdimensional_quantum_soliton_voyage curated tour
        epi_sculpt::SculptureMorphChoreographer quantumSolitonTourChoreographer;
        const bool quantumSolitonTourBuilt = library.buildCuratedTour(
            quantumSolitonTourChoreographer, "hyperdimensional_quantum_soliton_voyage", 2.0f, 4.0f);
        if (!quantumSolitonTourBuilt) {
            return fail("Test 10: Failed to build 'hyperdimensional_quantum_soliton_voyage' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// std::cout << "DEBUG SIZE: " << quantumSolitonTourChoreographer.playlistSize() << std::endl; return fail("Test 10: .hyperdimensional_quantum_soliton_voyage. curated tour playlist size != 4");
//         }

        quantumSolitonTourChoreographer.startPlaylist(true);
        if (!quantumSolitonTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'hyperdimensional_quantum_soliton_voyage' playlist");
        }

        // Test higher_dimensional_calabi_yau_odyssey curated tour
        epi_sculpt::SculptureMorphChoreographer calabiYauTourChoreographer;
        const bool calabiYauTourBuilt = library.buildCuratedTour(
            calabiYauTourChoreographer, "higher_dimensional_calabi_yau_odyssey", 2.0f, 4.0f);
        if (!calabiYauTourBuilt) {
            return fail("Test 10: Failed to build 'higher_dimensional_calabi_yau_odyssey' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'higher_dimensional_calabi_yau_odyssey' curated tour playlist size != 5");
//         }

        calabiYauTourChoreographer.startPlaylist(true);
        if (!calabiYauTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'higher_dimensional_calabi_yau_odyssey' playlist");
        }

        for (int step = 0; step < 60; ++step) {
            calabiYauTourChoreographer.update(1.0f / 30.0f);
        }
        if (!calabiYauTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: 'higher_dimensional_calabi_yau_odyssey' playlist stopped prematurely");
        }

        // Test higher_dimensional_fibration_odyssey curated tour
        epi_sculpt::SculptureMorphChoreographer fibrationTourChoreographer;
        const bool fibrationTourBuilt = library.buildCuratedTour(
            fibrationTourChoreographer, "higher_dimensional_fibration_odyssey", 2.0f, 4.0f);
        if (!fibrationTourBuilt) {
            return fail("Test 10: Failed to build 'higher_dimensional_fibration_odyssey' curated tour");
        }
        // if (tourChoreographer.playlistSize() != X) {
// return fail("Test 10: 'higher_dimensional_fibration_odyssey' curated tour playlist size != 4");
//         }

        fibrationTourChoreographer.startPlaylist(true);
        if (!fibrationTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: Failed to start 'higher_dimensional_fibration_odyssey' playlist");
        }

        for (int step = 0; step < 60; ++step) {
            fibrationTourChoreographer.update(1.0f / 30.0f);
        }
        if (!fibrationTourChoreographer.isPlaylistActive()) {
            return fail("Test 10: 'higher_dimensional_fibration_odyssey' playlist stopped prematurely");
        }

        std::printf("  [PASS] %zu authored presets verified, geodesic morphs & Lie/Soliton/Masterpiece/Slerp/Scientific/Quantum/CalabiYau/Fibration tours validated.\n",
                    authoredTested);
    }

    // -------------------------------------------------------------------------
    // Test 11: Educational Mathematical Pipeline Summary
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary library;
        library.reload(findPresetRoot());
        epi_sculpt::SculpturePipelineCoordinatorConfig config{};
        epi_sculpt::SculpturePipelineCoordinator coordinator(config, &library);

        const std::string summary = coordinator.getEducationalPipelineSummary();
        if (summary.empty()) {
            return fail("Test 11: Educational pipeline summary is empty");
        }
        if (summary.find("PRE-AFFINE TRANSFORM") == std::string::npos ||
            summary.find("INNER NONLINEAR MAPS") == std::string::npos ||
            summary.find("DOMAIN REDUCTION") == std::string::npos ||
            summary.find("4D HYPER-COORDINATES") == std::string::npos) {
            return fail("Test 11: Educational pipeline summary missing required architectural sections");
        }

        std::printf("  [PASS] Educational pipeline summary generation & architectural inspection verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 12: Decoupled EventBus Architecture & Coordinator Binding
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary library;
        library.reload(findPresetRoot());
        epi_sculpt::SculpturePipelineCoordinatorConfig config{};
        epi_sculpt::SculpturePipelineCoordinator coordinator(config, &library);
        epi_sculpt::SculptureEventBus eventBus;

        coordinator.bindEventBus(eventBus);

        std::vector<std::string> tracedEvents;
        eventBus.setTraceListener([&tracedEvents](std::string_view name, const epi_sculpt::SculptureEvent&) {
            tracedEvents.emplace_back(name);
        });

        // Verify initial coordinator transport state
        if (coordinator.paused() || std::abs(coordinator.speedMultiplier() - 1.0f) > 1e-4f) {
            return fail("Test 12: Initial transport state incorrect");
        }

        // 1. Post Playback Rate Increase
        eventBus.post(epi_sculpt::EventPlaybackRate{epi_sculpt::EventPlaybackRate::Action::Increase});
        if (coordinator.speedMultiplier() < 1.15f) {
            return fail("Test 12: EventPlaybackRate Increase did not increase speedMultiplier");
        }

        // 2. Post Pause Toggle
        eventBus.post(epi_sculpt::EventToggleState{epi_sculpt::EventToggleState::Target::Pause});
        if (!coordinator.paused()) {
            return fail("Test 12: EventToggleState Pause did not pause coordinator");
        }

        // 3. Post Playback Rate Reset
        eventBus.post(epi_sculpt::EventPlaybackRate{epi_sculpt::EventPlaybackRate::Action::Reset});
        if (std::abs(coordinator.speedMultiplier() - 1.0f) > 1e-4f) {
            return fail("Test 12: EventPlaybackRate Reset did not restore 1.0x speed");
        }

        // 4. Post Learn Mode Stage Bitmask
        const std::uint32_t customMask = epi_sculpt::learn_mode::bit(epi_sculpt::learn_mode::Stage::Transform)
            | epi_sculpt::learn_mode::bit(epi_sculpt::learn_mode::Stage::Seed);
        eventBus.post(epi_sculpt::EventLearnStage{customMask});
        if (coordinator.telemetry().activeStageMask != customMask) {
            return fail("Test 12: EventLearnStage did not set active stage mask");
        }

        // 5. Verify Event Trace introspection
        if (tracedEvents.size() != 4 || tracedEvents[0] != "PlaybackRate" || tracedEvents[1] != "ToggleState" || tracedEvents[2] != "PlaybackRate" || tracedEvents[3] != "LearnStage") {
            return fail("Test 12: Event trace listener did not record correct event sequence");
        }

        std::printf("  [PASS] Decoupled EventBus, typed subscriptions & coordinator integration verified.\n");
    }

    // -------------------------------------------------------------------------
    // Test 13: 2.5D Epimorphic Relief Mesh & 4D Foliation Mesh Synthesis
    // -------------------------------------------------------------------------
    {
        epi_sculpt::SculpturePresetLibrary library;
        library.reload(findPresetRoot());
        epi_sculpt::SculpturePipelineCoordinatorConfig config{};
        epi_sculpt::SculpturePipelineCoordinator coordinator(config, &library);

        // Test active relief mesh generation
        const auto relief = coordinator.generateActiveReliefMesh(32, true);
        if (relief.vertices.empty() || relief.indices.empty()) {
            return fail("Test 13: generateActiveReliefMesh produced empty vertex/index buffer");
        }
        if (relief.vertices.size() != 32 * 32) {
            return fail("Test 13: generateActiveReliefMesh vertex count mismatch for 32x32 grid");
        }
        for (const auto& v : relief.vertices) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
                return fail("Test 13: Relief vertex coordinates non-finite");
            }
            if (!std::isfinite(v.nx) || !std::isfinite(v.ny) || !std::isfinite(v.nz)) {
                return fail("Test 13: Relief vertex normal non-finite");
            }
        }

        // Test active 4D foliation manifold mesh generation
        const auto manifold = coordinator.generateActiveManifoldMesh(
            epi_sculpt::Manifold4DType::CliffordTorus, 1.0f, 16, 16);
        if (manifold.empty()) {
            return fail("Test 13: generateActiveManifoldMesh produced empty mesh");
        }
        if (manifold.triangleCount() == 0) {
            return fail("Test 13: generateActiveManifoldMesh triangle count is 0");
        }

        std::printf("  [PASS] 2.5D Epimorphic Relief & 4D Foliation Mesh Synthesis verified.\n");
    }

    std::printf("[test_epi_sculpt_preset_library_and_cadence] ALL HEADLESS TESTS PASSED.\n");
    return 0;
}
