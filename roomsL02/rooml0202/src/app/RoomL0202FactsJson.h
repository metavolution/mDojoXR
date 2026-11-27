// Independent L01 room: rooml0202. Original room: room03s2.
#pragma once
#include <string_view>
#include <nlohmann/json.hpp>
#include "app/RoomL0202Selection.h"
#include "render/procedural2A/RoomL0202Facts.h"
#include "mgfx/core/Sha256.h"

namespace mdojo {
inline bool rooml0202CanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64) return false;
    for (char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
inline std::string rooml0202HashText(std::string_view value) {
    mgfx::core::Sha256 hash;
    hash.update(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
    return mgfx::core::sha256DigestHex(hash.finish());
}
inline bool rooml0202FactsValid(const RoomL0202Facts& f) {
    if (f.uri != kRoomL0202Uri || !rooml0202CanonicalSha256(f.recipeSha256) ||
        !rooml0202CanonicalSha256(f.modulesSha256) || !rooml0202CanonicalSha256(f.budgetSha256) ||
        !rooml0202CanonicalSha256(f.layoutSha256) || !rooml0202CanonicalSha256(f.outputSha256) ||
        !rooml0202CanonicalSha256(f.animationSha256) || !rooml0202CanonicalSha256(f.architectureSha256) ||
        !rooml0202CanonicalSha256(f.gardenSha256) || !rooml0202CanonicalSha256(f.floorSha256) ||
        !f.uniqueTriangles || f.uniqueTriangles > kRoomL0202UniqueTrianglesLimit || !f.expandedTriangles ||
        f.expandedTriangles > kRoomL0202ExpandedTrianglesLimit || !f.instances || f.instances > kRoomL0202InstancesLimit ||
        !f.materials || f.materials > kRoomL0202MaterialsLimit || !f.textureBytes || f.textureBytes > 8 * 1024 * 1024 ||
        !f.gardenWork || f.gardenWork > 8000000 || !f.gardenTransientBytes ||
        f.gardenTransientBytes > 96 * 1024 * 1024 || f.textureSha256.empty() || f.textureSha256.size() > f.materials ||
        f.staticBatches < 3 || f.replayItems < f.staticBatches || f.replayItemLimit != 128 ||
        f.replayItems > f.replayItemLimit) return false;
    if (f.budgetSha256 != rooml0202HashText(kRoomL0202BudgetPreimage) ||
        f.outputSha256 != rooml0202HashText(rooml0202OutputPreimage(
            f.architectureSha256, f.gardenSha256, f.floorSha256))) return false;
    for (const auto& hash : f.textureSha256) if (!rooml0202CanonicalSha256(hash)) return false;
    return true;
}
inline nlohmann::json rooml0202FactsJson(const RoomL0202Facts& f) {
    return {{"schema","mdojoxr.rooml0202.generation.v1"},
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

inline bool room03s2FactsValid(const RoomL0202Facts& f) { return rooml0202FactsValid(f); }
inline nlohmann::json room03s2FactsJson(const RoomL0202Facts& f) { return rooml0202FactsJson(f); }
} // namespace mdojo
