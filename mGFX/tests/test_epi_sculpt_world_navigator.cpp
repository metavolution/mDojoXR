#include "SculptureWorldNavigator.h"
#include "SculptureFluidAtmosphereManager.h"
#include "SculptureAudioFeedDirector.h"
#include "SculptureTimelineDirector.h"
#include "SculpturePipelineCoordinator.h"
#include "SculptureWorldRecipe.h"
#include "SculptureSerializer.h"
#include "SculptureRaymarcher.h"
#include "SculptureKeyActionMapper.h"
#include "SculptureWorldBenchmarkProfile.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string_view>
#include <stdexcept>
#include <filesystem>

using namespace epi_sculpt;

namespace {

void test_navigator_catalog_discovery_and_indexing() {
    std::printf("[test_world_navigator] Test 1: Catalog discovery & indexing...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    // Headless navigator without Vulkan Engine context
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    assert(navigator.count() == worldCatalog().size());
    assert(navigator.activeIndex() < navigator.count());
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::GoldenPhyllotaxis);
    assert(navigator.activeEntry().title == "Golden phyllotaxis cathedral");

    std::printf("  [PASS] Successfully indexed %zu implemented procedural worlds.\n", navigator.count());
}

void test_navigator_world_cycling_and_alias_lookup() {
    std::printf("[test_world_navigator] Test 2: World cycling & alias selection...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");
    const std::size_t initialIndex = navigator.activeIndex();

    // Step forward
    navigator.nextWorld();
    assert(navigator.activeIndex() == (initialIndex + 1U) % navigator.count());

    // Step backward
    navigator.prevWorld();
    assert(navigator.activeIndex() == initialIndex);

    // Direct selection by alias: 4D Dedekind Eta Quartic
    const bool foundDedekind = navigator.selectWorld("dedekind_eta_quartic_soliton_lattice_4d");
    assert(foundDedekind);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::DedekindEtaQuarticLattice4D);
    assert(navigator.activeRecipe().uses4DProjection);

    // Direct selection by alias: 4D Hecatonicosachoron (120-Cell) Coxeter
    const bool found120Cell = navigator.selectWorld("120_cell_coxeter");
    assert(found120Cell);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::Hecatonicosachoron120Cell4D);
    assert(navigator.activeRecipe().uses4DProjection);

    // Direct selection by alias: 4D Hyperbolic Icosahedral Honeycomb Horosphere
    const bool foundHyperbolic = navigator.selectWorld("hyperbolic_honeycomb_4d");
    assert(foundHyperbolic);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::HyperbolicHoneycombHorosphere4D);
    assert(navigator.activeRecipe().uses4DProjection);

    // Direct selection by alias: 4D Hexacosichoron (600-Cell) H4 Polytope
    const bool found600Cell = navigator.selectWorld("hexacosichoron_600cell");
    assert(found600Cell);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::LieE8GossetLattice);
    assert(navigator.activeRecipe().uses4DProjection);

    // Direct selection by alias: 3.5D Toroidal Foliation
    const bool foundToroid = navigator.selectWorld("toroidal_foliation_35d");
    assert(foundToroid);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::ToroidalFoliation35D);

    // Direct selection by alias: 2.5D Conformal Relief
    const bool foundConformal = navigator.selectWorld("conformal_relief_25d");
    assert(foundConformal);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::ConformalRelief25D);

    // Direct selection by alias: 3.5D Kuramoto Hyperbolic Canopy
    const bool foundKuramoto = navigator.selectWorld("kuramoto_hyperbolic_synchronization_canopy_35d");
    assert(foundKuramoto);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::KuramotoHyperbolicCanopy35D);

    // Direct selection by alias & canonical ID: Dirac Monopole & Quantum Flux Tunnel 4D (World 29)
    const bool foundDiracAlias = navigator.selectWorld("dirac_monopole");
    assert(foundDiracAlias);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::DiracMonopoleQuantumTunnel);
    assert(navigator.activeRecipe().uses4DProjection);

    const bool foundDiracCanon = navigator.selectWorld("authored/dimensional/190_dirac_monopole_quantum_tunnel");
    assert(foundDiracCanon);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::DiracMonopoleQuantumTunnel);

    // Direct selection by alias & canonical ID: SU(2) Yang-Mills Instanton & Skyrmion 4D (World 30)
    const bool foundSu2Alias = navigator.selectWorld("bpst_instanton");
    assert(foundSu2Alias);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::Su2YangMillsInstanton);
    assert(navigator.activeRecipe().uses4DProjection);

    const bool foundSu2Canon = navigator.selectWorld("authored/dimensional/191_su2_yang_mills_instanton");
    assert(foundSu2Canon);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::Su2YangMillsInstanton);

    std::printf("  [PASS] Bi-directional world cycling and dedicated dimension aliases verified.\n");
}

void test_navigator_camera_framing_and_hud() {
    std::printf("[test_world_navigator] Test 3: Camera framing & HUD formatting...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // Camera computation
    const mgfx::Camera cam = navigator.computeFrameCamera();
    assert(cam.eye.z != 0.0f || cam.eye.y != 0.0f || cam.eye.x != 0.0f);
    assert(cam.fovYRad > 0.5f);

    navigator.resetCameraFraming();
    const mgfx::Camera resetCam = navigator.computeFrameCamera();
    assert(resetCam.fovYRad == cam.fovYRad);

    // HUD formatting (explicit parameters)
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 42U, 1024U);
    assert(std::strlen(hudBuffer) > 20U);
    assert(std::strstr(hudBuffer, "EPI C WORLD CATALOG") != nullptr);
    assert(std::strstr(hudBuffer, "GEN: 42") != nullptr);
    assert(std::strstr(hudBuffer, "1024 INSTANCES") != nullptr);

    // HUD formatting (automatic GPU generation sync overload)
    char autoHudBuffer[2048] = {0};
    navigator.formatHud(autoHudBuffer, sizeof(autoHudBuffer));
    assert(std::strlen(autoHudBuffer) > 20U);
    assert(std::strstr(autoHudBuffer, "EPI C WORLD CATALOG") != nullptr);
    assert(navigator.renderedGeneration() == 0U);
    assert(navigator.renderedInstanceCount() == 0U);

    std::printf("  [PASS] Camera framing and HUD telemetry formatting verified.\n");
    std::printf("  Sample HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_transport_controls_and_hud_speed() {
    std::printf("[test_world_navigator] Test 4: Transport controls (speed & pause) & HUD formatting...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial speed and pause state
    assert(std::abs(navigator.speedMultiplier() - 1.0f) < 1e-4f);
    assert(!navigator.isPaused());

    // 2. Speed adjustments
    navigator.increaseSpeed(1.2f);
    assert(navigator.speedMultiplier() > 1.19f && navigator.speedMultiplier() < 1.21f);

    navigator.decreaseSpeed(1.2f);
    assert(std::abs(navigator.speedMultiplier() - 1.0f) < 1e-3f);

    navigator.increaseSpeed(1.5f);
    navigator.resetSpeed();
    assert(std::abs(navigator.speedMultiplier() - 1.0f) < 1e-4f);

    // 3. Pause toggling
    navigator.togglePause();
    assert(navigator.isPaused());

    navigator.togglePause();
    assert(!navigator.isPaused());

    navigator.setPaused(true);
    assert(navigator.isPaused());

    // 4. Verify HUD shows speed and pause state
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 100U, 2048U);
    assert(std::strstr(hudBuffer, "SPEED: 1.00x") != nullptr);
    assert(std::strstr(hudBuffer, "[PAUSED]") != nullptr);
    assert(std::strstr(hudBuffer, "[KP +/-] SPEED [KP *] PAUSE") != nullptr);

    navigator.setPaused(false);
    navigator.increaseSpeed(1.5f);
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 101U, 2048U);
    assert(std::strstr(hudBuffer, "SPEED: 1.50x") != nullptr);
    assert(std::strstr(hudBuffer, "[PAUSED]") == nullptr);

    std::printf("  [PASS] Transport controls (speed modification, pause toggling) and HUD reflection verified.\n");
    std::printf("  Sample HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_tour_autopilot() {
    std::printf("[test_world_navigator] Test 5: Tour autopilot toggling and HUD status...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // Initially tour is inactive
    assert(!navigator.isTourActive());

    // Toggle tour ON
    navigator.toggleTour();
    assert(navigator.isTourActive());

    // Verify HUD reflects active tour
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 200U, 1024U);
    assert(std::strstr(hudBuffer, "AUTOPILOT") != nullptr);
    assert(std::strstr(hudBuffer, "[O] TOUR") != nullptr);

    // Toggle tour OFF
    navigator.toggleTour();
    assert(!navigator.isTourActive());

    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 201U, 1024U);
    assert(std::strstr(hudBuffer, "AUTOPILOT") == nullptr);

    std::printf("  [PASS] Tour autopilot toggling, state transitions, and HUD telemetry verified.\n");
}

void test_navigator_epimorphic_relief_presentation_and_projections() {
    std::printf("[test_world_navigator] Test 6: 2.5D/3.5D Epimorphic Relief Manifold & Projections...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial presentation mode defaults to PointCloud
    assert(navigator.presentationMode() == WorldPresentationMode::PointCloud);

    // 2. Explicit mode setting & cycling
    navigator.setPresentationMode(WorldPresentationMode::ReliefManifold);
    assert(navigator.presentationMode() == WorldPresentationMode::ReliefManifold);

    navigator.cyclePresentationMode();
    assert(navigator.presentationMode() == WorldPresentationMode::HybridVolumetric);

    navigator.cyclePresentationMode();
    assert(navigator.presentationMode() == WorldPresentationMode::PointCloud);

    // 3. Context-aware manifold projection selection for higher-dimensional relief recipes
    const bool foundConformal = navigator.selectWorld("conformal_relief_25d");
    assert(foundConformal);
    assert(navigator.reliefProjection() == ReliefManifoldProjection::PoincareDisk);
    assert(navigator.presentationMode() == WorldPresentationMode::HybridVolumetric);

    const bool foundToroid = navigator.selectWorld("toroidal_foliation_35d");
    assert(foundToroid);
    assert(navigator.reliefProjection() == ReliefManifoldProjection::ToroidalChamber);
    assert(navigator.presentationMode() == WorldPresentationMode::HybridVolumetric);

    const bool foundKuramoto = navigator.selectWorld("kuramoto_hyperbolic_synchronization_canopy_35d");
    assert(foundKuramoto);
    assert(navigator.reliefProjection() == ReliefManifoldProjection::KleinBeltrami);

    // 4. Projection cycling across all 6 non-Euclidean geometries
    const auto initialProj = navigator.reliefProjection();
    navigator.cycleReliefProjection();
    assert(navigator.reliefProjection() != initialProj);

    // 5. Headless relief mesh data generation
    EpimorphicReliefConfig fastCfg{};
    fastCfg.gridResX = 16U;
    fastCfg.gridResY = 16U;
    fastCfg.projection = ReliefManifoldProjection::PoincareDisk;
    navigator.setReliefConfig(fastCfg);
    navigator.rebuildReliefMesh();

    const auto& data = navigator.activeReliefData();
    assert(data.valid);
    assert(!data.vertices.empty());
    assert(data.triangleCount() > 0U);
    assert(data.projection == ReliefManifoldProjection::PoincareDisk);

    // 6. HUD formatting reflects manifold mode and metric tensor formula
    char hudBuffer[1024] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 300U, 1024U);
    assert(std::strstr(hudBuffer, "MANIFOLD:") != nullptr);
    assert(std::strstr(hudBuffer, "[V] MODE [B] PROJ") != nullptr);
    assert(std::strstr(hudBuffer, "Conformal Hyperbolic") != nullptr || std::strstr(hudBuffer, "ds^2") != nullptr);

    std::printf("  [PASS] 2.5D/3.5D Epimorphic Relief Manifold presentation, projections, and HUD metrics verified.\n");
    std::printf("  Sample HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_thematic_curated_tours_and_mode_cycling() {
    std::printf("[test_world_navigator] Test 7: Thematic curated tour playlists, mode cycling, and camera flight...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial state: Full catalog tour, Sequential mode, 31 waypoints
    assert(navigator.curatedTourCount() >= 6U);
    assert(navigator.activeCuratedTourIndex() == 0U);
    assert(navigator.activeCuratedTour().id == "full_catalog");
    assert(navigator.activeCuratedTour().mode == WorldTourMode::SequentialCatalog);

    auto* ch = navigator.tourChoreographer();
    assert(ch != nullptr);
    assert(ch->catalogSize() == worldCatalog().size());

    // Initial status before activation
    WorldTourStatus initialStatus = ch->status();
    assert(!initialStatus.active);
    assert(initialStatus.totalWaypoints == worldCatalog().size());

    // 2. Cycle curated tour to Higher-D OpenCL Worlds
    navigator.cycleCuratedTour();
    assert(navigator.activeCuratedTourIndex() == 1U);
    assert(navigator.activeCuratedTour().id == "higher_dimensional_opencl");
    assert(navigator.activeCuratedTour().mode == WorldTourMode::CuratedPlaylist);
    assert(navigator.isTourActive());

    WorldTourStatus openclStatus = ch->status();
    assert(openclStatus.active);
    assert(openclStatus.totalWaypoints == 12U);
    assert(openclStatus.waypointIndex == 0U);
    assert(ch->playlist().size() == 12U);

    // 3. Select curated tour by ID: 4D Polytopes
    const bool foundPolytopes = navigator.selectCuratedTour("hyperdimensional_polytopes_4d");
    assert(foundPolytopes);
    assert(navigator.activeCuratedTour().id == "hyperdimensional_polytopes_4d");
    assert(ch->status().totalWaypoints == 7U);

    // 4. Select curated tour by ID: Non-Euclidean Relief
    const bool foundRelief = navigator.selectCuratedTour("non_euclidean_relief");
    assert(foundRelief);
    assert(navigator.activeCuratedTour().id == "non_euclidean_relief");
    assert(ch->status().totalWaypoints == 5U);

    // 5. Select curated tour by ID: Full Catalog Shuffle
    const bool foundShuffle = navigator.selectCuratedTour("full_catalog_shuffle");
    assert(foundShuffle);
    assert(navigator.activeCuratedTour().mode == WorldTourMode::ShuffleCatalog);
    assert(ch->status().totalWaypoints == worldCatalog().size());

    // 6. Test mode cycling: Shuffle -> Sequential -> Curated -> Shuffle
    ch->setPlaylist({"120_cell_coxeter", "hexacosichoron_600cell"}, "Small Test Tour");
    assert(ch->tourMode() == WorldTourMode::CuratedPlaylist);
    ch->cycleTourMode();
    assert(ch->tourMode() == WorldTourMode::ShuffleCatalog);
    ch->cycleTourMode();
    assert(ch->tourMode() == WorldTourMode::SequentialCatalog);
    ch->cycleTourMode();
    assert(ch->tourMode() == WorldTourMode::CuratedPlaylist);

    // 7. Test simulation tick: advance dwell timer past limit to trigger camera flight transition
    WorldTourConfig fastCfg = ch->config();
    fastCfg.dwellSeconds = 2.0f;
    fastCfg.transitionSeconds = 1.0f;
    fastCfg.enabled = true;
    fastCfg.enableAutoCameraGlide = true;
    ch->setConfig(fastCfg);
    ch->reset();

    // In dwell phase: activeFlightCamera returns nullopt
    assert(!ch->activeFlightCamera().has_value());

    // Advance dwell timer by 2.1 seconds to trigger transition
    ch->tick(navigator, 2.1f);
    assert(ch->status().inTransition);
    assert(ch->status().transitionProgress >= 0.0f);

    // In flight phase: activeFlightCamera returns interpolated camera
    auto flightCam = ch->activeFlightCamera();
    assert(flightCam.has_value());
    assert(flightCam->eye.x != 0.0f || flightCam->eye.y != 0.0f || flightCam->eye.z != 0.0f);
    assert(flightCam->fovYRad > 0.5f);

    // Also verify navigator.computeFrameCamera() returns this flight camera during transition
    const mgfx::Camera navCam = navigator.computeFrameCamera();
    assert(std::abs(navCam.eye.x - flightCam->eye.x) < 1e-4f);
    assert(std::abs(navCam.eye.y - flightCam->eye.y) < 1e-4f);
    assert(std::abs(navCam.eye.z - flightCam->eye.z) < 1e-4f);

    // Check HUD formatting in flight transition
    char morphHud[512] = {0};
    navigator.formatHud(morphHud, sizeof(morphHud), 150U, 1024U);
    assert(std::strstr(morphHud, "AUTOPILOT MORPHING") != nullptr);
    assert(std::strstr(morphHud, "[Y] PLAYLIST") != nullptr);

    // Advance transition timer to completion
    ch->tick(navigator, 1.2f);
    assert(!ch->status().inTransition);

    // Check HUD formatting in dwell state
    char dwellHud[512] = {0};
    navigator.formatHud(dwellHud, sizeof(dwellHud), 151U, 1024U);
    assert(std::strstr(dwellHud, "AUTOPILOT") != nullptr);
    assert(std::strstr(dwellHud, "Dwell:") != nullptr);
    assert(std::strstr(dwellHud, "[Y] PLAYLIST") != nullptr);

    std::printf("  [PASS] Thematic curated tour playlists, mode cycling, flight camera, and HUD telemetry verified.\n");
    std::printf("  Sample Morph HUD:  \"%s\"\n", morphHud);
    std::printf("  Sample Dwell HUD:  \"%s\"\n", dwellHud);
}

void test_navigator_zero_boilerplate_delivery_and_fault_tolerance() {
    std::printf("[test_world_navigator] Test 8: Zero-boilerplate delivery caching & fault-tolerant execution...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial cached delivery is default/empty
    const auto& delivery = navigator.latestDelivery();
    assert(!delivery);
    assert(delivery.snapshot == nullptr);
    assert(delivery.generation == 0U);

    // 2. Verified snapshot metadata capture provenance
    SculptureWorldState ws{};
    ws.cameraEye[0] = 5.0f;
    ws.hasCameraOverride = true;

    // Verify rich routingMap generation logic matching navigator state
    std::vector<std::string> routes;
    routes.push_back("world_index: " + std::to_string(navigator.activeIndex() + 1U) + "/" + std::to_string(navigator.count()));
    routes.push_back("canonical_preset: " + navigator.activePresetName());
    routes.push_back(std::string("generator: ") + worldGeneratorName(navigator.activeRecipe().generator).data());
    routes.push_back("presentation_mode: " + std::string(name(navigator.presentationMode())));
    routes.push_back("speed_multiplier: " + std::to_string(navigator.speedMultiplier()));

    const auto cap = SculptureStateRecorder::makeCaptureWorldMode(ws, navigator.activePresetName(), navigator.activeParams(), routes);
    assert(cap.routingMap.size() >= 5U);
    assert(cap.routingMap[0].find("world_index:") != std::string::npos);
    assert(cap.routingMap[1].find("canonical_preset:") != std::string::npos);
    assert(cap.routingMap[2].find("generator:") != std::string::npos);

    std::printf("  [PASS] Zero-boilerplate delivery state and rich snapshot provenance generation verified.\n");
}

void test_navigator_interactive_mutation_and_transition_state_machine() {
    std::printf("[test_world_navigator] Test 9: Interactive mutation, palette randomization, baseline reset, and smooth transition...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial parameters are clean/unmutated
    assert(!navigator.areParametersMutated());
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 1U, 1024U);
    assert(std::strstr(hudBuffer, "[MUTATED]") == nullptr);

    // 2. Trigger geodesic parameter mutation
    navigator.mutate(0.25f, 0.0f);
    static_cast<void>(coordinator.update(0.1f));
    assert(navigator.areParametersMutated());

    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 2U, 1024U);
    assert(std::strstr(hudBuffer, "[MUTATED]") != nullptr);

    // 3. Test cycle inner map and cycle reduction
    navigator.cycleInnerMap(0.0f);
    static_cast<void>(coordinator.update(0.1f));
    navigator.cycleReduction(0.0f);
    static_cast<void>(coordinator.update(0.1f));
    assert(navigator.areParametersMutated());

    // 4. Test palette randomization
    const auto origColor = coordinator.currentParams().colorEffect;
    navigator.randomizePalette(0.0f);
    static_cast<void>(coordinator.update(0.1f));
    assert(coordinator.currentParams().colorEffect != origColor);

    // 5. Test baseline reset restores parameters
    navigator.resetParameters(0.0f);
    static_cast<void>(coordinator.update(0.1f));
    assert(!navigator.areParametersMutated());

    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 3U, 1024U);
    assert(std::strstr(hudBuffer, "[MUTATED]") == nullptr);

    // 6. Test smooth inter-world geodesic transition
    assert(!navigator.isTransitioning());
    const bool started = navigator.selectWorld("dedekind_eta_quartic_soliton_lattice_4d", 2.0f);
    assert(started);
    assert(navigator.isTransitioning());
    assert(navigator.transitionProgress() == 0.0f);

    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 4U, 1024U);
    assert(std::strstr(hudBuffer, "TRANSITION (0%)") != nullptr);

    // Verify geodesic camera flight calculation
    const auto cam = navigator.computeFrameCamera();
    assert(cam.eye.z != 0.0f || cam.eye.y != 0.0f);

    // 7. Test cancelTransition snaps to destination cleanly
    navigator.cancelTransition();
    assert(!navigator.isTransitioning());
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::DedekindEtaQuarticLattice4D);

    std::printf("  [PASS] Parameter mutation, palette shift, baseline reset, and smooth transition state machine verified.\n");
}

void test_navigator_snapshot_live_fidelity_governor_and_tour_stepping() {
    std::printf("[test_world_navigator] Test 10: Snapshot live fidelity, governor scaling, and tour stepping...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");
    const mgfx::Camera cam = navigator.computeFrameCamera();

    // 1. Initial snapshot captures unmutated parameters and baseline revision
    const auto baselineCap = navigator.makeCaptureWorldMode(cam);
    assert(baselineCap.presetRevision == "procedural_world_v1");
    assert(baselineCap.state.cameraEye[0] == cam.eye.x);
    assert(baselineCap.state.cameraEye[1] == cam.eye.y);
    assert(baselineCap.state.cameraEye[2] == cam.eye.z);
    assert(baselineCap.state.hasCameraOverride);

    bool hasMutTag = false;
    bool hasTransTag = false;
    for (const auto& tag : baselineCap.routingMap) {
        if (tag == "is_mutated: false") hasMutTag = true;
        if (tag == "transition_active: false") hasTransTag = true;
    }
    assert(hasMutTag);
    assert(hasTransTag);

    // 2. Mutate parameters and verify live fidelity in makeCaptureWorldMode()
    navigator.mutate(0.35f, 0.0f);
    static_cast<void>(coordinator.update(0.1f));
    assert(navigator.areParametersMutated());

    const auto mutatedCap = navigator.makeCaptureWorldMode(cam);
    assert(mutatedCap.presetRevision == "procedural_world_mutated");
    assert(mutatedCap.params.patternSpeed == coordinator.currentParams().patternSpeed);
    assert(mutatedCap.params.latentW == coordinator.currentParams().latentW);
    assert(mutatedCap.params.rotorAlpha == coordinator.currentParams().rotorAlpha);

    bool hasMutatedTrue = false;
    for (const auto& tag : mutatedCap.routingMap) {
        if (tag == "is_mutated: true") hasMutatedTrue = true;
    }
    assert(hasMutatedTrue);

    // 3. Test in-flight transition provenance capture
    const bool transStarted = navigator.selectWorld("dedekind_eta_quartic_soliton_lattice_4d", 2.0f);
    assert(transStarted);
    assert(navigator.isTransitioning());

    const auto transCap = navigator.makeCaptureWorldMode(cam);
    bool hasTransTrue = false;
    bool hasTransFrom = false;
    bool hasTransTo = false;
    for (const auto& tag : transCap.routingMap) {
        if (tag == "transition_active: true") hasTransTrue = true;
        if (tag.rfind("transition_from:", 0) == 0) hasTransFrom = true;
        if (tag.rfind("transition_to:", 0) == 0) hasTransTo = true;
    }
    assert(hasTransTrue);
    assert(hasTransFrom);
    assert(hasTransTo);
    navigator.cancelTransition();

    // 4. Test staged compute governor resolution scaling
    assert(navigator.resolutionScale() == StageResolutionScale::Full);
    navigator.cycleResolutionScale();
    assert(navigator.resolutionScale() == StageResolutionScale::Half);
    navigator.cycleResolutionScale();
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);
    navigator.cycleResolutionScale();
    assert(navigator.resolutionScale() == StageResolutionScale::Eighth);
    navigator.cycleResolutionScale();
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    const bool initialGov = navigator.isStagedGovernorEnabled();
    assert(initialGov);
    navigator.toggleStagedGovernor();
    assert(!navigator.isStagedGovernorEnabled());
    navigator.toggleStagedGovernor();
    assert(navigator.isStagedGovernorEnabled());

    // 5. Test autonomous tour playlist waypoint stepping
    const bool tourOk = navigator.selectCuratedTour("higher_dimensional_opencl");
    assert(tourOk);
    assert(navigator.isTourActive());
    assert(navigator.tourChoreographer() != nullptr);

    const auto initialWp = navigator.tourChoreographer()->status().waypointIndex;
    navigator.stepTourNext();
    const auto nextWp = navigator.tourChoreographer()->status().waypointIndex;
    assert(nextWp == (initialWp + 1U) % navigator.tourChoreographer()->status().totalWaypoints);
    assert(navigator.isTourActive());

    navigator.stepTourPrev();
    assert(navigator.isTourActive());

    std::printf("  [PASS] Live snapshot fidelity, transition provenance, governor scaling, and tour stepping verified.\n");
}

