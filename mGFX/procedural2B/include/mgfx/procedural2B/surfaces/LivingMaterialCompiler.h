#pragma once

// L3 Living Emissive Material & Arc-Length Phase Compiler (`LivingMaterialCompiler`)
// for `mgfx::procedural2B`.
//
// Coordinates two levels of living bioluminescent / circuit energy animation:
//   1. `LivingPhaseBank`: allocates 4 phase-staggered `LivingEmissive` materials
//      (0, pi/2, pi, 3pi/2) so hundreds of glowing veins, circuit conduits,
//      holocron rings, and blossoms breathe out-of-phase via 4 lightweight
//      material/draw updates—zero vertex buffer re-uploads!
//   2. `stampNormalizedArcLengthToUvY`: stamps root-to-tip normalized arc-length
//      \hat{s} \in [0, 1] into `Vertex::uv.y` so Phase P7's per-pixel traveling
//      soliton pulse shader `E(s, t)` glides smoothly from roots to tips!

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "mgfx/DrawFeatures.h"
#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B::surfaces {

struct LivingPresentationState {
    float emissiveScale = 1.0f;
    std::optional<ArcLengthPulseParams> arcLengthPulse;
};

// Presentation-only motion: existing loops or a smooth out-and-back journey.
enum class LivingPulsePath : std::uint8_t { Loop, PingPong };

// One host snapshot for every living group in a draw. This is presentation
// policy only: no scene ownership, mutable clock, allocation or gameplay state.
struct LivingPresentationControls {
    bool animate = true;
    bool breathing = true;
    bool pulse = true;
    float speed = 1.0f;
    float intensity = 1.0f;
    LivingPulsePath pulsePath = LivingPulsePath::Loop;
};

// Both native hosts use the same admission policy, so disabling one kind of
// animation cannot accidentally disable or modulate the other kind.
[[nodiscard]] LivingPresentationState evaluateLivingPresentation(
    const LivingPhaseChannel& channel, double presentationTimeSeconds,
    const LivingPresentationControls& controls) noexcept;

// Successor presentation contract: breathing changes only the scalar strength;
// a traveling pulse changes only the spatial multiplier. Disabled animation
// preserves the authored baseline. Reduces renderer time in binary64 before
// converting phase to shader floats; no frame counter or independent clock.
[[nodiscard]] LivingPresentationState evaluateLivingPresentation(
    const LivingPhaseChannel& channel, double presentationTimeSeconds,
    float speed, float intensity, bool enabled) noexcept;

// Keeps the existing overload/ABI and channel/content layout unchanged. Path
// affects traveling pulses only; breathing and authored baseline are independent.
[[nodiscard]] LivingPresentationState evaluateLivingPresentation(
    const LivingPhaseChannel& channel, double presentationTimeSeconds,
    float speed, float intensity, bool enabled, LivingPulsePath path) noexcept;

struct LivingPhaseBankSpec {
    std::string baseName = "living_biolum";
    math::vec4 baseColorFactor{0.10f, 0.14f, 0.16f, 1.0f};
    math::vec3 emissiveColor{0.18f, 0.92f, 0.78f};
    float baseStrength = 0.75f;
    float pulseAmplitude = 0.65f;
    float pulseFrequencyHz = 0.32f;
    float solitonSpeed = 0.38f;
    float solitonWidth = 0.14f;
    float roughness = 0.32f;
    float metallic = 0.15f;
    scene::TextureIndex baseColorTex = scene::kNoTexture;
    scene::TextureIndex normalTex = scene::kNoTexture;
    scene::TextureIndex ormTex = scene::kNoTexture;
};

struct LivingPhaseBank {
    static constexpr std::size_t kBucketCount = 4u;
    std::array<scene::MaterialIndex, kBucketCount> materials{};
    std::array<LivingPhaseChannel, kBucketCount> channels{};

    [[nodiscard]] scene::MaterialIndex materialForBucket(std::uint32_t idx) const noexcept {
        return materials[idx % kBucketCount];
    }
    [[nodiscard]] const LivingPhaseChannel& channelForBucket(std::uint32_t idx) const noexcept {
        return channels[idx % kBucketCount];
    }
};

[[nodiscard]] LivingPhaseBank compileLivingPhaseBank(
    SceneCompiler& compiler,
    const LivingPhaseBankSpec& spec);

// Stamps normalized arc-length along `axis` (or radial distance from `origin`
// when `radialFromOrigin == true`) into `mesh.vertices[*].uv.y` in [0, 1].
void stampNormalizedArcLengthToUvY(
    scene::MeshData& mesh,
    const math::vec3& origin = math::vec3(0.0f),
    const math::vec3& axis = math::vec3(0.0f, 1.0f, 0.0f),
    bool radialFromOrigin = false);

// Evaluates instantaneous scalar emissive strength for a `LivingPhaseChannel` at `timeSeconds`.
[[nodiscard]] float evaluateLivingChannelStrength(
    const LivingPhaseChannel& channel,
    float timeSeconds) noexcept;

// Evaluates per-pixel traveling Gaussian soliton pulse parameters `E(s, t)` along
// normalized arc-length `uv.y` for a `LivingPhaseChannel` at `timeSeconds`.
[[nodiscard]] ArcLengthPulseParams evaluateLivingArcLengthPulse(
    const LivingPhaseChannel& channel,
    float timeSeconds) noexcept;

} // namespace mgfx::procedural2B::surfaces
