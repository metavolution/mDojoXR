#include "../../3dEpiSculpTMorph/ExperimentCaptureProvenance.h"

#include <cassert>
#include <string>

int main() {
    using namespace epi_sculpt;
    ExperimentCaptureProvenance capture{};
    capture.experimentId = "capture-aa";
    capture.generation = capture.resetEpoch = capture.sourceStateIdentity = 1;
    capture.resourceCount = 1;
    capture.hasCaptureObservation = true;
    auto& observation = capture.captureObservation;
    observation.frameSequence = observation.submissionSerial = observation.deviceGeneration = 1;
    observation.surfaceGeneration = observation.swapchainGeneration = 1;
    observation.hasViewFamily = true;
    auto& family = observation.viewFamily;
    family.targetGeneration = 1;
    family.surfaceExtent = {100, 100};
    family.viewCount = 1;
    family.views[0].sceneExtent = family.views[0].outputExtent = {100, 100};
    family.hasDisplayCore = true;
    family.displayCore.fxaaStrength = 0.5f;
    const auto hasMode = [&](const char* mode) {
        const std::string json = serializeExperimentCaptureProvenanceJson(capture);
        return json.find(std::string("\"outputAa\": {\"mode\": \"") + mode + "\"") != std::string::npos;
    };
    assert(hasMode("unknown"));
    family.hasOutputEncodings = true;
    family.views[0].outputEncoding.nativeColorFormat = 1;
    assert(hasMode("inline-fxaa"));
    family.displayCore.fxaaStrength = 0;
    assert(hasMode("direct"));
    family.views[0].outputEncoding.composedImageAa = true;
    assert(hasMode("composed-image-fxaa")); // selected recipe even with zero strength
    family.layout = ExperimentCaptureViewFamilyProvenance::Layout::DesktopSideBySide;
    family.viewCount = 2;
    family.views[1] = family.views[0];
    family.views[1].outputEncoding.composedImageAa = false;
    assert(hasMode("mixed"));

    // Production specialization ABI: effects 0..67, software encoding at 68,
    // and post stage at 69. Distinct bits exercise the upper effect IDs.
    family.layout = ExperimentCaptureViewFamilyProvenance::Layout::DesktopMono;
    family.viewCount = 1;
    auto& encoding = family.views[0].outputEncoding;
    encoding.shaderSrgbEncode = true;
    encoding.hasLoadedPostShaders = true;
    auto& shaders = encoding.loadedPostShaders;
    shaders.hasComposition = true;
    shaders.final.vertex.byteCount = shaders.final.fragment.byteCount = 4;
    shaders.composition.vertex.byteCount = shaders.composition.fragment.byteCount = 4;
    shaders.final.hasFragmentSpecialization = true;
    auto& spec = shaders.final.fragmentSpecialization;
    spec.enabledEffects0To63 = (1ULL << 0U) | (1ULL << 63U);
    spec.enabledEffects64To67 = 0xAU;
    spec.softwareSrgbEncode = true;
    spec.postStage = 2;
    std::string expected = "\"fragmentSpecialization\": {\"version\": 2, "
        "\"constantIdEqualsIndex\": true, \"valueType\": \"uint32\", \"values\": [";
    for (unsigned id = 0; id < 70; ++id) {
        if (id) expected += ", ";
        expected += (id == 0 || id == 63 || id == 65 || id == 67 || id == 68) ? "1"
            : id == 69 ? "2" : "0";
    }
    expected += "]}";
    assert(serializeExperimentCaptureProvenanceJson(capture).find(expected) != std::string::npos);
    spec.enabledEffects64To67 = 0x10;
    assert(serializeExperimentCaptureProvenanceJson(capture).empty());
    spec.enabledEffects64To67 = 0;
    spec.version = 1;
    assert(serializeExperimentCaptureProvenanceJson(capture).empty());
}
