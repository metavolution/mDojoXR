#pragma once

#include <cstdint>

namespace mgfx {

// Renderer-local reasons that make the current scene unsuitable for sampling
// an older color history.  These bits describe observation/reprojection truth;
// they never imply that mathematical/scientific production is invalid.
enum class TemporalHistoryRejection : std::uint32_t {
    None                    = 0U,
    UnprovenRigidTransform  = 1U << 0U,
    InstancedMotion         = 1U << 1U,
    Skinning                = 1U << 2U,
    ProceduralDeformation   = 1U << 3U,
    ExternalGeometry        = 1U << 4U,
    ProceduralWorld         = 1U << 5U,
    VolumeObservation       = 1U << 6U,
    RigidHistoryCapacity    = 1U << 7U,
    ConflictingRigidObjectId = 1U << 8U,
    UnprovenColorObservation = 1U << 9U,
    // Construction owns no motion-image consumer, so temporal proof is skipped.
    // This is not a claim that the visible content has a valid predecessor.
    NoVelocityConsumer      = 1U << 10U,
    // The current implicit field supplies placeholder motion, not a proven
    // prior accepted field/view correspondence.
    UnprovenImplicitMotion  = 1U << 11U,
    // Supported rigid geometry has no matching accepted pose yet. Resolve
    // cold and seed history, but do not sample a prior frame.
    MissingRigidPredecessor = 1U << 12U,
};

[[nodiscard]] constexpr std::uint32_t temporalHistoryBit(
        TemporalHistoryRejection rejection) noexcept {
    return static_cast<std::uint32_t>(rejection);
}

// Frozen per-frame admission result. A missing accepted rigid pose permits a
// cold resolve; all other rejections bypass TAA. An accepted bypass invalidates
// color history without writing it; rejected submission preserves history.
struct TemporalHistoryAdmission final {
    std::uint32_t rejectionMask = 0U;

    constexpr void reject(TemporalHistoryRejection rejection) noexcept {
        rejectionMask |= temporalHistoryBit(rejection);
    }

    [[nodiscard]] constexpr bool allowsReprojection() const noexcept {
        return rejectionMask == 0U;
    }

    [[nodiscard]] constexpr bool allowsResolve() const noexcept {
        return (rejectionMask & ~temporalHistoryBit(
            TemporalHistoryRejection::MissingRigidPredecessor)) == 0U;
    }

    [[nodiscard]] constexpr bool rejectedBy(
            TemporalHistoryRejection rejection) const noexcept {
        return (rejectionMask & temporalHistoryBit(rejection)) != 0U;
    }
};

// Admission only for the bounded direct wind pilot. Other route checks (skin,
// external/indirect streams and accepted model predecessor) remain independent.
struct TemporalWindPilotFacts {
    bool enabled = false;
    bool wind = false;
    bool firstWindDraw = false;
    bool opaque = false;
    bool canonicalMesh = false;
    bool oneChunk = false;
    bool stableRevision = false;
    bool permittedFlags = false;
};
[[nodiscard]] constexpr bool admitsTemporalWindPilot(TemporalWindPilotFacts f) noexcept {
    return f.enabled && f.wind && f.firstWindDraw && f.opaque && f.canonicalMesh &&
           f.oneChunk && f.stableRevision && f.permittedFlags;
}

[[nodiscard]] constexpr bool validTemporalViewPredecessor(
        bool acceptedValid, std::uint64_t acceptedSequence,
        std::uint64_t acceptedGeneration, std::uint64_t acceptedEpoch,
        std::uint64_t sequence, std::uint64_t generation,
        std::uint64_t epoch, bool requireEpoch,
        std::uint64_t acceptedMeshGeneration, std::uint64_t meshGeneration) noexcept {
    return acceptedValid && sequence > 1 && acceptedSequence == sequence - 1 &&
           generation != 0 && acceptedGeneration == generation &&
           meshGeneration != 0 && acceptedMeshGeneration == meshGeneration &&
           (!requireEpoch || (epoch != 0 && acceptedEpoch == epoch));
}

} // namespace mgfx
