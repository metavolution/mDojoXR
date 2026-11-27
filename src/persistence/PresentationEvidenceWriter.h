#pragma once

// Optional desktop-presentation provenance. This sidecar binds one already
// atomically published screenshot to recorder truth; it never claims the
// pixels are visually approved and it is deliberately outside the required
// combat/movement/achievement/context commit set.

#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>

#include "app/PresentationCaptureStamp.h"
#include "app/Room01sVisualIdentityJson.h"
#include "app/GfxRecordedInputsJson.h"
#include "persistence/JsonEscape.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

struct PresentationEvidence {
    uint32_t requestedFrame = 0;  // 1-based simulation/presentation step
    std::string imagePath;
    uint64_t imageBytes = 0;
    uint64_t imageFnv1a64 = 0;
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;
    // These are deterministic capture facts, not a claim that the frame is
    // visually approved. They make an all-zero readback distinguishable from
    // a structurally valid frame with some visible RGB signal.
    uint64_t nonBlackPixelCount = 0;
    uint8_t maxChannelValue = 0;

    // Capture-time presentation provenance. These values are copied when the
    // readback request is admitted, before asynchronous completion and before
    // any later quality-generation replacement can occur.
    std::string effectiveGraphicsProfile;
    std::string effectiveGraphicsDetail;
    uint64_t qualityGeneration = 0;
    std::string stylePublicationSha256;
    uint32_t publishedStyleCount = 0;
    uint64_t verifiedStyleTextureCacheBytes = 0;
    std::string environmentIblId;
    std::string environmentIblSha256;
    bool refractionEnabled = false;
    uint32_t transmissiveCrystalCount = 0;
    bool hexGlow = false;
    bool ledBars = false;
    bool starfield = false;
    bool animatedDojo = false;
    uint32_t starCount = 0;
    uint32_t nebulaCount = 0;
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
};

inline void bindPresentationCaptureStamp(PresentationEvidence& out,
                                         const PresentationCaptureStamp& stamp) {
    out.effectiveGraphicsProfile = std::string(graphicsProfileName(stamp.graphicsProfile));
    out.effectiveGraphicsDetail = std::string(graphicsDetailName(stamp.graphicsDetail));
    out.qualityGeneration = stamp.qualityGeneration;
    out.stylePublicationSha256 = stamp.stylePublicationSha256;
    out.publishedStyleCount = stamp.publishedStyleCount;
    out.verifiedStyleTextureCacheBytes = stamp.verifiedStyleTextureCacheBytes;
    out.environmentIblId = stamp.environmentIblId;
    out.environmentIblSha256 = stamp.environmentIblSha256;
    out.refractionEnabled = stamp.refractionEnabled;
    out.transmissiveCrystalCount = stamp.transmissiveCrystalCount;
    out.hexGlow = stamp.hexGlow;
    out.ledBars = stamp.ledBars;
    out.starfield = stamp.starfield;
    out.animatedDojo = stamp.animatedDojo;
    out.starCount = stamp.starCount;
    out.nebulaCount = stamp.nebulaCount;
    out.room01sVisualRecipe = stamp.room01sVisualRecipe;
    out.captureRenderInputs = stamp.captureRenderInputs;
    out.room03aAnimationSha256 = stamp.room03aAnimationSha256;
    out.room03mCapture = stamp.room03mCapture;
    out.room03xOutputSha256 = stamp.room03xOutputSha256;
    out.room03x2OutputSha256 = stamp.room03x2OutputSha256;
    out.room03s2OutputSha256 = stamp.room03s2OutputSha256;
    out.room04a1OutputSha256 = stamp.room04a1OutputSha256;
    out.room04x1Capture = stamp.room04x1Capture;
    out.room03b2Capture = stamp.room03b2Capture;
    out.room03bCapture = stamp.room03bCapture;
    
    
    out.presentationSample = stamp.presentationSample;
}

inline bool isCanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64u) return false;
    for (const char c : value) {
        const bool digit = c >= '0' && c <= '9';
        const bool lowerHex = c >= 'a' && c <= 'f';
        if (!digit && !lowerHex) return false;
    }
    return true;
}

