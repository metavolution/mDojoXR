#pragma once
//
// mgfx/pbr/ColorGradeSchedule.h — N-keyframe color-grade timeline
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — ColorGradeSchedule in the schedule family
// ─────────────────────────────────────────────────────────────────────────────
//
//   SkySchedule        sequences N Atmosphere snapshots  — day arcs, moods
//   LightRigTimeline   sequences N LightSourceRegistry   — moving light rigs
//   MaterialTimeline   sequences N Material snapshots     — surface animation
//   CameraSchedule     sequences N CameraPose snapshots   — camera paths
//   ColorGradeSchedule sequences N ColorGrade snapshots   — the *look* over time
//
// Identical contract to the rest of the family: a sorted vector of keyframes at
// parametric times, a loop policy (Cyclic or Clamp), a cycle span, and a
// `sample(t) → ColorGrade` method. The shared `SkyEasing` enum shapes each
// segment; sampling delegates to the shared detail::sampleKeyframes.
// `TimelineDriver<ColorGradeSchedule>` drives it from the engine loop;
// `cycleSpan()` satisfies the TimelineDriver<T> concept.
//
// Wiring: the app copies `schedule.sample(t)` into PostProcessConfig each frame
// (see ColorGrade.h for the field mapping). One authored ColorGradeSchedule
// therefore animates exposure, tonemap curve, and the full ASC-CDL grade —
// e.g. a scene that warms into golden hour then cools into a desaturated night.
// A CinematicShot carries one as its optional `grade` channel.
//
// Loop policy defaults to Clamp (authored grade beats are usually one-shot: the
// look arrives and holds). Day/night cycles override to Cyclic explicitly.
//
// Pure pbr/ layer (P2). Depends on ColorGrade.h + SkySchedule.h (for SkyEasing)
// + STL only. Trivially copyable.
//
// Sentinel discipline (P1):
//   * empty schedule       → sample(t) returns ColorGrade{} (the identity look)
//   * single keyframe      → that grade verbatim
//   * exact keyframe match → that grade verbatim
//   * all-neutral grades   → sample(t) is the identity look for all t
//
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ColorGrade.h"
#include "SkySchedule.h"   // reuse SkyEasing + easeCurve — domain-agnostic

namespace mgfx::pbr {

// ─── Loop policy ─────────────────────────────────────────────────────────────

enum class GradeLoopMode : std::uint8_t {
    Cyclic = 0,   // wraps modulo cycleSpan; last → first via the wrap segment
    Clamp  = 1,   // saturates to first/last grade outside the authored span
};

// ─── Keyframe ────────────────────────────────────────────────────────────────
//
// `easeIn` governs the segment that *ends* at this keyframe. The first
// keyframe's easeIn is unused (no segment leads into it).
//
struct GradeKeyframe {
    float       time   = 0.0f;
    ColorGrade  grade{};
    SkyEasing   easeIn = SkyEasing::Cosine;   // shape of the segment ending here
    std::string name{};                        // debug / preset bookkeeping
};

// ─── Schedule ────────────────────────────────────────────────────────────────

class ColorGradeSchedule {
public:
    ColorGradeSchedule() = default;

    // Append a keyframe, maintaining the sort-by-time invariant via insert at
    // upper_bound. N is small in practice (a grade rarely needs many beats).
    void add(float time, const ColorGrade& g,
             SkyEasing easeIn = SkyEasing::Cosine, std::string name = {});

    // Bulk replace; sorts on entry to preserve the invariant.
    void setKeyframes(std::vector<GradeKeyframe> ks);

    void clear() noexcept { keyframes_.clear(); }

    void          setLoopMode(GradeLoopMode m) noexcept { loopMode_  = m; }
    GradeLoopMode loopMode()  const noexcept { return loopMode_; }
    void          setCycleSpan(float s) noexcept { cycleSpan_ = s > 0.0f ? s : 1.0f; }
    float         cycleSpan() const noexcept { return cycleSpan_; }

    // Sample the schedule at parametric time t (delegates to the shared
    // detail::sampleKeyframes — see the family contract above).
    ColorGrade sample(float t) const noexcept;

    std::size_t size()  const noexcept { return keyframes_.size(); }
    bool        empty() const noexcept { return keyframes_.empty(); }
    const std::vector<GradeKeyframe>& keyframes() const noexcept { return keyframes_; }

private:
    std::vector<GradeKeyframe> keyframes_{};
    GradeLoopMode              loopMode_  = GradeLoopMode::Clamp;
    float                      cycleSpan_ = 1.0f;
};

// ─── Composition ─────────────────────────────────────────────────────────────
//
// Sample two schedules at `t`, blend the resulting grades by `weight ∈ [0, 1]`.
// weight=0 → base.sample(t); weight=1 → modifier.sample(t). Useful for fading a
// dramatic look in over a neutral base as an event ramps. Pure, noexcept.
//
ColorGrade blendColorGradeSchedules(const ColorGradeSchedule& base,
                                    const ColorGradeSchedule& modifier,
                                    float t, float weight) noexcept;

// ─── Built-in presets ────────────────────────────────────────────────────────

// Day → night look cycle: 4 keyframes on a normalised [0, 1] loop.
//   t=0.00 dawn         — soft warm, low strength
//   t=0.25 midday       — neutral (identity look)
//   t=0.50 golden hour  — strong warm grade
//   t=0.75 dusk         — cool grade (AGX)
// Cyclic, cycleSpan = 1.0, so t=0.75 wraps back into dawn.
ColorGradeSchedule dayNightCycleGrade();

}  // namespace mgfx::pbr
