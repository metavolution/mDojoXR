// mgfx/src/pbr/CameraSchedule.cpp — N-keyframe camera path schedule + presets.
//
// The implementation mirrors SkySchedule.cpp structurally: sorted-vector
// keyframes, upper_bound bracket search, per-segment easeCurve(), Cyclic wrap
// or Clamp policy. The only domain-specific change is the blend primitive:
// blendCameras() uses lerp for position channels and slerpUnit() for the up
// vector, while SkySchedule uses blendAtmosphere() for its field set.
//
#include "mgfx/pbr/CameraSchedule.h"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

namespace mgfx::pbr {

// ─────────────────────────────────────────────────────────────────────────────
// slerpUnit — short-arc slerp on the unit sphere
// ─────────────────────────────────────────────────────────────────────────────
//
// The standard slerp formula:
//   result = sin((1-t)·Ω) / sin(Ω) · a  +  sin(t·Ω) / sin(Ω) · b
// where Ω = acos(a·b).
//
// sin(Ω) approaches 0 in two degenerate cases:
//
//   1. Near-parallel (dot > 0.9995, Ω ≈ 0):
//      Fallback: normalize(lerp(a, b, t)). Geometrically identical to slerp
//      at small angles; avoids the sinΩ→0 division.
//
//   2. Antipodal (dot < -0.9995, Ω ≈ π, sin(π) = 0):
//      No unique shortest arc exists. We pick one by routing through a
//      perpendicular axis at t=0.5. With omega_half = π/2, sin(π/2) = 1,
//      so both half-slrps reduce to the pure cos/sin form:
//        result_half = cos(t2·π/2)·p + sin(t2·π/2)·q
//      where p and q are the half's endpoints (a→perp or perp→b).
//
math::vec3 slerpUnit(math::vec3 a, math::vec3 b, float t) noexcept {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;

    const float d = glm::clamp(glm::dot(a, b), -1.0f, 1.0f);

    // Case 1 — nearly parallel: normalize(lerp) is stable and correct.
    if (d > 0.9995f) {
        return glm::normalize(a + t * (b - a));
    }

    // Case 2 — antipodal: route through a perpendicular midpoint at t=0.5.
    // The perpendicular is chosen by crossing a with a world-axis that is
    // not parallel to a (fallback from +X to +Y if +X is too close).
    if (d < -0.9995f) {
        const math::vec3 perp = glm::normalize(
            std::abs(a.x) < 0.9f
                ? glm::cross(a, math::vec3{1.0f, 0.0f, 0.0f})
                : glm::cross(a, math::vec3{0.0f, 1.0f, 0.0f}));
        // Both half-slrps have omega = π/2, sinOmega = 1.
        // The general formula reduces to: cos(t2·π/2)·p + sin(t2·π/2)·q.
        constexpr float kHalfPi = 1.5707963267948966f;
        const float t2  = (t < 0.5f) ? t * 2.0f : (t - 0.5f) * 2.0f;
        const math::vec3& p = (t < 0.5f) ? a    : perp;
        const math::vec3& q = (t < 0.5f) ? perp : b;
        return std::cos(t2 * kHalfPi) * p + std::sin(t2 * kHalfPi) * q;
    }

    // General case — non-degenerate short-arc slerp.
    const float omega    = std::acos(d);
    const float sinOmega = std::sin(omega);
    return (std::sin((1.0f - t) * omega) / sinOmega) * a
         + (std::sin(t * omega)          / sinOmega) * b;
}

// ─────────────────────────────────────────────────────────────────────────────
// blendCameras
// ─────────────────────────────────────────────────────────────────────────────
//
// Field strategy (see CameraSnapshot.h for the rationale):
//   eye, target  — lerp: world-space positions, no unit constraint
//   up           — slerpUnit: must remain on S² for a valid view matrix
//   fovYRad      — lerp + clamp [1°, 179°]: frustum must stay open and sub-180°
//   znear, zfar  — lerp + clamp > 0, zfar > znear: prevents inverted frustum
//
CameraPose blendCameras(const CameraPose& a, const CameraPose& b, float t) noexcept {
    const float u = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);

    CameraPose out;
    out.eye    = glm::mix(a.eye,    b.eye,    u);
    out.target = glm::mix(a.target, b.target, u);

    // Normalize defensively — authored poses should have unit up, but
    // numeric drift from lerp accumulation could shrink it slightly.
    const math::vec3 ua = glm::length(a.up) > 1e-6f ? glm::normalize(a.up) : math::vec3{0,1,0};
    const math::vec3 ub = glm::length(b.up) > 1e-6f ? glm::normalize(b.up) : math::vec3{0,1,0};
    out.up = slerpUnit(ua, ub, u);