inline bool describePublishedPresentationImage(const std::string& imagePath,
                                               uint32_t requestedFrame,
                                               PresentationEvidence& out,
                                               uint64_t maxImageBytes = (std::numeric_limits<uint64_t>::max)()) {
    if (imagePath.empty() || requestedFrame == 0 || maxImageBytes == 0) return false;
    std::ifstream input(imagePath, std::ios::binary);
    if (!input) return false;

    // Admit the file before parsing or hashing. A retained capture receipt can
    // bound this work even if its path now names a much larger replacement.
    input.seekg(0, std::ios::end);
    const std::streamoff endBytes = input.tellg();
    if (endBytes <= 0 || static_cast<uint64_t>(endBytes) > maxImageBytes) return false;
    const auto admittedBytes = static_cast<uint64_t>(endBytes);
    input.seekg(0, std::ios::beg);
    if (!input) return false;

    // Our P6 writer needs at most 29 header bytes. A fixed prefix also accepts
    // short whitespace variants without unbounded token/whitespace scanning.
    std::array<char, 64> prefix{};
    input.read(prefix.data(), prefix.size());
    const auto prefixBytes = input.gcount();
    if (input.bad() || prefixBytes <= 0) return false;
    std::istringstream header(std::string(prefix.data(), static_cast<size_t>(prefixBytes)));

    // The capture writer publishes P6 PPM. Verify its concrete shape before
    // calling arbitrary bytes a presentation image: a matching digest alone
    // could otherwise bind an unrelated file to a recording.
    std::string magic;
    uint64_t width = 0;
    uint64_t height = 0;
    uint64_t maxChannel = 0;
    char payloadSeparator = 0;
    if (!(header >> magic >> width >> height >> maxChannel) || !header.get(payloadSeparator) ||
        magic != "P6" || maxChannel != 255 || width == 0 || height == 0 ||
        width > std::numeric_limits<uint32_t>::max() ||
        height > std::numeric_limits<uint32_t>::max() ||
        (payloadSeparator != '\n' && payloadSeparator != ' ' && payloadSeparator != '\t')) {
        return false;
    }
    const std::streamoff headerBytes = header.tellg();
    if (headerBytes < 0 || width > std::numeric_limits<uint64_t>::max() / height / 3u) {
        return false;
    }
    const uint64_t payloadBytes = width * height * 3u;
    if (static_cast<uint64_t>(headerBytes) >
        std::numeric_limits<uint64_t>::max() - payloadBytes) {
        return false;
    }
    if (admittedBytes != static_cast<uint64_t>(headerBytes) + payloadBytes) {
        return false;
    }
    input.clear();
    input.seekg(0, std::ios::beg);
    if (!input) return false;

    uint64_t bytes = 0;
    uint64_t hash = 14695981039346656037ull;  // FNV-1a offset basis.
    uint64_t nonBlackPixelCount = 0;
    uint64_t payloadChannels = 0;
    uint8_t maxChannelValue = 0;
    bool pixelHasSignal = false;
    std::array<unsigned char, 4096> buffer{};
    // Read exactly the admitted length; never chase a file that is growing.
    while (bytes < admittedBytes) {
        const auto remaining = admittedBytes - bytes;
        const auto count = static_cast<std::streamsize>(
            remaining < buffer.size() ? remaining : buffer.size());
        input.read(reinterpret_cast<char*>(buffer.data()), count);
        if (input.gcount() != count) return false;
        for (std::streamsize i = 0; i < count; ++i) {
            const unsigned char value = buffer[static_cast<size_t>(i)];
            hash ^= value;
            hash *= 1099511628211ull;
            const uint64_t offset = bytes + static_cast<uint64_t>(i);
            if (offset >= static_cast<uint64_t>(headerBytes)) {
                if (value > maxChannelValue) maxChannelValue = value;
                pixelHasSignal = pixelHasSignal || value != 0;
                ++payloadChannels;
                if (payloadChannels % 3u == 0) {
                    if (pixelHasSignal) ++nonBlackPixelCount;
                    pixelHasSignal = false;
                }
            }
        }
        bytes += static_cast<uint64_t>(count);
    }
    if (input.peek() != std::char_traits<char>::eof() || !input.eof() || input.bad() ||
        bytes == 0 || payloadChannels != payloadBytes ||
        payloadChannels % 3u != 0) {
        return false;
    }

    out.requestedFrame = requestedFrame;
    out.imagePath = imagePath;
    out.imageBytes = bytes;
    out.imageFnv1a64 = hash;
    out.imageWidth = static_cast<uint32_t>(width);
    out.imageHeight = static_cast<uint32_t>(height);
    out.nonBlackPixelCount = nonBlackPixelCount;
    out.maxChannelValue = maxChannelValue;
    return true;
}

