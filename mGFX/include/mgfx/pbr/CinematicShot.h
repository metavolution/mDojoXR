#pragma once
//
// mgfx/pbr/CinematicShot.h — multi-timeline scene bundle
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why a bundle
// ─────────────────────────────────────────────────────────────────────────────
//
// A "cinematic shot" is a moment in a scene where camera, sky, and lighting
// all evolve together under a single shared clock. The mGFX schedule family
// already expresses each channel individually (CameraSchedule, SkySchedule,
// LightRigTimeline); `CinematicShot` is a thin data bundle that groups them so
// the Engine can install all three with one call and advance all three with one
// `dt` tick:
//
//   auto shot = pbr::CinematicShot{
//       .camera   = pbr::orbitDolly(5.0f, 1.5f),
//       .sky      = pbr::SkySchedule{ /* dawn → noon → dusk */ },
//       .lightRig = pbr::LightRigTimeline{ /* day-arc rig */ },
//   };
//   engine.setCinematicShot(shot, /*cycleSeconds=*/30.0f);
//
//   // Game loop:
//   engine.advanceCinematicTime(dt);
//   engine.runFrame(toEngineCamera(engine.sampledCamera()), drawFn);
//
// ─────────────────────────────────────────────────────────────────────────────
// DESIGN RULE — camera is always present; sky + lightRig are optional
// ─────────────────────────────────────────────────────────────────────────────
//
// A shot without a camera is meaningless — camera is the defining property
// of a shot. Sky and lighting are scene-wide singletons that may or may not
// need to change during a particular shot. Making them `std::optional` lets the
// engine defer to whatever sky/lighting was already installed (manual or a
// prior shot) rather than forcing an override.
//
//   CinematicShot camOnly{ .camera = establisherPushIn(subject) };
//   engine.setCinematicShot(camOnly, 12.0f);
//   // Sky + lights remain whatever they were — no change.
//
// ─────────────────────────────────────────────────────────────────────────────
// MUTUAL EXCLUSIVITY — same rule as the individual drivers
// ─────────────────────────────────────────────────────────────────────────────
//
// `setCinematicShot` calls `setCameraSchedule`, `setSkySchedule`, and
// `setLightRigTimeline` internally. Those three methods carry the same mutual-
// exclusivity contract they have individually: don't mix CinematicShot with
// per-frame manual `setAtmosphere` / `setLights` / `advanceCameraTime` calls.
// `clearCinematicShot()` clears all three drivers at once.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure pbr/ layer (P2). Depends on CameraSchedule.h, SkySchedule.h,
// LightRigTimeline.h only. No Vulkan, no engine.
//
// Trivially copyable — all three schedule types own their keyframe vectors, so
// a `CinematicShot` copy is a deep copy. Pass by const-ref to `setCinematicShot`
// to avoid the copy at the install site.
//
#include <optional>

#include "CameraSchedule.h"
#include "ColorGradeSchedule.h"
#include "LightRigTimeline.h"
#include "SkySchedule.h"

namespace mgfx::pbr {

// ─── Bundle ───────────────────────────────────────────────────────────────────
//
// The four cinematic axes under one shared clock: where the camera is (camera),
// what the sky does (sky), how the lights are rigged (lightRig), and how the
// final image is graded (grade). Camera is the defining axis; the other three
// are std::optional so a shot overrides only the channels it cares about and
// defers the rest to whatever was already installed.
//
// The `grade` channel produces a pbr::ColorGrade per frame. The app-layer
// bridge copies it into PostProcessConfig (see ColorGrade.h for the 1:1 field
// mapping) — pbr/ stays free of any upward dependency on the post config.

struct CinematicShot {
    CameraSchedule                    camera{};    // required — defines the shot
    std::optional<SkySchedule>        sky{};       // optional — override sky animation
    std::optional<LightRigTimeline>   lightRig{};  // optional — override lighting animation
    std::optional<ColorGradeSchedule> grade{};     // optional — override the look/grade

    // True iff the sky channel is populated.
    bool hasSky()      const noexcept { return sky.has_value(); }

    // True iff the lighting channel is populated.
    bool hasLightRig() const noexcept { return lightRig.has_value(); }

    // True iff the color-grade channel is populated.
    bool hasGrade()    const noexcept { return grade.has_value(); }

    // True iff the camera schedule has no keyframes (sentinel empty-shot test).
    // A shot with zero keyframes is valid — `engine.sampledCamera()` will return
    // the CameraPose{} sentinel (5 units back along +Z, looking at origin).
    bool empty()       const noexcept { return camera.empty(); }
};

}  // namespace mgfx::pbr
