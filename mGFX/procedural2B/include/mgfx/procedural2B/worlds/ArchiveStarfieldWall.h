#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

namespace mgfx::procedural2B::worlds {

// Bump this tag if the star geometry or motion parameters change. The host
// binds it into the cyan-grid semantic identity and placement contract.
inline constexpr std::string_view kArchiveStarfieldWallVersion = "cyan-grid-starfield-v2";
inline constexpr std::size_t kArchiveStarfieldLayerCount = 3;

// The exact domain IDs are part of the prepared plan, not free-form metadata.
[[nodiscard]] std::optional<std::size_t> archiveStarfieldLayer(std::string_view domainId) noexcept;
[[nodiscard]] CompiledWorld synthesizeArchiveStarfieldLayer(
    const WorldPlan& plan, const DomainDescriptor& domain);

// Samples deterministic bounded translation in the wall plane. Invalid layers
// and negative/non-finite times produce zero displacement.
[[nodiscard]] math::vec3 evaluateArchiveStarfieldOffset(std::size_t layer, double seconds) noexcept;
// Conservative Euclidean displacement bound for placement certification.
[[nodiscard]] float archiveStarfieldMaxDisplacement(std::size_t layer) noexcept;

} // namespace mgfx::procedural2B::worlds
