#include "mgfx/procedural2B/patterns/ZenSandField.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>

#include "mgfx/procedural2B/math/ScalarField2D.h"
#include "mgfx/procedural2B/math/SdfPrimitives.h"

namespace mgfx::procedural2B::patterns {

ZenSandField::ZenSandField(ZenSandFieldParams params, const SeedTree& seed)
    : m_params(std::move(params)),
      m_grainSeed(static_cast<std::uint32_t>(seed.child("sand_grain").key() & 0xFFFFFFFFu)) {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    const float len = glm::length(m_params.rakeDirection);
    m_rakeDir = (len > 1.0e-5f) ? (m_params.rakeDirection / len) : math::vec2(1.0f, 0.0f);
    m_rakePerp = {-m_rakeDir.y, m_rakeDir.x};

    m_bgWaveLen = std::max(0.02f, m_params.grooveWavelength);
    m_bgWaveK = kTwoPi / m_bgWaveLen;
    m_stoneDecayLen = std::max(0.05f, m_params.stoneRippleDecayLength);
    m_stoneWaveLen = std::max(0.02f, m_params.stoneRippleWavelength);
    m_stoneWaveK = kTwoPi / m_stoneWaveLen;
    m_apronDecayLen = m_stoneWaveLen * 1.35f;

    m_preparedStones.reserve(m_params.stones.size());
    for (const auto& s : m_params.stones) {
        const math::vec2 r = glm::max(s.radii, math::vec2(1.0e-3f));
        m_preparedStones.push_back(PreparedStone{
            .center = s.center,
            .cosNeg = std::cos(-s.rotationRadians),
            .sinNeg = std::sin(-s.rotationRadians),
            .radii = r,
            .radiiSq = r * r,
            .minRadius = std::min(r.x, r.y),
            .apronMoundHeight = s.apronMoundHeight,
        });
    }
}

float ZenSandField::evaluateHeightOnly(const math::vec2& xz,
                                       float* outStoneDist,
                                       float* outCrest01) const noexcept {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

    auto evalStoneSdf = [](const math::vec2& p, const PreparedStone& s) noexcept -> float {
        const math::vec2 d = p - s.center;
        const math::vec2 local{d.x * s.cosNeg - d.y * s.sinNeg, d.x * s.sinNeg + d.y * s.cosNeg};
        const math::vec2 q = local / s.radii;
        const float k0 = glm::length(q);
        if (k0 <= 1.0e-6f) return -s.minRadius;
        const float k1 = glm::length(local / s.radiiSq);
        return k0 * (k0 - 1.0f) / std::max(k1, 1.0e-6f);
    };

    // 1. Background *Samon* rake coordinate & wave in [-1, 1]:
    float bgPhaseCoord = 0.0f;
    if (m_params.rakeStyle == ZenRakeStyle::LinearParallel) {
        bgPhaseCoord = glm::dot(xz, m_rakePerp);
    } else if (m_params.rakeStyle == ZenRakeStyle::MeanderingStream) {
        const float along = glm::dot(xz, m_rakeDir);
        const float across = glm::dot(xz, m_rakePerp);
        bgPhaseCoord = across +
                       m_params.streamMeanderAmplitude *
                           std::sin(along * m_params.streamMeanderFrequency * kTwoPi * 0.25f);
    } else {
        bgPhaseCoord = glm::length(xz);
    }

    // Slightly sharpened triangular-cosine Zen rake profile (authentic wooden rake tooth):
    const float rawCosBg = std::cos((bgPhaseCoord / m_bgWaveLen) * kTwoPi);
    const float shapedBg = 0.82f * rawCosBg + 0.18f * (2.0f * rawCosBg * rawCosBg - 1.0f);
    float height = m_params.grooveAmplitude * shapedBg;
    float crest = 0.5f + 0.5f * shapedBg;

    // 2. Smooth-min boulder island SDF & decaying concentric shoreline ripples:
    float stoneSdf = 1.0e6f;
    float moundHeight = 0.0f;
    if (!m_preparedStones.empty()) {
        stoneSdf = evalStoneSdf(xz, m_preparedStones[0]);
        moundHeight = m_preparedStones[0].apronMoundHeight;
        for (std::size_t i = 1; i < m_preparedStones.size(); ++i) {
            const float di = evalStoneSdf(xz, m_preparedStones[i]);
            const auto blend = math2B::sminPoly(stoneSdf, di, m_params.stoneSmoothMinK);
            stoneSdf = blend.distance;
            moundHeight = moundHeight * (1.0f - blend.blendFactor) +
                          m_preparedStones[i].apronMoundHeight * blend.blendFactor;
        }

        const float dPos = std::max(0.0f, stoneSdf);
        const float influence = std::exp(-dPos / m_stoneDecayLen);

        const float rawCosStone = std::cos((dPos / m_stoneWaveLen) * kTwoPi);
        const float shapedStone = 0.82f * rawCosStone + 0.18f * (2.0f * rawCosStone * rawCosStone - 1.0f);

        // Smoothly replace background parallel grooves with concentric stone ripples near island!
        const float w = std::clamp(influence * 1.18f, 0.0f, 1.0f);
        const float blendWeight = w * w * (3.0f - 2.0f * w);
        const float stoneWaveH = m_params.stoneRippleAmplitude * shapedStone;
        const float apronMound = moundHeight * std::exp(-dPos / m_apronDecayLen);

        height = height * (1.0f - blendWeight) + stoneWaveH * blendWeight + apronMound;
        crest = crest * (1.0f - blendWeight) + (0.5f + 0.5f * shapedStone) * blendWeight;
    }

    // 3. Crushed-granite pebble micro-relief:
    if (m_params.pebbleMicroAmplitude > 1.0e-6f) {
        const float grainVal = math2B::gradientNoiseValue2D(xz * m_params.pebbleFrequency, m_grainSeed);
        height += m_params.pebbleMicroAmplitude * grainVal;
    }

    if (outStoneDist) *outStoneDist = stoneSdf;
    if (outCrest01) *outCrest01 = std::clamp(crest, 0.0f, 1.0f);
    return height;
}

ZenSandSample ZenSandField::evaluateAnalytical(const math::vec2& xz) const noexcept {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    ZenSandSample out{};

    struct StoneSdfWithGrad {
        float dist = 0.0f;
        math::vec2 grad{0.0f};
    };
    auto evalStoneSdfGrad = [](const math::vec2& p, const PreparedStone& s) noexcept -> StoneSdfWithGrad {
        const math::vec2 d = p - s.center;
        const math::vec2 local{d.x * s.cosNeg - d.y * s.sinNeg, d.x * s.sinNeg + d.y * s.cosNeg};
        const math::vec2 q = local / s.radii;
        const float k0 = glm::length(q);
        if (k0 <= 1.0e-6f) return {-s.minRadius, math::vec2(0.0f)};

        const math::vec2 m = local / s.radiiSq;
        const float k1 = glm::length(m);
        if (k1 <= 1.0e-6f) {
            // The denominator is clamped, but the numerator still varies.
            const math::vec2 gradLocal = ((2.0f * k0 - 1.0f) / (k0 * 1.0e-6f)) * m;
            const math::vec2 gradWorld{
                gradLocal.x * s.cosNeg + gradLocal.y * s.sinNeg,
                -gradLocal.x * s.sinNeg + gradLocal.y * s.cosNeg,
            };
            return {k0 * (k0 - 1.0f) / 1.0e-6f, gradWorld};
        }
        const float dist = k0 * (k0 - 1.0f) / k1;
        const math::vec2 gradLocal =
            ((2.0f * k0 - 1.0f) / (k0 * k1)) * m -
            ((k0 * (k0 - 1.0f)) / (k1 * k1 * k1)) * (m / s.radiiSq);
        // Inverse rotation R^T from stone-local back to world XZ:
        const math::vec2 gradWorld{
            gradLocal.x * s.cosNeg + gradLocal.y * s.sinNeg,
            -gradLocal.x * s.sinNeg + gradLocal.y * s.cosNeg,
        };
        return {dist, gradWorld};
    };

    // 1. Background *Samon* rake coordinate, wave & exact analytical gradient:
    float bgPhaseCoord = 0.0f;
    math::vec2 gradBgCoord{0.0f};
    if (m_params.rakeStyle == ZenRakeStyle::LinearParallel) {
        bgPhaseCoord = glm::dot(xz, m_rakePerp);
        gradBgCoord = m_rakePerp;
    } else if (m_params.rakeStyle == ZenRakeStyle::MeanderingStream) {
        const float along = glm::dot(xz, m_rakeDir);
        const float across = glm::dot(xz, m_rakePerp);
        const float meanderOmega = m_params.streamMeanderFrequency * (kTwoPi * 0.25f);
        const float meanderArg = along * m_params.streamMeanderFrequency * kTwoPi * 0.25f;
        bgPhaseCoord = across + m_params.streamMeanderAmplitude * std::sin(meanderArg);
        gradBgCoord = m_rakePerp +
                      (m_params.streamMeanderAmplitude * meanderOmega * std::cos(meanderArg)) * m_rakeDir;
    } else {
        const float r = glm::length(xz);
        bgPhaseCoord = r;
        gradBgCoord = (r > 1.0e-6f) ? (xz / r) : math::vec2(0.0f);
    }

    const float bgArg = (bgPhaseCoord / m_bgWaveLen) * kTwoPi;
    const float rawCosBg = std::cos(bgArg);
    const float rawSinBg = std::sin(bgArg);
    const float shapedBg = 0.82f * rawCosBg + 0.18f * (2.0f * rawCosBg * rawCosBg - 1.0f);
    const float dShapedBg_dCoord = -m_bgWaveK * rawSinBg * (0.82f + 0.72f * rawCosBg);

    float height = m_params.grooveAmplitude * shapedBg;
    math::vec2 gradH = (m_params.grooveAmplitude * dShapedBg_dCoord) * gradBgCoord;
    float crest = 0.5f + 0.5f * shapedBg;

    // 2. Smooth-min boulder island SDF & decaying concentric shoreline ripples:
    float stoneSdf = 1.0e6f;
    if (!m_preparedStones.empty()) {
        const auto s0 = evalStoneSdfGrad(xz, m_preparedStones[0]);
        stoneSdf = s0.dist;
        math::vec2 gradStone = s0.grad;
        float moundHeight = m_preparedStones[0].apronMoundHeight;
        math::vec2 gradMound{0.0f};
        const float smoothK = m_params.stoneSmoothMinK;

        for (std::size_t i = 1; i < m_preparedStones.size(); ++i) {
            const auto si = evalStoneSdfGrad(xz, m_preparedStones[i]);
            const float prevSdf = stoneSdf;
            const math::vec2 prevGrad = gradStone;
            const float prevMound = moundHeight;

            const auto blend = math2B::sminPoly(prevSdf, si.dist, smoothK);
            const float bf = blend.blendFactor;
            stoneSdf = blend.distance;
            // Exact C1 envelope derivative of quadratic sminPoly:
            gradStone = (1.0f - bf) * prevGrad + bf * si.grad;

            math::vec2 gradBf{0.0f};
            if (smoothK > 1.0e-6f && bf > 0.0f && bf < 1.0f) {
                gradBf = (0.5f / smoothK) * (prevGrad - si.grad);
            }
            const float mi = m_preparedStones[i].apronMoundHeight;
            moundHeight = prevMound * (1.0f - bf) + mi * bf;
            gradMound = gradMound * (1.0f - bf) + (mi - prevMound) * gradBf;
        }

        const float dPos = std::max(0.0f, stoneSdf);
        const math::vec2 gradDPos = (stoneSdf > 0.0f) ? gradStone : math::vec2(0.0f);
        const float influence = std::exp(-dPos / m_stoneDecayLen);
        const float dInf_dd = -influence / m_stoneDecayLen;

        const float stoneArg = (dPos / m_stoneWaveLen) * kTwoPi;
        const float rawCosStone = std::cos(stoneArg);
        const float rawSinStone = std::sin(stoneArg);
        const float shapedStone = 0.82f * rawCosStone + 0.18f * (2.0f * rawCosStone * rawCosStone - 1.0f);
        const float dShapedStone_dd = -m_stoneWaveK * rawSinStone * (0.82f + 0.72f * rawCosStone);

        const float rawW = influence * 1.18f;
        const float w = std::clamp(rawW, 0.0f, 1.0f);
        const float dw_dd = (rawW > 0.0f && rawW < 1.0f) ? (1.18f * dInf_dd) : 0.0f;
        const float blendWeight = w * w * (3.0f - 2.0f * w);
        const float dBlend_dd = 6.0f * w * (1.0f - w) * dw_dd;

        const float stoneWaveH = m_params.stoneRippleAmplitude * shapedStone;
        const float dStoneWaveH_dd = m_params.stoneRippleAmplitude * dShapedStone_dd;
        const float apronExp = std::exp(-dPos / m_apronDecayLen);
        const float apronMound = moundHeight * apronExp;
        const math::vec2 gradApron =
            apronExp * gradMound - (apronMound / m_apronDecayLen) * gradDPos;

        const float bgHeight = height;
        height = bgHeight * (1.0f - blendWeight) + stoneWaveH * blendWeight + apronMound;
        gradH = (1.0f - blendWeight) * gradH +
                (blendWeight * dStoneWaveH_dd + (stoneWaveH - bgHeight) * dBlend_dd) * gradDPos +
                gradApron;
        crest = crest * (1.0f - blendWeight) + (0.5f + 0.5f * shapedStone) * blendWeight;
    }

    // 3. Crushed-granite pebble micro-relief + exact chain-rule gradient:
    if (m_params.pebbleMicroAmplitude > 1.0e-6f) {
        const auto grain = math2B::gradientNoise2D(xz * m_params.pebbleFrequency, m_grainSeed);
        height += m_params.pebbleMicroAmplitude * grain.value;
        gradH += (m_params.pebbleMicroAmplitude * m_params.pebbleFrequency) * grain.gradient;
    }

    out.height = height;
    out.gradient = gradH;
    out.normal = glm::normalize(math::vec3(-gradH.x, 1.0f, -gradH.y));
    out.stoneSignedDistance = stoneSdf;
    out.ridgeCrest01 = std::clamp(crest, 0.0f, 1.0f);
    out.roughness = 0.88f - 0.11f * out.ridgeCrest01;
    return out;
}

ZenSandSample ZenSandField::evaluate(const math::vec2& xz) const noexcept {
    if (m_params.analyticalGradient) {
        return evaluateAnalytical(xz);
    }

    ZenSandSample out{};
    out.height = evaluateHeightOnly(xz, &out.stoneSignedDistance, &out.ridgeCrest01);

    // Central finite difference with sub-centimeter step for exact smooth normals
    // across smooth-min transitions & micro-grain:
    constexpr float kEps = 0.0035f;
    const float hx1 = evaluateHeightOnly(xz + math::vec2(kEps, 0.0f), nullptr, nullptr);
    const float hx0 = evaluateHeightOnly(xz - math::vec2(kEps, 0.0f), nullptr, nullptr);
    const float hz1 = evaluateHeightOnly(xz + math::vec2(0.0f, kEps), nullptr, nullptr);
    const float hz0 = evaluateHeightOnly(xz - math::vec2(0.0f, kEps), nullptr, nullptr);

    out.gradient = {
        (hx1 - hx0) / (2.0f * kEps),
        (hz1 - hz0) / (2.0f * kEps),
    };
    out.normal = glm::normalize(math::vec3(-out.gradient.x, 1.0f, -out.gradient.y));
    // Troughs compact slightly smoother; crests expose faceted quartz/granite grains:
    out.roughness = 0.88f - 0.11f * out.ridgeCrest01;
    return out;
}

} // namespace mgfx::procedural2B::patterns
