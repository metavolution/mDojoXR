#pragma once

// CPU-only preparation for replay. Each output scene owns a compact resource
// table; references to the same source resource within a scene are remapped once.
#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include "mgfx/procedural2B/core/SceneCompiler.h"

namespace mgfx::procedural2B {

struct GenerationPolicy;

struct ReplayLivingGroup {
    scene::Scene scene;
    LivingPhaseChannel channel{};
};

struct ReplayPartition {
    scene::Scene staticScene;
    scene::Scene dynamicScene;
    std::vector<ReplayLivingGroup> livingGroups;
};

// Extracts referenced meshes, materials and textures in one pass. Invalid
// indices fail rather than silently omitting objects; scene pose data remains
// available to copied skinned or node-bound objects.
[[nodiscard]] scene::Scene extractReplaySubScene(
    const scene::Scene& source,
    std::span<const std::size_t> objectIndices,
    const std::string& suffix);

// Living bindings take precedence over static/dynamic classification. Groups
// are exact, with no implicit phase quantization or first-object-wins policy.
// Different domains remain separate so their pose/resource indices stay local.
// An optional successor policy checks the partition's copied payloads before
// extraction. Without one, existing legacy behavior is unchanged.
[[nodiscard]] ReplayPartition partitionReplay(const CompiledWorld& compiled,
                                               const GenerationPolicy* policy = nullptr);

} // namespace mgfx::procedural2B
