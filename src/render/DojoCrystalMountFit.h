#pragma once

// CPU authoring fit for the existing crystal generator. Input mounts must
// already pass RoomSurfaceProbe support/obstruction validation. This adds an
// exact-vertex envelope check; it does not infer support or solid occupancy.
#include "assets/style/RoomSurfaceProbe.h"
#include "render/DojoDecorationLayout.h"

namespace mdojo {

struct DojoCrystalFitPolicy {
    style::RoomMountValidationPolicy mount;
    float maxEmbedding = 0.25f;
    float minVisibleProtrusion = 0.12f; // beyond the mount's contact gap
    std::size_t maxVertexTests = 1'000'000;
};

enum class DojoCrystalFitStatus : std::uint8_t {
    Fits, OutsideProfile, TooWide, TooTall, TooDeep, ExcessiveEmbedding, Buried,
};
[[nodiscard]] const char* dojoCrystalFitStatusName(DojoCrystalFitStatus status) noexcept;

struct DojoCrystalFitCheck {
    std::uint32_t round = 0;
    std::uint32_t anchorId = 0;
    DojoCrystalFitStatus status = DojoCrystalFitStatus::OutsideProfile;
    std::size_t shards = 0;
    mgfx::math::vec3 localMin{0.0f};
    mgfx::math::vec3 localMax{0.0f};
};

struct DojoCrystalMountFitResult {
    bool applied = false;
    std::string diagnostic;
    style::SourceAnchorDefinition definition;
    style::SourceAnchorSet anchors;
    std::vector<DojoCrystalFitCheck> checks; // bounded removal history
    std::uint32_t rounds = 0;
    std::size_t vertexTests = 0;
    std::string generatorConfigSha256;
};

// Fits the exact supplied profile/request, not all possible future recipes.
// Source is unchanged. Filtering may change the generator seed, so the final
// definition is regenerated and rechecked until no more removals are needed.
[[nodiscard]] DojoCrystalMountFitResult fitDojoCrystalMounts(
    const mgfx::scene::Scene& source,
    const style::SourceAnchorDefinition& validatedMounts,
    const mgfx::math::mat4& roomFromScene,
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::CrystalClusterDecorationRequest* request = nullptr,
    const DojoCrystalFitPolicy& policy = {});

} // namespace mdojo