inline bool presentationEvidenceIsValid(const PresentationEvidence& evidence) {
    const uint64_t pixelCount = static_cast<uint64_t>(evidence.imageWidth) *
                                static_cast<uint64_t>(evidence.imageHeight);
    const bool graphicsSelectionValid =
        (evidence.effectiveGraphicsProfile == "mobile" ||
         evidence.effectiveGraphicsProfile == "desktop") &&
        (evidence.effectiveGraphicsDetail == "low" ||
         evidence.effectiveGraphicsDetail == "medium" ||
         evidence.effectiveGraphicsDetail == "high");
    return evidence.requestedFrame > 0 && !evidence.imagePath.empty() &&
           evidence.imageBytes > 0 && evidence.imageWidth > 0 && evidence.imageHeight > 0 &&
           evidence.nonBlackPixelCount <= pixelCount &&
           graphicsSelectionValid && evidence.qualityGeneration != 0 &&
           isCanonicalSha256(evidence.stylePublicationSha256) &&
           ((evidence.environmentIblId.empty() && evidence.environmentIblSha256.empty()) ||
            (!evidence.environmentIblId.empty() &&
             isCanonicalSha256(evidence.environmentIblSha256))) &&
           (evidence.transmissiveCrystalCount == 0 || evidence.refractionEnabled) &&
           (!evidence.room01sVisualRecipe || evidence.room01sVisualRecipe->valid()) &&
           (unsigned(!evidence.room03aAnimationSha256.empty()) + unsigned(bool(evidence.room03mCapture)) +
            unsigned(!evidence.room03xOutputSha256.empty()) + unsigned(!evidence.room03x2OutputSha256.empty()) +
            unsigned(!evidence.room03s2OutputSha256.empty()) + unsigned(!evidence.room04a1OutputSha256.empty()) + unsigned(bool(evidence.room04x1Capture)) +
            unsigned(bool(evidence.room03b2Capture)) + unsigned(bool(evidence.room03bCapture)) <= 1) &&
           (!evidence.room03bCapture ||
                (evidence.room03bCapture->valid() && evidence.room03bCapture->hasRenderedTime() && !evidence.room01sVisualRecipe)) &&
           (!evidence.room03b2Capture ||
                (isCanonicalSha256(evidence.room03b2Capture->outputSha256) &&
                 (evidence.room03b2Capture->effectiveUri.starts_with("procedural2B://room03b2?") ||
                  isRoom04bEffectiveCaptureUri(evidence.room03b2Capture->effectiveUri)) &&
                 evidence.room03b2Capture->effectiveUri.size() <= room03b2::kMaxRecipeLength &&
                 evidence.room03b2Capture->hasRenderedTime() &&
                 evidence.room03b2Capture->renderedTimeValid())) &&
           (evidence.room04a1OutputSha256.empty() || isCanonicalSha256(evidence.room04a1OutputSha256)) &&
           (evidence.room03aAnimationSha256.empty() ||
                (isCanonicalSha256(evidence.room03aAnimationSha256) && !evidence.room03mCapture)) &&
           (evidence.room03xOutputSha256.empty() ||
                (isCanonicalSha256(evidence.room03xOutputSha256) &&
                 evidence.room03aAnimationSha256.empty() && !evidence.room03mCapture && evidence.room03x2OutputSha256.empty())) &&
           (evidence.room03s2OutputSha256.empty() ||
                (isCanonicalSha256(evidence.room03s2OutputSha256) &&
                 evidence.room03aAnimationSha256.empty() && !evidence.room03mCapture &&
                 evidence.room03xOutputSha256.empty() && evidence.room03x2OutputSha256.empty() &&
                 !evidence.room04x1Capture)) &&
           (evidence.room03x2OutputSha256.empty() ||
                (isCanonicalSha256(evidence.room03x2OutputSha256) &&
                 evidence.room03aAnimationSha256.empty() && !evidence.room03mCapture && evidence.room03xOutputSha256.empty())) &&
           (!evidence.room03mCapture ||
                (isCanonicalSha256(evidence.room03mCapture->outputSha256) &&
                 isCanonicalSha256(evidence.room03mCapture->animationSha256) &&
                 evidence.room03mCapture->codeFrameCount >= 2 && evidence.room03mCapture->codeFrameCount <= 64 &&
                 std::isfinite(evidence.room03mCapture->framesPerSecond) &&
                 evidence.room03mCapture->framesPerSecond > 0 && evidence.room03mCapture->framesPerSecond <= 120 &&
                 evidence.room03mCapture->frameIndex && evidence.presentationSample &&
                 *evidence.room03mCapture->frameIndex == room03mCodeFrame(evidence.presentationSample->seconds,
                    evidence.room03mCapture->framesPerSecond, evidence.room03mCapture->codeFrameCount))) &&
           (!evidence.room04x1Capture ||
                (isCanonicalSha256(evidence.room04x1Capture->outputSha256) &&
                 isCanonicalSha256(evidence.room04x1Capture->animationSha256) &&
                 evidence.room03aAnimationSha256.empty() && !evidence.room03mCapture &&
                 evidence.room03xOutputSha256.empty() && evidence.room03x2OutputSha256.empty() &&
                 evidence.presentationSample && evidence.room04x1Capture->offsets &&
                 (*evidence.room04x1Capture->offsets)[0] == mgfx::proc2a::starStreamOffset(evidence.presentationSample->seconds, 0) &&
                 (*evidence.room04x1Capture->offsets)[1] == mgfx::proc2a::starStreamOffset(evidence.presentationSample->seconds, 1) &&
                 (*evidence.room04x1Capture->offsets)[2] == mgfx::proc2a::starStreamOffset(evidence.presentationSample->seconds, 2))) &&
           ((evidence.room03aAnimationSha256.empty() && !evidence.room03mCapture && !evidence.room04x1Capture && !evidence.room03b2Capture && !evidence.room03bCapture)
                ? !evidence.presentationSample
                : evidence.presentationSample && evidence.presentationSample->valid() &&
                  evidence.presentationSample->completedStep == evidence.requestedFrame) &&
           (!evidence.captureRenderInputs || (evidence.captureRenderInputs->valid() &&
            evidence.captureRenderInputs->width == evidence.imageWidth &&
            evidence.captureRenderInputs->height == evidence.imageHeight &&
            (!evidence.room01sVisualRecipe || evidence.captureRenderInputs->workload.renderer ==
                evidence.room01sVisualRecipe->renderer)));
}

