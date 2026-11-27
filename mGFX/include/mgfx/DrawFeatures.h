#pragma once

// Typed CPU-side draw intent.
//
// The Vulkan shader ABI intentionally stays compact: MeshPushConstantBlock has
// one feature bitfield plus one vec4 payload.  Callers should not have to know
// how those bits/lane meanings are packed.  This value layer is the single
// translation boundary from readable intent to the compact GPU representation.
//
// Keep this deliberately small.  Refraction is quality/pass-owned and skinning
// is structural draw state, so neither belongs in this caller-authored effect
// value.  New fields should be added only when they describe a coherent draw
// behavior rather than another arbitrary shader toggle.

#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>

#include "mgfx/TemporalObjectId.h"
#include "mgfx/VisibilityPolicy.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/RenderSchema.h"

namespace mgfx {

struct ReliefDisplacementParams {
    float heightScale = 0.0f;
    float curvaturePower = 0.0f;
    bool poincareDisk = false;
};

struct CompactKineticParams {
    float audioBass = 0.0f;
    float audioMid = 0.0f;
    float radialStretch = 0.0f;
};

using DrawDeformation = std::variant<
    std::monostate,
    ReliefDisplacementParams,
    CompactKineticParams>;

// Per-pixel traveling Gaussian soliton pulse along normalized arc-length `uv.y`
// (Procedural 2B L3 living bioluminescence / cyber-circuit energy packets).
// Packed into `extraData.xyz` when `deformation` is `std::monostate`, leaving
// `extraData.w` available for `emissiveScale`.
struct ArcLengthPulseParams {
    float wavePhase = 0.0f;      // Normalized traveling crest position in [0, 1)
    float pulseAmplitude = 0.0f; // Soliton peak boost (>= 0; 0 = disabled)
    float solitonWidth = 0.14f;  // Gaussian sigma in normalized arc-length units
};

// A compact cosine-window emission crest over normalized per-vertex path phase.
// Path phase is carried in vertex color.r; texture coordinates are unavailable
// in the x lane while this feature is active.
struct PathTravelParams {
    float wavePhase = 0.0f;      // Crest position in [0, 1)
    float amplitude = 0.0f;      // Peak emission boost in [0, 0.5]
    float windowFraction = 0.2f; // Full window width in [0.05, 0.5]
    bool closedLoop = true;
};

struct DrawFeatures {
    // Disable both receiving and casting the primary shadow contribution for
    // this draw.  Global quality can still disable shadows for all draws.
    bool shadows = true;
    bool windSway = false;
    // Multiplier applied to the material's emissiveStrength in mesh.frag
    // without tinting baseAlbedo (packed into extraData.w when != 1.0f).
    float emissiveScale = 1.0f;
    DrawDeformation deformation{};
    std::optional<ArcLengthPulseParams> arcLengthPulse{};
    std::optional<PathTravelParams> pathTravel{};
};

struct DrawOptions {
    pbr::RenderMode renderMode = pbr::RenderMode::Full;
    DrawFeatures features{};
    bool doubleSided = false;
    bool hasSkinning = false;
    // Optional capture identity for an isolated opaque emission draw. The
    // receipt uses the encoded shader gain, never a second caller-authored gain.
    std::uint64_t emissionCaptureId = 0;
    double emissionCaptureSeconds = 0;
    // Caller-owned identity for single rigid draws. This does not allocate an
    // ID or guarantee temporal admission; external and instanced paths are not
    // covered by this field.
    TemporalObjectId temporalObject{};
    VisibilityPolicy visibility = VisibilityPolicy::Normal;
};

[[nodiscard]] inline std::uint32_t encodeDrawVisibility(VisibilityPolicy policy) {
    switch (policy) {
    case VisibilityPolicy::Normal: return 0;
    case VisibilityPolicy::AlwaysRender: return pbr::kFeatureFlagAlwaysRender;
    }
    throw std::invalid_argument("DrawOptions: invalid visibility policy");
}

enum class DrawVertexLayout : std::uint8_t {
    Full,
    Compact,
};

struct EncodedDrawFeatures {
    std::uint32_t flags = 0;
    math::vec4 extraData = math::vec4(0.0f);
};

namespace detail {

inline void requireFinite(float value, const char* field) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument(std::string("DrawFeatures: non-finite ") + field);
    }
}

} // namespace detail

