#include "SculptureAudioResonance.h"
#include "SculpturePipeline.h"
#include "SculpturePipelineCoordinator.h"

#include <iostream>
#include <cassert>
#include <cmath>

using namespace epi_sculpt;

namespace {

void testHelmholtzModalEigenmodes() {
    std::cout << "[Test 1] 3D Helmholtz Cavity Modal Eigenmodes... ";

    AudioResonanceConfig cfg{};
    cfg.speedOfSound = 343.0f;
    SculptureAudioResonance resonance(cfg);

    SculptureBoundingVolume bounds{};
    bounds.minBounds = {-1.0f, -1.0f, -1.0f};
    bounds.maxBounds = { 1.0f,  1.0f,  1.0f};
    bounds.valid = true;

    auto modes = resonance.computeModalFrequencies(bounds);
    
    // For Lx = Ly = Lz = 2.0m:
    // f100 = 343 / (2 * 2) = 85.75 Hz
    // f110 = (343 / 2) * sqrt(1/4 + 1/4) = 121.2687 Hz
    assert(std::abs(modes[0] - 85.75f) < 1e-2f && "f100 must match 85.75 Hz");
    assert(std::abs(modes[1] - 85.75f) < 1e-2f && "f010 must match 85.75 Hz");
    assert(std::abs(modes[2] - 85.75f) < 1e-2f && "f001 must match 85.75 Hz");
    assert(std::abs(modes[3] - 121.2687f) < 1e-2f && "f110 must match 121.27 Hz");

    std::cout << "PASSED (f100=" << modes[0] << " Hz, f110=" << modes[3] << " Hz)\n";
}

void testAcousticPressureField() {
    std::cout << "[Test 2] Acoustic Standing Wave Pressure Field... ";

    SculptureAudioResonance resonance{};
    SculptureBoundingVolume bounds{};
    bounds.minBounds = {-2.0f, -2.0f, -2.0f};
    bounds.maxBounds = { 2.0f,  2.0f,  2.0f};
    bounds.valid = true;

    for (float x = -1.5f; x <= 1.5f; x += 1.0f) {
        for (float y = -1.5f; y <= 1.5f; y += 1.0f) {
            for (float z = -1.5f; z <= 1.5f; z += 1.0f) {
                float p = resonance.evaluatePressureAt(SculptureVec3{x, y, z}, bounds, 0.0f);
                assert(!std::isnan(p) && !std::isinf(p));
            }
        }
    }

    std::cout << "PASSED\n";
}

void testBioAdaptiveFeedbackDynamics() {
    std::cout << "[Test 3] Bio-Adaptive Q-Factor & Spectral Centroid... ";

    SculptureAudioResonance resonance{};
    SculptureBoundingVolume bounds{};
    bounds.valid = true;
    bounds.minBounds = {-1.0f, -1.0f, -1.0f};
    bounds.maxBounds = { 1.0f,  1.0f,  1.0f};

    AudioSignalContext audio{};
    audio.subBass = 0.8f;
    audio.bass = 0.6f;
    audio.mid = 0.3f;
    audio.treble = 0.9f;
    audio.spectralFlux = 0.5f;

    GeometricAudioFeatures geom{};
    geom.surfaceCurvature = 0.8f;
    geom.lyapunovIndex = 0.4f;

    resonance.step(audio, geom, bounds, 0.0f, 0.016f);
    const auto& metrics = resonance.metrics();

    assert(metrics.resonanceQFactor >= 4.0f && metrics.resonanceQFactor <= 32.0f);
    assert(metrics.bioAdaptiveDamping >= 0.01f && metrics.bioAdaptiveDamping <= 0.25f);
    assert(metrics.acousticEnergy > 0.0f);
    assert(metrics.spectralCentroidHz > 500.0f);

    std::cout << "PASSED (Q=" << metrics.resonanceQFactor << ", Centroid=" << metrics.spectralCentroidHz << " Hz)\n";
}

void testResonanceParameterModulation() {
    std::cout << "[Test 4] Resonant Parameter Modulation... ";

    SculptureAudioResonance resonance{};
    SculptureBoundingVolume bounds{};
    bounds.valid = true;
    bounds.minBounds = {-1.5f, -1.5f, -1.5f};
    bounds.maxBounds = { 1.5f,  1.5f,  1.5f};

    AudioSignalContext audio{};
    audio.subBass = 0.9f;
    audio.bass = 0.7f;
    audio.spectralFlux = 0.6f;

    GeometricAudioFeatures geom{};
    geom.surfaceCurvature = 1.0f;
    resonance.step(audio, geom, bounds, 0.0f, 0.016f);

    SculptureProgramParams params{};
    params.seedPulseFrequency = 0.2f;
    params.seedPulseAmplitude = 0.5f;
    params.filmThickness = 400.0f;

    resonance.applyResonanceModulation(params, 0.0f, 0.016f);

    assert(params.seedPulseFrequency > 0.02f);
    assert(params.seedPulseAmplitude >= 0.5f);
    assert(params.filmThickness >= 100.0f && params.filmThickness <= 1200.0f);

    std::cout << "PASSED (PulseFreq=" << params.seedPulseFrequency << ", Film=" << params.filmThickness << " nm)\n";
}

void testPipelineResonanceIntegration() {
    std::cout << "[Test 5] SculpturePipeline Closed-Loop Integration via Coordinator... ";

    SculpturePipeline pipeline{};
    SculpturePipelineCoordinator coordinator;
    
    coordinator.setAudioResonanceEnabled(true);
    
    AudioSignalContext audio{};
    audio.bass = 0.8f;
    audio.mid = 0.5f;
    audio.treble = 0.3f;
    audio.spectralFlux = 0.4f;
    coordinator.setAudioContext(audio);

    (void)coordinator.executeCoordinatedTick(pipeline, 0.016f);

    const auto& resonanceMetrics = coordinator.audioResonance().metrics();
    assert(resonanceMetrics.modalFrequenciesHz[0] > 0.0f);
    assert(resonanceMetrics.acousticEnergy >= 0.0f);

    std::cout << "PASSED (Cavity f0=" << resonanceMetrics.modalFrequenciesHz[0] << " Hz)\n";
}

void testKuramotoPhaseSynchronization() {
    std::cout << "[Test 6] 8-Node Kuramoto Coupled Oscillator Lattice... ";

    SculptureAudioResonance resonance{};
    SculptureBoundingVolume bounds{};
    bounds.valid = true;
    bounds.minBounds = {-1.0f, -1.0f, -1.0f};
    bounds.maxBounds = { 1.0f,  1.0f,  1.0f};

    AudioSignalContext audio{};
    audio.subBass = 0.9f;
    audio.bass = 0.8f;
    audio.mid = 0.7f;
    audio.spectralFlux = 0.6f;

    GeometricAudioFeatures geom{};
    geom.surfaceCurvature = 0.8f;
    geom.lyapunovIndex = 0.3f;

    for (int frame = 0; frame < 60; ++frame) {
        resonance.step(audio, geom, bounds, static_cast<float>(frame) * 0.016f, 0.016f);
    }

    const auto& metrics = resonance.metrics();
    assert(metrics.kuramotoOrderR >= 0.0f && metrics.kuramotoOrderR <= 1.0f && "Order parameter R must be in [0, 1]");
    assert(std::isfinite(metrics.kuramotoMeanPhase) && "Mean phase psi must be finite");
    assert(metrics.spectralEntrainment >= 0.0f && "Spectral entrainment must be non-negative");

    std::cout << "PASSED (Order R=" << metrics.kuramotoOrderR << ", Phase psi=" << metrics.kuramotoMeanPhase << " rad, Entrainment=" << metrics.spectralEntrainment << ")\n";
}

void testModulationMatrixKuramotoRouting() {
    std::cout << "[Test 7] Modulation Matrix Kuramoto Routing Link... ";

    SculptureModulationEngine modEngine{};
    assert(modEngine.parseAndAddRoute("kuramotoOrder -> topologyBlend * 0.5 + 0.1"));
    assert(modEngine.parseAndAddRoute("kuramotoPhase -> hueRotation * 0.2"));
    assert(modEngine.parseAndAddRoute("resonance:energy -> filmThickness * 50.0"));

    SculptureProgramParams params{};
    params.topologyBlend = 0.2f;
    params.hueRotation = 0.0f;
    params.filmThickness = 300.0f;

    AudioResonanceMetrics resMetrics{};
    resMetrics.kuramotoOrderR = 0.8f;
    resMetrics.kuramotoMeanPhase = 1.57f;
    resMetrics.acousticEnergy = 2.0f;

    ModulationSourceContext ctx{};
    ctx.resonance = &resMetrics;
    ctx.timeSeconds = 1.0f;

    modEngine.updateAndApplyWithContext(params, ctx, 0.016f);

    assert(params.topologyBlend > 0.2f && "topologyBlend must be modulated by kuramotoOrder");
    assert(params.hueRotation > 0.0f && "hueRotation must be modulated by kuramotoPhase");
    assert(params.filmThickness > 300.0f && "filmThickness must be modulated by resonance:energy");

    std::cout << "PASSED (topologyBlend=" << params.topologyBlend << ", film=" << params.filmThickness << " nm)\n";
}

} // namespace

int main() {
    std::cout << "=== Running Sculpture Audio Resonance Test Suite ===\n";
    testHelmholtzModalEigenmodes();
    testAcousticPressureField();
    testBioAdaptiveFeedbackDynamics();
    testResonanceParameterModulation();
    testPipelineResonanceIntegration();
    testKuramotoPhaseSynchronization();
    testModulationMatrixKuramotoRouting();
    std::cout << "=== ALL AUDIO RESONANCE TESTS PASSED (100%) ===\n";
    return 0;
}
