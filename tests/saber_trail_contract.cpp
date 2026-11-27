#include <cmath>
#include <iostream>
#include <limits>

#include "render/SaberTrail.h"

namespace {

mdojo::SaberSegment saberAt(float x) {
    return {{x, 1.2f, -0.4f}, {x, 1.2f, -1.3f}};
}

bool nearly(float a, float b) {
    return std::fabs(a - b) < 1.0e-5f;
}

bool checkMotionCreatesFadingEcho() {
    mdojo::SaberTrail trail;
    trail.observe(saberAt(0.0f), true, 0.0f);
    if (trail.samples().size() != 1 || !nearly(mdojo::saberTrailIntensity(trail.samples()[0]), 0.0f)) {
        return false;
    }

    trail.observe(saberAt(0.08f), true, 0.04f);
    if (trail.samples().size() != 2) return false;
    const auto samples = trail.samples();
    return nearly(mdojo::saberTrailIntensity(samples[0]), 0.0f) &&
           mdojo::saberTrailIntensity(samples[1]) > 0.0f &&
           nearly(samples[1].segment.base.x, 0.0f);
}

bool checkStationaryAndUntrackedSaberLeaveNoGhost() {
    mdojo::SaberTrail trail;
    trail.observe(saberAt(0.0f), true, 0.0f);
    trail.observe(saberAt(0.08f), true, 0.04f);
    trail.observe(saberAt(0.08f), true, 0.25f);
    for (const mdojo::SaberTrailSample& sample : trail.samples()) {
        if (!nearly(mdojo::saberTrailIntensity(sample), 0.0f)) return false;
    }

    trail.observe(saberAt(0.20f), true, 0.04f);
    trail.observe(saberAt(0.20f), false, 0.01f);
    return trail.samples().empty();
}

bool checkFastSweepsProduceBrighterEchoes() {
    mdojo::SaberTrail slow;
    slow.observe(saberAt(0.0f), true, 0.0f);
    slow.observe(saberAt(0.03f), true, 0.04f);
    slow.observe(saberAt(0.03f), true, 0.04f);

    mdojo::SaberTrail fast;
    fast.observe(saberAt(0.0f), true, 0.0f);
    fast.observe(saberAt(0.12f), true, 0.04f);
    fast.observe(saberAt(0.12f), true, 0.04f);

    if (slow.samples().size() != 2 || fast.samples().size() != 2) return false;
    const auto slowSamples = slow.samples();
    const auto fastSamples = fast.samples();
    const float slowMotion = mdojo::saberTrailLatestMotion01(slow);
    const float fastMotion = mdojo::saberTrailLatestMotion01(fast);
    const float slowEcho = mdojo::saberTrailIntensity(slowSamples[0]);
    const float fastEcho = mdojo::saberTrailIntensity(fastSamples[0]);
    return slowSamples[0].motionMetersPerSecond > 0.0f &&
           fastSamples[0].motionMetersPerSecond > slowSamples[0].motionMetersPerSecond &&
           fastMotion > slowMotion && slowMotion > 0.0f && fastMotion <= 1.0f &&
           fastEcho > slowEcho;
}

bool checkOpticalFadeIsShortAndBounded() {
    mdojo::SaberTrailSample sample{
        .segment = saberAt(0.0f),
        .motionMetersPerSecond = mdojo::SaberTrail::kMotionForFullIntensityMetersPerSecond,
    };
    if (!nearly(mdojo::saberTrailOpacity(sample), 0.0f)) return false;
    sample.ageSeconds = mdojo::SaberTrail::kSampleIntervalSeconds;
    const float newest = mdojo::saberTrailOpacity(sample);
    if (newest <= 0.0f || newest > 0.12f) return false;
    sample.ageSeconds = 0.065f;
    const float older = mdojo::saberTrailOpacity(sample);
    if (older <= 0.0f || older >= newest * 0.5f) return false;
    sample.ageSeconds = 0.10f;
    if (!nearly(mdojo::saberTrailOpacity(sample), 0.0f) ||
        mdojo::saberTrailIntensity(sample) <= 0.0f) return false;
    // Retained motion history still exists after optical persistence ends.
    sample.ageSeconds = std::numeric_limits<float>::quiet_NaN();
    return nearly(mdojo::saberTrailOpacity(sample), 0.0f);
}

bool checkMotionFeedbackFadesAndRecovers() {
    mdojo::SaberTrail trail;
    trail.observe(saberAt(0.0f), true, 0.0f);
    trail.observe(saberAt(0.12f), true, 0.04f);
    const float peak = mdojo::saberTrailLatestMotion01(trail);
    const float retainedSpeed = trail.samples().front().motionMetersPerSecond;
    trail.observe(saberAt(0.12f), true, 0.04f);
    const float fading = mdojo::saberTrailLatestMotion01(trail);
    if (!(peak > fading && fading > 0.0f) ||
        trail.samples().front().motionMetersPerSecond != retainedSpeed) return false;
    trail.observe(saberAt(0.12f), true, 0.06f);
    if (!nearly(mdojo::saberTrailLatestMotion01(trail), 0.0f)) return false;
    trail.observe(saberAt(0.24f), true, 0.04f);
    if (mdojo::saberTrailLatestMotion01(trail) <= 0.0f) return false;
    trail.observe(saberAt(0.24f), false, 0.01f);
    return nearly(mdojo::saberTrailLatestMotion01(trail), 0.0f);
}

bool checkMalformedSegmentClearsHistory() {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const float invalid : {nan, inf, -inf}) {
        for (int endpoint = 0; endpoint < 2; ++endpoint) {
            for (int axis = 0; axis < 3; ++axis) {
                mdojo::SaberTrail trail;
                trail.observe(saberAt(0.0f), true, 0.0f);
                trail.observe(saberAt(0.12f), true, 0.04f);
                auto malformed = saberAt(0.2f);
                (endpoint == 0 ? malformed.base : malformed.tip)[axis] = invalid;
                trail.observe(malformed, true, 0.04f);
                if (!trail.samples().empty() ||
                    !nearly(mdojo::saberTrailLatestMotion01(trail), 0.0f)) return false;
                trail.observe(saberAt(0.3f), true, 0.04f);
                if (trail.samples().size() != 1 ||
                    !nearly(mdojo::saberTrailLatestMotion01(trail), 0.0f)) return false;
            }
        }
    }
    mdojo::SaberTrailSample badAge{.ageSeconds = nan};
    return nearly(mdojo::saberTrailIntensity(badAge), 0.0f);
}

