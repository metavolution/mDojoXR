#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../3dEpiSculpTMorph/SculptureSerializer.h"
#include "../3dEpiSculpTMorph/SculptureStateRecorder.h"
#include "../3dEpiSculpTMorph/SculptureParameterRegistry.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <filesystem>
#include <fstream>

using namespace epi_sculpt;

namespace {

void assertFloatEqual(float actual, float expected, float eps, const std::string& name) {
    if (std::abs(actual - expected) > eps) {
        std::cerr << "[FAIL] Field mismatch for " << name 
                  << ": expected " << expected << ", got " << actual 
                  << " (diff = " << std::abs(actual - expected) << ")\n";
        assert(false);
    }
}

void assertAffineEqual(const ComplexAffine& actual, const ComplexAffine& expected,
                       const std::string& name) {
    assertFloatEqual(actual.scaleReal, expected.scaleReal, 1e-5f, name + ".scaleReal");
    assertFloatEqual(actual.scaleImag, expected.scaleImag, 1e-5f, name + ".scaleImag");
    assertFloatEqual(actual.offsetReal, expected.offsetReal, 1e-5f, name + ".offsetReal");
    assertFloatEqual(actual.offsetImag, expected.offsetImag, 1e-5f, name + ".offsetImag");
}

// This comparison is intentionally independent of SculptureParameterRegistry.
// Adding a program field without adding it here and to the codec should be a
// visible review decision, not a silent default-valued round trip.
void assertParamsEqual(const SculptureProgramParams& actual,
                       const SculptureProgramParams& expected) {
    assertAffineEqual(actual.pre, expected.pre, "pre");
    assertAffineEqual(actual.post, expected.post, "post");
    assert(actual.inner == expected.inner);
    assert(actual.innerB == expected.innerB);
    assert(actual.reduction == expected.reduction);
    assert(actual.seedType == expected.seedType);
    assert(actual.seedTypeB == expected.seedTypeB);
    assert(actual.colorEffect == expected.colorEffect);
    assert(actual.feedbackIterations == expected.feedbackIterations);
    assert(actual.enable4D == expected.enable4D);
    assert(actual.outputMode == expected.outputMode);
    assert(actual.outputModeB == expected.outputModeB);
    assert(actual.auxiliaryResolutionScale == expected.auxiliaryResolutionScale);
    assert(actual.temporalReset == expected.temporalReset);
    assert(actual.stageMask == expected.stageMask);

    assertFloatEqual(actual.patternSpeed, expected.patternSpeed, 1e-5f, "patternSpeed");
    assertFloatEqual(actual.latentW, expected.latentW, 1e-5f, "latentW");
    assertFloatEqual(actual.topologyBlend, expected.topologyBlend, 1e-5f, "topologyBlend");
    assertFloatEqual(actual.seedWidth, expected.seedWidth, 1e-5f, "seedWidth");
    assertFloatEqual(actual.seedAlpha, expected.seedAlpha, 1e-5f, "seedAlpha");
    assertFloatEqual(actual.seedBaseline, expected.seedBaseline, 1e-5f, "seedBaseline");
    assertFloatEqual(actual.seedPulseFrequency, expected.seedPulseFrequency, 1e-5f, "seedPulseFrequency");
    assertFloatEqual(actual.seedPulseAmplitude, expected.seedPulseAmplitude, 1e-5f, "seedPulseAmplitude");
    assertFloatEqual(actual.hueRotation, expected.hueRotation, 1e-5f, "hueRotation");
    assertFloatEqual(actual.hueSpeed, expected.hueSpeed, 1e-5f, "hueSpeed");
    assertFloatEqual(actual.worldScale, expected.worldScale, 1e-5f, "worldScale");
    assertFloatEqual(actual.radiusScale, expected.radiusScale, 1e-5f, "radiusScale");
    assertFloatEqual(actual.chromaBreath, expected.chromaBreath, 1e-5f, "chromaBreath");
    assertFloatEqual(actual.lumaDrift, expected.lumaDrift, 1e-5f, "lumaDrift");
    assertFloatEqual(actual.paletteBlend, expected.paletteBlend, 1e-5f, "paletteBlend");
    assertFloatEqual(actual.volumetricDensityScale, expected.volumetricDensityScale, 1e-5f, "volumetricDensityScale");
    assertFloatEqual(actual.fogAnisotropy, expected.fogAnisotropy, 1e-5f, "fogAnisotropy");
    assertFloatEqual(actual.advectionSpeed, expected.advectionSpeed, 1e-5f, "advectionSpeed");
    assertFloatEqual(actual.curlStrength, expected.curlStrength, 1e-5f, "curlStrength");
    assertFloatEqual(actual.trailDecay, expected.trailDecay, 1e-5f, "trailDecay");
    assertFloatEqual(actual.kineticViscosity, expected.kineticViscosity, 1e-5f, "kineticViscosity");
    assertFloatEqual(actual.filmThickness, expected.filmThickness, 1e-5f, "filmThickness");
    assertFloatEqual(actual.filmIOR, expected.filmIOR, 1e-5f, "filmIOR");
    assertFloatEqual(actual.temporalFeedbackBlend, expected.temporalFeedbackBlend, 1e-5f, "temporalFeedbackBlend");
    assertFloatEqual(actual.temporalFade, expected.temporalFade, 1e-5f, "temporalFade");
    assertFloatEqual(actual.temporalFixedDelta, expected.temporalFixedDelta, 1e-5f, "temporalFixedDelta");
    for (std::size_t i = 0; i < actual.audioSpectrum.size(); ++i) {
        assertFloatEqual(actual.audioSpectrum[i], expected.audioSpectrum[i], 1e-5f,
                         "audioSpectrum[" + std::to_string(i) + "]");
    }
}

std::string replaceValue(std::string payload, const std::string& key,
                         const std::string& replacement) {
    const std::string prefix = key + "=";
    const std::size_t begin = payload.find(prefix);
    assert(begin != std::string::npos);
    const std::size_t valueBegin = begin + prefix.size();
    const std::size_t end = payload.find('\n', valueBegin);
    payload.replace(valueBegin, end - valueBegin, replacement);
    return payload;
}

} // namespace

