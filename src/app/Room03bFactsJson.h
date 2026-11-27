#pragma once

// Cold-artifact validation and JSON serialization for renderer-independent facts.
#include <cmath>
#include <string_view>

#include <nlohmann/json.hpp>

#include "app/Room03bSelection.h"
#include "render/procedural2B/Room03BFacts.h"

namespace mdojo {

[[nodiscard]] inline bool room03bCanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64u) return false;
    for (const char c : value) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

[[nodiscard]] inline bool room03bFactsValid(const Room03BFacts& f) noexcept {
    if (!isProcedural2BRoomUri(f.uri) || f.worldVariant.empty() || f.tierName.empty() ||
        !room03bCanonicalSha256(f.recipeSha256) ||
        !room03bCanonicalSha256(f.modulesSha256) ||
        !room03bCanonicalSha256(f.budgetSha256) ||
        !room03bCanonicalSha256(f.outputSha256) || f.domains.empty() ||
        f.candidatesEvaluated < 1u || f.candidatesEvaluated > 8u) {
        return false;
    }
    try {
        const auto recipe = room03b::parse(f.uri);
        const auto tier = f.tierName == "high" ? room03b::Tier::High : room03b::Tier::Med;
        if (!recipe || (f.tierName != "med" && f.tierName != "high") ||
            recipe->explicitTier != tier || recipe->seedCandidates != 1u ||
            recipe->seed != f.winningSeed || room03b::canonicalUri(*recipe) != f.uri) return false;
        bool matchingVariant = false;
        for (const auto& variant : room03b::kVariantDescriptors) {
            if (variant.kind == recipe->worldKind && variant.name == f.worldVariant)
                matchingVariant = true;
        }
        if (!matchingVariant) return false;
    } catch (...) {
        return false;
    }
    for (std::size_t i = 0; i < f.domains.size(); ++i) {
        const auto& domain = f.domains[i];
        if (domain.id.empty() || !room03bCanonicalSha256(domain.contentSha256)) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (f.domains[j].id == domain.id) return false;
        }
    }
    if (f.uniqueTriangles == 0u || f.expandedTriangles < f.uniqueTriangles ||
        f.instances == 0u || f.materials == 0u || f.staticBatches == 0u ||
        f.replayItems < f.staticBatches || f.replayItemLimit != kRoom03BReplayItemLimit ||
        f.replayItems > f.replayItemLimit ||
        !std::isfinite(f.minKeepoutClearanceMeters) || f.minKeepoutClearanceMeters < 0.0f ||
        !std::isfinite(f.aestheticScore) || f.aestheticScore < 0.0f || f.aestheticScore > 1.0f ||
        !std::isfinite(f.compileMs) || f.compileMs < 0.0) {
        return false;
    }
    return true;
}

// Runtime selects the requested seed exactly once and resolves an automatic tier
// from its render profile. Compare that effective recipe while retaining the
// original request (including its search count) as separate provenance.
[[nodiscard]] inline bool room03bRuntimeRecipeMatches(
    const Room03BFacts& f, std::string_view requestedUri) noexcept {
    if (f.candidatesEvaluated != 1u || (f.tierName != "med" && f.tierName != "high")) return false;
    try {
        auto requested = room03b::parse(requestedUri);
        if (!requested) return false;
        const auto tier = f.tierName == "high" ? room03b::Tier::High : room03b::Tier::Med;
        if (requested->explicitTier && *requested->explicitTier != tier) return false;
        room03b::pinRecipe(*requested, tier);
        return room03b::canonicalUri(*requested) == f.uri;
    } catch (...) {
        return false;
    }
}

[[nodiscard]] inline nlohmann::json room03bFactsJson(const Room03BFacts& f) {
    nlohmann::json result = {
        {"schema", "mdojoxr.room03b.generation.v2"},
        {"uri", f.uri},
        {"worldVariant", f.worldVariant},
        {"tier", f.tierName},
        {"recipeSha256", f.recipeSha256},
        {"modulesSha256", f.modulesSha256},
        {"budgetSha256", f.budgetSha256},
        {"outputSha256", f.outputSha256},
        {"winningSeed", f.winningSeed},
        {"candidatesEvaluated", f.candidatesEvaluated},
        {"domains", nlohmann::json::array()},
        {"cpu", {
            {"uniqueTriangles", f.uniqueTriangles},
            {"expandedTriangles", f.expandedTriangles},
            {"instances", f.instances},
            {"textureBytes", f.textureBytes},
            {"materials", f.materials},
            {"texturedUnlitMaterials", f.texturedUnlitMaterials},
            {"corePbrMaterials", f.corePbrMaterials},
            {"extendedPbrMaterials", f.extendedPbrMaterials},
            {"livingChannels", f.livingChannels},
            {"minKeepoutClearanceMeters", f.minKeepoutClearanceMeters},
            {"aestheticScore", f.aestheticScore},
            {"compileMs", f.compileMs},
        }},
        {"native", {
            {"staticBatches", f.staticBatches},
            {"windSwayBatches", f.windSwayBatches},
            {"replayItems", f.replayItems},
            {"replayItemLimit", f.replayItemLimit},
            {"scope", "environment-static-wind-living-including-owned-floor"},
        }},
    };
    for (const auto& domain : f.domains) {
        result["domains"].push_back({
            {"id", domain.id},
            {"contentSha256", domain.contentSha256},
            {"uniqueTriangles", domain.uniqueTriangles},
            {"expandedTriangles", domain.expandedTriangles},
            {"instances", domain.instances},
            {"textureBytes", domain.textureBytes},
            {"materials", domain.materials},
            {"texturedUnlitMaterials", domain.texturedUnlitMaterials},
            {"corePbrMaterials", domain.corePbrMaterials},
            {"extendedPbrMaterials", domain.extendedPbrMaterials},
            {"livingChannels", domain.livingChannels},
        });
    }
    return result;
}

} // namespace mdojo
