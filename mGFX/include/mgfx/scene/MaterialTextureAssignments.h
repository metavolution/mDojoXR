#pragma once

// Immutable cold adoption facts. No Image/material/descriptor handles escape.
// Ordered logical slots retain assignments that an aggregate histogram loses.
#include <array>
#include <cstdint>
#include <vector>
#include "mgfx/scene/TextureSamplingFacts.h"

namespace mgfx::scene {

struct MaterialTextureAssignments {
    static constexpr std::uint32_t kMaxTextures = 512;
    static constexpr std::uint32_t kMaxMaterials = 256;
    // Schema v1: descriptor bindings 1..18, in RenderSchema order. The imported
    // Scene's 17 source slots leave height (binding 18) explicitly unbound.
    static constexpr std::uint32_t kBindings = 18;
    using Material = std::array<std::int32_t, kBindings>;

    bool known = false;
    std::uint64_t textureSlots = 0;
    std::uint64_t materialSlots = 0;
    std::vector<TextureSamplingKey> textures; // Original logical texture order.
    std::vector<Material> materials; // Original material order; -1 = unbound.
};

} // namespace mgfx::scene
