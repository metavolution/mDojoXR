#pragma once
//
// mgfx/pbr/CameraSchedule.h — N-keyframe camera path schedule
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — CameraSchedule in the schedule family
// ─────────────────────────────────────────────────────────────────────────────
//
// The schedule family in mgfx/pbr/:
//
//   SkySchedule      sequences N Atmosphere snapshots  — day arcs, moods
//   LightRigTimeline sequences N LightSourceRegistry   — moving light rigs
//   MaterialTimeline sequences N Material snapshots    — surface animation
//   CameraSchedule   sequences N CameraPose snapshots  — camera paths (this file)
//
// All four follow the identical contract: a sorted vector of keyframes at
// arbitrary parametric times in [0, 1], a loop policy (Cyclic or Clamp),
// a cycle span, and a `sample(t) → snapshot` method. The easing enum
// `SkyEasing` (Cosine, Smoothstep, Linear) is shared across all four.
//
// `TimelineDriver<CameraSchedule>` drives this schedule from the engine loop.
// The `cycleSpan()` accessor satisfies TimelineDriver<T>'s concept requirement.
//
// ─────────────────────────────────────────────────────────────────────────────
// LOOP POLICY DEFAULT — Clamp (not Cyclic)
// ─────────────────────────────────────────────────────────────────────────────
//
// SkySchedule defaults to Cyclic because day arcs loop naturally. Camera paths
// default to Clamp because most authored camera beats are one-shot: the camera
// arrives at a destination and stays. Orbit cameras and demo intro loops
// override to Cyclic explicitly.
//
// ─────────────────────────────────────────────────────────────────────────────
// COMPOSITION — layering a modifier over a base path
// ─────────────────────────────────────────────────────────────────────────────
//
// `blendCameraSchedules(base, modifier, t, weight)` evaluates both schedules
// at `t` and blends the resulting poses by `weight`. Useful for layering:
//
//   const auto orbitPath  = pbr::orbitDolly(radius, height);
//   const auto shakePath  = cameraShakeSchedule();  // small jitter arc
//   const float intensity = explosionProximity;
//   cam = pbr::blendCameraSchedules(orbitPath, shakePath, t, intensity);
//
// At weight=0 the result is base.sample(t) exactly; weight=1 gives modifier.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure pbr/ layer (P2). Depends on CameraSnapshot.h + SkySchedule.h (for
// SkyEasing) + STL only. No Vulkan, no engine, no scene graph. Trivially
// copyable; pass by value or const-ref.
//
// Sentinel discipline (P1):
//   * empty schedule          → sample(t) returns CameraPose{}
//   * single keyframe         → sample(t) returns that keyframe's pose verbatim
//   * exact keyframe match    → returns that keyframe's pose verbatim
//   * all-default poses       → sample(t) is the default CameraPose{} for all t
//
#include <cstddef>
#include <string>
#include <vector>

#include "CameraSnapshot.h"
#include "SkySchedule.h"   // reuse SkyEasing — the easing enum is domain-agnostic

namespace mgfx::pbr {

// ─── Loop policy ─────────────────────────────────────────────────────────────

enum class CameraLoopMode : std::uint8_t {
    Cyclic = 0,   // wraps modulo cycleSpan; last → first via the wrap segment
    Clamp  = 1,   // saturates to first/last pose outside the authored span (default)
};

// ─── Keyframe ─────────────────────────────────────────────────────────────────
//
// `easeIn` governs the *incoming* segment — the segment that ends at this
// keyframe. The first keyframe's easeIn is unused (no segment leads into it).
// Authoring easing per-keyframe means inserting a new keyframe between two
// existing ones is a single call, not a paired-vector dance.
//
struct CameraKeyframe {
    float       time   = 0.0f;
    CameraPose  pose{};
    SkyEasing   easeIn = SkyEasing::Cosine;   // shape of the segment ending here
    std::string name{};                        // debug / preset bookkeeping
};

// ─── Schedule ─────────────────────────────────────────────────────────────────

class CameraSchedule {
public:
    CameraSchedule() = default;

    // Append a keyframe. Maintains the sort-by-time invariant via insert at
    // upper_bound. Out-of-order insertions are O(N), but N is small in
    // practice (a cinematic path rarely needs more than ~12 beats).
    void add(float time, const CameraPose& p,
             SkyEasing easeIn = SkyEasing::Cosine, std::string name = {});