inline std::string presentationEvidenceJson(const PresentationEvidence& evidence,
                                            uint64_t recordingSessionId,
                                            uint32_t frames) {
    char digest[17] = {};
    std::snprintf(digest, sizeof(digest), "%016llx",
                  static_cast<unsigned long long>(evidence.imageFnv1a64));
    return "{\n"
           "  \"schema\": \"mdojoxr.presentationEvidence.v6\",\n"
           "  \"recordingSessionId\": " + std::to_string(recordingSessionId) + ",\n"
           "  \"frames\": " + std::to_string(frames) + ",\n"
           "  \"requestedFrame\": " + std::to_string(evidence.requestedFrame) + ",\n"
           "  \"effectiveGraphicsProfile\": \"" +
               jsonEscapeString(evidence.effectiveGraphicsProfile) + "\",\n"
           "  \"effectiveGraphicsDetail\": \"" +
               jsonEscapeString(evidence.effectiveGraphicsDetail) + "\",\n"
           "  \"qualityGeneration\": " + std::to_string(evidence.qualityGeneration) + ",\n"
           "  \"stylePublicationSha256\": \"" +
               jsonEscapeString(evidence.stylePublicationSha256) + "\",\n"
           "  \"publishedStyleCount\": " + std::to_string(evidence.publishedStyleCount) + ",\n"
           "  \"verifiedStyleTextureCacheBytes\": " +
               std::to_string(evidence.verifiedStyleTextureCacheBytes) + ",\n"
           "  \"environmentIblId\": \"" +
               jsonEscapeString(evidence.environmentIblId) + "\",\n"
           "  \"environmentIblSha256\": \"" +
               jsonEscapeString(evidence.environmentIblSha256) + "\",\n"
           "  \"refractionEnabled\": " +
               std::string(evidence.refractionEnabled ? "true" : "false") + ",\n"
           "  \"transmissiveCrystalCount\": " +
               std::to_string(evidence.transmissiveCrystalCount) + ",\n"
           "  \"hexGlow\": " + std::string(evidence.hexGlow ? "true" : "false") + ",\n"
           "  \"ledBars\": " + std::string(evidence.ledBars ? "true" : "false") + ",\n"
           "  \"starfield\": " + std::string(evidence.starfield ? "true" : "false") + ",\n"
           "  \"animatedDojo\": " + std::string(evidence.animatedDojo ? "true" : "false") + ",\n"
           "  \"starCount\": " + std::to_string(evidence.starCount) + ",\n"
           "  \"nebulaCount\": " + std::to_string(evidence.nebulaCount) + ",\n"
           "  \"room01sVisualRecipe\": " + (evidence.room01sVisualRecipe
               ? room01sVisualStampJson(*evidence.room01sVisualRecipe).dump() : "null") + ",\n"
           "  \"captureRenderInputs\": " + (evidence.captureRenderInputs
               ? capturedRenderInputsJson(*evidence.captureRenderInputs).dump() : "null") + ",\n"
           + (evidence.presentationSample && !evidence.room03aAnimationSha256.empty()
               ? "  \"room03aAnimationCapture\": " + room03aAnimationCaptureJson(
                   *evidence.presentationSample, evidence.room03aAnimationSha256).dump() + ",\n"
               : std::string{}) +
           (evidence.presentationSample && evidence.room03mCapture && evidence.room03mCapture->frameIndex
               ? "  \"room03mAnimationCapture\": " + room03mAnimationCaptureJson(
                   *evidence.presentationSample, *evidence.room03mCapture).dump() + ",\n"
               : std::string{}) +
           (evidence.presentationSample && evidence.room04x1Capture && evidence.room04x1Capture->offsets
               ? "  \"room04x1AnimationCapture\": " + room04x1AnimationCaptureJson(
                   *evidence.presentationSample, *evidence.room04x1Capture).dump() + ",\n"
               : std::string{}) +
           (evidence.presentationSample && evidence.room03b2Capture &&
                    evidence.room03b2Capture->hasRenderedTime()
               ? "  \"room03b2Capture\": " + room03b2CaptureJson(
                   *evidence.presentationSample, *evidence.room03b2Capture, evidence.qualityGeneration).dump() + ",\n"
               : std::string{}) +
           (evidence.presentationSample && evidence.room03bCapture && evidence.room03bCapture->hasRenderedTime()
               ? "  \"room03bCapture\": " + room03bCaptureJson(
                   *evidence.presentationSample, *evidence.room03bCapture, evidence.qualityGeneration).dump() + ",\n"
               : std::string{}) +
           (!evidence.room03xOutputSha256.empty()
               ? "  \"room03xCapture\": {\"schema\":\"mdojoxr.room03x.capture.v1\",\"outputSha256\":\"" +
                   evidence.room03xOutputSha256 + "\"},\n"
               : std::string{}) +
           (!evidence.room03x2OutputSha256.empty()
               ? "  \"room03x2Capture\": {\"schema\":\"mdojoxr.room03x2.capture.v1\",\"outputSha256\":\"" +
                   evidence.room03x2OutputSha256 + "\"},\n"
               : std::string{}) +
           (!evidence.room04a1OutputSha256.empty()
               ? "  \"room04a1Capture\": {\"schema\":\"mdojoxr.room04a1.capture.v1\",\"outputSha256\":\"" +
                   evidence.room04a1OutputSha256 + "\"},\n"
               : std::string{}) +
           (!evidence.room03s2OutputSha256.empty()
               ? "  \"room03s2Capture\": {\"schema\":\"mdojoxr.room03s2.capture.v1\",\"outputSha256\":\"" +
                   evidence.room03s2OutputSha256 + "\"},\n"
               : std::string{}) +
           "  \"imagePath\": \"" + jsonEscapeString(evidence.imagePath) + "\",\n"
           "  \"imageFormat\": \"ppm-p6\",\n"
           "  \"imageWidth\": " + std::to_string(evidence.imageWidth) + ",\n"
           "  \"imageHeight\": " + std::to_string(evidence.imageHeight) + ",\n"
           "  \"nonBlackPixelCount\": " + std::to_string(evidence.nonBlackPixelCount) + ",\n"
           "  \"maxChannelValue\": " + std::to_string(evidence.maxChannelValue) + ",\n"
           "  \"imageBytes\": " + std::to_string(evidence.imageBytes) + ",\n"
           "  \"imageFnv1a64\": \"" + digest + "\"\n"
           "}\n";
}

inline bool writePresentationEvidence(const std::string& path,
                                      const PresentationEvidence& evidence,
                                      uint64_t recordingSessionId,
                                      uint32_t frames) {
    return recordingSessionId != 0 && presentationEvidenceIsValid(evidence) &&
           writeSidecarText(path, presentationEvidenceJson(evidence, recordingSessionId, frames));
}

}  // namespace mdojo
