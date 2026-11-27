#pragma once

#include <memory>
#include <string>
#include <nlohmann/json.hpp>
#include "mgfx/scene/TextureContentFacts.h"

namespace mdojo {

inline nlohmann::json textureContentFactsJson(
        const std::shared_ptr<const mgfx::scene::TextureContentFacts>& facts) {
    using Json = nlohmann::json;
    const bool known = facts && facts->valid();
    Json textures = Json::array();
    if (known) {
        for (const auto& content : facts->textures) {
            textures.push_back({
                {"sha256", std::string(content.sha256.data(), content.sha256.size())},
                {"byteCount", content.byteCount},
                {"width", content.width}, {"height", content.height},
                {"mipLevels", content.mipLevels}, {"format", content.format},
                {"role", content.role},
                {"sourceDecodeSucceeded", content.sourceDecodeSucceeded}});
        }
    }
    return {{"state", known ? "known" : "unknown"},
            {"textureSlots", facts ? facts->textureSlots : 0}, {"textures", textures}};
}

} // namespace mdojo
