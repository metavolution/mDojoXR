// Independent L01 room: rooml0201. Original room: room02s1.
#include "render/procedural/ProceduralDojoRoom.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include "render/procedural/ProceduralDojoTextures.h"
#include "render/procedural/ProceduralMeshBuilder.h"

namespace mdojo::procedural {
namespace {

mgfx::math::vec3 safeNormalize(
    const mgfx::math::vec3& v,
    const mgfx::math::vec3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    return ProceduralMeshBuilder::safeNormalize(v, fallback);
}

[[nodiscard]] std::uint64_t parseSeedToken(std::string_view token) noexcept {
    std::uint64_t numSeed = 0;
    const auto convRes = std::from_chars(token.data(), token.data() + token.size(), numSeed);
    if (convRes.ec == std::errc{} && convRes.ptr == token.data() + token.size()) {
        return numSeed;
    }
    return ProceduralDojoRng::hashString64(token);
}

[[nodiscard]] float parseFloatToken(std::string_view token, float fallback) noexcept {
    float value = 0.0f;
    const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
    if (result.ec != std::errc{} || result.ptr != token.data() + token.size() ||
        !std::isfinite(value)) {
        return fallback;
    }
    return value;
}

// Adapter around ProceduralMeshBuilder + ProceduralLightField for concise
// architectural sub-part emission with automatic metric UVs, orthonormal
// tangents, outward CCW winding, and analytical interior cavity AO.
class GeometryBuilder {
public:
    GeometryBuilder(mgfx::scene::MeshData& targetMesh,
                    const mgfx::math::vec4& defaultColor,
                    const ProceduralLightField& lightField = {})
        : m_mesh(targetMesh), m_color(defaultColor), m_lightField(lightField) {}

    void setColor(const mgfx::math::vec4& c) noexcept { m_color = c; }

    void addQuad(
        const mgfx::math::vec3& v0,
        const mgfx::math::vec3& v1,
        const mgfx::math::vec3& v2,
        const mgfx::math::vec3& v3,
        const mgfx::math::vec3& outwardNormal,
        float uvScaleU = 1.0f,
        float /*uvScaleV*/ = 1.0f) {
        ProceduralMeshBuilder::appendMetricQuad(
            m_mesh, v0, v1, v2, v3, outwardNormal, m_color, m_lightField, uvScaleU);
    }

    void addBox(
        const mgfx::math::vec3& minP,
        const mgfx::math::vec3& maxP,
        float uvScale = 1.0f) {
        if (minP.x >= maxP.x || minP.y >= maxP.y || minP.z >= maxP.z) return;
        ProceduralMeshBuilder::appendBox(m_mesh, minP, maxP, m_color, m_lightField, uvScale);
    }

    void addPrismPipeZ(
        float centerX,
        float centerY,
        float radius,
        float z0,
        float z1,
        std::uint32_t sides = 8u,
        float uvScale = 1.0f,
        bool capEnds = false) {
        ProceduralMeshBuilder::appendPrismPipeZ(
            m_mesh, centerX, centerY, radius, z0, z1, sides,
            m_color, m_lightField, 0.3926991f, uvScale, capEnds);
    }

    void addChamferedPadY(
        float centerX,
        float centerZ,
        float halfX,
        float halfZ,
        float y0,
        float y1,
        float chamfer,
        float skirtBevel = 0.014f,
        float uvScale = 0.5f) {
        ProceduralMeshBuilder::appendChamferedPadY(
            m_mesh, centerX, centerZ, halfX, halfZ, y0, y1, chamfer,
            m_color, m_lightField, skirtBevel, uvScale);
    }

    void addRibbedBlastDoorLeafZ(
        float xOuter,
        float xInnerSeam,
        float y0,
        float y1,
        float zCenter,
        float halfThick,
        int leafSideSign,
        std::uint32_t ribCount = 4u,
        float uvScale = 0.75f) {
        ProceduralMeshBuilder::appendRibbedBlastDoorLeafZ(
            m_mesh, xOuter, xInnerSeam, y0, y1, zCenter, halfThick,
            leafSideSign, ribCount, m_color, m_lightField, uvScale);
    }

    void addAirlockVestibuleZ(
        float doorHalfWidth,
        float floorY,
        float doorTopY,
        float zInner,
        float vestibuleDepth,
        int outwardSign,
        const mgfx::math::vec4& wallTint,
        const mgfx::math::vec4& deckTint,
        float uvScale = 0.75f) {
        ProceduralMeshBuilder::appendAirlockVestibuleZ(
            m_mesh, doorHalfWidth, floorY, doorTopY, zInner, vestibuleDepth,
            outwardSign, wallTint, deckTint, m_lightField, uvScale);
    }

    void beginChunk() noexcept {
        m_chunkStartIndex = static_cast<std::uint32_t>(m_mesh.indices.size());
    }

    void endChunk() {
        const auto curEnd = static_cast<std::uint32_t>(m_mesh.indices.size());
        if (curEnd > m_chunkStartIndex) {
            ProceduralMeshBuilder::appendIndexedRangeChunk(
                m_mesh, m_chunkStartIndex, curEnd);
            m_chunkStartIndex = curEnd;
        }
    }

    // Extruded structural beam along 2D segment (p0 -> p1) with depth along Z
    // and 45-degree edge chamfers on the inward flange corners.
    void addBeam(
        const mgfx::math::vec2& p0,
        const mgfx::math::vec2& p1,
        float zMin,
        float zMax,
        float thickness,
        const mgfx::math::vec2& inwardDir) {
        const mgfx::math::vec2 dir = p1 - p0;
        const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
        if (len <= 1e-5f || zMax <= zMin) return;

        mgfx::math::vec2 perp(-dir.y / len, dir.x / len);
        if (perp.x * inwardDir.x + perp.y * inwardDir.y < 0.0f) {
            perp = -perp;
        }

        const float zSpan = zMax - zMin;
        const float edgeBevel = std::min(0.18f * zSpan, 0.16f * thickness);
        const mgfx::math::vec2 p0Shoulder = p0 + perp * (thickness - edgeBevel);
        const mgfx::math::vec2 p1Shoulder = p1 + perp * (thickness - edgeBevel);
        const mgfx::math::vec2 p0Inner    = p0 + perp * thickness;
        const mgfx::math::vec2 p1Inner    = p1 + perp * thickness;
        const float zIn0 = zMin + edgeBevel;
        const float zIn1 = zMax - edgeBevel;

        // Inward facing crown of beam
        addQuad(
            {p0Inner.x, p0Inner.y, zIn0}, {p1Inner.x, p1Inner.y, zIn0},
            {p1Inner.x, p1Inner.y, zIn1}, {p0Inner.x, p0Inner.y, zIn1},
            {perp.x, perp.y, 0.0f});

        // 45-degree chamfer bevels at -Z and +Z inner edges
        addQuad(
            {p0Shoulder.x, p0Shoulder.y, zMin}, {p1Shoulder.x, p1Shoulder.y, zMin},
            {p1Inner.x, p1Inner.y, zIn0}, {p0Inner.x, p0Inner.y, zIn0},
            safeNormalize({perp.x, perp.y, -1.0f}));
        addQuad(
            {p0Inner.x, p0Inner.y, zIn1}, {p1Inner.x, p1Inner.y, zIn1},
            {p1Shoulder.x, p1Shoulder.y, zMax}, {p0Shoulder.x, p0Shoulder.y, zMax},
            safeNormalize({perp.x, perp.y, 1.0f}));

        // Side web at -Z
        addQuad(
            {p0.x, p0.y, zMin}, {p1.x, p1.y, zMin},
            {p1Shoulder.x, p1Shoulder.y, zMin}, {p0Shoulder.x, p0Shoulder.y, zMin},
            {0.0f, 0.0f, -1.0f});

        // Side web at +Z
        addQuad(
            {p1.x, p1.y, zMax}, {p0.x, p0.y, zMax},
            {p0Shoulder.x, p0Shoulder.y, zMax}, {p1Shoulder.x, p1Shoulder.y, zMax},
            {0.0f, 0.0f, 1.0f});
    }

private:
    mgfx::scene::MeshData& m_mesh;
    mgfx::math::vec4 m_color;
    ProceduralLightField m_lightField;
    std::uint32_t m_chunkStartIndex = 0;
};

// Applies the 3-lobe directional vertex shading from Room01sLeanMaterials when
// `shadingMode == ProceduralShadingMode::LeanBakedUnlit`.
void applyLeanBakedUnlitShading(mgfx::scene::Scene& scene) {
    const mgfx::math::vec3 key  = glm::normalize(mgfx::math::vec3(0.55f, 0.75f, 0.35f));
    const mgfx::math::vec3 fill = glm::normalize(mgfx::math::vec3(-0.65f, 0.25f, -0.70f));

    for (auto& obj : scene.objects) {
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= scene.meshes.size() ||
            obj.material < 0 || static_cast<std::size_t>(obj.material) >= scene.materials.size()) {
            continue;
        }
        auto& mat = scene.materials[static_cast<std::size_t>(obj.material)];
        // Keep accent warning bars lit/emissive so red glow remains readable, matching Room01sLean
        if (mat.name == "Red Lights.001") {
            continue;
        }
        auto& mesh = scene.meshes[static_cast<std::size_t>(obj.mesh)];
        for (auto& vertex : mesh.vertices) {
            const mgfx::math::vec3 n = safeNormalize(vertex.normal);
            const float shade = std::clamp(
                0.32f + 0.42f * std::abs(glm::dot(n, key)) +
                0.16f * std::abs(glm::dot(n, fill)) + 0.10f * std::abs(n.y),
                0.32f, 1.0f);
            const mgfx::math::vec3 bakedRgb = mgfx::math::vec3(vertex.color) * shade;
            vertex.color = mgfx::math::vec4(bakedRgb, vertex.color.a);
        }
        mat.metallicFactor = 0.0f;
        mat.roughnessFactor = 0.95f;
        mat.anisotropyStrength = 0.0f;
        mat.baseColor = mgfx::scene::kNoTexture;
        mat.normal = mgfx::scene::kNoTexture;
        mat.metallicRoughness = mgfx::scene::kNoTexture;
        mat.occlusion = mgfx::scene::kNoTexture;
        mat.emissive = mgfx::scene::kNoTexture;
        mat.anisotropyTex = mgfx::scene::kNoTexture;
        if (mat.name == "outer space wallpapers.001") {
            mat.baseColorFactor = mgfx::math::vec4(0.02f, 0.03f, 0.05f, 1.0f);
            mat.emissiveFactor  = mgfx::math::vec3(0.0f);
        }
        mat.unlit = true;
        obj.castShadows = false;
    }
    scene.textures.clear();
}

}  // namespace

