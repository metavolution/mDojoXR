#pragma once

#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

namespace mgfx::procedural2B::worlds {

// These are successor-only geometry strategies; legacy forest output is untouched.
enum class ArchiveCrownStyle : std::uint8_t { BroadRounded, FacetedClusters, AngularLeaves };

[[nodiscard]] CompiledWorld synthesizeArchiveStyleDomain(
    const WorldPlan& plan, const DomainDescriptor& domain);

} // namespace mgfx::procedural2B::worlds
