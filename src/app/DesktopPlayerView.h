#pragma once

// A WSI view of completed player-world tracking, not a second navigation owner.
// Replay retains each frame's originating source kind, so recorded LiveXR uses
// the same head-following orientation as current LiveXR. Native Quest stereo
// continues to resolve its own eye poses and compositor projection separately.

#include "app/PresentationFeedback.h"
#include "mgfx/Camera.h"
#include "render/DojoSceneLayout.h"
#include "tracking/DesktopViewFraming.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

[[nodiscard]] inline mgfx::Camera desktopPlayerView(
    const TrackingFrame& tracking,
    const PresentationFeedbackFrame& feedback,
    bool basicGame) {
    const DojoPreviewCamera preview = dojoPreviewCamera();
    mgfx::Camera camera;
    camera.eye = preview.eye;
    camera.target = preview.target;
    camera.fovYRad = preview.fovYRad;

    if (tracking.sourceKind == static_cast<std::uint8_t>(TrackingSourceKind::LiveXR)) {
        // Feedback's trusted, normalized pose already includes player navigation.
        // Rotate forward AND up: roll and looking vertically stay well-defined,
        // unlike a head-facing lookAt combined with an always-world-up vector.
        camera.eye = feedback.listener;
        camera.target = camera.eye +
            feedback.listenerRotation * glm::vec3(0.0f, 0.0f, -1.0f);
        camera.up = feedback.listenerRotation * glm::vec3(0.0f, 1.0f, 0.0f);
    } else if (basicGame) {
        camera.eye = feedback.listener + kDesktopBasicEyeOffset;
        // Center and level the desktop view without changing tracked poses.
        camera.target = feedback.listener + kDesktopBasicTargetOffset;
    }
    // WSI has no native XR eye transform. Applying navigation again here would
    // double-turn the already-projected head pose supplied by feedback.
    return camera;
}

} // namespace mdojo