ProceduralDojoConfig parseProceduralDojoUri(std::string_view rawUri) {
    const std::string_view uri = resolveProceduralDojoUriAlias(rawUri);
    if (!isProceduralDojoRoomUri(uri)) {
        return ProceduralDojoConfig{};
    }

    const std::size_t queryPos = uri.find('?');
    if (queryPos == std::string_view::npos) {
        return ProceduralDojoConfig{};
    }

    std::string_view query = uri.substr(queryPos + 1);
    std::uint64_t masterSeed = 42ULL;
    std::string seedLabel = "room01-default";
    bool hasMasterSeed = false;
    std::optional<std::uint64_t> decorationSeedOverride;
    std::optional<std::uint64_t> decorationPlacementSeedOverride;
    std::optional<std::uint32_t> decorationLightBudget;
    std::optional<std::uint32_t> decorationPassBudget;
    std::optional<float> crystalMountDensity;
    std::optional<float> planterMountDensity;

    // Zero is a valid seed. Presence, not the numerical value, determines
    // whether the caller overrides a master-derived sub-part seed.
    std::optional<std::uint64_t> hullOverride;
    std::optional<std::uint64_t> archOverride;
    std::optional<std::uint64_t> louverOverride;
    std::optional<std::uint64_t> conduitOverride;
    std::optional<std::uint64_t> warnOverride;
    std::optional<std::uint64_t> portalOverride;
    std::optional<std::uint64_t> deckOverride;
    std::optional<std::uint64_t> lumOverride;
    std::optional<std::uint64_t> texOverride;
    ProceduralShadingMode shadingMode = ProceduralShadingMode::LitPbr;
    bool hasBaysOverride      = false;
    std::uint32_t baysOverride = 6u;
    bool hasSymmetryOverride  = false;
    BaySymmetryMode symOverride = BaySymmetryMode::BilateralAndLongitudinal;
    bool hasVestibuleOverride = false;
    bool vestibuleOverride    = true;
    std::optional<float> vestibuleDepthOverride;
    bool hasLightsOverride    = false;
    bool lightsOverride       = true;
    bool hasModeOverride      = false;
    bool hasPerfOverride      = false;
    ProceduralPerformanceTier perfOverride = ProceduralPerformanceTier::Auto;
    bool hasThemeOverride     = false;
    ProceduralThemePreset themeOverride = ProceduralThemePreset::Auto;
    bool hasDensityOverride   = false;
    float densityOverride     = 1.0f;
    bool hasDynamicOverride   = false;
    bool dynamicOverride      = true;
    std::optional<float> animationIntensityOverride;
    std::optional<float> breathingPeriodOverride;
    std::optional<float> breathingPhaseOverride;
    std::optional<float> breathingInhaleOverride;
    std::optional<float> breathingHoldOverride;
    std::optional<float> sanctuaryLagOverride;
    std::optional<bool> sanctuaryRippleOverride;
    std::optional<bool> dynamicChromaOverride;
    std::optional<float> accentEmissionOverride;
    std::optional<float> luminaireEmissionOverride;
    bool hasOculusOverride    = false;
    bool oculusOverride       = false;
    bool hasShimenawaOverride = false;
    bool shimenawaOverride    = false;

    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = (amp == std::string_view::npos) ? query : query.substr(0, amp);
        query = (amp == std::string_view::npos) ? std::string_view{} : query.substr(amp + 1);

        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = pair.substr(0, eq);
        const std::string_view val = pair.substr(eq + 1);
        if (val.empty()) continue;

        if (key == "seed") {
            masterSeed = parseSeedToken(val);
            seedLabel = std::string(val);
            hasMasterSeed = true;
        } else if (key == "decorationSeed") {
            decorationSeedOverride = parseSeedToken(val);
        } else if (key == "placementSeed") {
            decorationPlacementSeedOverride = parseSeedToken(val);
        } else if (key == "decorLights" || key == "decorPasses") {
            // A count is not a seed: never hash malformed input into a budget.
            std::uint32_t count = 0;
            const auto parsed = std::from_chars(val.data(), val.data() + val.size(), count);
            if (parsed.ec == std::errc{} && parsed.ptr == val.data() + val.size()) {
                if (key == "decorLights") decorationLightBudget = std::min(count, 16u);
                else decorationPassBudget = std::min(count, 3u);
            }
        } else if (key == "hullSeed") {
            hullOverride = parseSeedToken(val);
        } else if (key == "archSeed") {
            archOverride = parseSeedToken(val);
        } else if (key == "louverSeed") {
            louverOverride = parseSeedToken(val);
        } else if (key == "conduitSeed") {
            conduitOverride = parseSeedToken(val);
        } else if (key == "warnSeed") {
            warnOverride = parseSeedToken(val);
        } else if (key == "portalSeed") {
            portalOverride = parseSeedToken(val);
        } else if (key == "deckSeed") {
            deckOverride = parseSeedToken(val);
        } else if (key == "lumSeed") {
            lumOverride = parseSeedToken(val);
        } else if (key == "texSeed") {
            texOverride = parseSeedToken(val);
        } else if (key == "bays") {
            baysOverride = static_cast<std::uint32_t>(
                std::clamp<std::uint64_t>(parseSeedToken(val), 2ULL, 12ULL));
            hasBaysOverride = true;
        } else if (key == "symmetry") {
            hasSymmetryOverride = true;
            if (val == "asymmetric" || val == "stochastic") {
                symOverride = BaySymmetryMode::AsymmetricStochastic;
            } else if (val == "bilateral") {
                symOverride = BaySymmetryMode::BilateralOnly;
            } else {
                symOverride = BaySymmetryMode::BilateralAndLongitudinal;
            }
        } else if (key == "vestibule") {
            hasVestibuleOverride = true;
            vestibuleOverride = !(val == "0" || val == "false" || val == "off");
        } else if (key == "vestibuleDepth") {
            const float depth = parseFloatToken(val, std::numeric_limits<float>::quiet_NaN());
            if (std::isfinite(depth)) vestibuleDepthOverride = std::clamp(depth, 0.3f, 3.0f);
        } else if (key == "lights") {
            hasLightsOverride = true;
            lightsOverride = !(val == "0" || val == "false" || val == "off");
        } else if (key == "mode") {
            hasModeOverride = true;
            if (val == "lean" || val == "unlit") {
                shadingMode = ProceduralShadingMode::LeanBakedUnlit;
            } else {
                shadingMode = ProceduralShadingMode::LitPbr;
            }
        } else if (key == "perf" || key == "tier") {
            hasPerfOverride = true;
            if (val == "low" || val == "lean") {
                perfOverride = ProceduralPerformanceTier::Low;
            } else if (val == "med" || val == "medium") {
                perfOverride = ProceduralPerformanceTier::Med;
            } else if (val == "high" || val == "ultra") {
                perfOverride = ProceduralPerformanceTier::High;
            } else {
                perfOverride = ProceduralPerformanceTier::Auto;
            }
        } else if (key == "style" || key == "theme") {
            hasThemeOverride = true;
            if (val == "zen" || val == "zen-temple" || val == "temple") {
                themeOverride = ProceduralThemePreset::ZenTemple;
            } else if (val == "bio" || val == "bio-sanctuary" || val == "bio-garden" || val == "garden") {
                themeOverride = ProceduralThemePreset::BioSanctuary;
            } else if (val == "hangar" || val == "industrial") {
                themeOverride = ProceduralThemePreset::Hangar;
            } else {
                themeOverride = ProceduralThemePreset::Auto;
            }
        } else if (key == "crystalDensity" || key == "planterDensity") {
            const float fraction = parseFloatToken(val, std::numeric_limits<float>::quiet_NaN());
            if (std::isfinite(fraction)) {
                if (key == "crystalDensity") crystalMountDensity = std::clamp(fraction, 0.0f, 1.0f);
                else planterMountDensity = std::clamp(fraction, 0.0f, 1.0f);
            }
        } else if (key == "density") {
            hasDensityOverride = true;
            densityOverride = std::clamp(parseFloatToken(val, 1.0f), 0.0f, 2.0f);
        } else if (key == "intensity") {
            animationIntensityOverride = std::clamp(parseFloatToken(val, 1.0f), 0.0f, 2.0f);
        } else if (key == "breathSeconds") {
            breathingPeriodOverride = std::clamp(parseFloatToken(val, 6.0f), 4.0f, 12.0f);
        } else if (key == "breathPhase") {
            breathingPhaseOverride = std::clamp(parseFloatToken(val, 0.0f), 0.0f, 1.0f);
        } else if (key == "breathInhale") {
            breathingInhaleOverride = std::clamp(parseFloatToken(val, 2.0f / 3.0f), 0.25f, 0.75f);
        } else if (key == "breathHold") {
            breathingHoldOverride = std::clamp(parseFloatToken(val, 0.0f), 0.0f, 0.5f);
        } else if (key == "sanctuaryLag") {
            sanctuaryLagOverride = std::clamp(parseFloatToken(val, 1.0f / 6.0f), 0.0f, 1.0f);
        } else if (key == "ripple") {
            if (val == "1" || val == "on" || val == "true") sanctuaryRippleOverride = true;
            else if (val == "0" || val == "off" || val == "false") sanctuaryRippleOverride = false;
        } else if (key == "chroma") {
            if (val == "1" || val == "on" || val == "true") dynamicChromaOverride = true;
            else if (val == "0" || val == "off" || val == "false") dynamicChromaOverride = false;
        } else if (key == "accentEmission") {
            accentEmissionOverride = std::clamp(parseFloatToken(val, 1.0f), 0.0f, 2.0f);
        } else if (key == "luminaireEmission") {
            luminaireEmissionOverride = std::clamp(parseFloatToken(val, 1.0f), 0.0f, 2.0f);
        } else if (key == "dynamic") {
            hasDynamicOverride = true;
            dynamicOverride = !(val == "0" || val == "false" || val == "off");
        } else if (key == "oculus" || key == "skylight") {
            hasOculusOverride = true;
            oculusOverride = !(val == "0" || val == "false" || val == "off");
        } else if (key == "shimenawa") {
            hasShimenawaOverride = true;
            shimenawaOverride = !(val == "0" || val == "false" || val == "off");
        }
    }

    ProceduralDojoSubSeeds subSeeds = ProceduralDojoSubSeeds::fromMasterSeed(masterSeed);
    if (hullOverride)    subSeeds.hullSeed = *hullOverride;
    if (archOverride)    subSeeds.archSeed = *archOverride;
    if (louverOverride)  subSeeds.louverSeed = *louverOverride;
    if (conduitOverride) subSeeds.conduitSeed = *conduitOverride;
    if (warnOverride)    subSeeds.warningLightSeed = *warnOverride;
    if (portalOverride)  subSeeds.portalSeed = *portalOverride;
    if (deckOverride)    subSeeds.floorDeckSeed = *deckOverride;
    if (lumOverride)     subSeeds.luminaireSeed = *lumOverride;
    if (texOverride)     subSeeds.textureSeed = *texOverride;

    // Tier and density configure a chosen room; neither should silently select
    // a different seed-generated layout when the default room was requested.
    // Explicit themes retain their existing seeded-base behavior and may alter
    // architecture deliberately through applyThemePreset below.
    const bool useSeededBase = hasMasterSeed || hullOverride || archOverride ||
                               louverOverride || conduitOverride || warnOverride ||
                               portalOverride || deckOverride || lumOverride || texOverride ||
                               hasThemeOverride;
    ProceduralDojoConfig cfg = useSeededBase
        ? ProceduralDojoConfig::generate(masterSeed, &subSeeds)
        : ProceduralDojoConfig{};
    if (hasMasterSeed) {
        cfg.seedLabel = seedLabel;
    }
    cfg.decorationSeed = decorationSeedOverride;
    cfg.decorationPlacementSeed = decorationPlacementSeedOverride;
    cfg.decorationLightBudget = decorationLightBudget;
    cfg.decorationPassBudget = decorationPassBudget;
    if (crystalMountDensity) cfg.crystalMountDensity = *crystalMountDensity;
    if (planterMountDensity) cfg.planterMountDensity = *planterMountDensity;
    if (hasThemeOverride)     cfg.applyThemePreset(themeOverride);
    if (hasPerfOverride)      cfg.applyPerformanceTier(perfOverride);
    if (hasDensityOverride)   cfg.featureDensity = densityOverride;
    if (hasDynamicOverride)   cfg.enableDynamicElements = dynamicOverride;
    if (animationIntensityOverride) cfg.animationIntensity = *animationIntensityOverride;
    if (breathingPeriodOverride) cfg.breathingPeriodSeconds = *breathingPeriodOverride;
    if (breathingPhaseOverride) cfg.breathingPhaseOffset = *breathingPhaseOverride;
    if (breathingInhaleOverride) cfg.breathingInhaleFraction = *breathingInhaleOverride;
    if (breathingHoldOverride) cfg.breathingHoldFraction = *breathingHoldOverride;
    if (sanctuaryLagOverride) cfg.sanctuaryLagFraction = *sanctuaryLagOverride;
    if (sanctuaryRippleOverride) cfg.enableSanctuaryRipple = *sanctuaryRippleOverride;
    if (dynamicChromaOverride) cfg.enableDynamicChroma = *dynamicChromaOverride;
    if (accentEmissionOverride) cfg.accentEmissionScale = *accentEmissionOverride;
    if (luminaireEmissionOverride) cfg.luminaireEmissionScale = *luminaireEmissionOverride;
    if (hasBaysOverride)      cfg.bayCount = baysOverride;
    if (hasSymmetryOverride)  cfg.baySymmetryMode = symOverride;
    if (vestibuleDepthOverride) cfg.portalVestibuleDepth = *vestibuleDepthOverride;
    if (hasVestibuleOverride) {
        cfg.portalVestibuleOverride = vestibuleOverride;
        cfg.hasPortalVestibule = vestibuleOverride &&
            cfg.performanceTier != ProceduralPerformanceTier::Low;
    }
    if (hasLightsOverride) {
        cfg.punctualLightsOverride = lightsOverride;
        cfg.synthesizePunctualLights = lightsOverride;
    }
    if (hasModeOverride) {
        cfg.shadingModeOverride = shadingMode;
        cfg.shadingMode = shadingMode;
    }
    if (hasOculusOverride)    cfg.enableCeilingOculus = oculusOverride;
    if (hasShimenawaOverride) cfg.enableToriiShimenawa = shimenawaOverride;
    return cfg;
}

