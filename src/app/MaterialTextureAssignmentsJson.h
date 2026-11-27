#pragma once

#include <memory>
#include <nlohmann/json.hpp>
#include "app/TextureSamplingFactsJson.h"
#include "mgfx/scene/MaterialTextureAssignments.h"

namespace mdojo {

inline nlohmann::json materialTextureAssignmentsJson(
        const std::shared_ptr<const mgfx::scene::MaterialTextureAssignments>& facts) {
    using Facts = mgfx::scene::MaterialTextureAssignments;
    using Json = nlohmann::json;
    bool known = facts && facts->known && facts->textureSlots <= Facts::kMaxTextures &&
        facts->materialSlots <= Facts::kMaxMaterials &&
        facts->textures.size() == facts->textureSlots && facts->materials.size() == facts->materialSlots;
    if (known) {
        for (const auto& key : facts->textures) {
            if (!key.sampler.valid() || key.format == VK_FORMAT_UNDEFINED ||
                key.mipLevels == 0 || key.mipLevels > 32) known = false;
        }
        for (const auto& material : facts->materials) {
            for (const auto index : material) {
                if (index < -1 || (index >= 0 && static_cast<std::uint64_t>(index) >= facts->textureSlots))
                    known = false;
            }
            if (material.back() != -1) known = false; // Imported height is unbound in v1.
        }
    }
    Json textures = Json::array();
    Json materials = Json::array();
    if (known) {
        for (const auto& key : facts->textures) textures.push_back(textureSamplingKeyJson(key));
        for (const auto& material : facts->materials) materials.push_back(material);
    }
    return {{"state", known ? "known" : "unknown"},
        {"textureSlots", facts ? facts->textureSlots : 0},
        {"materialSlots", facts ? facts->materialSlots : 0},
        {"textures", textures}, {"materials", materials}};
}

} // namespace mdojo
