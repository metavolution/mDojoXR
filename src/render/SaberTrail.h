#pragma once

// A compact, presentation-only history of the already-resolved saber segment.
// It never participates in hit tests, recording, or movement analysis: those
// systems consume the current canonical TrackingFrame/GameSystem state. The
// fixed-size, simulation-time history makes Desktop/Quest motion readable while
// remaining deterministic during replay.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

#include "gameplay/Saber.h"
#include "render/SaberVisualAdmission.h"

namespace mdojo {

struct SaberTrailSample {
    SaberSegment segment{};
    float ageSeconds = 0.0f;
    // Presentation-only speed measured between retained samples. It is never
    // fed back into gameplay, movement analysis, or persisted tracking truth.
    float motionMetersPerSecond = 0.0f;
};

inline float saberTrailSegmentDisplacement(const SaberSegment& a,
                                           const SaberSegment& b) noexcept {
    return std::max(glm::length(a.base - b.base), glm::length(a.tip - b.tip));
}

class SaberTrail {
public:
    static constexpr std::size_t kMaxSamples = 5;
    static constexpr float kSampleIntervalSeconds = 0.035f;
    static constexpr float kLifetimeSeconds = 0.20f;
    static constexpr float kMinimumMovementMeters = 0.025f;
    static constexpr float kMotionForFullIntensityMetersPerSecond = 3.0f;

    void observe(const SaberSegment& saber, bool saberValid, float simulationDeltaSeconds) noexcept {
        const auto finitePoint = [](const auto& point) {
            return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
        };
        // Presentation must never retain malformed geometry, even if an
        // upstream caller mistakenly marks its saber segment as valid.
        if (!saberValid || !finitePoint(saber.base) || !finitePoint(saber.tip)) {
            reset();
            return;
        }

        // The draw path constructs a float midpoint and normalizes the blade
        // direction. Finite endpoints alone do not guarantee either operation
        // stays finite (for example, two very large finite coordinates can
        // overflow when added). Never retain geometry that cannot form a safe
        // instance transform; this does not alter canonical tracking.
        const glm::vec3 blade = saber.tip - saber.base;
        const glm::vec3 midpointSum = saber.base + saber.tip;
        const float bladeLengthSquared = glm::dot(blade, blade);
        if (!finitePoint(blade) || !finitePoint(midpointSum) ||
            !usableSaberVisualLengthSquared(bladeLengthSquared)) {
            // Match live blade admission: an unusable segment breaks visual
            // history rather than leaving an echo of the previous pose.
            reset();
            return;
        }

        const float dt = std::isfinite(simulationDeltaSeconds)
            ? std::clamp(simulationDeltaSeconds, 0.0f, kLifetimeSeconds)
            : 0.0f;
        for (std::size_t i = 0; i < m_count; ++i) m_samples[i].ageSeconds += dt;
        discardExpired();

        // Seed history but do not render the live blade twice. Its zero-age
        // sample becomes a visible echo only after the next simulation step.
        if (m_count == 0) {
            push(saber, 0.0f);
            m_lastSampled = saber;
            m_sampleAccumulator = 0.0f;
            return;
        }

        m_sampleAccumulator += dt;
        if (m_sampleAccumulator < kSampleIntervalSeconds) return;
        const float sampleElapsedSeconds = m_sampleAccumulator;
        // We sample the current pose, not an interpolated fixed-tick pose.
        // Elapsed time therefore starts again at this observation, including
        // when the movement gate updates the stationary sampling origin.
        m_sampleAccumulator = 0.0f;

        // Stationary sabers leave no persistent afterimage. The existing
        // samples naturally fade while this gate prevents duplicate geometry.
        // Keep the sampling origin current so a later move is measured over
        // the interval it actually occurred, not a long stationary pause.
        const float displacement = saberTrailSegmentDisplacement(saber, m_lastSampled);
        if (!std::isfinite(displacement)) {
            // Individually drawable poses may have an unrepresentable
            // separation. Do not retain an implied sweep across that gap.
            reset();
            push(saber, 0.0f);
            m_lastSampled = saber;
            return;
        }
        if (displacement < kMinimumMovementMeters) {
            m_lastSampled = saber;
            return;
        }
        const float speed = displacement / std::max(sampleElapsedSeconds,
                                                     kSampleIntervalSeconds);
        if (!std::isfinite(speed)) {
            reset();
            push(saber, 0.0f);
            m_lastSampled = saber;
            return;
        }
        push(saber, speed);
        m_lastSampled = saber;
    }

    void reset() noexcept {
        m_count = 0;
        m_sampleAccumulator = 0.0f;
        m_lastSampled = {};
    }

