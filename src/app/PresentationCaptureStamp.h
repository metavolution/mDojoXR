#pragma once

// Copy-only description of the presentation generation that an explicitly
// requested screenshot is meant to evidence. Capture admission snapshots this
// value before asynchronous readback starts, so a later quality switch cannot
// relabel already-requested pixels with a newer renderer/scene generation.
//
// This is intentionally *not* a universal pixel hash. It records only runtime
// facts that the product can currently prove at capture time: effective public
// graphics selection, the quality-generation serial, admitted visual toggles,
// and the deterministic identity of SceneStyle inputs whose scenes were
// successfully GPU-adopted.

#include <cstdint>
#include <array>
#include "../../mGFX/procedural2A/include/mgfx/procedural2A/StarStreamMotion.h"
#include <cmath>
#include <limits>
#include <string>

#include "app/GraphicsQualityPolicy.h"
#include "app/Room03b2RecipeGrammar.h"
#include "app/Room03bFactsJson.h"
#include "app/Room04bEffectiveCaptureUri.h"
#include "render/Room01sVisualIdentity.h"
#include "render/procedural2A/Room03mFacts.h"
#include "render/SceneAdoptionFacts.h"
#include "mgfx/vk/FrameGpuTiming.h"
#include "mgfx/vk/CapturedViewInputs.h"
#include "mgfx/DigitalPanelFrameSample.h"
#include <optional>

namespace mdojo {

// Filled only by the completed readback, independently of admission-time assets.
// Optional viewInputs records the selected view's packed CPU inputs, including
// pose. It does not attest complete shader state or sampled pixels.
struct CapturedRenderInputs {
    mgfx::vk::GpuTimingWorkload workload{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    mgfx::vk::CapturedViewInputs viewInputs{};

    [[nodiscard]] bool valid() const noexcept {
        const auto& recipe = workload.renderRecipe;
        const auto& image = workload.imageFormation;
        if(viewInputs.known && (!viewInputs.valid() || viewInputs.viewCount!=workload.views))return false;
        if(width==0||height==0||workload.renderer==0||workload.sceneWidth==0||workload.sceneHeight==0||
           !recipe.known||recipe.presentation.taa)return false;
        // A single-view submission can report its actual renderer inputs
        // without claiming the separate synthetic-stereo camera contract.
        // Generic Composite may have no complete known image-formation model.
        if(workload.views==1)return !workload.syntheticView.known &&
            (!image.known || (image.valid() && image.autoExposureEnabled==recipe.autoExposureEnabled &&
             (image.domain==mgfx::vk::GpuImageDomain::DirectFragment)==recipe.direct()));
        return workload.views == 2 && image.valid() && workload.syntheticView.valid() &&
            image.autoExposureEnabled == recipe.autoExposureEnabled &&
            (image.domain == mgfx::vk::GpuImageDomain::DirectFragment) == recipe.direct();
    }
};

// Source-time sample copied before queue admission, separate from render time.
struct CapturePresentationSample {
    std::uint32_t completedStep = 0;
    float seconds = 0;
    [[nodiscard]] bool valid() const noexcept {
        return completedStep > 0 && std::isfinite(seconds) && seconds >= 0;
    }
};

// Immutable generation identity plus the frame selected from the render-time sample.
struct Room03mCaptureIdentity {
    std::string outputSha256, animationSha256;
    std::uint32_t codeFrameCount = 0;
    double framesPerSecond = 0;
    std::optional<std::uint32_t> frameIndex;
};

struct Room04x1CaptureIdentity {
    std::string outputSha256, animationSha256;
    std::optional<std::array<float, 3>> offsets;
};

struct Room03B2CaptureIdentity {
    std::string outputSha256;
    std::string effectiveUri;
    // Bound together by the target frame's draw callback, after admission.
    std::optional<double> presentationTimeSeconds;
    std::optional<float> windUniformTimeSeconds;

