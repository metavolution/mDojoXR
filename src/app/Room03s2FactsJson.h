#pragma once
#include <string_view>
#include <nlohmann/json.hpp>
#include "app/Room03s2Selection.h"
#include "render/procedural2A/Room03s2Facts.h"
#include "mgfx/core/Sha256.h"

namespace mdojo {
inline bool room03s2CanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64) return false;
    for (char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
inline std::string room03s2HashText(std::string_view value) {
    mgfx::core::Sha256 hash;
    hash.update(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
    return mgfx::core::sha256DigestHex(hash.finish());
}
inline bool room03s2FactsValid(const Room03s2Facts& f) {
    if (f.uri != kRoom03s2Uri || !room03s2CanonicalSha256(f.recipeSha256) ||
        !room03s2CanonicalSha256(f.modulesSha256) || !room03s2CanonicalSha256(f.budgetSha256) ||
        !room03s2CanonicalSha256(f.layoutSha256) || !room03s2CanonicalSha256(f.outputSha256) ||
        !room03s2CanonicalSha256(f.animationSha256) || !room03s2CanonicalSha256(f.architectureSha256) ||
        !room03s2CanonicalSha256(f.gardenSha256) || !room03s2CanonicalSha256(f.floorSha256) ||
        !f.uniqueTriangles || f.uniqueTriangles > kRoom03s2UniqueTrianglesLimit || !f.expandedTriangles ||
        f.expandedTriangles > kRoom03s2ExpandedTrianglesLimit || !f.instances || f.instances > kRoom03s2InstancesLimit ||
        !f.materials || f.materials > kRoom03s2MaterialsLimit || !f.textureBytes || f.textureBytes > 8 * 1024 * 1024 ||
        !f.gardenWork || f.gardenWork > 8000000 || !f.gardenTransientBytes ||
        f.gardenTransientBytes > 96 * 1024 * 1024 || f.textureSha256.empty() || f.textureSha256.size() > f.materials ||
        f.staticBatches < 3 || f.replayItems < f.staticBatches || f.replayItemLimit != 128 ||
        f.replayItems > f.replayItemLimit) return false;
    if (f.budgetSha256 != room03s2HashText(kRoom03s2BudgetPreimage) ||
        f.outputSha256 != room03s2HashText(room03s2OutputPreimage(
            f.architectureSha256, f.gardenSha256, f.floorSha256))) return false;
    for (const auto& hash : f.textureSha256) if (!room03s2CanonicalSha256(hash)) return false;
    return true;
}
inline nlohmann::json room03s2FactsJson(const Room03s2Facts& f) {
    return {{"schema","mdojoxr.room03s2.generation.v1"},
        {"recipeSha256",f.recipeSha256},{"modulesSha256",f.modulesSha256},
        {"budgetSha256",f.budgetSha256},{"layoutSha256",f.layoutSha256},
        {"outputSha256",f.outputSha256},{"animationSha256",f.animationSha256},
        {"architectureSha256",f.architectureSha256},{"gardenSha256",f.gardenSha256},
        {"floorSha256",f.floorSha256},{"textureSha256",f.textureSha256},
        {"cpu",{{"uniqueTriangles",f.uniqueTriangles},{"expandedTriangles",f.expandedTriangles},
            {"instances",f.instances},{"textureBytes",f.textureBytes},
            {"gardenTransientBytes",f.gardenTransientBytes},{"gardenWork",f.gardenWork},
            {"materials",f.materials}}},
        {"native",{{"staticBatches",f.staticBatches},{"replayItems",f.replayItems},
            {"replayItemLimit",f.replayItemLimit},
            {"scope","environment-pre-cull-main-pass-per-eye-including-owned-floor"}}}};
}
} // namespace mdojo