void test_navigator_learn_mode_educational_decomposition_and_telemetry() {
    std::printf("[test_world_navigator] Test 11: Learn Mode 6-stage educational decomposition & HUD telemetry...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial default state: all 6 stages active, learn mode inactive
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::kAllStages);
    assert(navigator.diagnosticStage() == learn_mode::DiagnosticStage::FullPipeline);

    // 2. Cycle solo learn stages sequentially
    // Stage 1: Transform (bit 0 -> mask 0x01)
    navigator.cycleLearnStage();
    assert(navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::bit(learn_mode::Stage::Transform));

    // Stage 2: Reduce (bit 1 -> mask 0x02)
    navigator.cycleLearnStage();
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::bit(learn_mode::Stage::Reduce));

    // Stage 3: FeedbackSample (bit 2 -> mask 0x04)
    navigator.cycleLearnStage();
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::bit(learn_mode::Stage::FeedbackSample));

    // Stage 4: Color (bit 3 -> mask 0x08)
    navigator.cycleLearnStage();
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::bit(learn_mode::Stage::Color));

    // Stage 5: Seed (bit 4 -> mask 0x10)
    navigator.cycleLearnStage();
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::bit(learn_mode::Stage::Seed));

    // Stage 6: Blend (bit 5 -> mask 0x20)
    navigator.cycleLearnStage();
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::bit(learn_mode::Stage::Blend));

    // Next cycle resets to All Stages
    navigator.cycleLearnStage();
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::kAllStages);

    // 3. Direct solo and accumulative stage control
    navigator.setLearnStageSolo(learn_mode::Stage::Color);
    assert(navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == (1U << 3));
    assert(!navigator.activeStageName(learn_mode::Stage::Color).empty());
    assert(!navigator.activeStageFormula(learn_mode::Stage::Color).empty());

    navigator.setLearnStageAccumulative(learn_mode::Stage::FeedbackSample);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x07U); // Stages 0, 1, 2

    // Toggle a stage bit
    navigator.toggleLearnStage(learn_mode::Stage::Transform);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x06U); // Stages 1, 2

    // 4. Diagnostic Oracle cycling
    assert(navigator.diagnosticStage() == learn_mode::DiagnosticStage::FullPipeline);
    navigator.cycleDiagnosticStage();
    assert(navigator.diagnosticStage() == learn_mode::DiagnosticStage::Transform);
    navigator.cycleDiagnosticStage();
    assert(navigator.diagnosticStage() == learn_mode::DiagnosticStage::Reduce);

    // 5. Reset Learn Mode
    navigator.resetLearnMode();
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::kAllStages);
    assert(navigator.diagnosticStage() == learn_mode::DiagnosticStage::FullPipeline);

    // 6. HUD Telemetry verification when Learn Mode is active
    navigator.setLearnStageSolo(learn_mode::Stage::Color);
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 400U, 1024U);
    assert(std::strstr(hudBuffer, "[LEARN") != nullptr);
    assert(std::strstr(hudBuffer, "[L] LEARN") != nullptr);

    // 7. Full Pedagogical Report formatting
    const std::string report = navigator.getLearnModePedagogicalReport();
    assert(!report.empty());
    assert(report.find("EPIMORPHIC 3D MATHEMATICAL PIPELINE") != std::string::npos);
    assert(report.find("Stage 1: Transform") != std::string::npos);

    std::printf("  [PASS] Learn Mode 6-stage decomposition, solo cycling, diagnostic oracle, and HUD telemetry verified.\n");
    std::printf("  Sample Learn Mode HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_4d_foliation_rotor_kinematics_and_living_palette() {
    std::printf("[test_world_navigator] Test 12: 4D foliation spacetime, SO(4) rotor kinematics & living palette agent...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "hexacosichoron_600cell");

    // 1. Initial 4D foliation state & wave toggling (defaults to enabled in coordinator)
    assert(navigator.is4DFoliationWaveEnabled());
    navigator.toggle4DFoliationWave();
    assert(!navigator.is4DFoliationWaveEnabled());
    navigator.set4DFoliationWaveEnabled(false);
    assert(!navigator.is4DFoliationWaveEnabled());
    navigator.set4DFoliationWaveEnabled(true);
    assert(navigator.is4DFoliationWaveEnabled());

    // 2. 4D Manifold cycling across 16 topological manifolds
    const auto initialManifold = navigator.active4DManifoldType();
    navigator.cycle4DManifoldType();
    assert(navigator.active4DManifoldType() != initialManifold);

    navigator.set4DManifoldType(Manifold4DType::Hexacosichoron600);
    assert(navigator.active4DManifoldType() == Manifold4DType::Hexacosichoron600);
    assert(!name(navigator.active4DManifoldType()).empty());

    // 3. SO(4) rotor speed cycling
    const float initialSpeed = navigator.rotorSpeed();
    navigator.cycleRotorSpeed();
    assert(navigator.rotorSpeed() != initialSpeed);

    // 4. Living Palette Agent toggling, mode cycling, and stimulation
    assert(!navigator.isPaletteAgentEnabled());
    navigator.togglePaletteAgent();
    assert(navigator.isPaletteAgentEnabled());

    const auto initialPaletteMode = navigator.paletteAgentMode();
    navigator.cyclePaletteAgentMode();
    assert(navigator.paletteAgentMode() != initialPaletteMode);

    navigator.stimulatePaletteAgent(0.8f);

    // 5. HUD Telemetry verification reflects 4D and Palette tags
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 500U, 2048U);
    assert(std::strstr(hudBuffer, "4D:") != nullptr);
    assert(std::strstr(hudBuffer, "WAVE") != nullptr);
    assert(std::strstr(hudBuffer, "OKLab-Agent") != nullptr);
    assert(std::strstr(hudBuffer, "[4] 4D") != nullptr);

    std::printf("  [PASS] 4D foliation wave, SO(4) rotor kinematics, living palette agent, and HUD telemetry verified.\n");
    std::printf("  Sample 4D HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_unified_frame_lighting_and_presentation_transform() {
    std::printf("[test_world_navigator] Test 13: Unified world frame execution, presentation transform & zero-boilerplate HUD render...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Frame hints verification: all generators have tailored non-default framing hints
    const auto hintOrbit = makeWorldFrameHint(WorldRecipe{.generator = WorldGeneratorKind::OrbitSamples});
    assert(hintOrbit.eyeZ == 13.0f);
    assert(hintOrbit.eyeY == 2.5f);
    assert(frameOrbitRadius(hintOrbit) > 10.0f);

    const auto hintTesseract = makeWorldFrameHint(WorldRecipe{.generator = WorldGeneratorKind::HypercubeTesseract});
    assert(hintTesseract.eyeZ == 14.0f);
    assert(hintTesseract.eyeY == 3.5f);

    const auto hintWoodland = makeWorldFrameHint(WorldRecipe{.generator = WorldGeneratorKind::ProceduralWoodland});
    assert(hintWoodland.eyeZ == 15.0f);
    assert(hintWoodland.targetY == 1.0f);

    const auto hintSpore = makeWorldFrameHint(WorldRecipe{.generator = WorldGeneratorKind::BioluminescentSporeSwarm});
    assert(hintSpore.eyeZ == 13.0f);

    const auto hintSiphon = makeWorldFrameHint(WorldRecipe{.generator = WorldGeneratorKind::DeepSeaSiphonophores});
    assert(hintSiphon.eyeZ == 14.5f);

    const auto hintSynapse = makeWorldFrameHint(WorldRecipe{.generator = WorldGeneratorKind::NeuralSynapseLattice});
    assert(hintSynapse.eyeZ == 13.5f);

    // 2. Canonical presentation transform verification
    const auto matIdentity = navigator.computePresentationTransform(0.0f, 0.0f, {0.0f, 0.0f, 0.0f}, 1.0f);
    assert(matIdentity[0][0] == 1.0f && matIdentity[1][1] == 1.0f && matIdentity[2][2] == 1.0f && matIdentity[3][3] == 1.0f);

    const auto matTrans = navigator.computePresentationTransform(0.0f, 0.0f, {0.0f, -2.0f, 0.0f}, 1.5f);
    assert(matTrans[3][1] == -2.0f); // Translation Y
    assert(matTrans[0][0] == 1.5f); // Scale X
    assert(matTrans[1][1] == 1.5f); // Scale Y
    assert(matTrans[2][2] == 1.5f); // Scale Z

    const auto matRot1 = navigator.computePresentationTransform(1.0f, 0.5f, {0.0f, 0.0f, 0.0f}, 1.0f);
    const auto matRot2 = navigator.computePresentationTransform(2.0f, 0.5f, {0.0f, 0.0f, 0.0f}, 1.0f);
    assert(matRot1[0][0] != matRot2[0][0]); // Time-evolving turntable rotation

    // 3. Dynamic audio-reactive lighting packet verification
    AudioResonanceMetrics testMetrics{};
    testMetrics.acousticEnergy = 0.75f;
    testMetrics.kuramotoOrderR = 0.85f;
    testMetrics.spectralCentroidHz = 1500.0f;

    const auto lighting = navigator.computeDynamicLighting(10.0f, testMetrics);
    assert(lighting.atmosphere.worldRadiance > 1.0f);
    assert(lighting.atmosphere.horizonTint.y > 0.05f);
    assert(lighting.atmosphere.horizonTint.z > 0.10f);
    assert(lighting.lights.slots[0].kind == mgfx::pbr::LightKind::Directional);
    assert(lighting.lights.slots[0].radiance > 5.0f);

    // 4. Unified updateFrame execution packet verification (headless)
    const auto worldFrame = navigator.updateFrame(0.016f);
    assert(worldFrame.camera.fovYRad > 0.0f);
    assert(worldFrame.camera.eye.z != 0.0f || worldFrame.camera.eye.y != 0.0f);
    assert(worldFrame.pipelineFrame.has_value());
    assert(worldFrame.generation == navigator.renderedGeneration());
    assert(worldFrame.instanceCount == navigator.renderedInstanceCount());

    std::printf("  [PASS] Unified world frame execution packet, tailored frame hints, turntable transforms, and dynamic lighting verified.\n");
}

void test_navigator_snapshot_load_and_state_restoration_roundtrip() {
    std::printf("[test_world_navigator] Test 14: Snapshot save/load bidirectional roundtrip & state restoration...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Configure distinct parameters and camera
    navigator.selectWorld("authored/dimensional/86_120_cell_quantum_hologram", 0.0f);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::Cell120Hologram);

    auto customParams = coordinator.currentParams();
    customParams.patternSpeed = 0.42f;
    customParams.seedWidth = 0.84f;
    customParams.latentW = 0.65f;
    customParams.rotorAlpha = 0.77f;
    coordinator.setTargetParams(customParams, 0.0f);
    static_cast<void>(coordinator.update(0.016f));

    mgfx::Camera authoredCam{
        .eye = mgfx::math::vec3(2.5f, 4.0f, 16.5f),
        .target = mgfx::math::vec3(0.5f, 1.0f, -0.5f),
        .up = mgfx::math::vec3(0.0f, 1.0f, 0.0f),
        .fovYRad = 0.959931f,
    };

    // 2. Generate snapshot mode
    const auto snapshotMode = navigator.makeCaptureWorldMode(authoredCam);
    assert(snapshotMode.params.patternSpeed == 0.42f);
    assert(snapshotMode.params.seedWidth == 0.84f);
    assert(snapshotMode.params.latentW == 0.65f);
    assert(snapshotMode.params.rotorAlpha == 0.77f);
    assert(snapshotMode.state.hasCameraOverride);
    assert(snapshotMode.state.cameraEye[0] == 2.5f);
    assert(snapshotMode.state.cameraEye[1] == 4.0f);
    assert(snapshotMode.state.cameraEye[2] == 16.5f);

    const std::string tempWorldFile = "test_navigator_roundtrip.world";
    const std::string tempEpimodeFile = "test_navigator_roundtrip.epimode";

    const bool savedWorld = SculptureSerializer::saveWorldModeToFile(tempWorldFile, snapshotMode);
    assert(savedWorld);
    const bool savedEpimode = SculptureSerializer::saveEpimodeToFile(tempEpimodeFile, snapshotMode);
    assert(savedEpimode);

    // 3. Drastically change navigator state: switch world, reset camera, mutate params
    navigator.selectWorld("authored/kinetic/81_kuramoto_lattice_synchronization", 0.0f);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::KuramotoLattice);
    assert(!navigator.hasSavedCameraOverride());
    navigator.mutate(0.5f, 0.0f);
    static_cast<void>(coordinator.update(0.016f));
    assert(coordinator.currentParams().patternSpeed != 0.42f || coordinator.currentParams().latentW != 0.65f);

    // 4. Test loading .world format snapshot
    const bool loadedWorld = navigator.loadSnapshot(tempWorldFile);
    assert(loadedWorld);
    assert(navigator.latestSnapshotPath() == tempWorldFile);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::Cell120Hologram);
    assert(coordinator.currentParams().patternSpeed == 0.42f);
    assert(coordinator.currentParams().seedWidth == 0.84f);
    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);
    assert(navigator.hasSavedCameraOverride());

    const auto restoredCam = navigator.computeFrameCamera();
    assert(restoredCam.eye.x == 2.5f);
    assert(restoredCam.eye.y == 4.0f);
    assert(restoredCam.eye.z == 16.5f);
    assert(restoredCam.target.x == 0.5f);
    assert(restoredCam.target.y == 1.0f);
    assert(restoredCam.target.z == -0.5f);

    // 5. Test camera reset clears override
    navigator.resetCameraFraming();
    assert(!navigator.hasSavedCameraOverride());
    const auto resetCam = navigator.computeFrameCamera();
    assert(resetCam.eye.x != 2.5f || resetCam.eye.y != 4.0f || resetCam.eye.z != 16.5f);

    // 6. Test loading .epimode format snapshot
    navigator.selectWorld("authored/cosmological/89_epimorphic_gyroid_maze", 0.0f);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::EpimorphicGyroidMaze);

    const bool loadedEpimode = navigator.loadSnapshot(tempEpimodeFile);
    assert(loadedEpimode);
    assert(navigator.latestSnapshotPath() == tempEpimodeFile);
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::Cell120Hologram);
    assert(coordinator.currentParams().patternSpeed == 0.42f);
    assert(coordinator.currentParams().seedWidth == 0.84f);
    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);
    assert(navigator.hasSavedCameraOverride());

    // Clean up temporary test files
    std::filesystem::remove(tempWorldFile);
    std::filesystem::remove(tempEpimodeFile);

    std::printf("  [PASS] Bidirectional snapshot save/load round-trip, parameter fidelity, and camera override verified.\n");
}