int main() {
    std::cout << "[TestEpiSculptSnapshotPersistence] Starting snapshot serialization & archiving verification...\n";

    // Rapid live captures must never overwrite a paired PNG/.epimode archive.
    const SnapshotPaths rapidCaptureA = SculptureStateRecorder::generatePaths("snapshots/test_run");
    const SnapshotPaths rapidCaptureB = SculptureStateRecorder::generatePaths("snapshots/test_run");
    assert(rapidCaptureA.timestamp != rapidCaptureB.timestamp);
    assert(rapidCaptureA.pngPath != rapidCaptureB.pngPath);
    assert(rapidCaptureA.epimodePath != rapidCaptureB.epimodePath);
    assert(rapidCaptureA.pngPath.substr(0, rapidCaptureA.pngPath.size() - 4U)
           == rapidCaptureA.epimodePath.substr(0, rapidCaptureA.epimodePath.size() - 8U));

    // 1. Construct comprehensive test parameters with non-default values
    SculptureProgramParams originalParams{};
    originalParams.pre = ComplexAffine{1.25f, -0.15f, 0.05f, -0.02f};
    originalParams.post = ComplexAffine{0.85f, 0.04f, 0.01f, -0.03f};
    originalParams.inner = InnerMap::Sinh;
    originalParams.innerB = InnerMap::Square;
    originalParams.reduction = ReductionMode::Grid;
    originalParams.seedType = SeedType::WaveRing;
    originalParams.seedTypeB = SeedType::Hopf;
    originalParams.colorEffect = ColorEffectType::ThermalHologram;
    originalParams.feedbackIterations = 5;
    originalParams.patternSpeed = 0.12f;
    originalParams.latentW = 1.45f;
    originalParams.topologyBlend = 0.65f;
    originalParams.enable4D = 1;
    originalParams.outputMode = 1;
    originalParams.outputModeB = 1;
    originalParams.seedWidth = 0.88f;
    originalParams.seedAlpha = 0.42f;
    originalParams.seedBaseline = 0.08f;
    originalParams.seedPulseFrequency = 0.33f;
    originalParams.seedPulseAmplitude = 0.55f;
    originalParams.hueRotation = 0.22f;
    originalParams.hueSpeed = 0.08f;
    originalParams.worldScale = 1.35f;
    originalParams.radiusScale = 0.92f;
    originalParams.chromaBreath = 0.38f;
    originalParams.lumaDrift = 0.19f;
    originalParams.paletteBlend = 0.47f;
    originalParams.audioSpectrum = {0.92f, 0.48f, 0.26f, 0.81f};
    originalParams.volumetricDensityScale = 0.73f;
    originalParams.fogAnisotropy = 0.31f;
    originalParams.auxiliaryResolutionScale = StageResolutionScale::Quarter;
    originalParams.advectionSpeed = 0.27f;
    originalParams.curlStrength = 0.44f;
    originalParams.trailDecay = 0.83f;
    originalParams.kineticViscosity = 0.16f;
    originalParams.filmThickness = 777.0f;
    originalParams.filmIOR = 1.61f;
    originalParams.temporalFeedbackBlend = 0.75f;
    originalParams.temporalFade = 0.91f;
    originalParams.temporalFixedDelta = 0.02f;
    originalParams.temporalReset = false;
    originalParams.stageMask = 0x053F; // evalStage = 5 (Orbital Energy), full 6-stage active

    SculptureWorldMode originalMode{
        .version = SculptureWorldMode::kCurrentVersion,
        .state = SculptureWorldState{
            .version = 1,
            .time = 42.5f,
            .morph = 0.85f,
            .cameraAngle = 1.57f,
        },
        .presetName = "Hyperbolic-Resonance",
        .params = originalParams,
        .routingMap = {
            "audioBass->preScale:1.5",
            "audioFlux->seedPulseAmplitude:0.8",
            "latentLFO->latentW:1.2",
            "audioMid->hueRotation:2.0"
        }
    };
    originalMode.presentationTuning.hasTuning = true;
    originalMode.presentationTuning.fogDensity = 0.05f;
    originalMode.presentationTuning.emissionThreshold = 0.8f;
    originalMode.presentationTuning.emissionMultiplier = 2.0f;
    originalMode.compactGeneration = 1042U;
    originalMode.worldGeneration = 88U;
    originalMode.implicitGeneration = 19U;
    originalMode.selectedImplicitGeneration = 21U;
    originalMode.selectedImplicitProductionReceiptSequence = 9001U;

    // The runtime capture queue must preserve the already-resolved state as a
    // single value object, including its version, rather than reconstructing
    // it from separate time/morph/camera scalar arguments.
    const SculptureWorldState resolvedState{
        .version = 23,
        .time = -7.25f,
        .morph = 0.17f,
        .cameraAngle = 5.75f,
    };
    const SculptureWorldMode captureMode = SculptureStateRecorder::makeCaptureWorldMode(
        resolvedState,
        "Resolved-Override",
        originalParams,
        {"override->cameraAngle:1.0"});
    assert(captureMode.state.version == resolvedState.version);
    assertFloatEqual(captureMode.state.time, resolvedState.time, 1e-5f, "capture state.time");
    assertFloatEqual(captureMode.state.morph, resolvedState.morph, 1e-5f, "capture state.morph");
    assertFloatEqual(captureMode.state.cameraAngle, resolvedState.cameraAngle, 1e-5f, "capture state.cameraAngle");
    assert(captureMode.presetName == "Resolved-Override");
    const std::vector<std::string> expectedCaptureRouting{"override->cameraAngle:1.0"};
    assert(captureMode.routingMap == expectedCaptureRouting);

    const auto captureRoundTrip = SculptureSerializer::deserializeWorldMode(
        SculptureSerializer::serializeWorldMode(captureMode));
    assert(captureRoundTrip.has_value());
    assert(captureRoundTrip->state.version == resolvedState.version);
    assertFloatEqual(captureRoundTrip->state.time, resolvedState.time, 1e-5f,
                     "round-tripped capture state.time");
    assertFloatEqual(captureRoundTrip->state.morph, resolvedState.morph, 1e-5f,
                     "round-tripped capture state.morph");
    assertFloatEqual(captureRoundTrip->state.cameraAngle, resolvedState.cameraAngle, 1e-5f,
                     "round-tripped capture state.cameraAngle");
    assert(captureRoundTrip->presetName == "Resolved-Override");
    assert(captureRoundTrip->routingMap == expectedCaptureRouting);

    // -------------------------------------------------------------------------
    // Test 1: In-Memory Serialization & Deserialization Fidelity
    // -------------------------------------------------------------------------
    {
        std::string serialized = SculptureSerializer::serializeWorldMode(originalMode);
        assert(!serialized.empty() && "Serialized payload must not be empty");

        auto deserializedOpt = SculptureSerializer::deserializeWorldMode(serialized);
        assert(deserializedOpt.has_value() && "WorldMode deserialization must succeed");

        const auto& d = *deserializedOpt;
        assertParamsEqual(d.params, originalParams);
        assert(d.presetName == originalMode.presetName && "Preset name mismatch");
        assertFloatEqual(d.state.time, originalMode.state.time, 1e-5f, "state.time");
        assertFloatEqual(d.state.morph, originalMode.state.morph, 1e-5f, "state.morph");
        assertFloatEqual(d.state.cameraAngle, originalMode.state.cameraAngle, 1e-5f, "state.cameraAngle");
        assert(d.presentationTuning.hasTuning == originalMode.presentationTuning.hasTuning);
        if (d.presentationTuning.hasTuning) {
            assertFloatEqual(d.presentationTuning.fogDensity, originalMode.presentationTuning.fogDensity, 1e-5f, "fogDensity");
            assertFloatEqual(d.presentationTuning.emissionThreshold, originalMode.presentationTuning.emissionThreshold, 1e-5f, "emissionThreshold");
            assertFloatEqual(d.presentationTuning.emissionMultiplier, originalMode.presentationTuning.emissionMultiplier, 1e-5f, "emissionMultiplier");
        }
        assert(d.compactGeneration == originalMode.compactGeneration && "compactGeneration mismatch");
        assert(d.worldGeneration == originalMode.worldGeneration && "worldGeneration mismatch");
        assert(d.implicitGeneration == originalMode.implicitGeneration && "implicitGeneration mismatch");
        assert(d.selectedImplicitGeneration == originalMode.selectedImplicitGeneration
            && "selectedImplicitGeneration mismatch");
        assert(d.selectedImplicitProductionReceiptSequence
            == originalMode.selectedImplicitProductionReceiptSequence
            && "selectedImplicitProductionReceiptSequence mismatch");

        assert(d.routingMap.size() == originalMode.routingMap.size() && "Routing map size mismatch");
        for (std::size_t i = 0; i < d.routingMap.size(); ++i) {
            assert(d.routingMap[i] == originalMode.routingMap[i] && "Routing rule mismatch");
        }

        // Check enum parameters
        assert(d.params.inner == originalParams.inner && "inner mismatch");
        assert(d.params.innerB == originalParams.innerB && "innerB mismatch");
        assert(d.params.reduction == originalParams.reduction && "reduction mismatch");
        assert(d.params.seedType == originalParams.seedType && "seedType mismatch");
        assert(d.params.seedTypeB == originalParams.seedTypeB && "seedTypeB mismatch");
        assert(d.params.colorEffect == originalParams.colorEffect && "colorEffect mismatch");

        // Check affine vectors
        assertFloatEqual(d.params.pre.scaleReal, originalParams.pre.scaleReal, 1e-5f, "pre.scaleReal");
        assertFloatEqual(d.params.pre.scaleImag, originalParams.pre.scaleImag, 1e-5f, "pre.scaleImag");
        assertFloatEqual(d.params.post.scaleReal, originalParams.post.scaleReal, 1e-5f, "post.scaleReal");
        assertFloatEqual(d.params.post.scaleImag, originalParams.post.scaleImag, 1e-5f, "post.scaleImag");

        // Check audioSpectrum
        assertFloatEqual(d.params.audioSpectrum[0], originalParams.audioSpectrum[0], 1e-5f, "audioSpectrum[0]");
        assertFloatEqual(d.params.audioSpectrum[1], originalParams.audioSpectrum[1], 1e-5f, "audioSpectrum[1]");
        assertFloatEqual(d.params.audioSpectrum[2], originalParams.audioSpectrum[2], 1e-5f, "audioSpectrum[2]");
        assertFloatEqual(d.params.audioSpectrum[3], originalParams.audioSpectrum[3], 1e-5f, "audioSpectrum[3]");

        // Check float parameters via reflection
        for (const auto& meta : kFloatParams) {
            assertFloatEqual(d.params.*meta.member, originalParams.*meta.member, 1e-5f, std::string(meta.name));
        }

        // Check uint parameters via reflection
        for (const auto& meta : kUintParams) {
            assert(d.params.*meta.member == originalParams.*meta.member && "uint param mismatch");
        }

        std::cout << "  [PASS] Test 1: In-memory serialization fidelity verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 1b: Corrupt or out-of-contract state is rejected deterministically.
    // -------------------------------------------------------------------------
    {
        const std::string paramsPayload = SculptureSerializer::serialize(originalParams);
        assert(!SculptureSerializer::deserialize(
            replaceValue(paramsPayload, "inner", "999")));
        assert(!SculptureSerializer::deserialize(
            replaceValue(paramsPayload, "auxiliaryResolutionScale", "3")));
        assert(!SculptureSerializer::deserialize(
            replaceValue(paramsPayload, "feedbackIterations", "4294967296")));
        assert(!SculptureSerializer::deserialize(
            replaceValue(paramsPayload, "temporalFade", "nan")));
        assert(!SculptureSerializer::deserialize(
            replaceValue(paramsPayload, "fogAnisotropy", "1.0")));

        const std::string worldPayload = SculptureSerializer::serializeWorldMode(originalMode);
        assert(!SculptureSerializer::deserializeWorldMode(
            replaceValue(worldPayload, "worldmode_version", "999")));
        assert(!SculptureSerializer::deserializeWorldMode(
            replaceValue(worldPayload, "world_time", "inf")));
        assert(!SculptureSerializer::deserializeWorldMode(
            replaceValue(worldPayload, "routing_count", "5")));

        // Version 2 remains intentionally supported; routing declarations were
        // optional in that format and are ignored by the v2 reader.
        const auto legacy = SculptureSerializer::deserializeWorldMode(
            replaceValue(worldPayload, "worldmode_version", "2"));
        assert(legacy.has_value());
        assertParamsEqual(legacy->params, originalParams);

        // Version 13 backwards compatibility: missing compact_generation / world_generation
        // defaults safely to 0U without rejecting the payload.
        std::string v13Payload = replaceValue(worldPayload, "worldmode_version", "13");
        size_t cgPos = v13Payload.find("compact_generation=");
        if (cgPos != std::string::npos) {
            size_t endPos = v13Payload.find("\n", cgPos);
            v13Payload.erase(cgPos, endPos - cgPos + 1);
        }
        size_t wgPos = v13Payload.find("world_generation=");
        if (wgPos != std::string::npos) {
            size_t endPos = v13Payload.find("\n", wgPos);
            v13Payload.erase(wgPos, endPos - wgPos + 1);
        }
        const auto legacyV13 = SculptureSerializer::deserializeWorldMode(v13Payload);
        assert(legacyV13.has_value());
        assert(legacyV13->compactGeneration == 0U);
        assert(legacyV13->worldGeneration == 0U);
        assertParamsEqual(legacyV13->params, originalParams);

        // Version 14 rejects payload if compact_generation is missing
        std::string v14MissingKey = worldPayload;
        size_t cgPos14 = v14MissingKey.find("compact_generation=");
        if (cgPos14 != std::string::npos) {
            size_t endPos = v14MissingKey.find("\n", cgPos14);
            v14MissingKey.erase(cgPos14, endPos - cgPos14 + 1);
        }
        assert(!SculptureSerializer::deserializeWorldMode(v14MissingKey));

        std::cout << "  [PASS] Test 1b: Schema rejection, v2 and v13 compatibility verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: File Persistence and Directory Creation
    // -------------------------------------------------------------------------
    const std::string testDir = "snapshots/test_run";
    const std::string testEpimodePath = testDir + "/test_snapshot.epimode";
    const std::string testPngPath = testDir + "/test_snapshot.png";

    {
        bool saveOk = SculptureSerializer::saveWorldModeToFile(testEpimodePath, originalMode);
        assert(saveOk && "saveWorldModeToFile must succeed and create directories if needed");
        assert(std::filesystem::exists(testEpimodePath) && "Snapshot file must exist on disk");

        auto loadedMode = SculptureSerializer::loadWorldModeFromFile(testEpimodePath);
        assert(loadedMode.has_value() && "loadWorldModeFromFile must succeed");
        assert(loadedMode->presetName == "Hyperbolic-Resonance");
        assertFloatEqual(loadedMode->params.latentW, 1.45f, 1e-5f, "loaded latentW");
        assertFloatEqual(loadedMode->params.audioSpectrum[0], 0.92f, 1e-5f, "loaded audioSpectrum[0]");
        assert(loadedMode->params.stageMask == 0x053F && "loaded stageMask mismatch");

        // Failed current-format loads are transactional: callers retain the
        // last known-good live state instead of receiving a partial parse.
        const std::string invalidPath = testDir + "/invalid_snapshot.epimode";
        {
            std::ofstream invalidFile(invalidPath);
            invalidFile << replaceValue(
                SculptureSerializer::serializeWorldMode(originalMode),
                "inner", "999");
        }
        SculptureWorldState retainedState{17, -3.0f, 0.25f, 2.5f};
        const SculptureWorldState expectedState = retainedState;
        std::string retainedPreset = "last-known-good";
        SculptureProgramParams retainedParams = originalParams;
        std::vector<std::string> retainedRouting{"safe->route:1.0"};
        assert(!SculptureSerializer::loadEpimodeFromFile(
            invalidPath, retainedState, retainedPreset, retainedParams,
            retainedRouting));
        assert(retainedState.version == expectedState.version);
        assertFloatEqual(retainedState.time, expectedState.time, 1e-5f,
                         "retained state.time");
        assertFloatEqual(retainedState.morph, expectedState.morph, 1e-5f,
                         "retained state.morph");
        assertFloatEqual(retainedState.cameraAngle, expectedState.cameraAngle,
                         1e-5f, "retained state.cameraAngle");
        assert(retainedPreset == "last-known-good");
        assertParamsEqual(retainedParams, originalParams);
        assert(retainedRouting == std::vector<std::string>{"safe->route:1.0"});

        std::cout << "  [PASS] Test 2: File persistence roundtrip verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Synthetic PNG Frame and World State Atomic Capture
    // -------------------------------------------------------------------------
    {
        const std::uint32_t width = 64;
        const std::uint32_t height = 64;
        std::vector<std::uint8_t> syntheticBgra(width * height * 4);
        for (std::size_t i = 0; i < syntheticBgra.size(); i += 4) {
            syntheticBgra[i + 0] = static_cast<std::uint8_t>((i / 4) % 256); // B
            syntheticBgra[i + 1] = static_cast<std::uint8_t>((i / 8) % 256); // G
            syntheticBgra[i + 2] = 255;                                      // R
            syntheticBgra[i + 3] = 255;                                      // A
        }

        bool captureOk = SculptureStateRecorder::writeSnapshot(
            testPngPath, testEpimodePath, width, height, syntheticBgra.data(), originalMode
        );
        assert(captureOk && "writeSnapshot must successfully write both PNG and .epimode");
        assert(std::filesystem::exists(testPngPath) && "PNG snapshot file must exist");
        assert(std::filesystem::file_size(testPngPath) > 0 && "PNG file must have non-zero size");

        // Parse through loadEpimodeFromFile
        SculptureWorldState parsedMode{};
        std::string parsedPreset;
        SculptureProgramParams parsedParams{};
        std::vector<std::string> parsedRouting;
        bool epimodeOk = SculptureSerializer::loadEpimodeFromFile(
            testEpimodePath, parsedMode, parsedPreset, parsedParams, parsedRouting
        );
        assert(epimodeOk && "loadEpimodeFromFile must successfully parse the written .epimode file");
        assert(parsedPreset == "Hyperbolic-Resonance");
        assert(parsedRouting.size() == 4 && "Must parse all 4 routing rules");
        assertFloatEqual(parsedParams.seedAlpha, 0.42f, 1e-5f, "parsed seedAlpha");

        std::cout << "  [PASS] Test 3: Atomic frame + state capture verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Experiment Snapshot Provenance & Multi-Property Routing Map Roundtrip
    // -------------------------------------------------------------------------
    {
        const std::string testExpEpimodePath = testDir + "/experiment_snapshot.epimode";

        SculptureWorldState expState{1, 14.5f, 0.5f, 0.785f};
        expState.cameraEye[0] = 5.0f;
        expState.cameraEye[1] = 3.0f;
        expState.cameraEye[2] = 8.0f;
        expState.hasCameraOverride = true;

        SculptureProgramParams expParams{};
        expParams.patternSpeed = 1.44f;
        expParams.seedAlpha = 0.65f;
        expParams.worldScale = 2.0f;

        std::vector<std::string> expRouting{
            "route_index=3",
            "route_name=PhaseFieldTopology",
            "palette_index=2",
            "palette_name=PigmentAccumulation",
            "speed=1.440000",
            "paused=false",
            "zero_copy=true",
            "quarantine_count=0"
        };

        auto expMode = SculptureStateRecorder::makeCaptureWorldMode(
            expState, "PhaseFieldTopology", "catalog_launcher_v1", expParams, expRouting
        );

        // 1. Test .world format serialization and deserialization
        std::string worldPayload = SculptureSerializer::serializeWorldMode(expMode);
        assert(!worldPayload.empty());
        auto deserializedWorld = SculptureSerializer::deserializeWorldMode(worldPayload);
        assert(deserializedWorld.has_value());
        assert(deserializedWorld->presetName == "PhaseFieldTopology");
        assert(deserializedWorld->presetRevision == "catalog_launcher_v1");
        assertFloatEqual(deserializedWorld->state.time, 14.5f, 1e-5f, "deserializedWorld.time");
        assertFloatEqual(deserializedWorld->params.patternSpeed, 1.44f, 1e-5f, "deserializedWorld.patternSpeed");
        assert(deserializedWorld->routingMap.size() == expRouting.size());
        for (std::size_t i = 0; i < expRouting.size(); ++i) {
            assert(deserializedWorld->routingMap[i] == expRouting[i]);
        }

        // 2. Test .epimode format serialization and deserialization
        bool saveOk = SculptureSerializer::saveEpimodeToFile(testExpEpimodePath, expMode);
        assert(saveOk);
        assert(std::filesystem::exists(testExpEpimodePath));

        SculptureWorldState loadedState{};
        std::string loadedPreset;
        SculptureProgramParams loadedParams{};
        std::vector<std::string> loadedRouting;
        bool loadOk = SculptureSerializer::loadEpimodeFromFile(
            testExpEpimodePath, loadedState, loadedPreset, loadedParams, loadedRouting
        );
        assert(loadOk);
        assert(loadedPreset == "PhaseFieldTopology");
        assertFloatEqual(loadedState.time, 14.5f, 1e-5f, "loadedState.time");
        assertFloatEqual(loadedParams.patternSpeed, 1.44f, 1e-5f, "loadedParams.patternSpeed");
        assert(loadedRouting.size() == expRouting.size());
        for (std::size_t i = 0; i < expRouting.size(); ++i) {
            assert(loadedRouting[i] == expRouting[i]);
        }

        std::cout << "  [PASS] Test 4: Experiment snapshot provenance & multi-property routing map roundtrip verified.\n";
    }

    // Clean up temporary test files
    std::filesystem::remove_all(testDir);

    std::cout << "[TestEpiSculptSnapshotPersistence] All snapshot & persistence verification tests PASSED!\n";
    return 0;
}