    [[nodiscard]] std::span<const SaberTrailSample> samples() const noexcept {
        return {m_samples.data(), m_count};
    }

private:
    void push(const SaberSegment& saber, float motionMetersPerSecond) noexcept {
        const std::size_t retained = std::min(m_count, kMaxSamples - 1);
        for (std::size_t i = retained; i > 0; --i) m_samples[i] = m_samples[i - 1];
        m_samples[0] = SaberTrailSample{
            .segment = saber,
            .motionMetersPerSecond = std::isfinite(motionMetersPerSecond)
                ? std::max(0.0f, motionMetersPerSecond)
                : 0.0f,
        };
        m_count = retained + 1;
    }

    void discardExpired() noexcept {
        std::size_t write = 0;
        for (std::size_t read = 0; read < m_count; ++read) {
            if (m_samples[read].ageSeconds < kLifetimeSeconds) {
                m_samples[write++] = m_samples[read];
            }
        }
        m_count = write;
    }

    std::array<SaberTrailSample, kMaxSamples> m_samples{};
    std::size_t m_count = 0;
    float m_sampleAccumulator = 0.0f;
    SaberSegment m_lastSampled{};
};

// Normalize only the renderer-owned sampled motion. This value is deliberately
// independent of the echo's age: callers may use the newest sample for a
// momentary presentation response while the older samples continue to fade.
inline float saberTrailMotion01(const SaberTrailSample& sample) noexcept {
    return std::isfinite(sample.motionMetersPerSecond)
        ? std::clamp(sample.motionMetersPerSecond /
                         SaberTrail::kMotionForFullIntensityMetersPerSecond,
                     0.0f, 1.0f)
        : 0.0f;
}

// Motion-driven visual feedback fades after the last movement sample instead
// of holding its peak until history expires. Echo brightness uses the retained
// sample speed separately, so fading the signal does not alter trail geometry.
// This cannot affect targeting, scoring, recording, or movement analytics.
inline float saberTrailLatestMotion01(const SaberTrail& trail) noexcept {
    const std::span<const SaberTrailSample> samples = trail.samples();
    if (samples.empty()) return 0.0f;
    const auto& latest = samples.front();
    if (!std::isfinite(latest.ageSeconds) || latest.ageSeconds < 0.0f) return 0.0f;
    constexpr float kResponseFadeSeconds = 0.10f;
    const float freshness = std::clamp(1.0f - latest.ageSeconds / kResponseFadeSeconds,
                                       0.0f, 1.0f);
    return saberTrailMotion01(latest) * freshness;
}

// The newest entry is the live blade's seed and deliberately invisible. Older
// samples fade from one to zero over the bounded history window; fast sweeps
// read brighter than slow repositioning without altering saber simulation.
inline float saberTrailMotionIntensity(const SaberTrailSample& sample) noexcept {
    const float normalized = saberTrailMotion01(sample);
    // Movement has already crossed the spatial sample gate, so retain a
    // visible low-speed echo while reserving the brightest trail for swings.
    return 0.30f + 0.70f * normalized;
}

inline float saberTrailIntensity(const SaberTrailSample& sample) noexcept {
    if (!std::isfinite(sample.ageSeconds) ||
        sample.ageSeconds < SaberTrail::kSampleIntervalSeconds ||
        sample.ageSeconds >= SaberTrail::kLifetimeSeconds) {
        return 0.0f;
    }
    const float ageFade = (SaberTrail::kLifetimeSeconds - sample.ageSeconds) /
                          (SaberTrail::kLifetimeSeconds - SaberTrail::kSampleIntervalSeconds);
    return ageFade * saberTrailMotionIntensity(sample);
}

// Optical persistence is shorter than the retained motion/coaching history.
// Fade coverage, not the hot blade's emission: that emission can saturate to
// white even when its base-color tint is dimmed. A quadratic 100 ms fade and
// 12% maximum coverage keep old poses subordinate to the live blade.
inline float saberTrailOpacity(const SaberTrailSample& sample) noexcept {
    constexpr float kVisibleLifetimeSeconds = 0.10f;
    constexpr float kMaxOpacity = 0.12f;
    if (!std::isfinite(sample.ageSeconds) ||
        sample.ageSeconds < SaberTrail::kSampleIntervalSeconds ||
        sample.ageSeconds >= kVisibleLifetimeSeconds) return 0.0f;
    const float fade = (kVisibleLifetimeSeconds - sample.ageSeconds) /
                      (kVisibleLifetimeSeconds - SaberTrail::kSampleIntervalSeconds);
    return kMaxOpacity * fade * fade * saberTrailMotionIntensity(sample);
}

}  // namespace mdojo
