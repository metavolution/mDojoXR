#pragma once

#include "mgfx/Camera.h"

namespace mdojo {

// Bounded desktop test views only. Positions are world metres; these cameras
// observe the completed presentation without moving the tracked player or
// changing gameplay, audio listener, or recording. They are not headset views.
enum class DesktopInspectionView { Front, ObliqueLeft, ObliqueRight, Near, Birdseye };

[[nodiscard]] inline mgfx::Camera desktopInspectionView(
    mgfx::Camera player, DesktopInspectionView view) noexcept {
    if (view == DesktopInspectionView::Front) return player;
    if (view == DesktopInspectionView::Birdseye) {
        // Frame the default sanctuary/bridge's 24 x 24 m review envelope,
        // including the roof up to Y=5, at the Basic 55-degree FOV and
        // square/landscape aspect ratios. This is not arbitrary scene fitting.
        player.eye = {0.f, 32.f, 0.f};
        player.target = {0.f, 0.f, 0.f};
        // World Y is parallel to this view. Use north (-Z) as screen-up
        // so lookAt has a nondegenerate basis and X/Z edges are comparable.
        player.up = {0.f, 0.f, -1.f};
        return player;
    }
    if (view == DesktopInspectionView::Near) {
        player.eye = {0.f, 1.75f, -7.5f};
        player.target = {0.f, 1.75f, -10.5f};
        return player;
    }
    if (view != DesktopInspectionView::ObliqueLeft &&
        view != DesktopInspectionView::ObliqueRight) return player;
    // A 30-degree yaw, at the standard standing desktop eye position. Keep
    // projection, up and clip planes from the existing player camera.
    constexpr float cosine30 = 0.8660254037844386f;
    const float x = view == DesktopInspectionView::ObliqueLeft ? -.5f : .5f;
    player.eye = {0.f, 1.75f, .3f};
    player.target = player.eye + mgfx::math::vec3(x, 0.f, -cosine30);
    return player;
}

} // namespace mdojo
