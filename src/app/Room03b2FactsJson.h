#pragma once
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include "app/Room03bFactsJson.h"
#include "app/Room03b2Selection.h"
#include "app/Room04b1Selection.h"
#include "app/Room04b2Selection.h"
#include "app/Room04b3Selection.h"
#include "app/Room05cSelection.h"
#include "render/procedural2B/Room03B2Facts.h"

namespace mdojo {
// Product identity policy is shared with selection and replacement admission.
// The descriptor dispatches typed parsing; facts never authorize another host.
inline bool room03b2RecipeMatches(const Room03B2Facts& f, std::string_view uri) {
    const auto* effective = findProc2BModernRoomByUri(f.uri);
    return effective && effective == findProc2BModernRoomByUri(uri) &&
        effective->matchesEffectiveRecipe(uri, f.uri);
}
inline bool room03b2FactsValid(const Room03B2Facts& f, bool native = true) {
    std::optional<room03b2::Tier> resolvedTier{};
    const auto* descriptor = findProc2BModernRoomByUri(f.uri);
    if (!descriptor || descriptor != findProc2BModernRoomByUri(f.requestedUri) ||
        !descriptor->extractExplicitTier(f.uri, resolvedTier) || !resolvedTier ||
        !descriptor->isValidRecipe(f.requestedUri) ||
        descriptor->resolveCanonicalUri(f.uri) != f.uri ||
        descriptor->resolveCanonicalUri(f.requestedUri) != f.requestedUri) return false;
    if (!room03b2RecipeMatches(f, f.requestedUri) ||
        !room03bCanonicalSha256(f.intentSha256) || !room03bCanonicalSha256(f.semanticSha256) ||
        !room03bCanonicalSha256(f.outputSha256) || !room03bCanonicalSha256(f.modulesSha256) || f.domains.empty() || f.domains.size() > 8) return false;
    if (descriptor->workloadId == "room05b" &&
        (f.domains.size() != 3 || f.domains[0].id != "court" ||
         f.domains[1].id != "architecture" || f.domains[2].id != "flow-inserts")) return false;
    const auto tier = *resolvedTier;
    const std::string_view name = tier == room03b2::Tier::Low ? "low" : tier == room03b2::Tier::Med ? "med" : "high";
    const std::size_t cap = tier == room03b2::Tier::Low ? 48 : tier == room03b2::Tier::Med ? 96 : 150;
    const std::size_t uniqueCap = tier == room03b2::Tier::Low ? 32'000 : tier == room03b2::Tier::Med ? 70'000 : 160'000;
    const std::size_t expandedCap = tier == room03b2::Tier::Low ? 55'000 : tier == room03b2::Tier::Med ? 110'000 : 420'000;
    const std::size_t textureCap = (tier == room03b2::Tier::Low ? 8u : tier == room03b2::Tier::Med ? 24u : 96u) * 1024u * 1024u;
    if (f.tierName != name || f.replayItemLimit != cap || f.uniqueTriangles > uniqueCap ||
        f.expandedTriangles > expandedCap || f.textureBytes > textureCap) return false;
    std::size_t unique = 0, expanded = 0;
    bool court = false, architecture = false, flowInserts = false;
    for (std::size_t i = 0; i < f.domains.size(); ++i) {
        const auto& d = f.domains[i];
        if (d.id.empty() || !d.placementCertified || (d.expandedTriangles && !d.placementWorkItems) ||
            (d.clearanceLowerBound && (!std::isfinite(*d.clearanceLowerBound) || *d.clearanceLowerBound < 0)) ||
            !room03bCanonicalSha256(d.contentSha256) ||
            d.uniqueTriangles > std::numeric_limits<std::size_t>::max() - unique ||
            d.expandedTriangles > std::numeric_limits<std::size_t>::max() - expanded) return false;
        if (d.realization) {
            const auto& r = *d.realization;
            if (!std::isfinite(r.maxChordError) || r.maxChordError < 0 ||
                !std::isfinite(r.secondaryLeafFraction) || r.secondaryLeafFraction < 0 ||
                r.secondaryLeafFraction > 1 || r.retryReasons.size() > 3) return false;
            for (const auto reason : r.retryReasons)
                if (reason != 1u && reason != 2u && reason != 3u && reason != 5u && reason != 8u)
                    return false;
        }
        for (std::size_t j = 0; j < i; ++j) if (f.domains[j].id == d.id) return false;
        unique += d.uniqueTriangles; expanded += d.expandedTriangles;
        court |= d.id == "court" && d.expandedTriangles > 0;
        architecture |= d.id == "architecture" && d.expandedTriangles > 0;
        flowInserts |= d.id == "flow-inserts" && d.expandedTriangles > 0;
    }
    if (!court || !architecture || ((room05c::isRoomToken(f.uri) || room05b::isRoomToken(f.uri)) && !flowInserts) || unique != f.uniqueTriangles || expanded != f.expandedTriangles) return false;
    if (native && (!f.nativeTextureByteLimit || f.nativeTextureBytes > f.nativeTextureByteLimit || !f.replayItems || !f.staticBatches || f.replayItems < f.staticBatches ||
        f.dynamicBatches > f.replayItems || f.livingGroups > f.replayItems ||
        f.replayItems > cap || f.livingGroups > (tier == room03b2::Tier::Low ? 2u : tier == room03b2::Tier::Med ? 4u : 8u))) return false;
    return true;
}
inline nlohmann::json room03b2FactsJson(const Room03B2Facts& f, bool native = true) {
    nlohmann::json out = {{"schema", "mdojoxr.room03b2.facts.v1"},
        {"uri", f.uri}, {"requestedUri", f.requestedUri}, {"tier", f.tierName},
        {"intentSha256", f.intentSha256}, {"semanticSha256", f.semanticSha256},
        {"outputSha256", f.outputSha256}, {"modulesSha256", f.modulesSha256}, {"domains", nlohmann::json::array()},
        {"cpu", {{"uniqueTriangles",f.uniqueTriangles},{"expandedTriangles",f.expandedTriangles},
                 {"uniquePreparedTextureBytes",f.textureBytes}}}};
    for (const auto& d : f.domains) {
        nlohmann::json item = {{"id",d.id}, {"contentSha256",d.contentSha256},
            {"uniqueTriangles",d.uniqueTriangles}, {"expandedTriangles",d.expandedTriangles},
            {"textureBytes",d.textureBytes}, {"placementCertified",d.placementCertified},
            {"placementWorkItems",d.placementWorkItems}, {"clearanceLowerBound",nullptr},
            {"realization",nullptr}};
        if (d.clearanceLowerBound) item["clearanceLowerBound"] = *d.clearanceLowerBound;
        if (d.realization) {
            const auto& r = *d.realization;
            item["realization"] = {{"secondaryRadialSegments",r.secondaryRadialSegments},
                {"patternTileResolution",r.patternTileResolution}, {"degradationStep",r.degradationStep},
                {"maxChordError",r.maxChordError}, {"secondaryLeafFraction",r.secondaryLeafFraction},
                {"microdetailEnabled",r.microdetailEnabled}, {"retryReasons",r.retryReasons}};
        }
        out["domains"].push_back(std::move(item));
    }
    out["native"] = nullptr;
    if (native) out["native"] = {{"replayItems",f.replayItems},{"replayItemLimit",f.replayItemLimit},
        {"staticBatches",f.staticBatches},{"dynamicBatches",f.dynamicBatches},{"livingGroups",f.livingGroups},
        {"nativeTextureBytes",f.nativeTextureBytes},{"nativeTextureByteLimit",f.nativeTextureByteLimit},
        {"scope","environment-including-owned-court"}};
    return out;
}
} // namespace mdojo
