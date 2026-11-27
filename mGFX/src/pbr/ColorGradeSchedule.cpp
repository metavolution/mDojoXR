// mgfx/src/pbr/ColorGradeSchedule.cpp — the ASC-CDL host reference, the grade
// blend primitive, the N-keyframe schedule, and built-in presets.
//
// sample() delegates to the shared detail::sampleKeyframes (KeyframeSampler.h),
// so the empty/single/Clamp/Cyclic/bracket branch logic is written once for the
// whole schedule family rather than copy-pasted here.
//
#include "mgfx/pbr/ColorGradeSchedule.h"
#include "mgfx/pbr/KeyframeSampler.h"

#include <glm/glm.hpp>

namespace mgfx::pbr {

// ─────────────────────────────────────────────────────────────────────────────
// applyCDL — host reference for the shader's colorGrading block
// ─────────────────────────────────────────────────────────────────────────────

math::vec3 applyCDL(const math::vec3& linear, const ColorGrade& g) noexcept {
    // ASC CDL: slope (gain) → offset (lift) → power (gamma), clamped ≥ 0 before
    // the pow so a negative base never produces a NaN.
    const math::vec3 graded =
        glm::pow(glm::max(linear * g.slope + g.offset, math::vec3(0.0f)), g.power);

    // Saturation about Rec.709 luma (matches the luma weights used elsewhere).
    const float luma = glm::dot(graded, math::vec3(0.2126f, 0.7152f, 0.0722f));
    const math::vec3 sat = glm::mix(math::vec3(luma), graded, g.saturation);

    // Strength blends the whole grade back toward the ungraded input, so
    // strength=0 is a guaranteed no-op regardless of the CDL fields.
    return glm::mix(linear, sat, g.strength);
}

// ─────────────────────────────────────────────────────────────────────────────
// blendColorGrades
// ─────────────────────────────────────────────────────────────────────────────

ColorGrade blendColorGrades(const ColorGrade& a, const ColorGrade& b, float u) noexcept {
    const float t = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);

    ColorGrade out;
    out.exposure   = a.exposure   + t * (b.exposure   - a.exposure);
    out.slope      = glm::mix(a.slope,  b.slope,  t);
    out.offset     = glm::mix(a.offset, b.offset, t);
    out.power      = glm::mix(a.power,  b.power,  t);
    out.saturation = a.saturation + t * (b.saturation - a.saturation);
    out.strength   = a.strength   + t * (b.strength   - a.strength);
    // Curve IDs are discrete — pick the nearer keyframe's curve.
    out.tonemap    = (t < 0.5f) ? a.tonemap : b.tonemap;
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────
// ColorGradeSchedule
// ─────────────────────────────────────────────────────────────────────────────

void ColorGradeSchedule::add(float time, const ColorGrade& g,
                             SkyEasing easeIn, std::string name) {
    GradeKeyframe kf;
    kf.time   = time;
    kf.grade  = g;
    kf.easeIn = easeIn;
    kf.name   = std::move(name);

    auto it = std::upper_bound(keyframes_.begin(), keyframes_.end(), kf,
        [](const GradeKeyframe& lhs, const GradeKeyframe& rhs) {
            return lhs.time < rhs.time;
        });
    keyframes_.insert(it, std::move(kf));
}

void ColorGradeSchedule::setKeyframes(std::vector<GradeKeyframe> ks) {
    std::stable_sort(ks.begin(), ks.end(),
        [](const GradeKeyframe& lhs, const GradeKeyframe& rhs) {
            return lhs.time < rhs.time;
        });
    keyframes_ = std::move(ks);
}

ColorGrade ColorGradeSchedule::sample(float t) const noexcept {
    const auto policy = (loopMode_ == GradeLoopMode::Cyclic)
                            ? detail::LoopPolicy::Cyclic
                            : detail::LoopPolicy::Clamp;
    return detail::sampleKeyframes(
        keyframes_, t, policy, cycleSpan_,
        [](const GradeKeyframe& k) { return k.time; },
        [](const GradeKeyframe& k) { return k.easeIn; },
        [](const GradeKeyframe& k) -> const ColorGrade& { return k.grade; },
        [](const ColorGrade& a, const ColorGrade& b, float u) { return blendColorGrades(a, b, u); },
        ColorGrade{});
}

// ─────────────────────────────────────────────────────────────────────────────
// blendColorGradeSchedules
// ─────────────────────────────────────────────────────────────────────────────

ColorGrade blendColorGradeSchedules(const ColorGradeSchedule& base,
                                    const ColorGradeSchedule& modifier,
                                    float t, float weight) noexcept {
    const float w = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
    return blendColorGrades(base.sample(t), modifier.sample(t), w);
}

// ─────────────────────────────────────────────────────────────────────────────
// Built-in presets
// ─────────────────────────────────────────────────────────────────────────────

ColorGradeSchedule dayNightCycleGrade() {
    ColorGradeSchedule s;
    s.setLoopMode(GradeLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    s.add(0.00f, warmGrade(0.35f), SkyEasing::Cosine, "dawn");
    s.add(0.25f, neutralGrade(),   SkyEasing::Cosine, "midday");
    s.add(0.50f, warmGrade(0.85f), SkyEasing::Cosine, "golden_hour");
    s.add(0.75f, coolGrade(0.80f), SkyEasing::Cosine, "dusk");
    return s;
}

}  // namespace mgfx::pbr