// Encode exactly once at DrawQueue admission.  MeshPass may OR pass-owned
// features such as refraction or the typed skinning bit later; callers never
// manipulate those GPU bits themselves.
[[nodiscard]] inline EncodedDrawFeatures encodeDrawFeatures(
    const DrawFeatures& features,
    DrawVertexLayout layout,
    bool hasSkinning) {
    EncodedDrawFeatures encoded{};
    if (!features.shadows) {
        encoded.flags |= pbr::kFeatureFlagNoShadows;
    }
    if (features.windSway) {
        encoded.flags |= pbr::kFeatureFlagWindSway;
    }
    detail::requireFinite(features.emissiveScale, "emissiveScale");
    if (features.emissiveScale < 0.0f) {
        throw std::invalid_argument("DrawFeatures: negative emissiveScale");
    }

    if (const auto* relief = std::get_if<ReliefDisplacementParams>(&features.deformation)) {
        if (layout != DrawVertexLayout::Full) {
            throw std::invalid_argument(
                "DrawFeatures: relief displacement requires full InstanceData layout");
        }
        detail::requireFinite(relief->heightScale, "relief.heightScale");
        detail::requireFinite(relief->curvaturePower, "relief.curvaturePower");
        encoded.flags |= pbr::kFeatureFlagReliefDisplacement;
        encoded.extraData = math::vec4(
            relief->heightScale,
            relief->curvaturePower,
            relief->poincareDisk ? 1.0f : 0.0f,
            0.0f);
    } else if (const auto* kinetic = std::get_if<CompactKineticParams>(&features.deformation)) {
        if (layout != DrawVertexLayout::Compact) {
            throw std::invalid_argument(
                "DrawFeatures: compact kinetic deformation requires CompactInstanceData layout");
        }
        if (hasSkinning) {
            throw std::invalid_argument(
                "DrawFeatures: compact kinetic deformation and skinning share compact instance payload semantics");
        }
        detail::requireFinite(kinetic->audioBass, "compactKinetic.audioBass");
        detail::requireFinite(kinetic->audioMid, "compactKinetic.audioMid");
        detail::requireFinite(kinetic->radialStretch, "compactKinetic.radialStretch");
        encoded.flags |= pbr::kFeatureFlagCompactKinetic;
        encoded.extraData = math::vec4(
            kinetic->audioBass,
            kinetic->audioMid,
            kinetic->radialStretch,
            0.0f);
    }

    if (features.pathTravel.has_value()) {
        if (features.windSway) {
            throw std::invalid_argument(
                "DrawFeatures: pathTravel and wind gusts share bit 13; pathTravel requires windSway disabled");
        }
        if (layout != DrawVertexLayout::Full || hasSkinning) {
            throw std::invalid_argument(
                "DrawFeatures: pathTravel requires full instance layout without skinning");
        }
        if (!std::holds_alternative<std::monostate>(features.deformation) ||
            features.arcLengthPulse.has_value()) {
            throw std::invalid_argument(
                "DrawFeatures: pathTravel, arcLengthPulse and deformation share extraData.xyz");
        }
        const auto& travel = *features.pathTravel;
        detail::requireFinite(travel.wavePhase, "pathTravel.wavePhase");
        detail::requireFinite(travel.amplitude, "pathTravel.amplitude");
        detail::requireFinite(travel.windowFraction, "pathTravel.windowFraction");
        if (travel.wavePhase < 0.0f || travel.wavePhase >= 1.0f ||
            travel.amplitude < 0.0f || travel.amplitude > 0.5f ||
            travel.windowFraction < 0.05f || travel.windowFraction > 0.5f) {
            throw std::invalid_argument("DrawFeatures: pathTravel parameter out of range");
        }
        // This bit also selects the vertex attribute interpretation, including
        // at zero amplitude; it cannot be omitted as a numerical optimization.
        encoded.flags |= pbr::kFeatureFlagPathTravel;
        if (!travel.closedLoop) encoded.flags |= pbr::kFeatureFlagPathTravelOpen;
        encoded.extraData.x = travel.wavePhase;
        encoded.extraData.y = travel.amplitude;
        encoded.extraData.z = travel.windowFraction * 0.5f;
    }

    if (features.arcLengthPulse.has_value()) {
        if (!std::holds_alternative<std::monostate>(features.deformation)) {
            throw std::invalid_argument(
                "DrawFeatures: arcLengthPulse and deformation share extraData.xyz");
        }
        const auto& pulse = *features.arcLengthPulse;
        detail::requireFinite(pulse.wavePhase, "arcLengthPulse.wavePhase");
        detail::requireFinite(pulse.pulseAmplitude, "arcLengthPulse.pulseAmplitude");
        detail::requireFinite(pulse.solitonWidth, "arcLengthPulse.solitonWidth");
        if (pulse.pulseAmplitude < 0.0f) {
            throw std::invalid_argument("DrawFeatures: negative arcLengthPulse.pulseAmplitude");
        }
        if (pulse.pulseAmplitude > 0.0f) {
            const float sigma = std::max(pulse.solitonWidth, 0.02f);
            const float invTwoSigmaSq = 1.0f / (2.0f * sigma * sigma);
            const float wrappedPhase = pulse.wavePhase - std::floor(pulse.wavePhase);
            encoded.flags |= pbr::kFeatureFlagArcLengthPulse;
            encoded.extraData.x = wrappedPhase;
            encoded.extraData.y = pulse.pulseAmplitude;
            encoded.extraData.z = invTwoSigmaSq;
        }
    }

    if (features.emissiveScale != 1.0f) {
        encoded.flags |= pbr::kFeatureFlagEmissiveScale;
        encoded.extraData.w = features.emissiveScale;
    }

    return encoded;
}

} // namespace mgfx
