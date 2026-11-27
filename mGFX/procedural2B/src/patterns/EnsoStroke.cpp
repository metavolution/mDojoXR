#include "mgfx/procedural2B/patterns/EnsoStroke.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace mgfx::procedural2B::patterns {
namespace {

constexpr std::size_t kHardSampleLimit = 16'384u;
constexpr double kPi = std::numbers::pi_v<double>;

std::unexpected<PatternGenerationError> fail(PatternGenerationFailure reason,
                                             const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}

bool finiteInRange(float value, float lo, float hi) {
    return std::isfinite(value) && value >= lo && value <= hi;
}

} // namespace

std::expected<EnsoStroke, PatternGenerationError>
generateEnsoStroke(const EnsoStrokeParams& p, const SeedTree& seed,
                   const PatternGenerationLimits& limits) {
    if (!p.domain.valid() || !std::isfinite(p.center.x) || !std::isfinite(p.center.y) ||
        !finiteInRange(p.radius, 0.00001f, 100000.0f) ||
        !finiteInRange(p.halfWidth, 0.000001f, 100000.0f) ||
        !finiteInRange(p.startRadians, -10000.0f, 10000.0f) ||
        !finiteInRange(p.gapRadians, 0.05f, static_cast<float>(kPi)) ||
        !finiteInRange(p.radialVariation, 0.0f, 0.2f) ||
        !finiteInRange(p.widthVariation, 0.0f, 0.5f) ||
        !finiteInRange(p.endpointWidthFraction, 0.0f, 1.0f) ||
        !finiteInRange(p.maxChordError, 0.000000001f, 100000.0f) ||
        !finiteInRange(p.maxWidthError, 0.000000001f, 100000.0f) ||
        p.samples < 3u) {
        return fail(PatternGenerationFailure::InvalidInput, "invalid Enso stroke parameters");
    }
    if (p.samples > kHardSampleLimit || p.samples > limits.maxPathSamples) {
        return fail(PatternGenerationFailure::OutputLimit, "Enso sample count exceeds limit");
    }
    // Work is exactly one centerline/width evaluation per emitted sample.
    if (p.samples > limits.maxWorkUnits) {
        return fail(PatternGenerationFailure::WorkLimit, "Enso work limit exceeded");
    }
    constexpr auto maxBytes = std::numeric_limits<std::uint64_t>::max();
    if (p.samples > maxBytes / sizeof(math2B::PathSample2D)) {
        return fail(PatternGenerationFailure::ScratchLimit, "Enso allocation size overflow");
    }
    const auto bytes = static_cast<std::uint64_t>(p.samples) * sizeof(math2B::PathSample2D);
    if (bytes > limits.maxWorkingBytes) {
        return fail(PatternGenerationFailure::ScratchLimit, "Enso working byte limit exceeded");
    }

    const double sweep = 2.0 * kPi - p.gapRadians;
    const double dt = 1.0 / static_cast<double>(p.samples - 1u);
    const double radial = p.radialVariation;
    const double width = p.widthVariation;
    const double taper = 1.0 - p.endpointWidthFraction;
    // Linear interpolation error is at most max(|f''|)*dt^2/8. For
    // r=R(1+a sin(3 theta+phase)), |p''(theta)| <= R(1+16a).
    const double chordBound = p.radius * (1.0 + 16.0 * radial) * sweep * sweep * dt * dt / 8.0;
    // Width combines sin(pi*t) taper with a two-cycle width harmonic.
    const double widthBound = p.halfWidth * kPi * kPi *
        (taper * (1.0 + width) + 8.0 * taper * width + 16.0 * width) * dt * dt / 8.0;
    // Include float output quantization in the advertised error ceilings.
    const double floatEpsilon = std::numeric_limits<float>::epsilon();
    const double positionRounding = 2.0 * floatEpsilon * std::max({1.0,
        std::abs(static_cast<double>(p.center.x)) + p.radius * (1.0 + radial),
        std::abs(static_cast<double>(p.center.y)) + p.radius * (1.0 + radial)});
    const double widthRounding = 2.0 * floatEpsilon *
        std::max(1.0, static_cast<double>(p.halfWidth) * (1.0 + width));
    if (!std::isfinite(chordBound) || !std::isfinite(widthBound) ||
        chordBound + positionRounding > p.maxChordError ||
        widthBound + widthRounding > p.maxWidthError) {
        return fail(PatternGenerationFailure::InvalidInput, "Enso sampling cannot meet error bounds");
    }

    // The gap bisector is at least r_min*sin(gap/2) from the analytic arc.
    // Reserve the maximum brush width, plus sampled-centerline and float
    // output errors, so even the piecewise-linear support cannot bridge it.
    const double gapClearance = p.radius * (1.0 - radial) *
        std::sin(static_cast<double>(p.gapRadians) / 2.0);
    const double gapMargin = p.halfWidth * (1.0 + width) + chordBound +
        positionRounding + widthRounding;
    if (!std::isfinite(gapClearance) || !std::isfinite(gapMargin) ||
        !(gapClearance > gapMargin)) {
        return fail(PatternGenerationFailure::InvalidInput, "Enso stroke support would bridge gap");
    }

    auto radialStream = seed.child("enso/radial-phase").stream();
    auto widthStream = seed.child("enso/width-phase").stream();
    const double radialPhase = 2.0 * kPi * radialStream.nextFloat01();
    const double widthPhase = 2.0 * kPi * widthStream.nextFloat01();
    EnsoStroke result;
    result.path.domain = p.domain;
    result.path.id = seed.child("enso/path").key();
    result.path.closed = false;
    result.path.samples.reserve(p.samples);
    result.stats = {p.samples, static_cast<std::uint64_t>(p.samples), bytes};

    double arcLength = 0.0;
    for (std::size_t i = 0; i < p.samples; ++i) {
        const double t = i + 1u == p.samples ? 1.0 : static_cast<double>(i) * dt;
        const double theta = p.startRadians + sweep * t;
        const double r = p.radius * (1.0 + radial * std::sin(3.0 * theta + radialPhase));
        const double x = static_cast<double>(p.center.x) + r * std::cos(theta);
        const double y = static_cast<double>(p.center.y) + r * std::sin(theta);
        const double taperShape = (i == 0u || i + 1u == p.samples) ? 0.0 : std::sin(kPi * t);
        const double envelope = p.endpointWidthFraction + taper * taperShape;
        const double w = p.halfWidth * envelope * (1.0 + width * std::sin(4.0 * kPi * t + widthPhase));
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || w < 0.0 ||
            std::abs(x) > std::numeric_limits<float>::max() ||
            std::abs(y) > std::numeric_limits<float>::max() ||
            w > std::numeric_limits<float>::max()) {
            return fail(PatternGenerationFailure::InvalidInput, "non-finite Enso sample");
        }
        math2B::PathSample2D sample{{static_cast<float>(x), static_cast<float>(y)},
                                    static_cast<float>(w), 0.0f};
        if (!result.path.samples.empty()) {
            const auto& previous = result.path.samples.back();
            const double dx = static_cast<double>(sample.position.x) - previous.position.x;
            const double dy = static_cast<double>(sample.position.y) - previous.position.y;
            const double segment = std::hypot(dx, dy);
            arcLength += segment;
            if (!(segment > 0.0) || !std::isfinite(arcLength) ||
                arcLength > std::numeric_limits<float>::max() ||
                static_cast<float>(arcLength) <= previous.arcLength) {
                return fail(PatternGenerationFailure::InvalidInput, "degenerate Enso segment or arc length");
            }
        }
        sample.arcLength = static_cast<float>(arcLength);

        // Between neighboring samples, both position and width lie within
        // their linear interpolants plus these analytic error envelopes. The
        // roundoff allowance covers conversion to the public float samples.
        const double rounding = 4.0 * std::numeric_limits<float>::epsilon() *
            std::max({1.0, std::abs(x), std::abs(y), std::abs(w)});
        const double margin = static_cast<double>(sample.halfWidth) + chordBound + widthBound + rounding;
        if (static_cast<double>(sample.position.x) - margin < p.domain.min.x ||
            static_cast<double>(sample.position.x) + margin > p.domain.max.x ||
            static_cast<double>(sample.position.y) - margin < p.domain.min.y ||
            static_cast<double>(sample.position.y) + margin > p.domain.max.y) {
            return fail(PatternGenerationFailure::InvalidInput, "Enso stroke support exceeds domain");
        }
        result.path.samples.push_back(sample);
    }
    return result;
}

} // namespace mgfx::procedural2B::patterns
