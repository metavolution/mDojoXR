#include "mgfx/procedural2B/patterns/WaveInterference.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace mgfx::procedural2B::patterns {
namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi_v<double>;
constexpr float kMaxCycles = 256.0f;

std::unexpected<PatternGenerationError> fail(const char* message) {
    return std::unexpected(PatternGenerationError{PatternGenerationFailure::InvalidInput, message});
}

// cos(2*pi*m*u) * cos(2*pi*n*v) == 0.5*cos(2*pi*(m*u + n*v)) + 0.5*cos(2*pi*(m*u - n*v)).
void appendProduct(std::array<WaveTerm, kMaxWaveTerms>& terms, std::size_t& count,
                   float m, float n, float amplitude) {
    terms[count++] = WaveTerm{m, n, 0.5f * amplitude, 0.0f};
    terms[count++] = WaveTerm{m, -n, 0.5f * amplitude, 0.0f};
}

} // namespace

WaveSample WaveInterferenceField::evaluate(math::vec2 point) const noexcept {
    if (preparedValid) {
        constexpr float kTwoPiF = 2.0f * std::numbers::pi_v<float>;
        const double u = (static_cast<double>(point.x) - domain.min.x) * invSpanU;
        const double v = (static_cast<double>(point.y) - domain.min.y) * invSpanV;
        float val = 0.0f;
        float gx = 0.0f;
        float gy = 0.0f;
        const std::uint32_t n = std::min<std::uint32_t>(termCount, static_cast<std::uint32_t>(kMaxWaveTerms));
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto& p = prepared[i];
            double cyc = p.cyclesU * u + p.cyclesV * v + p.normPhase;
            cyc -= std::nearbyint(cyc);
            const float phase = static_cast<float>(cyc) * kTwoPiF;
            const float c = std::cos(phase);
            const float s = std::sin(phase);
            val += p.scaledAmp * c;
            gx += p.gradScaleX * s;
            gy += p.gradScaleY * s;
        }
        return WaveSample{val, {gx, gy}};
    }

    const double spanU = static_cast<double>(domain.max.x) - domain.min.x;
    const double spanV = static_cast<double>(domain.max.y) - domain.min.y;
    if (!(spanU > 0.0) || !(spanV > 0.0)) return WaveSample{};
    const double u = (static_cast<double>(point.x) - domain.min.x) / spanU;
    const double v = (static_cast<double>(point.y) - domain.min.y) / spanV;
    double value = 0.0, du = 0.0, dv = 0.0;
    const std::uint32_t n = std::min<std::uint32_t>(termCount, static_cast<std::uint32_t>(kMaxWaveTerms));
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto& t = terms[i];
        const double phase = kTwoPi * (static_cast<double>(t.cyclesU) * u +
                                       static_cast<double>(t.cyclesV) * v) + t.phase;
        value += static_cast<double>(t.amplitude) * std::cos(phase);
        const double slope = -static_cast<double>(t.amplitude) * kTwoPi * std::sin(phase);
        du += slope * t.cyclesU;
        dv += slope * t.cyclesV;
    }
    const double norm = amplitudeNorm;
    return WaveSample{static_cast<float>(value * norm),
                      {static_cast<float>(du * norm / spanU), static_cast<float>(dv * norm / spanV)}};
}