    [[nodiscard]] bool hasRenderedTime() const noexcept {
        return presentationTimeSeconds && windUniformTimeSeconds;
    }
    [[nodiscard]] bool renderedTimeValid() const noexcept {
        if (bool(presentationTimeSeconds) != bool(windUniformTimeSeconds)) return false;
        if (!presentationTimeSeconds) return true; // pre-render admission snapshot
        return std::isfinite(*presentationTimeSeconds) && *presentationTimeSeconds >= 0.0 &&
            *presentationTimeSeconds <= static_cast<double>(std::numeric_limits<float>::max()) &&
            std::isfinite(*windUniformTimeSeconds) && *windUniformTimeSeconds >= 0.0f &&
            *windUniformTimeSeconds == static_cast<float>(*presentationTimeSeconds);
    }
};

// Room03B also has living channels and wind. Render time is latched only
// from the draw callback of the admitted capture step, as for its successor.
struct Room03BCaptureIdentity {
    std::string outputSha256, effectiveUri;
    std::optional<double> presentationTimeSeconds;
    std::optional<float> windUniformTimeSeconds;
    [[nodiscard]] bool hasRenderedTime() const noexcept {return presentationTimeSeconds && windUniformTimeSeconds;}
    [[nodiscard]] bool renderedTimeValid() const noexcept {
        if(bool(presentationTimeSeconds)!=bool(windUniformTimeSeconds))return false;
        if(!presentationTimeSeconds)return true;
        return std::isfinite(*presentationTimeSeconds)&&*presentationTimeSeconds>=0.0&&
            *presentationTimeSeconds<=static_cast<double>(std::numeric_limits<float>::max())&&
            std::isfinite(*windUniformTimeSeconds)&&*windUniformTimeSeconds>=0.f&&
            *windUniformTimeSeconds==static_cast<float>(*presentationTimeSeconds);
    }
    [[nodiscard]] bool valid() const noexcept {
        if(!room03bCanonicalSha256(outputSha256)||effectiveUri.size()>room03b::kMaxRecipeLength||
           !effectiveUri.starts_with("procedural2B://room03b?")||!renderedTimeValid())return false;
        try {const auto recipe=room03b::parse(effectiveUri);return recipe&&room03b::canonicalUri(*recipe)==effectiveUri;}
        catch(...){return false;}
    }
    [[nodiscard]] bool matches(const Room03BFacts& facts) const noexcept {
        return valid()&&room03bFactsValid(facts)&&outputSha256==facts.outputSha256&&effectiveUri==facts.uri;
    }
};
[[nodiscard]] inline std::optional<Room03BCaptureIdentity> room03bCaptureForAdoption(const SceneAdoptionFacts& a) {
    const bool selected=a.requestedRoom=="room03b"||a.effectiveRoom=="room03b"||
        (a.requestedProceduralUri && (*a.requestedProceduralUri=="room03b"||a.requestedProceduralUri->starts_with("procedural2B://room03b?")));
    if(!selected&&!a.room03b)return std::nullopt;
    
    return Room03BCaptureIdentity{a.room03b->outputSha256,a.room03b->uri};
}

// Static immutable artifact; no renderer-time or animation sample is required.


// Selected-but-missing or conflicting adoption produces an invalid sentinel;
// the capture admission path then rejects instead of silently dropping identity.


// Static worlds retain their original identity. Digital worlds additionally
// bind the panel set and caller time from the submitted readback, never from
// an attempted enqueue or the renderer's independently reset clock.



struct PresentationCaptureStamp {
    GraphicsProfile graphicsProfile = GraphicsProfile::Mobile;
    GraphicsDetail graphicsDetail = GraphicsDetail::Low;
    std::uint64_t qualityGeneration = 0;

    std::string stylePublicationSha256;
    std::uint32_t publishedStyleCount = 0;
    std::uint64_t verifiedStyleTextureCacheBytes = 0;

    std::string environmentIblId;
    std::string environmentIblSha256;

    // Optical state is capture-time truth, not a restatement of the requested
    // quality tier. The count is sourced from the successfully adopted scene,
    // so a rejected decoration style or failed cosmetic adoption reports zero.
    bool refractionEnabled = false;
    std::uint32_t transmissiveCrystalCount = 0;

    bool hexGlow = false;
    bool ledBars = false;
    bool starfield = false;
    bool animatedDojo = false;
    std::uint32_t starCount = 0;
    std::uint32_t nebulaCount = 0;
    std::optional<Room01sVisualStamp> room01sVisualRecipe;
    std::optional<CapturedRenderInputs> captureRenderInputs;
    std::string room03aAnimationSha256;
    std::optional<Room03mCaptureIdentity> room03mCapture;
    std::string room03xOutputSha256;
    std::string room03x2OutputSha256;
    std::string room03s2OutputSha256;
    std::string room04a1OutputSha256;
    std::optional<Room04x1CaptureIdentity> room04x1Capture;
    std::optional<Room03B2CaptureIdentity> room03b2Capture;
    std::optional<Room03BCaptureIdentity> room03bCapture;
    
    
    std::optional<CapturePresentationSample> presentationSample;

