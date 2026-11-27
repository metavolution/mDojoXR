#pragma once
#include <string_view>
#include <nlohmann/json.hpp>
#include "app/Room04a1Selection.h"
#include "render/procedural2A/Room04a1Facts.h"

namespace mdojo {
inline bool room04a1CanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64) return false;
    for (char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
inline bool room04a1FactsValid(const Room04a1Facts& f) noexcept {
    if (f.uri != kRoom04a1Uri || !room04a1CanonicalSha256(f.recipeSha256) ||
        !room04a1CanonicalSha256(f.modulesSha256) || !room04a1CanonicalSha256(f.budgetSha256) ||
        !room04a1CanonicalSha256(f.layoutSha256) || !room04a1CanonicalSha256(f.outputSha256) ||
        !room04a1CanonicalSha256(f.animationSha256) || !f.uniqueTriangles ||
        f.expandedTriangles != f.uniqueTriangles || f.uniqueTriangles > 512 ||
        f.instances != 6 || f.materials != 6 ||
        f.textureBytes != 262140 || !f.transientBytes ||
        f.transientBytes > 96 * 1024 * 1024 || !f.work || f.work > 8000000 ||
        f.textureSha256.size() != 3 || !f.staticBatches ||
        f.replayItems < f.staticBatches || f.replayItemLimit != 128 ||
        f.replayItems > f.replayItemLimit) return false;
    for (const auto& hash : f.textureSha256) if (!room04a1CanonicalSha256(hash)) return false;
    return true;
}
inline nlohmann::json room04a1FactsJson(const Room04a1Facts& f) {
    return {{"schema","mdojoxr.room04a1.generation.v1"},
        {"recipeSha256",f.recipeSha256},{"modulesSha256",f.modulesSha256},
        {"budgetSha256",f.budgetSha256},{"layoutSha256",f.layoutSha256},
        {"outputSha256",f.outputSha256},{"animationSha256",f.animationSha256},
        {"textureSha256",f.textureSha256},
        {"cpu",{{"uniqueTriangles",f.uniqueTriangles},{"expandedTriangles",f.expandedTriangles},
            {"instances",f.instances},{"textureBytes",f.textureBytes},{"transientBytes",f.transientBytes},
            {"work",f.work},{"materials",f.materials}}},
        {"native",{{"staticBatches",f.staticBatches},{"replayItems",f.replayItems},
            {"replayItemLimit",f.replayItemLimit},
            {"scope","environment-pre-cull-main-pass-per-eye-including-owned-floor"}}}};
}
} // namespace mdojo
