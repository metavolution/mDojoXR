#include "mgfx/procedural2B/patterns/PolarRosette.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>

namespace mgfx::procedural2B::patterns {
namespace {

constexpr std::size_t kHardSampleLimit = 16'384u;
constexpr double kTwoPi = 2.0 * std::numbers::pi_v<double>;

std::unexpected<PatternGenerationError> fail(PatternGenerationFailure reason, const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}

bool finiteIn(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

struct RingPlan {
    double amplitude = 0.0;
    std::size_t samples = 0;
    double curvatureBound = 0.0; // max |c''(theta)| of the centerline
    double widthBound = 0.0;     // max |w''(theta)|
};

} // namespace

std::expected<PolarRosette, PatternGenerationError>
generatePolarRosette(const PolarRosetteParams& p, const SeedTree& seed,
                     const PatternGenerationLimits& limits) {
    if (!p.domain.valid() || !std::isfinite(p.center.x) || !std::isfinite(p.center.y) ||
        p.ringCount < 1u || p.ringCount > kMaxRosetteRings ||
        !finiteIn(p.maxChordError, 1.0e-6f, 0.1f) || !finiteIn(p.amplitudeJitter, 0.0f, 0.5f))
        return fail(PatternGenerationFailure::InvalidInput, "invalid rosette parameters");

    // Pass 1: validate, resolve seeded amplitudes and size every ring before
    // any allocation, so limits reject without partial output.
    std::array<RingPlan, kMaxRosetteRings> plans{};
    std::uint64_t totalSamples = 0;
    std::size_t maxPetalSamples = 0u;
    for (std::uint32_t i = 0; i < p.ringCount; ++i) {
        const auto& ring = p.rings[i];
        const double absH2 = std::abs(static_cast<double>(ring.tipHarmonic));
        if (!finiteIn(ring.radius, 1.0e-4f, 1.0e4f) || ring.petals < 1u || ring.petals > 64u ||
            !finiteIn(ring.amplitude, 0.0f, 0.9f) || !finiteIn(ring.petalPhase, -1.0e4f, 1.0e4f) ||
            !finiteIn(ring.halfWidth, 1.0e-6f, 0.5f * ring.radius) ||
            !finiteIn(ring.widthPulse, 0.0f, 0.95f) ||
            !finiteIn(ring.tipHarmonic, -0.35f, 0.35f) ||
            static_cast<double>(ring.widthPulse) * (1.0 + absH2) > 0.95)
            return fail(PatternGenerationFailure::InvalidInput, "invalid rosette ring");
        auto stream = seed.indexed("rosette/ring", i).stream("amplitude");
        const double jitter = p.amplitudeJitter * (2.0 * stream.nextFloat01() - 1.0);
        auto& plan = plans[i];
        const double maxSafeAmp = 0.9 / (1.0 + absH2);
        plan.amplitude = std::clamp(ring.amplitude * (1.0 + jitter), 0.0, maxSafeAmp);
        const double k = ring.petals, a = plan.amplitude, R = ring.radius;
        // c = r(theta)*(cos, sin) with petal(psi) = cos(psi) + h2*cos(2*psi):
        // |petal| <= 1 + |h2|, |petal'| <= k*(1 + 2|h2|), |petal''| <= k^2*(1 + 4|h2|),
        // |c''| <= |r''| + r + 2|r'| <= R*(1 + a*(1 + |h2|) + 2*a*k*(1 + 2|h2|) + a*k^2*(1 + 4|h2|)).
        plan.curvatureBound = R * (a * k * k * (1.0 + 4.0 * absH2) + 1.0 +
                                   a * (1.0 + absH2) + 2.0 * a * k * (1.0 + 2.0 * absH2));
        plan.widthBound = static_cast<double>(ring.halfWidth) * ring.widthPulse * k * k * (1.0 + 4.0 * absH2);
        // Linear interpolation error <= h^2 * max|f''| / 8 for both functions.
        const double h = std::sqrt(8.0 * p.maxChordError / std::max(plan.curvatureBound, plan.widthBound));
        const double continuous = std::ceil(kTwoPi / h);
        if (!std::isfinite(continuous) || continuous > static_cast<double>(kHardSampleLimit))
            return fail(PatternGenerationFailure::OutputLimit, "rosette ring needs too many samples");
        // Round up to a multiple of the petal count: every petal is then
        // sampled at identical petal phases, preserving rotational repetition.
        const std::size_t petals = ring.petals;
        const std::size_t minimum = std::max<std::size_t>(12u, static_cast<std::size_t>(continuous));
        plan.samples = petals * ((minimum + petals - 1u) / petals);
        if (plan.samples > kHardSampleLimit)
            return fail(PatternGenerationFailure::OutputLimit, "rosette ring needs too many samples");
        totalSamples += plan.samples;
        maxPetalSamples = std::max(maxPetalSamples, plan.samples / petals);
    }
    const std::uint64_t bytes = totalSamples * sizeof(math2B::PathSample2D) +
        static_cast<std::uint64_t>(p.ringCount) * sizeof(math2B::SampledPath2D) +
        2u * static_cast<std::uint64_t>(maxPetalSamples) * sizeof(double);
    if (totalSamples > limits.maxPathSamples || totalSamples > kHardSampleLimit)
        return fail(PatternGenerationFailure::OutputLimit, "rosette sample limit");
    if (totalSamples > limits.maxWorkUnits)
        return fail(PatternGenerationFailure::WorkLimit, "rosette work limit");
    if (bytes > limits.maxWorkingBytes)
        return fail(PatternGenerationFailure::ScratchLimit, "rosette storage limit");

    const double rotation = p.seededRotation
        ? kTwoPi / p.rings[0].petals * seed.child("rosette/rotation").stream().nextFloat01() : 0.0;

    PolarRosette result;
    result.paths.reserve(p.ringCount);
    result.stats = {static_cast<std::size_t>(totalSamples), totalSamples, bytes};
    std::vector<double> petalRadius;
    std::vector<double> petalWidth;
    petalRadius.reserve(maxPetalSamples);
    petalWidth.reserve(maxPetalSamples);
    for (std::uint32_t i = 0; i < p.ringCount; ++i) {
        const auto& ring = p.rings[i];
        const auto& plan = plans[i];
        const double dTheta = kTwoPi / static_cast<double>(plan.samples);
        const double chordBound = dTheta * dTheta * plan.curvatureBound / 8.0;
        const double widthBound = dTheta * dTheta * plan.widthBound / 8.0;

        // Precompute canonical single-petal profile (plan.samples is divisible by ring.petals)
        // so all petals share radial/width samples without phase drift:
        const std::size_t samplesPerPetal = plan.samples / ring.petals;
        petalRadius.resize(samplesPerPetal);
        petalWidth.resize(samplesPerPetal);
        const double h2 = static_cast<double>(ring.tipHarmonic);
        for (std::size_t sub = 0; sub < samplesPerPetal; ++sub) {
            const double psi = (kTwoPi * static_cast<double>(sub)) / static_cast<double>(samplesPerPetal) +
                               static_cast<double>(ring.petalPhase);
            const double c1 = std::cos(psi);
            const double petal = (h2 != 0.0) ? (c1 + h2 * (2.0 * c1 * c1 - 1.0)) : c1;
            petalRadius[sub] = static_cast<double>(ring.radius) * (1.0 + plan.amplitude * petal);
            petalWidth[sub] = static_cast<double>(ring.halfWidth) * (1.0 + static_cast<double>(ring.widthPulse) * petal);
        }

        const double stepCos = std::cos(dTheta);
        const double stepSin = std::sin(dTheta);
        double dirCos = 1.0;
        double dirSin = 0.0;

        math2B::SampledPath2D path;
        path.domain = p.domain;
        path.id = seed.indexed("rosette/ring", i).key();
        path.closed = true; // no duplicate endpoint; consumers draw the closing segment
        path.samples.reserve(plan.samples);
        double arcLength = 0.0;
        std::size_t subIdx = 0;
        for (std::size_t s = 0; s < plan.samples; ++s) {
            if ((s & 31u) == 0u) {
                const double angle = (kTwoPi * static_cast<double>(s)) / static_cast<double>(plan.samples) + rotation;
                dirCos = std::cos(angle);
                dirSin = std::sin(angle);
            }
            const double r = petalRadius[subIdx];
            const double w = petalWidth[subIdx];
            if (++subIdx == samplesPerPetal) subIdx = 0u;

            const double x = p.center.x + r * dirCos;
            const double y = p.center.y + r * dirSin;
            const double nextCos = dirCos * stepCos - dirSin * stepSin;
            const double nextSin = dirSin * stepCos + dirCos * stepSin;
            dirCos = nextCos;
            dirSin = nextSin;

            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !(w > 0.0))
                return fail(PatternGenerationFailure::InvalidInput, "non-finite rosette sample");
            const double rounding = 4.0 * std::numeric_limits<float>::epsilon() *
                std::max({1.0, std::abs(x), std::abs(y)});
            const double margin = w + chordBound + widthBound + rounding;
            if (x - margin < p.domain.min.x || x + margin > p.domain.max.x ||
                y - margin < p.domain.min.y || y + margin > p.domain.max.y)
                return fail(PatternGenerationFailure::InvalidInput, "rosette support exceeds domain");
            math2B::PathSample2D sample{{static_cast<float>(x), static_cast<float>(y)},
                                        static_cast<float>(w), 0.0f};
            if (!path.samples.empty()) {
                const auto& previous = path.samples.back();
                arcLength += std::hypot(static_cast<double>(sample.position.x) - previous.position.x,
                                        static_cast<double>(sample.position.y) - previous.position.y);
            }
            // Diagnostic only; float accumulation is non-decreasing, not strict.
            sample.arcLength = static_cast<float>(arcLength);
            path.samples.push_back(sample);
        }
        result.paths.push_back(std::move(path));
    }
    return result;
}

} // namespace mgfx::procedural2B::patterns