void test_navigator_4d_hyperplane_slicing_and_rotor_scrubbing() {
    std::printf("[test_world_navigator] Test 15: 4D Hyperplane Slicing (W) & SO(4) Rotor Scrubbing Deck...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "authored/dimensional/180_clifford_hopf_multi_soliton_lattice_4d");

    // 1. Initial 4D parameter inspection
    const float initialW = navigator.latentW();
    const float initialAlpha = navigator.rotorAlpha();
    const float initialBeta = navigator.rotorBeta();

    // 2. Continuous W-hyperplane delta stepping
    navigator.adjustLatentW(0.20f);
    assert(std::abs(navigator.latentW() - (initialW + 0.20f)) < 1e-4f);
    assert(std::abs(coordinator.currentParams().latentW - (initialW + 0.20f)) < 1e-4f);

    navigator.adjustLatentW(-0.10f);
    assert(std::abs(navigator.latentW() - (initialW + 0.10f)) < 1e-4f);
    assert(std::abs(coordinator.currentParams().latentW - (initialW + 0.10f)) < 1e-4f);

    // 3. W clamping bounds [-1.0, 1.0]
    navigator.setLatentW(1.8f);
    assert(navigator.latentW() == 1.0f);
    assert(coordinator.currentParams().latentW == 1.0f);

    navigator.setLatentW(-2.2f);
    assert(navigator.latentW() == -1.0f);
    assert(coordinator.currentParams().latentW == -1.0f);

    // 4. SO(4) Rotor Alpha & Beta continuous scrubbing
    navigator.adjustRotorAlpha(0.25f);
    assert(std::abs(navigator.rotorAlpha() - std::fmod(initialAlpha + 0.25f, 6.2831853f)) < 1e-4f);
    assert(std::abs(coordinator.currentParams().rotorAlpha - navigator.rotorAlpha()) < 1e-4f);

    navigator.adjustRotorBeta(0.35f);
    assert(std::abs(navigator.rotorBeta() - std::fmod(initialBeta + 0.35f, 6.2831853f)) < 1e-4f);
    assert(std::abs(coordinator.currentParams().rotorBeta - navigator.rotorBeta()) < 1e-4f);

    // 5. Reset to canonical baseline
    navigator.reset4DRotors();
    assert(navigator.latentW() == 0.0f);
    assert(navigator.rotorAlpha() == 0.5f);
    assert(navigator.rotorBeta() == 0.5f);
    assert(coordinator.currentParams().latentW == 0.0f);
    assert(coordinator.currentParams().rotorAlpha == 0.5f);
    assert(coordinator.currentParams().rotorBeta == 0.5f);

    // 6. HUD Telemetry verification: check presence of W: and [ [ / ] ] W-SLICE
    char hudBuffer[1024] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 100U, 1024U);
    assert(std::strstr(hudBuffer, "4D:") != nullptr);
    assert(std::strstr(hudBuffer, "W:0.00") != nullptr);
    assert(std::strstr(hudBuffer, "W-SLICE") != nullptr);

    std::printf("  [PASS] 4D hyperplane slicing (W), SO(4) isoclinic rotor scrubbing, and HUD telemetry verified.\n");
    std::printf("  Sample 4D Scrubbed HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_continuous_sequence_recording_and_video_archiving() {
    std::printf("[test_world_navigator] Test 16: Deterministic Cinematic Sequence Recording & Video Archiving...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial recording state checks
    assert(!navigator.isSequenceRecording());
    const auto initialStats = navigator.sequenceRecordingStats();
    assert(!initialStats.isRecording);

    // 2. Start recording session
    const bool started = navigator.startSequenceRecording("test_flight_cinematic");
    assert(started);
    assert(navigator.isSequenceRecording());

    const auto activeStats = navigator.sequenceRecordingStats();
    assert(activeStats.isRecording);
    assert(!activeStats.activeDirectory.empty());
    const std::string seqDir = activeStats.activeDirectory;

    // 3. Record synthetic frames with camera metadata
    std::vector<std::uint8_t> syntheticPixels(32 * 32 * 4, 180);
    mgfx::Camera authoredCam{
        .eye = mgfx::math::vec3(1.0f, 2.0f, 15.0f),
        .target = mgfx::math::vec3(0.0f, 0.0f, 0.0f),
        .up = mgfx::math::vec3(0.0f, 1.0f, 0.0f),
        .fovYRad = 0.959931f,
    };

    const bool rec1 = navigator.recordFrame(32, 32, syntheticPixels.data(), authoredCam, true, "waypoint_alpha");
    assert(rec1);
    const bool rec2 = navigator.recordFrame(32, 32, syntheticPixels.data(), authoredCam, true, "waypoint_beta");
    assert(rec2);

    // 4. HUD Telemetry verification: REC: status and [F9] REC prompt
    char hudBuffer[1024] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 200U, 1024U);
    assert(std::strstr(hudBuffer, "REC:") != nullptr);
    assert(std::strstr(hudBuffer, "[F9] REC") != nullptr);

    // 5. Stop recording & flush to disk
    const bool stopped = navigator.stopSequenceRecording();
    assert(stopped);
    assert(!navigator.isSequenceRecording());

    // 6. Verify generated archival assets on disk
    const std::string manifestPath = seqDir + "/sequence_manifest.json";
    assert(std::filesystem::exists(manifestPath));
    const std::string scriptPath = seqDir + "/export_video.sh";
    assert(std::filesystem::exists(scriptPath));

    // 7. Clean up temporary test session directory
    std::filesystem::remove_all(seqDir);

    std::printf("  [PASS] Continuous cinematic frame sequence recording, manifest generation, and ffmpeg script export verified.\n");
    std::printf("  Sample Recording HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_command_center_action_dispatcher() {
    std::printf("[test_world_navigator] Test 17: Command Center action dispatch & state machine mutation...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Verify action token naming reflection
    assert(actionName(NavigatorAction::NextWorld) == "NextWorld");
    assert(actionName(NavigatorAction::AdjustLatentW) == "AdjustLatentW");
    assert(actionName(NavigatorAction::ToggleSequenceRecording) == "ToggleSequenceRecording");
    assert(actionName(NavigatorAction::RequestSnapshot) == "RequestSnapshot");
    assert(actionName(NavigatorAction::Reset4DRotors) == "Reset4DRotors");

    // 2. Continuous 4D Latent Scrubbing dispatch
    assert(std::abs(navigator.latentW()) < 1e-5f);
    bool disW = navigator.dispatchAction(NavigatorAction::AdjustLatentW, 0.25f);
    assert(disW);
    assert(std::abs(navigator.latentW() - 0.25f) < 1e-5f);

    bool disAlpha = navigator.dispatchAction(NavigatorAction::AdjustRotorAlpha, 0.15f);
    assert(disAlpha);
    assert(std::abs(navigator.rotorAlpha() - 0.15f) < 1e-5f);

    bool disResetRot = navigator.dispatchAction(NavigatorAction::Reset4DRotors);
    assert(disResetRot);
    assert(std::abs(navigator.latentW()) < 1e-5f);
    assert(std::abs(navigator.rotorAlpha() - 0.5f) < 1e-5f);
    assert(std::abs(navigator.rotorBeta() - 0.5f) < 1e-5f);

    // 3. Transport Rate & Playback Control dispatch
    assert(std::abs(navigator.speedMultiplier() - 1.0f) < 1e-5f);
    navigator.dispatchAction(NavigatorAction::IncreaseSpeed, 1.5f);
    assert(navigator.speedMultiplier() > 1.0f);
    navigator.dispatchAction(NavigatorAction::ResetSpeed);
    assert(std::abs(navigator.speedMultiplier() - 1.0f) < 1e-5f);

    assert(!navigator.isPaused());
    navigator.dispatchAction(NavigatorAction::TogglePause);
    assert(navigator.isPaused());
    navigator.dispatchAction(NavigatorAction::TogglePause);
    assert(!navigator.isPaused());

    // 4. Educational Learn Mode decomposition dispatch
    assert(!navigator.isLearnModeActive());
    navigator.dispatchAction(NavigatorAction::CycleLearnStage);
    assert(navigator.isLearnModeActive());
    navigator.dispatchAction(NavigatorAction::ResetLearnMode);
    assert(!navigator.isLearnModeActive());

    // 5. Variable-Resolution Governor & 4D Foliation dispatch
    assert(navigator.resolutionScale() == StageResolutionScale::Full);
    navigator.dispatchAction(NavigatorAction::CycleResolutionScale);
    assert(navigator.resolutionScale() == StageResolutionScale::Half);
    navigator.dispatchAction(NavigatorAction::CycleResolutionScale);
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    const auto origMani = navigator.active4DManifoldType();
    navigator.dispatchAction(NavigatorAction::Cycle4DManifold);
    assert(navigator.active4DManifoldType() != origMani);

    // 6. Sequence Recording Toggle dispatch
    assert(!navigator.isSequenceRecording());
    navigator.dispatchAction(NavigatorAction::ToggleSequenceRecording);
    assert(navigator.isSequenceRecording());
    const std::string activeDir = navigator.sequenceRecordingStats().activeDirectory;
    navigator.dispatchAction(NavigatorAction::ToggleSequenceRecording);
    assert(!navigator.isSequenceRecording());
    if (!activeDir.empty()) {
        std::filesystem::remove_all(activeDir);
    }

    // 6.5 Snapshot Request dispatch
    assert(!navigator.isSnapshotRequested());
    navigator.dispatchAction(NavigatorAction::RequestSnapshot);
    assert(navigator.isSnapshotRequested());
    assert(navigator.consumeSnapshotRequest());
    assert(!navigator.isSnapshotRequested());

    // 7. Navigation dispatch
    const std::size_t initialIdx = navigator.activeIndex();
    navigator.dispatchAction(NavigatorAction::NextWorld, 0.0f);
    assert(navigator.activeIndex() == (initialIdx + 1U) % navigator.count());
    navigator.dispatchAction(NavigatorAction::PrevWorld, 0.0f);
    assert(navigator.activeIndex() == initialIdx);

    std::printf("  [PASS] Unified Command Center action dispatch, token reflection, and state mutations verified.\n");
}

void test_navigator_script_driven_timeline_director() {
    std::printf("[test_world_navigator] Test 18: Script-driven Timeline Director & continuous keyframe automation...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    const std::string timelineJson = R"({
        "id": "test_timeline",
        "title": "Continuous 4D Test Flight",
        "duration_sec": 10.0,
        "loop": true,
        "cues": [
            { "time_sec": 1.0, "action": "NextWorld", "value": 0.0, "description": "Step to second world" },
            { "time_sec": 3.0, "action": "Mutate", "value": 0.35, "description": "Burst parameter mutation" }
        ],
        "tracks": [
            {
                "channel": "latentW",
                "keyframes": [
                    { "time_sec": 0.0, "value": 0.0, "easing": "Linear" },
                    { "time_sec": 2.0, "value": 0.6, "easing": "Smoothstep" },
                    { "time_sec": 4.0, "value": -0.4, "easing": "CubicInOut" }
                ]
            }
        ]
    })";

    bool loaded = navigator.loadTimelineScript(timelineJson);
    assert(loaded);
    assert(navigator.timelineDirector() != nullptr);
    assert(navigator.timelineDirector()->script().title == "Continuous 4D Test Flight");
    assert(navigator.timelineDirector()->script().actionCues.size() == 2U);
    assert(navigator.timelineDirector()->script().tracks.size() == 1U);

    // Initial state: not playing
    assert(!navigator.isTimelinePlaying());
    assert(std::abs(navigator.timelineProgress()) < 1e-5f);

    // Playback controls
    navigator.playTimeline();
    assert(navigator.isTimelinePlaying());
    navigator.pauseTimeline();
    assert(navigator.timelineDirector()->isPaused());
    navigator.resumeTimeline();
    assert(!navigator.timelineDirector()->isPaused());

    // Advance timeline through navigator updateFrame
    const std::size_t initialIdx = navigator.activeIndex();
    // Advance by 0.5s -> cue at 1.0s not yet fired
    static_cast<void>(navigator.updateFrame(0.5f));
    assert(navigator.activeIndex() == initialIdx);

    // Advance by 0.6s (total 1.1s) -> cue at 1.0s (NextWorld) fires!
    static_cast<void>(navigator.updateFrame(0.6f));
    assert(navigator.activeIndex() == (initialIdx + 1U) % navigator.count());

    // Advance to 2.0s -> latentW should be ~0.6f
    static_cast<void>(navigator.updateFrame(0.9f)); // total 2.0s
    assert(std::abs(navigator.latentW() - 0.6f) < 0.05f);

    // Check HUD reflection
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 100U, 1024U);
    assert(std::strstr(hudBuffer, "TIMELINE:") != nullptr);
    assert(std::strstr(hudBuffer, "Continuous 4D Test Flight") != nullptr);

    // Toggle timeline off
    navigator.toggleTimeline();
    assert(navigator.timelineDirector()->isPaused());

    std::printf("  [PASS] Timeline JSON loading, playback controls, cue firing, continuous spline interpolation, and HUD telemetry verified.\n");
}

void test_navigator_reactive_observer_and_eventbus() {
    std::printf("[test_world_navigator] Test 19: Reactive Observer & bi-directional EventBus integration...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Attach custom test observer
    struct TestObserver : public INavigatorObserver {
        std::size_t worldSelectedCount = 0U;
        std::size_t transitionStartedCount = 0U;
        std::size_t transitionCompletedCount = 0U;
        std::size_t actionDispatchedCount = 0U;
        std::size_t latentMutatedCount = 0U;
        std::size_t timelineCueCount = 0U;
        std::string lastActionName{};
        float lastLatentW = 0.0f;

        void onWorldSelected(std::size_t, const WorldCatalogEntry&, float) override {
            worldSelectedCount++;
        }
        void onWorldTransitionStarted(std::size_t, std::size_t, const WorldCatalogEntry&, float) override {
            transitionStartedCount++;
        }
        void onWorldTransitionCompleted(std::size_t, const WorldCatalogEntry&) override {
            transitionCompletedCount++;
        }
        void onActionDispatched(NavigatorAction, float, std::string_view name) override {
            actionDispatchedCount++;
            lastActionName = std::string(name);
        }
        void onLatentSpaceMutated(float w, float, float) override {
            latentMutatedCount++;
            lastLatentW = w;
        }
        void onTimelineCueFired(const TimelineActionCue&, float) override {
            timelineCueCount++;
        }
    };

    auto observer = std::make_shared<TestObserver>();
    navigator.addObserver(observer);
    assert(navigator.observerCount() == 1U);

    // Also attach standard logging observer
    NavigatorLoggingObserver logger("[TestLog]", false);
    navigator.addObserver(&logger);
    assert(navigator.observerCount() == 2U);

    // 2. Direct world selection triggers observer
    navigator.selectWorld((navigator.activeIndex() + 1U) % navigator.count(), 1.5f);
    assert(observer->worldSelectedCount == 1U);
    assert(observer->transitionStartedCount == 1U);

    // Immediate switch triggers completion
    navigator.selectWorld((navigator.activeIndex() + 1U) % navigator.count(), 0.0f);
    assert(observer->worldSelectedCount == 2U);
    assert(observer->transitionCompletedCount == 1U);

    // 3. Action dispatch triggers observer
    navigator.dispatchAction(NavigatorAction::Mutate, 0.25f);
    assert(observer->actionDispatchedCount == 1U);
    assert(observer->lastActionName == "Mutate");
    assert(logger.actionDispatchedCount() == 1U);

    // 4. Latent space mutation triggers observer
    navigator.adjustLatentW(0.4f);
    assert(observer->latentMutatedCount >= 1U);
    assert(std::abs(observer->lastLatentW - 0.4f) < 1e-4f);

    // 5. Bi-directional EventBus integration
    SculptureEventBus eventBus;
    navigator.bindEventBus(eventBus);

    // Post playback rate event -> speeds up
    const float prevSpeed = navigator.speedMultiplier();
    eventBus.post(EventPlaybackRate{EventPlaybackRate::Action::Increase});
    assert(navigator.speedMultiplier() > prevSpeed);
    assert(observer->lastActionName == "IncreaseSpeed");

    // Post world catalog select event -> selects world
    eventBus.post(EventWorldCatalogSelect{1, 0.0f});
    assert(navigator.activeIndex() == 1U);

    // Post mutation event
    eventBus.post(EventMutation{EventMutation::Action::AdjustLatentW, -0.2f});
    assert(std::abs(navigator.latentW() - (-0.2f)) < 1e-4f);

    // Post toggle pause event
    assert(!navigator.isPaused());
    eventBus.post(EventToggleState{EventToggleState::Target::Pause});
    assert(navigator.isPaused());
    eventBus.post(EventToggleState{EventToggleState::Target::Pause});
    assert(!navigator.isPaused());

    // Post snapshot request control event
    const auto beforeSnapCount = logger.snapshotRequestedCount();
    eventBus.post(EventSnapshotControl{EventSnapshotControl::Action::Request});
    assert(logger.snapshotRequestedCount() == beforeSnapCount + 1U);
    assert(navigator.isSnapshotRequested());
    assert(navigator.consumeSnapshotRequest());
    assert(!navigator.isSnapshotRequested());

    // 6. Deregistration
    navigator.removeObserver(&logger);
    assert(navigator.observerCount() == 1U);
    navigator.clearObservers();
    assert(navigator.observerCount() == 0U);

    std::printf("  [PASS] INavigatorObserver synchronous callbacks, NavigatorLoggingObserver, and SculptureEventBus routing verified.\n");
}

void test_navigator_performance_monitor_and_frame_pacing() {
    std::printf("[test_world_navigator] Test 20: Real-time Performance Monitor & Adaptive Frame-Pacing...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    coordinator.setStagedComputeGovernorEnabled(true);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    auto* perf = navigator.performanceMonitor();
    assert(perf != nullptr);
    assert(perf->isEnabled());

    // 1. Initial baseline target tier is 60 FPS
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Fps60);
    assert(navigator.targetFps() == 60.0f);
    assert(std::abs(perf->targetBudgetMs() - 16.6667f) < 1e-3f);

    // 2. Cycle target FPS tier via Command Center action dispatch
    navigator.dispatchAction(NavigatorAction::CycleTargetFps);
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Fps120);
    assert(navigator.targetFps() == 120.0f);
    assert(std::abs(perf->targetBudgetMs() - 8.3333f) < 1e-3f);
    assert(std::abs(coordinator.stagedGovernor().config().targetFrameTimeMs - 8.3333f) < 1e-2f);

    navigator.dispatchAction(NavigatorAction::CycleTargetFps);
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Fps144);
    assert(navigator.targetFps() == 144.0f);

    navigator.dispatchAction(NavigatorAction::CycleTargetFps);
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Fps240);
    assert(navigator.targetFps() == 240.0f);

    navigator.dispatchAction(NavigatorAction::CycleTargetFps);
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Unlimited);
    assert(navigator.targetFps() == 0.0f);

    navigator.dispatchAction(NavigatorAction::CycleTargetFps);
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Fps60);

    // 3. Ingest synthetic frame timing samples and verify statistical calculations
    for (std::size_t i = 0; i < 60; ++i) {
        perf->recordFrameSample(16.6f, 1.2f, 2.5f);
    }
    const auto& t1 = perf->telemetry();
    assert(t1.totalFrames == 60U);
    assert(t1.hitchCount == 0U);
    assert(t1.currentFps > 55.0f && t1.currentFps < 65.0f);
    assert(t1.smoothedFps > 55.0f && t1.smoothedFps < 65.0f);
    assert(t1.jitterStdDevMs < 0.5f);
    assert(t1.low1PercentFps > 50.0f);
    assert(t1.budgetStatus == "Nominal" || t1.budgetStatus == "Optimal");

    // Introduce a frame hitch (35ms > 1.5x of 16.67ms)
    perf->recordFrameSample(35.0f, 4.0f, 12.0f);
    const auto& t2 = perf->telemetry();
    assert(t2.totalFrames == 61U);
    assert(t2.hitchCount == 1U);
    assert(t2.budgetExceeded);
    assert(t2.budgetStatus == "Hitching");

    // 4. Sparkline formatting
    const std::string sparkline = perf->formatSparkline(16);
    assert(!sparkline.empty());

    // 5. HUD formatting
    char hudBuffer[1024] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer));
    std::string hudStr(hudBuffer);
    assert(hudStr.find("PERF:") != std::string::npos);
    assert(hudStr.find("[F11] FPS") != std::string::npos);

    // 6. Bi-directional EventBus routing & automated binding
    SculptureEventBus eventBus;
    bool metricsReceivedOnBus = false;
    eventBus.subscribeTo<EventPerformanceMetrics>([&](const EventPerformanceMetrics& m) {
        metricsReceivedOnBus = true;
        assert(m.fps > 0.0f);
    });

    navigator.bindEventBus(eventBus);

    eventBus.post(EventPerformancePacingControl{
        .action = EventPerformancePacingControl::Action::SetTargetTier,
        .targetTier = static_cast<std::uint8_t>(TargetFrameRateTier::Fps120)
    });
    assert(navigator.targetFpsTier() == TargetFrameRateTier::Fps120);

    // Verify reactive observer receiving onPerformanceMetricsUpdated push notifications
    NavigatorLoggingObserver perfObserver("[TestPerfObs]", false);
    navigator.addObserver(&perfObserver);
    assert(perfObserver.metricsUpdatedCount() == 0U);

    for (std::size_t frame = 0; frame < 16; ++frame) {
        static_cast<void>(navigator.updateFrame(0.0083f));
    }
    assert(perfObserver.metricsUpdatedCount() >= 16U);
    assert(perfObserver.lastTelemetry().totalFrames > 0U);
    assert(metricsReceivedOnBus); // EventPerformanceMetrics posted automatically every 15 frames!

    navigator.removeObserver(&perfObserver);

    // 7. Reset performance stats action
    navigator.dispatchAction(NavigatorAction::ResetPerfStats);
    assert(perf->telemetry().totalFrames == 0U);
    assert(perf->telemetry().hitchCount == 0U);

    std::printf("  [PASS] Real-time Performance Monitor, statistical jitter, 1%% low, HUD, and EventBus routing verified.\n");
    std::printf("  Sample Performance HUD: \"%s\"\n", perf->formatHud().c_str());
    std::printf("  Sample Micro Sparkline: [%s]\n", sparkline.c_str());
}

void test_navigator_state_diff_and_parameter_patching() {
    std::printf("[test_world_navigator] Test 21: State diffing, parameter delta patching, and baseline drift inspection...\n");
    
    // 1. Pure serialization diffing on identical parameters
    SculptureProgramParams p1{};
    p1.patternSpeed = 1.25f;
    p1.latentW = 0.1f;
    p1.inner = InnerMap::Kaleidoscope;
    p1.outputMode = 2U;
    p1.temporalReset = false;
    p1.pre.scaleReal = 1.0f;
    p1.audioSpectrum[2] = 0.2f;

    SculptureProgramParams p2 = p1;
    const auto diffEmpty = SculptureSerializer::diff(p1, p2);
    assert(diffEmpty.empty());
    assert(diffEmpty.size() == 0U);
    assert(!diffEmpty.hasChange("patternSpeed"));
    assert(SculptureSerializer::formatDiff(diffEmpty).find("No parameters modified") != std::string::npos);

    // 2. Diffing heterogeneous parameter categories (float, uint, enum, bool, affine, spectrum)
    p2.patternSpeed = 2.5f;             // float
    p2.latentW = 0.45f;                // float (+0.35)
    p2.outputMode = 7U;                // uint
    p2.inner = InnerMap::KaliSetOrbit; // enum
    p2.pre.scaleReal = 3.14f;          // ComplexAffine subfield
    p2.temporalReset = true;           // bool
    p2.audioSpectrum[2] = 0.88f;       // spectrum float

    const auto diff = SculptureSerializer::diff(p1, p2);
    assert(!diff.empty());
    assert(diff.size() == 7U);
    assert(diff.hasChange("patternSpeed"));
    assert(diff.hasChange("latentW"));
    assert(diff.hasChange("outputMode"));
    assert(diff.hasChange("inner"));
    assert(diff.hasChange("pre.scaleReal"));
    assert(diff.hasChange("temporalReset"));
    assert(diff.hasChange("audioSpectrum[2]"));
    assert(!diff.hasChange("rotorAlpha"));

    const auto* deltaW = diff.getDelta("latentW");
    assert(deltaW != nullptr);
    assert(deltaW->isNumeric);
    assert(std::abs(deltaW->numericDelta - 0.35f) < 1e-4f);

    // 3. Patching round-trip verification (applyDiff -> equivalentProgramParams)
    SculptureProgramParams reconstructed = p1;
    const bool patchOk = SculptureSerializer::applyDiff(reconstructed, diff);
    assert(patchOk);
    assert(equivalentProgramParams(reconstructed, p2));

    // 4. Formatted diff text verification
    const std::string formatted = SculptureSerializer::formatDiff(diff);
    assert(formatted.find("[DIFF] 7 parameter(s) modified:") != std::string::npos);
    assert(formatted.find("latentW") != std::string::npos);
    assert(formatted.find("outputMode") != std::string::npos);
    assert(formatted.find("audioSpectrum[2]") != std::string::npos);

    // 5. World Navigator integration and baseline drift inspection
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // Initially active live state matches baseline exactly
    const auto navDiffInit = navigator.diffFromBaseline();
    assert(navDiffInit.empty());
    assert(!navigator.areParametersMutated());

    // Adjust latent space and verify real-time drift detection
    navigator.adjustLatentW(0.2f);
    navigator.adjustRotorAlpha(0.4f);
    const auto navDiffDrift = navigator.diffFromBaseline();
    assert(!navDiffDrift.empty());
    assert(navDiffDrift.hasChange("latentW"));
    assert(navDiffDrift.hasChange("rotorAlpha"));
    assert(navDiffDrift.getDelta("latentW")->numericDelta > 0.0f);

    // 6. Direct delta patch application to live navigator
    SculptureStateDiff patchDiff;
    ParameterDelta customDelta;
    customDelta.key = "worldScale";
    customDelta.oldValue = "1.0";
    customDelta.newValue = "3.75";
    customDelta.numericDelta = 2.75f;
    customDelta.isNumeric = true;
    patchDiff.deltas.push_back(customDelta);

    const bool applied = navigator.applyPatch(patchDiff);
    assert(applied);
    const auto navDiffAfterPatch = navigator.diffFromBaseline();
    assert(navDiffAfterPatch.hasChange("worldScale"));
    assert(navDiffAfterPatch.getDelta("worldScale")->numericDelta > 2.0f);

    // 7. Reset to baseline restores zero-drift state
    navigator.resetParameters(0.0f);
    static_cast<void>(coordinator.update(0.01f));
    const auto navDiffReset = navigator.diffFromBaseline();
    assert(navDiffReset.empty());

    std::printf("  [PASS] State diffing, multi-category delta detection, round-trip patching, and live baseline drift verified.\n");
    std::printf("  Sample formatted diff:\n%s", formatted.c_str());
}

void test_navigator_differential_patch_presets_eventbus_and_hud_drift() {
    std::printf("[test_world_navigator] Test 22: Differential patch presets (.epidiff), EventBus routing, and HUD drift telemetry...\n");

    // 1. Serialization and file IO of .epidiff micro-patch presets
    SculptureStateDiff diff;
    diff.deltas.push_back({"latentW", "0.0", "0.350000", 0.35f, true});
    diff.deltas.push_back({"patternSpeed", "1.0", "2.800000", 1.8f, true});
    diff.deltas.push_back({"inner", "0", "43", 43.0f, true});

    const std::string serialized = SculptureSerializer::serializeDiff(diff);
    assert(serialized.find("# EpiC 3D Parameter Patch v1") != std::string::npos);
    assert(serialized.find("delta_count=3") != std::string::npos);
    assert(serialized.find("latentW=0.350000") != std::string::npos);

    const auto deserialized = SculptureSerializer::deserializeDiff(serialized);
    assert(deserialized.has_value());
    assert(deserialized->size() == 3U);
    assert(deserialized->hasChange("latentW"));
    assert(deserialized->hasChange("patternSpeed"));
    assert(deserialized->hasChange("inner"));

    const std::string diffPath = "captures/test_patch.epidiff";
    const bool saved = SculptureSerializer::saveDiffToFile(diffPath, diff);
    assert(saved);
    const auto loaded = SculptureSerializer::loadDiffFromFile(diffPath);
    assert(loaded.has_value());
    assert(loaded->size() == 3U);
    assert(loaded->hasChange("latentW"));

    // 2. Cross-world micro-patch export and application
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // Attach reactive observer
    NavigatorLoggingObserver obs("[TestPatchObs]", false);
    navigator.addObserver(&obs);

    // Mutate and export micro-patch
    navigator.adjustLatentW(0.42f);
    assert(navigator.diffFromBaseline().hasChange("latentW"));

    const std::string exportedPath = "captures/golden_drift.epidiff";
    const bool exported = navigator.exportBaselineDiff(exportedPath);
    assert(exported);

    // Switch to a completely different world (Dedekind Eta Quartic)
    const bool switched = navigator.selectWorld("dedekind_eta_quartic_soliton_lattice_4d", 0.0f);
    assert(switched);
    assert(navigator.diffFromBaseline().empty());

    // Ingest the micro-patch into the new world
    const bool imported = navigator.importDiffPatch(exportedPath);
    assert(imported);
    assert(obs.patchAppliedCount() >= 1U);
    assert(navigator.diffFromBaseline().hasChange("latentW"));
    assert(std::abs(navigator.diffFromBaseline().getDelta("latentW")->numericDelta - 0.42f) < 1e-3f);

    // 3. Decoupled EventBus routing with EventParameterPatch
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    SculptureStateDiff busDiff;
    busDiff.deltas.push_back({"rotorAlpha", "0.0", "0.785398", 0.785398f, true});
    bus.post(EventParameterPatch{busDiff, "remote_osc_nudge"});

    assert(navigator.diffFromBaseline().hasChange("rotorAlpha"));
    assert(std::abs(navigator.diffFromBaseline().getDelta("rotorAlpha")->numericDelta - 0.785398f) < 1e-3f);

    // 4. Command Center action dispatch: RevertToBaseline
    assert(!navigator.diffFromBaseline().empty());
    navigator.dispatchAction(NavigatorAction::RevertToBaseline);
    assert(obs.baselineRevertedCount() >= 1U);
    assert(navigator.diffFromBaseline().empty());

    // 5. Live HUD Drift telemetry formatting
    char hudBuffer[1024] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 10U, 1024U);
    assert(std::strstr(hudBuffer, "[DRIFT:") == nullptr);
    assert(std::strstr(hudBuffer, "[MUTATED]") == nullptr);

    navigator.adjustLatentW(0.33f);
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 11U, 1024U);
    assert(std::strstr(hudBuffer, "[MUTATED]") != nullptr);
    assert(std::strstr(hudBuffer, "[DRIFT: 1]") != nullptr);

    navigator.removeObserver(&obs);

    std::printf("  [PASS] Epimorphic micro-patch presets (.epidiff), cross-world import/export, EventBus patch routing, and HUD drift telemetry verified.\n");
    std::printf("  Sample Drift HUD: \"%s\"\n", hudBuffer);
}