std::expected<WaveInterferenceField, PatternGenerationError>
makeWaveInterferenceField(const math2B::PatternDomain2D& domain, WaveBoundary boundary,
                          std::span<const WaveTerm> terms) {
    if (!domain.valid()) return fail("invalid wave domain");
    if (terms.empty() || terms.size() > kMaxWaveTerms) return fail("wave term count must be in [1,16]");
    if (boundary != WaveBoundary::Periodic && boundary != WaveBoundary::Clamped)
        return fail("invalid wave boundary");
    const double spanU = static_cast<double>(domain.max.x) - domain.min.x;
    const double spanV = static_cast<double>(domain.max.y) - domain.min.y;
    WaveInterferenceField field;
    field.domain = domain;
    field.boundary = boundary;
    field.invSpanU = 1.0 / spanU;
    field.invSpanV = 1.0 / spanV;
    double amplitudeSum = 0.0, gradientSum = 0.0, maxCycles = 0.0;
    for (const auto& t : terms) {
        if (!std::isfinite(t.cyclesU) || !std::isfinite(t.cyclesV) || !std::isfinite(t.amplitude) ||
            !std::isfinite(t.phase) || std::abs(t.cyclesU) > kMaxCycles ||
            std::abs(t.cyclesV) > kMaxCycles || std::abs(t.amplitude) > 1.0e3f ||
            std::abs(t.phase) > 1.0e4f)
            return fail("non-finite or out-of-range wave term");
        if (boundary == WaveBoundary::Periodic &&
            (std::nearbyint(t.cyclesU) != t.cyclesU || std::nearbyint(t.cyclesV) != t.cyclesV))
            return fail("periodic wave terms require integer cycles across the domain");
        const double ku = t.cyclesU * field.invSpanU, kv = t.cyclesV * field.invSpanV;
        const double cyclesPerUnit = std::sqrt(ku * ku + kv * kv);
        amplitudeSum += std::abs(static_cast<double>(t.amplitude));
        gradientSum += std::abs(static_cast<double>(t.amplitude)) * kTwoPi * cyclesPerUnit;
        if (t.amplitude != 0.0f) maxCycles = std::max(maxCycles, cyclesPerUnit);
        field.terms[field.termCount++] = t;
    }
    if (!(amplitudeSum > 0.0) || !(maxCycles > 0.0) || !std::isfinite(gradientSum))
        return fail("wave field must contain a nonzero, non-constant term");
    const double norm = 1.0 / amplitudeSum;
    field.amplitudeNorm = static_cast<float>(norm);
    field.maxCyclesPerUnit = static_cast<float>(maxCycles);
    field.gradientBound = static_cast<float>(gradientSum * norm);
    for (std::uint32_t i = 0; i < field.termCount; ++i) {
        const auto& t = field.terms[i];
        const double cu = static_cast<double>(t.cyclesU);
        const double cv = static_cast<double>(t.cyclesV);
        const double ampNorm = static_cast<double>(t.amplitude) * norm;
        double normPhase = static_cast<double>(t.phase) / kTwoPi;
        normPhase -= std::nearbyint(normPhase);
        field.prepared[i] = PreparedWaveTerm{
            .cyclesU = cu,
            .cyclesV = cv,
            .normPhase = normPhase,
            .scaledAmp = static_cast<float>(ampNorm),
            .gradScaleX = static_cast<float>(-ampNorm * kTwoPi * (cu * field.invSpanU)),
            .gradScaleY = static_cast<float>(-ampNorm * kTwoPi * (cv * field.invSpanV)),
        };
    }
    field.preparedValid = true;
    return field;
}