    // Clamp FoV to [1°, 179°] in radians (≈ 0.01745…, 3.12413…).
    // Outside this range the projection matrix becomes singular or inverted.
    constexpr float kMinFov = 0.017453292519943f;  // 1° in radians
    constexpr float kMaxFov = 3.124139146341561f;  // 179° in radians
    out.fovYRad = std::fmax(kMinFov, std::fmin(kMaxFov,
                      a.fovYRad + u * (b.fovYRad - a.fovYRad)));

    // Clamp znear > 0, zfar > znear.
    out.znear = std::fmax(1e-4f,
                          a.znear + u * (b.znear - a.znear));
    out.zfar  = std::fmax(out.znear + 1e-3f,
                          a.zfar  + u * (b.zfar  - a.zfar));
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// Local helpers
// ─────────────────────────────────────────────────────────────────────────────

namespace {

// Wrap a parametric `t` into [0, span). Identical to SkySchedule.cpp::wrap.
float wrap(float t, float span) noexcept {
    const float r = std::fmod(t, span);
    return r < 0.0f ? r + span : r;
}

}  // anonymous namespace

// ─────────────────────────────────────────────────────────────────────────────
// CameraSchedule
// ─────────────────────────────────────────────────────────────────────────────

void CameraSchedule::add(float time, const CameraPose& p,
                          SkyEasing easeIn, std::string name) {
    CameraKeyframe kf;
    kf.time   = time;
    kf.pose   = p;
    kf.easeIn = easeIn;
    kf.name   = std::move(name);

    auto it = std::upper_bound(keyframes_.begin(), keyframes_.end(), kf,
        [](const CameraKeyframe& lhs, const CameraKeyframe& rhs) {
            return lhs.time < rhs.time;
        });
    keyframes_.insert(it, std::move(kf));
}

void CameraSchedule::setKeyframes(std::vector<CameraKeyframe> ks) {
    std::stable_sort(ks.begin(), ks.end(),
        [](const CameraKeyframe& lhs, const CameraKeyframe& rhs) {
            return lhs.time < rhs.time;
        });
    keyframes_ = std::move(ks);
}

// sample() — logic is structurally identical to SkySchedule::sample().
// `blendAtmosphere` is replaced by `blendCameras`; sentinel default is
// `CameraPose{}` instead of `Atmosphere{}`.
CameraPose CameraSchedule::sample(float t) const noexcept {
    if (keyframes_.empty()) {
        return CameraPose{};                           // P1 sentinel default
    }
    if (keyframes_.size() == 1) {
        return keyframes_.front().pose;                // verbatim — no blend
    }

    const CameraKeyframe& first = keyframes_.front();
    const CameraKeyframe& last  = keyframes_.back();

    // ─── Out-of-span handling ─────────────────────────────────────────────
    if (loopMode_ == CameraLoopMode::Clamp) {
        if (t <= first.time) return first.pose;
        if (t >= last.time)  return last.pose;
    } else {
        // Cyclic: wrap t into [first.time, first.time + cycleSpan_).
        const float phase = wrap(t - first.time, cycleSpan_);
        t = first.time + phase;
    }

    // ─── Bracket search ───────────────────────────────────────────────────
    // upper_bound returns the first keyframe with time strictly > t.
    auto upper = std::upper_bound(keyframes_.begin(), keyframes_.end(), t,
        [](float key, const CameraKeyframe& kf) { return key < kf.time; });

    if (upper == keyframes_.begin()) {
        // t landed in the pre-first slice; only reachable in Cyclic mode
        // (the Clamp path returned above). Treat as the wrap segment.
        if (loopMode_ == CameraLoopMode::Cyclic) {
            const float wrapStart = last.time;
            const float wrapEnd   = first.time + cycleSpan_;
            const float dur       = wrapEnd - wrapStart;
            const float u  = dur > 1e-9f
                               ? (t + cycleSpan_ - wrapStart) / dur
                               : 0.0f;
            return blendCameras(last.pose, first.pose, easeCurve(u, first.easeIn));
        }
        return first.pose;
    }
    if (upper == keyframes_.end()) {
        // t past the last authored keyframe — only reachable in Cyclic mode.
        const float wrapStart = last.time;
        const float wrapEnd   = first.time + cycleSpan_;
        const float dur       = wrapEnd - wrapStart;
        const float u  = dur > 1e-9f ? (t - wrapStart) / dur : 0.0f;
        return blendCameras(last.pose, first.pose, easeCurve(u, first.easeIn));
    }

    const CameraKeyframe& next = *upper;
    const CameraKeyframe& prev = *(upper - 1);
    const float dur = next.time - prev.time;
    if (dur <= 1e-9f) {
        // Degenerate co-located keyframes: next is the tiebreaker.
        return next.pose;
    }
    const float u  = (t - prev.time) / dur;
    return blendCameras(prev.pose, next.pose, easeCurve(u, next.easeIn));
}

// ─────────────────────────────────────────────────────────────────────────────
// blendCameraSchedules
// ─────────────────────────────────────────────────────────────────────────────

CameraPose blendCameraSchedules(const CameraSchedule& base,
                                 const CameraSchedule& modifier,
                                 float t, float weight) noexcept {
    const float w = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
    return blendCameras(base.sample(t), modifier.sample(t), w);
}

// ─────────────────────────────────────────────────────────────────────────────
// Built-in presets
// ─────────────────────────────────────────────────────────────────────────────

CameraSchedule orbitDolly(float radius, float height, float fovY) {
    CameraSchedule s;
    s.setLoopMode(CameraLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    // 8 evenly spaced keyframes on the horizontal circle y = height,
    // angle = t × 2π. eye traces cos/sin on XZ; target stays at origin.
    // Cosine easing at each keyframe → continuous angular velocity around
    // the seams; the eye never visibly accelerates or decelerates.
    constexpr float k2Pi = 6.28318530717958647692f;
    constexpr int   kN   = 8;
    const char* names[kN] = {
        "front", "front_right", "right", "back_right",
        "back",  "back_left",   "left",  "front_left"
    };
    for (int i = 0; i < kN; ++i) {
        const float fi    = static_cast<float>(i);
        const float angle = (fi / static_cast<float>(kN)) * k2Pi;
        CameraPose p;
        p.eye    = { std::cos(angle) * radius, height, std::sin(angle) * radius };
        p.target = { 0.0f, 0.0f, 0.0f };
        p.up     = { 0.0f, 1.0f, 0.0f };
        p.fovYRad = fovY;
        p.znear   = radius * 0.01f;   // scale near plane with orbit radius
        p.zfar    = radius * 20.0f;   // scale far  plane with orbit radius
        s.add(fi / static_cast<float>(kN), p, SkyEasing::Cosine, names[i]);
    }
    return s;
}

CameraSchedule establisherPushIn(math::vec3 subject,
                                  float wideR, float closeR,
                                  float height, float fovY) {
    CameraSchedule s;
    s.setLoopMode(CameraLoopMode::Clamp);
    s.setCycleSpan(1.0f);

    // The camera approaches from {0, height, +radius} relative to subject,
    // looking straight at subject. Slightly off-centre by approaching from
    // +Z (the screen-facing direction in the default coordinate system),
    // which avoids a head-on approach that reads as "documentary" rather
    // than "cinematic".
    //
    // FoV: the wide shot gets +15% FoV (exaggerates depth — the classic
    // "big world around the small subject" feel). Mid and close return to
    // the authored fovY.
    const float wideFov = std::fmin(3.124139f, fovY * 1.15f);  // cap at 179°
    const float midR    = (wideR + closeR) * 0.5f;

    // t=0.0 — wide: far back, boosted FoV.
    {
        CameraPose p;
        p.eye     = subject + math::vec3{0.0f, height, wideR};
        p.target  = subject;
        p.up      = {0.0f, 1.0f, 0.0f};
        p.fovYRad = wideFov;
        p.znear   = wideR * 0.005f;
        p.zfar    = wideR * 30.0f;
        s.add(0.0f, p, SkyEasing::Cosine, "wide");
    }
    // t=0.5 — mid: halfway in, normal FoV.
    {
        CameraPose p;
        p.eye     = subject + math::vec3{0.0f, height, midR};
        p.target  = subject;
        p.up      = {0.0f, 1.0f, 0.0f};
        p.fovYRad = fovY;
        p.znear   = midR * 0.005f;
        p.zfar    = midR * 30.0f;
        s.add(0.5f, p, SkyEasing::Cosine, "mid");
    }
    // t=1.0 — close: settled at the close shot. Smoothstep easing on the
    // final segment so the push-in snaps decisively to the close position
    // rather than drifting in with the cosine's slow tail.
    {
        CameraPose p;
        p.eye     = subject + math::vec3{0.0f, height, closeR};
        p.target  = subject;
        p.up      = {0.0f, 1.0f, 0.0f};
        p.fovYRad = fovY;
        p.znear   = closeR * 0.01f;
        p.zfar    = closeR * 50.0f;
        s.add(1.0f, p, SkyEasing::Smoothstep, "close");
    }
    return s;
}

}  // namespace mgfx::pbr