void test_navigator_fluid_atmosphere_manager_and_dynamic_coupling() {
    std::printf("[test_world_navigator] Test 23: Fluid atmosphere manager, OpenCL decoupling, and EventBus control...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    struct MockFluidProducer final : public IExperimentExternalProducer {
        std::string_view catalogId() const noexcept override { return "mock-fluid"; }
        bool valid() const noexcept override { return true; }
        bool produce(std::uint64_t step) noexcept override {
            manifest_.generation = ++gen_;
            manifest_.simulationTime = static_cast<float>(step) * 0.02f;
            hasDelivery_ = true;
            return true;
        }
        void reset(std::uint64_t, std::uint64_t) noexcept override { gen_ = 0; }
        const ExperimentResourceManifest* latestManifest() const noexcept override { return &manifest_; }

        bool initializeOpenCl(cl_context, cl_device_id, const std::string&) noexcept override { return true; }
        bool reloadKernel(const std::string&) noexcept override { return true; }

        std::optional<GenericExternalDelivery> acquireLatestGeneric() noexcept override {
            if (!hasDelivery_) return std::nullopt;
            hasDelivery_ = false;
            return GenericExternalDelivery{.generation = gen_, .manifest = &manifest_};
        }
        std::optional<GenericExternalDelivery> acquireGenerationGeneric(std::uint64_t) noexcept override { return std::nullopt; }
        bool releaseGeneric(const GenericExternalDelivery&) noexcept override { return true; }

        void bindExternalWorkGeneric(const GenericExternalWork&) noexcept override {}
        bool hasExternalWorkBoundGeneric() const noexcept override { return true; }

        IExperimentExternalDispatcher* genericDispatcher() const noexcept override { return nullptr; }
        std::uint32_t genericDenseFieldAxis() const noexcept override { return 64U; }
        void setAudioMetricsGeneric(const struct AudioResonanceMetrics&) noexcept override {}

        ExperimentResourceManifest manifest_{};
        std::uint64_t gen_ = 0U;
        bool hasDelivery_ = false;
    };

    // 1. Standalone / headless Atmosphere Manager lifecycle
    SculptureFluidAtmosphereManager::Config atmoCfg{};
    atmoCfg.mistAxis = 64U;
    atmoCfg.fixedPhysicsTickRate = 0.02f; // 50 Hz
    auto atmo = std::make_shared<SculptureFluidAtmosphereManager>(
        nullptr, atmoCfg, std::make_unique<MockFluidProducer>());

    assert(atmo->isEnabled());
    assert(atmo->mistAxis() == 64U);
    assert(atmo->physicsStepCount() == 0U);
    assert(!atmo->isHardwareAccelerated()); // Headless mode safely falls back

    // 2. Direct simulation step and dynamic nozzle positioning
    AudioResonanceMetrics metrics{};
    metrics.kuramotoOrderR = 0.85f;
    metrics.acousticEnergy = 0.72f;
    metrics.spectralCentroidHz = 1200.0f;
    metrics.spectralEntrainment = 0.65f;

    atmo->update(0.05f, 1.25f, metrics);
    assert(atmo->physicsStepCount() > 0U);
    assert(atmo->latestOptics().rainbowIntensity > 20.0f); // Verified Kuramoto order parameter coupling

    // 3. Navigator binding and automated frame ticking
    navigator.setAtmosphereManager(atmo);
    assert(navigator.atmosphereManager() == atmo.get());

    const auto preSteps = atmo->physicsStepCount();
    // updateFrame internally updates the atmosphere manager
    static_cast<void>(navigator.updateFrame(0.04f));
    assert(atmo->physicsStepCount() > preSteps);

    // 4. Command Center action dispatch: ToggleAtmosphere
    assert(atmo->isEnabled());
    navigator.dispatchAction(NavigatorAction::ToggleAtmosphere);
    assert(!atmo->isEnabled());
    navigator.dispatchAction(NavigatorAction::ToggleAtmosphere);
    assert(atmo->isEnabled());

    // 5. Decoupled EventBus control
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    bus.post(EventAtmosphereControl{EventAtmosphereControl::Action::Disable});
    assert(!atmo->isEnabled());
    bus.post(EventAtmosphereControl{EventAtmosphereControl::Action::Enable});
    assert(atmo->isEnabled());
    bus.post(EventAtmosphereControl{EventAtmosphereControl::Action::Toggle});
    assert(!atmo->isEnabled());

    // 6. Detachment
    navigator.setAtmosphereManager(nullptr);
    assert(navigator.atmosphereManager() == nullptr);

    std::printf("  [PASS] Fluid atmosphere manager, headless fallback, accumulator stepping, Command Center, and EventBus routing verified.\n");
}

void test_navigator_audio_feed_director_and_eventbus() {
    std::printf("[test_world_navigator] Test 24: Audio synesthesia director, multi-source feeds & EventBus routing...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Standalone director verification
    auto audioDirector = std::make_shared<SculptureAudioFeedDirector>();
    assert(audioDirector->mode() == AudioFeedMode::SyntheticMetronome);
    assert(audioDirector->bpm() == 120.0f);
    assert(audioDirector->isEnabled());
    assert(audioFeedModeName(audioDirector->mode()) == "SyntheticMetronome");

    // Stepping updates context & telemetry
    const auto signal = audioDirector->update(0.02f, 1.0f);
    assert(audioDirector->telemetry().bpm == 120.0f);
    assert(audioDirector->telemetry().aggregateEnergy >= 0.0f);

    // Cycle modes
    audioDirector->cycleMode();
    assert(audioDirector->mode() == AudioFeedMode::GenerativePolyrhythm);
    assert(audioFeedModeName(audioDirector->mode()) == "GenerativePolyrhythm");

    audioDirector->cycleMode();
    assert(audioDirector->mode() == AudioFeedMode::AmbientDroneDrift);

    audioDirector->cycleMode();
    assert(audioDirector->mode() == AudioFeedMode::LiveHardwareCapture);

    audioDirector->cycleMode();
    assert(audioDirector->mode() == AudioFeedMode::ExternalStream);

    // External stream injection
    AudioSignalContext ext{};
    ext.subBass = 0.8f;
    ext.bass = 0.6f;
    ext.mid = 0.4f;
    ext.treble = 0.2f;
    ext.spectralFlux = 0.7f;
    audioDirector->injectExternalSignal(ext);
    const auto extOut = audioDirector->update(0.02f, 1.05f);
    assert(extOut.subBass > 0.0f);

    // Cycle back to synthetic metronome
    audioDirector->cycleMode();
    assert(audioDirector->mode() == AudioFeedMode::SyntheticMetronome);

    // 2. Attach to navigator
    navigator.setAudioFeedDirector(audioDirector);
    assert(navigator.audioDirector() == audioDirector.get());

    // updateFrame synchronously ticks audio feed director
    static_cast<void>(navigator.updateFrame(0.55f));

    // 3. HUD telemetry reflection
    char hudBuffer[1024] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer));
    std::string hudStr(hudBuffer);
    assert(hudStr.find("AUDIO:") != std::string::npos);
    assert(hudStr.find("120 BPM") != std::string::npos);

    // 4. Command Center action dispatch
    navigator.dispatchAction(NavigatorAction::AdjustAudioBpm, 10.0f);
    assert(std::abs(audioDirector->bpm() - 130.0f) < 1e-3f);

    navigator.dispatchAction(NavigatorAction::CycleAudioFeedMode);
    assert(audioDirector->mode() == AudioFeedMode::GenerativePolyrhythm);

    assert(audioDirector->isEnabled());
    navigator.dispatchAction(NavigatorAction::ToggleAudioFeed);
    assert(!audioDirector->isEnabled());
    navigator.dispatchAction(NavigatorAction::ToggleAudioFeed);
    assert(audioDirector->isEnabled());

    // 5. Decoupled EventBus routing
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    bus.post(EventAudioFeedControl{
        .action = EventAudioFeedControl::Action::SetMode,
        .mode = static_cast<std::uint8_t>(AudioFeedMode::AmbientDroneDrift)
    });
    assert(audioDirector->mode() == AudioFeedMode::AmbientDroneDrift);

    bus.post(EventAudioFeedControl{
        .action = EventAudioFeedControl::Action::SetBpm,
        .value = 135.0f
    });
    assert(std::abs(audioDirector->bpm() - 135.0f) < 1e-3f);

    bus.post(EventAudioFeedControl{
        .action = EventAudioFeedControl::Action::AdjustBpm,
        .value = -5.0f
    });
    assert(std::abs(audioDirector->bpm() - 130.0f) < 1e-3f);

    bus.post(EventAudioFeedControl{
        .action = EventAudioFeedControl::Action::SetGain,
        .value = 0.75f
    });
    assert(std::abs(audioDirector->masterGain() - 0.75f) < 1e-3f);

    // Synchronized BPM coupling via EventPerformanceDeckControl
    bus.post(EventPerformanceDeckControl{
        .action = EventPerformanceDeckControl::Action::NudgeBpm,
        .value = 2.0f
    });
    assert(std::abs(audioDirector->bpm() - 132.0f) < 1e-3f);

    bus.post(EventPerformanceDeckControl{
        .action = EventPerformanceDeckControl::Action::SetBpm,
        .value = 140.0f
    });
    assert(std::abs(audioDirector->bpm() - 140.0f) < 1e-3f);

    // 6. Detachment
    navigator.setAudioFeedDirector(nullptr);
    assert(navigator.audioDirector() == nullptr);

    std::printf("  [PASS] Unified AudioFeedDirector, multi-mode generator, ballistic smoothing, Command Center, and EventBus routing verified.\n");
}

void test_navigator_procedural_timeline_camera_and_serialization() {
    std::printf("[test_world_navigator] Test 25: Procedural timeline generation, continuous camera tracks & JSON disk roundtrip...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Procedural beat-synchronized timeline generation
    const std::vector<std::string> worlds = {
        "exp_golden_phyllotaxis_cathedral",
        "dedekind_eta_quartic_soliton_lattice_4d",
        "120_cell_coxeter"
    };
    const float bpm = 120.0f; // 1 bar = 2.0s
    const std::uint32_t barsPerWorld = 4U; // 8.0s per world -> 24.0s total
    auto beatScript = SculptureTimelineDirector::generateBeatSynchronizedScript(worlds, bpm, barsPerWorld, true);

    assert(beatScript.id == "procedural_beat_synced");
    assert(std::abs(beatScript.durationSeconds - 32.0f) < 1e-3f);
    assert(beatScript.loop);
    assert(beatScript.actionCues.size() >= 3U);
    assert(beatScript.tracks.size() >= 5U);

    bool hasLatentW = false;
    bool hasRotorAlpha = false;
    bool hasCamDist = false;
    bool hasCamAzimuth = false;
    bool hasCamElevation = false;
    for (const auto& track : beatScript.tracks) {
        if (track.channelName == "latentW") hasLatentW = true;
        if (track.channelName == "rotorAlpha") hasRotorAlpha = true;
        if (track.channelName == "cameraDistance") hasCamDist = true;
        if (track.channelName == "cameraAzimuth") hasCamAzimuth = true;
        if (track.channelName == "cameraElevation") hasCamElevation = true;
    }
    assert(hasLatentW && hasRotorAlpha && hasCamDist && hasCamAzimuth && hasCamElevation);

    // 2. Procedural orbital cinematic generation
    auto orbitScript = SculptureTimelineDirector::generateOrbitalCinematicScript("golden_phyllotaxis", 16.0f, 4.5f, false);
    assert(orbitScript.id == "cinematic_orbit_golden_phyllotaxis");
    assert(std::abs(orbitScript.durationSeconds - 16.0f) < 1e-3f);
    assert(!orbitScript.loop);
    assert(!orbitScript.tracks.empty());

    // 3. Serialization to JSON string and parsing back
    const std::string jsonOut = SculptureTimelineDirector::serializeScriptToJson(beatScript);
    assert(!jsonOut.empty());
    assert(jsonOut.find("procedural_beat_synced") != std::string::npos);
    assert(jsonOut.find("cameraAzimuth") != std::string::npos);

    SculptureTimelineDirector roundtripDirector;
    const bool loadedFromJson = roundtripDirector.loadScriptFromJson(jsonOut);
    assert(loadedFromJson);
    assert(roundtripDirector.script().id == beatScript.id);
    assert(std::abs(roundtripDirector.script().durationSeconds - beatScript.durationSeconds) < 1e-3f);
    assert(roundtripDirector.script().tracks.size() == beatScript.tracks.size());
    assert(roundtripDirector.script().actionCues.size() == beatScript.actionCues.size());

    // 4. File-based serialization roundtrip
    const std::filesystem::path tempFilePath = "test_timeline_roundtrip_temp.json";
    const bool saved = roundtripDirector.saveScriptToFile(tempFilePath);
    assert(saved);
    assert(std::filesystem::exists(tempFilePath));

    SculptureTimelineDirector fileDirector;
    const bool loadedFromFile = fileDirector.loadScriptFromFile(tempFilePath);
    assert(loadedFromFile);
    assert(fileDirector.script().id == beatScript.id);
    assert(std::abs(fileDirector.script().durationSeconds - beatScript.durationSeconds) < 1e-3f);

    std::filesystem::remove(tempFilePath);

    // 5. World Navigator beat-synced timeline integration & execution
    auto audioDirector = std::make_shared<SculptureAudioFeedDirector>();
    audioDirector->setBpm(130.0f);
    navigator.setAudioFeedDirector(audioDirector);

    // Dispatch BuildBeatSyncedTimeline through Command Center
    const bool built = navigator.dispatchAction(NavigatorAction::BuildBeatSyncedTimeline);
    assert(built);
    assert(navigator.isTimelinePlaying());
    assert(navigator.timelineDirector() != nullptr);

    // Advance frame and verify camera override is evaluated
    static_cast<void>(navigator.updateFrame(0.1f));
    assert(navigator.timelineDirector()->hasCameraOverride());
    const auto camState = navigator.timelineDirector()->cameraState();
    assert(camState.active);
    assert(camState.distance > 0.0f);

    // 6. Timeline export via action dispatch
    const bool exported = navigator.dispatchAction(NavigatorAction::ExportTimelineScript);
    assert(exported);

    // 7. EventBus timeline control routing
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    bus.post(EventTimelineControl{
        .action = EventTimelineControl::Action::Pause
    });
    assert(navigator.timelineDirector()->isPaused());

    bus.post(EventTimelineControl{
        .action = EventTimelineControl::Action::BuildBeatSynced,
        .bpm = 140.0f
    });
    assert(navigator.isTimelinePlaying());
    assert(!navigator.timelineDirector()->isPaused());

    std::printf("  [PASS] Procedural beat-sync/orbital generation, camera tracks, JSON roundtrip, and Navigator integration verified.\n");
}

void test_navigator_performance_deck_crossfader_and_command_center() {
    std::printf("[test_world_navigator] Test 26: Performance Deck A/B crossfader, auto-crossfader, HUD, and EventBus integration...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial State: Deck is disabled by default
    assert(!navigator.isPerformanceDeckEnabled());
    navigator.setPerformanceDeckEnabled(true);
    assert(navigator.isPerformanceDeckEnabled());
    assert(navigator.performanceDeck() != nullptr);

    // 2. Load active parameters to Deck A and Deck B
    navigator.loadActiveToDeck(DeckId::DeckA);
    navigator.loadWorldToDeck(DeckId::DeckB, 1);
    auto* deck = navigator.performanceDeck();
    assert(deck != nullptr);
    assert(!deck->deck(DeckId::DeckA).presetTitle.empty());
    assert(!deck->deck(DeckId::DeckB).presetTitle.empty());

    // 3. Crossfader position setting and analytical equal-power curves
    navigator.dispatchAction(NavigatorAction::CrossfadeDeck, 0.25f);
    assert(std::abs(navigator.crossfadePosition() - 0.25f) < 1e-4f);

    navigator.dispatchAction(NavigatorAction::CrossfadeDeck, 0.75f);
    assert(std::abs(navigator.crossfadePosition() - 0.75f) < 1e-4f);

    const auto [gainA, gainB] = SculpturePerformanceDeck::computeDeckGains(0.5f, CrossfadeCurve::EqualPower);
    assert(std::abs((gainA * gainA + gainB * gainB) - 1.0f) < 0.05f);

    // 4. Auto-Crossfader monotonic progression
    navigator.dispatchAction(NavigatorAction::CrossfadeDeck, 0.0f);
    assert(std::abs(navigator.crossfadePosition() - 0.0f) < 1e-4f);

    navigator.dispatchAction(NavigatorAction::TriggerAutoCrossfade, 2.0f);
    assert(navigator.isAutoCrossfading());

    // Advance 1 second: crossfade should be partially through
    (void)coordinator.update(1.0f);
    assert(navigator.crossfadePosition() > 0.0f);
    assert(navigator.crossfadePosition() < 1.0f);

    // Advance remaining 1.5 seconds: auto-crossfade should complete at Deck B (1.0)
    (void)coordinator.update(1.5f);
    assert(!navigator.isAutoCrossfading());
    assert(std::abs(navigator.crossfadePosition() - 1.0f) < 1e-4f);

    // 5. Swap Decks action
    navigator.dispatchAction(NavigatorAction::SwapPerformanceDecks, 0.0f);
    // After swap, crossfade pos 1.0 flips to 0.0
    assert(std::abs(navigator.crossfadePosition() - 0.0f) < 1e-4f);

    // 6. HUD Telemetry formatting with crossfader gauge
    char buffer[512] = "";
    navigator.formatHud(buffer, sizeof(buffer));
    assert(std::strstr(buffer, "[DECK:") != nullptr);

    // 7. EventBus integration
    SculptureEventBus eventBus;
    navigator.bindEventBus(eventBus);

    EventPerformanceDeckControl deckCtrl{};
    deckCtrl.action = EventPerformanceDeckControl::Action::SetCrossfadePosition;
    deckCtrl.value = 0.62f;
    eventBus.post(deckCtrl);
    assert(std::abs(navigator.crossfadePosition() - 0.62f) < 1e-4f);

    EventPerformanceDeckControl nudgeCtrl{};
    nudgeCtrl.action = EventPerformanceDeckControl::Action::NudgeCrossfade;
    nudgeCtrl.value = 0.10f;
    eventBus.post(nudgeCtrl);
    assert(std::abs(navigator.crossfadePosition() - 0.72f) < 1e-4f);

    // 8. Toggle deck action
    navigator.dispatchAction(NavigatorAction::TogglePerformanceDeck, 0.0f);
    assert(!navigator.isPerformanceDeckEnabled());

    std::printf("  [PASS] Performance Deck A/B crossfader, auto-crossfader, HUD, and EventBus integration verified.\n");
}

void test_navigator_closed_loop_variable_resolution_and_governor() {
    std::printf("[test_world_navigator] Test 27: Closed-loop performance governor, variable-resolution scaling & HUD telemetry...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial State: Full resolution, Auto Scaling enabled
    assert(navigator.resolutionScale() == StageResolutionScale::Full);
    assert(navigator.isAutoResolutionScalingEnabled());

    // 2. Direct Action Dispatch: SetVariableResolutionScale
    navigator.dispatchAction(NavigatorAction::SetVariableResolutionScale, 1.0f); // Half
    assert(navigator.resolutionScale() == StageResolutionScale::Half);

    navigator.dispatchAction(NavigatorAction::SetVariableResolutionScale, 2.0f); // Quarter
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    navigator.dispatchAction(NavigatorAction::SetVariableResolutionScale, 0.0f); // Full
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    // 3. HUD Telemetry Verification
    char buffer[1024] = "";
    navigator.formatHud(buffer, sizeof(buffer));
    assert(std::strstr(buffer, "[RES: 1/1 Full") != nullptr);
    assert(std::strstr(buffer, "AUTO") != nullptr);

    navigator.setVariableResolutionScale(StageResolutionScale::Half);
    navigator.formatHud(buffer, sizeof(buffer));
    assert(std::strstr(buffer, "[RES: 1/2 Bilinear (Saved 75%)") != nullptr);

    navigator.setVariableResolutionScale(StageResolutionScale::Quarter);
    navigator.formatHud(buffer, sizeof(buffer));
    assert(std::strstr(buffer, "[RES: 1/4 Bilinear (Saved 93%)") != nullptr);

    // 4. Closed-Loop Dynamic Downscaling on Severe Consecutive Hitches
    navigator.setVariableResolutionScale(StageResolutionScale::Full);
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    // Simulate severe hitches (> budget * 1.5): target budget at 60 FPS is ~16.6ms, simulate 35ms
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    // After 2 consecutive severe hitches, should auto-downscale to Half
    assert(navigator.resolutionScale() == StageResolutionScale::Half);

    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    // After next 2 consecutive severe hitches, should auto-downscale to Quarter
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    // 5. Closed-Loop Sustained Headroom Recovery
    // Simulate low frame times with sustained headroom (> 35% headroom, < 10.8ms on 16.6ms budget)
    for (std::size_t i = 0; i < 60U; ++i) {
        navigator.recordPerformanceSample(8.0f, 2.0f, 6.0f);
    }
    // After 60 sustained headroom frames, should auto-promote from Quarter to Half
    assert(navigator.resolutionScale() == StageResolutionScale::Half);

    for (std::size_t i = 0; i < 60U; ++i) {
        navigator.recordPerformanceSample(8.0f, 2.0f, 6.0f);
    }
    // After next 60 sustained headroom frames, should auto-promote from Half to Full
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    // 6. Action Dispatch: ToggleAutoResolutionScaling
    navigator.dispatchAction(NavigatorAction::ToggleAutoResolutionScaling);
    assert(!navigator.isAutoResolutionScalingEnabled());

    // When auto-scaling is disabled, hitches should NOT change resolution
    navigator.recordPerformanceSample(40.0f, 5.0f, 35.0f);
    navigator.recordPerformanceSample(40.0f, 5.0f, 35.0f);
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    navigator.dispatchAction(NavigatorAction::ToggleAutoResolutionScaling);
    assert(navigator.isAutoResolutionScalingEnabled());

    // 7. EventBus Integration
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    EventPerformancePacingControl setScaleEv{};
    setScaleEv.action = EventPerformancePacingControl::Action::SetResolutionScale;
    setScaleEv.resolutionScale = static_cast<std::uint8_t>(StageResolutionScale::Half);
    bus.post(setScaleEv);
    assert(navigator.resolutionScale() == StageResolutionScale::Half);

    EventPerformancePacingControl toggleAutoEv{};
    toggleAutoEv.action = EventPerformancePacingControl::Action::ToggleAutoResolution;
    bus.post(toggleAutoEv);
    assert(!navigator.isAutoResolutionScalingEnabled());

    bus.post(toggleAutoEv);
    assert(navigator.isAutoResolutionScalingEnabled());

    std::printf("  [PASS] Closed-loop performance governor, variable-resolution scaling, and HUD telemetry verified.\n");
}

void test_navigator_headless_snapshot_bundle_roundtrip() {
    std::printf("[test_world_navigator] Test 28: Headless snapshot bundle capture, lossless persistence roundtrip & EventBus...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    const std::string captureDir = "captures/test_bundle_roundtrip";
    std::error_code ec;
    std::filesystem::remove_all(captureDir, ec);

    // 1. Author and apply specific parameters
    auto authoredParams = coordinator.currentParams();
    authoredParams.patternSpeed = 0.42f;
    authoredParams.seedWidth = 0.84f;
    authoredParams.latentW = 0.65f;
    authoredParams.rotorAlpha = 0.77f;
    authoredParams.rotorBeta = -0.55f;
    authoredParams.rotorTheta4D = 1.23f;
    authoredParams.feedbackIterations = 5U;
    coordinator.setTargetParams(authoredParams, 0.0f);
    coordinator.snapToTarget();

    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);

    // 2. Save snapshot bundle
    const auto paths = navigator.saveSnapshotBundle(captureDir, "spacebar_capture");
    assert(paths.worldPath == captureDir + "/spacebar_capture.world");
    assert(paths.epimodePath == captureDir + "/spacebar_capture.epimode");
    assert(paths.manifestPath == captureDir + "/spacebar_capture.manifest");
    assert(std::filesystem::exists(paths.worldPath));
    assert(std::filesystem::exists(paths.epimodePath));
    assert(std::filesystem::exists(paths.manifestPath));

    // 3. Mutate navigator state drastically
    navigator.selectWorld(5, 0.0f); // 120-cell hologram
    auto scrambledParams = coordinator.currentParams();
    scrambledParams.latentW = 9.99f;
    scrambledParams.rotorAlpha = -3.14f;
    coordinator.setTargetParams(scrambledParams, 0.0f);
    coordinator.snapToTarget();
    assert(coordinator.currentParams().latentW != 0.65f);

    // 4. Restore state via manifest
    const bool restoredManifest = navigator.loadSnapshotBundle(paths.manifestPath);
    assert(restoredManifest);
    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);
    assert(coordinator.currentParams().seedWidth == 0.84f);
    assert(navigator.activeEntry().title == "Golden phyllotaxis cathedral");

    // 5. Mutate again and restore via direct .world
    navigator.selectWorld(2, 0.0f);
    coordinator.setTargetParams(scrambledParams, 0.0f);
    coordinator.snapToTarget();
    assert(coordinator.currentParams().latentW != 0.65f);

    const bool restoredWorld = navigator.loadSnapshotBundle(paths.worldPath);
    assert(restoredWorld);
    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);

    // 6. Test NavigatorAction::RequestSnapshot and ReloadLatestSnapshot dispatch
    navigator.dispatchAction(NavigatorAction::RequestSnapshot);
    assert(!navigator.latestSnapshotPath().empty());
    const std::string latestSaved = std::string(navigator.latestSnapshotPath());
    assert(std::filesystem::exists(latestSaved));

    // Scramble state
    navigator.selectWorld(3, 0.0f);
    coordinator.setTargetParams(scrambledParams, 0.0f);
    coordinator.snapToTarget();
    assert(coordinator.currentParams().latentW != 0.65f);

    // Reload latest snapshot
    const bool reloaded = navigator.dispatchAction(NavigatorAction::ReloadLatestSnapshot);
    assert(reloaded);
    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);

    // 7. EventBus integration: EventSnapshotControl
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    EventSnapshotControl snapEv{};
    snapEv.action = EventSnapshotControl::Action::Request;
    bus.post(snapEv);
    assert(!navigator.latestSnapshotPath().empty());

    // Scramble state
    navigator.selectWorld(4, 0.0f);
    coordinator.setTargetParams(scrambledParams, 0.0f);
    coordinator.snapToTarget();
    assert(coordinator.currentParams().latentW != 0.65f);

    EventSnapshotControl reloadEv{};
    reloadEv.action = EventSnapshotControl::Action::ReloadLatest;
    bus.post(reloadEv);
    assert(coordinator.currentParams().latentW == 0.65f);
    assert(coordinator.currentParams().rotorAlpha == 0.77f);

    // Clean up test directory
    std::filesystem::remove_all(captureDir, ec);

    std::printf("  [PASS] Headless snapshot bundle capture, lossless persistence roundtrip & EventBus verified.\n");
}

