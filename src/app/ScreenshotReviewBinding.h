#pragma once

// Cold review binding consumes completed capture values and a published image.
// Keep persistence/JSON dependencies here, outside the native capture bridge;
// finalization needs no FrameLoop or readback owner to describe retained facts.

#include <cstdint>
#include <optional>
#include <string>

#include "app/ScreenshotEvidence.h"
#include "persistence/PresentationEvidenceWriter.h"

namespace mdojo {

// Sidecar evidence is admitted only after both independent truths exist: a
// successfully published image and a completed recording identity. A rendered
// image without a recordable session remains an image, never a review artifact.
inline std::optional<PresentationEvidence> bindPublishedScreenshotEvidence(
    ScreenshotEvidence& evidence, const std::string& imagePath,
    std::uint32_t requestedFrame, bool recordingEligible) {
    if (!evidence.succeeded() || !recordingEligible) return std::nullopt;

    const PresentationCaptureStamp* stamp = evidence.captureStamp();
    const ScreenshotPublicationReceipt* receipt = evidence.publicationReceipt();
    if (stamp == nullptr || !stamp->valid() ||
        evidence.publishedWidth() == 0 || evidence.publishedHeight() == 0 ||
        receipt == nullptr || !receipt->valid()) {
        evidence.markBindingFailure();
        return std::nullopt;
    }

    PresentationEvidence described;
    // Finalization may run after the image path was replaced. A valid PPM is
    // not sufficient: shape and bytes must match the writer's retained receipt.
    if (!describePublishedPresentationImage(imagePath, requestedFrame, described, receipt->imageBytes) ||
        described.imageWidth != evidence.publishedWidth() ||
        described.imageHeight != evidence.publishedHeight() ||
        described.imageBytes != receipt->imageBytes ||
        described.imageFnv1a64 != receipt->imageFnv1a64) {
        evidence.markBindingFailure();
        return std::nullopt;
    }
    bindPresentationCaptureStamp(described, *stamp);
    // Apply the writer's complete contract here too, so inconsistent optional
    // recorded inputs produce a typed binding failure rather than a later
    // outcome-publication failure.
    if (!presentationEvidenceIsValid(described)) {
        evidence.markBindingFailure();
        return std::nullopt;
    }
    return described;
}

} // namespace mdojo
