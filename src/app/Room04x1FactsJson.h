#pragma once
#include <string_view>
#include <nlohmann/json.hpp>
#include "app/Room04x1Selection.h"
#include "render/procedural2A/Room04x1Facts.h"

namespace mdojo {
inline bool room04x1CanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64) return false;
    for (char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
inline bool room04x1FactsValid(const Room04x1Facts& f) noexcept {
    if (f.uri != kRoom04x1Uri || !room04x1CanonicalSha256(f.recipeSha256) ||
        !room04x1CanonicalSha256(f.modulesSha256) || !room04x1CanonicalSha256(f.budgetSha256) ||
        !room04x1CanonicalSha256(f.layoutSha256) || !room04x1CanonicalSha256(f.outputSha256) ||
        !room04x1CanonicalSha256(f.animationSha256) || !f.uniqueTriangles ||
        (f.expandedTriangles <= f.uniqueTriangles || f.expandedTriangles > 96000) || f.uniqueTriangles > 32000 ||
        f.instances != 21 || f.materials != 9 ||
        f.textureBytes != 524280 || !f.transientBytes ||
        f.transientBytes > 96 * 1024 * 1024 || !f.work || f.work > 8000000 ||
        f.textureSha256.size() != 6 || !f.staticBatches ||
        f.staticBatches > 116 || f.replayItems < f.staticBatches + 12 || f.replayItemLimit != 128 ||
        f.replayItems > f.replayItemLimit) return false;
    for (const auto& hash : f.textureSha256) if (!room04x1CanonicalSha256(hash)) return false;
    return true;
}
inline nlohmann::json room04x1FactsJson(const Room04x1Facts& f) {
    return {{"schema","mdojoxr.room04x1.generation.v1"},
        {"recipeSha256",f.recipeSha256},{"modulesSha256",f.modulesSha256},
        {"budgetSha256",f.budgetSha256},{"layoutSha256",f.layoutSha256},
        {"outputSha256",f.outputSha256},{"animationSha256",f.animationSha256},
        {"textureSha256",f.textureSha256},
        {"cpu",{{"uniqueTriangles",f.uniqueTriangles},{"expandedTriangles",f.expandedTriangles},
            {"instances",f.instances},{"textureBytes",f.textureBytes},{"transientBytes",f.transientBytes},
            {"work",f.work},{"materials",f.materials},
            {"residentStarStreaks",384},{"expandedStarStreaks",1920}}},
        {"native",{{"staticBatches",f.staticBatches},{"replayItems",f.replayItems},
            {"replayItemLimit",f.replayItemLimit},
            {"scope","environment-pre-cull-main-pass-per-eye-including-owned-floor"}}}};
}
} // namespace mdojo
