#pragma once

// PresentationCaptureStampResolver — Host-neutral presentation capture snapshot.
//
// Both `DesktopPresentationRuntime` (WSI) and `QuestPresentationRuntime` (OpenXR)
// own a `DojoPresentationGenerationOwner` and a monotonic `deviceGeneration`
// counter. Asynchronous screenshot readback may complete after a subsequent
// live quality switch retires the `DojoPresentationGeneration` that rendered
// the frame; this pure builder copies only value-type provenance and digests
// into `PresentationCaptureStamp` so evidence writers never retain dangling
// references into retired GPU/scene objects.

#include <cstdint>
#include <optional>

#include "app/PresentationCaptureStamp.h"
#include "render/DojoPresentationGeneration.h"

namespace mdojo {

[[nodiscard]] inline PresentationCaptureStamp makePresentationCaptureStamp(
    const DojoPresentationGenerationOwner& generation,
    std::uint64_t deviceGeneration) {
    const ResolvedGraphicsQuality& graphics = generation.config().graphics;
    const DojoVisualConfig& visual = generation.scene().visualConfig();
    const DojoStylePublicationIdentity& style =
        generation.scene().stylePublicationIdentity();
    const auto adoption = generation.scene().sceneAdoptionFacts();
    PresentationCaptureStamp stamp{};
    stamp.graphicsProfile = graphics.profile;
    stamp.graphicsDetail = graphics.detail;
    stamp.qualityGeneration = generation.qualityGeneration();
    stamp.stylePublicationSha256 = style.sha256;
    stamp.publishedStyleCount = style.appliedStyleCount;
    stamp.verifiedStyleTextureCacheBytes = style.verifiedTextureCacheBytes;
    stamp.environmentIblId = generation.config().environmentIblId;
    stamp.environmentIblSha256 = generation.config().environmentIblSha256;
    stamp.refractionEnabled = graphics.rendererFeatures.refraction;
    stamp.transmissiveCrystalCount = generation.scene().transmissiveCrystalCount();
    stamp.hexGlow = visual.hexGlow;
    stamp.ledBars = visual.ledBars;
    stamp.starfield = visual.starfield;
    stamp.animatedDojo = visual.animated;
    stamp.starCount = visual.starCount;
    stamp.nebulaCount = visual.nebulaCount;
    stamp.room01sVisualRecipe = generation.room01sVisualStamp(deviceGeneration);
    stamp.room03aAnimationSha256 =
        adoption.room03a ? adoption.room03a->animationSha256 : "";
    if (adoption.room03m) {
        stamp.room03mCapture = Room03mCaptureIdentity{
            adoption.room03m->outputSha256,
            adoption.room03m->animationSha256,
            adoption.room03m->codeFrameCount,
            adoption.room03m->framesPerSecond,
            std::nullopt};
    }
    stamp.room03xOutputSha256 =
        adoption.room03x ? adoption.room03x->outputSha256 : "";
    stamp.room03x2OutputSha256 =
        adoption.room03x2 ? adoption.room03x2->outputSha256 : "";
    stamp.room03s2OutputSha256 =
        adoption.room03s2 ? adoption.room03s2->outputSha256 : "";
    stamp.room04a1OutputSha256 =
        adoption.room04a1 ? adoption.room04a1->outputSha256 : "";
    if (adoption.room04x1) {
        stamp.room04x1Capture = Room04x1CaptureIdentity{
            adoption.room04x1->outputSha256,
            adoption.room04x1->animationSha256,
            std::nullopt};
    }
    if (adoption.room03b2) {
        stamp.room03b2Capture = Room03B2CaptureIdentity{
            adoption.room03b2->outputSha256,
            adoption.room03b2->uri,
            std::nullopt,
            std::nullopt};
    }
    stamp.room03bCapture = room03bCaptureForAdoption(adoption);
    return stamp;
}

}  // namespace mdojo