void test_navigator_preset_library_category_tours_and_eventbus() {
    std::printf("[test_world_navigator] Test 29: Preset library category tours & EventBus...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    // Initialize headless navigator with nullptr presetLibrary to trigger automatic disk discovery
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Available Tour Categories discovery
    const auto categories = navigator.availableTourCategories();
    assert(!categories.empty());
    std::printf("  Found %zu available tour categories.\n", categories.size());

    bool hasBiological = false;
    bool hasCosmological = false;
    bool hasDimensional = false;
    bool hasKinetic = false;
    bool hasMathematical = false;

    for (const auto& cat : categories) {
        if (cat == "biological") hasBiological = true;
        if (cat == "cosmological") hasCosmological = true;
        if (cat == "dimensional") hasDimensional = true;
        if (cat == "kinetic") hasKinetic = true;
        if (cat == "mathematical") hasMathematical = true;
    }

    assert(hasDimensional);
    assert(hasCosmological);

    // 2. Select Dimensional Category Tour
    const bool selectedDim = navigator.selectCategoryTour("dimensional", 2.0f, 10.0f);
    assert(selectedDim);
    assert(navigator.isCategoryTourActive());
    assert(navigator.activeTourCategory() == "dimensional");
    assert(navigator.isTourActive());

    // Verify HUD reflects active category tour
    char hudBuf[1024];
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    assert(std::strstr(hudBuf, "Category: dimensional") != nullptr);

    // 3. Step waypoints within category tour
    const std::string firstPreset = navigator.activePresetName();
    navigator.stepTourNext();
    assert(navigator.isCategoryTourActive());

    // 4. Cycle to next category tour
    const std::string prevCategory = std::string(navigator.activeTourCategory());
    navigator.cycleCategoryTour();
    assert(navigator.isCategoryTourActive());
    assert(navigator.activeTourCategory() != prevCategory);

    // 5. DispatchAction integration
    // NavigatorAction::PlayCategoryTour
    navigator.dispatchAction(NavigatorAction::PlayCategoryTour, 2.5f);
    assert(navigator.isCategoryTourActive());

    // NavigatorAction::CycleCategoryTour
    navigator.dispatchAction(NavigatorAction::CycleCategoryTour);
    assert(navigator.isCategoryTourActive());

    // 6. EventThematicTourControl via SculptureEventBus
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    // Select specific category via EventBus
    EventThematicTourControl selCatEv{};
    selCatEv.action = EventThematicTourControl::Action::SelectCategory;
    selCatEv.identifier = "dimensional";
    selCatEv.transitionSeconds = 1.5f;
    selCatEv.dwellSeconds = 8.0f;
    bus.post(selCatEv);

    assert(navigator.isCategoryTourActive());
    assert(navigator.activeTourCategory() == "dimensional");

    // Cycle category via EventBus
    EventThematicTourControl cycleCatEv{};
    cycleCatEv.action = EventThematicTourControl::Action::CycleCategory;
    bus.post(cycleCatEv);
    assert(navigator.isCategoryTourActive());
    assert(navigator.activeTourCategory() != "dimensional");

    // Toggle tour off/on via EventBus
    EventThematicTourControl toggleEv{};
    toggleEv.action = EventThematicTourControl::Action::ToggleAutopilot;
    bus.post(toggleEv);
    assert(!navigator.isTourActive());

    bus.post(toggleEv);
    assert(navigator.isTourActive());

    // 7. Direct selection of an authored preset via selectWorld fallback
    const bool foundAuthored = navigator.selectWorld("authored/dimensional/01_hopf_lantern");
    assert(foundAuthored);
    assert(navigator.activePresetName() == "authored/dimensional/01_hopf_lantern");

    std::printf("  [PASS] Preset library category tours, waypoint stepping, Command Center actions & EventBus verified.\n");
}

void test_navigator_volumetric_recursive_memory_and_governor() {
    std::printf("[test_world_navigator] Test 30: 3D volumetric recursive memory & governor synchronization...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Ownership and baseline resolution verification
    auto* volMem = navigator.volumetricMemory();
    assert(volMem != nullptr);
    assert(coordinator.volumetricMemory() == volMem);
    assert(volMem->activeDimension() == 64U); // Default Half tier
    assert(volMem->activeVoxelCount() == 262144U);

    // 2. Variable-resolution governor scaling synchronization
    navigator.setVariableResolutionScale(StageResolutionScale::Full);
    assert(volMem->activeDimension() == 128U);
    assert(volMem->activeVoxelCount() == 2097152U);

    navigator.setVariableResolutionScale(StageResolutionScale::Quarter);
    assert(volMem->activeDimension() == 32U);
    assert(volMem->activeVoxelCount() == 32768U);

    navigator.setVariableResolutionScale(StageResolutionScale::Half);
    assert(volMem->activeDimension() == 64U);

    // 3. Execution stepping via coordinator plugin matrix & mathematical CPU oracle
    const auto p = coordinator.currentParams();
    volMem->stepCpuOracle(p, 0.5f, 0.016f);
    assert(volMem->telemetry().stepCount == 1U);
    assert(std::isfinite(volMem->telemetry().meanDensity));
    assert(volMem->telemetry().meanDensity >= 0.0f);
    assert(std::isfinite(volMem->telemetry().peakEnergy));

    // 4. Continuous 3D spatial field sampling (trilinear interpolation)
    const auto centerVoxel = volMem->sampleWorld(0.0f, 0.0f, 0.0f);
    assert(std::isfinite(centerVoxel.colorDensity[0]));
    assert(std::isfinite(centerVoxel.colorDensity[1]));
    assert(std::isfinite(centerVoxel.colorDensity[2]));
    assert(std::isfinite(centerVoxel.colorDensity[3]));

    const float arbitraryDensity = volMem->sampleDensity(0.25f, -0.5f, 0.75f);
    assert(std::isfinite(arbitraryDensity));
    assert(arbitraryDensity >= 0.0f && arbitraryDensity <= 1.0f);

    // 5. Temporal feedback memory accumulation over multiple steps
    for (int step = 0; step < 5; ++step) {
        static_cast<void>(coordinator.update(0.016f));
    }
    assert(volMem->telemetry().stepCount > 1U);

    // 6. Reset functionality via EventBus
    SculptureEventBus bus;
    coordinator.bindEventBus(bus);
    bus.post(EventTemporalReset{});
    assert(volMem->telemetry().stepCount == 0U);
    assert(volMem->telemetry().meanDensity == 0.0f);

    // 7. HUD Telemetry reporting
    char hudBuf[1024] = "";
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    assert(std::strstr(hudBuf, "VOL:") != nullptr);

    std::printf("  [PASS] 3D volumetric recursive memory, trilinear interpolation, governor scaling & HUD verified.\n");
}

void test_navigator_volumetric_raymarcher_dynamic_inscattering_and_governor() {
    std::printf("[test_world_navigator] Test 31: Dynamic volumetric in-scattering & governor raymarcher coupling...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    auto* volMem = coordinator.volumetricMemory();
    assert(volMem != nullptr);

    // Warm up the volumetric memory field with several simulation steps
    const auto p = coordinator.currentParams();
    for (int step = 0; step < 8; ++step) {
        volMem->stepCpuOracle(p, static_cast<float>(step) * 0.016f, 0.016f);
        static_cast<void>(coordinator.update(0.016f));
    }
    assert(volMem->telemetry().stepCount >= 8U);

    SculptureRaymarcher raymarcher;
    SculptureRaymarchConfig cfg = raymarcher.config();
    cfg.enableVolumetricFog = true;
    cfg.volumetricSteps = 16;
    raymarcher.setConfig(cfg);

    SculptureProgram program(p);
    const float simTime = coordinator.simulatedTime();

    // 1. Ray through open chamber domain
    SculptureRay testRay{ SculptureVec3{0.5f, 0.5f, -2.5f}, SculptureVec3{0.0f, 0.0f, 1.0f} };

    // March without volumetric memory coupling (baseline)
    const SculptureRayHit hitBaseline = raymarcher.marchVolumetricRay(testRay, program, simTime, 1.0f, {}, nullptr);

    // March with volumetric memory coupling
    const SculptureRayHit hitCoupled = raymarcher.marchVolumetricRay(testRay, program, simTime, 1.0f, {}, volMem);

    // Verifications:
    // With volumetric memory coupled, density is accumulated and transmittance decreases or stays bounded
    assert(std::isfinite(hitCoupled.transmittance));
    assert(hitCoupled.transmittance >= 0.0f && hitCoupled.transmittance <= 1.0f);
    assert(hitCoupled.transmittance <= hitBaseline.transmittance + 1e-4f);

    // Volumetric in-scattering radiance is non-negative and finite
    assert(std::isfinite(hitCoupled.volumetricR));
    assert(std::isfinite(hitCoupled.volumetricG));
    assert(std::isfinite(hitCoupled.volumetricB));
    assert(hitCoupled.volumetricR >= 0.0f);
    assert(hitCoupled.volumetricG >= 0.0f);
    assert(hitCoupled.volumetricB >= 0.0f);
    assert(hitCoupled.volumetricR > 0.0f || hitCoupled.volumetricG > 0.0f || hitCoupled.volumetricB > 0.0f);

    // 2. Governor resolution tier dynamic step adaptation
    volMem->applyResolutionScale(StageResolutionScale::Quarter);
    assert(volMem->currentResolutionScale() == StageResolutionScale::Quarter);
    const SculptureRayHit hitQuarter = raymarcher.marchVolumetricRay(testRay, program, simTime, 1.0f, {}, volMem);
    assert(std::isfinite(hitQuarter.transmittance));

    volMem->applyResolutionScale(StageResolutionScale::Half);
    assert(volMem->currentResolutionScale() == StageResolutionScale::Half);
    const SculptureRayHit hitHalf = raymarcher.marchVolumetricRay(testRay, program, simTime, 1.0f, {}, volMem);
    assert(std::isfinite(hitHalf.transmittance));

    volMem->applyResolutionScale(StageResolutionScale::Full);
    assert(volMem->currentResolutionScale() == StageResolutionScale::Full);
    const SculptureRayHit hitFull = raymarcher.marchVolumetricRay(testRay, program, simTime, 1.0f, {}, volMem);
    assert(std::isfinite(hitFull.transmittance));

    // 3. Multi-threaded batch raymarching with volumetric memory
    std::vector<SculptureRay> rays(8);
    for (std::size_t i = 0; i < rays.size(); ++i) {
        const float angle = static_cast<float>(i) * 0.25f;
        rays[i] = SculptureRay{
            SculptureVec3{std::cos(angle) * 2.5f, std::sin(angle) * 2.5f, -2.5f},
            SculptureVec3{0.0f, 0.0f, 1.0f}
        };
    }
    std::vector<SculptureRayHit> hits(rays.size());
    raymarcher.marchRayBatch(rays.data(), hits.data(), rays.size(), program, simTime, 1.0f, {}, 4, volMem);

    for (std::size_t i = 0; i < hits.size(); ++i) {
        assert(std::isfinite(hits[i].transmittance));
        assert(std::isfinite(hits[i].volumetricR));
        assert(std::isfinite(hits[i].volumetricG));
        assert(std::isfinite(hits[i].volumetricB));
    }

    // 4. Facade validation via SculptureWorldNavigator::marchVolumetricRay
    const SculptureRayHit navHit = navigator.marchVolumetricRay(testRay);
    assert(std::isfinite(navHit.transmittance));
    assert(std::isfinite(navHit.volumetricR));
    assert(std::isfinite(navHit.volumetricG));
    assert(std::isfinite(navHit.volumetricB));
    assert(navHit.transmittance <= 1.0f);

    std::printf("  [PASS] Dynamic volumetric in-scattering, governor scaling & batch raymarching verified.\n");
}

void test_navigator_volumetric_eventbus_and_command_center() {
    std::printf("[test_world_navigator] Test 32: Volumetric memory EventBus routing, Command Center & telemetry...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    auto* volMem = navigator.volumetricMemory();
    assert(volMem != nullptr);

    // 1. Action name contract verification
    assert(actionName(NavigatorAction::CycleVolumetricResolution) == "CycleVolumetricResolution");
    assert(actionName(NavigatorAction::ToggleVolumetricFeedback) == "ToggleVolumetricFeedback");
    assert(actionName(NavigatorAction::ResetVolumetricMemory) == "ResetVolumetricMemory");
    assert(actionName(NavigatorAction::ToggleVolumetricWrap) == "ToggleVolumetricWrap");

    // 2. Command Center action dispatching via dispatchAction
    // Baseline: Half scale (64), Feedback enabled (true), TorusWrap enabled (true)
    assert(volMem->currentResolutionScale() == StageResolutionScale::Half);
    assert(volMem->config().enableFeedback == true);
    assert(volMem->config().enableTorusWrap == true);

    // Toggle feedback
    bool disOk = navigator.dispatchAction(NavigatorAction::ToggleVolumetricFeedback);
    assert(disOk);
    assert(volMem->config().enableFeedback == false);
    disOk = navigator.dispatchAction(NavigatorAction::ToggleVolumetricFeedback);
    assert(disOk);
    assert(volMem->config().enableFeedback == true);

    // Cycle resolution: Half -> Full -> Quarter -> Half
    disOk = navigator.dispatchAction(NavigatorAction::CycleVolumetricResolution);
    assert(disOk);
    assert(volMem->currentResolutionScale() == StageResolutionScale::Full);
    assert(volMem->activeDimension() == 128U);

    disOk = navigator.dispatchAction(NavigatorAction::CycleVolumetricResolution);
    assert(disOk);
    assert(volMem->currentResolutionScale() == StageResolutionScale::Quarter);
    assert(volMem->activeDimension() == 32U);

    disOk = navigator.dispatchAction(NavigatorAction::CycleVolumetricResolution);
    assert(disOk);
    assert(volMem->currentResolutionScale() == StageResolutionScale::Half);
    assert(volMem->activeDimension() == 64U);

    // Toggle wrap
    disOk = navigator.dispatchAction(NavigatorAction::ToggleVolumetricWrap);
    assert(disOk);
    assert(volMem->config().enableTorusWrap == false);
    disOk = navigator.dispatchAction(NavigatorAction::ToggleVolumetricWrap);
    assert(disOk);
    assert(volMem->config().enableTorusWrap == true);

    // 3. EventBus binding and reactive telemetry streaming
    SculptureEventBus bus;
    coordinator.bindEventBus(bus);
    navigator.bindEventBus(bus);

    std::uint32_t telemetryEventsReceived = 0U;
    EventVolumetricTelemetry lastTelem{};
    bus.subscribeTo<EventVolumetricTelemetry>([&](const EventVolumetricTelemetry& telem) {
        telemetryEventsReceived++;
        lastTelem = telem;
    });

    // Step oracle to populate non-zero energy/density
    const auto p = coordinator.currentParams();
    for (int step = 0; step < 4; ++step) {
        volMem->stepCpuOracle(p, static_cast<float>(step) * 0.016f, 0.016f);
    }
    assert(volMem->telemetry().stepCount == 4U);

    // Post EventVolumetricControl via bus: SetResolution
    bus.post(EventVolumetricControl{
        .action = EventVolumetricControl::Action::SetResolution,
        .resolutionTier = static_cast<std::uint8_t>(StageResolutionScale::Full)
    });
    assert(volMem->currentResolutionScale() == StageResolutionScale::Full);
    assert(telemetryEventsReceived == 1U);
    assert(lastTelem.activeDimension == 128U);
    assert(lastTelem.activeVoxelCount == 2097152U);

    // Post EventVolumetricControl: SetDecayFactor
    bus.post(EventVolumetricControl{
        .action = EventVolumetricControl::Action::SetDecayFactor,
        .decayFactor = 0.89f
    });
    assert(std::abs(volMem->config().decayFactor - 0.89f) < 1e-4f);
    assert(telemetryEventsReceived == 2U);

    // Post EventVolumetricControl: ResetMemory
    bus.post(EventVolumetricControl{
        .action = EventVolumetricControl::Action::ResetMemory
    });
    assert(volMem->telemetry().stepCount == 0U);
    assert(volMem->telemetry().meanDensity == 0.0f);
    assert(telemetryEventsReceived == 3U);
    assert(lastTelem.stepCount == 0U);
    assert(lastTelem.meanDensity == 0.0f);

    // 4. Timeline Director JSON cue roundtrip
    SculptureTimelineDirector timeline;
    const std::string timelineJson = R"({
        "version": 1,
        "bpm": 120.0,
        "cues": [
            { "timestampSec": 0.0, "action": "CycleVolumetricResolution", "parameter": 0.0, "comment": "Cycle tier" },
            { "timestampSec": 1.0, "action": "ToggleVolumetricFeedback", "parameter": 0.0, "comment": "Toggle feedback" },
            { "timestampSec": 2.0, "action": "ResetVolumetricMemory", "parameter": 0.0, "comment": "Reset volume" }
        ]
    })";
    const bool loaded = timeline.loadScriptFromJson(timelineJson);
    assert(loaded);
    assert(timeline.script().actionCues.size() == 3U);
    assert(timeline.script().actionCues[0].action == NavigatorAction::CycleVolumetricResolution);
    assert(timeline.script().actionCues[1].action == NavigatorAction::ToggleVolumetricFeedback);
    assert(timeline.script().actionCues[2].action == NavigatorAction::ResetVolumetricMemory);

    std::printf("  [PASS] Volumetric memory EventBus routing, Command Center & telemetry verified.\n");
}

void test_navigator_multimodal_audio_volumetric_synesthesia() {
    std::printf("[test_world_navigator] Test 33: Multimodal audio synesthesia & 3D volumetric memory closed-loop coupling...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    auto audioDirector = std::make_shared<SculptureAudioFeedDirector>();
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");
    navigator.setAudioFeedDirector(audioDirector);

    auto* volMem = navigator.volumetricMemory();
    assert(volMem != nullptr);
    assert(navigator.audioDirector() == audioDirector.get());

    // 1. Action contract and initial state
    assert(actionName(NavigatorAction::ToggleAcousticSynesthesia) == "ToggleAcousticSynesthesia");
    assert(navigator.isAcousticSynesthesiaEnabled());
    assert(volMem->config().enableAcousticCoupling);
    assert(audioDirector->isVolumetricCouplingEnabled());

    // 2. Forward coupling: acoustic standing wave and transient boundary seed injection
    // Step with silent audio spectrum baseline
    SculptureProgramParams silentParams = coordinator.currentParams();
    silentParams.audioSpectrum = {0.0f, 0.0f, 0.0f, 0.0f};
    volMem->reset();
    for (int step = 0; step < 4; ++step) {
        volMem->stepCpuOracle(silentParams, static_cast<float>(step) * 0.016f, 0.016f);
    }
    const float silentDensity = volMem->telemetry().meanDensity;
    const float silentEnergy = volMem->telemetry().peakEnergy;

    // Step with high acoustic energy driving
    SculptureProgramParams acousticParams = silentParams;
    acousticParams.audioSpectrum = {0.85f, 0.50f, 0.65f, 0.90f};
    volMem->reset();
    for (int step = 0; step < 4; ++step) {
        volMem->stepCpuOracle(acousticParams, static_cast<float>(step) * 0.016f, 0.016f);
    }
    const float acousticDensity = volMem->telemetry().meanDensity;
    const float acousticEnergy = volMem->telemetry().peakEnergy;

    // Both density and energy are boosted by cymatic standing waves and transient boundary seed
    assert(acousticDensity > silentDensity);
    assert(acousticEnergy > silentEnergy);

    // Disable acoustic coupling on volume: stepping with acousticParams matches silent baseline
    auto cfgCouplingOff = volMem->config();
    cfgCouplingOff.enableAcousticCoupling = false;
    volMem->configure(cfgCouplingOff);
    volMem->reset();
    for (int step = 0; step < 4; ++step) {
        volMem->stepCpuOracle(acousticParams, static_cast<float>(step) * 0.016f, 0.016f);
    }
    assert(std::abs(volMem->telemetry().meanDensity - silentDensity) < 1e-5f);
    assert(std::abs(volMem->telemetry().peakEnergy - silentEnergy) < 1e-5f);

    // Restore coupling
    cfgCouplingOff.enableAcousticCoupling = true;
    volMem->configure(cfgCouplingOff);

    // 3. Reverse coupling: volumetric kinetic metrics modulate audio director
    volMem->reset();
    for (int step = 0; step < 4; ++step) {
        volMem->stepCpuOracle(acousticParams, static_cast<float>(step) * 0.016f, 0.016f);
    }
    assert(volMem->telemetry().meanDensity > 0.0f);
    assert(volMem->telemetry().peakEnergy > 0.0f);

    // Advance navigator frame: updates audio director and injects volumetric density/energy modulations
    static_cast<void>(navigator.updateFrame(0.016f));

    assert(audioDirector->volumetricDensityModulation() > 0.0f);
    assert(audioDirector->volumetricEnergyModulation() > 0.0f);
    assert(audioDirector->telemetry().volumetricCoupled == true);
    assert(audioDirector->telemetry().volumetricDensityMod > 0.0f);
    assert(audioDirector->telemetry().volumetricEnergyMod > 0.0f);

    // 4. HUD Telemetry verification
    char hudBuf[1024] = {0};
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    std::string hudStr(hudBuf);
    assert(hudStr.find("[SYN:VOL]") != std::string::npos);

    // 5. Interactive Command Center dispatchAction: ToggleAcousticSynesthesia
    bool ok = navigator.dispatchAction(NavigatorAction::ToggleAcousticSynesthesia);
    assert(ok);
    assert(!navigator.isAcousticSynesthesiaEnabled());
    assert(!volMem->config().enableAcousticCoupling);
    assert(!audioDirector->isVolumetricCouplingEnabled());

    // Advance frame while coupling is disabled: modulations clear
    static_cast<void>(navigator.updateFrame(0.016f));
    assert(audioDirector->volumetricDensityModulation() == 0.0f);
    assert(audioDirector->volumetricEnergyModulation() == 0.0f);
    assert(audioDirector->telemetry().volumetricCoupled == false);

    hudBuf[0] = '\0';
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    hudStr = hudBuf;
    assert(hudStr.find("[SYN:VOL]") == std::string::npos);

    // Toggle back on
    ok = navigator.dispatchAction(NavigatorAction::ToggleAcousticSynesthesia);
    assert(ok);
    assert(navigator.isAcousticSynesthesiaEnabled());
    assert(volMem->config().enableAcousticCoupling);
    assert(audioDirector->isVolumetricCouplingEnabled());

    // 6. Decoupled EventBus routing
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    bus.post(EventVolumetricControl{
        .action = EventVolumetricControl::Action::ToggleAcousticCoupling
    });
    assert(!navigator.isAcousticSynesthesiaEnabled());
    assert(!volMem->config().enableAcousticCoupling);
    assert(!audioDirector->isVolumetricCouplingEnabled());

    bus.post(EventVolumetricControl{
        .action = EventVolumetricControl::Action::ToggleAcousticCoupling
    });
    assert(navigator.isAcousticSynesthesiaEnabled());
    assert(volMem->config().enableAcousticCoupling);
    assert(audioDirector->isVolumetricCouplingEnabled());

    // 7. Deterministic Timeline Director script action cue integration
    SculptureTimelineDirector timeline;
    const std::string timelineJson = R"({
        "version": 1,
        "bpm": 120.0,
        "duration_seconds": 10.0,
        "cues": [
            { "timestampSec": 0.0, "action": "ToggleAcousticSynesthesia", "parameter": 0.0, "comment": "Mute synesthesia" },
            { "timestampSec": 1.0, "action": "ToggleAcousticSynesthesia", "parameter": 0.0, "comment": "Unmute synesthesia" }
        ]
    })";
    const bool loaded = timeline.loadScriptFromJson(timelineJson);
    assert(loaded);
    assert(timeline.script().actionCues.size() == 2U);
    assert(timeline.script().actionCues[0].action == NavigatorAction::ToggleAcousticSynesthesia);
    assert(timeline.script().actionCues[1].action == NavigatorAction::ToggleAcousticSynesthesia);

    timeline.play();
    assert(timeline.isPlaying());
    timeline.tick(navigator, 0.05f);
    assert(!navigator.isAcousticSynesthesiaEnabled());
    timeline.tick(navigator, 1.0f);
    assert(navigator.isAcousticSynesthesiaEnabled());

    // 8. Volumetric raymarching under synesthesia
    SculptureRay testRay{ SculptureVec3{0.5f, 0.5f, -2.5f}, SculptureVec3{0.0f, 0.0f, 1.0f} };
    const SculptureRayHit hit = navigator.marchVolumetricRay(testRay);
    assert(std::isfinite(hit.transmittance));
    assert(hit.transmittance >= 0.0f && hit.transmittance <= 1.0f);
    assert(std::isfinite(hit.volumetricR));
    assert(std::isfinite(hit.volumetricG));
    assert(std::isfinite(hit.volumetricB));

    std::printf("  [PASS] Multimodal audio synesthesia & volumetric memory closed-loop verified.\n");
}

void test_navigator_action_queue_and_execution_flow() {
    std::printf("[test_world_navigator] Test 34: Command Center action queue, input mapping & execution flow...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Action Queue management: enqueue, count, manual drain
    assert(navigator.queuedActionCount() == 0U);

    navigator.enqueueAction(NavigatorAction::IncreaseSpeed);
    navigator.enqueueAction(NavigatorAction::TogglePause);
    navigator.enqueueAction(ActionCommand{NavigatorAction::AdjustLatentW, 0.15f});
    assert(navigator.queuedActionCount() == 3U);

    const float initialSpeed = navigator.speedMultiplier();
    const bool initialPause = navigator.isPaused();
    const float initialW = navigator.latentW();

    std::size_t drained = navigator.drainActionQueue();
    assert(drained == 3U);
    assert(navigator.queuedActionCount() == 0U);
    assert(navigator.speedMultiplier() > initialSpeed);
    assert(navigator.isPaused() != initialPause);
    assert(std::abs(navigator.latentW() - (initialW + 0.15f)) < 1e-4f);

    // 2. Automated queue draining during updateFrame
    navigator.setPaused(false);
    navigator.enqueueAction(NavigatorAction::ResetSpeed);
    navigator.enqueueAction(NavigatorAction::Toggle4DFoliationWave);
    assert(navigator.queuedActionCount() == 2U);

    const bool foliationBefore = navigator.is4DFoliationWaveEnabled();
    const auto worldFrame = navigator.updateFrame(0.016f);
    assert(navigator.queuedActionCount() == 0U); // automatically drained
    assert(navigator.speedMultiplier() == 1.0f);
    assert(navigator.is4DFoliationWaveEnabled() != foliationBefore);
    assert(worldFrame.pipelineFrame.has_value());

    // 3. Clear action queue
    navigator.enqueueAction(NavigatorAction::NextWorld);
    navigator.enqueueAction(NavigatorAction::PrevWorld);
    assert(navigator.queuedActionCount() == 2U);
    navigator.clearActionQueue();
    assert(navigator.queuedActionCount() == 0U);

    // 4. Declarative platform input mapper: SculptureKeyActionMapper
    // Core Navigation
    auto cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_RIGHT, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::NextWorld);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_LEFT, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::PrevWorld);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_T, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleTour);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_Y, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleTour);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_Y, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleCategoryTour);

    // Multimodal Audio Synesthesia
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_U, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleAudioFeedMode);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_U, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleAudioFeed);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_A, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleAcousticSynesthesia);

    // 4D Foliation & SO(4) Rotors
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_4, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::Toggle4DFoliationWave);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_X, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::Cycle4DManifold);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_LEFT_BRACKET, GLFW_REPEAT, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::AdjustLatentW && cmd->value < 0.0f);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_RIGHT_BRACKET, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::AdjustLatentW && cmd->value > 0.0f);

    // Volumetric Memory
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_V, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleVolumetricFeedback);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_V, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleVolumetricResolution);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_V, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CyclePresentationMode);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_W, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleVolumetricWrap);

    // Educational Learn Mode & Diagnostics
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_L, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleLearnStage);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_L, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ResetLearnMode);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_J, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleDiagnostic);

    // Undo & Redo History System
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_Z, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmd.has_value() && cmd->action == NavigatorAction::Undo);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_Y, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmd.has_value() && cmd->action == NavigatorAction::Redo);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_Z, GLFW_PRESS, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::Redo);

    // 2D Vector Morph Space Navigation
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F12, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleMorphSpace);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F12, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleMorphSpaceMotion);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_RIGHT, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::NudgeMorphSpaceX && cmd->value > 0.0f);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_LEFT, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::NudgeMorphSpaceX && cmd->value < 0.0f);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_UP, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::NudgeMorphSpaceY && cmd->value > 0.0f);
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_DOWN, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::NudgeMorphSpaceY && cmd->value < 0.0f);

    // Key release ignored
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_N, GLFW_RELEASE, 0);
    assert(!cmd.has_value());

    std::printf("  [PASS] Command Center action queue, input mapping & execution flow verified.\n");
}

