#pragma once

// Scene placement rules for the desktop dojo preview.
//
// These are authored presentation transforms. They deliberately live outside
// the app loop so asset-specific placement knowledge does not blur lifecycle,
// tracking, or gameplay ownership.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "assets/DojoAssetIdentity.h"
#include "assets/DojoAssetLibrary.h"
#include "gameplay/SaberController.h"
#include "render/DojoFloor.h"
#include "render/DojoRenderState.h"
#include "tracking/DesktopViewFraming.h"

namespace mdojo {

// Shared vertical anchor. dojoRoomPlacement lifts the glb by kDojoRoomFloorLift;
// the interior deck the player stands on ends up at kDojoDeckY in world space.
//
// The deck height is MEASURED, not read from the asset AABB: room01-complete.glb's
// AABB is dominated by its huge space-backdrop plane (half-extent ~45 in Y), so
// aabbMin ≈ -38 — nowhere near the interior floor. There is no per-mesh "floor"
// bound exposed to isolate it. Expressing the deck relative to the shared lift is
// the robust compromise: re-placing the room (changing the lift) moves the hex
// floor overlay with it automatically. DojoFloor.h owns the shared anchor used
// by both environment and optional target-grounding presentation.
// ── Room envelope: the shared spatial spec every procedural piece reads ───
//
// The desktop preview composes several *procedural* environment pieces — the
// hex-tiled deck, the energy grout, the starfield, and (new) the LED light bars
// — plus an OPTIONAL room glb. To keep those pieces working whether or not a glb
// is loaded (fully procedural --basic-game vs. an authored hall), they must not
// hard-code positions; they read this envelope instead. It is the one place that
// answers "where is the floor / ceiling / how big is the play space", so a future
// fully-procedural room, or a per-asset override derived from a *trusted* bound,
// slots in by producing a different envelope — no piece changes.
struct DojoRoomEnvelope {
    float floorY   = kDojoDeckY;             // deck height (hex floor sits here)
    float ceilingY = kDojoDeckY + 4.0f;      // for ceiling / upper-wall LED bars
    float halfX    = 7.0f;                    // interior footprint half-width
    float halfZ    = 10.0f;                   // interior footprint half-depth
    float forwardZ = -2.0f;                   // footprint centre (matches the deck nudge)
};

// Per-room envelope selection. The glb AABB is backdrop-polluted (see kDojoDeckY)
// so envelopes are authored per asset. An empty path = the fully-procedural room
// (no glb): a clean box sized for the shell. A known glb returns dimensions tuned
// so the LED bars hug *its* interior walls. Unknown assets fall back to the
// authored default. New rooms slot in as another branch — no piece changes.
inline DojoRoomEnvelope dojoRoomEnvelope(std::string_view roomAssetPath) {
    DojoRoomEnvelope e;  // authored default
    if (roomAssetPath.empty()) {
        e.halfX = 6.0f;  e.halfZ = 9.0f;   e.ceilingY = kDojoDeckY + 4.6f;  // procedural box
    } else if (dojoRoomIsDefaultRoom01(roomAssetPath) || dojoRoomIsRoom01s(roomAssetPath)) {
        // Initial copy parity; future Room 01s layout changes remain explicit.
        e.halfX = 7.5f;  e.halfZ = 11.0f;  e.ceilingY = kDojoDeckY + 4.2f;
    }
    return e;
}

inline mgfx::math::mat4 dojoRoomPlacement() {
    using namespace mgfx;

    // room01-complete.glb is authored human-scale (about a 30m hall), but its
    // AABB includes a huge space backdrop. Keep native scale, lift the
    // interior floor to the shared deck anchor, and rotate so the hall extends
    // in front of the player.
    return glm::rotate(glm::translate(math::mat4(1.0f),
                                      math::vec3(0.0f, kDojoRoomFloorLift, 0.0f)),
                       glm::pi<float>(), math::vec3(0.0f, 1.0f, 0.0f));
}

// Placement for the procedural hex-tiled floor overlay (render/DojoHexFloor.h).
// dojoRoomPlacement lifts the glb interior floor to y≈0, so the overlay sits a
// hair above that ("one pixel higher") to tile the visible deck without
// z-fighting, nudged forward so the pattern covers the play space receding into
// the hall. Also serves as the whole floor when the room asset is missing.
inline mgfx::math::mat4 dojoHexFloorPlacement() {
    using namespace mgfx;
    // Anchored to the shared deck height (derived from the room's placement lift),
    // nudged forward so the tiling covers the play space receding into the hall.
    return glm::translate(math::mat4(1.0f), math::vec3(0.0f, kDojoDeckY, -2.0f));
}

// ── Starfield background (render/DojoStarfield.h) ────────────────────────
// Configurable static-or-drifting starfield. spinRadPerSec = 0 → a fixed field;
// a small positive value gives a slow "the station is rotating" drift. The spin
// is fed SIM time (deterministic under replay) so the visual goldens stay stable.
struct DojoStarfieldConfig {
    bool             enabled       = true;
    float            spinRadPerSec = 0.006f;                      // ~1 turn / 17 min
    mgfx::math::vec3 spinAxis      = mgfx::math::vec3(0.08f, 1.0f, 0.04f);
};

inline mgfx::math::mat4 dojoStarfieldTransform(float timeSeconds,
                                               const DojoStarfieldConfig& cfg) {
    using namespace mgfx;
    if (!cfg.enabled || cfg.spinRadPerSec == 0.0f) return math::mat4(1.0f);
    const auto axis = cfg.spinAxis;
    if (!std::isfinite(timeSeconds) || !std::isfinite(cfg.spinRadPerSec) ||
        !std::isfinite(axis.x) || !std::isfinite(axis.y) || !std::isfinite(axis.z)) {
        return math::mat4(1.0f);
    }
    const float angle = timeSeconds * cfg.spinRadPerSec;
    const float axisScale = std::max({std::abs(axis.x), std::abs(axis.y), std::abs(axis.z)});
    if (!std::isfinite(angle) || axisScale == 0.0f) return math::mat4(1.0f);
    // Scaling first prevents overflow or underflow when normalizing a finite axis.
    return glm::rotate(math::mat4(1.0f), angle, glm::normalize(axis / axisScale));
}

// Authored composition for the fixed desktop-preview camera (non-basic-game
// modes; --basic-game overrides with a head-following view every frame).
// Plain struct, not mgfx::Camera, so the layout contract test can validate
// composition invariants without pulling in the engine.
struct DojoPreviewCamera {
    mgfx::math::vec3 eye;
    mgfx::math::vec3 target;
    float fovYRad;
};

inline DojoPreviewCamera dojoPreviewCamera() {
    using namespace mgfx;
    // Keep the desktop preview at standing eye height, looking straight down
    // the hall. This is presentation only; it does not move the player.
    return DojoPreviewCamera{
        .eye     = math::vec3(0.0f, 1.50f, 1.6f),
        .target  = math::vec3(0.0f, 1.50f, -0.6f),
        .fovYRad = math::radians(kDesktopViewFovYDegrees),
    };
}

// Room appearance is intentionally absent from this spatial-layout module.
// Imported and procedural-room material art direction is compiled by SceneStyle
// before GPU adoption; this file owns placement/envelope facts only.

inline mgfx::math::mat4 dojoSaberHandleFit(const LoadedAsset& saber) {
    if (saber.valid &&
        saber.saberPresentation.status == DojoSaberPresentationPrepStatus::Applied &&
        saber.saberPresentation.handleBounds) {
        // Positive Z is the pommel, negative Z the emitter. Translate the
        // actual pommel to grip zero, then scale the actual axial length to
        // the canonical handle length. This closes the AABB-induced air gap.
        return dojoSaberHandleFitFromBounds(*saber.saberPresentation.handleBounds)
            .value_or(mgfx::math::mat4(1.0f));
    }
    // Fit the exact handle-only publication candidate, not the source GLB's
    // full handle+authored-blade AABB. The target length is the same grip ->
    // emitter distance used by canonical SaberController geometry.
    const AssetCpuSummary& published = saber.presentationSummary.hasBounds
        ? saber.presentationSummary
        : saber.summary;
    const float fittedLength =
        saber.saberPresentation.status == DojoSaberPresentationPrepStatus::Applied
            ? SaberController::kEmitterOffsetFromGrip
            : SaberController::kTipReachFromGrip;
    return (saber.valid && published.hasBounds)
        ? saberModelFitToGrip(published.aabbMin, published.aabbMax,
                              dojoSaberModelBladeAxis(), fittedLength)
        : mgfx::math::mat4(1.0f);
}

}  // namespace mdojo