    [[nodiscard]] bool valid() const noexcept {
        if (room01sVisualRecipe && !room01sVisualRecipe->valid()) return false;
        if (captureRenderInputs && (!captureRenderInputs->valid() ||
            (room01sVisualRecipe && captureRenderInputs->workload.renderer !=
                room01sVisualRecipe->renderer))) return false;
        if (qualityGeneration == 0 || stylePublicationSha256.size() != 64u) {
            return false;
        }
        auto canonicalSha = [](const std::string& value) noexcept {
            if (value.size() != 64u) return false;
            for (const char c : value) {
                const bool digit = c >= '0' && c <= '9';
                const bool lowerHex = c >= 'a' && c <= 'f';
                if (!digit && !lowerHex) return false;
            }
            return true;
        };
        if (!canonicalSha(stylePublicationSha256)) return false;
        if (unsigned(!room03aAnimationSha256.empty()) + unsigned(bool(room03mCapture)) +
            unsigned(!room03xOutputSha256.empty()) + unsigned(!room03x2OutputSha256.empty()) +
            unsigned(!room03s2OutputSha256.empty()) + unsigned(!room04a1OutputSha256.empty()) + unsigned(bool(room04x1Capture)) +
            unsigned(bool(room03b2Capture)) + unsigned(bool(room03bCapture)) > 1) return false;
        
        
        
        
        if (room03bCapture && (!room03bCapture->valid() || room01sVisualRecipe)) return false;
        if (room03b2Capture && (!canonicalSha(room03b2Capture->outputSha256) ||
            (!room03b2Capture->effectiveUri.starts_with("procedural2B://room03b2?") &&
             !isRoom04bEffectiveCaptureUri(room03b2Capture->effectiveUri)) ||
            room03b2Capture->effectiveUri.size() > room03b2::kMaxRecipeLength ||
            !room03b2Capture->renderedTimeValid())) return false;
        if (!room04a1OutputSha256.empty() && !canonicalSha(room04a1OutputSha256)) return false;
        if (!room03s2OutputSha256.empty() && !canonicalSha(room03s2OutputSha256)) return false;
        if (!room03aAnimationSha256.empty() && !canonicalSha(room03aAnimationSha256)) return false;
        if (!room03xOutputSha256.empty() && (!canonicalSha(room03xOutputSha256) ||
            !room03aAnimationSha256.empty() || room03mCapture || !room03x2OutputSha256.empty())) return false;
        if (!room03x2OutputSha256.empty() && (!canonicalSha(room03x2OutputSha256) ||
            !room03aAnimationSha256.empty() || room03mCapture || !room03xOutputSha256.empty())) return false;
        if (room04x1Capture) {
            const auto& r = *room04x1Capture;
            if (!canonicalSha(r.outputSha256) || !canonicalSha(r.animationSha256) ||
                !room03aAnimationSha256.empty() || room03mCapture || !room03xOutputSha256.empty() ||
                !room03x2OutputSha256.empty()) return false;
            if (r.offsets) {
                if (!presentationSample || !presentationSample->valid()) return false;
                for (unsigned i = 0; i < 3; ++i)
                    if ((*r.offsets)[i] != mgfx::proc2a::starStreamOffset(presentationSample->seconds, i)) return false;
            } else if (presentationSample) return false;
        }
        if (room03mCapture) {
            const auto& r = *room03mCapture;
            if (!room03aAnimationSha256.empty() || !canonicalSha(r.outputSha256) ||
                !canonicalSha(r.animationSha256) || r.codeFrameCount < 2 || r.codeFrameCount > 64 ||
                !std::isfinite(r.framesPerSecond) || r.framesPerSecond <= 0 || r.framesPerSecond > 120 ||
                (r.frameIndex && *r.frameIndex >= r.codeFrameCount)) return false;
            if (r.frameIndex && (!presentationSample || !presentationSample->valid() ||
                *r.frameIndex != room03mCodeFrame(presentationSample->seconds, r.framesPerSecond, r.codeFrameCount))) return false;
            if (presentationSample && !r.frameIndex) return false;
        }
        
        if (!environmentIblSha256.empty() && !canonicalSha(environmentIblSha256)) {
            return false;
        }
        if (environmentIblSha256.empty() != environmentIblId.empty()) {
            return false;
        }
        if (transmissiveCrystalCount > 0 && !refractionEnabled) {
            return false;
        }
        return true;
    }
};

[[nodiscard]] inline bool room03bCaptureMatchesAdoption(
    const PresentationCaptureStamp& stamp,const SceneAdoptionFacts& adoption,
    std::uint64_t expectedQualityGeneration) {
    const auto current=room03bCaptureForAdoption(adoption);
    return expectedQualityGeneration!=0 && stamp.valid() && stamp.room03bCapture &&
        stamp.qualityGeneration==expectedQualityGeneration && current && current->valid() &&
        adoption.room03b && stamp.room03bCapture->matches(*adoption.room03b);
}

// Compare the latched readback identity to the same adopted generation that
// supplies the report, rather than to a newly selected quality candidate.


}  // namespace mdojo
