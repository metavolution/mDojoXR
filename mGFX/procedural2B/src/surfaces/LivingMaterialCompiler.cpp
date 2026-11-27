#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>

namespace mgfx::procedural2B::surfaces {

LivingPresentationState evaluateLivingPresentation(
    const LivingPhaseChannel& channel, double presentationTimeSeconds,
    const LivingPresentationControls& controls) noexcept {
    // Admit only a known, enabled mode. Hosts supply intent once; the domain
    // evaluator owns the rule instead of each draw loop reinterpreting it.
    const bool enabled = controls.animate &&
        ((channel.mode == LivingAnimationMode::Breathing && controls.breathing) ||
         (channel.mode == LivingAnimationMode::ArcLengthPulse && controls.pulse));
    return evaluateLivingPresentation(channel, presentationTimeSeconds,
        controls.speed, controls.intensity, enabled, controls.pulsePath);
}

LivingPresentationState evaluateLivingPresentation(
    const LivingPhaseChannel& channel, double presentationTimeSeconds,
    float speed, float intensity, bool enabled) noexcept {
    return evaluateLivingPresentation(channel, presentationTimeSeconds, speed, intensity,
                                      enabled, LivingPulsePath::Loop);
}

LivingPresentationState evaluateLivingPresentation(
    const LivingPhaseChannel& channel, double presentationTimeSeconds,
    float speed, float intensity, bool enabled, LivingPulsePath path) noexcept {
    LivingPresentationState state;
    if (!enabled || !std::isfinite(presentationTimeSeconds) ||
        !std::isfinite(speed) || !std::isfinite(intensity) ||
        !std::isfinite(channel.pulseAmplitude) || channel.pulseAmplitude < 0 ||
        !std::isfinite(channel.phaseOffsetRadians)) return state;
    const double rateScale = std::clamp(static_cast<double>(speed), 0.0, 2.0);
    const double amplitude = channel.pulseAmplitude * std::clamp(static_cast<double>(intensity), 0.0, 2.0);
    constexpr double tau = 2.0 * std::numbers::pi_v<double>;
    const auto phase = [&](double rate) {
        const double scaledRate = rate * rateScale;
        // Reduce before multiplication: even a finite very large elapsed time
        // must not overflow or lose the small authored phase offset.
        const double timePhase = scaledRate != 0.0
            ? std::fmod(presentationTimeSeconds, 1.0 / std::abs(scaledRate)) * scaledRate : 0.0;
        double result = std::fmod(timePhase + std::fmod(channel.phaseOffsetRadians / tau, 1.0), 1.0);
        if (result < 0.0) result += 1.0;
        return result;
    };
    if (channel.mode == LivingAnimationMode::Breathing) {
        if (!std::isfinite(channel.pulseFrequencyHz) ||
            !std::isfinite(channel.baseEmissive.x) || !std::isfinite(channel.baseEmissive.y) ||
            !std::isfinite(channel.baseEmissive.z)) return state;
        const double base = std::max({channel.baseEmissive.x, channel.baseEmissive.y, channel.baseEmissive.z});
        if (base > 0.0) {
            const double wave = 0.5 + 0.5 * std::sin(phase(channel.pulseFrequencyHz) * tau);
            state.emissiveScale = static_cast<float>(std::min(
                1.0 + amplitude * wave / base, static_cast<double>(std::numeric_limits<float>::max())));
        }
    } else if (channel.mode == LivingAnimationMode::ArcLengthPulse && amplitude > 0.0) {
        if (!std::isfinite(channel.solitonSpeed) || !std::isfinite(channel.solitonWidth) ||
            (path != LivingPulsePath::Loop && path != LivingPulsePath::PingPong)) return state;
        state.arcLengthPulse.emplace();
        const double cycle = phase(channel.solitonSpeed);
        if (path == LivingPulsePath::PingPong) {
            // Cosine easing gives zero velocity at both ends: each cycle sends
            // energy out and back, retaining the channel's authored phase offset.
            const double position = 0.5 - 0.5 * std::cos(cycle * tau);
            state.arcLengthPulse->wavePhase = std::min(static_cast<float>(position),
                                                       std::nextafter(1.0f, 0.0f));
        } else {
            const float wavePhase = static_cast<float>(cycle);
            // A normalized double just below one can round to 1.0f.
            state.arcLengthPulse->wavePhase = wavePhase < 1.0f ? wavePhase : 0.0f;
        }
        state.arcLengthPulse->pulseAmplitude = static_cast<float>(std::min(
            amplitude, static_cast<double>(std::numeric_limits<float>::max())));
        state.arcLengthPulse->solitonWidth = std::clamp(channel.solitonWidth, 0.04f, 0.45f);
    }
    return state;
}

LivingPhaseBank compileLivingPhaseBank(
    SceneCompiler& compiler,
    const LivingPhaseBankSpec& spec) {
    LivingPhaseBank bank{};
    for (std::size_t k = 0; k < LivingPhaseBank::kBucketCount; ++k) {
        const float phase = static_cast<float>(k) / static_cast<float>(LivingPhaseBank::kBucketCount);

        LivingPhaseChannel ch{};
        ch.phaseGroup = static_cast<std::uint32_t>(k);
        ch.baseEmissive = spec.emissiveColor * spec.baseStrength;
        ch.pulseAmplitude = spec.pulseAmplitude;
        ch.pulseFrequencyHz = spec.pulseFrequencyHz;
        ch.phaseOffsetRadians = 2.0f * std::numbers::pi_v<float> * phase;
        ch.solitonSpeed = spec.solitonSpeed;
        ch.solitonWidth = spec.solitonWidth;
        bank.channels[k] = ch;

        SemanticMaterialSpec mat{};
        mat.name = spec.baseName + "_phase" + std::to_string(k);
        mat.role = SemanticMaterialRole::LivingLuminaire;
        mat.baseColorFactor = spec.baseColorFactor;
        mat.metallicFactor = spec.metallic;
        mat.roughnessFactor = spec.roughness;
        mat.emissiveFactor = spec.emissiveColor;
        mat.emissiveStrength = evaluateLivingChannelStrength(ch, 0.0f);
        mat.baseColorTex = spec.baseColorTex;
        mat.normalTex = spec.normalTex;
        mat.metallicRoughnessTex = spec.ormTex;
        mat.occlusionTex = spec.ormTex;
        bank.materials[k] = compiler.addSemanticMaterial(mat);
    }
    return bank;
}

void stampNormalizedArcLengthToUvY(
    scene::MeshData& mesh,
    const math::vec3& origin,
    const math::vec3& axis,
    bool radialFromOrigin) {
    if (mesh.vertices.empty()) return;

    const math::vec3 unitAxis = glm::length(axis) > 1.0e-5f
        ? glm::normalize(axis)
        : math::vec3(0.0f, 1.0f, 0.0f);

    float minCoord = 1.0e30f;
    float maxCoord = -1.0e30f;
    for (const auto& v : mesh.vertices) {
        const float c = radialFromOrigin
            ? glm::length(v.position - origin)
            : glm::dot(v.position - origin, unitAxis);
        minCoord = std::min(minCoord, c);
        maxCoord = std::max(maxCoord, c);
    }

    const float invSpan = (maxCoord - minCoord) > 1.0e-6f ? (1.0f / (maxCoord - minCoord)) : 0.0f;
    for (auto& v : mesh.vertices) {
        const float c = radialFromOrigin
            ? glm::length(v.position - origin)
            : glm::dot(v.position - origin, unitAxis);
        v.uv.y = std::clamp((c - minCoord) * invSpan, 0.0f, 1.0f);
    }
}

float evaluateLivingChannelStrength(
    const LivingPhaseChannel& channel,
    float timeSeconds) noexcept {
    const float arg = 2.0f * std::numbers::pi_v<float> *
                          (channel.pulseFrequencyHz * timeSeconds) +
                      channel.phaseOffsetRadians;
    // Smooth organic sine^2 breathing envelope so glow never snaps harshly:
    const float wave = 0.5f + 0.5f * std::sin(arg);
    const float baseMag = std::max({channel.baseEmissive.x, channel.baseEmissive.y, channel.baseEmissive.z});
    return std::max(0.0f, baseMag + channel.pulseAmplitude * wave);
}

ArcLengthPulseParams evaluateLivingArcLengthPulse(
    const LivingPhaseChannel& channel,
    float timeSeconds) noexcept {
    const float phaseShift = channel.phaseOffsetRadians / (2.0f * std::numbers::pi_v<float>);
    const float rawPhase = timeSeconds * channel.solitonSpeed + phaseShift;
    const float wrappedPhase = rawPhase - std::floor(rawPhase);
    ArcLengthPulseParams pulse{};
    pulse.wavePhase = wrappedPhase;
    pulse.pulseAmplitude = std::max(0.0f, channel.pulseAmplitude);
    pulse.solitonWidth = std::clamp(channel.solitonWidth, 0.04f, 0.45f);
    return pulse;
}

} // namespace mgfx::procedural2B::surfaces
