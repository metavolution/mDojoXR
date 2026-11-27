#include "SculptureMorphChoreographer.h"
#include "SculpturePipeline.h"
#include "SculpturePipelineCoordinator.h"
#include "SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

void test_polar_hue_geodesic_interpolation() {
    std::cout << "[TestMorphChoreographer] Testing shortest-arc polar hue interpolation..." << std::endl;

    // Test across 0.0 / 1.0 seam: hueA = 0.95, hueB = 0.05 -> delta should be +0.10, midpoint should be 0.0
    const float delta = epi_sculpt::SculptureMorphChoreographer::shortestAngleDelta(0.95f, 0.05f);
    assert(std::abs(delta - 0.10f) < 1e-5f);

    const float midHue = epi_sculpt::SculptureMorphChoreographer::interpolateHue(0.95f, 0.05f, 0.5f);
    assert(std::abs(midHue - 0.0f) < 1e-5f || std::abs(midHue - 1.0f) < 1e-5f);

    // Opposite direction: hueA = 0.05, hueB = 0.95 -> delta should be -0.10
    const float deltaRev = epi_sculpt::SculptureMorphChoreographer::shortestAngleDelta(0.05f, 0.95f);
    assert(std::abs(deltaRev - (-0.10f)) < 1e-5f);

    std::cout << "  [PASS] Shortest-arc polar hue angle interpolation verified." << std::endl;
}

void test_topological_homotopy_morph() {
    std::cout << "[TestMorphChoreographer] Testing topological homotopy parameter interpolation..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    assert(presets.size() >= 2);

    const auto& presetA = presets[0];
    const auto& presetB = presets[1];

    // Endpoint A at t = 0
    auto params0 = epi_sculpt::SculptureMorphChoreographer::interpolateParams(presetA.params, presetB.params, 0.0f);
    assert(params0.inner == presetA.params.inner);
    assert(std::abs(params0.pre.scaleReal - presetA.params.pre.scaleReal) < 1e-5f);

    // Midpoint at t = 0.5
    auto paramsMid = epi_sculpt::SculptureMorphChoreographer::interpolateParams(presetA.params, presetB.params, 0.5f);
    assert(paramsMid.topologyBlend >= 0.5f); // Continuous blend active

    // Endpoint B at t = 1
    auto params1 = epi_sculpt::SculptureMorphChoreographer::interpolateParams(presetA.params, presetB.params, 1.0f);
    assert(params1.inner == presetB.params.inner);
    assert(std::abs(params1.pre.scaleReal - presetB.params.pre.scaleReal) < 1e-5f);

    std::cout << "  [PASS] Topological homotopy and endpoint invariants verified." << std::endl;
}

void test_multi_curve_easing_and_transitions() {
    std::cout << "[TestMorphChoreographer] Testing multi-curve easing functions..." << std::endl;

    epi_sculpt::SculptureMorphChoreographer choreo;

    epi_sculpt::SculptureProgramParams pA{};
    pA.pre.scaleReal = 1.0f;
    epi_sculpt::SculptureProgramParams pB{};
    pB.pre.scaleReal = 2.0f;

    choreo.setSource(pA);
    choreo.setTarget(pB, 1.0f, epi_sculpt::MorphEasing::Sinusoidal);

    assert(choreo.isActive());
    assert(choreo.progress() == 0.0f);

    // Step halfway (0.5s)
    for (int frame = 0; frame < 30; ++frame) {
        choreo.update(0.01667f);
    }

    assert(choreo.progress() > 0.4f && choreo.progress() < 0.6f);
    assert(choreo.currentParams().pre.scaleReal > 1.4f && choreo.currentParams().pre.scaleReal < 1.6f);

    // Step remaining halfway
    for (int frame = 0; frame < 35; ++frame) {
        choreo.update(0.01667f);
    }

    assert(!choreo.isActive());
    assert(choreo.progress() == 1.0f);
    assert(std::abs(choreo.currentParams().pre.scaleReal - 2.0f) < 1e-5f);

    std::cout << "  [PASS] Easing convergence verified." << std::endl;
}

void test_pipeline_morph_integration() {
    std::cout << "[TestMorphChoreographer] Testing SculpturePipeline dynamic morph execution via Coordinator..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    epi_sculpt::SculpturePipeline pipeline(presets[0].params);
    epi_sculpt::SculpturePipelineCoordinator coordinator;

    // Trigger morph transition to preset 1
    coordinator.setTargetPreset(presets[1], 1.0f, epi_sculpt::MorphEasing::Smoothstep);

    assert(coordinator.choreographer().isActive());

    // Execute 30 frames (~0.5s)
    for (int i = 0; i < 30; ++i) {
        (void)coordinator.executeCoordinatedTick(pipeline, 0.016f);
    }

    assert(coordinator.choreographer().progress() > 0.1f && coordinator.choreographer().progress() < 0.9f);
    assert(pipeline.stats().activeInstances > 0);

    std::cout << "  [PASS] Pipeline morph execution integrated cleanly." << std::endl;
}

void test_playlist_automation_sequencer() {
    std::cout << "[TestMorphChoreographer] Testing automated playlist sequencer..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    epi_sculpt::SculptureMorphChoreographer choreo;

    choreo.addPlaylistPreset(presets[0], 0.1f, 0.1f);
    choreo.addPlaylistPreset(presets[1], 0.1f, 0.1f);
    choreo.startPlaylist(true);

    assert(choreo.isPlaylistActive());
    assert(choreo.playlistIndex() == 0);

    // Advance 0.25 seconds (transition 0.1s + dwell 0.1s -> triggers transition to index 1)
    for (int i = 0; i < 25; ++i) {
        choreo.update(0.01f);
    }

    assert(choreo.playlistIndex() == 1);
    std::cout << "  [PASS] Playlist sequencer advanced automatically." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - SCULPTURE MORPH CHOREOGRAPHER VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_polar_hue_geodesic_interpolation();
    test_topological_homotopy_morph();
    test_multi_curve_easing_and_transitions();
    test_pipeline_morph_integration();
    test_playlist_automation_sequencer();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL MORPH CHOREOGRAPHER CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
