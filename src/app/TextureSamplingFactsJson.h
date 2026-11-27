#pragma once

// Cold artifact serialization; no Vulkan borrows or sampler intent inference.
#include <nlohmann/json.hpp>
#include "mgfx/scene/TextureSamplingFacts.h"

namespace mdojo {

inline nlohmann::json textureSamplingKeyJson(const mgfx::scene::TextureSamplingKey& key) {
    const auto& s = key.sampler;
    return {{"format", key.format}, {"mipLevels", key.mipLevels}, {"sampler", {
        {"flags", s.flags}, {"magFilter", s.magFilter}, {"minFilter", s.minFilter},
        {"mipmapMode", s.mipmapMode}, {"addressU", s.addressU},
        {"addressV", s.addressV}, {"addressW", s.addressW},
        {"mipLodBias", s.mipLodBias}, {"anisotropyEnabled", s.anisotropyEnabled},
        {"maxAnisotropy", s.maxAnisotropy}, {"compareEnabled", s.compareEnabled},
        {"compareOp", s.compareOp}, {"minLod", s.minLod}, {"maxLod", s.maxLod},
        {"borderColor", s.borderColor},
        {"unnormalizedCoordinates", s.unnormalizedCoordinates}}}};
}

inline nlohmann::json textureSamplingFactsJson(const mgfx::scene::TextureSamplingFacts& facts) {
    using Json = nlohmann::json;
    const bool known = facts.known && facts.entryCount <= facts.entries.size();
    const char* state = !known ? "unknown" : facts.entryCount == 0 ? "empty"
        : facts.entryCount == 1 ? "uniform" : "mixed";
    Json entries = Json::array();
    if (known) {
        for (std::uint32_t i = 0; i < facts.entryCount; ++i) {
            const auto& entry = facts.entries[i];
            Json value = textureSamplingKeyJson(entry.key);
            value["count"] = entry.count;
            entries.push_back(value);
        }
    }
    return {{"state", state}, {"textureSlots", facts.textureSlots}, {"entries", entries}};
}

} // namespace mdojo
