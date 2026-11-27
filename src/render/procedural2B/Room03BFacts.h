#pragma once

// Value-only provenance & GPU replay admission facts for `Room03B` (`procedural2B://room03b`).
//
// Deliberately free of `mGFX/procedural2B` headers so `SceneAdoptionFacts.h`,
// `SceneWorkloadIdentityJson.h`, and `MGFX_ENABLE_PROC2B=OFF` builds compile
// without linking `mGFX::procedural2B`.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mdojo {

inline constexpr std::size_t kRoom03BReplayItemLimit = 768;

struct Room03BDomainFacts {
    std::string id;
    std::string contentSha256;
    std::size_t uniqueTriangles = 0;
    std::size_t expandedTriangles = 0;
    std::size_t instances = 0;
    std::size_t textureBytes = 0;
    std::size_t materials = 0;
    std::uint32_t texturedUnlitMaterials = 0;
    std::uint32_t corePbrMaterials = 0;
    std::uint32_t extendedPbrMaterials = 0;
    std::size_t livingChannels = 0;
};

struct Room03BFacts {
    std::string uri;
    std::string worldVariant;
    std::string tierName;

    // Deterministic 64-hex FIPS 180-4 SHA-256 content & domain receipts:
    std::string recipeSha256;
    std::string modulesSha256;
    std::string budgetSha256;
    std::string outputSha256;
    std::vector<Room03BDomainFacts> domains;
    std::uint64_t winningSeed = 0;
    std::uint32_t candidatesEvaluated = 1;

    // Aggregated domain geometry, material, texture & keepout totals:
    std::size_t uniqueTriangles = 0;
    std::size_t expandedTriangles = 0;
    std::size_t instances = 0;
    std::size_t textureBytes = 0;
    std::size_t materials = 0;

    std::uint32_t texturedUnlitMaterials = 0;
    std::uint32_t corePbrMaterials = 0;
    std::uint32_t extendedPbrMaterials = 0;

    // Adopted GPU replay & phase-animation topology:
    std::size_t livingChannels = 0;
    std::size_t windSwayBatches = 0;
    std::size_t staticBatches = 0;
    std::size_t replayItems = 0;
    std::size_t replayItemLimit = kRoom03BReplayItemLimit;

    float minKeepoutClearanceMeters = 0.0f;
    float aestheticScore = 0.0f;
    double compileMs = 0.0;
};

} // namespace mdojo