ProceduralDojoRoomBuildResult buildProceduralDojoRoomResult(const ProceduralDojoConfig& config) {
    using namespace mgfx;

    ProceduralDojoRoomBuildResult result;
    result.config = config;
    result.envelope = config.toEnvelope();
    scene::Scene& scene = result.scene;
    scene.preferStaticChunkReplay = true;
    scene.preferCompactRigidVertices = true;
    scene.preferDomainArrayCoalescing = true;
    // Direct C++ callers can bypass URI validation; keep the authored emission
    // finite and bounded at the point where it becomes presentation data.
    const float accentScale = std::isfinite(config.accentEmissionScale)
        ? std::clamp(config.accentEmissionScale, 0.0f, 2.0f) : 1.0f;
    const math::vec3 accentEmission = config.accentEmission * accentScale;
    const float luminaireScale = std::isfinite(config.luminaireEmissionScale)
        ? std::clamp(config.luminaireEmissionScale, 0.0f, 2.0f) : 1.0f;
    const math::vec3 luminaireEmission = config.luminaireEmission * luminaireScale;

    // ── 1. Create Room01 Semantic Material Table ────────────────────────────
    // Material 0: Structural metal (`Mat.002` equivalent: hull, ribs, conduits, roof)
    scene.materials.emplace_back();
    scene.materials.back().name = "Mat.002";
    scene.materials.back().baseColorFactor = config.structuralColor;
    scene.materials.back().metallicFactor = config.structuralMetallic;
    scene.materials.back().roughnessFactor = config.structuralRoughness;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxStruct = 0;

    // Material 1: Recessed wall panels (`procedural-wall-fallback` matches `procedural-room.style.json`)
    scene.materials.emplace_back();
    scene.materials.back().name = "procedural-wall-fallback";
    scene.materials.back().baseColorFactor = config.panelColor;
    scene.materials.back().metallicFactor = config.panelMetallic;
    scene.materials.back().roughnessFactor = config.panelRoughness;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxPanel = 1;

    // Material 2: Lower warm wood louver grille (`structural.trim.wood`)
    scene.materials.emplace_back();
    scene.materials.back().name = "procedural-louver-warm";
    scene.materials.back().baseColorFactor = config.warmTrimColor;
    scene.materials.back().metallicFactor = config.warmTrimMetallic;
    scene.materials.back().roughnessFactor = config.warmTrimRoughness;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxLouverWarm = 2;

    // Material 3: Upper cool louver grille (`Mat.006`)
    scene.materials.emplace_back();
    scene.materials.back().name = "Mat.006";
    scene.materials.back().baseColorFactor = config.panelColor;
    scene.materials.back().metallicFactor = config.panelMetallic;
    scene.materials.back().roughnessFactor = config.panelRoughness;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxLouverCool = 3;

    // Material 4: Endwall portal & blast door leaves (`Door.001`)
    scene.materials.emplace_back();
    scene.materials.back().name = "Door.001";
    scene.materials.back().baseColorFactor = config.portalColor;
    scene.materials.back().metallicFactor = config.portalMetallic;
    scene.materials.back().roughnessFactor = config.portalRoughness;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxPortal = 4;

    // Material 5: Floor deck & corner tactical pads (`Mat.004`)
    scene.materials.emplace_back();
    scene.materials.back().name = "Mat.004";
    scene.materials.back().baseColorFactor = config.floorDeckColor;
    scene.materials.back().metallicFactor = config.floorMetallic;
    scene.materials.back().roughnessFactor = config.floorRoughness;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxFloor = 5;

    // Material 6: Overhead luminaire cassettes (`Mat.007`)
    scene.materials.emplace_back();
    scene.materials.back().name = "Mat.007";
    scene.materials.back().baseColorFactor = config.luminaireColor;
    scene.materials.back().metallicFactor = 0.05f;
    scene.materials.back().roughnessFactor = 0.20f;
    scene.materials.back().emissiveFactor = luminaireEmission;
    scene.materials.back().emissiveStrength = 1.0f;
    scene.materials.back().unlit = true;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxLuminaire = 6;

    // Material 7: Lower warning light bars (`Red Lights.001`)
    scene.materials.emplace_back();
    scene.materials.back().name = "Red Lights.001";
    scene.materials.back().baseColorFactor = config.accentColor;
    scene.materials.back().metallicFactor = 0.25f;
    scene.materials.back().roughnessFactor = 0.40f;
    scene.materials.back().emissiveFactor = accentEmission;
    scene.materials.back().emissiveStrength = 1.0f;
    scene.materials.back().unlit = true;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxAccent = 7;

    // Material 8: Distant exterior space backdrop (`outer space wallpapers.001`)
    scene.materials.emplace_back();
    scene.materials.back().name = "outer space wallpapers.001";
    scene.materials.back().baseColorFactor = math::vec4(0.85f, 0.90f, 1.00f, 1.0f);
    scene.materials.back().metallicFactor = 0.0f;
    scene.materials.back().roughnessFactor = 1.0f;
    scene.materials.back().emissiveFactor = math::vec3(1.15f, 1.20f, 1.30f);
    scene.materials.back().emissiveStrength = 1.0f;
    scene.materials.back().unlit = true;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxSpace = 8;

    // Material 9: Kare-sansui raked Zen gravel/sand basin (`procedural-zen-raked-sand`)
    scene.materials.emplace_back();
    scene.materials.back().name = "procedural-zen-raked-sand";
    scene.materials.back().baseColorFactor = math::vec4(0.20f, 0.22f, 0.26f, 1.0f);
    scene.materials.back().metallicFactor = 0.06f;
    scene.materials.back().roughnessFactor = 0.84f;
    scene.materials.back().sourceFormat = "PROCEDURAL";
    const scene::MaterialIndex matIdxZenSand = 9;

    // ── 2. Spatial Dimensions ───────────────────────────────────────────────
    const float halfX    = config.halfWidth;
    const float floorY   = config.floorY;
    const float ceilingY = config.ceilingY();
    const float minZ     = config.minZ();
    const float maxZ     = config.maxZ();
    const float chamfer  = config.shoulderChamfer;
    const float bayLen   = config.bayLength;
    const std::uint32_t bayCount = std::max(1u, config.bayCount);

    auto addMeshAndObject = [&](scene::MeshData&& meshData,
                                scene::MaterialIndex matIndex,
                                std::string_view objName,
                                std::string_view surfaceTag,
                                std::string_view partTag) -> std::size_t {
        if (meshData.vertices.empty() || meshData.indices.empty()) return 0;
        meshData.sourceHasNormals  = true;
        meshData.sourceHasUv0      = true;
        meshData.sourceHasTangents = true;
        meshData.sourceHasColors   = true;
        ProceduralMeshBuilder::finalizeMeshChunks(meshData);

        const std::size_t tris = meshData.indices.size() / 3u;
        result.stats.totalVertices   += meshData.vertices.size();
        result.stats.totalTriangles  += tris;
        result.stats.totalMeshChunks += meshData.chunks.size();

        // Shadow-caster discipline: self-luminous unlit materials (luminaires,
        // warning lights, exterior/oculus space backdrop) and flat bottom floor
        // receivers (FloorDeck, Kare-sansui Zen gravel basins) cannot cast
        // interior shadows and are excluded from ShadowPass vertex submission.
        const bool isUnlitMat =
            (matIndex >= 0 && static_cast<std::size_t>(matIndex) < scene.materials.size() &&
             scene.materials[static_cast<std::size_t>(matIndex)].unlit);
        const bool isFloorReceiver =
            (matIndex == matIdxFloor || matIndex == matIdxZenSand);
        const bool shouldCastShadows =
            (config.shadingMode == ProceduralShadingMode::LitPbr) &&
            !isUnlitMat && !isFloorReceiver;
        if (shouldCastShadows) {
            result.stats.shadowCasterTriangles += tris;
        }

        const std::string partKey = "mdojo:part:" + std::string(partTag);

        // Consolidate same-material static room sub-parts into one unified
        // multi-chunk MeshData + SceneObject per material index. This eliminates
        // redundant GPU VBO/IBO allocations and lets MeshPass bind one VBO/IBO
        // per material while coalescing adjacent visible chunks into single
        // indexed draw runs via canShareDirectIndexRun.
        for (auto& existingObj : scene.objects) {
            if (existingObj.material == matIndex &&
                existingObj.mesh >= 0 &&
                static_cast<std::size_t>(existingObj.mesh) < scene.meshes.size()) {
                ProceduralMeshBuilder::appendMeshData(
                    scene.meshes[static_cast<std::size_t>(existingObj.mesh)],
                    meshData);
                existingObj.metadata.emplace(partKey, "true");
                existingObj.castShadows = existingObj.castShadows || shouldCastShadows;
                return tris;
            }
        }

        const scene::MeshIndex meshIdx = static_cast<scene::MeshIndex>(scene.meshes.size());
        scene.meshes.push_back(std::move(meshData));

        scene::SceneObject obj{};
        obj.name = std::string(objName);
        obj.mesh = meshIdx;
        obj.material = matIndex;
        obj.transform = math::mat4(1.0f);
        obj.castShadows = shouldCastShadows;
        obj.metadata.emplace("mdojo:surface", std::string(surfaceTag));
        obj.metadata.emplace("mdojo:part", std::string(partTag));
        obj.metadata.emplace(partKey, "true");
        scene.objects.push_back(std::move(obj));
        return tris;
    };

    // ── Sub-Part 1: HullBaySubPart (Recessed Wall Panels, Plinth, Roof & Backdrop) ──
    const ProceduralLightField lightField = ProceduralLightField::fromConfig(config);
    if (config.isSubPartEnabled(ProceduralRoomSubPart::HullBay)) {
        scene::MeshData meshPanels{};
        meshPanels.name = "procedural-wall-panels";
        GeometryBuilder bPanels(meshPanels, config.panelColor, lightField);

        scene::MeshData meshHull{};
        meshHull.name = "procedural-hull-enclosure";
        GeometryBuilder bHull(meshHull, config.structuralColor, lightField);

        scene::MeshData meshZenSand{};
        meshZenSand.name = "procedural-zen-raked-basins";
        GeometryBuilder bZenSand(meshZenSand, math::vec4(0.86f, 0.90f, 0.94f, 1.0f), lightField);

        scene::MeshData meshZenWarm{};
        meshZenWarm.name = "procedural-zen-bridges-and-oculus-trim";

        scene::MeshData meshOculusSpace{};
        meshOculusSpace.name = "procedural-ceiling-oculus-backdrop";

        const float halfRibW = 0.5f * config.ribWidth;
        const float margin   = config.panelMargin;
        const float recess   = config.panelRecess;
        const float panelY0  = floorY + 0.68f;
        const float panelY1  = ceilingY - chamfer - 0.16f;

        for (std::uint32_t i = 0; i < bayCount; ++i) {
            ProceduralDojoRng bayRng(ProceduralDojoRng::mix64(config.subSeeds.hullSeed ^ i));
            const float dadoRatio = bayRng.nextFloat(0.42f, 0.58f);

            const float zBay0 = minZ + static_cast<float>(i) * bayLen + halfRibW + margin;
            const float zBay1 = minZ + static_cast<float>(i + 1) * bayLen - halfRibW - margin;
            if (zBay1 <= zBay0) continue;

            for (const float side : {-1.0f, 1.0f}) {
                bPanels.beginChunk();
                bHull.beginChunk();
                bZenSand.beginChunk();
                const int sideSign = (side < 0.0f) ? -1 : 1;
                const BayArchetypeKind bayArchetype = config.resolveBayArchetype(i, sideSign);

                // Periodic bay lattice with per-cell stochastic modulation
                ProceduralDojoRng cellRng(ProceduralDojoRng::spatialHash2D(
                    static_cast<int>(i), side < 0.0f ? 0 : 1, config.subSeeds.hullSeed));
                const float recessMult = (bayArchetype == BayArchetypeKind::SpecimenAlcoveBay)
                    ? cellRng.nextFloat(2.15f, 2.75f)
                    : (bayArchetype == BayArchetypeKind::ZenGardenBasinBay
                        ? cellRng.nextFloat(1.45f, 1.85f)
                        : cellRng.nextFloat(0.85f, 1.18f));
                const float cellRecess = recess * recessMult;
                const math::vec3 panelTint = cellRng.jitterColor(math::vec3(config.panelColor), 0.028f);
                bPanels.setColor(math::vec4(panelTint, config.panelColor.a));

                const float xOuter  = side * halfX;
                const float xRecess = side * (halfX + cellRecess);
                const math::vec3 inwardNormal(-side, 0.0f, 0.0f);
                const float cellY0 = (bayArchetype == BayArchetypeKind::SpecimenAlcoveBay)
                    ? (floorY + 0.34f)
                    : (bayArchetype == BayArchetypeKind::ZenGardenBasinBay
                        ? (floorY + 0.46f)
                        : panelY0);

                // Lower structural wall plinth (floorY -> cellY0)
                bHull.addQuad(
                    {xOuter, floorY, zBay0}, {xOuter, floorY, zBay1},
                    {xOuter, cellY0, zBay1}, {xOuter, cellY0, zBay0},
                    inwardNormal, 1.0f, 1.0f);

                // Upper frieze strip (panelY1 -> ceilingY - chamfer)
                bHull.addQuad(
                    {xOuter, panelY1, zBay0}, {xOuter, panelY1, zBay1},
                    {xOuter, ceilingY - chamfer, zBay1}, {xOuter, ceilingY - chamfer, zBay0},
                    inwardNormal, 1.0f, 1.0f);

                if (bayArchetype == BayArchetypeKind::SpecimenAlcoveBay) {
                    // Deep specimen alcove bay with recessed backplate and octagonal display plinth
                    bPanels.addQuad(
                        {xRecess, cellY0, zBay0}, {xRecess, cellY0, zBay1},
                        {xRecess, panelY1, zBay1}, {xRecess, panelY1, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    const float zMid = 0.5f * (zBay0 + zBay1);
                    const float plinthHalfZ = std::min(0.65f, 0.28f * (zBay1 - zBay0));
                    bHull.addChamferedPadY(
                        side * (halfX - 0.18f), zMid,
                        0.26f, plinthHalfZ,
                        floorY, cellY0 + 0.04f,
                        0.08f, 0.015f, 0.5f);
                } else if (bayArchetype == BayArchetypeKind::ZenGardenBasinBay) {
                    // Sci-Fi Zen Dojo bay: shoji-proportioned three-tier wall panel + peripheral
                    // Kare-sansui raked gravel floor basin with chamfered curb.
                    const float yTransom0 = cellY0 + 0.33f * (panelY1 - cellY0);
                    const float yTransom1 = cellY0 + 0.67f * (panelY1 - cellY0);
                    constexpr float barH = 0.032f;
                    bPanels.addQuad(
                        {xRecess, cellY0, zBay0}, {xRecess, cellY0, zBay1},
                        {xRecess, yTransom0 - barH, zBay1}, {xRecess, yTransom0 - barH, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    bPanels.addQuad(
                        {xRecess, yTransom0 + barH, zBay0}, {xRecess, yTransom0 + barH, zBay1},
                        {xRecess, yTransom1 - barH, zBay1}, {xRecess, yTransom1 - barH, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    bPanels.addQuad(
                        {xRecess, yTransom1 + barH, zBay0}, {xRecess, yTransom1 + barH, zBay1},
                        {xRecess, panelY1, zBay1}, {xRecess, panelY1, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    bHull.addQuad(
                        {xOuter, yTransom0 - barH, zBay0}, {xOuter, yTransom0 - barH, zBay1},
                        {xOuter, yTransom0 + barH, zBay1}, {xOuter, yTransom0 + barH, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    bHull.addQuad(
                        {xOuter, yTransom1 - barH, zBay0}, {xOuter, yTransom1 - barH, zBay1},
                        {xOuter, yTransom1 + barH, zBay1}, {xOuter, yTransom1 + barH, zBay0},
                        inwardNormal, 1.0f, 1.0f);

                    // Peripheral Kare-sansui Zen gravel basin on the bay floor
                    const float zMid = 0.5f * (zBay0 + zBay1);
                    const float basinHalfX = std::min(0.68f, 0.52f * config.cornerPadSpan);
                    const float basinHalfZ = std::min(1.15f, 0.38f * (zBay1 - zBay0));
                    const float basinCenterX = side * std::max(3.25f, halfX - 0.55f - basinHalfX);
                    // Outer chamfered basin curb
                    bHull.setColor(config.warmTrimColor);
                    bHull.addChamferedPadY(
                        basinCenterX, zMid,
                        basinHalfX, basinHalfZ,
                        floorY, floorY + 0.036f,
                        0.16f * basinHalfX, 0.014f, 0.5f);
                    bHull.setColor(config.structuralColor);
                    // Inner raked gravel surface (`procedural-zen-raked-sand`)
                    bZenSand.addChamferedPadY(
                        basinCenterX, zMid,
                        basinHalfX * 0.86f, basinHalfZ * 0.88f,
                        floorY + 0.036f, floorY + 0.044f,
                        0.14f * basinHalfX, 0.006f, 0.85f);

                    if (config.enableZenSteppingStones) {
                        const std::uint32_t warmIdx0 = static_cast<std::uint32_t>(meshZenWarm.indices.size());
                        if (((i + (sideSign > 0 ? 1u : 0u)) % 2u) == 0u) {
                            // Cambered Soribashi cyber-timber footbridge spanning across the Zen gravel basin
                            ProceduralMeshBuilder::appendCamberedZenBridgeX(
                                meshHull, meshZenWarm,
                                basinCenterX - basinHalfX * 0.92f,
                                basinCenterX + basinHalfX * 0.92f,
                                zMid,
                                std::min(0.58f, 0.55f * basinHalfZ),
                                floorY + 0.042f,
                                0.068f,
                                7u,
                                config.structuralColor,
                                config.warmTrimColor,
                                lightField,
                                0.5f);
                            ProceduralMeshBuilder::appendIndexedRangeChunk(meshZenWarm, warmIdx0, static_cast<std::uint32_t>(meshZenWarm.indices.size()));
                            ++result.stats.emittedZenBridges;
                        } else {
                            // 4-stone Tobi-ishi (chamfered basalt stepping stones) along a sinusoidal arc
                            const std::array<float, 4> zFracs = {-0.58f, -0.19f, 0.19f, 0.58f};
                            const std::array<float, 4> xFracs = {-0.24f,  0.18f, -0.16f, 0.22f};
                            bHull.setColor(math::vec4(0.24f, 0.27f, 0.31f, 1.0f));
                            for (std::size_t sIdx = 0; sIdx < 4u; ++sIdx) {
                                const float sx = basinCenterX + side * xFracs[sIdx] * basinHalfX;
                                const float sz = zMid + zFracs[sIdx] * basinHalfZ;
                                bHull.addChamferedPadY(
                                    sx, sz,
                                    0.15f, 0.13f,
                                    floorY + 0.042f, floorY + 0.068f,
                                    0.048f, 0.010f, 0.5f);
                            }
                            bHull.setColor(config.structuralColor);
                            result.stats.emittedTobiIshiStones += 4u;
                        }
                    }
                } else if (bayArchetype == BayArchetypeKind::UtilityBulkheadBay || !config.splitWallPanels) {
                    bPanels.addQuad(
                        {xRecess, cellY0, zBay0}, {xRecess, cellY0, zBay1},
                        {xRecess, panelY1, zBay1}, {xRecess, panelY1, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    if (bayArchetype == BayArchetypeKind::UtilityBulkheadBay) {
                        // Armored inspection hatch frame in center of utility bay
                        const float zMid = 0.5f * (zBay0 + zBay1);
                        const float yMid = 0.5f * (cellY0 + panelY1);
                        const float hZ = std::min(0.48f, 0.22f * (zBay1 - zBay0));
                        const float hY = 0.38f;
                        const float xHatchMin = std::min(xOuter, xRecess);
                        const float xHatchMax = std::max(xOuter, xRecess);
                        bHull.addBox({xHatchMin, yMid - hY, zMid - hZ},
                                     {xHatchMax, yMid + hY, zMid + hZ}, 0.5f);
                    }
                } else {
                    const float yMid = cellY0 + dadoRatio * (panelY1 - cellY0);
                    constexpr float seamH = 0.05f;
                    bPanels.addQuad(
                        {xRecess, cellY0, zBay0}, {xRecess, cellY0, zBay1},
                        {xRecess, yMid - seamH, zBay1}, {xRecess, yMid - seamH, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    bPanels.addQuad(
                        {xRecess, yMid + seamH, zBay0}, {xRecess, yMid + seamH, zBay1},
                        {xRecess, panelY1, zBay1}, {xRecess, panelY1, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                    // Horizontal divider bar between lower and upper bay panels
                    bHull.addQuad(
                        {xOuter, yMid - seamH, zBay0}, {xOuter, yMid - seamH, zBay1},
                        {xOuter, yMid + seamH, zBay1}, {xOuter, yMid + seamH, zBay0},
                        inwardNormal, 1.0f, 1.0f);
                }

                // Bevel borders connecting outer wall to recessed panel belong to
                // the structural hull frame so `meshPanels` contains purely vertical
                // wall plates (`normal = (-side, 0, 0)`) for clean box UV mapping.
                bHull.addQuad(
                    {xOuter, cellY0, zBay0}, {xOuter, cellY0, zBay1},
                    {xRecess, cellY0, zBay1}, {xRecess, cellY0, zBay0},
                    safeNormalize(math::vec3(-side * 0.5f, 1.0f, 0.0f)));
                bHull.addQuad(
                    {xRecess, panelY1, zBay0}, {xRecess, panelY1, zBay1},
                    {xOuter, panelY1, zBay1}, {xOuter, panelY1, zBay0},
                    safeNormalize(math::vec3(-side * 0.5f, -1.0f, 0.0f)));
                bHull.addQuad(
                    {xOuter, cellY0, zBay0}, {xRecess, cellY0, zBay0},
                    {xRecess, panelY1, zBay0}, {xOuter, panelY1, zBay0},
                    safeNormalize(math::vec3(-side * 0.5f, 0.0f, 1.0f)));
                bHull.addQuad(
                    {xRecess, cellY0, zBay1}, {xOuter, cellY0, zBay1},
                    {xOuter, panelY1, zBay1}, {xRecess, panelY1, zBay1},
                    safeNormalize(math::vec3(-side * 0.5f, 0.0f, -1.0f)));
                bPanels.endChunk();
                bHull.endChunk();
                bZenSand.endChunk();
            }
        }

        // Ceiling underside, sloped shoulder haunches & optional orbital observation oculus wells
        bHull.beginChunk();
        const float ceilInnerHalfX = halfX - chamfer;
        if (config.enableCeilingOculus && ceilInnerHalfX > 1.2f) {
            const float oculusHalfX = std::min(2.15f, 0.52f * ceilInnerHalfX);
            const math::vec4 oculusBackdropCol =
                (config.generateProceduralTextures && config.shadingMode == ProceduralShadingMode::LitPbr)
                    ? math::vec4(1.0f, 1.0f, 1.0f, 1.0f)
                    : math::vec4(0.03f, 0.05f, 0.09f, 1.0f);

            for (std::uint32_t i = 0; i < bayCount; ++i) {
                const float z0 = minZ + static_cast<float>(i) * bayLen;
                const float z1 = minZ + static_cast<float>(i + 1u) * bayLen;
                const float zMid = 0.5f * (z0 + z1);
                const bool isCentralBay = (bayCount <= 2u) ||
                    (i > 0u && i + 1u < bayCount &&
                     (i == bayCount / 2u || i + 1u == bayCount / 2u));

                if (isCentralBay) {
                    const float oculusHalfZ = std::min(1.25f, 0.36f * bayLen);
                    // Port & starboard ceiling deck strips flanking the oculus opening
                    bHull.addQuad(
                        {-ceilInnerHalfX, ceilingY, z0},
                        {-oculusHalfX,    ceilingY, z0},
                        {-oculusHalfX,    ceilingY, z1},
                        {-ceilInnerHalfX, ceilingY, z1},
                        math::vec3(0.0f, -1.0f, 0.0f), 1.0f, 1.0f);
                    bHull.addQuad(
                        { oculusHalfX,    ceilingY, z0},
                        { ceilInnerHalfX, ceilingY, z0},
                        { ceilInnerHalfX, ceilingY, z1},
                        { oculusHalfX,    ceilingY, z1},
                        math::vec3(0.0f, -1.0f, 0.0f), 1.0f, 1.0f);
                    // Fore & aft ceiling deck strips framing the oculus opening
                    bHull.addQuad(
                        {-oculusHalfX, ceilingY, z0},
                        { oculusHalfX, ceilingY, z0},
                        { oculusHalfX, ceilingY, zMid - oculusHalfZ},
                        {-oculusHalfX, ceilingY, zMid - oculusHalfZ},
                        math::vec3(0.0f, -1.0f, 0.0f), 1.0f, 1.0f);
                    bHull.addQuad(
                        {-oculusHalfX, ceilingY, zMid + oculusHalfZ},
                        { oculusHalfX, ceilingY, zMid + oculusHalfZ},
                        { oculusHalfX, ceilingY, z1},
                        {-oculusHalfX, ceilingY, z1},
                        math::vec3(0.0f, -1.0f, 0.0f), 1.0f, 1.0f);

                    const std::uint32_t warmIdx0  = static_cast<std::uint32_t>(meshZenWarm.indices.size());
                    const std::uint32_t spaceIdx0 = static_cast<std::uint32_t>(meshOculusSpace.indices.size());
                    ProceduralMeshBuilder::appendOrbitalOculusWellY(
                        meshHull, meshZenWarm, meshOculusSpace,
                        0.0f, zMid,
                        oculusHalfX, oculusHalfZ,
                        ceilingY, config.ceilingOculusHeight,
                        0.28f * std::min(oculusHalfX, oculusHalfZ),
                        config.structuralColor, config.warmTrimColor, oculusBackdropCol,
                        lightField, 0.5f);
                    ProceduralMeshBuilder::appendIndexedRangeChunk(meshZenWarm, warmIdx0, static_cast<std::uint32_t>(meshZenWarm.indices.size()));
                    ProceduralMeshBuilder::appendIndexedRangeChunk(meshOculusSpace, spaceIdx0, static_cast<std::uint32_t>(meshOculusSpace.indices.size()));
                    ++result.stats.emittedCeilingOculi;
                } else {
                    bHull.addQuad(
                        {-ceilInnerHalfX, ceilingY, z0},
                        { ceilInnerHalfX, ceilingY, z0},
                        { ceilInnerHalfX, ceilingY, z1},
                        {-ceilInnerHalfX, ceilingY, z1},
                        math::vec3(0.0f, -1.0f, 0.0f), 1.0f, 1.0f);
                }
            }
        } else {
            bHull.addQuad(
                {-ceilInnerHalfX, ceilingY, minZ},
                { ceilInnerHalfX, ceilingY, minZ},
                { ceilInnerHalfX, ceilingY, maxZ},
                {-ceilInnerHalfX, ceilingY, maxZ},
                math::vec3(0.0f, -1.0f, 0.0f), 1.0f, 1.0f);
        }
        bHull.addQuad(
            {-halfX, ceilingY - chamfer, minZ},
            {-halfX + chamfer, ceilingY, minZ},
            {-halfX + chamfer, ceilingY, maxZ},
            {-halfX, ceilingY - chamfer, maxZ},
            safeNormalize(math::vec3(1.0f, -1.0f, 0.0f)), 1.0f, 1.0f);
        bHull.addQuad(
            {halfX - chamfer, ceilingY, minZ},
            {halfX, ceilingY - chamfer, minZ},
            {halfX, ceilingY - chamfer, maxZ},
            {halfX - chamfer, ceilingY, maxZ},
            safeNormalize(math::vec3(-1.0f, -1.0f, 0.0f)), 1.0f, 1.0f);
        bHull.endChunk();

        result.stats.hullBayTriangles += addMeshAndObject(
            std::move(meshPanels), matIdxPanel, "procedural-room/wall-panels", "wall.panel", "hull-panel");
        result.stats.hullBayTriangles += addMeshAndObject(
            std::move(meshHull), matIdxStruct, "procedural-room/hull-enclosure", "wall.structure", "hull-bay");
        result.stats.hullBayTriangles += addMeshAndObject(
            std::move(meshZenSand), matIdxZenSand, "procedural-room/zen-raked-basins", "zen.sand.raked", "zen-basin");
        result.stats.hullBayTriangles += addMeshAndObject(
            std::move(meshZenWarm), matIdxLouverWarm, "procedural-room/zen-wood-trim", "structural.trim.wood", "zen-wood-trim");
        result.stats.hullBayTriangles += addMeshAndObject(
            std::move(meshOculusSpace), matIdxSpace, "procedural-room/ceiling-oculus-space", "backdrop.space", "space-backdrop");
    }

    // ── Sub-Part 2: PortalArchStationSubPart (Transverse Arches, Twin Flanges & Cyber-Shimenawa) ──
    if (config.isSubPartEnabled(ProceduralRoomSubPart::PortalArchStation)) {
        scene::MeshData meshRibs{};
        meshRibs.name = "procedural-portal-arches";
        GeometryBuilder bRibs(meshRibs, config.structuralColor, lightField);

        scene::MeshData meshShimenawaRope{};
        meshShimenawaRope.name = "procedural-torii-shimenawa-rope";
        scene::MeshData meshShimenawaShide{};
        meshShimenawaShide.name = "procedural-torii-shimenawa-shide";

        const float halfRibW = 0.5f * config.ribWidth;
        const float ribD     = config.ribDepth;
        const float twinGap  = config.twinFlangeGap;

        const std::array<math::vec2, 6> archPts = {
            math::vec2(-halfX, floorY),
            math::vec2(-halfX, ceilingY - chamfer),
            math::vec2(-halfX + chamfer, ceilingY),
            math::vec2(halfX - chamfer, ceilingY),
            math::vec2(halfX, ceilingY - chamfer),
            math::vec2(halfX, floorY)
        };

        auto emitArchRing = [&](float z0, float z1, float depth) {
            bRibs.addBeam(archPts[0], archPts[1], z0, z1, depth, math::vec2(1.0f, 0.0f));
            bRibs.addBeam(archPts[1], archPts[2], z0, z1, depth, math::vec2(1.0f, -1.0f));
            bRibs.addBeam(archPts[2], archPts[3], z0, z1, depth, math::vec2(0.0f, -1.0f));
            bRibs.addBeam(archPts[3], archPts[4], z0, z1, depth, math::vec2(-1.0f, -1.0f));
            bRibs.addBeam(archPts[4], archPts[5], z0, z1, depth, math::vec2(-1.0f, 0.0f));
        };

        for (std::uint32_t i = 0; i <= bayCount; ++i) {
            bRibs.beginChunk();
            const float zCenter = minZ + static_cast<float>(i) * bayLen;
            if ((config.archProfile == ArchProfileKind::TwinFlange ||
                 config.archProfile == ArchProfileKind::CyberTorii) && i > 0 && i < bayCount) {
                // Signature Room01 twin-flange station with central louver pocket
                const float zA0 = zCenter - 0.5f * twinGap - config.ribWidth;
                const float zA1 = zCenter - 0.5f * twinGap;
                const float zB0 = zCenter + 0.5f * twinGap;
                const float zB1 = zCenter + 0.5f * twinGap + config.ribWidth;
                emitArchRing(zA0, zA1, ribD);
                emitArchRing(zB0, zB1, ribD);

                if (config.archProfile == ArchProfileKind::CyberTorii) {
                    // Cyber-Torii double-lintel cantilevered shrine cross-ties (Kasagi + Nuki)
                    const float nukiY = ceilingY - chamfer - 0.14f;
                    const float nukiOutX = halfX - 0.12f * ribD;
                    const float nukiInX  = halfX - 1.55f * ribD;
                    bRibs.setColor(config.warmTrimColor);
                    bRibs.addBeam(math::vec2(-nukiOutX, nukiY), math::vec2(-nukiInX, nukiY + 0.24f),
                                  zCenter - 0.45f * twinGap, zCenter + 0.45f * twinGap,
                                  0.11f, math::vec2(0.0f, -1.0f));
                    bRibs.addBeam(math::vec2(nukiInX, nukiY + 0.24f), math::vec2(nukiOutX, nukiY),
                                  zCenter - 0.45f * twinGap, zCenter + 0.45f * twinGap,
                                  0.11f, math::vec2(0.0f, -1.0f));
                    bRibs.setColor(config.structuralColor);

                    // Crown primary entrance/sanctuary CyberTorii portals with a tapered braided
                    // Shimenawa sacred cyber-rope and glowing 4-fold zigzag Shide streamers
                    const bool isPrimaryToriiStation = (i == 1u || i == bayCount - 1u);
                    if (config.enableToriiShimenawa && config.shimenawaShideCount > 0u &&
                        isPrimaryToriiStation) {
                        const auto ropeStartIdx  = static_cast<std::uint32_t>(meshShimenawaRope.indices.size());
                        const auto shideStartIdx = static_cast<std::uint32_t>(meshShimenawaShide.indices.size());
                        const float spanHalfX    = std::max(1.20f, nukiInX + 0.06f);
                        const float anchorY      = nukiY + 0.20f;
                        ProceduralMeshBuilder::appendCyberShimenawaSpanX(
                            meshShimenawaRope,
                            meshShimenawaShide,
                            spanHalfX,
                            anchorY,
                            zCenter,
                            0.22f,
                            0.055f,
                            config.shimenawaShideCount,
                            config.warmTrimColor,
                            config.luminaireColor,
                            lightField,
                            0.75f);
                        ProceduralMeshBuilder::appendIndexedRangeChunk(
                            meshShimenawaRope, ropeStartIdx,
                            static_cast<std::uint32_t>(meshShimenawaRope.indices.size()));
                        ProceduralMeshBuilder::appendIndexedRangeChunk(
                            meshShimenawaShide, shideStartIdx,
                            static_cast<std::uint32_t>(meshShimenawaShide.indices.size()));
                        ++result.stats.emittedShimenawaSpans;
                    }
                }
            } else if (config.archProfile == ArchProfileKind::SteppedTruss) {
                emitArchRing(zCenter - halfRibW, zCenter + halfRibW, ribD);
                // Stepped inner gusset collar at upper haunches
                const float gW = 0.65f * halfRibW;
                bRibs.addBeam(archPts[1], archPts[2], zCenter - gW, zCenter + gW, ribD * 1.45f, math::vec2(1.0f, -1.0f));
                bRibs.addBeam(archPts[3], archPts[4], zCenter - gW, zCenter + gW, ribD * 1.45f, math::vec2(-1.0f, -1.0f));
            } else {
                emitArchRing(zCenter - halfRibW, zCenter + halfRibW, ribD);
            }
            bRibs.endChunk();
        }

        result.stats.portalArchTriangles += addMeshAndObject(
            std::move(meshRibs), matIdxStruct, "procedural-room/portal-arches", "metal.structural", "portal-arch");
        result.stats.portalArchTriangles += addMeshAndObject(
            std::move(meshShimenawaRope), matIdxLouverWarm, "procedural-room/torii-shimenawa-rope", "structural.trim.wood", "torii-shimenawa");
        result.stats.portalArchTriangles += addMeshAndObject(
            std::move(meshShimenawaShide), matIdxLuminaire, "procedural-room/torii-shimenawa-shide", "luminaire.panel", "torii-shide");
    }

    // ── Sub-Part 3: LouverGrilleSubPart (`Mat.006` Warm Lower & Cool Upper Slats) ──
    if (config.isSubPartEnabled(ProceduralRoomSubPart::LouverGrille)) {
        scene::MeshData meshWarmLouvers{};
        meshWarmLouvers.name = "procedural-louvers-warm";
        GeometryBuilder bWarm(meshWarmLouvers, config.warmTrimColor, lightField);

        scene::MeshData meshCoolLouvers{};
        meshCoolLouvers.name = "procedural-louvers-cool";
        GeometryBuilder bCool(meshCoolLouvers, config.panelColor, lightField);

        const std::uint32_t slatCount = std::clamp(config.louverSlatCount, 6u, 32u);
        const float yStart = floorY + 0.55f;
        const float yEnd   = ceilingY - chamfer - 0.20f;
        const float ySpan  = std::max(0.5f, yEnd - yStart);
        const float zSpan  = std::max(0.24f, config.twinFlangeGap);

        for (std::uint32_t i = 1; i < bayCount; ++i) {
            bWarm.beginChunk();
            bCool.beginChunk();
            const float zCenter = minZ + static_cast<float>(i) * bayLen;
            const float z0 = zCenter - 0.46f * zSpan;
            const float z1 = zCenter + 0.46f * zSpan;
            const float stationPhase = static_cast<float>(i) * 1.15f;

            for (std::uint32_t s = 0; s < slatCount; ++s) {
                if (config.louverPattern == LouverPatternKind::ClusteredTriad && (s % 4u == 3u)) {
                    continue; // Periodic gap between 3-slat ventilation clusters
                }
                ProceduralDojoRng slatRng(ProceduralDojoRng::spatialHash2D(
                    static_cast<int>(i), static_cast<int>(s), config.subSeeds.louverSeed));
                const float frac = (static_cast<float>(s) + 0.5f) / static_cast<float>(slatCount);
                const float yCenter = yStart + frac * ySpan;
                const float slatHalfH = (config.louverPattern == LouverPatternKind::AlternatingWide && (s % 2u == 0u))
                    ? 0.032f : 0.020f;
                // Quasi-periodic depth wave + micro-jitter per slat
                const float depthWave = 0.014f * std::sin(frac * 12.56637f + stationPhase)
                                      + slatRng.nextFloat(-0.005f, 0.005f);

                const bool isWarm = (frac <= config.louverWarmBandRatio);
                GeometryBuilder& targetBuilder = isWarm ? bWarm : bCool;
                const math::vec3 baseCol = isWarm
                    ? math::vec3(config.warmTrimColor)
                    : math::vec3(config.panelColor);
                targetBuilder.setColor(math::vec4(slatRng.jitterColor(baseCol, 0.025f), 1.0f));

                for (const float side : {-1.0f, 1.0f}) {
                    const float xInner = side * (halfX - 0.78f * config.ribDepth + depthWave);
                    const float xOuter = side * (halfX - 0.18f * config.ribDepth);
                    const float xMin = std::min(xInner, xOuter);
                    const float xMax = std::max(xInner, xOuter);
                    targetBuilder.addBox({xMin, yCenter - slatHalfH, z0}, {xMax, yCenter + slatHalfH, z1}, 0.5f);
                }
            }

            if (config.louverPattern == LouverPatternKind::KumikoShojiGrid) {
                // Vertical Kumiko shoji lattice muntins dividing the louver pocket
                bWarm.setColor(config.warmTrimColor);
                for (const float zFrac : {0.28f, 0.72f}) {
                    const float zMuntin = z0 + zFrac * (z1 - z0);
                    for (const float side : {-1.0f, 1.0f}) {
                        const float xInner = side * (halfX - 0.80f * config.ribDepth);
                        const float xOuter = side * (halfX - 0.62f * config.ribDepth);
                        const float xMin = std::min(xInner, xOuter);
                        const float xMax = std::max(xInner, xOuter);
                        bWarm.addBox({xMin, yStart, zMuntin - 0.014f}, {xMax, yEnd, zMuntin + 0.014f}, 0.5f);
                    }
                }
            }
            bWarm.endChunk();
            bCool.endChunk();
        }

        result.stats.louverGrilleTriangles += addMeshAndObject(
            std::move(meshWarmLouvers), matIdxLouverWarm,
            "procedural-room/louvers-warm", "structural.trim.wood", "louver-grille");
        result.stats.louverGrilleTriangles += addMeshAndObject(
            std::move(meshCoolLouvers), matIdxLouverCool,
            "procedural-room/louvers-cool", "trim.cool", "louver-grille");
    }

    // ── Sub-Part 4: WallConduitSubPart (Longitudinal Conduit Rails & Clamps) ──
    if (config.isSubPartEnabled(ProceduralRoomSubPart::WallConduit)) {
        scene::MeshData meshConduits{};
        meshConduits.name = "procedural-wall-conduits";
        GeometryBuilder bConduits(meshConduits, config.structuralColor, lightField);

        const float r = config.conduitRadius;
        const float yLower = floorY + config.conduitHeightLower;
        const float yUpper = floorY + config.conduitHeightUpper;
        const std::uint32_t railCount =
            (config.conduitProfile == ConduitProfileKind::TripleDataTrunk) ? 3u : 2u;

        for (const float side : {-1.0f, 1.0f}) {
            bConduits.beginChunk();
            const float xWall = side * halfX;
            const float xIn   = side * (halfX - 2.0f * r);
            const float xMin  = std::min(xWall, xIn);
            const float xMax  = std::max(xWall, xIn);
            const float xPipeCenter = side * (halfX - r);

            if (config.conduitProfile == ConduitProfileKind::ChamferedPipeDuo) {
                bConduits.addPrismPipeZ(xPipeCenter, yLower, r * 1.08f, minZ + 0.25f, maxZ - 0.25f, 8u);
                bConduits.addPrismPipeZ(xPipeCenter, yUpper, r * 1.08f, minZ + 0.25f, maxZ - 0.25f, 8u);
            } else {
                bConduits.addBox({xMin, yLower - r, minZ + 0.25f}, {xMax, yLower + r, maxZ - 0.25f});
                bConduits.addBox({xMin, yUpper - r, minZ + 0.25f}, {xMax, yUpper + r, maxZ - 0.25f});
                if (railCount == 3u) {
                    const float yThird = yUpper + (yUpper - yLower);
                    bConduits.addBox({xMin, yThird - 0.8f * r, minZ + 0.25f},
                                     {xMax, yThird + 0.8f * r, maxZ - 0.25f});
                }
            }
            bConduits.endChunk();

            // Periodic clamp collars + stochastic junction manifold boxes + utility risers per bay
            for (std::uint32_t i = 0; i < bayCount; ++i) {
                bConduits.beginChunk();
                const float zMid = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
                const float cMinX = std::min(xWall, side * (halfX - 2.5f * r));
                const float cMaxX = std::max(xWall, side * (halfX - 2.5f * r));
                bConduits.addBox(
                    {cMinX, yLower - 1.5f * r, zMid - 0.08f},
                    {cMaxX, yUpper + 1.5f * r, zMid + 0.08f});

                const int sideSign = (side < 0.0f) ? -1 : 1;
                if (config.resolveBayArchetype(i, sideSign) == BayArchetypeKind::UtilityBulkheadBay) {
                    // Vertical service riser trunk connecting conduits to upper frieze
                    const float rMinX = std::min(xWall, side * (halfX - 2.2f * r));
                    const float rMaxX = std::max(xWall, side * (halfX - 2.2f * r));
                    bConduits.addBox(
                        {rMinX, yLower - 1.2f * r, zMid - 0.55f},
                        {rMaxX, ceilingY - chamfer - 0.12f, zMid - 0.43f});
                    bConduits.addBox(
                        {rMinX, yLower - 1.2f * r, zMid + 0.43f},
                        {rMaxX, ceilingY - chamfer - 0.12f, zMid + 0.55f});
                }

                ProceduralDojoRng bayCondRng(ProceduralDojoRng::spatialHash2D(
                    static_cast<int>(i), side < 0.0f ? 0 : 1, config.subSeeds.conduitSeed));
                if (bayCondRng.nextBool(0.60f)) {
                    const float zJunc = minZ + (static_cast<float>(i) + bayCondRng.nextFloat(0.22f, 0.78f)) * bayLen;
                    const float jMinX = std::min(xWall, side * (halfX - 3.2f * r));
                    const float jMaxX = std::max(xWall, side * (halfX - 3.2f * r));
                    bConduits.addBox(
                        {jMinX, yLower - 2.2f * r, zJunc - 0.16f},
                        {jMaxX, yUpper + 2.2f * r, zJunc + 0.16f});
                }
                bConduits.endChunk();
            }
        }

        result.stats.wallConduitTriangles += addMeshAndObject(
            std::move(meshConduits), matIdxStruct,
            "procedural-room/wall-conduits", "metal.structural", "wall-conduit");
    }

    // ── Sub-Part 5: WarningLightSubPart (`Red Lights.001` + Mounting Brackets) ──
    if (config.isSubPartEnabled(ProceduralRoomSubPart::WarningLight)) {
        scene::MeshData meshAccents{};
        meshAccents.name = "procedural-warning-lights";
        GeometryBuilder bAccents(meshAccents, config.accentColor);

        scene::MeshData meshBrackets{};
        meshBrackets.name = "procedural-warning-brackets";
        GeometryBuilder bBrackets(meshBrackets, config.structuralColor, lightField);

        const float markerH     = config.accentMarkerHeight;
        const float markerHalfL = 0.5f * config.accentMarkerLength;
        const float brkLen      = config.bracketLength;
        const float y0          = floorY + markerH - 0.045f;
        const float y1          = floorY + markerH + 0.045f;

        for (std::uint32_t i = 0; i < bayCount; ++i) {
            bAccents.beginChunk();
            bBrackets.beginChunk();
            const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
            const float z0 = zCenter - markerHalfL;
            const float z1 = zCenter + markerHalfL;

            for (const float side : {-1.0f, 1.0f}) {
                const float xMin = (side < 0.0f) ? (-halfX - 0.01f) : (halfX - 0.05f);
                const float xMax = (side < 0.0f) ? (-halfX + 0.05f) : (halfX + 0.01f);
                bAccents.addBox({xMin, y0, z0}, {xMax, y1, z1});

                // End mounting brackets (`M0P1` light bracket counterparts)
                const float bxMin = (side < 0.0f) ? (-halfX - 0.02f) : (halfX - 0.07f);
                const float bxMax = (side < 0.0f) ? (-halfX + 0.07f) : (halfX + 0.02f);
                bBrackets.addBox({bxMin, y0 - 0.02f, z0 - 0.5f * brkLen},
                                 {bxMax, y1 + 0.02f, z0 + 0.2f * brkLen});
                bBrackets.addBox({bxMin, y0 - 0.02f, z1 - 0.2f * brkLen},
                                 {bxMax, y1 + 0.02f, z1 + 0.5f * brkLen});
            }
            bAccents.endChunk();
            bBrackets.endChunk();
        }

        // Optional vertical portal warning strips flanking the endwall portals
        if (config.portalVerticalLights) {
            bAccents.beginChunk();
            const float doorHW  = config.doorHalfWidth;
            const float doorTop = floorY + config.doorHeight;
            for (const float z : {minZ, maxZ}) {
                const float zOff = (z == minZ) ? 0.14f : -0.14f;
                const float zMin = std::min(z, z + zOff);
                const float zMax = std::max(z, z + zOff);
                bAccents.addBox({-doorHW - 0.24f, floorY + 0.20f, zMin},
                                {-doorHW - 0.16f, doorTop - 0.10f, zMax});
                bAccents.addBox({doorHW + 0.16f, floorY + 0.20f, zMin},
                                {doorHW + 0.24f, doorTop - 0.10f, zMax});
            }
            bAccents.endChunk();
        }

        result.stats.warningLightTriangles += addMeshAndObject(
            std::move(meshAccents), matIdxAccent,
            "procedural-room/warning-lights", "accent.red", "warning-light");
        result.stats.warningLightTriangles += addMeshAndObject(
            std::move(meshBrackets), matIdxStruct,
            "procedural-room/warning-brackets", "metal.structural", "warning-bracket");
    }

    // ── Sub-Part 6: EndwallPortalSubPart (Bulkhead, Airlock Collar & `Door.001`) ──
    if (config.isSubPartEnabled(ProceduralRoomSubPart::EndwallPortal)) {
        scene::MeshData meshPortals{};
        meshPortals.name = "procedural-endwall-portals";
        GeometryBuilder bPortals(meshPortals, config.portalColor, lightField);

        const float doorHW  = config.doorHalfWidth;
        const float doorTop = floorY + config.doorHeight;
        const float frameD  = config.portalFrameDepth;
        const float partGap = 0.5f * config.doorPartingGap;
        const float collarChamfer = std::min(0.42f, 0.25f * doorHW);

        const std::array<math::vec2, 6> collarPts = {
            math::vec2(-doorHW, floorY),
            math::vec2(-doorHW, doorTop - collarChamfer),
            math::vec2(-doorHW + collarChamfer, doorTop),
            math::vec2(doorHW - collarChamfer, doorTop),
            math::vec2(doorHW, doorTop - collarChamfer),
            math::vec2(doorHW, floorY)
        };

        for (const float z : {minZ, maxZ}) {
            bPortals.beginChunk();
            // Left & right bulkhead walls
            bPortals.setColor(config.portalColor);
            bPortals.addBox({-halfX, floorY, z - 0.12f}, {-doorHW, ceilingY, z + 0.12f});
            bPortals.addBox({doorHW, floorY, z - 0.12f}, {halfX, ceilingY, z + 0.12f});
            // Header bulkhead above portal doorway
            bPortals.addBox({-doorHW, doorTop, z - 0.12f}, {doorHW, ceilingY, z + 0.12f});

            // Chamfered octagonal airlock frame collar (`addBeam` around doorway perimeter)
            const float zCol0 = z - frameD;
            const float zCol1 = z + frameD;
            bPortals.addBeam(collarPts[0], collarPts[1], zCol0, zCol1, 0.18f, math::vec2(-1.0f, 0.0f));
            bPortals.addBeam(collarPts[1], collarPts[2], zCol0, zCol1, 0.18f, math::vec2(-1.0f, 1.0f));
            bPortals.addBeam(collarPts[2], collarPts[3], zCol0, zCol1, 0.20f, math::vec2(0.0f, 1.0f));
            bPortals.addBeam(collarPts[3], collarPts[4], zCol0, zCol1, 0.18f, math::vec2(1.0f, 1.0f));
            bPortals.addBeam(collarPts[4], collarPts[5], zCol0, zCol1, 0.18f, math::vec2(1.0f, 0.0f));

            // Recessed floor airlock threshold track rails
            bPortals.setColor(config.floorBorderColor);
            bPortals.addBox({-doorHW, floorY, z - 0.16f}, {doorHW, floorY + 0.022f, z - 0.07f}, 0.5f);
            bPortals.addBox({-doorHW, floorY, z + 0.07f}, {doorHW, floorY + 0.022f, z + 0.16f}, 0.5f);

            // Twin interlocking ribbed blast door leaves (`Door.001` M0P2 counterpart)
            bPortals.setColor(config.portalColor);
            if (partGap < doorHW - 0.14f) {
                bPortals.addRibbedBlastDoorLeafZ(
                    -doorHW, -partGap, floorY + 0.022f, doorTop,
                    z, 0.055f, -1, config.doorLeafRibCount);
                bPortals.addRibbedBlastDoorLeafZ(
                    doorHW, partGap, floorY + 0.022f, doorTop,
                    z, 0.055f, 1, config.doorLeafRibCount);
            }

            // Recessed exterior airlock vestibule chamber visible through the parting gap
            if (config.hasPortalVestibule && config.portalVestibuleDepth > 0.20f) {
                const int outZSign = (z == minZ) ? -1 : 1;
                bPortals.addAirlockVestibuleZ(
                    doorHW, floorY, doorTop, z,
                    config.portalVestibuleDepth, outZSign,
                    config.portalColor, config.floorDeckColor);
            }
            bPortals.endChunk();
        }

        result.stats.endwallPortalTriangles += addMeshAndObject(
            std::move(meshPortals), matIdxPortal,
            "procedural-room/endwall-portals", "metal.dark", "endwall-portal");
    }

    // ── Sub-Part 7: FloorDeckSubPart (`Mat.004` Deck & `default.001` Tactical Pads) ──
    if (config.hasFloorDeck && config.isSubPartEnabled(ProceduralRoomSubPart::FloorDeck)) {
        scene::MeshData meshFloor{};
        meshFloor.name = "procedural-floor-deck";
        GeometryBuilder bFloor(meshFloor, config.floorDeckColor, lightField);

        // Main floor deck plate
        bFloor.beginChunk();
        bFloor.addQuad(
            {-halfX, floorY, minZ}, {halfX, floorY, minZ},
            {halfX, floorY, maxZ}, {-halfX, floorY, maxZ},
            math::vec3(0.0f, 1.0f, 0.0f), 1.0f, 1.0f);

        // Longitudinal border rails (`Mat.004` side border frames)
        bFloor.setColor(config.floorBorderColor);
        const float railInX = std::max(2.8f, halfX - config.cornerPadSpan - 0.65f);
        bFloor.addBox({-railInX - 0.18f, floorY, minZ + 0.2f},
                      {-railInX, floorY + 0.018f, maxZ - 0.2f}, 0.5f);
        bFloor.addBox({railInX, floorY, minZ + 0.2f},
                      {railInX + 0.18f, floorY + 0.018f, maxZ - 0.2f}, 0.5f);
        bFloor.endChunk();

        // Per-bay port/starboard tactical floor pads (`default.001` M0P6 counterpart)
        const float padHalf = 0.5f * config.cornerPadSpan;
        const float padCenterAbsX = halfX - 0.55f - padHalf;
        const float padChamferRatio =
            (config.floorPadLayout == FloorPadLayoutKind::OctagonalTactical) ? 0.5858f :
            (config.floorPadLayout == FloorPadLayoutKind::ChamferedSquarePads) ? 0.25f : 0.08f;
        for (std::uint32_t i = 0; i < bayCount; ++i) {
            bFloor.beginChunk();
            const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
            for (const float side : {-1.0f, 1.0f}) {
                const float cx = side * padCenterAbsX;
                bFloor.setColor(config.floorBorderColor);
                bFloor.addChamferedPadY(
                    cx, zCenter, padHalf, padHalf,
                    floorY, floorY + 0.016f,
                    padChamferRatio * padHalf, 0.014f, 0.5f);
                bFloor.setColor(config.floorGuideColor);
                const float innerHalf = 0.58f * padHalf;
                bFloor.addChamferedPadY(
                    cx, zCenter, innerHalf, innerHalf,
                    floorY + 0.016f, floorY + 0.024f,
                    padChamferRatio * innerHalf, 0.010f, 0.5f);
            }
            bFloor.endChunk();
        }

        // Central combat mat guide frame (chamfered octagonal deck plate)
        bFloor.beginChunk();
        bFloor.setColor(config.floorGuideColor);
        const float r = config.combatMatRadius;
        const float fz = config.forwardNudge;
        bFloor.addChamferedPadY(
            0.0f, fz, r, r,
            floorY, floorY + 0.008f,
            0.22f * r, 0.012f, 0.5f);
        bFloor.endChunk();

        result.stats.floorDeckTriangles += addMeshAndObject(
            std::move(meshFloor), matIdxFloor,
            "procedural-room/floor-deck", "deck.panel", "floor-deck");
    }

    // ── Sub-Part 8: LuminaireCassetteSubPart (`Top:Lights.001` / `Mat.007`) ──
    if (config.isSubPartEnabled(ProceduralRoomSubPart::LuminaireCassette)) {
        scene::MeshData meshLum{};
        meshLum.name = "procedural-luminaire-cassettes";

        scene::MeshData meshLumFrame{};
        meshLumFrame.name = "procedural-luminaire-frames";
        GeometryBuilder bLumFrame(meshLumFrame, config.structuralColor, lightField);

        const float lumHalfW  = 0.5f * config.luminaireWidth;
        const float cassHalfL = 0.5f * bayLen * config.luminaireLengthFrac;
        const float yCeil     = ceilingY - 0.01f;
        const float cassDrop  = 0.075f;
        const std::uint32_t baffles = config.luminaireBaffleCount;

        auto emitCassette = [&](float xMin, float xMax, float z0, float z1) {
            ProceduralMeshBuilder::appendLouveredLuminaireCassetteY(
                meshLumFrame, meshLum,
                xMin, xMax, yCeil, cassDrop, z0, z1,
                baffles, config.structuralColor, config.luminaireColor, lightField);
        };

        // Longitudinal overhead suspension truss rails along each luminaire track
        bLumFrame.beginChunk();
        const float railHalfW = 0.045f;
        if (config.luminaireLayout == LuminaireLayoutKind::CentralSpineGrid ||
            config.luminaireTrackCount == 1u) {
            const float trackSpan = lumHalfW * 1.35f;
            bLumFrame.addBox({-trackSpan - railHalfW, yCeil - 0.035f, minZ + 0.20f},
                             {-trackSpan + railHalfW, yCeil,          maxZ - 0.20f});
            bLumFrame.addBox({ trackSpan - railHalfW, yCeil - 0.035f, minZ + 0.20f},
                             { trackSpan + railHalfW, yCeil,          maxZ - 0.20f});
        } else {
            const float xTrack = config.luminaireTrackSpacing;
            for (const float side : {-1.0f, 1.0f}) {
                const float cx = side * xTrack;
                bLumFrame.addBox({cx - railHalfW, yCeil - 0.035f, minZ + 0.20f},
                                 {cx + railHalfW, yCeil,          maxZ - 0.20f});
            }
        }
        bLumFrame.endChunk();

        for (std::uint32_t i = 0; i < bayCount; ++i) {
            const std::uint32_t frameIdx0 = static_cast<std::uint32_t>(meshLumFrame.indices.size());
            const std::uint32_t lumIdx0   = static_cast<std::uint32_t>(meshLum.indices.size());
            const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
            const float z0 = zCenter - cassHalfL;
            const float z1 = zCenter + cassHalfL;

            if (config.luminaireLayout == LuminaireLayoutKind::CentralSpineGrid ||
                config.luminaireTrackCount == 1u) {
                emitCassette(-lumHalfW * 1.35f, lumHalfW * 1.35f, z0, z1);
            } else if (config.luminaireLayout == LuminaireLayoutKind::TriadBayPods) {
                const float xTrack = config.luminaireTrackSpacing;
                for (const float xPos : {-xTrack, 0.0f, xTrack}) {
                    emitCassette(xPos - lumHalfW * 0.7f, xPos + lumHalfW * 0.7f, z0, z1);
                }
            } else {
                const float xTrack = config.luminaireTrackSpacing;
                emitCassette(-xTrack - lumHalfW, -xTrack + lumHalfW, z0, z1);
                emitCassette( xTrack - lumHalfW,  xTrack + lumHalfW, z0, z1);
            }
            ProceduralMeshBuilder::appendIndexedRangeChunk(meshLumFrame, frameIdx0, static_cast<std::uint32_t>(meshLumFrame.indices.size()));
            ProceduralMeshBuilder::appendIndexedRangeChunk(meshLum, lumIdx0, static_cast<std::uint32_t>(meshLum.indices.size()));
        }

        result.stats.luminaireCassetteTriangles += addMeshAndObject(
            std::move(meshLumFrame), matIdxStruct,
            "procedural-room/luminaire-frames", "metal.structural", "luminaire-frame");
        result.stats.luminaireCassetteTriangles += addMeshAndObject(
            std::move(meshLum), matIdxLuminaire,
            "procedural-room/luminaires", "ceiling.luminaire", "luminaire-cassette");
    }

    // ── Optional Distant Space Backdrop (`outer space wallpapers.001`) ──────
    if (config.hasExteriorBackdrop) {
        scene::MeshData meshSpace{};
        meshSpace.name = "procedural-space-backdrop";
        const math::vec4 backdropVertCol =
            (config.generateProceduralTextures && config.shadingMode == ProceduralShadingMode::LitPbr)
                ? math::vec4(1.0f, 1.0f, 1.0f, 1.0f)
                : math::vec4(0.02f, 0.03f, 0.05f, 1.0f);
        GeometryBuilder bSpace(meshSpace, backdropVertCol);

        // Aft exterior space backdrop behind minZ portal
        const float zBackAft = minZ - 4.0f;
        bSpace.addQuad(
            {-8.0f, floorY - 1.5f, zBackAft},
            { 8.0f, floorY - 1.5f, zBackAft},
            { 8.0f, ceilingY + 2.5f, zBackAft},
            {-8.0f, ceilingY + 2.5f, zBackAft},
            math::vec3(0.0f, 0.0f, 1.0f), 0.125f, 0.125f);

        // Fore exterior space backdrop behind maxZ portal
        const float zBackFore = maxZ + 4.0f;
        bSpace.addQuad(
            { 8.0f, floorY - 1.5f, zBackFore},
            {-8.0f, floorY - 1.5f, zBackFore},
            {-8.0f, ceilingY + 2.5f, zBackFore},
            { 8.0f, ceilingY + 2.5f, zBackFore},
            math::vec3(0.0f, 0.0f, -1.0f), 0.125f, 0.125f);

        result.stats.hullBayTriangles += addMeshAndObject(
            std::move(meshSpace), matIdxSpace,
            "procedural-room/exterior", "backdrop.space", "space-backdrop");
    }

    // Texture payloads are created only after their geometry consumers exist.
    // Slot tags/seeds remain stable even when unused groups are omitted; returned
    // indices, not fixed texture-table positions, bind the material references.
    if (config.generateProceduralTextures &&
        config.shadingMode == ProceduralShadingMode::LitPbr) {
        // addMeshAndObject emits only nonempty geometry. Inspect its final
        // material references rather than predicting demand from feature flags:
        // optional basins may emit nothing, and the runtime owns a separate deck.
        const auto usesMaterial = [&](scene::MaterialIndex material) {
            return std::any_of(scene.objects.begin(), scene.objects.end(),
                [material](const auto& object) { return object.material == material; });
        };
        const ProceduralDojoTextureDemand demand{
            .structural = usesMaterial(matIdxStruct) || usesMaterial(matIdxPortal),
            .panels = usesMaterial(matIdxPanel) || usesMaterial(matIdxLouverCool),
            .floorDeck = usesMaterial(matIdxFloor),
            .zenSand = usesMaterial(matIdxZenSand),
            .spaceBackdrop = usesMaterial(matIdxSpace),
        };
        const auto texSet = attachProceduralDojoTextures(scene, config, demand);
        scene.materials[matIdxStruct].normal             = texSet.structuralNormal;
        scene.materials[matIdxStruct].metallicRoughness  = texSet.structuralMrao;
        if (texSet.structuralAnisotropy != scene::kNoTexture &&
            config.structuralAnisotropyStrength > 1.0e-4f) {
            scene.materials[matIdxStruct].anisotropyTex      = texSet.structuralAnisotropy;
            scene.materials[matIdxStruct].anisotropyStrength = config.structuralAnisotropyStrength;
        }
        scene.materials[matIdxPortal].normal             = texSet.structuralNormal;
        scene.materials[matIdxPortal].metallicRoughness  = texSet.structuralMrao;
        if (texSet.structuralAnisotropy != scene::kNoTexture &&
            config.structuralAnisotropyStrength > 1.0e-4f) {
            scene.materials[matIdxPortal].anisotropyTex      = texSet.structuralAnisotropy;
            scene.materials[matIdxPortal].anisotropyStrength = config.structuralAnisotropyStrength;
        }
        scene.materials[matIdxPanel].normal              = texSet.panelNormal;
        scene.materials[matIdxPanel].metallicRoughness   = texSet.panelMrao;
        scene.materials[matIdxLouverCool].normal         = texSet.panelNormal;
        scene.materials[matIdxLouverCool].metallicRoughness = texSet.panelMrao;
        scene.materials[matIdxFloor].normal              = texSet.floorDeckNormal;
        scene.materials[matIdxFloor].metallicRoughness   = texSet.floorDeckMrao;
        scene.materials[matIdxZenSand].normal            = texSet.zenSandNormal;
        scene.materials[matIdxZenSand].metallicRoughness = texSet.zenSandMrao;
        if (texSet.spaceBackdropEmissive != scene::kNoTexture) {
            scene.materials[matIdxSpace].baseColor = texSet.spaceBackdropEmissive;
            scene.materials[matIdxSpace].emissive  = texSet.spaceBackdropEmissive;
        }
    }

    // Group scene objects by material index BEFORE resolving source anchors so
    // `anchor.sourceObjectIndex` matches the final monotonic material order used
    // by static opaque batching and `FrameDrawIndex` classification.
    std::stable_sort(scene.objects.begin(), scene.objects.end(),
                     [](const scene::SceneObject& a, const scene::SceneObject& b) noexcept {
                         return a.material < b.material;
                     });

    // ── 3. Coupled Bay-Archetype Semantic Decoration Anchors (`alcove.specimen`, `crystal.mount`, `botany.mount`) ──
    {
        style::SourceAnchorDefinition anchorDef;
        const float sideCrystalX = std::max(0.75f, halfX - config.ribDepth - 0.30f);
        const float backZ        = minZ + 1.15f;
        const float midBackZ     = config.forwardNudge - 0.21f * config.totalLength();
        const float frontZ       = maxZ - 1.15f;
        const float lowY         = floorY + 0.45f;
        const float highY        = ceilingY - 0.65f;

        const math::vec3 floorFwd{0.0f, 0.0f, -1.0f};
        const math::vec3 floorUp{0.0f, 1.0f, 0.0f};
        const math::vec3 ceilFwd{0.0f, 0.0f, 1.0f};
        const math::vec3 ceilUp{0.0f, -1.0f, 0.0f};

        struct RawAnchorSpec {
            std::uint32_t id;
            const char* semantic;
            const char* partTag;
            math::vec3 pos;
            math::vec3 fwd;
            math::vec3 up;
        };

        const std::string archTargetPart = config.isSubPartEnabled(ProceduralRoomSubPart::PortalArchStation)
            ? "portal-arch"
            : "hull-bay";
        const std::string hullTargetPart = config.isSubPartEnabled(ProceduralRoomSubPart::HullBay)
            ? "hull-bay"
            : archTargetPart;
        const std::string panelTargetPart = config.isSubPartEnabled(ProceduralRoomSubPart::HullBay)
            ? "hull-panel"
            : hullTargetPart;
        const std::string conduitTargetPart = config.isSubPartEnabled(ProceduralRoomSubPart::WallConduit)
            ? "wall-conduit"
            : hullTargetPart;
        const std::string botanyTargetPart = (config.hasFloorDeck && config.isSubPartEnabled(ProceduralRoomSubPart::FloorDeck))
            ? "floor-deck"
            : hullTargetPart;

        // 3.1 Emit coupled `alcove.specimen`, `geode.fracture`, and soffit `crystal.mount` anchors on `SpecimenAlcoveBay` bays
        std::uint32_t alcoveId = 101u;
        const float alcovePlinthTopY = floorY + 0.38f;
        const float alcoveSoffitY    = ceilingY - chamfer - 0.22f;
        const float alcoveGeodeY     = floorY + 0.56f * (ceilingY - chamfer - floorY);
        for (std::uint32_t i = 0; i < bayCount; ++i) {
            const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
            for (const float side : {-1.0f, 1.0f}) {
                const int sideSign = (side < 0.0f) ? -1 : 1;
                if (config.resolveBayArchetype(i, sideSign) == BayArchetypeKind::SpecimenAlcoveBay) {
                    // Hero specimen pedestal mount on the octagonal alcove plinth
                    style::SourceAnchorRule plinthRule;
                    plinthRule.stableId = alcoveId++;
                    plinthRule.semantic = "alcove.specimen";
                    plinthRule.select.metadataKey   = "mdojo:part:" + hullTargetPart;
                    plinthRule.select.metadataValue = "true";
                    plinthRule.expectMatches = 1;
                    plinthRule.localPosition = math::vec3(side * (halfX - 0.18f), alcovePlinthTopY, zCenter);
                    plinthRule.localForward  = math::vec3(-side, 0.0f, 0.0f);
                    plinthRule.localUp       = math::vec3(0.0f, 1.0f, 0.0f);
                    anchorDef.rules.push_back(std::move(plinthRule));
                    ++result.stats.emittedAlcoveMounts;

                    // Hanging crystal stalactite mount on the upper alcove soffit
                    style::SourceAnchorRule soffitRule;
                    soffitRule.stableId = alcoveId++;
                    soffitRule.semantic = "crystal.mount";
                    soffitRule.select.metadataKey   = "mdojo:part:" + hullTargetPart;
                    soffitRule.select.metadataValue = "true";
                    soffitRule.expectMatches = 1;
                    soffitRule.localPosition = math::vec3(side * (halfX + 0.04f), alcoveSoffitY, zCenter);
                    soffitRule.localForward  = math::vec3(-side, 0.0f, 0.0f);
                    soffitRule.localUp       = math::vec3(0.0f, -1.0f, 0.0f);
                    anchorDef.rules.push_back(std::move(soffitRule));
                    ++result.stats.emittedCrystalMounts;

                    // Crystalline geode wall fracture mount on the recessed alcove backplate
                    const float alcoveBackX = side * (halfX + config.panelRecess * 2.25f - 0.03f);
                    style::SourceAnchorRule geodeRule;
                    geodeRule.stableId = alcoveId++;
                    geodeRule.semantic = "geode.fracture";
                    geodeRule.select.metadataKey   = "mdojo:part:" + panelTargetPart;
                    geodeRule.select.metadataValue = "true";
                    geodeRule.expectMatches = 1;
                    geodeRule.localPosition = math::vec3(alcoveBackX, alcoveGeodeY, zCenter);
                    geodeRule.localForward  = math::vec3(0.0f, -1.0f, 0.0f);
                    geodeRule.localUp       = math::vec3(-side, 0.0f, 0.0f);
                    anchorDef.rules.push_back(std::move(geodeRule));
                    ++result.stats.emittedGeodeMounts;
                } else if (config.resolveBayArchetype(i, sideSign) == BayArchetypeKind::ZenGardenBasinBay) {
                    // Kare-sansui Zen gravel basin mount for Sanzon-ishi stone triads & bonsai ferns
                    const float basinHalfX = std::min(0.68f, 0.52f * config.cornerPadSpan);
                    const float basinCenterX = side * std::max(3.25f, halfX - 0.55f - basinHalfX);
                    style::SourceAnchorRule zenRule;
                    zenRule.stableId = alcoveId++;
                    zenRule.semantic = "zen.basin";
                    zenRule.select.metadataKey   = "mdojo:part:" + hullTargetPart;
                    zenRule.select.metadataValue = "true";
                    zenRule.expectMatches = 1;
                    zenRule.localPosition = math::vec3(basinCenterX, floorY + 0.044f, zCenter);
                    zenRule.localForward  = math::vec3(-side, 0.0f, 0.0f);
                    zenRule.localUp       = math::vec3(0.0f, 1.0f, 0.0f);
                    anchorDef.rules.push_back(std::move(zenRule));
                    ++result.stats.emittedZenBasinMounts;
                }
            }
        }

        // 3.2 Emit portal-arch `crystal.mount` anchors
        const std::array<RawAnchorSpec, 12> crystalSpecs{{
            {201u, "crystal.mount", archTargetPart.c_str(), {-sideCrystalX, lowY,  backZ},          floorFwd, floorUp},
            {202u, "crystal.mount", archTargetPart.c_str(), { sideCrystalX, lowY,  backZ},          floorFwd, floorUp},
            {203u, "crystal.mount", archTargetPart.c_str(), {-sideCrystalX, lowY,  midBackZ},       floorFwd, floorUp},
            {204u, "crystal.mount", archTargetPart.c_str(), { sideCrystalX, lowY,  midBackZ},       floorFwd, floorUp},
            {205u, "crystal.mount", archTargetPart.c_str(), {-sideCrystalX, highY, backZ + 0.6f},   ceilFwd,  ceilUp},
            {206u, "crystal.mount", archTargetPart.c_str(), { sideCrystalX, highY, backZ + 0.6f},   ceilFwd,  ceilUp},
            {207u, "crystal.mount", archTargetPart.c_str(), {-sideCrystalX, highY, midBackZ},       ceilFwd,  ceilUp},
            {208u, "crystal.mount", archTargetPart.c_str(), { sideCrystalX, highY, midBackZ},       ceilFwd,  ceilUp},
            {209u, "crystal.mount", archTargetPart.c_str(), {-sideCrystalX, lowY,  frontZ},         floorFwd, floorUp},
            {210u, "crystal.mount", archTargetPart.c_str(), { sideCrystalX, lowY,  frontZ},         floorFwd, floorUp},
            {211u, "crystal.mount", archTargetPart.c_str(), {-sideCrystalX, highY, frontZ - 0.45f}, ceilFwd,  ceilUp},
            {212u, "crystal.mount", archTargetPart.c_str(), { sideCrystalX, highY, frontZ - 0.45f}, ceilFwd,  ceilUp},
        }};

        for (const auto& spec : crystalSpecs) {
            style::SourceAnchorRule rule;
            rule.stableId = spec.id;
            rule.semantic = spec.semantic;
            rule.select.metadataKey = "mdojo:part:" + std::string(spec.partTag);
            rule.select.metadataValue = "true";
            rule.expectMatches = 1;
            rule.localPosition = spec.pos;
            rule.localForward  = spec.fwd;
            rule.localUp       = spec.up;
            anchorDef.rules.push_back(std::move(rule));
            ++result.stats.emittedCrystalMounts;
        }

        // 3.3 Emit per-bay peripheral floor pad `botany.mount` anchors (301..300+2*bayCount),
        // skipping `UtilityBulkheadBay` bays so service riser pipes & inspection hatches stay clear.
        const float padHalf = 0.5f * config.cornerPadSpan;
        const float botanyAbsX = std::max(3.2f, halfX - 0.55f - padHalf);
        std::uint32_t botanyId = 301u;
        for (std::uint32_t i = 0; i < bayCount; ++i) {
            const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
            for (const float side : {-1.0f, 1.0f}) {
                const int sideSign = (side < 0.0f) ? -1 : 1;
                if (config.resolveBayArchetype(i, sideSign) == BayArchetypeKind::UtilityBulkheadBay) {
                    continue;
                }
                style::SourceAnchorRule rule;
                rule.stableId = botanyId++;
                rule.semantic = "botany.mount";
                rule.select.metadataKey = "mdojo:part:" + botanyTargetPart;
                rule.select.metadataValue = "true";
                rule.expectMatches = 1;
                rule.localPosition = math::vec3(side * botanyAbsX, floorY + 0.025f, zCenter);
                rule.localForward  = math::vec3(-side, 0.0f, 0.0f);
                rule.localUp       = math::vec3(0.0f, 1.0f, 0.0f);
                anchorDef.rules.push_back(std::move(rule));
                ++result.stats.emittedBotanyMounts;
            }
        }

        // 3.4 Emit per-bay `conduit.vine` anchors (401..400+2*bayCount) along longitudinal `WallConduit` rails
        const float conduitVineAbsX = std::max(3.2f, halfX - 2.2f * config.conduitRadius);
        const float conduitVineY    = floorY + 0.5f * (config.conduitHeightLower + config.conduitHeightUpper);
        std::uint32_t conduitVineId = 401u;
        for (std::uint32_t i = 0; i < bayCount; ++i) {
            const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
            for (const float side : {-1.0f, 1.0f}) {
                style::SourceAnchorRule rule;
                rule.stableId = conduitVineId++;
                rule.semantic = "conduit.vine";
                rule.select.metadataKey = "mdojo:part:" + conduitTargetPart;
                rule.select.metadataValue = "true";
                rule.expectMatches = 1;
                rule.localPosition = math::vec3(side * conduitVineAbsX, conduitVineY, zCenter);
                rule.localForward  = math::vec3(0.0f, 0.0f, -side);
                rule.localUp       = math::vec3(0.0f, 1.0f, 0.0f);
                anchorDef.rules.push_back(std::move(rule));
                ++result.stats.emittedConduitVineMounts;
            }
        }

        // 3.5 Emit bilateral `torii.lantern` anchors (501..500+2*(bayCount-1)) under CyberTorii / Zen arch cantilevers
        if (config.archProfile == ArchProfileKind::CyberTorii ||
            config.themePreset == ProceduralThemePreset::ZenTemple ||
            config.themePreset == ProceduralThemePreset::BioSanctuary) {
            const float lanternAbsX = std::max(2.90f, halfX - 1.35f * config.ribDepth);
            const float lanternY    = ceilingY - chamfer - 0.16f;
            std::uint32_t lanternId = 501u;
            for (std::uint32_t i = 1; i < bayCount; ++i) {
                const float zStation = minZ + static_cast<float>(i) * bayLen;
                for (const float side : {-1.0f, 1.0f}) {
                    style::SourceAnchorRule rule;
                    rule.stableId = lanternId++;
                    rule.semantic = "torii.lantern";
                    rule.select.metadataKey   = "mdojo:part:" + archTargetPart;
                    rule.select.metadataValue = "true";
                    rule.expectMatches = 1;
                    rule.localPosition = math::vec3(side * lanternAbsX, lanternY, zStation);
                    rule.localForward  = math::vec3(-side, 0.0f, 0.0f);
                    rule.localUp       = math::vec3(0.0f, -1.0f, 0.0f);
                    anchorDef.rules.push_back(std::move(rule));
                    ++result.stats.emittedToriiLanternMounts;
                }
            }
        }

        const auto resolved = style::resolveSourceAnchors(scene, anchorDef);
        if (resolved.report.applied) {
            result.sourceAnchors = resolved.set;
        }
    }

    // ── 3.5. Analytical Point/Rect Light & Interior Irradiance Synthesis ────
    {
        const math::vec3 lumRad = luminaireEmission;
        const math::vec3 accRad = accentEmission;
        const math::vec3 hullAlb = math::vec3(config.structuralColor);
        const math::vec3 deckAlb = math::vec3(config.floorDeckColor);

        // Analytical interior irradiance summary from sub-part radiosity balance
        result.irradiance.zenithIrradiance =
            glm::clamp(lumRad * 0.16f + hullAlb * 0.18f, math::vec3(0.05f), math::vec3(2.0f));
        result.irradiance.horizonIrradiance =
            glm::clamp(lumRad * 0.09f + accRad * 0.08f + math::vec3(config.panelColor) * 0.22f,
                       math::vec3(0.04f), math::vec3(1.5f));
        result.irradiance.groundIrradiance =
            glm::clamp((result.irradiance.zenithIrradiance * 0.45f + accRad * 0.05f) * (deckAlb + math::vec3(0.12f)),
                       math::vec3(0.02f), math::vec3(1.0f));

        // Stamp Scene::atmosphere for analytical IBL / sky fallback parity
        scene.atmosphere.zenithTint    = result.irradiance.zenithIrradiance;
        scene.atmosphere.horizonTint   = result.irradiance.horizonIrradiance;
        scene.atmosphere.groundTint    = result.irradiance.groundIrradiance;
        scene.atmosphere.worldRadiance = 1.0f;
        scene.atmosphere.starDensity   = config.hasExteriorBackdrop ? 0.35f : 0.0f;
        scene.atmosphereAuthored       = true;

        if (config.synthesizePunctualLights && config.maxSynthesizedLights > 0u) {
            const std::size_t maxRoomLights = config.maxSynthesizedLights;
            const std::size_t maxOverheadLights = std::min<std::size_t>(6u, maxRoomLights);
            const std::size_t maxWithAlcoveLights = std::min<std::size_t>(10u, maxRoomLights);
            // Preserve the light's chromaticity even at zero output. Alcove
            // lights share this palette but are independently authored lights.
            const float sourceLumPeak = std::max({config.luminaireEmission.r,
                config.luminaireEmission.g, config.luminaireEmission.b, 0.01f});
            const float lumPeak = sourceLumPeak * luminaireScale;
            const math::vec3 lumNormCol = config.luminaireEmission / sourceLumPeak;
            const float accPeak = std::max({accRad.r, accRad.g, accRad.b, 0.01f});
            const math::vec3 accNormCol = accRad / accPeak;

            // 1. Overhead AreaRect luminaire lights (up to 6 representative bay/track lights)
            if (config.isSubPartEnabled(ProceduralRoomSubPart::LuminaireCassette)) {
                const std::uint32_t step = (bayCount > 3u) ? 2u : 1u;
                for (std::uint32_t i = 0; i < bayCount && scene.lights.size() < maxOverheadLights; i += step) {
                    const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
                    const float rectLen = bayLen * config.luminaireLengthFrac * static_cast<float>(step);

                    if (config.luminaireLayout == LuminaireLayoutKind::CentralSpineGrid ||
                        config.luminaireTrackCount == 1u) {
                        pbr::LightDescriptor ld{};
                        ld.kind                = pbr::LightKind::AreaRect;
                        ld.positionOrDirection = math::vec3(0.0f, ceilingY - 0.12f, zCenter);
                        ld.color               = lumNormCol;
                        ld.radiance            = lumPeak * 1.35f;
                        ld.rangeMeters         = config.ceilingHeight * 2.6f;
                        ld.rightVector         = math::vec3(1.0f, 0.0f, 0.0f);
                        ld.upVector            = math::vec3(0.0f, 0.0f, 1.0f);
                        ld.width               = config.luminaireWidth * 1.35f;
                        ld.height              = rectLen;
                        ld.isStatic            = true;
                        ld.label               = "procedural-luminaire-spine-" + std::to_string(i);
                        scene.lights.push_back(std::move(ld));
                        result.irradiance.totalOverheadLuminance += lumPeak * 1.35f;
                    } else {
                        for (const float side : {-1.0f, 1.0f}) {
                            if (scene.lights.size() >= maxOverheadLights) break;
                            pbr::LightDescriptor ld{};
                            ld.kind                = pbr::LightKind::AreaRect;
                            ld.positionOrDirection = math::vec3(side * config.luminaireTrackSpacing, ceilingY - 0.12f, zCenter);
                            ld.color               = lumNormCol;
                            ld.radiance            = lumPeak * 1.10f;
                            ld.rangeMeters         = config.ceilingHeight * 2.4f;
                            ld.rightVector         = math::vec3(1.0f, 0.0f, 0.0f);
                            ld.upVector            = math::vec3(0.0f, 0.0f, 1.0f);
                            ld.width               = config.luminaireWidth;
                            ld.height              = rectLen;
                            ld.isStatic            = true;
                            ld.label               = "procedural-luminaire-track-" + std::to_string(i) + (side < 0.0f ? "-port" : "-stbd");
                            scene.lights.push_back(std::move(ld));
                            result.irradiance.totalOverheadLuminance += lumPeak * 1.10f;
                        }
                    }
                }
            }

            // 2. SpecimenAlcoveBay downlight Point lights (up to 4 alcove display lights)
            for (std::uint32_t i = 0; i < bayCount && scene.lights.size() < maxWithAlcoveLights; ++i) {
                const float zCenter = minZ + (static_cast<float>(i) + 0.5f) * bayLen;
                for (const float side : {-1.0f, 1.0f}) {
                    if (scene.lights.size() >= maxWithAlcoveLights) break;
                    const int sideSign = (side < 0.0f) ? -1 : 1;
                    if (config.resolveBayArchetype(i, sideSign) == BayArchetypeKind::SpecimenAlcoveBay) {
                        pbr::LightDescriptor ld{};
                        ld.kind                = pbr::LightKind::Point;
                        ld.positionOrDirection = math::vec3(side * (halfX - 0.15f), ceilingY - chamfer - 0.35f, zCenter);
                        ld.color               = glm::mix(lumNormCol, accNormCol, 0.35f);
                        ld.radiance            = 1.65f;
                        ld.rangeMeters         = 4.5f;
                        ld.falloffExponent     = 2.0f;
                        ld.isStatic            = true;
                        ld.label               = "procedural-alcove-spot-" + std::to_string(i) + (side < 0.0f ? "-port" : "-stbd");
                        scene.lights.push_back(std::move(ld));
                        result.irradiance.totalAccentLuminance += 1.65f;
                    }
                }
            }

            // 3. Lower WarningLightSubPart Point beacons (up to 2 endwall/midbay accent lights, leaving 4 slots for Part 2 decorations)
            if (config.isSubPartEnabled(ProceduralRoomSubPart::WarningLight)) {
                for (const float side : {-1.0f, 1.0f}) {
                    if (scene.lights.size() >= maxRoomLights) break;
                    pbr::LightDescriptor ld{};
                    ld.kind                = pbr::LightKind::Point;
                    ld.positionOrDirection = math::vec3(side * (halfX - 0.25f), floorY + config.accentMarkerHeight, config.forwardNudge);
                    ld.color               = accNormCol;
                    ld.radiance            = accPeak * 1.25f;
                    ld.rangeMeters         = 5.5f;
                    ld.falloffExponent     = 2.0f;
                    ld.isStatic            = true;
                    ld.label               = std::string("procedural-warning-beacon-") + (side < 0.0f ? "port" : "stbd");
                    scene.lights.push_back(std::move(ld));
                    result.irradiance.totalAccentLuminance += accPeak * 1.25f;
                }
            }

            result.stats.emittedLightCount = scene.lights.size();
        }
    }

    // ── 4. Optional Lean Baked Unlit Conversion ─────────────────────────────
    if (config.shadingMode == ProceduralShadingMode::LeanBakedUnlit) {
        applyLeanBakedUnlitShading(scene);
    }

    return result;
}

mgfx::scene::Scene buildProceduralDojoRoom(const ProceduralDojoConfig& config) {
    return buildProceduralDojoRoomResult(config).scene;
}

}  // namespace mdojo::procedural
