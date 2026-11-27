#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternDomain2D.h"
#include "mgfx/procedural2B/patterns/PatternGenerationPolicy.h"

namespace mgfx::procedural2B::patterns {

inline constexpr std::uint32_t kWaveInterferenceAlgorithmVersion = 1u;
inline constexpr std::size_t kMaxWaveTerms = 16u;

// One plane wave `amplitude * cos(2*pi*(cyclesU*u + cyclesV*v) + phase)`, where
// (u, v) in [0,1]^2 are normalized domain coordinates. Cycles count whole
// periods across the domain span; Periodic boundaries require integer cycles,
// which makes value *and* gradient match on opposite edges of the domain.
struct WaveTerm {
    float cyclesU = 1.0f;
    float cyclesV = 0.0f;
    float amplitude = 1.0f;
    float phase = 0.0f;
};

enum class WaveBoundary : std::uint8_t { Periodic, Clamped };

// Field value and its analytic gradient with respect to pattern-local units.
struct WaveSample {
    float value = 0.0f;
    math::vec2 gradient{0.0f};
};

struct PreparedWaveTerm {
    double cyclesU = 0.0;
    double cyclesV = 0.0;
    double normPhase = 0.0; // phase / (2*pi) wrapped to [-0.5, 0.5]
    float scaledAmp = 0.0f; // amplitude * amplitudeNorm
    float gradScaleX = 0.0f; // -amplitude * amplitudeNorm * 2*pi * cyclesU / spanU
    float gradScaleY = 0.0f; // -amplitude * amplitudeNorm * 2*pi * cyclesV / spanV
};

// Immutable, heap-free field definition; cheap to copy into bake evaluators.
// Values are normalized by the documented rule 1/sum|A| (never by observed
// extrema), so they stay in [-1, 1] and palettes do not drift between seeds.
struct WaveInterferenceField {
    math2B::PatternDomain2D domain;
    WaveBoundary boundary = WaveBoundary::Clamped;
    std::uint32_t termCount = 0;
    std::array<WaveTerm, kMaxWaveTerms> terms{};
    float amplitudeNorm = 1.0f;
    // Highest term frequency in cycles per local unit (anti-aliasing admission).
    float maxCyclesPerUnit = 0.0f;
    // Upper bound of |gradient| in normalized value per local unit.
    float gradientBound = 0.0f;

    // Pre-baked world-space constants populated by makeWaveInterferenceField for division-free evaluation:
    bool preparedValid = false;
    double invSpanU = 1.0;
    double invSpanV = 1.0;
    std::array<PreparedWaveTerm, kMaxWaveTerms> prepared{};

    [[nodiscard]] WaveSample evaluate(math::vec2 point) const noexcept;
};

enum class WavePreset : std::uint8_t {
    // Chladni-like nodal plate: cos(m u)cos(n v) - s*cos(n u)cos(m v) plus a
    // faint seeded detail pair, as eight periodic plane waves.
    NodalPlate,
    // A few seeded integer-lattice waves with random phases (periodic).
    LatticeRipple,
    // N evenly spaced directions (2N-fold rosette), centered; clamped only.
    Quasicrystal,
    // Exact 6-wave slice of the trigonometric gyroid nodal approximation
    // G(X,Y,Z) = sin(X)cos(Y) + sin(Y)cos(Z) + sin(Z)cos(X); clamped.
    // Its zero set approximates Schoen's minimal surface; no surface is solved.
    GyroidSlice,
};

struct WaveInterferenceParams {
    math2B::PatternDomain2D domain;
    WavePreset preset = WavePreset::NodalPlate;
    // NodalPlate / LatticeRipple integer mode range (cycles across the span).
    std::uint32_t minMode = 1u;
    std::uint32_t maxMode = 4u;
    // NodalPlate: seeded mix s in [mixMin, 1] and detail-pair amplitude.
    float mixMin = 0.6f;
    float detailAmplitude = 0.2f;
    // LatticeRipple term count.
    std::uint32_t rippleTerms = 4u;
    // Quasicrystal: direction count and cycles across the domain's U span.
    std::uint32_t quasiDirections = 4u;
    float quasiCycles = 6.0f;
    // GyroidSlice: 3D slice plane normal (e.g. {1,1,1} Kagome honeycomb, {0,0,1} square saddle),
    // cycles across the domain's U span, and normal offset in periods.
    math::vec3 gyroidNormal{1.0f, 1.0f, 1.0f};
    float gyroidCycles = 3.0f;
    float gyroidSliceOffset = 0.25f;
};

// Validates and normalizes an explicit term list (the shared core used by the
// presets). Rejects non-finite input, more than kMaxWaveTerms terms, zero total
// amplitude, a constant field, |cycles| > 256 and non-integer periodic cycles.
[[nodiscard]] std::expected<WaveInterferenceField, PatternGenerationError>
makeWaveInterferenceField(const math2B::PatternDomain2D& domain, WaveBoundary boundary,
                          std::span<const WaveTerm> terms);

[[nodiscard]] std::expected<WaveInterferenceField, PatternGenerationError>
generateWaveInterference(const WaveInterferenceParams& params, const SeedTree& seed);

} // namespace mgfx::procedural2B::patterns
