#include "mgfx/procedural2B/patterns/HarmonicCurves.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>

namespace mgfx::procedural2B::patterns {
namespace {

constexpr std::size_t kHardSampleLimit = 16'384u;
constexpr double kPi = std::numbers::pi_v<double>;

std::unexpected<PatternGenerationError> fail(PatternGenerationFailure reason, const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}

bool finiteIn(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

double axisValue(const std::array<HarmonicTerm, kMaxHarmonicTerms>& terms, std::uint32_t count, double t) {
    double sum = 0.0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& term = terms[i];
        sum += static_cast<double>(term.amplitude) * std::sin(term.frequency * t + term.phase) *
               std::exp(-static_cast<double>(term.damping) * t);
    }
    return sum;
}

} // namespace

std::expected<HarmonicCurves, PatternGenerationError>
generateHarmonicCurves(const HarmonicCurvesParams& p, const SeedTree& seed,
                       const PatternGenerationLimits& limits) {
    const bool lissajous = p.mode == HarmonicMode::Lissajous;
    if ((p.mode != HarmonicMode::Harmonograph && !lissajous) || !p.domain.valid() ||
        !std::isfinite(p.center.x) || !std::isfinite(p.center.y) ||
        p.termsPerAxis < 1u || p.termsPerAxis > kMaxHarmonicTerms ||
        !finiteIn(p.halfWidth, 1.0e-6f, 0.5f) || !finiteIn(p.decayWidth, 0.0f, 1.0f) ||
        !finiteIn(p.taperFraction, 1.0e-3f, 0.25f) || p.echoes < 1u || p.echoes > kMaxHarmonicEchoes ||
        !finiteIn(p.echoScale, 1.0e-3f, 0.999f) || !finiteIn(p.phaseJitter, 0.0f, 3.1415927f) ||
        !finiteIn(p.detuneJitter, 0.0f, 0.1f) || !finiteIn(p.maxChordError, 1.0e-6f, 0.1f) ||
        !finiteIn(p.maxWidthError, 1.0e-6f, 0.1f) || (!lissajous && !finiteIn(p.duration, 1.0e-3f, 1.0e4f)) ||
        (!lissajous && p.echoes != 1u))
        return fail(PatternGenerationFailure::InvalidInput, "invalid harmonic curve parameters");

    // Resolve seeded terms. Every term always consumes the same stream values,
    // so one changed term never shifts the jitter of the others.
    auto resolved = std::array{p.x, p.y};
    double amplitudeSum = 0.0, maxDamping = 0.0;
    bool hasDynamicTerm = false;
    std::array<double, 2> extent{}, curvature{};
    for (std::size_t axis = 0; axis < 2; ++axis) {
        auto stream = seed.child(axis == 0 ? "harmonic/x" : "harmonic/y").stream();
        for (std::uint32_t i = 0; i < p.termsPerAxis; ++i) {
            auto& term = resolved[axis][i];
            if (!finiteIn(term.amplitude, -1.0e3f, 1.0e3f) || !finiteIn(term.frequency, 0.0f, 1.0e3f) ||
                !finiteIn(term.phase, -1.0e4f, 1.0e4f) || !finiteIn(term.damping, 0.0f, 10.0f))
                return fail(PatternGenerationFailure::InvalidInput, "invalid harmonic term");
            const float phaseOffset = p.phaseJitter * (2.0f * stream.nextFloat01() - 1.0f);
            const float detune = p.detuneJitter * (2.0f * stream.nextFloat01() - 1.0f);
            term.phase += phaseOffset;
            if (lissajous) {
                if (std::nearbyint(term.frequency) != term.frequency || term.damping != 0.0f)
                    return fail(PatternGenerationFailure::InvalidInput,
                                "Lissajous requires integer frequencies and zero damping");
            } else {
                term.frequency *= 1.0f + detune;
            }
            const double a = std::abs(static_cast<double>(term.amplitude));
            const double f = term.frequency, d = term.damping;
            if (a > 0.0 && (f > 0.0 || (!lissajous && d > 0.0))) {
                hasDynamicTerm = true;
            }
            extent[axis] += a;
            // |d^2/dt^2 (A sin(f t + phi) e^{-d t})| <= |A| (f^2 + d^2).
            curvature[axis] += a * (f * f + d * d);
            amplitudeSum += a;
            maxDamping = std::max(maxDamping, d);
        }
    }
    if (!(amplitudeSum > 0.0) || !hasDynamicTerm)
        return fail(PatternGenerationFailure::InvalidInput, "harmonic curve has no non-static amplitude");

    const double span = lissajous ? 2.0 * kPi : static_cast<double>(p.duration);
    const double curvatureBound = std::hypot(curvature[0], curvature[1]);
    // Width w = hw * (1 - delta + delta*E(t)) * s(t), with |E|,|s| <= 1,
    // |E'| <= dmax, |E''| <= dmax^2, |s'| <= pi/(2 tau), |s''| <= (pi/(2 tau))^2.
    double widthCurvature = 0.0;
    double taper = 0.0;
    if (!lissajous) {
        taper = p.taperFraction * span;
        const double q = kPi / (2.0 * taper);
        const double delta = p.decayWidth;
        widthCurvature = p.halfWidth * (delta * maxDamping * maxDamping + 2.0 * delta * maxDamping * q + q * q);
    }
    double h = std::sqrt(8.0 * p.maxChordError / std::max(curvatureBound, 1.0e-12));
    if (widthCurvature > 0.0) h = std::min(h, std::sqrt(8.0 * p.maxWidthError / widthCurvature));
    const double intervals = std::ceil(span / h);
    if (!std::isfinite(intervals) || intervals > static_cast<double>(kHardSampleLimit))
        return fail(PatternGenerationFailure::OutputLimit, "harmonic curve needs too many samples");
    const std::size_t steps = std::max<std::size_t>(12u, static_cast<std::size_t>(intervals));
    const std::size_t perPath = lissajous ? steps : steps + 1u; // open paths include both ends
    const std::uint64_t totalSamples = static_cast<std::uint64_t>(perPath) * p.echoes;
    const std::uint64_t echoCacheBytes = (lissajous && p.echoes > 1u)
        ? static_cast<std::uint64_t>(perPath) * 2u * sizeof(double)
        : 0ull;
    const std::uint64_t bytes = totalSamples * sizeof(math2B::PathSample2D) +
        static_cast<std::uint64_t>(p.echoes) * sizeof(math2B::SampledPath2D) + echoCacheBytes;
    if (totalSamples > limits.maxPathSamples || totalSamples > kHardSampleLimit)
        return fail(PatternGenerationFailure::OutputLimit, "harmonic curve sample limit");
    const std::uint64_t evalSamples = (lissajous && p.echoes > 1u)
        ? static_cast<std::uint64_t>(perPath)
        : totalSamples;
    const std::uint64_t work = evalSamples * 2u * p.termsPerAxis + (totalSamples - evalSamples);
    if (work > limits.maxWorkUnits)
        return fail(PatternGenerationFailure::WorkLimit, "harmonic curve work limit");
    if (bytes > limits.maxWorkingBytes)
        return fail(PatternGenerationFailure::ScratchLimit, "harmonic curve storage limit");

    const double dt = span / static_cast<double>(steps);
    const double chordBound = dt * dt * curvatureBound / 8.0;
    const double widthBound = dt * dt * widthCurvature / 8.0;
    // Envelopes decay, so the t = 0 extent bounds the whole curve and every
    // echo (scale < 1). Reject rather than clip.
    const double rounding = 4.0 * std::numeric_limits<float>::epsilon() *
        std::max({1.0, std::abs(static_cast<double>(p.center.x)) + extent[0],
                  std::abs(static_cast<double>(p.center.y)) + extent[1]});
    const double margin = p.halfWidth + chordBound + widthBound + rounding;
    if (p.center.x - extent[0] - margin < p.domain.min.x || p.center.x + extent[0] + margin > p.domain.max.x ||
        p.center.y - extent[1] - margin < p.domain.min.y || p.center.y + extent[1] + margin > p.domain.max.y)
        return fail(PatternGenerationFailure::InvalidInput, "harmonic curve support exceeds domain");

    HarmonicCurves result;
    result.paths.reserve(p.echoes);
    result.stats = {static_cast<std::size_t>(totalSamples), work, bytes};

    // For Lissajous echoes > 1, evaluate unscaled offsets once on echo 0 and scale for echoes 1..N-1:
    std::vector<double> baseDx;
    std::vector<double> baseDy;
    if (lissajous && p.echoes > 1u) {
        baseDx.resize(perPath);
        baseDy.resize(perPath);
    }

    for (std::uint32_t e = 0; e < p.echoes; ++e) {
        const double scale = (e == 0u) ? 1.0 : std::pow(static_cast<double>(p.echoScale), static_cast<double>(e));
        math2B::SampledPath2D path;
        path.domain = p.domain;
        path.id = seed.indexed("harmonic/path", e).key();
        path.closed = lissajous;
        path.samples.reserve(perPath);
        double arcLength = 0.0;
        for (std::size_t s = 0; s < perPath; ++s) {
            double dx = 0.0;
            double dy = 0.0;
            double w = p.halfWidth;
            if (lissajous) {
                if (e == 0u) {
                    const double t = dt * static_cast<double>(s);
                    dx = axisValue(resolved[0], p.termsPerAxis, t);
                    dy = axisValue(resolved[1], p.termsPerAxis, t);
                    if (p.echoes > 1u) {
                        baseDx[s] = dx;
                        baseDy[s] = dy;
                    }
                } else {
                    dx = scale * baseDx[s];
                    dy = scale * baseDy[s];
                }
            } else {
                // Single-pass Harmonograph evaluation computing (dx, dy) and energy without duplicate std::exp:
                const double t = (s + 1u == perPath) ? span : dt * static_cast<double>(s);
                double energy = 0.0;
                for (std::uint32_t i = 0; i < p.termsPerAxis; ++i) {
                    const auto& tx = resolved[0][i];
                    const double envX = std::exp(-static_cast<double>(tx.damping) * t);
                    dx += static_cast<double>(tx.amplitude) * std::sin(tx.frequency * t + tx.phase) * envX;
                    energy += std::abs(static_cast<double>(tx.amplitude)) * envX;

                    const auto& ty = resolved[1][i];
                    const double envY = std::exp(-static_cast<double>(ty.damping) * t);
                    dy += static_cast<double>(ty.amplitude) * std::sin(ty.frequency * t + ty.phase) * envY;
                    energy += std::abs(static_cast<double>(ty.amplitude)) * envY;
                }
                energy /= amplitudeSum;
                const double edge = std::min({1.0, t / taper, (span - t) / taper});
                const double shape = (s == 0u || s + 1u == perPath) ? 0.0 : std::sin(0.5 * kPi * edge);
                w = p.halfWidth * (1.0 - p.decayWidth + p.decayWidth * energy) * shape;
            }
            const double x = p.center.x + dx;
            const double y = p.center.y + dy;
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || w < 0.0)
                return fail(PatternGenerationFailure::InvalidInput, "non-finite harmonic sample");
            math2B::PathSample2D sample{{static_cast<float>(x), static_cast<float>(y)},
                                        static_cast<float>(w), 0.0f};
            if (!path.samples.empty()) {
                const auto& previous = path.samples.back();
                arcLength += std::hypot(static_cast<double>(sample.position.x) - previous.position.x,
                                        static_cast<double>(sample.position.y) - previous.position.y);
            }
            sample.arcLength = static_cast<float>(arcLength); // diagnostic, non-decreasing
            path.samples.push_back(sample);
        }
        result.paths.push_back(std::move(path));
    }
    return result;
}

} // namespace mgfx::procedural2B::patterns