bool checkFiniteArithmeticOverflowClearsHistory() {
    const float max = std::numeric_limits<float>::max();
    const mdojo::SaberSegment cases[] = {
        {{-max, 0.0f, 0.0f}, {max, 0.0f, 0.0f}}, // subtraction
        {{max, 0.0f, 0.0f}, {max, 0.0f, 0.0f}},  // midpoint sum
        {{-5.0e19f, 0.0f, 0.0f}, {5.0e19f, 0.0f, 0.0f}}, // squared length
    };
    for (int i = 0; i < 3; ++i) {
        const auto& segment = cases[i];
        if (!std::isfinite(segment.base.x) || !std::isfinite(segment.tip.x)) return false;
        const glm::vec3 delta = segment.tip - segment.base;
        const glm::vec3 sum = segment.base + segment.tip;
        const float lengthSquared = glm::dot(delta, delta);
        if (i == 0 && (std::isfinite(delta.x) || !std::isfinite(sum.x))) return false;
        if (i == 1 && (!std::isfinite(delta.x) || std::isfinite(sum.x) ||
                       !std::isfinite(lengthSquared))) return false;
        if (i == 2 && (!std::isfinite(delta.x) || !std::isfinite(sum.x) ||
                       std::isfinite(lengthSquared))) return false;

        mdojo::SaberTrail trail;
        trail.observe(saberAt(0.0f), true, 0.0f);
        trail.observe(saberAt(0.12f), true, 0.04f);
        if (trail.samples().size() != 2 || mdojo::saberTrailLatestMotion01(trail) <= 0.0f)
            return false;
        trail.observe(segment, true, 0.04f);
        if (!trail.samples().empty() || !nearly(mdojo::saberTrailLatestMotion01(trail), 0.0f))
            return false;
        trail.observe(saberAt(0.2f), true, 0.04f);
        if (trail.samples().size() != 1 || !nearly(mdojo::saberTrailLatestMotion01(trail), 0.0f))
            return false;
        trail.observe(saberAt(0.32f), true, 0.04f);
        const float motion = mdojo::saberTrailLatestMotion01(trail);
        if (trail.samples().size() != 2 || !std::isfinite(motion) || motion <= 0.0f || motion > 1.0f)
            return false;
    }
    return true;
}

