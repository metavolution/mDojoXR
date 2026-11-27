#include "render/DojoDecorationLayout.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "assets/AssetContentDigest.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace mdojo {
namespace {

using mgfx::math::mat4;
using mgfx::math::vec3;

constexpr std::uint32_t kDecorationSeed = 104729u;
constexpr std::string_view kDecorationGeneratorId = "dojo-decoration-layout";
constexpr std::uint32_t kDecorationGeneratorVersion = 6u;

struct Anchor {
    std::uint32_t stableId = 0;
    vec3 position{0.0f};
    vec3 forward{0.0f, 0.0f, -1.0f};
    vec3 up{0.0f, 1.0f, 0.0f};
};

struct StructuralStation {
    std::uint32_t stableId = 0;
    float zFraction = 0.0f;
};

// Canonical priority order. The first four are the established room rhythm;
// reduced profiles reveal complete left/right station pairs, while Desktop
// High may append the two farther peripheral pairs without moving earlier ones.
constexpr std::array<StructuralStation, 6> kStructuralStations{{
    {101u, -0.62f},
    {102u,  0.60f},
    {103u, -0.20f},
    {104u,  0.22f},
    {105u, -0.82f},
    {106u,  0.80f},
}};

[[nodiscard]] std::uint32_t mix32(std::uint32_t value) noexcept {
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

[[nodiscard]] float unitFloat(std::uint32_t key) noexcept {
    return static_cast<float>(mix32(key) & 0x00ffffffu) /
           static_cast<float>(0x01000000u);
}

[[nodiscard]] float signedUnit(std::uint32_t key) noexcept {
    return unitFloat(key) * 2.0f - 1.0f;
}

[[nodiscard]] std::size_t admittedStructuralStationCount(
    const DojoSceneProfile& profile) noexcept {
    return std::min<std::size_t>(profile.maxStructuralDecorationStations,
                                 kStructuralStations.size());
}

struct StructuralPierTransforms {
    mat4 post;
    mat4 capital;
};

[[nodiscard]] std::vector<StructuralPierTransforms> reviewedStructuralPiers(
    const DojoRoomEnvelope& e, std::size_t stationCount) {
    std::vector<StructuralPierTransforms> out;
    out.reserve(stationCount * 2u);

    const float sideX = std::max(0.75f, e.halfX - 0.38f);
    const float roomHeight = std::max(2.4f, e.ceilingY - e.floorY);
    const float ribHeight = roomHeight * 0.72f;
    const float ribY = e.floorY + 0.5f * ribHeight;
    constexpr float capitalThickness = 0.16f;
    // Both prototypes span [-0.5, 0.5]. Put the capital's bottom exactly
    // at the post's top; independent ceiling offsets used to leave a gap.
    const float capitalY = e.floorY + ribHeight + 0.5f * capitalThickness;

    for (std::size_t stationIndex = 0; stationIndex < stationCount; ++stationIndex) {
        const StructuralStation station = kStructuralStations[stationIndex];
        const float z = e.forwardZ + station.zFraction * e.halfZ;
        for (const float side : {-1.0f, 1.0f}) {
            const auto post = glm::scale(
                glm::translate(mat4(1.0f), vec3(side * sideX, ribY, z)),
                vec3(0.18f, ribHeight, 0.28f));
            const auto capital = glm::scale(
                glm::translate(mat4(1.0f), vec3(side * sideX, capitalY, z)),
                vec3(0.62f, capitalThickness, 0.34f));
            out.push_back({post, capital});
        }
    }
    return out;
}

[[nodiscard]] std::vector<Anchor> reviewedCrystalAnchors(
    const DojoRoomEnvelope& e, std::uint32_t maxAnchors) {
    const float sideX = std::max(0.5f, e.halfX - 0.55f);
    const float backZ = e.forwardZ - e.halfZ + 1.0f;
    const float midBackZ = e.forwardZ - e.halfZ * 0.42f;
    const float frontZ = e.forwardZ + e.halfZ - 1.05f;
    const float lowY = e.floorY + 0.45f;
    const float highY = e.ceilingY - 0.65f;

    // Stable ids are independent from vector position. Increasing profile
    // density therefore appends authored anchors without reseeding old shards.
    const vec3 floorForward{0.0f, 0.0f, -1.0f};
    const vec3 floorUp{0.0f, 1.0f, 0.0f};
    const vec3 ceilingForward{0.0f, 0.0f, 1.0f};
    const vec3 ceilingUp{0.0f, -1.0f, 0.0f};
    const std::array<Anchor, 12> authored{{
        {201u, {-sideX, lowY,  backZ}, floorForward, floorUp},
        {202u, { sideX, lowY,  backZ}, floorForward, floorUp},
        {203u, {-sideX, lowY,  midBackZ}, floorForward, floorUp},
        {204u, { sideX, lowY,  midBackZ}, floorForward, floorUp},
        {205u, {-sideX, highY, backZ + 0.6f}, ceilingForward, ceilingUp},
        {206u, { sideX, highY, backZ + 0.6f}, ceilingForward, ceilingUp},
        {207u, {-sideX, highY, midBackZ}, ceilingForward, ceilingUp},
        {208u, { sideX, highY, midBackZ}, ceilingForward, ceilingUp},
        {209u, {-sideX, lowY,  frontZ}, floorForward, floorUp},
        {210u, { sideX, lowY,  frontZ}, floorForward, floorUp},
        {211u, {-sideX, highY, frontZ - 0.45f}, ceilingForward, ceilingUp},
        {212u, { sideX, highY, frontZ - 0.45f}, ceilingForward, ceilingUp},
    }};

    const std::size_t count = std::min<std::size_t>(maxAnchors, authored.size());
    return std::vector<Anchor>(authored.begin(),
                               authored.begin() + static_cast<std::ptrdiff_t>(count));
}

[[nodiscard]] mat4 shardTransform(const Anchor& anchor,
                                  std::size_t shardIndex,
                                  std::uint32_t seed,
                                  float minScale, float maxScale) {
    const std::uint32_t shardKey = static_cast<std::uint32_t>(shardIndex);
    const std::uint32_t base = seed ^
        mix32(anchor.stableId * 0x9e3779b9u) ^
        mix32((shardKey + 1u) * 0x85ebca6bu);

    const float radialX = signedUnit(base ^ 0x11u) * 0.24f;
    const float radialZ = signedUnit(base ^ 0x23u) * 0.24f;
    const float heightJitter = unitFloat(base ^ 0x35u) * 0.18f;
    const float yaw = unitFloat(base ^ 0x47u) * glm::two_pi<float>();
    const float lean = signedUnit(base ^ 0x59u) * glm::radians(18.0f);
    const float radiusScale = 0.72f + unitFloat(base ^ 0x6bu) * 0.48f;
    const float heightScale = 0.62f + unitFloat(base ^ 0x7du) * 0.72f;
    const float themeScale = minScale + (maxScale - minScale) * unitFloat(base ^ 0x8fu);

    const vec3 up = glm::normalize(anchor.up);
    const vec3 forward = glm::normalize(anchor.forward);
    const vec3 right = glm::normalize(glm::cross(forward, up));

    mat4 basis(1.0f);
    basis[0] = mgfx::math::vec4(right, 0.0f);
    basis[1] = mgfx::math::vec4(up, 0.0f);
    basis[2] = mgfx::math::vec4(-forward, 0.0f);
    basis[3] = mgfx::math::vec4(anchor.position, 1.0f);

    mat4 model = glm::translate(
        basis, vec3(radialX, heightJitter, radialZ));
    model = glm::rotate(model, yaw, vec3(0.0f, 1.0f, 0.0f));
    model = glm::rotate(model, lean, vec3(1.0f, 0.0f, 0.0f));
    model = glm::scale(model, themeScale * vec3(0.34f * radiusScale,
                                   0.58f * heightScale,
                                   0.34f * radiusScale));
    return model;
}

[[nodiscard]] std::vector<Anchor> importedCrystalAnchors(
    const style::SourceAnchorSet& sourceAnchors,
    const mat4& sourcePlacement,
    std::uint32_t maxAnchors) {
    std::vector<Anchor> out;
    if (maxAnchors == 0) return out;
    out.reserve(std::min<std::size_t>(sourceAnchors.anchors.size(), maxAnchors));
    for (const style::SourceAnchor& source : sourceAnchors.anchors) {
        if (source.semantic != "crystal.mount") continue;
        const mgfx::math::vec4 p4 = sourcePlacement * mgfx::math::vec4(source.position, 1.0f);
        const vec3 forwardRaw = vec3(sourcePlacement * mgfx::math::vec4(source.forward, 0.0f));
        const vec3 upRaw = vec3(sourcePlacement * mgfx::math::vec4(source.up, 0.0f));
        const float forwardLength2 = glm::dot(forwardRaw, forwardRaw);
        if (!std::isfinite(p4.x) || !std::isfinite(p4.y) || !std::isfinite(p4.z) ||
            !std::isfinite(p4.w) || std::abs(p4.w) <= 1.0e-12f ||
            !std::isfinite(forwardLength2) || forwardLength2 <= 1.0e-12f) {
            continue;
        }
        const vec3 forward = forwardRaw * glm::inversesqrt(forwardLength2);
        const vec3 upProjected = upRaw - forward * glm::dot(upRaw, forward);
        const float upLength2 = glm::dot(upProjected, upProjected);
        if (!std::isfinite(upLength2) || upLength2 <= 1.0e-12f) continue;
        const vec3 position = vec3(p4) / p4.w;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) continue;
        out.push_back({
            .stableId = source.stableId,
            .position = position,
            .forward = forward,
            .up = upProjected * glm::inversesqrt(upLength2),
        });
        if (out.size() >= maxAnchors) break;
    }
    return out;
}

[[nodiscard]] std::uint32_t clusterSeed(
    const style::CrystalClusterDecorationRequest* request,
    std::string_view sourceAnchorSelectionSha256) noexcept {
    if (!request) return kDecorationSeed;
    // Imported randomness commits to the complete admitted anchor identity;
    // detail tiers never enter this key, so quality changes cannot move shards.
    std::uint32_t sourceKey = 0;
    for (const unsigned char byte : sourceAnchorSelectionSha256) {
        sourceKey = mix32(sourceKey ^ byte);
    }
    return mix32(request->seed ^ sourceKey);
}

[[nodiscard]] std::string generatorConfigSha256(
    const DojoRoomEnvelope& e, const DojoSceneProfile& profile,
    std::size_t stationCount, const std::vector<Anchor>& anchors,
    std::uint32_t shardsPerAnchor, std::string_view sourceAnchorSelectionSha256,
    const style::CrystalClusterDecorationRequest* request,
    std::uint32_t resolvedSeed, bool allowProceduralAnchors) {
    std::string canonical = "mdojoxr.dojoDecorationGenerator.v4\n";
    const auto appendU32 = [&canonical](std::string_view key, std::uint32_t value) {
        canonical.append(key);
        canonical.push_back('=');
        canonical.append(std::to_string(value));
        canonical.push_back('\n');
    };
    const auto appendFloatBits = [&appendU32](std::string_view key, float value) {
        appendU32(key, std::bit_cast<std::uint32_t>(value));
    };

    appendU32("generatorVersion", kDecorationGeneratorVersion);
    appendU32("authoredCrystalCluster", request ? 1u : 0u);
    if (request) {
        canonical.append("generator=crystal_cluster\nanchors=crystal.mount\n");
        appendU32("requestSeed", request->seed);
        appendU32("resolvedSeed", resolvedSeed);
        appendU32("minCount", request->minCount);
        appendU32("maxCount", request->maxCount);
        appendFloatBits("minScale", request->minScale);
        appendFloatBits("maxScale", request->maxScale);
        appendU32("allowProceduralAnchors", allowProceduralAnchors ? 1u : 0u);
    }
    appendU32("structuralStations", static_cast<std::uint32_t>(stationCount));
    for (std::size_t i = 0; i < stationCount; ++i) {
        appendU32("structuralStationId", kStructuralStations[i].stableId);
    }
    appendU32("crystalAnchors", static_cast<std::uint32_t>(anchors.size()));
    for (const Anchor& anchor : anchors) {
        appendU32("crystalAnchorId", anchor.stableId);
        appendFloatBits("crystalAnchorPositionX", anchor.position.x);
        appendFloatBits("crystalAnchorPositionY", anchor.position.y);
        appendFloatBits("crystalAnchorPositionZ", anchor.position.z);
        appendFloatBits("crystalAnchorForwardX", anchor.forward.x);
        appendFloatBits("crystalAnchorForwardY", anchor.forward.y);
        appendFloatBits("crystalAnchorForwardZ", anchor.forward.z);
        appendFloatBits("crystalAnchorUpX", anchor.up.x);
        appendFloatBits("crystalAnchorUpY", anchor.up.y);
        appendFloatBits("crystalAnchorUpZ", anchor.up.z);
    }
    canonical.append("sourceAnchorSelectionSha256=");
    canonical.append(sourceAnchorSelectionSha256);
    canonical.push_back('\n');
    appendU32("crystalShardsPerAnchor", shardsPerAnchor);
    appendU32("crystalRadialSides",
              std::clamp(profile.crystalRadialSides, 4u, 12u));
    appendU32("chamferedStructure",
              profile.admitChamferedStructuralDecorations ? 1u : 0u);
    appendFloatBits("floorY", e.floorY);
    appendFloatBits("ceilingY", e.ceilingY);
    appendFloatBits("halfX", e.halfX);
    appendFloatBits("halfZ", e.halfZ);
    appendFloatBits("forwardZ", e.forwardZ);

    const auto* bytes = reinterpret_cast<const std::uint8_t*>(canonical.data());
    return contentSha256Hex(
        std::span<const std::uint8_t>(bytes, canonical.size()));
}

}  // namespace