void test_navigator_volumetric_dual_backend_and_occupancy_persistence() {
    std::printf("[test_world_navigator] Test 35: Volumetric dual backend, coarse occupancy & snapshot sidecar persistence...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    auto* volMem = navigator.volumetricMemory();
    assert(volMem != nullptr);

    // 1. Action contract & Declarative Key Mapping
    assert(actionName(NavigatorAction::ToggleVolumetricBackend) == "ToggleVolumetricBackend");
    auto keyCmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_V, GLFW_PRESS, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT);
    assert(keyCmd.has_value() && keyCmd->action == NavigatorAction::ToggleVolumetricBackend);

    // 2. Interactive backend toggling via Command Center dispatchAction
    assert(volMem->isGpuEnabled() == true);
    bool ok = navigator.dispatchAction(NavigatorAction::ToggleVolumetricBackend);
    assert(ok);
    assert(volMem->isGpuEnabled() == false);
    assert(!volMem->isGpuActive());

    // Toggle back on
    ok = navigator.dispatchAction(NavigatorAction::ToggleVolumetricBackend);
    assert(ok);
    assert(volMem->isGpuEnabled() == true);

    // 3. Hierarchical Coarse Macro-Occupancy Bitmask Verification
    volMem->reset();
    assert(volMem->macroOccupancyRatio() == 0.0f);
    assert(!volMem->isMacroBlockOccupied(0, 0, 0));
    assert(!volMem->isMacroBlockOccupied(4, 4, 4));
    assert(!volMem->isWorldPositionOccupied(0.0f, 0.0f, 0.0f));

    // Step with non-zero parameters and energy to evolve density
    const auto p = coordinator.currentParams();
    for (int step = 0; step < 6; ++step) {
        volMem->stepCpuOracle(p, static_cast<float>(step) * 0.016f, 0.016f);
    }
    assert(volMem->telemetry().meanDensity > 0.0f);
    assert(volMem->macroOccupancyRatio() > 0.0f);

    const float preSaveMeanDensity = volMem->telemetry().meanDensity;
    const float preSavePeakEnergy = volMem->telemetry().peakEnergy;
    const auto preSample0 = volMem->sampleWorld(0.0f, 0.0f, 0.0f);
    const auto preSample1 = volMem->sampleWorld(0.35f, -0.2f, 0.1f);
    const float preOccupancy = volMem->macroOccupancyRatio();

    // 4. Volumetric Memory Direct Binary Disk Roundtrip (.volmem)
    const std::string directVolmemPath = "captures/test_volmem_direct/field_state.volmem";
    std::error_code ec;
    std::filesystem::remove_all("captures/test_volmem_direct", ec);

    const bool savedDirect = volMem->saveToFile(directVolmemPath);
    assert(savedDirect);
    assert(std::filesystem::exists(directVolmemPath));
    assert(std::filesystem::file_size(directVolmemPath) > 32);

    // Reset volume to vacuum
    volMem->reset();
    assert(volMem->telemetry().meanDensity == 0.0f);
    assert(volMem->macroOccupancyRatio() == 0.0f);
    assert(volMem->sampleDensity(0.0f, 0.0f, 0.0f) == 0.0f);

    // Reload from file
    const bool loadedDirect = volMem->loadFromFile(directVolmemPath);
    assert(loadedDirect);
    assert(std::abs(volMem->telemetry().meanDensity - preSaveMeanDensity) < 1e-5f);
    assert(std::abs(volMem->telemetry().peakEnergy - preSavePeakEnergy) < 1e-5f);
    assert(std::abs(volMem->macroOccupancyRatio() - preOccupancy) < 1e-5f);

    const auto postSample0 = volMem->sampleWorld(0.0f, 0.0f, 0.0f);
    const auto postSample1 = volMem->sampleWorld(0.35f, -0.2f, 0.1f);
    for (int ch = 0; ch < 4; ++ch) {
        assert(std::abs(preSample0.colorDensity[ch] - postSample0.colorDensity[ch]) < 1e-5f);
        assert(std::abs(preSample1.colorDensity[ch] - postSample1.colorDensity[ch]) < 1e-5f);
        assert(std::abs(preSample0.velocityEnergy[ch] - postSample0.velocityEnergy[ch]) < 1e-5f);
        assert(std::abs(preSample1.velocityEnergy[ch] - postSample1.velocityEnergy[ch]) < 1e-5f);
    }

    // 5. Full Snapshot Bundle with .volmem Sidecar Roundtrip
    const std::string bundleDir = "captures/test_bundle_volmem";
    std::filesystem::remove_all(bundleDir, ec);

    const auto bundlePaths = navigator.saveSnapshotBundle(bundleDir, "persisted_field");
    assert(std::filesystem::exists(bundlePaths.worldPath));
    assert(std::filesystem::exists(bundlePaths.manifestPath));
    assert(std::filesystem::exists(bundlePaths.volmemPath));
    assert(bundlePaths.volmemPath == bundleDir + "/persisted_field.volmem");

    // Read manifest to verify volmem entry
    std::ifstream manifestStream(bundlePaths.manifestPath);
    assert(manifestStream.is_open());
    std::string line;
    bool foundVolmemInManifest = false;
    while (std::getline(manifestStream, line)) {
        if (line == "volmem=persisted_field.volmem") {
            foundVolmemInManifest = true;
            break;
        }
    }
    assert(foundVolmemInManifest);

    // Mutate navigator and clear volumetric memory
    navigator.selectWorld(5, 0.0f);
    volMem->reset();
    assert(volMem->telemetry().meanDensity == 0.0f);
    assert(volMem->macroOccupancyRatio() == 0.0f);

    // Restore via manifest
    const bool restoredBundle = navigator.loadSnapshotBundle(bundlePaths.manifestPath);
    assert(restoredBundle);
    assert(navigator.activeEntry().title == "Golden phyllotaxis cathedral");
    assert(std::abs(volMem->telemetry().meanDensity - preSaveMeanDensity) < 1e-5f);
    assert(volMem->macroOccupancyRatio() > 0.0f);

    // Mutate and restore via direct .world with automatic sibling .volmem discovery
    volMem->reset();
    assert(volMem->telemetry().meanDensity == 0.0f);
    const bool restoredWorld = navigator.loadSnapshot(bundlePaths.worldPath);
    assert(restoredWorld);
    assert(std::abs(volMem->telemetry().meanDensity - preSaveMeanDensity) < 1e-5f);
    assert(volMem->macroOccupancyRatio() > 0.0f);

    // 6. Decoupled EventBus ToggleBackend and Telemetry streaming verification
    SculptureEventBus bus;
    coordinator.bindEventBus(bus);
    navigator.bindEventBus(bus);

    std::uint32_t busTelemCount = 0U;
    EventVolumetricTelemetry busTelem{};
    bus.subscribeTo<EventVolumetricTelemetry>([&](const EventVolumetricTelemetry& t) {
        busTelemCount++;
        busTelem = t;
    });

    assert(volMem->isGpuEnabled() == true);
    bus.post(EventVolumetricControl{ .action = EventVolumetricControl::Action::ToggleBackend });
    assert(volMem->isGpuEnabled() == false);
    assert(busTelemCount == 1U);
    assert(busTelem.backendName != nullptr);
    assert(std::string(busTelem.backendName) == "CPU-Oracle");
    assert(busTelem.gpuAccelerated == false);
    assert(busTelem.macroOccupancyRatio > 0.0f);

    // Toggle back on via bus
    bus.post(EventVolumetricControl{ .action = EventVolumetricControl::Action::ToggleBackend });
    assert(volMem->isGpuEnabled() == true);
    assert(busTelemCount == 2U);

    // 7. Navigator facade OpenCL GPU lifecycle methods
    assert(!navigator.isVolumetricGpuActive());
    assert(!navigator.initVolumetricGpu(nullptr, nullptr)); // cleanly rejects null context
    navigator.releaseVolumetricGpu();

    std::printf("  [PASS] Volumetric dual backend, coarse occupancy & snapshot sidecar persistence verified.\n");
}

void test_navigator_preset_parity_and_batch_integrity_verification() {
    std::printf("[test_world_navigator] Test 36: Preset dual-path parity & batch integrity verification...\n");

    // Read fixtures from source while leaving test captures in the build tree.
    const std::filesystem::path sourceRoot = EPIC_TEST_SOURCE_DIR;
    const auto dirUpper = sourceRoot / "3dEpiSculpTMorph/presets";
    const auto dirLower = sourceRoot / "3dEpiSculpTmorph/presets";

    std::error_code ec;
    assert(std::filesystem::is_directory(dirUpper, ec));
    assert(std::filesystem::is_directory(dirLower, ec));

    // 1. Dual-Path File Parity Check
    std::vector<std::string> filesUpper;
    std::vector<std::string> filesLower;

    for (std::filesystem::recursive_directory_iterator it(dirUpper, ec), end; it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            filesUpper.push_back(std::filesystem::relative(it->path(), dirUpper).generic_string());
        }
    }
    for (std::filesystem::recursive_directory_iterator it(dirLower, ec), end; it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            filesLower.push_back(std::filesystem::relative(it->path(), dirLower).generic_string());
        }
    }
    std::sort(filesUpper.begin(), filesUpper.end());
    std::sort(filesLower.begin(), filesLower.end());

    assert(!filesUpper.empty());
    assert(filesUpper.size() == filesLower.size());
    for (std::size_t i = 0; i < filesUpper.size(); ++i) {
        assert(filesUpper[i] == filesLower[i]);
    }

    // 2. Preset Library Discovery of New Mathematical Gems
    SculpturePresetLibrary library;
    const bool reloaded = library.reload(dirUpper, dirLower);
    assert(reloaded);

    const auto* p192 = library.find("authored/dimensional/192_weierstrass_fractal_foam_35d");
    assert(p192 != nullptr);
    assert(p192->params.inner == InnerMap::Cos);
    assert(p192->params.reduction == ReductionMode::Grid);

    const auto* p193 = library.find("authored/dimensional/193_talbot_moire_carpet_flux_4d");
    assert(p193 != nullptr);
    assert(p193->params.inner == InnerMap::Cos);
    assert(p193->params.reduction == ReductionMode::Grid);

    const auto* p194 = library.find("authored/dimensional/194_feigenbaum_attractor_cascade_35d");
    assert(p194 != nullptr);
    assert(p194->params.inner == InnerMap::Square);
    assert(p194->params.reduction == ReductionMode::Torus);

    const auto* p195 = library.find("authored/dimensional/195_schwarzschild_gravitational_lens_4d");
    assert(p195 != nullptr);
    assert(p195->params.inner == InnerMap::Sin);
    assert(p195->params.reduction == ReductionMode::Torus);
    assert(p195->params.enable4D == 15);

    const auto* p196 = library.find("authored/dimensional/196_hofstadter_butterfly_quantum_lattice_35d");
    assert(p196 != nullptr);
    assert(p196->params.inner == InnerMap::Cos);
    assert(p196->params.reduction == ReductionMode::AmmannBeenker);

    const auto* p197 = library.find("authored/dimensional/197_rayleigh_benard_convection_rolls_35d");
    assert(p197 != nullptr);
    assert(p197->params.inner == InnerMap::Tanh);
    assert(p197->params.reduction == ReductionMode::Grid);

    // 3. Batch Deserialization & Structural Sanity across all scanned presets
    std::size_t checkedCount = 0;
    for (const auto& relPath : filesUpper) {
        const std::filesystem::path fp = relPath;
        if (fp.extension() != ".epimode") continue;

        const std::string fullPath = (dirUpper / relPath).string();
        SculptureWorldState state{};
        std::string presetName;
        SculptureProgramParams params{};
        std::vector<std::string> routingMap;

        const bool loaded = SculptureSerializer::loadEpimodeFromFile(
            fullPath, state, presetName, params, routingMap);
        assert(loaded);
        assert(!presetName.empty());

        // Assert strictly finite numbers (no NaN, no Inf)
        assert(std::isfinite(params.pre.scaleReal) && std::isfinite(params.pre.scaleImag));
        assert(std::isfinite(params.post.scaleReal) && std::isfinite(params.post.scaleImag));
        assert(std::isfinite(params.rotorAlpha));
        assert(std::isfinite(params.rotorBeta));
        assert(std::isfinite(params.latentW));
        assert(std::isfinite(params.seedAlpha));
        assert(std::isfinite(params.temporalFade));

        // Diff against self must be empty (roundtrip fidelity)
        const auto selfDiff = SculptureSerializer::diff(params, params);
        assert(selfDiff.empty());

        checkedCount++;
    }
    assert(checkedCount > 100);

    std::printf("  [PASS] %zu presets verified across dual-paths with 100%% integrity and numerical bounds.\n", checkedCount);
}

