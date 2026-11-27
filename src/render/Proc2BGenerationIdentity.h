#pragma once

// Cold CPU-side publication gate for private Proc2B quality replacements.
// Geometry/domain validation and native residency remain presenter owners.
#include <optional>
#include <string_view>

#include "app/Proc2BRoomPolicy.h"
#include "render/SceneAdoptionFacts.h"

namespace mdojo {

[[nodiscard]] inline bool proc2BGenerationIdentityMatches(
    std::string_view activeRequest, std::string_view candidateRequest,
    const SceneAdoptionFacts& adoption) {
    if (activeRequest != candidateRequest || !adoption.roomAdopted ||
        !adoption.requestedProceduralUri || !adoption.room03b2) return false;
    const auto* descriptor = findProc2BModernRoomByUri(candidateRequest);
    if (!descriptor || !descriptor->isValidRecipe(candidateRequest) ||
        descriptor->resolveCanonicalUri(candidateRequest) != candidateRequest ||
        adoption.requestedRoom != descriptor->workloadId ||
        adoption.effectiveRoom != descriptor->workloadId ||
        *adoption.requestedProceduralUri != candidateRequest) return false;

    const auto& facts = *adoption.room03b2;
    if (facts.requestedUri != candidateRequest ||
        findProc2BModernRoomByUri(facts.uri) != descriptor) return false;
    std::optional<room03b2::Tier> tier;
    if (!descriptor->extractExplicitTier(facts.uri, tier) || !tier ||
        !descriptor->matchesEffectiveRecipe(candidateRequest, facts.uri)) return false;
    const std::string_view tierName = *tier == room03b2::Tier::Low ? "low" :
        *tier == room03b2::Tier::Med ? "med" : "high";
    return facts.tierName == tierName;
}

} // namespace mdojo
