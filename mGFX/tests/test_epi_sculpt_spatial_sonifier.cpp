#include "SculptureSpatialSonifier.h"
#include "SculpturePresets.h"
#include "SculptureProgram.h"

#include <cstdio>
#include <cmath>
#include <vector>
#include <numeric>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[SpatialSonifier] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Geometric Feature Extraction from Snapshot
    // -------------------------------------------------------------------------
    {
        SculptureProgram prog(sculpturePresets()[15].params); // Chaos Nexus
        const auto snap = prog.evaluate(0.5f, 0.5f);

        auto feat = SculptureSpatialSonifier::extractFeatures(snap);
        if (feat.activeCount == 0) {
            return fail("Feature extraction returned 0 active sample count");
        }
        if (!std::isfinite(feat.centroid.x) || !std::isfinite(feat.centroid.y) || !std::isfinite(feat.centroid.z)) {
            return fail("Centroid contains non-finite coordinates");
        }
        if (feat.radiusOfGyration <= 0.0f || !std::isfinite(feat.radiusOfGyration)) {
            return fail("Radius of gyration <= 0 or non-finite");
        }
        if (feat.lyapunovIndex < 0.0f || !std::isfinite(feat.lyapunovIndex)) {
            return fail("Lyapunov index < 0 or non-finite");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Real-Time Stereo Sample Block Generation & Value Bounds
    // -------------------------------------------------------------------------
    {
        SculptureSpatialSonifier sonifier;
        SculptureProgram prog(sculpturePresets()[0].params);
        auto snap = prog.evaluate(0.2f, 0.4f);
        auto feat = SculptureSpatialSonifier::extractFeatures(snap);
        sonifier.updateFeatures(feat);

        const std::size_t frameCount = 1024;
        std::vector<float> stereoBuffer(frameCount * 2, 0.0f);
        sonifier.generateAudioBlock(stereoBuffer.data(), frameCount, 48000);

        float maxLeft = 0.0f, maxRight = 0.0f;
        for (std::size_t i = 0; i < frameCount; ++i) {
            float l = stereoBuffer[i * 2 + 0];
            float r = stereoBuffer[i * 2 + 1];

            if (!std::isfinite(l) || !std::isfinite(r)) {
                return fail("Generated audio block contains non-finite sample value");
            }
            if (std::abs(l) > 1.0f || std::abs(r) > 1.0f) {
                return fail("Generated audio sample exceeds normalized [-1.0, 1.0] range");
            }
            maxLeft = std::max(maxLeft, std::abs(l));
            maxRight = std::max(maxRight, std::abs(r));
        }

        if (maxLeft < 1e-4f || maxRight < 1e-4f) {
            return fail("Generated audio block is silent (all zero samples)");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Binaural Spatial Panning & Energy Directivity
    // -------------------------------------------------------------------------
    {
        SculptureSpatialSonifier sonifier;

        // Simulate geometry on the extreme left: Centroid = (-2.0, 0.0, 0.0)
        GeometricAudioFeatures leftFeat{};
        leftFeat.activeCount = 100;
        leftFeat.centroid = {-2.0f, 0.0f, 0.0f};
        leftFeat.radiusOfGyration = 1.0f;
        leftFeat.lyapunovIndex = 0.5f;
        leftFeat.spectralEnergy = 0.5f;

        // Process a few blocks to allow smooth panning interpolation
        std::vector<float> leftBuffer(512 * 2, 0.0f);
        for (int b = 0; b < 10; ++b) {
            sonifier.updateFeatures(leftFeat);
            sonifier.generateAudioBlock(leftBuffer.data(), 512, 48000);
        }

        float energyL = 0.0f, energyR = 0.0f;
        for (std::size_t i = 0; i < 512; ++i) {
            energyL += leftBuffer[i * 2 + 0] * leftBuffer[i * 2 + 0];
            energyR += leftBuffer[i * 2 + 1] * leftBuffer[i * 2 + 1];
        }

        if (energyL <= energyR) {
            return fail("Binaural panner failed: left-panned geometry has less energy in left channel");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Feature Extraction from Isosurface Polygon Mesh
    // -------------------------------------------------------------------------
    {
        IsosurfaceMesh testMesh;
        testMesh.vertices.push_back({.position = {1.0f, 0.0f, 0.0f}, .normal = {1.0f, 0.0f, 0.0f}});
        testMesh.vertices.push_back({.position = {-1.0f, 0.0f, 0.0f}, .normal = {-1.0f, 0.0f, 0.0f}});
        testMesh.vertices.push_back({.position = {0.0f, 1.0f, 0.0f}, .normal = {0.0f, 1.0f, 0.0f}});

        auto meshFeat = SculptureSpatialSonifier::extractFeaturesFromMesh(testMesh);
        if (meshFeat.activeCount != 3) {
            return fail("extractFeaturesFromMesh active count != 3");
        }
        if (meshFeat.radiusOfGyration <= 0.0f) {
            return fail("extractFeaturesFromMesh radiusOfGyration <= 0");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Octonionic Harmonic Cluster Synthesis & Parameter Modulations
    // -------------------------------------------------------------------------
    {
        SonifierVoiceConfig octConfig{};
        octConfig.enableWaveguide = false;
        octConfig.enableFM = false;
        octConfig.enableModal = false;
        octConfig.enableOctonionicCluster = true;
        octConfig.octonionicClusterGain = 0.5f;
        octConfig.basePitchHz = 220.0f; // A3

        SculptureSpatialSonifier sonifier(octConfig);
        GeometricAudioFeatures octFeat{};
        octFeat.activeCount = 100;
        octFeat.centroid = {0.0f, 1.0f, 0.0f};
        octFeat.radiusOfGyration = 1.2f;
        octFeat.lyapunovIndex = 0.8f;
        octFeat.spectralEnergy = 0.7f;
        for (std::size_t k = 0; k < 8; ++k) {
            octFeat.octonionicMoments[k] = 0.2f + 0.1f * static_cast<float>(k);
        }

        sonifier.updateFeatures(octFeat);

        const std::size_t frameCount = 1024;
        std::vector<float> octBuffer(frameCount * 2, 0.0f);
        sonifier.generateAudioBlock(octBuffer.data(), frameCount, 48000);

        float maxAmp = 0.0f;
        for (std::size_t i = 0; i < frameCount; ++i) {
            maxAmp = std::max(maxAmp, std::abs(octBuffer[i * 2 + 0]));
        }

        if (maxAmp < 1e-3f) {
            return fail("Test 5: Octonionic harmonic cluster produced silent output");
        }
    }

    // -------------------------------------------------------------------------
    // Test 6: 4-Band Spectral Energy Extraction & Synesthetic Visual Modulation
    // -------------------------------------------------------------------------
    {
        SculptureSpatialSonifier sonifier;
        SculptureProgram prog(sculpturePresets()[5].params);
        auto snap = prog.evaluate(1.0f, 0.5f);
        auto feat = SculptureSpatialSonifier::extractFeatures(snap);
        sonifier.updateFeatures(feat);

        const std::size_t frameCount = 2048;
        std::vector<float> stereoBuffer(frameCount * 2, 0.0f);
        sonifier.generateAudioBlock(stereoBuffer.data(), frameCount, 48000);

        const auto bands = sonifier.currentSpectralBands();
        for (int b = 0; b < 4; ++b) {
            if (!std::isfinite(bands[b])) {
                return fail("Test 6: Non-finite spectral band energy");
            }
            if (bands[b] < 0.0f || bands[b] > 1.0f) {
                return fail("Test 6: Spectral band energy out of [0.0, 1.0] range");
            }
        }

        const float totalEnergy = bands[0] + bands[1] + bands[2] + bands[3];
        if (totalEnergy < 1e-4f) {
            return fail("Test 6: Spectral energy bands are all zero");
        }
    }

    std::printf("[SpatialSonifier] All checks PASSED (Waveguide, FM, Modals, Octonionic Harmonics, ITD & 4-Band Spectral Feedback).\n");
    return 0;
}