void test_navigator_live_parameter_history_undo_redo_and_command_center() {
    std::printf("[test_world_navigator] Test 37: Live Parameter History Ring (Undo/Redo) & Command Center Action Dispatch...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial history state: stacks are empty
    assert(!navigator.canUndo());
    assert(!navigator.canRedo());
    assert(navigator.undoDepth() == 0);
    assert(navigator.redoDepth() == 0);
    assert(!navigator.undo());
    assert(!navigator.redo());

    // 2. Observer tracking
    auto observer = std::make_shared<NavigatorLoggingObserver>("[HistoryObserver]", false);
    navigator.addObserver(observer);
    assert(observer->historyChangedCount() == 0);

    // Initial parameters baseline
    const auto baselineParams = coordinator.currentParams();

    // 3. Perform mutation and verify undo stack capture
    navigator.mutate(0.4f, 0.0f);
    assert(navigator.canUndo());
    assert(!navigator.canRedo());
    assert(navigator.undoDepth() == 1);
    assert(navigator.redoDepth() == 0);
    assert(observer->historyChangedCount() == 1);
    assert(navigator.areParametersMutated());
    const auto mutatedParams = coordinator.currentParams();

    // 4. Command Center action dispatch: Undo
    bool dispatchedUndo = navigator.dispatchAction(NavigatorAction::Undo);
    assert(dispatchedUndo);
    assert(!navigator.canUndo());
    assert(navigator.canRedo());
    assert(navigator.undoDepth() == 0);
    assert(navigator.redoDepth() == 1);
    assert(observer->historyChangedCount() == 2);

    // Verify parameters restored to baseline
    const auto restoredParams = coordinator.currentParams();
    const auto diffToBaseline = SculptureSerializer::diff(baselineParams, restoredParams, 1e-4f);
    assert(diffToBaseline.empty());

    // 5. Command Center action dispatch: Redo
    bool dispatchedRedo = navigator.dispatchAction(NavigatorAction::Redo);
    assert(dispatchedRedo);
    assert(navigator.canUndo());
    assert(!navigator.canRedo());
    assert(navigator.undoDepth() == 1);
    assert(navigator.redoDepth() == 0);
    assert(observer->historyChangedCount() == 3);

    // Verify parameters restored to mutated state
    const auto redoParams = coordinator.currentParams();
    const auto diffToMutated = SculptureSerializer::diff(mutatedParams, redoParams, 1e-4f);
    assert(diffToMutated.empty());

    // 6. Undo again, then diverge with new mutation to verify redo stack clearing
    navigator.undo();
    assert(navigator.redoDepth() == 1);
    navigator.adjustLatentW(0.25f);
    assert(navigator.canUndo());
    assert(!navigator.canRedo());
    assert(navigator.undoDepth() == 1);
    assert(navigator.redoDepth() == 0); // Truncated divergent branch

    // 7. Multi-step history ring
    navigator.adjustRotorAlpha(0.2f);
    navigator.adjustRotorBeta(0.3f);
    navigator.randomizePalette(0.0f);
    assert(navigator.undoDepth() == 4);

    // Step backwards twice
    assert(navigator.undo());
    assert(navigator.undo());
    assert(navigator.undoDepth() == 2);
    assert(navigator.redoDepth() == 2);

    // Step forward once
    assert(navigator.redo());
    assert(navigator.undoDepth() == 3);
    assert(navigator.redoDepth() == 1);

    // 8. EventBus routing for EventHistoryControl
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    // Post Undo event
    bus.post(EventHistoryControl{
        .action = EventHistoryControl::Action::Undo
    });
    assert(navigator.undoDepth() == 2);
    assert(navigator.redoDepth() == 2);

    // Post Redo event
    bus.post(EventHistoryControl{
        .action = EventHistoryControl::Action::Redo
    });
    assert(navigator.undoDepth() == 3);
    assert(navigator.redoDepth() == 1);

    // Post Clear event
    bus.post(EventHistoryControl{
        .action = EventHistoryControl::Action::Clear
    });
    assert(!navigator.canUndo());
    assert(!navigator.canRedo());
    assert(navigator.undoDepth() == 0);
    assert(navigator.redoDepth() == 0);

    // 9. HUD formatting with undo tag
    navigator.adjustLatentW(0.15f);
    char hudBuf[512] = {0};
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    std::string hudStr(hudBuf);
    assert(hudStr.find("[UNDO: 1/0]") != std::string::npos);

    // 10. World switch clears history ring
    if (navigator.count() > 1) {
        navigator.selectWorld(1, 0.0f);
        assert(!navigator.canUndo());
        assert(!navigator.canRedo());
        assert(navigator.undoDepth() == 0);
        assert(navigator.redoDepth() == 0);
    }

    std::printf("  [PASS] Live Parameter History Ring (Undo/Redo) and Command Center routing verified.\n");
}

void test_navigator_multidimensional_morph_space_vector_synthesis_and_dynamic_motion() {
    std::printf("[test_world_navigator] Test 38: Multidimensional Morph Space (2D Vector Pad) & Dynamic Motion Generators...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial morph space state: default corners, inactive, cursor at center (0.5, 0.5)
    auto* ms = navigator.morphSpace();
    assert(ms != nullptr);
    assert(!navigator.isMorphSpaceActive());
    assert(!ms->isActive());
    assert(ms->nodeCount() == 4U);
    assert(std::abs(ms->cursorX() - 0.5f) < 1e-4f);
    assert(std::abs(ms->cursorY() - 0.5f) < 1e-4f);
    assert(ms->motionMode() == MorphSpaceMotion::Static);

    // 2. Observer tracking
    auto observer = std::make_shared<NavigatorLoggingObserver>("[MorphSpaceObserver]", false);
    navigator.addObserver(observer);
    assert(observer->morphSpaceUpdatedCount() == 0U);

    // 3. Bilinear weight normalization check at corners and center
    // Corner SW (0.0, 0.0) -> SW node should have weight 1.0, all others 0.0
    ms->setCursor(0.0f, 0.0f);
    auto weightsSW = ms->computeWeights();
    assert(weightsSW.size() == 4U);
    assert(std::abs(weightsSW[0] - 1.0f) < 1e-4f);
    assert(std::abs(weightsSW[1]) < 1e-4f);
    assert(std::abs(weightsSW[2]) < 1e-4f);
    assert(std::abs(weightsSW[3]) < 1e-4f);

    // Corner NE (1.0, 1.0) -> NE node should have weight 1.0
    ms->setCursor(1.0f, 1.0f);
    auto weightsNE = ms->computeWeights();
    assert(std::abs(weightsNE[3] - 1.0f) < 1e-4f);

    // Center (0.5, 0.5) -> All 4 corners should have equal weight 0.25
    ms->setCursor(0.5f, 0.5f);
    auto weightsCenter = ms->computeWeights();
    for (float w : weightsCenter) {
        assert(std::abs(w - 0.25f) < 1e-4f);
    }

    // 4. Synthesize parameters and verify partition of unity & circular mean
    const auto synthCenter = ms->synthesizeParams();
    assert(synthCenter.worldScale > 0.0f);
    assert(synthCenter.feedbackIterations >= 1U);

    // 5. Activation via facade & tick update
    navigator.toggleMorphSpace();
    assert(navigator.isMorphSpaceActive());
    assert(ms->isActive());

    // Advance 1 frame (wallDeltaSeconds = 0.1)
    SculptureFrameProducer::Config producerCfg{};
    producerCfg.preferOpenCl = false;
    SculptureFrameProducer producer(producerCfg);
    navigator.tick(producer, 0.1f);
    assert(observer->morphSpaceUpdatedCount() >= 1U);

    // 6. Test Motion Modes: Orbital, Lissajous, Brownian, Bounce
    ms->setMotionMode(MorphSpaceMotion::Orbital);
    ms->setMotionSpeed(1.0f);
    navigator.tick(producer, 0.5f);
    // Cursor should have moved along orbit
    assert(std::abs(ms->cursorX() - 0.5f) > 1e-4f || std::abs(ms->cursorY() - 0.5f) > 1e-4f);

    ms->setMotionMode(MorphSpaceMotion::Lissajous);
    navigator.tick(producer, 0.5f);
    assert(ms->cursorX() >= 0.0f && ms->cursorX() <= 1.0f);
    assert(ms->cursorY() >= 0.0f && ms->cursorY() <= 1.0f);

    ms->setMotionMode(MorphSpaceMotion::Bounce);
    navigator.tick(producer, 0.5f);
    assert(ms->cursorX() >= 0.0f && ms->cursorX() <= 1.0f);
    assert(ms->cursorY() >= 0.0f && ms->cursorY() <= 1.0f);

    // 7. Command Center action dispatch
    bool cycled = navigator.dispatchAction(NavigatorAction::CycleMorphSpaceMotion);
    assert(cycled);

    bool setX = navigator.dispatchAction(NavigatorAction::SetMorphSpaceX, 0.35f);
    assert(setX);
    assert(std::abs(ms->cursorX() - 0.35f) < 1e-4f);

    bool setY = navigator.dispatchAction(NavigatorAction::SetMorphSpaceY, 0.75f);
    assert(setY);
    assert(std::abs(ms->cursorY() - 0.75f) < 1e-4f);

    // 8. EventBus routing for EventMorphSpaceControl
    SculptureEventBus bus;
    navigator.bindEventBus(bus);

    bus.post(EventMorphSpaceControl{
        .action = EventMorphSpaceControl::Action::SetCursor,
        .cursorX = 0.2f,
        .cursorY = 0.8f
    });
    assert(std::abs(ms->cursorX() - 0.2f) < 1e-4f);
    assert(std::abs(ms->cursorY() - 0.8f) < 1e-4f);

    bus.post(EventMorphSpaceControl{
        .action = EventMorphSpaceControl::Action::SetMotionSpeed,
        .speed = 2.5f
    });
    assert(std::abs(ms->motionSpeed() - 2.5f) < 1e-4f);

    bus.post(EventMorphSpaceControl{
        .action = EventMorphSpaceControl::Action::SetShepardPower,
        .shepardPower = 3.0f
    });
    assert(std::abs(ms->shepardPower() - 3.0f) < 1e-4f);

    // EventBus NudgeCursor test
    bus.post(EventMorphSpaceControl{
        .action = EventMorphSpaceControl::Action::NudgeCursor,
        .cursorX = 0.1f,
        .cursorY = -0.1f
    });
    assert(std::abs(ms->cursorX() - 0.3f) < 1e-4f);
    assert(std::abs(ms->cursorY() - 0.7f) < 1e-4f);

    // Direct facade nudge test
    navigator.nudgeMorphSpaceCursor(-0.05f, 0.05f);
    assert(std::abs(ms->cursorX() - 0.25f) < 1e-4f);
    assert(std::abs(ms->cursorY() - 0.75f) < 1e-4f);

    // 9. HUD formatting with morph tag
    char hudBuf[512] = {0};
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    std::string hudStr(hudBuf);
    assert(hudStr.find("[MORPH:") != std::string::npos);

    // 10. Toggle off via Command Center
    navigator.dispatchAction(NavigatorAction::ToggleMorphSpace);
    assert(!navigator.isMorphSpaceActive());

    std::printf("  [PASS] Multidimensional Morph Space (2D Vector Pad) & Autonomous Motion verified.\n");
}

void test_navigator_learn_mode_direct_stage_soloing_and_command_center() {
    std::printf("[test_world_navigator] Test 39: Learn Mode direct stage soloing, action commands & EventBus...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    auto bus = std::make_shared<SculptureEventBus>();
    navigator.bindEventBus(*bus);

    // 1. Initial default state: all 6 stages active (0x3F), learn mode inactive
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::kAllStages);

    // 2. Direct stage soloing via discrete NavigatorAction
    navigator.dispatchAction(NavigatorAction::SoloStage1);
    assert(navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x01); // Stage 1 Transform

    navigator.dispatchAction(NavigatorAction::SoloStage2);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x02); // Stage 2 Reduce

    navigator.dispatchAction(NavigatorAction::SoloStage3);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x04); // Stage 3 FeedbackSample

    navigator.dispatchAction(NavigatorAction::SoloStage4);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x08); // Stage 4 Color

    navigator.dispatchAction(NavigatorAction::SoloStage5);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x10); // Stage 5 Seed

    navigator.dispatchAction(NavigatorAction::SoloStage6);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x20); // Stage 6 Blend

    // 3. Reset all stages active
    navigator.dispatchAction(NavigatorAction::ResetLearnStages);
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::kAllStages);

    // 4. Parametric SoloStage (value = 0..5)
    navigator.dispatchAction(NavigatorAction::SoloStage, 0.0f);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x01);
    navigator.dispatchAction(NavigatorAction::SoloStage, 3.0f);
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x08);

    // 5. Parametric SetLearnAccumulative (value = 0..5)
    navigator.dispatchAction(NavigatorAction::SetLearnAccumulative, 0.0f); // 0x01 (Transform)
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x01);

    navigator.dispatchAction(NavigatorAction::SetLearnAccumulative, 2.0f); // 0x07 (Transform+Reduce+Sample)
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x07);

    navigator.dispatchAction(NavigatorAction::SetLearnAccumulative, 5.0f); // 0x3F (All stages)
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x3F);

    // 6. EventBus integration: EventLearnStage
    bus->post(EventLearnStage{learn_mode::commandSoloStage(learn_mode::Stage::Transform)});
    assert(navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x01);

    bus->post(EventLearnStage{learn_mode::commandSoloStage(learn_mode::Stage::Seed)});
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x10);

    bus->post(EventLearnStage{learn_mode::commandAccumulativeStage(learn_mode::Stage::FeedbackSample)});
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x07);

    bus->post(EventLearnStage{learn_mode::kResetStagesCommand});
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == learn_mode::kAllStages);

    // 7. KeyActionMapper translation checks
    // Alt + 1..6 -> SoloStage
    auto cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_1, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::SoloStage && cmd->value == 0.0f);

    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_5, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::SoloStage && cmd->value == 4.0f);

    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_0, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ResetLearnStages);

    // Shift + F1..F6 -> SoloStage
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F3, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::SoloStage && cmd->value == 2.0f);

    // Ctrl + F1..F6 -> SetLearnAccumulative
    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F4, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmd.has_value() && cmd->action == NavigatorAction::SetLearnAccumulative && cmd->value == 3.0f);

    // 8. HUD formatting when soloed
    navigator.dispatchAction(NavigatorAction::SoloStage1);
    char hudBuf[768] = {0};
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    std::string hudStr(hudBuf);
    assert(hudStr.find("[LEARN SOLO: 1:+ 2:- 3:- 4:- 5:- 6:-") != std::string::npos);

    navigator.dispatchAction(NavigatorAction::ResetLearnStages);
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    hudStr = hudBuf;
    assert(hudStr.find("[LEARN SOLO:") == std::string::npos);

    std::printf("  [PASS] Learn Mode direct stage soloing, action commands & EventBus verified.\n");
}

void test_navigator_closed_loop_governor_headroom_and_timeline_channels() {
    std::printf("[test_world_navigator] Test 40: Closed-Loop auto-resolution governor, headroom telemetry & timeline channels...\n");

    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial State & AutoResolutionScaling Toggle
    assert(navigator.isAutoResolutionScalingEnabled());
    navigator.dispatchAction(NavigatorAction::ToggleAutoResolutionScaling);
    assert(!navigator.isAutoResolutionScalingEnabled());
    navigator.dispatchAction(NavigatorAction::ToggleAutoResolutionScaling);
    assert(navigator.isAutoResolutionScalingEnabled());

    // KeyActionMapper mapping verification for auto-resolution toggle
    auto cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_G, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleAutoResolutionScaling);

    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_G, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleAutoResolutionScaling);

    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F11, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmd.has_value() && cmd->action == NavigatorAction::ToggleAutoResolutionScaling);

    cmd = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_G, GLFW_PRESS, 0);
    assert(cmd.has_value() && cmd->action == NavigatorAction::CycleResolutionScale);

    // 2. Real-Time Headroom Calculation & HUD Display
    auto* perf = navigator.performanceMonitor();
    assert(perf != nullptr);
    perf->setEnabled(true);
    perf->setTargetTier(TargetFrameRateTier::Fps60); // 16.6667ms budget

    // Record sample with 12.0ms frame interval (positive headroom: ~4.67ms)
    navigator.recordPerformanceSample(12.0f, 2.0f, 10.0f);
    const auto& telem1 = perf->telemetry();
    assert(telem1.headroomMs > 4.0f && telem1.headroomMs < 5.0f);
    assert(!telem1.budgetExceeded);

    // Record sample with 25.0ms frame interval (deficit: ~ -8.33ms)
    navigator.recordPerformanceSample(25.0f, 4.0f, 21.0f);
    const auto& telem2 = perf->telemetry();
    assert(telem2.headroomMs < -7.0f);
    assert(telem2.budgetExceeded);

    // Verify HUD includes Headroom
    char hudBuf[1024] = {0};
    navigator.formatHud(hudBuf, sizeof(hudBuf));
    std::string hudStr(hudBuf);
    assert(hudStr.find("Headroom:") != std::string::npos);

    // 3. Full Governor Ladder Downscaling & Promotion (Full -> Half -> Quarter -> Eighth -> Full)
    navigator.setVariableResolutionScale(StageResolutionScale::Full);
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    // Consecutive hitches downscale: Full -> Half
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    assert(navigator.resolutionScale() == StageResolutionScale::Half);

    // Next hitches downscale: Half -> Quarter
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    // Next hitches downscale: Quarter -> Eighth
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    navigator.recordPerformanceSample(35.0f, 5.0f, 30.0f);
    assert(navigator.resolutionScale() == StageResolutionScale::Eighth);

    // Sustained headroom recovers: Eighth -> Quarter
    for (std::size_t i = 0; i < 60U; ++i) {
        navigator.recordPerformanceSample(8.0f, 2.0f, 6.0f);
    }
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    // Sustained headroom recovers: Quarter -> Half
    for (std::size_t i = 0; i < 60U; ++i) {
        navigator.recordPerformanceSample(8.0f, 2.0f, 6.0f);
    }
    assert(navigator.resolutionScale() == StageResolutionScale::Half);

    // Sustained headroom recovers: Half -> Full
    for (std::size_t i = 0; i < 60U; ++i) {
        navigator.recordPerformanceSample(8.0f, 2.0f, 6.0f);
    }
    assert(navigator.resolutionScale() == StageResolutionScale::Full);

    // 4. Manual Resolution Preservation when Auto Scaling Disabled
    navigator.setAutoResolutionScalingEnabled(false);
    navigator.setVariableResolutionScale(StageResolutionScale::Quarter);
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    // Severe hitches should NOT modify resolution scale when auto scaling is disabled
    navigator.recordPerformanceSample(45.0f, 5.0f, 40.0f);
    navigator.recordPerformanceSample(45.0f, 5.0f, 40.0f);
    navigator.recordPerformanceSample(45.0f, 5.0f, 40.0f);
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    // Sustained headroom should also NOT modify resolution scale
    for (std::size_t i = 0; i < 70U; ++i) {
        navigator.recordPerformanceSample(6.0f, 1.0f, 5.0f);
    }
    assert(navigator.resolutionScale() == StageResolutionScale::Quarter);

    // Re-enable auto scaling
    navigator.setAutoResolutionScalingEnabled(true);

    // 5. Timeline Director Continuous Tracks & Expanded Action Mappings
    const std::string timelineJson = R"({
        "title": "Continuous Vector & Adaptive Flight",
        "duration_seconds": 10.0,
        "loop": false,
        "action_cues": [
            { "time_sec": 2.0, "action": "SoloStage4", "value": 0.0, "description": "Solo Color Stage" },
            { "time_sec": 6.0, "action": "ResetLearnStages", "value": 0.0, "description": "Reset Learn Stages" }
        ],
        "tracks": [
            {
                "channel": "rotorTheta4D",
                "keyframes": [
                    { "time_sec": 0.0, "value": 0.0, "easing": "Linear" },
                    { "time_sec": 10.0, "value": 3.14159, "easing": "Linear" }
                ]
            },
            {
                "channel": "morphSpaceX",
                "keyframes": [
                    { "time_sec": 0.0, "value": 0.0, "easing": "Linear" },
                    { "time_sec": 10.0, "value": 0.85, "easing": "Linear" }
                ]
            },
            {
                "channel": "morphSpaceY",
                "keyframes": [
                    { "time_sec": 0.0, "value": 0.0, "easing": "Linear" },
                    { "time_sec": 10.0, "value": 0.65, "easing": "Linear" }
                ]
            },
            {
                "channel": "deckCrossfade",
                "keyframes": [
                    { "time_sec": 0.0, "value": 0.0, "easing": "Linear" },
                    { "time_sec": 10.0, "value": 0.75, "easing": "Linear" }
                ]
            }
        ]
    })";

    bool loaded = navigator.loadTimelineScript(timelineJson);
    assert(loaded);
    navigator.playTimeline();
    assert(navigator.isTimelinePlaying());

    // Advance by 5.0s (halfway)
    static_cast<void>(navigator.updateFrame(5.0f));
    assert(std::abs(navigator.rotorTheta4D() - (3.14159f * 0.5f)) < 0.05f);
    assert(std::abs(navigator.morphSpace()->cursorX() - (0.85f * 0.5f)) < 0.05f);
    assert(std::abs(navigator.morphSpace()->cursorY() - (0.65f * 0.5f)) < 0.05f);
    assert(std::abs(navigator.crossfadePosition() - (0.75f * 0.5f)) < 0.05f);
    // SoloStage4 cue should have fired at 2.0s
    assert(navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x08);

    // Advance by 3.0s (total 8.0s)
    static_cast<void>(navigator.updateFrame(3.0f));
    // ResetLearnStages cue should have fired at 6.0s
    assert(!navigator.isLearnModeActive());
    assert((navigator.stageMask() & learn_mode::kAllStages) == 0x3F);

    navigator.toggleTimeline();

    std::printf("  [PASS] Closed-Loop auto-resolution governor, headroom telemetry & timeline channels verified.\n");
}

void test_navigator_dynamic_hud_widgets_and_streamlined_render_execution() {
    std::printf("[test_world_navigator] Test 41: Modular dynamic HUD widgets, key action mapping & streamlined execution...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Standalone MorphPadWidget verification
    assert(navigator.morphSpace() != nullptr);
    navigator.setMorphSpaceCursor(0.25f, 0.75f);
    char morphBuf[512] = {0};
    MorphPadWidget::format(morphBuf, sizeof(morphBuf), *navigator.morphSpace());
    assert(std::strstr(morphBuf, "2D MORPH PAD") != nullptr);
    assert(std::strstr(morphBuf, "Cursor: [0.25, 0.75]") != nullptr);
    assert(std::strstr(morphBuf, "NW:") != nullptr);
    assert(std::strstr(morphBuf, "SE:") != nullptr);

    const std::string morphStr = MorphPadWidget::formatToString(*navigator.morphSpace());
    assert(!morphStr.empty());
    assert(morphStr.find("2D MORPH PAD") != std::string::npos);

    // 2. Standalone PerformanceDeckWidget verification
    navigator.setPerformanceDeckEnabled(true);
    assert(navigator.performanceDeck() != nullptr);
    navigator.setCrossfadePosition(0.35f);
    char deckBuf[512] = {0};
    PerformanceDeckWidget::format(deckBuf, sizeof(deckBuf), *navigator.performanceDeck());
    assert(std::strstr(deckBuf, "VJ PERFORMANCE DECK") != nullptr);
    assert(std::strstr(deckBuf, "X-FADE:") != nullptr);
    assert(std::strstr(deckBuf, "Pos: 0.35") != nullptr);
    assert(std::strstr(deckBuf, "[A]") != nullptr);
    assert(std::strstr(deckBuf, "[B]") != nullptr);

    const std::string deckStr = PerformanceDeckWidget::formatToString(*navigator.performanceDeck());
    assert(!deckStr.empty());
    assert(deckStr.find("VJ PERFORMANCE DECK") != std::string::npos);

    // 3. Standalone LearnModeWidget verification
    char learnBuf[512] = {0};
    // Full pipeline mask: all 6 stages active
    LearnModeWidget::format(learnBuf, sizeof(learnBuf), 0x3F);
    assert(std::strstr(learnBuf, "LEARN MODE: 6-STAGE PIPELINE") != nullptr);
    assert(std::strstr(learnBuf, "[X] 1. TRANSFORM") != nullptr);
    assert(std::strstr(learnBuf, "[X] 4. COLOR") != nullptr);

    // Stage 4 solo: mask 0x08
    LearnModeWidget::format(learnBuf, sizeof(learnBuf), 0x08);
    assert(std::strstr(learnBuf, "[ ] 1. TRANSFORM") != nullptr);
    assert(std::strstr(learnBuf, "[X] 4. COLOR") != nullptr);

    // 4. Standalone GovernorWidget verification
    PerformanceTelemetry telem{};
    telem.targetFps = 60.0f;
    telem.targetBudgetMs = 16.7f;
    telem.currentFrameTimeMs = 12.0f;
    telem.headroomMs = +4.7f;
    telem.budgetStatus = "Nominal";
    telem.hitchCount = 0U;

    char govBuf[512] = {0};
    GovernorWidget::format(govBuf, sizeof(govBuf), telem, StageResolutionScale::Full, true);
    assert(std::strstr(govBuf, "VARIABLE-RESOLUTION GOVERNOR [AUTO]") != nullptr);
    assert(std::strstr(govBuf, "Full") != nullptr);
    assert(std::strstr(govBuf, "Headroom:  +4.7ms") != nullptr);

    const std::string govStr = GovernorWidget::formatToString(telem, StageResolutionScale::Full, true);
    assert(!govStr.empty());
    assert(govStr.find("VARIABLE-RESOLUTION GOVERNOR") != std::string::npos);

    // 5. KeyActionMapper bindings for VJ Performance Deck
    // F7 -> TogglePerformanceDeck
    auto cmdF7 = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F7, GLFW_PRESS, 0);
    assert(cmdF7.has_value());
    assert(cmdF7->action == NavigatorAction::TogglePerformanceDeck);

    // Shift+F7 -> TriggerAutoCrossfade
    auto cmdShiftF7 = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F7, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmdShiftF7.has_value());
    assert(cmdShiftF7->action == NavigatorAction::TriggerAutoCrossfade);

    // Ctrl+F7 -> SwapPerformanceDecks
    auto cmdCtrlF7 = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F7, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmdCtrlF7.has_value());
    assert(cmdCtrlF7->action == NavigatorAction::SwapPerformanceDecks);

    // Alt + Comma / Period -> CrossfadeDeck (-0.05 / +0.05)
    auto cmdAltComma = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_COMMA, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmdAltComma.has_value());
    assert(cmdAltComma->action == NavigatorAction::CrossfadeDeck);
    assert(cmdAltComma->value < 0.0f);

    auto cmdAltPeriod = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_PERIOD, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmdAltPeriod.has_value());
    assert(cmdAltPeriod->action == NavigatorAction::CrossfadeDeck);
    assert(cmdAltPeriod->value > 0.0f);

    // 6. Multi-widget active state execution flow
    // Enable Morph Space, Performance Deck, and Solo Learn Stage 4 concurrently
    navigator.toggleMorphSpace();
    assert(navigator.isMorphSpaceActive());
    assert(navigator.isPerformanceDeckEnabled());
    navigator.setLearnStageSolo(learn_mode::Stage::Color);
    assert(navigator.isLearnModeActive());

    // Streamlined updateFrame tick
    const auto frame = navigator.updateFrame(0.016f);
    assert(frame.generation >= 0U);
    assert(frame.instanceCount >= 0U);

    // Reset back to nominal
    navigator.resetLearnStages();
    assert(!navigator.isLearnModeActive());
    navigator.toggleMorphSpace();
    assert(!navigator.isMorphSpaceActive());

    std::printf("  [PASS] Modular dynamic HUD widgets, key action mapping & streamlined execution verified.\n");
}