namespace {

DojoDecorationLayout compileLayout(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SourceAnchorSet* sourceAnchors,
    const mat4* sourcePlacement,
    const style::CrystalClusterDecorationRequest* request,
    bool allowProceduralAnchors) {
    if (request && !request->wellFormed()) {
        throw std::invalid_argument("malformed crystal cluster decoration request");
    }
    DojoDecorationLayout out;
    out.generatorId = std::string(kDecorationGeneratorId);
    out.generatorVersion = kDecorationGeneratorVersion;
    out.structuralStations = admittedStructuralStationCount(profile);
    out.shardsPerAnchor = std::clamp(profile.crystalShardsPerAnchor, 1u, 8u);
    if (request) out.shardsPerAnchor = std::min(out.shardsPerAnchor, request->maxCount);
    out.crystalRadialSides = std::clamp(profile.crystalRadialSides, 4u, 12u);
    out.chamferedStructuralGeometry =
        profile.admitChamferedStructuralDecorations;

    std::vector<Anchor> anchors;
    if (sourceAnchors && sourcePlacement) {
        anchors = importedCrystalAnchors(
            *sourceAnchors, *sourcePlacement, profile.maxCrystalDecorationAnchors);
    }
    if (!anchors.empty()) {
        out.usedSourceCrystalAnchors = true;
        out.sourceAnchorSelectionSha256 = sourceAnchors->selectionSha256;
    } else if (!request || allowProceduralAnchors) {
        anchors = reviewedCrystalAnchors(
            envelope, profile.maxCrystalDecorationAnchors);
    }

    out.crystalAnchors = anchors.size();
    const auto piers = reviewedStructuralPiers(envelope, out.structuralStations);
    out.woodRibTransforms.reserve(piers.size());
    out.bronzeBracketTransforms.reserve(piers.size());
    for (const auto& pier : piers) {
        out.woodRibTransforms.push_back(pier.post);
        out.bronzeBracketTransforms.push_back(pier.capital);
    }

    out.crystalPlacements.reserve(anchors.size() * out.shardsPerAnchor);
    const std::uint32_t seed = clusterSeed(request, out.sourceAnchorSelectionSha256);
    for (const Anchor& anchor : anchors) {
        const std::uint32_t count = request
            ? std::min(out.shardsPerAnchor, request->minCount +
                mix32(seed ^ mix32(anchor.stableId) ^ 0xc0u) %
                    (request->maxCount - request->minCount + 1u))
            : out.shardsPerAnchor;
        for (std::uint32_t shard = 0; shard < count; ++shard) {
            out.crystalPlacements.push_back({
                .anchorId = anchor.stableId,
                .shardIndex = shard,
                .primaryAtAnchor = shard == 0,
                .transform = shardTransform(anchor, shard, seed,
                    request ? request->minScale : 1.0f,
                    request ? request->maxScale : 1.0f),
            });
        }
    }

    out.generatorConfigSha256 = generatorConfigSha256(
        envelope, profile, out.structuralStations, anchors,
        out.shardsPerAnchor, out.sourceAnchorSelectionSha256,
        request, seed, allowProceduralAnchors);
    return out;
}

}  // namespace

DojoDecorationLayout compileDojoDecorationLayout(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::CrystalClusterDecorationRequest* request) {
    return compileLayout(envelope, profile, nullptr, nullptr, request, true);
}

DojoDecorationLayout compileDojoDecorationLayout(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SourceAnchorSet& sourceAnchors,
    const mat4& sourcePlacement,
    const style::CrystalClusterDecorationRequest* request,
    bool allowProceduralAnchors) {
    return compileLayout(envelope, profile, &sourceAnchors, &sourcePlacement,
                         request, allowProceduralAnchors);
}

}  // namespace mdojo
