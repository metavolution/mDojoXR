#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vector>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/SampledPath2D.h"
#include "mgfx/procedural2B/patterns/PatternGenerationPolicy.h"

namespace mgfx::procedural2B::patterns {

inline constexpr std::uint32_t kHarmonicCurvesAlgorithmVersion = 1u;
inline constexpr std::size_t kMaxHarmonicTerms = 4u;
inline constexpr std::size_t kMaxHarmonicEchoes = 8u;

// amplitude * sin(frequency*t + phase) * exp(-damping*t), in local units.
struct HarmonicTerm {
    float amplitude = 0.0f;
    float frequency = 1.0f;
    float phase = 0.0f;
    float damping = 0.0f;
};

enum class HarmonicMode : std::uint8_t {
    // Open, damped pendulum trace over t in [0, duration]. Width thins with the
    // pendulums' energy envelope; both ends taper over taperFraction*duration.
    Harmonograph,
    // Closed curve over t in [0, 2*pi): integer frequencies, zero damping.
    // `echoes` nested copies scaled by echoScale^e about the center.
    Lissajous,
};

struct HarmonicCurvesParams {
    math2B::PatternDomain2D domain;
    HarmonicMode mode = HarmonicMode::Harmonograph;
    math::vec2 center{0.0f};
    std::uint32_t termsPerAxis = 2u;
    // Default: a lateral two-pendulum harmonograph near the 2:3 ratio with
    // slight detuning, damped enough that successive loops stay separable.
    std::array<HarmonicTerm, kMaxHarmonicTerms> x{{
        {0.34f, 2.0f, 0.0f, 0.030f}, {0.10f, 3.01f, 0.0f, 0.020f}}};
    std::array<HarmonicTerm, kMaxHarmonicTerms> y{{
        {0.34f, 3.0f, 1.5707963f, 0.030f}, {0.10f, 2.01f, 0.0f, 0.020f}}};
    float duration = 60.0f;               // Harmonograph only
    float halfWidth = 0.008f;
    float decayWidth = 0.5f;              // [0,1]; Harmonograph only
    float taperFraction = 0.04f;          // (0, 0.25]; Harmonograph only
    std::uint32_t echoes = 1u;            // Lissajous only, [1, kMaxHarmonicEchoes]
    float echoScale = 0.84f;              // Lissajous only, (0, 1)
    // Seeded per-term phase offset in [-phaseJitter, phaseJitter] radians and,
    // for the Harmonograph only, relative frequency detune in [-d, d].
    float phaseJitter = 0.5f;
    float detuneJitter = 0.004f;
    float maxChordError = 0.002f;
    float maxWidthError = 0.001f;
};

struct HarmonicCurves {
    std::vector<math2B::SampledPath2D> paths;
    PatternGenerationStats stats;
};

// Sample counts come from closed-form |c''| and |w''| bounds; no adaptive
// retries. Support (sum of amplitudes + width + errors) must fit the domain.
// Lissajous rejects non-integer frequencies or nonzero damping rather than
// silently joining an open curve into a loop.
[[nodiscard]] std::expected<HarmonicCurves, PatternGenerationError>
generateHarmonicCurves(const HarmonicCurvesParams& params, const SeedTree& seed,
                       const PatternGenerationLimits& limits = {});

} // namespace mgfx::procedural2B::patterns