    // Bulk replace; sorts on entry to preserve the invariant.
    void setKeyframes(std::vector<CameraKeyframe> ks);

    void clear() noexcept { keyframes_.clear(); }

    // Loop policy + cycle span. cycleSpan is only consulted when loopMode is
    // Cyclic. Default 1.0 aligns with a normalised [0, 1] parametric range.
    void           setLoopMode(CameraLoopMode m) noexcept { loopMode_  = m; }
    CameraLoopMode loopMode()  const noexcept { return loopMode_; }
    void           setCycleSpan(float s) noexcept { cycleSpan_ = s > 0.0f ? s : 1.0f; }
    float          cycleSpan() const noexcept { return cycleSpan_; }

    // Sample the schedule at parametric time t. Behaviour matches SkySchedule:
    //   * empty                → CameraPose{}
    //   * single keyframe      → that pose verbatim
    //   * exact keyframe match → that pose verbatim
    //   * generic interior     → blendCameras(prev, next, eased(u))
    //   * Cyclic wrap segment  → blendCameras(last, first, eased(u))
    //   * Clamp out-of-span   → first/last pose verbatim
    CameraPose sample(float t) const noexcept;

    std::size_t size()  const noexcept { return keyframes_.size(); }
    bool        empty() const noexcept { return keyframes_.empty(); }
    const std::vector<CameraKeyframe>& keyframes() const noexcept { return keyframes_; }

private:
    std::vector<CameraKeyframe> keyframes_{};
    CameraLoopMode              loopMode_  = CameraLoopMode::Clamp;
    float                       cycleSpan_ = 1.0f;
};

// ─── Composition ──────────────────────────────────────────────────────────────
//
// Sample two schedules at `t`, blend the resulting poses by `weight ∈ [0, 1]`.
// weight=0 → base.sample(t) exactly; weight=1 → modifier.sample(t).
// Saturates weight to [0, 1] internally. Pure, noexcept.
//
//   const auto orbit = pbr::orbitDolly(5.0f, 1.5f);
//   const auto shake = cameraShakeSchedule();
//   const float intensity = std::min(blastRadius / kMaxRadius, 1.0f);
//   cam = pbr::blendCameraSchedules(orbit, shake, t, intensity);
//
CameraPose blendCameraSchedules(const CameraSchedule& base,
                                 const CameraSchedule& modifier,
                                 float t, float weight) noexcept;

// ─── Built-in presets ─────────────────────────────────────────────────────────
//
// Each returns a fully populated CameraSchedule. Named keyframes are
// self-documenting under a debugger; t values land on perceptually
// meaningful beat fractions.

// Orbit dolly: 8 keyframes on a horizontal circle of `radius` at `height`
// above the origin. Cyclic, cycleSpan = 1.0. Eye traces cos/sin on the
// XZ plane (angle = t × 2π); target is the origin. Right for demo
// turntables, XR intro fly-throughs, and scene orientation sequences.
// Cosine easing on each segment → constant perceived angular velocity
// without visible acceleration jitter at the keyframe seams.
CameraSchedule orbitDolly(float radius = 5.0f,
                           float height = 1.5f,
                           float fovY   = 0.872665f);

// Establisher push-in: 3 keyframes that move from a wide establishing
// shot toward `subject`. Clamp mode — camera settles at the close shot.
//
//   t=0.0 — wide:   eye at `wideR`  from subject, fovY boosted by 15% to
//                   exaggerate depth (the "arriving at the scene" moment).
//   t=0.5 — mid:    eye at midpoint, fovY back to authored value.
//   t=1.0 — close:  eye at `closeR` from subject. Smoothstep easing so the
//                   last segment snaps decisively to the close shot.
//
// The eye approaches from {0, height, +Z} — i.e. slightly right-of-centre,
// above, and in front of the subject in world space.
CameraSchedule establisherPushIn(math::vec3 subject = {0.0f, 0.0f, 0.0f},
                                  float wideR  = 12.0f,
                                  float closeR =  3.0f,
                                  float height =  2.0f,
                                  float fovY   = 0.872665f);

}  // namespace mgfx::pbr