bool checkIrregularSampleTiming() {
    mdojo::SaberTrail trail;
    trail.observe(saberAt(0.0f), true, 0.0f);
    trail.observe(saberAt(0.04f), true, 0.04f);
    if (trail.samples().size() != 2) return false;
    // The first sample happened at 40 ms, not at the ideal 35 ms tick.
    trail.observe(saberAt(0.07f), true, 0.03f);
    if (trail.samples().size() != 2) return false;
    trail.observe(saberAt(0.08f), true, 0.01f);
    if (trail.samples().size() != 3 ||
        !nearly(trail.samples().front().motionMetersPerSecond, 1.0f)) return false;

    // A stationary check also advances the origin and resets elapsed time.
    trail.observe(saberAt(0.08f), true, 0.04f);
    trail.observe(saberAt(0.11f), true, 0.03f);
    if (trail.samples().size() != 3) return false;
    trail.observe(saberAt(0.12f), true, 0.01f);
    return trail.samples().size() == 4 &&
           nearly(trail.samples().front().motionMetersPerSecond, 1.0f);
}

bool checkUnrepresentableDisplacementReseeds() {
    mdojo::SaberTrail trail;
    const mdojo::SaberSegment first{{-1.0e19f, 0.0f, 0.0f}, {-1.0e19f, 0.8f, 0.0f}};
    const mdojo::SaberSegment second{{1.0e19f, 0.0f, 0.0f}, {1.0e19f, 0.8f, 0.0f}};
    // Each segment passes the per-pose arithmetic guard, but their separation
    // cannot be squared in float. The old pose must not become an echo.
    if (std::isfinite(mdojo::saberTrailSegmentDisplacement(first, second))) return false;
    trail.observe(first, true, 0.0f);
    trail.observe(second, true, 0.04f);
    if (trail.samples().size() != 1 || trail.samples().front().segment.base != second.base ||
        trail.samples().front().motionMetersPerSecond != 0.0f ||
        mdojo::saberTrailLatestMotion01(trail) != 0.0f) return false;
    auto next = second;
    next.base.y += 0.12f;
    next.tip.y += 0.12f;
    trail.observe(next, true, 0.04f);
    return trail.samples().size() == 2 &&
           std::isfinite(trail.samples().front().motionMetersPerSecond) &&
           mdojo::saberTrailLatestMotion01(trail) > 0.0f;
}

}  // namespace

int main() {
    if (!checkMotionCreatesFadingEcho() || !checkStationaryAndUntrackedSaberLeaveNoGhost() ||
        !checkFastSweepsProduceBrighterEchoes() || !checkOpticalFadeIsShortAndBounded() ||
        !checkMotionFeedbackFadesAndRecovers() || !checkMalformedSegmentClearsHistory() ||
        !checkFiniteArithmeticOverflowClearsHistory() ||
        !checkIrregularSampleTiming() || !checkUnrepresentableDisplacementReseeds()) {
        std::cerr << "saber trail presentation contract failed\n";
        return 1;
    }
    return 0;
}