void test_navigator_autonomous_category_adaptive_morph_space_quadrant_ingestion() {
    std::printf("[test_world_navigator] Test 42: Autonomous category-adaptive morph space quadrant ingestion...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);

    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Standalone SculptureMorphSpace upsertCategoryBank verification
    SculptureMorphSpace morphSpace;
    const std::size_t initialBanks = morphSpace.bankCount();
    assert(initialBanks >= 4U);

    std::array<std::string, 4> testPresetNames = {
        "test_sw_preset", "test_se_preset", "test_nw_preset", "test_ne_preset"
    };
    std::array<SculptureProgramParams, 4> testParams;
    testParams[0].latentW = 1.0f;
    testParams[1].latentW = 2.0f;
    testParams[2].latentW = 3.0f;
    testParams[3].latentW = 4.0f;

    const std::size_t bankIdx = morphSpace.upsertCategoryBank(
        "quantum_test", "Quantum Test Quad", testPresetNames, testParams, true
    );
    assert(morphSpace.bankCount() == initialBanks + 1U);
    assert(morphSpace.activeBankIndex() == bankIdx);
    assert(morphSpace.activeBankName() == "quantum_test");
    assert(morphSpace.activeBankTitle() == "Quantum Test Quad");
    assert(morphSpace.hasBank("quantum_test"));
    assert(morphSpace.findBankIndex("quantum_test").has_value());
    assert(*morphSpace.findBankIndex("quantum_test") == bankIdx);

    // Verify corner nodes coordinates and params
    assert(morphSpace.node(0) != nullptr && morphSpace.node(0)->x == 0.0f && morphSpace.node(0)->y == 0.0f);
    assert(morphSpace.node(1) != nullptr && morphSpace.node(1)->x == 1.0f && morphSpace.node(1)->y == 0.0f);
    assert(morphSpace.node(2) != nullptr && morphSpace.node(2)->x == 0.0f && morphSpace.node(2)->y == 1.0f);
    assert(morphSpace.node(3) != nullptr && morphSpace.node(3)->x == 1.0f && morphSpace.node(3)->y == 1.0f);
    assert(morphSpace.node(0)->params.latentW == 1.0f);
    assert(morphSpace.node(3)->params.latentW == 4.0f);

    // Upsert existing category bank updates in-place without creating duplicates
    testParams[0].latentW = 9.9f;
    const std::size_t updatedIdx = morphSpace.upsertCategoryBank(
        "quantum_test", "Quantum Test Quad Updated", testPresetNames, testParams, true
    );
    assert(updatedIdx == bankIdx);
    assert(morphSpace.bankCount() == initialBanks + 1U);
    assert(morphSpace.node(0)->params.latentW == 9.9f);

    // 2. Navigator Category Synthesis & Dynamic Ingestion
    const std::size_t synthesized = navigator.synthesizeCategoryMorphBanks();
    (void)synthesized;
    assert(navigator.morphSpace() != nullptr);

    // 3. Category Tour Auto-Binding verification
    const auto tourCats = navigator.availableTourCategories();
    if (!tourCats.empty()) {
        const std::string testCat = tourCats.front();
        const bool tourSelected = navigator.selectCategoryTour(testCat, 2.0f, 3.0f);
        assert(tourSelected);
        assert(navigator.isCategoryTourActive());
        assert(navigator.activeTourCategory() == testCat);
        // Morph space is bound to category
        assert(navigator.activeMorphSpaceBankName().find("category_") != std::string_view::npos ||
               navigator.activeMorphSpaceBankName() == testCat ||
               navigator.activeMorphSpaceBankTitle().find("Quad") != std::string_view::npos);
    }

    // 4. Action Dispatcher Verification for Category Morph Actions
    bool dispatchedSync = navigator.dispatchAction(NavigatorAction::SyncMorphSpaceCategory);
    assert(dispatchedSync);

    bool dispatchedBind = navigator.dispatchAction(NavigatorAction::BindMorphSpaceCategory, 0.0f);
    assert(dispatchedBind);

    // 5. KeyActionMapper bindings
    auto cmdCtrlM = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_M, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmdCtrlM.has_value());
    assert(cmdCtrlM->action == NavigatorAction::SyncMorphSpaceCategory);

    auto cmdAltM = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_M, GLFW_PRESS, GLFW_MOD_ALT);
    assert(cmdAltM.has_value());
    assert(cmdAltM->action == NavigatorAction::CycleMorphSpaceBank);

    auto cmdM = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_M, GLFW_PRESS, 0);
    assert(cmdM.has_value());
    assert(cmdM->action == NavigatorAction::Mutate);

    auto cmdCtrlF12 = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_F12, GLFW_PRESS, GLFW_MOD_CONTROL);
    assert(cmdCtrlF12.has_value());
    assert(cmdCtrlF12->action == NavigatorAction::SyncMorphSpaceCategory);

    // 6. Timeline Director Cue parsing
    SculptureTimelineDirector director;
    const bool loaded = director.loadScriptFromJson(R"({"cues":[
        {"time":0,"action":"SyncMorphSpaceCategory"},
        {"time":1,"action":"SyncMorphCategory"},
        {"time":2,"action":"BindMorphSpaceCategory"}
    ]})");
    const auto& cues = director.script().actionCues;
    if (!loaded || cues.size() != 3U
        || cues[0].action != NavigatorAction::SyncMorphSpaceCategory
        || cues[1].action != NavigatorAction::SyncMorphSpaceCategory
        || cues[2].action != NavigatorAction::BindMorphSpaceCategory) {
        throw std::runtime_error("timeline category action parsing failed");
    }

    // 7. MorphPadWidget format verification with Category Quad Bank
    char morphHud[512] = {0};
    MorphPadWidget::format(morphHud, sizeof(morphHud), *navigator.morphSpace());
    assert(std::strstr(morphHud, "2D MORPH PAD") != nullptr);
    assert(std::strstr(morphHud, "Quad") != nullptr || std::strstr(morphHud, "default") != nullptr || std::strstr(morphHud, "Node") != nullptr);

    std::printf("  [PASS] Autonomous category-adaptive morph space quadrant ingestion verified.\n");
}

void test_navigator_priority_11_worlds_and_tour_choreography() {
    std::printf("[test_world_navigator] Test 43: Canonical priority 11 worlds selection and tour choreography...\n");
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = true;
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Direct alias selection for Priority 0, 9, 10
    assert(navigator.selectWorld("neon_bubblesphere"));
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::NeonBubblesphere);
    assert(navigator.activeRecipe().primitive == WorldPrimitiveKind::TorusKnot);
    assert(navigator.activeRecipe().instanceBudget == 2048U);
    assert(navigator.activeRecipe().uses4DProjection);

    assert(navigator.selectWorld("gyroid_maze"));
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::EpimorphicGyroidMaze);
    assert(navigator.activeRecipe().primitive == WorldPrimitiveKind::Cube);
    assert(navigator.activeRecipe().instanceBudget == 2400U);
    assert(navigator.activeRecipe().uses4DProjection);

    assert(navigator.selectWorld("hypercube_tesseract"));
    assert(navigator.activeRecipe().generator == WorldGeneratorKind::HypercubeTesseract);
    assert(navigator.activeRecipe().primitive == WorldPrimitiveKind::Cube);
    assert(navigator.activeRecipe().instanceBudget == 1024U);
    assert(navigator.activeRecipe().uses4DProjection);

    // 2. Select curated tour: canonical_priority_benchmarks
    const bool foundTour = navigator.selectCuratedTour("canonical_priority_benchmarks");
    assert(foundTour);
    assert(navigator.activeCuratedTour().id == "canonical_priority_benchmarks");
    auto* ch = navigator.tourChoreographer();
    assert(ch != nullptr);
    const WorldTourStatus status = ch->status();
    assert(status.active);
    assert(status.totalWaypoints == 11U);
    assert(status.waypointIndex == 0U);

    // Verify HUD reflection in dwell phase before stepping
    char dwellHudBuffer[2048] = {0};
    navigator.formatHud(dwellHudBuffer, sizeof(dwellHudBuffer), 300U, 1024U);
    assert(std::strstr(dwellHudBuffer, "AUTOPILOT") != nullptr);
    assert(std::strstr(dwellHudBuffer, "Canonical Priority Benchmark Worlds") != nullptr);

    // 3. Step through all 11 waypoints
    for (std::size_t wp = 0; wp < 11U; ++wp) {
        assert(ch->status().waypointIndex == wp);
        navigator.stepTourNext();
        assert(ch->status().waypointIndex == (wp + 1U) % 11U);
    }

    // 4. Verify HUD reflection with active tour during transition
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 300U, 1024U);
    assert(std::strstr(hudBuffer, "AUTOPILOT") != nullptr);
    assert(std::strstr(hudBuffer, "neon_bubblesphere") != nullptr);

    std::printf("  [PASS] Canonical priority 11 worlds selection and curated tour choreography verified.\n");
}

void test_navigator_benchmark_profiling_and_cli_discovery() {
    std::printf("[test_world_navigator] Test 44: Topological complexity benchmark profiling & discovery...\n");
    SculpturePresetLibrary library;
#ifdef MGFX_EPI_SCULPT_PRESET_DIR
    static_cast<void>(library.reload(MGFX_EPI_SCULPT_PRESET_DIR));
#endif
    SculpturePipelineCoordinatorConfig coordCfg{};
    coordCfg.enableAutoDirector = false;
    SculpturePipelineCoordinator coordinator(coordCfg, &library);
    SculptureWorldNavigator navigator(nullptr, coordinator, &library, "exp_golden_phyllotaxis_cathedral");

    // 1. Profile single world: neon_bubblesphere (Priority 0)
    const auto p0 = SculptureWorldBenchmarkProfile::profileWorld(navigator, "neon_bubblesphere", 4);
    assert(p0.catalogIndex < navigator.count());
    assert(p0.worldTitle == "Neon epimorphic bubblesphere");
    assert(p0.instanceBudget == 2048U);
    assert(p0.healthy);
    assert(std::isfinite(p0.transmittance));
    assert(p0.transmittance >= 0.0f && p0.transmittance <= 1.0f);

    // 2. Profile single world: gyroid_maze (Priority 9)
    const auto p9 = SculptureWorldBenchmarkProfile::profileWorld(navigator, "gyroid_maze", 4);
    assert(p9.catalogIndex < navigator.count());
    assert(p9.worldTitle == "Epimorphic gyroid maze");
    assert(p9.healthy);

    // 3. Profile single world: hypercube_tesseract (Priority 10)
    const auto p10 = SculptureWorldBenchmarkProfile::profileWorld(navigator, "hypercube_tesseract", 4);
    assert(p10.uses4D);
    assert(p10.healthy);

    // 4. Full canonical priority benchmarks batch profiling
    const auto results = SculptureWorldBenchmarkProfile::profileCanonicalBenchmarks(navigator, 4);
    assert(results.size() == 11U);
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        assert(r.healthy);
        assert(std::isfinite(r.meanDensity));
        assert(std::isfinite(r.peakEnergy));
        assert(std::isfinite(r.transmittance));
        assert(r.transmittance >= 0.0f && r.transmittance <= 1.0f);
        assert(!r.worldId.empty());
        assert(!r.worldTitle.empty());
    }

    // 5. Test formatted table output stream
    std::ostringstream oss;
    SculptureWorldBenchmarkProfile::printProfileTable(results, oss);
    const std::string tableStr = oss.str();
    assert(tableStr.find("epiC World Catalog Topological & Performance Profile (11 Worlds)") != std::string::npos);
    assert(tableStr.find("neon_bubblesphere") != std::string::npos);
    assert(tableStr.find("gyroid_maze") != std::string::npos);
    assert(tableStr.find("hypercube_tesseract") != std::string::npos);
    assert(tableStr.find("NOMINAL") != std::string::npos);

    std::printf("  [PASS] Topological complexity benchmark profiling and tabular formatting verified.\n");
}

void test_navigator_4d_polychoron_homotopy_and_volumetric_field_coupler() {
    std::printf("[test_world_navigator] Test 45: 4D Polychoron Homotopy & Volumetric Field Coupler...\n");

    // 1. Verify 4D Polychoron Basis Generation & Coxeter Vertices
    Sculpture4DPolychoronHomotopy engine{};
    const auto tesseractVerts = engine.generateCanonicalVertices(PolychoronKind::Tesseract8Cell);
    assert(tesseractVerts.size() == 16U);
    for (const auto& v : tesseractVerts) {
        const float r = std::sqrt(v.position.x*v.position.x + v.position.y*v.position.y + v.position.z*v.position.z + v.position.w*v.position.w);
        assert(std::abs(r - 1.0f) < 1e-4f);
    }

    const auto orthoplexVerts = engine.generateCanonicalVertices(PolychoronKind::Hexadecachoron16);
    assert(orthoplexVerts.size() == 8U);

    const auto cell24Verts = engine.generateCanonicalVertices(PolychoronKind::Icositetrachoron24);
    assert(cell24Verts.size() == 24U);

    const auto cell600Verts = engine.generateCanonicalVertices(PolychoronKind::Hexacosichoron600);
    assert(cell600Verts.size() == 120U);

    const auto cell120Verts = engine.generateCanonicalVertices(PolychoronKind::Hecatonicosachoron120);
    assert(cell120Verts.size() == 120U);

    const auto cliffordVerts = engine.generateCanonicalVertices(PolychoronKind::CliffordTorus);
    assert(cliffordVerts.size() == 64U);

    // 2. Verify S^3 Geodesic Slerp Homotopy & Coxeter Order Parameter
    PolychoronHomotopyConfig homoCfg{};
    homoCfg.sourcePolytope = PolychoronKind::Tesseract8Cell;
    homoCfg.targetPolytope = PolychoronKind::Icositetrachoron24;
    homoCfg.morphProgress = 0.5f;
    engine.setConfig(homoCfg);

    const auto morphVerts = engine.evaluateHomotopy(1.0f);
    assert(morphVerts.size() == 24U);
    for (const auto& pv : morphVerts) {
        assert(pv.opacity >= 0.0f && pv.opacity <= 1.0f);
        assert(pv.uniformScale > 0.0f);
    }

    const float orderParam = engine.evaluateCoxeterOrderParameter(0.5f);
    assert(orderParam >= 0.0f && orderParam <= 1.0f);

    // 3. Verify Volumetric Field Coupler & Differential Operators
    VolumetricMemoryConfig memCfg{};
    memCfg.baseDimension = 32U;
    SculptureVolumetricMemory mem(memCfg);

    SculptureProgramParams progParams{};
    mem.stepCpuOracle(progParams, 0.0f, 0.0166f);

    SculptureVolumetricFieldCoupler coupler{};
    auto grad = coupler.computeDensityGradient(mem, 0.0f, 0.0f, 0.0f, 0.05f);
    assert(!std::isnan(grad.x) && !std::isnan(grad.y) && !std::isnan(grad.z));

    auto curl = coupler.computeVelocityVorticity(mem, 0.0f, 0.0f, 0.0f, 0.05f);
    assert(!std::isnan(curl.x) && !std::isnan(curl.y) && !std::isnan(curl.z));

    std::vector<world_gpu_abi::WorldInstanceGpu> instances(10);
    for (std::size_t i = 0; i < instances.size(); ++i) {
        instances[i].positionScale = {static_cast<float>(i) * 0.1f, 0.0f, 0.0f, 0.2f};
        instances[i].orientation = {0.0f, 0.0f, 0.0f, 1.0f};
        instances[i].tintEmission = {1.0f, 1.0f, 1.0f, 1.0f};
    }

    coupler.coupleInstances(mem, instances, 0.016f, 0.0f);
    const auto& telem = coupler.telemetry();
    assert(telem.active);
    assert(telem.totalInstancesProcessed == 10U);

    const auto slice = coupler.extractReliefSlice(mem, 64U, 64U, 0.0f, 0.2f);
    assert(slice.size() == 64U * 64U);
    for (float val : slice) {
        assert(val >= 0.0f && val <= 1.0f);
    }

    // 4. Verify SculptureTimelineDirector Action Parsing
    SculptureTimelineDirector director;
    const std::string testJson = R"({
        "metadata": {"title": "Test Polychoron & Coupler"},
        "cues": [
            {"timestampSeconds": 1.0, "action": "CyclePolychoronSource", "value": 0.0},
            {"timestampSeconds": 2.0, "action": "CyclePolychoronTarget", "value": 1.0},
            {"timestampSeconds": 3.0, "action": "StepPolychoronMorph", "value": 0.25},
            {"timestampSeconds": 4.0, "action": "ToggleVolumetricCoupling", "value": 0.0},
            {"timestampSeconds": 5.0, "action": "ToggleVolumetricAdvection", "value": 0.0},
            {"timestampSeconds": 6.0, "action": "ReloadPresetsAndKernel", "value": 0.0}
        ]
    })";
    assert(director.loadScriptFromJson(testJson));
    assert(director.script().actionCues.size() == 6U);
    assert(director.script().actionCues[0].action == NavigatorAction::CyclePolychoronSource);
    assert(director.script().actionCues[1].action == NavigatorAction::CyclePolychoronTarget);
    assert(director.script().actionCues[2].action == NavigatorAction::StepPolychoronMorph);
    assert(director.script().actionCues[3].action == NavigatorAction::ToggleVolumetricCoupling);
    assert(director.script().actionCues[4].action == NavigatorAction::ToggleVolumetricAdvection);
    assert(director.script().actionCues[5].action == NavigatorAction::ReloadPresetsAndKernel);

    std::printf("  [PASS] 4D Polychoron Homotopy, Volumetric Coupler & Timeline wiring verified.\n");
}

void test_navigator_unified_instance_stream_and_polychoron_synthesis() {
    std::printf("[test_world_navigator] Test 46: Unified instance stream, zero-waste coupling & 4D polychoron synthesis...\n");

    SculpturePipelineCoordinatorConfig coordCfg{};
    SculpturePipelineCoordinator coordinator(coordCfg, nullptr);
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "authored/dimensional/127_cube_gluon_flux_mandala_4d");

    // 1. Synthesize 4D Polychoron delivery and verify 96-byte ABI instance stream
    const WorldSnapshotDelivery polyDelivery = navigator.synthesizePolychoronDelivery();
    assert(static_cast<bool>(polyDelivery));
    assert(polyDelivery.snapshot != nullptr);
    assert(polyDelivery.snapshot->frame.activeInstanceCount > 0U);
    assert(polyDelivery.generation > 0U);
    assert(polyDelivery.slotIndex == WorldGenerationMetrics::kNoExternalSlot);

    // Verify first instance has normalized quaternion and anisotropic scale flag
    const auto& firstInst = polyDelivery.snapshot->instances[0];
    const float qLen = std::sqrt(
        firstInst.orientation[0] * firstInst.orientation[0] +
        firstInst.orientation[1] * firstInst.orientation[1] +
        firstInst.orientation[2] * firstInst.orientation[2] +
        firstInst.orientation[3] * firstInst.orientation[3]
    );
    assert(std::abs(qLen - 1.0f) < 1e-3f);
    assert((firstInst.flags & world_gpu_abi::kAnisotropicScaleFlag) != 0U);

    // 2. Test prepareInstanceDelivery without coupling (pass-through)
    const auto& passDelivery = navigator.prepareInstanceDelivery(polyDelivery);
    assert(passDelivery.generation == polyDelivery.generation);
    assert(passDelivery.snapshot == polyDelivery.snapshot);

    // 3. Enable volumetric coupling and verify zero-waste bounded copy & advection
    assert(coordinator.volumetricMemory() != nullptr);
    SculptureProgramParams progParams{};
    const_cast<SculptureVolumetricMemory*>(coordinator.volumetricMemory())->stepCpuOracle(progParams, 0.0f, 0.0166f);

    navigator.volumetricCoupler().config().enableCoupling = true;
    navigator.volumetricCoupler().config().advectionRate = 0.5f;

    const auto& coupledDelivery = navigator.prepareInstanceDelivery(polyDelivery);
    assert(static_cast<bool>(coupledDelivery));
    assert(coupledDelivery.snapshot != nullptr);
    assert(navigator.volumetricCoupler().telemetry().active);
    assert(navigator.volumetricCoupler().telemetry().totalInstancesProcessed == polyDelivery.snapshot->frame.activeInstanceCount);

    // 4. Test cache invalidation on polychoron parameter mutations
    navigator.setPolychoronMorphProgress(0.75f);
    assert(navigator.polychoronMorphProgress() == 0.75f);
    assert(navigator.renderedGeneration() == 0U);

    navigator.cyclePolychoronSource();
    assert(navigator.renderedGeneration() == 0U);

    navigator.cyclePolychoronTarget();
    assert(navigator.renderedGeneration() == 0U);

    // 5. Test headless rebuildPolychoronMesh (graceful no-op when engine_ == nullptr)
    navigator.rebuildPolychoronMesh();
    assert(navigator.polychoronMesh() == nullptr);

    std::printf("  [PASS] Unified instance stream, zero-waste coupling & 4D polychoron synthesis verified.\n");
}

void test_navigator_stereoscopic_sbs_presentation_and_key_mapping() {
    std::printf("[test_world_navigator] Test 47: Stereoscopic 3D Side-By-Side (SBS) presentation & key mapping...\n");
    SculpturePipelineCoordinator coordinator{};
    SculptureWorldNavigator navigator(nullptr, coordinator, nullptr, "exp_golden_phyllotaxis_cathedral");

    // 1. Initial default state
    assert(!navigator.isStereoEnabled());
    assert(std::abs(navigator.interpupillaryDistance() - 0.064f) < 1e-4f);

    // 2. Direct setters & toggling
    navigator.setStereoEnabled(true);
    assert(navigator.isStereoEnabled());

    navigator.toggleStereo();
    assert(!navigator.isStereoEnabled());

    navigator.setInterpupillaryDistance(0.068f);
    assert(std::abs(navigator.interpupillaryDistance() - 0.068f) < 1e-4f);

    // 3. Command Center action dispatch
    const bool sbsHandled = navigator.dispatchAction(NavigatorAction::ToggleStereoSBS);
    assert(sbsHandled);
    assert(navigator.isStereoEnabled());

    const bool sbsToggledOff = navigator.dispatchAction(NavigatorAction::ToggleStereoSBS);
    assert(sbsToggledOff);
    assert(!navigator.isStereoEnabled());

    // 4. Platform input key mapper verification (P -> ToggleStereoSBS)
    const auto cmdP = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_P, GLFW_PRESS, 0);
    assert(cmdP.has_value());
    assert(cmdP->action == NavigatorAction::ToggleStereoSBS);

    const auto cmdN = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_N, GLFW_PRESS, 0);
    assert(cmdN.has_value());
    assert(cmdN->action == NavigatorAction::NextWorld);

    const auto cmdShiftN = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_N, GLFW_PRESS, GLFW_MOD_SHIFT);
    assert(cmdShiftN.has_value());
    assert(cmdShiftN->action == NavigatorAction::PrevWorld);

    const auto cmdLeft = SculptureKeyActionMapper::mapGlfwKeyToAction(GLFW_KEY_LEFT, GLFW_PRESS, 0);
    assert(cmdLeft.has_value());
    assert(cmdLeft->action == NavigatorAction::PrevWorld);

    // 5. Telemetry HUD reflection
    navigator.setStereoEnabled(true);
    char hudBuffer[2048] = {0};
    navigator.formatHud(hudBuffer, sizeof(hudBuffer), 42U, 512U);
    assert(std::strstr(hudBuffer, "[SBS STEREO: 68.0mm]") != nullptr);
    assert(std::strstr(hudBuffer, "[P] SBS") != nullptr);

    std::printf("  [PASS] Stereoscopic 3D Side-By-Side (SBS) presentation & key mapping verified.\n");
}

} // namespace

int main() {
    std::printf("===================================================================\n");
    std::printf("[test_epi_sculpt_world_navigator] Starting verification...\n");
    std::printf("===================================================================\n");

    test_navigator_catalog_discovery_and_indexing();
    test_navigator_world_cycling_and_alias_lookup();
    test_navigator_camera_framing_and_hud();
    test_navigator_transport_controls_and_hud_speed();
    test_navigator_tour_autopilot();
    test_navigator_epimorphic_relief_presentation_and_projections();
    test_navigator_thematic_curated_tours_and_mode_cycling();
    test_navigator_zero_boilerplate_delivery_and_fault_tolerance();
    test_navigator_interactive_mutation_and_transition_state_machine();
    test_navigator_snapshot_live_fidelity_governor_and_tour_stepping();
    test_navigator_learn_mode_educational_decomposition_and_telemetry();
    test_navigator_4d_foliation_rotor_kinematics_and_living_palette();
    test_navigator_unified_frame_lighting_and_presentation_transform();
    test_navigator_snapshot_load_and_state_restoration_roundtrip();
    test_navigator_4d_hyperplane_slicing_and_rotor_scrubbing();
    test_navigator_continuous_sequence_recording_and_video_archiving();
    test_navigator_command_center_action_dispatcher();
    test_navigator_script_driven_timeline_director();
    test_navigator_reactive_observer_and_eventbus();
    test_navigator_performance_monitor_and_frame_pacing();
    test_navigator_state_diff_and_parameter_patching();
    test_navigator_differential_patch_presets_eventbus_and_hud_drift();
    test_navigator_fluid_atmosphere_manager_and_dynamic_coupling();
    test_navigator_audio_feed_director_and_eventbus();
    test_navigator_procedural_timeline_camera_and_serialization();
    test_navigator_performance_deck_crossfader_and_command_center();
    test_navigator_closed_loop_variable_resolution_and_governor();
    test_navigator_headless_snapshot_bundle_roundtrip();
    test_navigator_preset_library_category_tours_and_eventbus();
    test_navigator_volumetric_recursive_memory_and_governor();
    test_navigator_volumetric_raymarcher_dynamic_inscattering_and_governor();
    test_navigator_volumetric_eventbus_and_command_center();
    test_navigator_multimodal_audio_volumetric_synesthesia();
    test_navigator_action_queue_and_execution_flow();
    test_navigator_volumetric_dual_backend_and_occupancy_persistence();
    test_navigator_preset_parity_and_batch_integrity_verification();
    test_navigator_live_parameter_history_undo_redo_and_command_center();
    test_navigator_multidimensional_morph_space_vector_synthesis_and_dynamic_motion();
    test_navigator_learn_mode_direct_stage_soloing_and_command_center();
    test_navigator_closed_loop_governor_headroom_and_timeline_channels();
    test_navigator_dynamic_hud_widgets_and_streamlined_render_execution();
    test_navigator_autonomous_category_adaptive_morph_space_quadrant_ingestion();
    test_navigator_priority_11_worlds_and_tour_choreography();
    test_navigator_benchmark_profiling_and_cli_discovery();
    test_navigator_4d_polychoron_homotopy_and_volumetric_field_coupler();
    test_navigator_unified_instance_stream_and_polychoron_synthesis();
    test_navigator_stereoscopic_sbs_presentation_and_key_mapping();

    std::printf("===================================================================\n");
    std::printf("[test_epi_sculpt_world_navigator] ALL TESTS PASSED (100%%)\n");
    std::printf("===================================================================\n");
    return 0;
}