std::expected<WaveInterferenceField, PatternGenerationError>
generateWaveInterference(const WaveInterferenceParams& p, const SeedTree& seed) {
    std::array<WaveTerm, kMaxWaveTerms> terms{};
    std::size_t count = 0;
    switch (p.preset) {
    case WavePreset::NodalPlate: {
        if (p.minMode < 1u || p.maxMode > 16u || p.minMode + 1u > p.maxMode ||
            !std::isfinite(p.mixMin) || p.mixMin < 0.0f || p.mixMin > 1.0f ||
            !std::isfinite(p.detailAmplitude) || p.detailAmplitude < 0.0f || p.detailAmplitude > 1.0f)
            return fail("invalid nodal plate parameters");
        auto stream = seed.child("wave/nodal-plate").stream();
        const auto lo = static_cast<std::int32_t>(p.minMode), hi = static_cast<std::int32_t>(p.maxMode);
        // Two distinct integers in [lo, hi]: draw the second from one fewer
        // value and skip over the first, so every ordered pair is reachable.
        const auto pickPair = [&](std::int32_t& m, std::int32_t& n) {
            m = stream.rangeInt(lo, hi);
            n = stream.rangeInt(lo, hi - 1);
            if (n >= m) ++n;
        };
        std::int32_t m = 0, n = 0;
        pickPair(m, n);
        const float mix = stream.range(p.mixMin, 1.0f);
        appendProduct(terms, count, static_cast<float>(m), static_cast<float>(n), 1.0f);
        appendProduct(terms, count, static_cast<float>(n), static_cast<float>(m), -mix);
        if (p.detailAmplitude > 0.0f) {
            std::int32_t m2 = 0, n2 = 0;
            // Bounded retry: with at least two modes there are >= 2 ordered
            // pairs, so a distinct pair exists; fall back to the swapped pair.
            pickPair(m2, n2);
            if (m2 == m && n2 == n) { m2 = n; n2 = m; }
            appendProduct(terms, count, static_cast<float>(m2), static_cast<float>(n2), p.detailAmplitude);
            appendProduct(terms, count, static_cast<float>(n2), static_cast<float>(m2), -p.detailAmplitude * mix);
        }
        return makeWaveInterferenceField(p.domain, WaveBoundary::Periodic,
                                         std::span<const WaveTerm>(terms.data(), count));
    }
    case WavePreset::LatticeRipple: {
        const std::uint32_t maxDistinctModes = 2u * p.maxMode * (p.maxMode + 1u);
        if (p.maxMode < 1u || p.maxMode > 16u || p.rippleTerms < 1u ||
            p.rippleTerms > kMaxWaveTerms || p.rippleTerms > maxDistinctModes)
            return fail("invalid lattice ripple parameters");
        auto stream = seed.child("wave/lattice-ripple").stream();
        const auto hi = static_cast<std::int32_t>(p.maxMode);
        std::array<std::pair<std::int32_t, std::int32_t>, kMaxWaveTerms> chosen{};
        const auto alreadyUsed = [&](std::int32_t m, std::int32_t n, std::size_t usedCount) noexcept {
            for (std::size_t k = 0; k < usedCount; ++k) {
                if (chosen[k].first == m && chosen[k].second == n) return true;
            }
            return false;
        };
        for (std::uint32_t i = 0; i < p.rippleTerms; ++i) {
            std::int32_t m = 0;
            std::int32_t n = 0;
            bool picked = false;
            for (unsigned attempt = 0; attempt < 8u; ++attempt) {
                m = stream.rangeInt(-hi, hi);
                n = stream.rangeInt(0, hi);
                if (m == 0 && n == 0) n = 1;
                // Canonicalize open half-plane {n > 0} U {n == 0, m > 0} so (-m, 0) and (m, 0) cannot collide:
                if (n == 0 && m < 0) m = -m;
                if (!alreadyUsed(m, n, count)) {
                    picked = true;
                    break;
                }
            }
            if (!picked) {
                // Deterministic bounded scan over canonical half-plane modes:
                for (std::int32_t cn = 0; cn <= hi && !picked; ++cn) {
                    const std::int32_t mStart = (cn == 0) ? 1 : -hi;
                    for (std::int32_t cm = mStart; cm <= hi; ++cm) {
                        if (!alreadyUsed(cm, cn, count)) {
                            m = cm;
                            n = cn;
                            picked = true;
                            break;
                        }
                    }
                }
            }
            chosen[count] = {m, n};
            const float amplitude = stream.range(0.5f, 1.0f);
            const float phase = static_cast<float>(kTwoPi) * stream.nextFloat01();
            terms[count++] = WaveTerm{static_cast<float>(m), static_cast<float>(n), amplitude, phase};
        }
        return makeWaveInterferenceField(p.domain, WaveBoundary::Periodic,
                                         std::span<const WaveTerm>(terms.data(), count));
    }
    case WavePreset::Quasicrystal: {
        if (p.quasiDirections < 2u || p.quasiDirections > kMaxWaveTerms ||
            !std::isfinite(p.quasiCycles) || !(p.quasiCycles > 0.0f) || p.quasiCycles > 64.0f || !p.domain.valid())
            return fail("invalid quasicrystal parameters");
        auto stream = seed.child("wave/quasicrystal").stream();
        // A seeded global rotation keeps the 2N-fold rosette but varies its
        // orientation; isotropy in local units scales V cycles by the aspect.
        const double rotation = std::numbers::pi_v<double> / p.quasiDirections * stream.nextFloat01();
        const double aspect = (static_cast<double>(p.domain.max.y) - p.domain.min.y) /
                              (static_cast<double>(p.domain.max.x) - p.domain.min.x);
        for (std::uint32_t j = 0; j < p.quasiDirections; ++j) {
            const double theta = rotation + std::numbers::pi_v<double> * j / p.quasiDirections;
            const double cu = p.quasiCycles * std::cos(theta);
            const double cv = p.quasiCycles * std::sin(theta) * aspect;
            // Phase zero at the domain center: every direction crests there,
            // so the rosette is centered on the panel.
            const double phase = -kTwoPi * 0.5 * (cu + cv);
            terms[count++] = WaveTerm{static_cast<float>(cu), static_cast<float>(cv), 1.0f,
                                      static_cast<float>(std::remainder(phase, kTwoPi))};
        }
        return makeWaveInterferenceField(p.domain, WaveBoundary::Clamped,
                                         std::span<const WaveTerm>(terms.data(), count));
    }
    case WavePreset::GyroidSlice: {
        if (!p.domain.valid() ||
            !std::isfinite(p.gyroidNormal.x) || !std::isfinite(p.gyroidNormal.y) || !std::isfinite(p.gyroidNormal.z) ||
            !std::isfinite(p.gyroidCycles) || !(p.gyroidCycles > 0.0f) || p.gyroidCycles > 64.0f ||
            !std::isfinite(p.gyroidSliceOffset) || std::abs(p.gyroidSliceOffset) > 64.0f)
            return fail("invalid gyroid slice parameters");
        const double nx = p.gyroidNormal.x;
        const double ny = p.gyroidNormal.y;
        const double nz = p.gyroidNormal.z;
        const double nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (!(nLen > 1.0e-4)) return fail("gyroid slice normal must be nonzero");
        const std::array<double, 3> nHat{nx / nLen, ny / nLen, nz / nLen};

        // Orthonormal basis (b1, b2) in the 2D slice plane perpendicular to nHat:
        const std::array<double, 3> ref = (std::abs(nHat[2]) < 0.9)
            ? std::array<double, 3>{0.0, 0.0, 1.0}
            : std::array<double, 3>{1.0, 0.0, 0.0};
        std::array<double, 3> b1{
            ref[1] * nHat[2] - ref[2] * nHat[1],
            ref[2] * nHat[0] - ref[0] * nHat[2],
            ref[0] * nHat[1] - ref[1] * nHat[0],
        };
        const double b1Len = std::sqrt(b1[0] * b1[0] + b1[1] * b1[1] + b1[2] * b1[2]);
        b1[0] /= b1Len; b1[1] /= b1Len; b1[2] /= b1Len;
        const std::array<double, 3> b2{
            nHat[1] * b1[2] - nHat[2] * b1[1],
            nHat[2] * b1[0] - nHat[0] * b1[2],
            nHat[0] * b1[1] - nHat[1] * b1[0],
        };

        auto stream = seed.child("wave/gyroid-slice").stream();
        const double rot = kTwoPi * stream.nextFloat01();
        const double depthShift = kTwoPi * (static_cast<double>(p.gyroidSliceOffset) +
                                            0.20 * (static_cast<double>(stream.nextFloat01()) - 0.5));
        const double cr = std::cos(rot);
        const double sr = std::sin(rot);
        const double aspect = (static_cast<double>(p.domain.max.y) - p.domain.min.y) /
                              (static_cast<double>(p.domain.max.x) - p.domain.min.x);

        // X_c(u, v) = 2*pi*(a_c * u + b_c * v) + phi_c for c in {X, Y, Z}:
        std::array<double, 3> a{};
        std::array<double, 3> b{};
        std::array<double, 3> phi{};
        for (std::size_t c = 0; c < 3u; ++c) {
            const double eu = cr * b1[c] + sr * b2[c];
            const double ev = -sr * b1[c] + cr * b2[c];
            a[c] = static_cast<double>(p.gyroidCycles) * eu;
            b[c] = static_cast<double>(p.gyroidCycles) * aspect * ev;
            phi[c] = depthShift * nHat[c] - std::numbers::pi_v<double> * (a[c] + b[c]);
        }

        // Schoen Gyroid G(X,Y,Z) = sin(X)cos(Y) + sin(Y)cos(Z) + sin(Z)cos(X)
        // via sin(A)cos(B) = 0.5*cos(A + B - pi/2) + 0.5*cos(A - B - pi/2):
        constexpr double kHalfPi = 0.5 * std::numbers::pi_v<double>;
        for (std::size_t c = 0; c < 3u; ++c) {
            const std::size_t d = (c + 1u) % 3u;
            const double cuPlus = a[c] + a[d];
            const double cvPlus = b[c] + b[d];
            // Constant projected terms still offset the field and its zero set.
            const double phPlus = std::remainder(phi[c] + phi[d] - kHalfPi, kTwoPi);
            terms[count++] = WaveTerm{static_cast<float>(cuPlus), static_cast<float>(cvPlus),
                                      0.5f, static_cast<float>(phPlus)};
            const double cuMinus = a[c] - a[d];
            const double cvMinus = b[c] - b[d];
            const double phMinus = std::remainder(phi[c] - phi[d] - kHalfPi, kTwoPi);
            terms[count++] = WaveTerm{static_cast<float>(cuMinus), static_cast<float>(cvMinus),
                                      0.5f, static_cast<float>(phMinus)};
        }
        return makeWaveInterferenceField(p.domain, WaveBoundary::Clamped,
                                         std::span<const WaveTerm>(terms.data(), count));
    }
    }
    return fail("unknown wave preset");
}

} // namespace mgfx::procedural2B::patterns
