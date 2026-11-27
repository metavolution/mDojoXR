#include "SculptureWorldRecipe.h"
#include "SculpturePresetLibrary.h"
#include "SculptureWorldGpuAbi.h"
#include "SculptureWorldProducer.h"
#include "SculptureWorldProfile.h"
#include "SculptureWorldProfileSidecar.h"
#include "SculptureWorldProfileReport.h"
#include "SculptureWorldProfileSession.h"
#include "SculptureWorldProfileDriver.h"
#include "SculptureWorldRenderBridge.h"
#include "SculptureDifferentialGeometry.h"
#include "SculptureVolumetricFieldCoupler.h"
#include "SculptureVolumetricMemory.h"
#include "SculptureFrameProducer.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace epi_sculpt;

namespace {

struct ExpectedWorld {
    std::string_view alias;
    WorldGeneratorKind generator;
    WorldPrimitiveKind primitive;
    std::uint32_t budget;
    std::uint8_t materialBands;
};

void test_catalog_aliases_resolve_to_dedicated_worlds() {
    constexpr ExpectedWorld worlds[] = {
        {"kuramoto_synchronization_manifold", WorldGeneratorKind::KuramotoLattice, WorldPrimitiveKind::TorusKnot, 21U, 3U},
        {"quantum_wave_interference", WorldGeneratorKind::KuramotoLattice, WorldPrimitiveKind::TorusKnot, 21U, 3U},
        {"spatial_wave_minimal_lattice", WorldGeneratorKind::KuramotoLattice, WorldPrimitiveKind::TorusKnot, 21U, 3U},
        {"hopf_fibration_drift", WorldGeneratorKind::HopfFibers, WorldPrimitiveKind::TorusKnot, 32U, 3U},
        {"exp_golden_phyllotaxis_cathedral", WorldGeneratorKind::GoldenPhyllotaxis, WorldPrimitiveKind::Cylinder, 1024U, 3U},
        {"sinh_rossler_spiral_ribbon", WorldGeneratorKind::StrangeAttractorLanterns, WorldPrimitiveKind::Cylinder, 256U, 3U},
        {"120_cell_quantum_hologram", WorldGeneratorKind::Cell120Hologram, WorldPrimitiveKind::TorusKnot, 600U, 3U},
        {"neon_bubblesphere", WorldGeneratorKind::NeonBubblesphere, WorldPrimitiveKind::TorusKnot, 2048U, 3U},
        {"bubblesphere", WorldGeneratorKind::NeonBubblesphere, WorldPrimitiveKind::TorusKnot, 2048U, 3U},
        {"neon_hopf_orb", WorldGeneratorKind::NeonBubblesphere, WorldPrimitiveKind::TorusKnot, 2048U, 3U},
        {"ammann_beenker_quasicrystal", WorldGeneratorKind::AmmannBeenkerField, WorldPrimitiveKind::Tile, 768U, 3U},
        {"faraday_chladni_resonance", WorldGeneratorKind::ChladniMembrane, WorldPrimitiveKind::Pillar, 2304U, 3U},
        {"lichtenberg_discharge", WorldGeneratorKind::LichtenbergForest, WorldPrimitiveKind::BranchSegment, 2048U, 3U},
        {"epimorphic_gyroid", WorldGeneratorKind::EpimorphicGyroidMaze, WorldPrimitiveKind::Cube, 2400U, 3U},
        {"gyroid_maze", WorldGeneratorKind::EpimorphicGyroidMaze, WorldPrimitiveKind::Cube, 2400U, 3U},
        {"gyroid_minimal_surface", WorldGeneratorKind::EpimorphicGyroidMaze, WorldPrimitiveKind::Cube, 2400U, 3U},
        {"hypercube_tesseract", WorldGeneratorKind::HypercubeTesseract, WorldPrimitiveKind::Cube, 1024U, 3U},
        {"gluon_flux", WorldGeneratorKind::HypercubeTesseract, WorldPrimitiveKind::Cube, 1024U, 3U},
        {"tesseract", WorldGeneratorKind::HypercubeTesseract, WorldPrimitiveKind::Cube, 1024U, 3U},
        {"qcd_mandala", WorldGeneratorKind::HypercubeTesseract, WorldPrimitiveKind::Cube, 1024U, 3U},
        {"flux_tube", WorldGeneratorKind::HypercubeTesseract, WorldPrimitiveKind::Cube, 1024U, 3U},
        {"neural", WorldGeneratorKind::NeuralSynapseLattice, WorldPrimitiveKind::Sphere, 15000U, 3U},
        {"spores", WorldGeneratorKind::BioluminescentSporeSwarm, WorldPrimitiveKind::Sphere, 10000U, 3U},
        {"clifford_hopf_soliton", WorldGeneratorKind::CliffordHopfSolitonLattice, WorldPrimitiveKind::TorusKnot, 1024U, 3U},
        {"penrose_twistor_foliation", WorldGeneratorKind::PenroseTwistorFoliation, WorldPrimitiveKind::TorusKnot, 1280U, 3U},
        {"lie_e8_gosset", WorldGeneratorKind::LieE8GossetLattice, WorldPrimitiveKind::Sphere, 960U, 3U},
        {"conformal_relief_25d", WorldGeneratorKind::ConformalRelief25D, WorldPrimitiveKind::Tile, 1024U, 3U},
        {"toroidal_foliation_35d", WorldGeneratorKind::ToroidalFoliation35D, WorldPrimitiveKind::TorusKnot, 1024U, 3U},
        {"dedekind_eta_quartic_soliton_lattice_4d", WorldGeneratorKind::DedekindEtaQuarticLattice4D, WorldPrimitiveKind::Sphere, 1024U, 3U},
        {"kuramoto_hyperbolic_synchronization_canopy_35d", WorldGeneratorKind::KuramotoHyperbolicCanopy35D, WorldPrimitiveKind::Pillar, 1024U, 3U},
    };

    for (const auto& expected : worlds) {
        const WorldRecipe recipe = makeWorldRecipe(expected.alias, {});
        assert(recipe.needsDedicatedGenerator());
        assert(recipe.generator == expected.generator);
        assert(recipe.primitive == expected.primitive);
        assert(recipe.instanceBudget == expected.budget);
        assert(recipe.generatorHz == 30U);
        assert(recipe.materialBandCount == expected.materialBands);
    }
}

void test_catalog_is_unique_and_aliases_resolve_to_authored_assets() {
    const auto catalog = worldCatalog();
    assert(catalog.size() >= 11U);
    std::set<std::string_view> canonicalIds;
    for (const WorldCatalogEntry& entry : catalog) {
        assert(!entry.canonicalPresetId.empty());
        assert(!entry.title.empty());
        assert(canonicalIds.insert(entry.canonicalPresetId).second);
        assert(findWorldCatalogEntry(entry.canonicalPresetId) == &entry);
        assert(findWorldCatalogEntry(entry.title) == &entry);
    }

#ifdef MGFX_EPI_SCULPT_PRESET_DIR
    SculpturePresetLibrary library;
    assert(library.reload(MGFX_EPI_SCULPT_PRESET_DIR));
    const SculpturePresetAsset* schwarzschild =
        library.find("schwarzschild_black_hole");
    assert(schwarzschild != nullptr);
    assert(schwarzschild->worldRecipe.usesImplicitField());
    assert(schwarzschild->presentationOwnership
        == SculpturePresentationOwnership::ImplicitField);
    for (const WorldCatalogEntry& entry : catalog) {
        const SculpturePresetAsset* canonical = library.find(entry.canonicalPresetId);
        if (canonical == nullptr) {
            continue;
        }
        for (const std::string_view alias : entry.aliases) {
            if (alias.empty()) continue;
            const SculpturePresetAsset* resolved = library.find(alias);
            assert(resolved != nullptr);
            if (alias.starts_with("authored/")) {
                // Alternate authored ids retain their own parameter/state
                // asset while sharing the same bounded generator family.
                assert(resolved->id == alias);
                assert(resolved->worldRecipe.generator
                    == canonical->worldRecipe.generator);
            } else {
                assert(resolved == canonical);
            }
        }
    }
#endif
}

struct ExpectedPriorityWorld {
    std::string_view canonicalPresetId;
    std::string_view dimensionalPresetId;
    std::string_view primaryAlias;
    WorldGeneratorKind generator;
    WorldPrimitiveKind primitive;
    std::uint32_t budget;
    bool uses4D;
};

void test_priority_11_canonical_worlds_catalog_and_material_roles() {
    constexpr ExpectedPriorityWorld priorityWorlds[] = {
        {"authored/dimensional/200_neon_bubblesphere",
         "authored/dimensional/200_neon_bubblesphere",
         "neon_bubblesphere",
         WorldGeneratorKind::NeonBubblesphere,
         WorldPrimitiveKind::TorusKnot,
         2048U,
         true},
        {"authored/kinetic/81_kuramoto_lattice_synchronization",
         "authored/dimensional/201_kuramoto_lattice",
         "kuramoto_synchronization_manifold",
         WorldGeneratorKind::KuramotoLattice,
         WorldPrimitiveKind::TorusKnot,
         21U,
         false},
        {"authored/dimensional/80_clifford_so4_isoclinic_fibration",
         "authored/dimensional/202_clifford_hopf",
         "hopf_fibration_drift",
         WorldGeneratorKind::HopfFibers,
         WorldPrimitiveKind::TorusKnot,
         32U,
         true},
        {"authored/cosmological/83_golden_phyllotaxis_cathedral",
         "authored/dimensional/203_golden_phyllotaxis",
         "exp_golden_phyllotaxis_cathedral",
         WorldGeneratorKind::GoldenPhyllotaxis,
         WorldPrimitiveKind::Cylinder,
         1024U,
         true},
        {"authored/kinetic/84_rossler_lorenz_strange_attractor",
         "authored/dimensional/204_rossler_lanterns",
         "sinh_rossler_spiral_ribbon",
         WorldGeneratorKind::StrangeAttractorLanterns,
         WorldPrimitiveKind::Cylinder,
         256U,
         false},
        {"authored/dimensional/86_120_cell_quantum_hologram",
         "authored/dimensional/205_cell120_hologram",
         "120_cell_quantum_hologram",
         WorldGeneratorKind::Cell120Hologram,
         WorldPrimitiveKind::TorusKnot,
         600U,
         true},
        {"authored/dimensional/85_ammann_beenker_quasicrystal_lattice",
         "authored/dimensional/206_ammann_beenker",
         "ammann_beenker_quasicrystal",
         WorldGeneratorKind::AmmannBeenkerField,
         WorldPrimitiveKind::Tile,
         768U,
         true},
        {"authored/kinetic/87_chladni_quantum_membrane",
         "authored/dimensional/207_chladni_membrane",
         "faraday_chladni_resonance",
         WorldGeneratorKind::ChladniMembrane,
         WorldPrimitiveKind::Pillar,
         2304U,
         false},
        {"authored/cosmological/88_lichtenberg_discharge_forest",
         "authored/dimensional/208_lichtenberg_forest",
         "lichtenberg_discharge",
         WorldGeneratorKind::LichtenbergForest,
         WorldPrimitiveKind::BranchSegment,
         2048U,
         true},
        {"authored/cosmological/89_epimorphic_gyroid_maze",
         "authored/dimensional/209_gyroid_maze",
         "epimorphic_gyroid",
         WorldGeneratorKind::EpimorphicGyroidMaze,
         WorldPrimitiveKind::Cube,
         2400U,
         true},
        {"authored/dimensional/127_cube_gluon_flux_mandala_4d",
         "authored/dimensional/210_hypercube_tesseract",
         "hypercube_tesseract",
         WorldGeneratorKind::HypercubeTesseract,
         WorldPrimitiveKind::Cube,
         1024U,
         true},
    };

    static_assert(std::size(priorityWorlds) == 11U);

    for (const auto& pw : priorityWorlds) {
        const WorldCatalogEntry* entry = findWorldCatalogEntry(pw.canonicalPresetId);
        assert(entry != nullptr);
        assert(entry->matches(pw.canonicalPresetId));
        assert(entry->matches(pw.dimensionalPresetId));
        assert(entry->matches(pw.primaryAlias));
        assert(entry->availability == WorldRouteAvailability::Implemented);

        const WorldRecipe recipe = entry->recipe();
        assert(recipe.needsDedicatedGenerator());
        assert(recipe.generator == pw.generator);
        assert(recipe.primitive == pw.primitive);
        assert(recipe.instanceBudget == pw.budget);
        assert(recipe.materialBandCount == 3U);
        assert(recipe.generatorHz == 30U);
        assert(recipe.uses4DProjection == pw.uses4D);

        const WorldRecipe fromAlias = makeWorldRecipe(pw.primaryAlias, {});
        assert(fromAlias.generator == pw.generator);
        assert(fromAlias.primitive == pw.primitive);
        assert(fromAlias.instanceBudget == pw.budget);
        assert(fromAlias.materialBandCount == 3U);

        const WorldRecipe fromDim = makeWorldRecipe(pw.dimensionalPresetId, {});
        assert(fromDim.generator == pw.generator);
        assert(fromDim.primitive == pw.primitive);
        assert(fromDim.instanceBudget == pw.budget);
        assert(fromDim.materialBandCount == 3U);

        // Verify 3-band material role semantic differentiation
        const WorldMaterialPalette palette = lookupWorldMaterialPalette(pw.generator);
        const auto& formBand = palette[worldMaterialRoleIndex(WorldMaterialRole::Form)];
        const auto& structBand = palette[worldMaterialRoleIndex(WorldMaterialRole::Structure)];
        const auto& accentBand = palette[worldMaterialRoleIndex(WorldMaterialRole::Accent)];
        assert(formBand.baseColor[3] == 1.0f);
        assert(structBand.baseColor[3] == 1.0f);
        assert(accentBand.baseColor[3] == 1.0f);
        assert(formBand.baseColor != accentBand.baseColor || formBand.metallic != accentBand.metallic);

        // Verify presentation preset post-processing parameters
        const WorldPresentationPreset presentation =
            lookupWorldPresentationPreset(pw.generator, entry->mirrorTopology);
        if (pw.generator == WorldGeneratorKind::EpimorphicGyroidMaze) {
            assert(!presentation.post.topologyAware);
            assert(presentation.post.fogStrengthScale == 0.65f);
            assert(presentation.post.fogDistanceDensityScale == 0.75f);
            assert(presentation.post.fogInScatterScale == 0.70f);
            assert(presentation.post.vignetteScale == 0.88f);
        } else if (pw.generator == WorldGeneratorKind::HypercubeTesseract) {
            assert(!presentation.post.topologyAware);
            assert(presentation.post.fogStrengthScale == 0.58f);
            assert(presentation.post.fogDistanceDensityScale == 0.68f);
            assert(presentation.post.fogInScatterScale == 0.62f);
            assert(presentation.post.vignetteScale == 0.82f);
        } else if (pw.generator == WorldGeneratorKind::NeonBubblesphere) {
            assert(presentation.post.topologyAware);
            assert(presentation.post.fogStrengthScale == 1.24f);
            assert(presentation.post.fogDistanceDensityScale == 1.30f);
            assert(presentation.post.fogInScatterScale == 1.18f);
            assert(presentation.post.vignetteScale == 1.23f);
        }
    }

#ifdef MGFX_EPI_SCULPT_PRESET_DIR
    SculpturePresetLibrary library;
    assert(library.reload(MGFX_EPI_SCULPT_PRESET_DIR));
    for (const auto& pw : priorityWorlds) {
        const SculpturePresetAsset* canonical = library.find(pw.canonicalPresetId);
        assert(canonical != nullptr);
        assert(canonical->presentationOwnership == SculpturePresentationOwnership::DedicatedWorld);
        assert(canonical->worldRecipe.generator == pw.generator);

        const SculpturePresetAsset* primary = library.find(pw.primaryAlias);
        assert(primary != nullptr);
        assert(primary == canonical);

        const SculpturePresetAsset* dimensional = library.find(pw.dimensionalPresetId);
        assert(dimensional != nullptr);
        assert(dimensional->worldRecipe.generator == pw.generator);
    }
#endif
}

world_gpu_abi::WorldSnapshotGpu validSnapshot(std::uint32_t generation) {
    world_gpu_abi::WorldSnapshotGpu snapshot{};
    snapshot.frame.abiVersion = world_gpu_abi::kVersion;
    snapshot.frame.byteSize = world_gpu_abi::kFrameBytes;
    snapshot.frame.generation = generation;
    snapshot.frame.activeInstanceCount = 1U;
    snapshot.recipe = world_gpu_abi::packWorldRecipe(
        makeWorldRecipe("kuramoto_synchronization_manifold", {}));
    auto& instance = snapshot.instances[0];
    instance.positionScale = {1.0f, 2.0f, 3.0f, 0.5f};
    instance.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    instance.tintEmission = {0.2f, 0.4f, 0.8f, 0.6f};
    instance.primitiveId = snapshot.recipe.primitiveId;
    instance.materialBand = 0U;
    return snapshot;
}

WorldGenerationMetrics metricsFor(
    const world_gpu_abi::WorldSnapshotGpu& snapshot) {
    return {
        .generation = snapshot.frame.generation,
        .externalSlotIndex = 0U,
        .activeInstanceCount = snapshot.frame.activeInstanceCount,
        .readbackBytes = static_cast<std::uint32_t>(offsetof(world_gpu_abi::WorldSnapshotGpu, instances)),
    };
}

void test_world_delivery_is_monotonic_and_bridge_rebuild_is_idempotent() {
    SculptureWorldProducer producer;
    auto generationOne = validSnapshot(1U);
    const auto metricsOne = metricsFor(generationOne);
    assert(producer.publishOpenClCompletion(generationOne, metricsOne));
    assert(!producer.publishOpenClCompletion(generationOne, metricsOne));

    SculptureWorldRenderBridge bridge;
    const WorldSnapshotDelivery deliveryOne = producer.latestDelivery();
    assert(deliveryOne.metrics != nullptr);
    assert(deliveryOne.metrics->matches(deliveryOne.generation));
    bridge.rebuild(deliveryOne);
    assert(bridge.generation() == 1U);
    assert(bridge.instanceCount() == 1U);
    assert(bridge.activeBatchCount() == 1U);
    assert(bridge.metrics().matches(1U));
    assert(bridge.metrics().acceptedInstanceCount == 1U);

    // Same-generation content is immutable; a repeated presentation call is
    // intentionally a no-op and cannot replace the established batch.
    bridge.rebuild(deliveryOne);
    assert(bridge.generation() == 1U);

    auto generationTwo = validSnapshot(2U);
    assert(producer.publishOpenClCompletion(generationTwo, metricsFor(generationTwo)));
    bridge.rebuild(producer.latestDelivery());
    assert(bridge.generation() == 2U);
}

void test_unknown_alias_preserves_compact_route() {
    const WorldRecipe recipe = makeWorldRecipe("not-a-world", {});
    assert(!recipe.needsDedicatedGenerator());
    assert(recipe.generator == WorldGeneratorKind::OrbitSamples);
}

void test_schwarzschild_preset_resolves_to_implicit_route() {
    const WorldCatalogEntry* entry =
        findAvailableWorldCatalogEntry("schwarzschild_black_hole");
    assert(entry != nullptr);
    assert(entry->presentation == WorldPresentationKind::ImplicitField);
    assert(entry->delivery == WorldRecipeDelivery::ExistingCompactPath);

    const WorldRecipe recipe = makeWorldRecipe(
        "authored/cosmological/93_schwarzschild_black_hole", {});
    assert(recipe.presentation == WorldPresentationKind::ImplicitField);
    assert(recipe.delivery == WorldRecipeDelivery::ExistingCompactPath);
    assert(!recipe.needsDedicatedGenerator());
    assert(recipe.generatorHz == 20U);
}

WorldProfileIdentity profileIdentity(std::uint32_t budget = 21U) {
    WorldProfileIdentity identity{};
    identity.canonicalPresetId = "authored/dimensional/80_clifford_so4_isoclinic_fibration";
    identity.sourceRevision = "catalog-v1";
    identity.requestedRecipe = makeWorldRecipe("hopf_fibration_drift", {});
    identity.effectiveRecipe = identity.requestedRecipe;
    identity.effectiveRecipe.instanceBudget = budget;
    identity.openClDeviceId = "opencl-device-uuid";
    identity.vulkanDeviceId = "vulkan-device-uuid";
    identity.qualityTier = "high";
    identity.viewConfiguration = "mono";
    return identity;
}

WorldPresentationMetrics presentationFor(std::uint32_t generation,
                                         float milliseconds = 0.75f) {
    return {.generation = generation, .submitCpuMilliseconds = milliseconds};
}

void test_world_profile_accepts_only_complete_new_generations() {
    SculptureWorldProfile profile(profileIdentity());
    WorldGenerationMetrics generation{
        .generation = 7U,
        .activeInstanceCount = 21U,
        .readbackBytes = 4096U,
        .queueToDeliveryMilliseconds = 6.0f,
        .kernelMilliseconds = 3.0f,
        .readbackMilliseconds = 1.0f,
    };
    WorldBridgeMetrics bridge{
        .generation = 7U,
        .sourceInstanceCount = 21U,
        .acceptedInstanceCount = 21U,
        .activeBatchCount = 1U,
        .rebuildMilliseconds = 2.0f,
    };

    const auto presentation = presentationFor(generation.generation);
    assert(profile.observe(generation, bridge, &presentation));
    assert(!profile.observe(generation, bridge, &presentation));

    WorldBridgeMetrics incompleteBridge = bridge;
    incompleteBridge.generation = 0U;
    WorldGenerationMetrics nextGeneration = generation;
    nextGeneration.generation = 8U;
    assert(!profile.observe(nextGeneration, incompleteBridge));

    const WorldProfileSummary& summary = profile.summary();
    assert(summary.acceptedGenerationCount == 1U);
    assert(summary.firstGeneration == 7U);
    assert(summary.lastGeneration == 7U);
    assert(summary.kernel.sampleCount == 1U);
    assert(summary.kernel.meanMilliseconds == 3.0f);
    assert(summary.presentationSubmitCpu.meanMilliseconds == 0.75f);
}

void test_world_profile_preserves_unavailable_timing_and_identity() {
    SculptureWorldProfile profile(profileIdentity());
    WorldGenerationMetrics generation{.generation = 11U};
    WorldBridgeMetrics bridge{.generation = 11U};
    assert(profile.observe(generation, bridge));

    const WorldProfileSummary& summary = profile.summary();
    assert(summary.queueToDelivery.sampleCount == 0U);
    assert(summary.queueToDelivery.meanMilliseconds
        == WorldProfileTiming::kUnavailableMilliseconds);
    assert(summary.bridgeRebuild.sampleCount == 0U);
    assert(summary.identity.matches(profileIdentity()));
    assert(!summary.identity.matches(profileIdentity(22U)));
}

void test_world_profile_sidecar_is_human_readable_and_explicit() {
    SculptureWorldProfile profile(profileIdentity());
    WorldGenerationMetrics generation{.generation = 12U, .kernelMilliseconds = 4.0f};
    WorldBridgeMetrics bridge{.generation = 12U, .rebuildMilliseconds = 1.5f};
    assert(profile.observe(generation, bridge));
    const std::string sidecar = SculptureWorldProfileSidecar::serialize(profile.summary());
    assert(sidecar.find("format=epic-world-profile-v3\n") == 0U);
    assert(sidecar.find("profile_status=complete\n") != std::string::npos);
    assert(sidecar.find("preset_id=authored/dimensional/") != std::string::npos);
    assert(sidecar.find("requested_generator=Hopf fibers\n") != std::string::npos);
    assert(sidecar.find("requested_primitive=torus knot\n") != std::string::npos);
    assert(sidecar.find("requested_delivery=dedicated_generator_required\n")
        != std::string::npos);
    assert(sidecar.find("requested_material_bands=3\n") != std::string::npos);
    assert(sidecar.find("requested_uses_4d_projection=true\n") != std::string::npos);
    assert(sidecar.find("effective_generator=Hopf fibers\n") != std::string::npos);
    assert(sidecar.find("effective_primitive=torus knot\n") != std::string::npos);
    assert(sidecar.find("effective_delivery=dedicated_generator_required\n")
        != std::string::npos);
    assert(sidecar.find("effective_material_bands=3\n") != std::string::npos);
    assert(sidecar.find("effective_uses_4d_projection=true\n") != std::string::npos);
    assert(sidecar.find("accepted_generations=1\n") != std::string::npos);
    assert(sidecar.find("assessment_status=insufficient_generations\n") != std::string::npos);
    assert(sidecar.find("kernel_ms.mean=4.000\n") != std::string::npos);
    assert(sidecar.find("readback_ms.mean=-1.000\n") != std::string::npos);
    assert(sidecar.find("presentation_submit_cpu_ms.mean=-1.000\n") != std::string::npos);
    const auto path = std::filesystem::temp_directory_path()
        / "epic-world-profile-test" / "profile.sidecar";
    assert(SculptureWorldProfileSidecar::writeToFile(path.string(), profile.summary()));
    std::ifstream written(path);
    const std::string payload((std::istreambuf_iterator<char>(written)), {});
    assert(payload == sidecar);
    std::filesystem::remove_all(path.parent_path());

    SculptureWorldProfile emptyProfile(profileIdentity());
    assert(SculptureWorldProfileSidecar::serialize(emptyProfile.summary())
        .find("profile_status=incomplete_no_samples\n") != std::string::npos);

    SculptureWorldProfile interruptedProfile(profileIdentity());
    interruptedProfile.markInterrupted();
    assert(SculptureWorldProfileSidecar::serialize(interruptedProfile.summary())
        .find("profile_status=interrupted_producer_unavailable\n") != std::string::npos);
}

void test_world_profile_session_paths_are_retained_and_safe() {
    const std::string first = SculptureWorldProfileSidecar::makeSessionPath(
        "profiles", "authored/dimensional/80_clifford_so4_isoclinic_fibration",
        1725100000123U, 1U);
    const std::string second = SculptureWorldProfileSidecar::makeSessionPath(
        "profiles", "authored/dimensional/80_clifford_so4_isoclinic_fibration",
        1725100000123U, 2U);
    assert(first == "profiles/authored_dimensional_80_clifford_so4_isoclinic_fibration_1725100000123_1.profile");
    assert(second == "profiles/authored_dimensional_80_clifford_so4_isoclinic_fibration_1725100000123_2.profile");
    assert(first != second);
    assert(SculptureWorldProfileSidecar::makeSessionPath("", "../", 1U, 1U)
        == "profiles/____1_1.profile");
}

void test_world_profile_report_rejects_incompatible_evidence() {
    WorldProfileSummary summary{};
    summary.identity = profileIdentity();
    summary.acceptedGenerationCount = 8U;
    summary.kernel = {.sampleCount = 8U, .meanMilliseconds = 2.0f};
    summary.readback = {.sampleCount = 8U, .meanMilliseconds = 3.0f};
    summary.bridgeRebuild = {.sampleCount = 8U, .meanMilliseconds = 1.0f};
    summary.presentationSubmitCpu = {.sampleCount = 8U, .meanMilliseconds = 0.5f};
    const std::string sidecar = SculptureWorldProfileSidecar::serialize(summary);
    std::string error;
    const auto baseline = SculptureWorldProfileReport::parse(sidecar, &error);
    assert(baseline && error.empty());

    const std::string faster = std::string(sidecar).replace(
        sidecar.find("kernel_ms.mean=2.000"), std::string("kernel_ms.mean=2.000").size(),
        "kernel_ms.mean=1.250");
    const auto candidate = SculptureWorldProfileReport::parse(faster, &error);
    assert(candidate);
    const WorldProfileComparison comparison =
        SculptureWorldProfileReport::compare(*baseline, *candidate);
    assert(comparison.comparable);
    assert(comparison.kernelDeltaMilliseconds == -0.75);
    assert(comparison.presentationSubmitCpuDeltaMilliseconds == 0.0);

    const std::string changedRevision = std::string(sidecar).replace(
        sidecar.find("source_revision=catalog-v1"), std::string("source_revision=catalog-v1").size(),
        "source_revision=catalog-v2");
    const auto incompatible = SculptureWorldProfileReport::parse(changedRevision, &error);
    assert(incompatible);
    assert(!SculptureWorldProfileReport::compare(*baseline, *incompatible).comparable);

    std::string legacy = sidecar;
    legacy.replace(legacy.find("format=epic-world-profile-v3"),
                   std::string("format=epic-world-profile-v3").size(),
                   "format=epic-world-profile-v1");
    for (const std::string_view key : {"requested_generator=", "requested_primitive=",
                                       "requested_delivery=", "requested_material_bands=",
                                       "requested_uses_4d_projection=", "effective_generator=",
                                       "effective_primitive=", "effective_delivery=",
                                       "effective_material_bands=", "effective_uses_4d_projection="}) {
        const std::size_t line = legacy.find(key);
        assert(line != std::string::npos);
        legacy.erase(line, legacy.find('\n', line) - line + 1U);
    }
    const auto oldProfile = SculptureWorldProfileReport::parse(legacy, &error);
    assert(oldProfile);
    assert(!SculptureWorldProfileReport::compare(*baseline, *oldProfile).comparable);
}

void test_world_profile_assessment_requires_complete_evidence() {
    WorldProfileSummary incomplete{};
    incomplete.acceptedGenerationCount = 8U;
    incomplete.kernel.sampleCount = 8U;
    incomplete.kernel.meanMilliseconds = 2.0f;
    const WorldProfileAssessment missing = assessWorldProfile(incomplete);
    assert(missing.status == WorldProfileAssessmentStatus::IncompleteTiming);
    assert(missing.recommendation == WorldProfileRecommendation::CollectMoreEvidence);

    WorldProfileSummary ready{};
    ready.acceptedGenerationCount = 8U;
    ready.kernel = {.sampleCount = 8U, .meanMilliseconds = 2.0f};
    ready.readback = {.sampleCount = 8U, .meanMilliseconds = 7.0f};
    ready.bridgeRebuild = {.sampleCount = 8U, .meanMilliseconds = 3.0f};
    ready.presentationSubmitCpu = {.sampleCount = 8U, .meanMilliseconds = 0.5f};
    const WorldProfileAssessment assessment = assessWorldProfile(ready);
    assert(assessment.status == WorldProfileAssessmentStatus::Ready);
    assert(assessment.bottleneck == WorldProfileBottleneck::HostReadback);
    assert(assessment.recommendation
        == WorldProfileRecommendation::InvestigateStagedTransport);
    assert(assessment.directStageMeanMilliseconds == 12.5f);
    assert(assessment.bottleneckFraction > 0.55f
        && assessment.bottleneckFraction < 0.57f);
}

void test_world_profile_session_excludes_settle_and_stops_at_bound() {
    SculptureWorldProfileSession session(profileIdentity(), {.settleSeconds = 2.0f, .sampleSeconds = 3.0f});
    WorldGenerationMetrics generation{.generation = 13U, .kernelMilliseconds = 2.0f};
    WorldBridgeMetrics bridge{.generation = 13U, .rebuildMilliseconds = 1.0f};
    assert(!session.observe(generation, bridge));
    session.advance(2.0f);
    assert(session.state() == WorldProfileSessionState::Sampling);
    assert(session.observe(generation, bridge));
    session.advance(3.0f);
    assert(session.complete());
    ++generation.generation; ++bridge.generation;
    assert(!session.observe(generation, bridge));
    assert(session.summary().acceptedGenerationCount == 1U);

    SculptureWorldProfileSession interrupted(profileIdentity());
    interrupted.abort();
    assert(interrupted.finished());
    assert(!interrupted.complete());
    assert(interrupted.summary().interrupted);
}

void test_world_profile_driver_publishes_one_completion() {
    const auto path = std::filesystem::temp_directory_path()
        / "epic-world-profile-driver-test" / "profile.sidecar";
    SculptureWorldProfileDriver driver;
    driver.start(profileIdentity(), {.settleSeconds = 0.0f, .sampleSeconds = 0.1f},
                 path.string());
    const auto snapshot = validSnapshot(21U);
    auto generation = metricsFor(snapshot);
    generation.kernelMilliseconds = 2.0f;
    WorldBridgeMetrics bridge{.generation = 21U, .rebuildMilliseconds = 1.0f};
    const auto presentation = presentationFor(21U, 0.5f);
    assert(!driver.observe(0.0f, true,
                           {.snapshot = &snapshot, .metrics = &generation,
                            .generation = 21U, .slotIndex = 0U},
                           bridge, &presentation));
    const auto completion = driver.observe(0.1f, true,
                                            {.snapshot = &snapshot, .metrics = &generation,
                                             .generation = 21U, .slotIndex = 0U},
                                            bridge, &presentation);
    assert(completion && completion->sidecarWritten);
    assert(completion->summary.acceptedGenerationCount == 1U);
    assert(!driver.observe(1.0f, true, {}, bridge, nullptr));
    std::filesystem::remove_all(path.parent_path());
}

void test_world_mathematical_affinities_and_program_projection() {
    const auto catalog = worldCatalog();
    assert(catalog.size() >= 31U);
    for (const WorldCatalogEntry& entry : catalog) {
        const WorldMathematicalAffinity& affinity = lookupWorldMathematicalAffinity(entry.recipe().generator);
        assert(!affinity.canonicalEquation.empty());
        assert((affinity.capabilityFlags & world_capability::kOpenClDedicatedKernel) != 0U);

        SculptureProgramParams params{};
        applyWorldMathematicalAffinity(entry.recipe().generator, params);
        assert(params.inner == affinity.primaryInner);
        assert(params.secondaryInner == affinity.secondaryInner);
        assert(params.reduction == affinity.primaryReduction);
        assert(params.seedType == affinity.primarySeed);
        assert(params.colorEffect == affinity.primaryColorEffect);
        assert(params.enable4D == affinity.defaultEnable4D);

        const SculptureProgramParams resolved = resolveWorldProgramParams(entry.canonicalPresetId);
        assert(resolved.inner == affinity.primaryInner);
        assert(resolved.reduction == affinity.primaryReduction);
        assert(resolved.seedType == affinity.primarySeed);
        assert(resolved.colorEffect == affinity.primaryColorEffect);
        if (affinity.defaultEnable4D > 0U) {
            assert(resolved.enable4D == affinity.defaultEnable4D);
        }
    }
}

void test_differential_geometry_core_invariants() {
    // 1. SO(4) isoclinic rotation preserves Euclidean 4-norm
    const SculptureVec4 p0 = diff_geom::normalize4({0.4f, -0.7f, 0.3f, 0.5f});
    const SculptureVec4 pRot = diff_geom::rotateSO4Isoclinic(p0, 0.85f, -1.23f, 0.42f);
    const float normRot = std::sqrt(diff_geom::dot4(pRot, pRot));
    assert(std::fabs(normRot - 1.0f) < 1e-5f);

    // 2. Stereographic S^3 <-> R^3 round-trip and pole regularization
    const SculptureVec3 r3 = diff_geom::projectStereographicS3(pRot, 1.5f, 1.0f, 0.08f);
    const SculptureVec4 pBack = diff_geom::inverseStereographicS3(r3, 1.5f);
    assert(std::fabs(pBack.x - pRot.x) < 1e-4f);
    assert(std::fabs(pBack.y - pRot.y) < 1e-4f);
    assert(std::fabs(pBack.z - pRot.z) < 1e-4f);
    assert(std::fabs(pBack.w - pRot.w) < 1e-4f);

    const SculptureVec3 poleProj = diff_geom::projectStereographicS3({0.0f, 0.0f, 0.0f, 1.0f}, 1.0f, 1.0f, 0.08f);
    assert(std::isfinite(poleProj.x) && std::isfinite(poleProj.y) && std::isfinite(poleProj.z));

    // 3. Riemannian S^3 Slerp preserves unit 4-sphere norm
    const SculptureVec4 qMid = diff_geom::slerpS3(p0, pRot, 0.5f);
    const float normMid = std::sqrt(diff_geom::dot4(qMid, qMid));
    assert(std::fabs(normMid - 1.0f) < 1e-5f);

    // 4. Bishop Rotation-Minimizing Frames and tube/ribbon extrusion
    std::vector<SculptureVec3> trefoil;
    trefoil.reserve(32U);
    for (std::uint32_t i = 0U; i < 32U; ++i) {
        const float t = (static_cast<float>(i) / 32.0f) * 6.28318530718f;
        trefoil.push_back({
            std::sin(t) + 2.0f * std::sin(2.0f * t),
            std::cos(t) - 2.0f * std::cos(2.0f * t),
            -std::sin(3.0f * t)
        });
    }
    const auto frames = diff_geom::computeBishopFrames(trefoil, true);
    assert(frames.size() == trefoil.size());
    for (const auto& f : frames) {
        assert(std::fabs(diff_geom::dot3(f.tangent, f.normal)) < 1e-3f);
        assert(std::fabs(diff_geom::dot3(f.tangent, f.binormal)) < 1e-3f);
    }

    diff_geom::TubeExtrusionSpec tubeSpec{};
    tubeSpec.radius = 0.05f;
    tubeSpec.radialSegments = 8U;
    tubeSpec.closedLoop = true;
    const IsosurfaceMesh tubeMesh = diff_geom::extrudeTubeFromPoints(trefoil, tubeSpec);
    assert(!tubeMesh.positions.empty());
    assert(!tubeMesh.indices.empty());

    diff_geom::FlatRibbonExtrusionSpec ribbonSpec{};
    ribbonSpec.width = 0.08f;
    ribbonSpec.closedLoop = true;
    const IsosurfaceMesh ribbonMesh = diff_geom::extrudeFlatRibbonFromPoints(trefoil, ribbonSpec);
    assert(!ribbonMesh.positions.empty());
    assert(!ribbonMesh.indices.empty());
}

void test_volumetric_coupler_gpu_abi_packing() {
    static_assert(sizeof(volumetric_gpu_abi::VolumetricCouplerConfigGpu) == 64U);
    VolumetricCouplerConfig cfg{};
    cfg.advectionRate = 0.92f;
    cfg.vorticitySpinRate = 1.45f;
    cfg.enableAdvection = true;
    cfg.enableVorticitySpin = true;
    cfg.enableDensityBuoyancy = false;
    const SculptureVolumetricFieldCoupler coupler(cfg);
    const auto gpuCfg = coupler.packGpuConfig(0.016f, 1.25f);
    assert(gpuCfg.dynamicsParams[0] == 0.92f);
    assert(gpuCfg.dynamicsParams[2] == 1.45f);
    assert((gpuCfg.identityAndFlags[2] & volumetric_gpu_abi::CouplerFlag_EnableAdvection) != 0U);
    assert((gpuCfg.identityAndFlags[2] & volumetric_gpu_abi::CouplerFlag_EnableVorticitySpin) != 0U);
    assert((gpuCfg.identityAndFlags[2] & volumetric_gpu_abi::CouplerFlag_EnableDensityBuoyancy) == 0U);
}

void test_host_staged_world_dispatcher_and_gpu_volumetric_coupling() {
    const auto repoRoot = std::filesystem::path(__FILE__).parent_path() / "../..";
    const auto kernelDir = repoRoot / "3dEpiSculpTMorph/kernels";
    if (!std::filesystem::exists(kernelDir / "SculptureGenerate.cl") ||
        !std::filesystem::exists(kernelDir / "SculptureWorldGenerate.cl")) {
        return;
    }

    SculptureFrameProducer::Config producerCfg{};
    producerCfg.kernelPath = (kernelDir / "SculptureGenerate.cl").string();
    producerCfg.worldKernelPath = (kernelDir / "SculptureWorldGenerate.cl").string();
    producerCfg.preferOpenCl = true;

    SculptureFrameProducer producer(producerCfg);
    if (!producer.usingOpenCl() || !producer.worldKernelReady()) {
        return;
    }

    const WorldRecipe recipe = makeWorldRecipe("hopf_fibration_drift", {});
    SculptureProgramParams params = resolveWorldProgramParams("hopf_fibration_drift");

    // 1. Verify proactive kernel pre-warming + host-staged fallback (no external memory imported)
    (void)producer.prewarmWorldKernel(recipe.generator);
    WorldSnapshotDelivery hostStagedDelivery{};
    for (std::uint32_t attempt = 1U; attempt <= 40U; ++attempt) {
        hostStagedDelivery = producer.produceWorld(
            params, recipe, 0.25f * static_cast<float>(attempt), 0.0f, 0.016f, attempt);
        producer.waitIdle();
        if (hostStagedDelivery.snapshot != nullptr &&
            hostStagedDelivery.snapshot->frame.activeInstanceCount > 0U) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    assert(producer.isWorldKernelCompiled(recipe.generator));
    assert(producer.prewarmWorldKernel(recipe.generator));
    assert(producer.compiledWorldKernelCount() >= 1U);
    assert(hostStagedDelivery.snapshot != nullptr);
    assert(hostStagedDelivery.metrics != nullptr);
    assert(hostStagedDelivery.metrics->externalSlotIndex == WorldGenerationMetrics::kNoExternalSlot);
    assert(!hostStagedDelivery.metrics->gpuVolumetricCoupled);
    assert(hostStagedDelivery.snapshot->frame.activeInstanceCount > 0U);
    for (std::uint32_t i = 0U; i < hostStagedDelivery.snapshot->frame.activeInstanceCount; ++i) {
        const auto& inst = hostStagedDelivery.snapshot->instances[i];
        assert(std::isfinite(inst.posScale[0]) && std::isfinite(inst.posScale[1]) &&
               std::isfinite(inst.posScale[2]) && std::isfinite(inst.posScale[3]));
    }

    // 2. Verify live GPU volumetric memory initialization + chained couple_world_volumetric_field kernel
    VolumetricMemoryConfig volCfg{};
    volCfg.baseDimension = volumetric_gpu_abi::kQuarterGridDimension; // 32^3 fast test grid
    SculptureVolumetricMemory volMem(volCfg);
    if (producer.initializeVolumetricMemoryGpu(
            volMem, (kernelDir / "SculptureVolumetricFeedback3D.cl").string()) &&
        volMem.isGpuActive()) {
        volMem.step(params, 0.5f, 0.016f);

        VolumetricCouplerConfig cCfg{};
        cCfg.enableCoupling = true;
        cCfg.enableAdvection = true;
        cCfg.enableVorticitySpin = true;
        cCfg.enableColorCoupling = true;
        SculptureVolumetricFieldCoupler coupler(cCfg);

        producer.bindWorldVolumetricCoupling(volMem, coupler.packGpuConfig(0.016f, 0.5f));
        assert(producer.isWorldVolumetricCouplingBound());

        WorldSnapshotDelivery coupledDelivery{};
        for (std::uint32_t attempt = 50U; attempt <= 60U; ++attempt) {
            coupledDelivery = producer.produceWorld(
                params, recipe, 0.5f, 0.0f, 0.016f, attempt);
            producer.waitIdle();
            if (coupledDelivery.metrics != nullptr &&
                coupledDelivery.metrics->generation >= 50U &&
                coupledDelivery.metrics->gpuVolumetricCoupled) {
                break;
            }
        }
        assert(coupledDelivery.snapshot != nullptr);
        assert(coupledDelivery.metrics != nullptr);
        assert(coupledDelivery.metrics->gpuVolumetricCoupled);
        assert(coupledDelivery.snapshot->frame.activeInstanceCount > 0U);
        for (std::uint32_t i = 0U; i < coupledDelivery.snapshot->frame.activeInstanceCount; ++i) {
            const auto& inst = coupledDelivery.snapshot->instances[i];
            assert(std::isfinite(inst.posScale[0]) && std::isfinite(inst.posScale[1]) &&
                   std::isfinite(inst.posScale[2]) && std::isfinite(inst.posScale[3]));
            assert(std::isfinite(inst.rotation[0]) && std::isfinite(inst.rotation[1]) &&
                   std::isfinite(inst.rotation[2]) && std::isfinite(inst.rotation[3]));
        }

        producer.clearWorldVolumetricCoupling();
        assert(!producer.isWorldVolumetricCouplingBound());
    }
    producer.waitIdle();
}

} // namespace

int main() {
    test_catalog_aliases_resolve_to_dedicated_worlds();
    test_catalog_is_unique_and_aliases_resolve_to_authored_assets();
    test_priority_11_canonical_worlds_catalog_and_material_roles();
    test_world_delivery_is_monotonic_and_bridge_rebuild_is_idempotent();
    test_unknown_alias_preserves_compact_route();
    test_schwarzschild_preset_resolves_to_implicit_route();
    test_world_profile_accepts_only_complete_new_generations();
    test_world_profile_preserves_unavailable_timing_and_identity();
    test_world_profile_sidecar_is_human_readable_and_explicit();
    test_world_profile_session_paths_are_retained_and_safe();
    test_world_profile_report_rejects_incompatible_evidence();
    test_world_profile_assessment_requires_complete_evidence();
    test_world_profile_session_excludes_settle_and_stops_at_bound();
    test_world_profile_driver_publishes_one_completion();
    test_world_mathematical_affinities_and_program_projection();
    test_differential_geometry_core_invariants();
    test_volumetric_coupler_gpu_abi_packing();
    test_host_staged_world_dispatcher_and_gpu_volumetric_coupling();
    return 0;
}
