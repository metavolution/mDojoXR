#include "render/procedural/Room02s2Surfaces.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>

#include "app/AppOptions.h"
#include "app/SceneAssetSelection.h"
#include "app/SceneWorkloadIdentityJson.h"
#include "render/procedural/Room02sRecipe.h"
#include "assets/ScenePreparation.h"
#include "assets/style/DojoRoomStyle.h"
#include "mgfx/core/Sha256.h"
#include "mgfx/pbr/ShadowUniformPacker.h"
#include "render/DojoEnvironment.h"
#include "render/DojoProceduralLightPolicy.h"
#include "render/ProceduralRoomRuntimePolicy.h"
#include "render/ProceduralRoomPublication.h"
#include "render/procedural/ProceduralDojoConfig.h"
#include "render/procedural/ProceduralDojoHash.h"
#include "render/procedural/ProceduralDojoRoom.h"
#include "render/procedural/ProceduralDojoTextures.h"
#include "render/procedural/ProceduralDynamicController.h"
#include "render/procedural/ProceduralRoomDecorator.h"

namespace {
thread_local bool rejectThemeAllocations = false;
thread_local bool countAppendAllocations = false;
thread_local std::size_t appendAllocationCount = 0;
thread_local std::size_t appendAllocationBytes = 0;
thread_local std::size_t failAppendAllocation = std::numeric_limits<std::size_t>::max();

struct AppendAllocationScope {
    explicit AppendAllocationScope(std::size_t fail = std::numeric_limits<std::size_t>::max()) {
        appendAllocationCount = 0;
        appendAllocationBytes = 0;
        failAppendAllocation = fail;
        countAppendAllocations = true;
    }
    ~AppendAllocationScope() {
        countAppendAllocations = false;
        failAppendAllocation = std::numeric_limits<std::size_t>::max();
    }
};
}

[[gnu::noinline]] void* operator new(std::size_t size) {
    if (rejectThemeAllocations) throw std::bad_alloc();
    if (countAppendAllocations) {
        appendAllocationBytes += size;
        if (appendAllocationCount++ == failAppendAllocation) throw std::bad_alloc();
    }
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
[[gnu::noinline]] void operator delete(void* p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void* p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void* p, std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// Inspect references from emitted objects, independently of production demand
// calculation. Unused material definitions do not establish a texture consumer.
auto materialTextureBindings(const mgfx::scene::MaterialDef& material) {
    return std::array{
        material.baseColor, material.normal, material.metallicRoughness,
        material.occlusion, material.emissive, material.transmissionTex,
        material.specularTex, material.specularColorTex, material.thicknessTex,
        material.iridescenceTex, material.iridescenceThicknessTex,
        material.sheenColorTex, material.sheenRoughnessTex, material.clearcoatTex,
        material.clearcoatRoughnessTex, material.clearcoatNormalTex, material.anisotropyTex};
}

void checkMountPlacement() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using mgfx::math::mat4;
    using mgfx::math::vec3;
    using Mounts = std::vector<ProceduralDecorationMount>;
    struct Family {
        const char* semantic;
        Mounts ProceduralRoomMountDiscoveryResult::*mounts;
        std::uint32_t ProceduralRoomDecorationConfig::*budget;
    };
    const std::array families{
        Family{"crystal.mount", &ProceduralRoomMountDiscoveryResult::crystalMounts,
               &ProceduralRoomDecorationConfig::maxCrystalClusters},
        Family{"botany.mount", &ProceduralRoomMountDiscoveryResult::botanyMounts,
               &ProceduralRoomDecorationConfig::maxBotanyClusters},
        Family{"alcove.specimen", &ProceduralRoomMountDiscoveryResult::alcoveSpecimenMounts, nullptr},
        Family{"zen.basin", &ProceduralRoomMountDiscoveryResult::zenBasinMounts,
               &ProceduralRoomDecorationConfig::maxZenBasinClusters},
        Family{"conduit.vine", &ProceduralRoomMountDiscoveryResult::conduitVineMounts,
               &ProceduralRoomDecorationConfig::maxConduitVineSpans},
        Family{"geode.fracture", &ProceduralRoomMountDiscoveryResult::geodeFractureMounts,
               &ProceduralRoomDecorationConfig::maxGeodeFractures},
        Family{"torii.lantern", &ProceduralRoomMountDiscoveryResult::toriiLanternMounts,
               &ProceduralRoomDecorationConfig::maxToriiLanterns}};
    ProceduralRoomDecorationConfig isolated;
    isolated.maxCrystalClusters = isolated.maxBotanyClusters = isolated.maxZenBasinClusters = 0;
    isolated.maxConduitVineSpans = isolated.maxGeodeFractures = isolated.maxToriiLanterns = 0;
    const mgfx::scene::Scene emptyRoom; // No probe geometry; only the selected family can fall back.
    const DojoRoomEnvelope envelope;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto near = [](vec3 a, vec3 b) { return glm::length(a - b) < 1e-5f; };

    for (const auto& family : families) {
        auto cfg = isolated;
        if (family.budget) cfg.*family.budget = 1;
        style::SourceAnchor valid;
        valid.stableId = 102;
        valid.semantic = family.semantic;
        valid.position = {4.0f, 2.0f, -2.0f}; // Outside both keepouts.
        valid.forward = vec3(1.0f, 0.0f, 1.0f) / std::sqrt(2.0f);
        valid.up = vec3(1.0f, 1.0f, -1.0f) / std::sqrt(3.0f);
        const auto discover = [&](const style::SourceAnchorSet& anchors, const mat4& placement,
                                  const ProceduralRoomDecorationConfig& policy) {
            return discoverRoomDecorationMounts(emptyRoom, placement, envelope, &anchors, policy);
        };
        const style::SourceAnchorSet clean{{valid}, {}};
        const auto rejectBeforeValid = [&](vec3 badPosition, const mat4& placement) {
            auto bad = valid;
            bad.stableId = 7;
            bad.position = badPosition;
            const style::SourceAnchorSet dirty{{bad, valid}, {}};
            for (float density : {1.0f, 0.0f}) {
                auto policy = cfg;
                policy.featureDensity = density;
                const auto reference = discover(clean, placement, policy);
                const auto actual = discover(dirty, placement, policy);
                const auto& expected = reference.*family.mounts;
                const auto& retained = actual.*family.mounts;
                require(retained.size() == expected.size(), "invalid placed mount consumed family capacity");
                for (std::size_t i = 0; i < retained.size(); ++i) {
                    require(retained[i].stableId == expected[i].stableId &&
                                near(retained[i].position, expected[i].position) &&
                                retained[i].densityRank01 == expected[i].densityRank01,
                            "invalid placed mount displaced a valid candidate or changed density identity");
                }
                require(actual.keepoutRejectedMounts == reference.keepoutRejectedMounts &&
                            actual.densityFilteredMounts == reference.densityFilteredMounts,
                        "invalid placed mount reached keepout/density accounting");
                if (density == 1.0f) {
                    require(retained.size() == 1 && retained.front().stableId == valid.stableId,
                            "fallback mounts masked rejection of the valid explicit candidate");
                }
            }
        };
        for (int axis = 0; axis < 3; ++axis) {
            for (float badValue : {nan, inf, -inf}) {
                auto bad = valid.position;
                bad[axis] = badValue;
                rejectBeforeValid(bad, mat4(1.0f));
            }
            // All inputs are finite; only placed xyz overflows, while homogeneous w stays one.
            auto bad = valid.position;
            bad[axis] = std::numeric_limits<float>::max();
            mat4 placement(1.0f);
            placement[axis][axis] = 2.0f;
            rejectBeforeValid(bad, placement);
        }
        // A finite accepted denominator can still overflow the subsequent division.
        mat4 divided(1.0f);
        divided[3][3] = 1e-5f;
        rejectBeforeValid({std::numeric_limits<float>::max() / 2.0f, 2.0f, -2.0f}, divided);

        if (family.budget) cfg.*family.budget = 2;
        auto second = valid;
        second.stableId = 103;
        second.position.x = 8.0f;
        const style::SourceAnchorSet pair{{valid, second}, {}};
        const auto identity = discover(pair, mat4(1.0f), cfg);
        const auto& original = identity.*family.mounts;
        require(original.size() == 2, "identity placement must retain both explicit mounts");
        for (std::size_t i = 0; i < original.size(); ++i) {
            const auto& anchor = pair.anchors[i];
            require(original[i].stableId == anchor.stableId &&
                        original[i].position == anchor.position &&
                        near(original[i].tangent, anchor.forward) && near(original[i].normal, anchor.up) &&
                        original[i].fromExplicitAnchor && !original[i].fromSurfaceProbe,
                    "identity placement changed explicit mount order, frame or provenance");
        }
        mat4 scaled(1.0f);
        scaled[0][0] = 2.0f;
        scaled[1][1] = 3.0f;
        scaled[2][2] = 0.5f;
        const auto placed = discover(pair, scaled, cfg);
        const auto& transformed = placed.*family.mounts;
        require(transformed.size() == 2, "nonuniform placement lost valid explicit mounts");
        // Independent scalar expectations: directions scale; normals scale reciprocally.
        const vec3 expectedTangent = vec3(2.0f, 0.0f, 0.5f) / std::sqrt(4.25f);
        const vec3 expectedNormal = vec3(0.5f, 1.0f / 3.0f, -2.0f) /
            std::sqrt(0.25f + 1.0f / 9.0f + 4.0f);
        for (std::size_t i = 0; i < transformed.size(); ++i) {
            require(transformed[i].stableId == original[i].stableId &&
                        transformed[i].densityRank01 == original[i].densityRank01 &&
                        near(transformed[i].tangent, expectedTangent) &&
                        near(transformed[i].normal, expectedNormal),
                    "placed tangent must use linear scale and normal must use reciprocal scale");
        }
    }
    // Exercise the shared gate without the explicit-anchor homogeneous-w prefilter.
    for (float badFloor : {nan, inf, -inf}) {
        auto cfg = isolated;
        cfg.maxCrystalClusters = cfg.maxBotanyClusters = 1;
        cfg.maxConduitVineSpans = cfg.maxGeodeFractures = 1;
        auto invalidEnvelope = envelope;
        invalidEnvelope.floorY = badFloor;
        const auto result = discoverRoomDecorationMounts(emptyRoom, mat4(1.0f), invalidEnvelope, nullptr, cfg);
        require(result.crystalMounts.empty() && result.botanyMounts.empty() &&
                    result.conduitVineMounts.empty() && result.geodeFractureMounts.empty() &&
                    result.keepoutRejectedMounts == 0 && result.densityFilteredMounts == 0,
                "nonfinite fallback mounts must be rejected before accounting or publication");
    }
}

void checkReferencedTextures(const mgfx::scene::Scene& scene) {
    using namespace mgfx::scene;
    std::vector<bool> used(scene.textures.size(), false);
    for (std::size_t material = 0; material < scene.materials.size(); ++material) {
        const bool emitted = std::any_of(scene.objects.begin(), scene.objects.end(),
            [material](const auto& object) {
                return object.material >= 0 && static_cast<std::size_t>(object.material) == material;
            });
        for (TextureIndex index : materialTextureBindings(scene.materials[material])) {
            require(index == kNoTexture ||
                        (index >= 0 && static_cast<std::size_t>(index) < scene.textures.size()),
                    "material texture reference must be absent or in range");
            if (index >= 0 && emitted) used[static_cast<std::size_t>(index)] = true;
        }
    }
    require(std::all_of(used.begin(), used.end(), [](bool value) { return value; }),
            "every synthesized texture must have an emitted material consumer");
}

void checkTexturePayloads(const mgfx::scene::Scene& scene,
                          const std::vector<mgfx::scene::TextureSource>& expected) {
    require(scene.textures.size() == expected.size(), "unexpected demanded texture family/count");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& actual = scene.textures[i];
        const auto& reference = expected[i];
        require(actual.preparedPayload && reference.preparedPayload,
                "demand fixture requires prepared payloads");
        const auto& a = *actual.preparedPayload;
        const auto& b = *reference.preparedPayload;
        require(mgfx::scene::validateTexturePayload(a).ok &&
                    actual.uri == reference.uri && actual.role == reference.role &&
                    actual.sRGB == reference.sRGB && a.format() == b.format() &&
                    a.width() == b.width() && a.height() == b.height() &&
                    a.mipLevels() == b.mipLevels() &&
                    std::ranges::equal(a.bytes(), b.bytes()),
                "retained slot must preserve its exact cooked bytes and interpretation");
        for (std::size_t mip = 0; mip < a.mips().size(); ++mip) {
            const auto& x = a.mips()[mip];
            const auto& y = b.mips()[mip];
            require(x.level == y.level && x.width == y.width && x.height == y.height &&
                        x.offset == y.offset && x.size == y.size,
                    "retained texture mip layout changed");
        }
        require(actual.verifiedContentSha256 == mgfx::core::sha256Hex(a.bytes()) &&
                    actual.verifiedContentSha256 == a.contentSha256(),
                "texture digest must match the actual complete mip bytes");
    }
    checkReferencedTextures(scene);
}

void checkPreparedTextureScene(const mgfx::scene::Scene& scene,
                               const std::vector<mgfx::scene::TextureSource>& expected) {
    const auto prepared = mdojo::prepareSceneForAdoption(scene);
    require(bool(prepared) && prepared->materials.size() == scene.materials.size(),
            "CPU preparation must retain the material table");
    checkTexturePayloads(*prepared, expected);
    for (std::size_t i = 0; i < scene.materials.size(); ++i) {
        require(prepared->materials[i].name == scene.materials[i].name &&
                    materialTextureBindings(prepared->materials[i]) == materialTextureBindings(scene.materials[i]),
                "CPU preparation changed a retained material texture binding");
    }
}

const mgfx::scene::MaterialDef& textureFixtureMaterial(
    const mgfx::scene::Scene& scene, std::string_view name) {
    const auto found = std::find_if(scene.materials.begin(), scene.materials.end(),
        [&](const auto& material) { return material.name == name; });
    require(found != scene.materials.end(), "fixture material is missing");
    return *found;
}

void checkBotanicalMaterialDemand() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx::scene;
    using namespace mgfx::math;
    struct Consumer { std::string_view object; std::string_view material; };
    constexpr std::string_view stone = "procedural-botany-planter-stone";
    constexpr std::string_view foliage = "procedural-botany-foliage";
    constexpr std::string_view corolla = "procedural-botany-glow-flower";
    const auto verify = [&](const Scene& scene, const std::vector<Consumer>& expected) {
        require(scene.objects.size() == expected.size(), "botanical fixture must emit its exact consumer manifest");
        std::vector<std::string_view> materialNames;
        for (const auto& consumer : expected) {
            if (std::find(materialNames.begin(), materialNames.end(), consumer.material) == materialNames.end())
                materialNames.push_back(consumer.material);
            const auto material = std::find_if(scene.materials.begin(), scene.materials.end(),
                [&](const auto& m) { return m.name == consumer.material; });
            require(material != scene.materials.end() &&
                        std::count_if(scene.materials.begin(), scene.materials.end(),
                            [&](const auto& m) { return m.name == consumer.material; }) == 1,
                    "each demanded material family must have exactly one shared slot");
            const auto object = std::find_if(scene.objects.begin(), scene.objects.end(),
                [&](const auto& o) { return o.name == "procedural-decorations/" + std::string(consumer.object); });
            require(object != scene.objects.end() &&
                        object->material == std::distance(scene.materials.begin(), material) &&
                        object->mesh >= 0 && static_cast<std::size_t>(object->mesh) < scene.meshes.size() &&
                        !object->instanceTransforms.empty(),
                    "emitted object must reference its expected material and a real mesh/instance batch");
            const auto& mesh = scene.meshes[object->mesh];
            require(!mesh.vertices.empty() && !mesh.indices.empty() &&
                        std::all_of(mesh.indices.begin(), mesh.indices.end(),
                            [&](auto index) { return index < mesh.vertices.size(); }),
                    "botanical fixture mesh indices must address emitted vertices");
        }
        require(scene.materials.size() == materialNames.size(),
                "botanical material table must contain only demanded consumer families");
        for (const auto& material : scene.materials) {
            if (material.name == stone) {
                require(material.baseColorFactor == vec4(0.78f, 0.84f, 0.78f, 1) &&
                            material.metallicFactor == 0.04f && material.roughnessFactor == 0.78f && !material.unlit,
                        "stone material must retain authored factors");
            } else if (material.name == foliage) {
                require(material.baseColorFactor == vec4(0.85f, 0.95f, 0.82f, 1) &&
                            material.metallicFactor == 0.02f && material.roughnessFactor == 0.48f &&
                            material.doubleSided && !material.unlit,
                        "shared foliage material must retain authored factors and flags");
            } else if (material.name == corolla) {
                require(material.baseColorFactor == vec4(0.88f, 0.96f, 1, 1) &&
                            material.metallicFactor == 0.02f && material.roughnessFactor == 0.24f &&
                            material.emissiveFactor == vec3(0.45f, 1.35f, 1.65f) &&
                            material.emissiveStrength == 1 && material.doubleSided && material.unlit,
                        "flower/spore material must retain authored factors and unlit emission");
            }
        }
        checkReferencedTextures(scene);
    };
    const auto sameMesh = [](const MeshData& a, const MeshData& b) {
        return a.name == b.name && a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
            std::equal(a.vertices.begin(), a.vertices.end(), b.vertices.begin(), [](const auto& x, const auto& y) {
                return std::tie(x.position, x.normal, x.uv, x.color, x.tangent, x.joints, x.weights) ==
                       std::tie(y.position, y.normal, y.uv, y.color, y.tangent, y.joints, y.weights);
            });
    };
    for (auto seed : {UINT64_C(17), UINT64_C(42)}) {
        for (unsigned fixture = 0; fixture < 6; ++fixture) {
            ProceduralRoomDecorationConfig cfg;
            cfg.seed = seed;
            cfg.placementSeed = 6789;
            cfg.maxCrystalClusters = cfg.maxBotanyClusters = cfg.maxZenBasinClusters = 0;
            cfg.maxConduitVineSpans = cfg.maxGeodeFractures = cfg.maxToriiLanterns = 0;
            cfg.maxIterativePasses = 2;
            cfg.fernsPerCluster = cfg.flowersPerCluster = 0;
            cfg.maxSporeTendrilClusters = 1;
            cfg.enableCrystals = cfg.enableStructuralOrnaments = false;
            cfg.enableZenGardenStones = cfg.enableZenAlcoveMonoliths = cfg.enableZenTsukubaiBasins = false;
            cfg.enableConduitVines = cfg.enableGeodeFractures = cfg.enableToriiLanterns = false;
            cfg.enableSporeTendrils = cfg.synthesizeBioluminescentLights = false;
            cfg.textureResolution = 16;
            style::SourceAnchorSet anchors;
            const auto anchor = [&](std::string semantic, vec3 position) {
                style::SourceAnchor a;
                a.stableId = 901 + static_cast<std::uint32_t>(anchors.anchors.size());
                a.semantic = std::move(semantic);
                a.position = position;
                a.up = {0, 1, 0};
                a.forward = {0, 0, -1};
                anchors.anchors.push_back(std::move(a));
            };
            std::vector<Consumer> expected;
            if (fixture < 2) { // Lantern-only; then add a dependent spore consumer.
                cfg.maxToriiLanterns = 1;
                cfg.enableToriiLanterns = true;
                anchor("torii.lantern", {6, 3, -4});
                expected = {{"toro-lantern-frames", "procedural-ornament-bronze-bracket"},
                            {"toro-lantern-cores", "procedural-cyber-toro-lantern-core"}};
                if (fixture == 1) {
                    cfg.maxIterativePasses = 3;
                    cfg.enableSporeTendrils = true;
                    expected.push_back({"bioluminescent-spore-tendrils", corolla});
                }
            } else if (fixture == 2) {
                cfg.maxConduitVineSpans = 1;
                cfg.enableConduitVines = true;
                anchor("conduit.vine", {6, 2, -4});
                expected = {{"epiphytic-conduit-vines", foliage}};
            } else {
                cfg.maxBotanyClusters = 1;
                anchor("botany.mount", {-6, 1, -4});
                expected = {{"planter-stones", stone}};
                if (fixture >= 4) {
                    cfg.fernsPerCluster = cfg.flowersPerCluster = 1;
                    expected.insert(expected.end(), {{"fern-rosettes", foliage},
                        {"flower-stems", foliage}, {"flower-corollas", corolla}});
                }
                if (fixture == 5) {
                    cfg.maxZenBasinClusters = cfg.maxZenTsukubaiBasins = 1;
                    cfg.enableZenTsukubaiBasins = true;
                    anchor("zen.basin", {6, 1, 2});
                    expected.insert(expected.end(), {{"tsukubai-basalt-basins", stone},
                        {"tsukubai-plasma-mirrors", "procedural-tsukubai-plasma-mirror"},
                        {"tsukubai-kakehi-conduits", "procedural-tsukubai-kakehi-bamboo"}});
                }
            }
            cfg.generateProceduralTextures = false;
            const auto plain = buildProceduralRoomDecorations({}, mat4(1), {}, &anchors, cfg);
            verify(plain.scene, expected);
            checkTexturePayloads(plain.scene, {});
            cfg.generateProceduralTextures = true;
            const auto textured = buildProceduralRoomDecorations({}, mat4(1), {}, &anchors, cfg);
            verify(textured.scene, expected);
            std::vector<TextureSource> maps;
            if (fixture == 2 || fixture >= 4) {
                const auto textureSeed = ProceduralDojoRng(seed).subSeed("decor.textures");
                maps = {makeBotanyFoliageNormalTexture(16, textureSeed), makeBotanyFoliageMraoTexture(16, textureSeed)};
                const auto& material = textureFixtureMaterial(textured.scene, foliage);
                require(material.normal == 0 && material.metallicRoughness == 1,
                        "foliage must bind its actual normal/MRAO slots without a crystal prefix");
            }
            checkPreparedTextureScene(textured.scene, maps);
            require(plain.scene.meshes.size() == textured.scene.meshes.size() &&
                        std::equal(plain.scene.meshes.begin(), plain.scene.meshes.end(), textured.scene.meshes.begin(), sameMesh),
                    "texture admission must not change botanical prototype geometry");
            for (std::size_t i = 0; i < plain.scene.objects.size(); ++i) {
                const auto& a = plain.scene.objects[i];
                const auto& b = textured.scene.objects[i];
                require(a.name == b.name && a.material == b.material && a.mesh == b.mesh &&
                            a.transform == b.transform && a.instanceTransforms == b.instanceTransforms &&
                            a.instanceTints == b.instanceTints,
                        "texture admission must retain botanical membership, order, placement and tint");
            }
            if (fixture == 5 && seed == 42) {
                ProceduralDojoConfig floor;
                floor.enabledSubParts = ProceduralRoomSubPart::FloorDeck;
                floor.textureResolution = 16;
                auto merged = buildProceduralDojoRoomResult(floor).scene;
                const auto textureOffset = merged.textures.size();
                const auto materialOffset = merged.materials.size();
                const auto meshOffset = merged.meshes.size();
                const auto objectOffset = merged.objects.size();
                require(textureOffset > 0 && materialOffset > 0 && meshOffset > 0 && objectOffset > 0,
                        "append fixture must have real nonzero resource prefixes");
                auto mergedMaps = merged.textures;
                mergedMaps.insert(mergedMaps.end(), maps.begin(), maps.end());
                (void)extendRoomSceneWithDecorations(merged, mat4(1), {}, &anchors, cfg);
                require(merged.materials.size() == materialOffset + textured.scene.materials.size() &&
                            merged.meshes.size() == meshOffset + textured.scene.meshes.size() &&
                            merged.objects.size() == objectOffset + textured.scene.objects.size(),
                        "mixed append must retain the exact demanded resource suffix");
                for (std::size_t i = 0; i < textured.scene.materials.size(); ++i) {
                    auto bindings = materialTextureBindings(textured.scene.materials[i]);
                    for (auto& index : bindings) if (index >= 0) index += static_cast<TextureIndex>(textureOffset);
                    const auto& material = merged.materials[materialOffset + i];
                    require(material.name == textured.scene.materials[i].name && materialTextureBindings(material) == bindings,
                            "append must rebase every retained botanical texture reference");
                }
                for (std::size_t i = 0; i < textured.scene.objects.size(); ++i) {
                    const auto& a = textured.scene.objects[i];
                    const auto& b = merged.objects[objectOffset + i];
                    require(a.name == b.name && b.material == a.material + static_cast<MaterialIndex>(materialOffset) &&
                                b.mesh == a.mesh + static_cast<MeshIndex>(meshOffset) &&
                                a.transform == b.transform && a.instanceTransforms == b.instanceTransforms &&
                                a.instanceTints == b.instanceTints && sameMesh(textured.scene.meshes[a.mesh], merged.meshes[b.mesh]),
                            "append must retain object-to-material/mesh associations and geometry");
                }
                checkPreparedTextureScene(merged, mergedMaps);
            }
        }
    }
}

void checkTextureDemand() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx::scene;

    // Explicit fixture consumers define these manifests; do not ask the
    // production demand helper how many textures its own output should contain.
    ProceduralDojoConfig room;
    room.bayCount = 2;
    room.allowBayArchetypeVariation = false;
    room.hasExteriorBackdrop = false;
    room.enableCeilingOculus = false;
    room.textureResolution = 16;
    room.structuralAnisotropyStrength = 0.4f;
    const auto seed = room.subSeeds.textureSeed;
    const std::vector<TextureSource> shellTextures{
        makeSciFiStructuralNormalTexture(16, seed),
        makeSciFiStructuralMraoTexture(16, seed),
        makeSciFiStructuralAnisotropyTexture(16, seed),
        makeSciFiPanelNormalTexture(16, seed), makeSciFiPanelMraoTexture(16, seed)};
    auto floorTextures = shellTextures;
    floorTextures.push_back(makeSciFiDeckNormalTexture(16, seed));
    floorTextures.push_back(makeSciFiDeckMraoTexture(16, seed));
    auto full = buildProceduralDojoRoomResult(room);
    checkTexturePayloads(full.scene, floorTextures);
    require(textureFixtureMaterial(full.scene, "procedural-zen-raked-sand").normal == kNoTexture,
            "unemitted sand must not acquire textures");

    room.hasFloorDeck = false; // Runtime has an independently owned deck.
    auto shell = buildProceduralDojoRoomResult(room);
    checkTexturePayloads(shell.scene, shellTextures);
    const auto& structural = textureFixtureMaterial(shell.scene, "Mat.002");
    const auto& panel = textureFixtureMaterial(shell.scene, "procedural-wall-fallback");
    require(structural.normal == 0 && structural.metallicRoughness == 1 &&
                structural.anisotropyTex == 2 && panel.normal == 3 && panel.metallicRoughness == 4,
            "shell material bindings must address the intended texture families");
    require(textureFixtureMaterial(shell.scene, "Mat.004").normal == kNoTexture,
            "unemitted floor must not acquire textures");
    checkPreparedTextureScene(shell.scene, shellTextures);

    auto backdrop = room;
    backdrop.hasExteriorBackdrop = true;
    auto backdropTextures = shellTextures;
    backdropTextures.push_back(makeSpaceBackdropEmissiveTexture(16, seed));
    const auto space = buildProceduralDojoRoomResult(backdrop);
    checkTexturePayloads(space.scene, backdropTextures);
    const auto& spaceMaterial = textureFixtureMaterial(space.scene, "outer space wallpapers.001");
    require(spaceMaterial.baseColor == 5 && spaceMaterial.emissive == 5,
            "backdrop must bind its returned shifted color/emissive slot");

    auto zen = room;
    zen.allowBayArchetypeVariation = true;
    zen.alcoveBayProbability = 0.0f;
    zen.zenBasinBayProbability = 1.0f;
    auto sandTextures = shellTextures;
    sandTextures.push_back(makeZenRakedSandNormalTexture(16, seed));
    sandTextures.push_back(makeZenRakedSandMraoTexture(16, seed));
    auto sand = buildProceduralDojoRoomResult(zen);
    checkTexturePayloads(sand.scene, sandTextures);
    checkPreparedTextureScene(sand.scene, sandTextures);
    require(textureFixtureMaterial(sand.scene, "procedural-zen-raked-sand").normal == 5,
            "sand binding must use its shifted returned index");

    // Isolated floor proves absent structural/panel consumers also omit maps.
    auto floorOnly = room;
    floorOnly.hasFloorDeck = true;
    floorOnly.enabledSubParts = ProceduralRoomSubPart::FloorDeck;
    auto floor = buildProceduralDojoRoomResult(floorOnly);
    checkTexturePayloads(floor.scene, {makeSciFiDeckNormalTexture(16, seed),
                                      makeSciFiDeckMraoTexture(16, seed)});
    require(textureFixtureMaterial(floor.scene, "Mat.004").normal == 0,
            "floor binding must not assume preceding structural/panel slots");

    auto disabled = room;
    disabled.generateProceduralTextures = false;
    checkTexturePayloads(buildProceduralDojoRoomResult(disabled).scene, {});
    auto lean = room;
    lean.shadingMode = ProceduralShadingMode::LeanBakedUnlit;
    checkTexturePayloads(buildProceduralDojoRoomResult(lean).scene, {});

    ProceduralRoomDecorationConfig decor;
    decor.textureResolution = 16;
    decor.maxCrystalClusters = decor.maxBotanyClusters = 1;
    decor.maxConduitVineSpans = decor.maxGeodeFractures = 0;
    decor.enableStructuralOrnaments = false;
    decor.maxIterativePasses = 2;
    decor.synthesizeBioluminescentLights = false;
    const auto decorSeed = ProceduralDojoRng(decor.seed).subSeed("decor.textures");
    const std::vector<TextureSource> crystals{
        makeCrystalFacetNormalTexture(16, decorSeed),
        makeCrystalFacetMraoTexture(16, decorSeed),
        makeCrystalIridescenceThicknessTexture(16, decorSeed)};
    const std::vector<TextureSource> foliage{
        makeBotanyFoliageNormalTexture(16, decorSeed),
        makeBotanyFoliageMraoTexture(16, decorSeed)};
    for (unsigned mask = 0; mask < 4; ++mask) {
        decor.enableCrystals = (mask & 1u) != 0;
        decor.enableBotany = (mask & 2u) != 0;
        std::vector<TextureSource> expected;
        if (decor.enableCrystals) expected.insert(expected.end(), crystals.begin(), crystals.end());
        if (decor.enableBotany) expected.insert(expected.end(), foliage.begin(), foliage.end());
        auto built = buildProceduralRoomDecorations({}, mgfx::math::mat4(1), room.toEnvelope(),
                                                    nullptr, decor);
        checkTexturePayloads(built.scene, expected); // Exact 0 / 3 / 2 / 5.
        if (decor.enableCrystals) {
            const auto& material = textureFixtureMaterial(built.scene, "procedural-decoration-crystal");
            require(material.normal == 0 && material.metallicRoughness == 1 &&
                        material.iridescenceTex == 2 && material.iridescenceThicknessTex == 2,
                    "crystal bindings must address the requested triplet");
        }
        if (decor.enableBotany) {
            const auto& material = textureFixtureMaterial(built.scene, "procedural-botany-foliage");
            const int offset = decor.enableCrystals ? 3 : 0;
            require(material.normal == offset && material.metallicRoughness == offset + 1,
                    "foliage-only binding must not assume a crystal prefix");
        }

        // Exercise real append/remap and CPU preparation with a nonzero prefix.
        auto merged = shell.scene;
        (void)extendRoomSceneWithDecorations(merged, mgfx::math::mat4(1), room.toEnvelope(),
                                            nullptr, decor);
        auto mergedExpected = shellTextures;
        mergedExpected.insert(mergedExpected.end(), expected.begin(), expected.end());
        checkTexturePayloads(merged, mergedExpected);
        if (decor.enableCrystals) {
            const auto& material = textureFixtureMaterial(merged, "procedural-decoration-crystal");
            require(material.normal == 5 && material.metallicRoughness == 6 &&
                        material.iridescenceTex == 7 && material.iridescenceThicknessTex == 7,
                    "merge must offset both iridescence bindings and the crystal pair");
        }
        if (decor.enableBotany) {
            const auto& material = textureFixtureMaterial(merged, "procedural-botany-foliage");
            const int offset = decor.enableCrystals ? 8 : 5;
            require(material.normal == offset && material.metallicRoughness == offset + 1,
                    "merge must offset foliage by actual preceding payloads");
        }
        checkPreparedTextureScene(merged, mergedExpected);
    }
    decor.enableCrystals = decor.enableBotany = true;
    decor.generateProceduralTextures = false;
    checkTexturePayloads(buildProceduralRoomDecorations({}, mgfx::math::mat4(1),
                         room.toEnvelope(), nullptr, decor).scene, {});
    decor.generateProceduralTextures = true;
    decor.maxCrystalClusters = decor.maxBotanyClusters = 0;
    checkTexturePayloads(buildProceduralRoomDecorations({}, mgfx::math::mat4(1),
                         room.toEnvelope(), nullptr, decor).scene, {});
    decor.enableCrystals = decor.enableBotany = false;
    decor.enableStructuralOrnaments = true;
    const auto structuralOnly = buildProceduralRoomDecorations({}, mgfx::math::mat4(1),
                                                              room.toEnvelope(), nullptr, decor);
    require(!structuralOnly.scene.objects.empty(), "structural-only fixture must emit geometry");
    checkTexturePayloads(structuralOnly.scene, {});
    decor.enableCrystals = decor.enableBotany = true;
    decor.maxCrystalClusters = decor.maxBotanyClusters = 1;
    const auto completeLean = buildCompleteProceduralDojoRoom(lean, decor);
    require(!completeLean.scene.objects.empty(), "complete lean fixture must emit geometry");
    checkTexturePayloads(completeLean.scene, {});
}

bool sameGeneratedLight(const mgfx::pbr::LightDescriptor& a,
                        const mgfx::pbr::LightDescriptor& b) {
    return a.kind == b.kind && a.positionOrDirection == b.positionOrDirection &&
        a.color == b.color && a.radiance == b.radiance &&
        a.spotDirection == b.spotDirection && a.innerConeRadians == b.innerConeRadians &&
        a.outerConeRadians == b.outerConeRadians && a.rangeMeters == b.rangeMeters &&
        a.falloffExponent == b.falloffExponent && a.rightVector == b.rightVector &&
        a.upVector == b.upVector && a.width == b.width && a.height == b.height &&
        a.isStatic == b.isStatic && a.label == b.label && a.castsShadow == b.castsShadow;
}

void checkOrdinaryDecorationLightEmission() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx;
    const auto envelope = ProceduralDojoConfig{}.toEnvelope();
    style::SourceAnchorSet anchors;
    const auto anchor = [&](std::uint32_t id, const char* semantic, math::vec3 position) {
        style::SourceAnchor value;
        value.stableId = id;
        value.semantic = semantic;
        value.position = position;
        anchors.anchors.push_back(value);
    };
    anchor(110, "crystal.mount", {-6, envelope.floorY + 0.5f, -4});
    anchor(111, "crystal.mount", {-6, envelope.floorY + 0.5f, 1});
    anchor(210, "botany.mount", {6, envelope.floorY, -4});
    anchor(211, "botany.mount", {6, envelope.floorY, 1});

    ProceduralRoomDecorationConfig config;
    config.generateProceduralTextures = false;
    config.enableStructuralOrnaments = false;
    config.enableZenGardenStones = false;
    config.enableZenAlcoveMonoliths = false;
    config.enableZenTsukubaiBasins = false;
    config.enableSporeTendrils = false;
    config.maxConduitVineSpans = config.maxGeodeFractures = config.maxToriiLanterns = 0;
    config.maxCrystalClusters = config.maxBotanyClusters = 2;
    config.shardsPerCluster = config.flowersPerCluster = config.fernsPerCluster = 1;
    config.maxIterativePasses = 2;
    config.maxBioluminescentLights = 16;
    const auto build = [&](const auto& settings) {
        return buildProceduralRoomDecorations({}, math::mat4(1), envelope, &anchors, settings);
    };
    const auto familyCount = [](const auto& built, std::string_view prefix) {
        return std::count_if(built.scene.lights.begin(), built.scene.lights.end(),
            [prefix](const auto& light) { return light.label.starts_with(prefix); });
    };
    const auto hasInstanceNear = [](const auto& built, const char* name, math::vec3 position) {
        for (const auto& object : built.scene.objects) {
            if (object.name != name || object.mesh < 0) continue;
            const auto& mesh = built.scene.meshes.at(static_cast<std::size_t>(object.mesh));
            if (mesh.vertices.empty() || mesh.indices.empty()) continue;
            for (const auto& transform : object.instanceTransforms)
                if (glm::length(math::vec3(transform[3]) - position) < 0.5f) return true;
        }
        return false;
    };
    const auto verifyOrdinaryParents = [&](const auto& built) {
        for (const auto& light : built.scene.lights) {
            const bool crystal = light.label.starts_with("procedural-decor-crystal-glow-");
            const bool botany = light.label.starts_with("procedural-decor-botany-glow-");
            if (!crystal && !botany) continue;
            const auto& mounts = crystal ? built.mounts.crystalMounts : built.mounts.botanyMounts;
            const std::string prefix = crystal ? "procedural-decor-crystal-glow-"
                                               : "procedural-decor-botany-glow-";
            const auto parent = std::find_if(mounts.begin(), mounts.end(), [&](const auto& mount) {
                return light.label == prefix + std::to_string(mount.stableId);
            });
            require(parent != mounts.end(), "ordinary light lost its original parent identity");
            require(hasInstanceNear(built, crystal ? "procedural-decorations/crystal-clusters"
                                                   : "procedural-decorations/flower-corollas",
                                    parent->position),
                    "ordinary light must have registered emitting geometry at the same parent");
            pbr::LightDescriptor expected;
            expected.kind = pbr::LightKind::Point;
            expected.positionOrDirection = parent->position +
                (crystal ? parent->normal * 0.35f : math::vec3(0, 0.45f, 0));
            if (crystal) {
                const auto emission = textureFixtureMaterial(built.scene,
                    "procedural-decoration-crystal").emissiveFactor;
                expected.color = emission / std::max({emission.r, emission.g, emission.b, 0.01f});
            } else expected.color = {0.45f, 0.92f, 1.0f};
            expected.radiance = crystal ? 1.10f : 0.95f;
            expected.rangeMeters = crystal ? 3.6f : 3.2f;
            expected.falloffExponent = 2.0f;
            expected.isStatic = true;
            expected.label = light.label;
            require(sameGeneratedLight(light, expected), "retained ordinary light properties changed");
        }
    };
    const auto active = build(config);
    require(active.mounts.crystalMounts.size() == 2 && active.mounts.botanyMounts.size() == 2 &&
                active.scene.lights.size() == 4,
            "explicit ordinary fixture must emit two crystal and two flower lights");
    const std::array<std::string_view, 4> labels{
        "procedural-decor-crystal-glow-110", "procedural-decor-crystal-glow-111",
        "procedural-decor-botany-glow-210", "procedural-decor-botany-glow-211"};
    for (std::size_t i = 0; i < labels.size(); ++i)
        require(active.scene.lights[i].label == labels[i], "ordinary light discovery/priority order changed");
    verifyOrdinaryParents(active);

    auto disabledCrystals = config;
    disabledCrystals.enableCrystals = false;
    const auto withoutCrystals = build(disabledCrystals);
    require(withoutCrystals.mounts.crystalMounts.size() == 2,
            "disabled-feature regression must retain discovered crystal candidates");
    require(familyCount(withoutCrystals, "procedural-decor-crystal-glow-") == 0,
            "disabled crystals must not synthesize ordinary crystal lights");
    verifyOrdinaryParents(withoutCrystals);
    auto disabledBotany = config;
    disabledBotany.enableBotany = false;
    const auto withoutBotany = build(disabledBotany);
    require(withoutBotany.mounts.botanyMounts.size() == 2,
            "disabled-feature regression must retain discovered botany candidates");
    require(familyCount(withoutBotany, "procedural-decor-botany-glow-") == 0,
            "disabled botany must not synthesize ordinary flower lights");

    // Other luminous geometry must not authorize flowerless ordinary parents.
    anchor(310, "alcove.specimen", {-6, envelope.floorY, 6});
    auto flowerless = config;
    flowerless.flowersPerCluster = 0;
    const auto heroOnlyFlowers = build(flowerless);
    require(heroOnlyFlowers.stats.glowFlowerInstances > 0,
            "flowerless ordinary fixture must retain unrelated hero flowers");
    require(familyCount(heroOnlyFlowers, "procedural-decor-botany-glow-") == 0,
            "hero corollas must not authorize ordinary flower lights");
    verifyOrdinaryParents(heroOnlyFlowers);
    auto passOne = config;
    passOne.maxIterativePasses = 1;
    const auto basal = build(passOne);
    require(basal.stats.fernRosetteInstances > 0 && basal.stats.glowFlowerInstances == 0 &&
                familyCount(basal, "procedural-decor-botany-glow-") == 0,
            "pass-one stones/ferns must not authorize ordinary flower lights");

    // Remove the hero fixture before testing exact ordinary prefixes/caps.
    anchors.anchors.pop_back();
    auto capped = config;
    capped.maxCrystalClusters = capped.maxBotanyClusters = 1;
    const auto prefix = build(capped);
    require(prefix.scene.lights.size() == 2 && prefix.scene.lights[0].label == labels[0] &&
                prefix.scene.lights[1].label == labels[2], "capacity must retain only emitted root prefixes");
    verifyOrdinaryParents(prefix);
    auto sparse = config;
    sparse.featureDensity = 0;
    require(build(sparse).scene.lights.empty(), "zero density must not emit ordinary lights");
    capped.maxCrystalClusters = capped.maxBotanyClusters = 0;
    require(build(capped).scene.lights.empty(), "zero instance capacity must not emit ordinary lights");

    for (unsigned budget = 0; budget <= 4; ++budget) {
        auto limited = config;
        limited.maxBioluminescentLights = budget;
        const auto built = build(limited);
        require(built.scene.lights.size() == budget, "ordinary lights exceeded their existing budget");
        for (std::size_t i = 0; i < budget; ++i)
            require(sameGeneratedLight(built.scene.lights[i], active.scene.lights[i]),
                    "budget must preserve the existing ordered light prefix");
    }
    config.synthesizeBioluminescentLights = false;
    require(build(config).scene.lights.empty(), "synthesis OFF must suppress all decoration lights");
}

void checkAlcoveLightEmission() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx;
    const auto envelope = ProceduralDojoConfig{}.toEnvelope();
    style::SourceAnchorSet anchors;
    for (unsigned i = 0; i < 2; ++i) {
        style::SourceAnchor mount;
        mount.stableId = 310 + i;
        mount.semantic = "alcove.specimen";
        mount.position = {i == 0 ? -6.0f : 6.0f, envelope.floorY, 6};
        anchors.anchors.push_back(mount);
    }
    ProceduralRoomDecorationConfig config;
    config.enableCrystals = config.enableBotany = false;
    config.generateProceduralTextures = false;
    config.enableStructuralOrnaments = false;
    config.enableZenGardenStones = config.enableZenAlcoveMonoliths = false;
    config.enableZenTsukubaiBasins = config.enableSporeTendrils = false;
    config.maxCrystalClusters = config.maxBotanyClusters = 0;
    config.maxGeodeFractures = config.maxConduitVineSpans = config.maxToriiLanterns = 0;
    config.maxBioluminescentLights = 16;
    config.flowersPerCluster = 0; // Hero corollas have their own minimum.
    config.maxIterativePasses = 2;
    const auto build = [&](const auto& settings) {
        return buildProceduralRoomDecorations({}, math::mat4(1), envelope, &anchors, settings);
    };
    const auto absent = build(config);
    require(absent.mounts.alcoveSpecimenMounts.size() == 2 && absent.scene.objects.empty(),
            "disabled alcove fixture must retain discovered mounts without geometry");
    require(absent.scene.lights.empty(), "unemitted alcove specimens must not request decorative glow");

    const auto verify = [&](const auto& built, bool crystals) {
        require(built.scene.lights.size() >= 2, "both supported alcoves must retain their accents");
        math::vec3 emission(0.10f, 0.52f, 0.78f);
        if (crystals) emission = textureFixtureMaterial(built.scene,
            "procedural-decoration-crystal").emissiveFactor;
        const auto color = emission / std::max({emission.r, emission.g, emission.b, 0.01f});
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& mount = anchors.anchors[i];
            bool registered = false;
            for (const auto& object : built.scene.objects) {
                if (object.name != (crystals ? "procedural-decorations/crystal-clusters"
                                            : "procedural-decorations/flower-corollas")) continue;
                const auto& mesh = built.scene.meshes.at(static_cast<std::size_t>(object.mesh));
                require(!mesh.vertices.empty() && !mesh.indices.empty(), "alcove emitter must be drawable");
                for (const auto& transform : object.instanceTransforms)
                    registered |= glm::length(math::vec3(transform[3]) - mount.position) < 0.6f;
            }
            require(registered, "alcove light requires registered emitters at its own parent");
            pbr::LightDescriptor expected;
            expected.kind = pbr::LightKind::Point;
            expected.positionOrDirection = mount.position + mount.up * 0.55f;
            expected.color = glm::mix(color, math::vec3(0.45f, 0.92f, 1.0f), 0.40f);
            expected.radiance = 1.45f;
            expected.rangeMeters = 4.2f;
            expected.falloffExponent = 2;
            expected.isStatic = true;
            expected.label = "procedural-decor-alcove-glow-" + std::to_string(mount.stableId);
            require(sameGeneratedLight(built.scene.lights[i], expected),
                    "retained alcove descriptor or discovery priority changed");
        }
    };
    for (unsigned mask = 1; mask < 4; ++mask) {
        auto supported = config;
        supported.enableCrystals = (mask & 1u) != 0;
        supported.enableBotany = (mask & 2u) != 0;
        const auto built = build(supported);
        require(built.scene.lights.size() == 2, "each supported alcove must emit exactly one glow");
        verify(built, supported.enableCrystals);
    }
    auto basal = config;
    basal.enableBotany = true;
    basal.maxIterativePasses = 1;
    const auto stones = build(basal);
    require(!stones.scene.objects.empty() && stones.stats.glowFlowerInstances == 0 &&
                stones.scene.lights.empty(), "bare alcove stones/ferns must not authorize decorative glow");

    config.enableCrystals = config.enableBotany = true;
    config.enableZenAlcoveMonoliths = config.enableZenTsukubaiBasins = true;
    const auto variants = build(config);
    require(variants.stats.zenMonolithInstances > 0 && variants.stats.zenTsukubaiInstances > 0,
            "variant fixture must emit both monolith and Tsukubai treatments");
    verify(variants, true);
    // Ordinary children precede alcove children; exercise the nonzero offset.
    style::SourceAnchor ordinary;
    ordinary.stableId = 210;
    ordinary.semantic = "botany.mount";
    ordinary.position = {6, envelope.floorY, -4};
    anchors.anchors.push_back(ordinary);
    config.maxBotanyClusters = 1;
    auto botanical = config;
    botanical.enableCrystals = false;
    botanical.flowersPerCluster = 1;
    const auto mixed = build(botanical);
    require(mixed.scene.lights.size() == 3 &&
                mixed.scene.lights[2].label == "procedural-decor-botany-glow-210",
            "alcove accents must retain priority over ordinary botany");
    verify(mixed, false);
    for (unsigned budget = 0; budget <= 3; ++budget) {
        auto limited = botanical;
        limited.maxBioluminescentLights = budget;
        const auto built = build(limited);
        require(built.scene.lights.size() == budget, "alcove selection exceeded the existing budget");
        for (std::size_t i = 0; i < budget; ++i)
            require(sameGeneratedLight(built.scene.lights[i], mixed.scene.lights[i]),
                    "budget must preserve the exact existing light prefix");
    }
    auto sparse = config;
    sparse.featureDensity = 0;
    require(build(sparse).scene.lights.empty(), "zero density must not request alcove lights");
    config.synthesizeBioluminescentLights = false;
    require(build(config).scene.lights.empty(), "synthesis OFF must withdraw alcove accents");
}

void checkGeneratedLightPacking() {
    using namespace mdojo::procedural;
    using namespace mgfx::pbr;
    const std::string uri = "procedural://dojo-room?seed=42&style=zen-temple&perf=high&mode=lean";
    const auto active = buildProceduralDojoRoomResult(parseProceduralDojoUri(uri));
    auto dark = buildProceduralDojoRoomResult(parseProceduralDojoUri(
        uri + "&luminaireEmission=0&accentEmission=0"));
    const auto original = dark.scene.lights;
    require(!original.empty() && original.size() == active.scene.lights.size(),
            "generated fixtures need matching light lists");

    auto darkProfile = mdojo::dojoVisualProfile();
    auto activeProfile = mdojo::dojoVisualProfile();
    mdojo::applyProceduralLightPolicy(darkProfile, dark.scene.lights);
    mdojo::applyProceduralLightPolicy(activeProfile, active.scene.lights);
    require(darkProfile.accentLights.size() == activeProfile.accentLights.size(),
            "emission must not change selected light slots");
    bool sawLuminaire = false;
    bool sawWarning = false;
    for (std::size_t i = 0; i < darkProfile.accentLights.size(); ++i) {
        const auto& off = darkProfile.accentLights[i];
        const auto& on = activeProfile.accentLights[i];
        require(off.label == on.label, "generated selected light order changed");
        const bool luminaire = off.label.starts_with("procedural-luminaire-");
        const bool warning = off.label.starts_with("procedural-warning-beacon-");
        if (luminaire || warning) {
            require(off.kind == LightKind::None && on.kind != LightKind::None &&
                        on.radiance > 0.0f && glm::length(on.color) > 0.0f,
                    "zero-output light or active control was incorrectly selected");
            sawLuminaire |= luminaire;
            sawWarning |= warning;
        }
    }
    require(sawLuminaire && sawWarning, "fixture must select both generated light types");
    for (std::size_t i = 0; i < original.size(); ++i)
        require(sameGeneratedLight(dark.scene.lights[i], original[i]),
                "policy mutated generated light descriptors");

    // Test glue copies by index, as Engine::setLights(span) does; this does not
    // exercise Engine publication or its native buffers.
    LightSourceRegistry registry{};
    std::size_t count = 0;
    for (const auto& entry : darkProfile.lights) registry.slots[count++] = entry;
    for (const auto& entry : darkProfile.accentLights) registry.slots[count++] = entry;
    const std::size_t shadowSlot = count++;
    registry.slots[shadowSlot].kind = LightKind::Spot;
    registry.slots[shadowSlot].castsShadow = true;
    registry.slots[shadowSlot].positionOrDirection = {0.0f, 5.0f, 0.0f};
    registry.slots[shadowSlot].spotDirection = {0.0f, -1.0f, 0.0f};
    const std::size_t laterSlot = count++;
    registry.slots[laterSlot].kind = LightKind::Point;
    registry.slots[laterSlot].radiance = 3.0f;
    require(registry.occupiedSpan() == count, "sparse registry lost its high-water slot");
    std::vector<GPULightBlock> packed(count + 1);
    packed[count].positionKind.w = 123.0f;
    registry.packSpanInto(packed, static_cast<std::uint32_t>(count));
    for (std::size_t i = 0; i < count; ++i)
        require(packed[i].positionKind.w == static_cast<float>(registry.slots[i].kind),
                "packed light kind moved to a different slot");
    require(packed[count].positionKind.w == 123.0f, "packing touched the tail");
    std::array<mgfx::math::mat4, kMaxShadowedLights> matrices{};
    const auto tiles = assignShadowAtlasTilesPack(registry, static_cast<std::uint32_t>(count),
        25.0f, 15.0f, 0.1f, 50.0f, matrices, packed.data());
    require(tiles == 1 && packed[shadowSlot].areaUp.w == 0.0f &&
                packed[laterSlot].areaUp.w == kInvalidShadowAtlasIndexF,
            "shadow tile must remain attached to the original claimant slot");
}

void checkThemeAllocationFailure() {
    using namespace mdojo::procedural;
    static_assert(!noexcept(std::declval<ProceduralDojoConfig&>().applyThemePreset(
        ProceduralThemePreset::Hangar)));
    static_assert(!noexcept(applyPerformanceTierAndDensity(
        std::declval<ProceduralDojoConfig&>(), std::declval<ProceduralRoomDecorationConfig&>(),
        ProceduralPerformanceTier::Med, 1.0f, ProceduralThemePreset::Hangar)));

    for (const bool useResolver : {false, true}) {
        ProceduralDojoConfig room;
        room.seedLabel = std::string(256, 'x'); // Force allocation for the prefix.
        const std::string originalLabel = room.seedLabel;
        const auto originalProfile = room.archProfile;
        ProceduralRoomDecorationConfig decorations;
        bool failed = false;
        try {
            struct RejectAllocations {
                RejectAllocations() { rejectThemeAllocations = true; }
                ~RejectAllocations() { rejectThemeAllocations = false; }
            } guard;
            if (useResolver) {
                applyPerformanceTierAndDensity(room, decorations, ProceduralPerformanceTier::Med,
                                               1.0f, ProceduralThemePreset::Hangar);
            } else {
                room.applyThemePreset(ProceduralThemePreset::Hangar);
            }
        } catch (const std::bad_alloc&) {
            failed = true;
        }
        require(failed && room.seedLabel == originalLabel &&
                    room.themePreset == ProceduralThemePreset::Auto &&
                    room.archProfile == originalProfile &&
                    decorations.themePreset == ProceduralThemePreset::Auto,
                "theme allocation failure must propagate without publishing partial state");
    }
}

void checkDecorationPassBudget() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using Tier = ProceduralPerformanceTier;
    for (const auto& [tier, cap] : {
             std::pair{Tier::Low, 1u}, std::pair{Tier::Med, 2u}, std::pair{Tier::High, 3u}}) {
        for (unsigned request : {0u, 1u, 2u, 3u, 99u, 4294967295u}) {
            auto room = parseProceduralDojoUri("procedural://dojo-room?decorPasses=" + std::to_string(request));
            ProceduralRoomDecorationConfig decor;
            applyPerformanceTierAndDensity(room, decor, tier, 1.0f);
            require(decor.maxIterativePasses == std::min(request, cap),
                    "decorPasses must cap decoration passes without enlarging tier budgets");
        }
    }
    for (const char* invalid : {"", "-1", "+1", "1.5", "nan", "1x", "4294967296"}) {
        auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?decorPasses=") + invalid);
        ProceduralRoomDecorationConfig decor;
        applyPerformanceTierAndDensity(room, decor, Tier::High, 1.0f);
        require(decor.maxIterativePasses == 3, "malformed pass budget must preserve the tier default");
    }
    for (const auto& [options, expected] : {
             std::pair{"decorPasses=0&decorPasses=2", 2u},
             std::pair{"decorPasses=2&decorPasses=0", 0u},
             std::pair{"decorPasses=1&decorPasses=bad", 1u},
             std::pair{"decorPasses=1&decorPasses=", 1u},
             std::pair{"decorPasses=1&perf=high", 1u},
             std::pair{"perf=high&decorPasses=1", 1u}}) {
        auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?") + options);
        ProceduralRoomDecorationConfig decor;
        applyPerformanceTierAndDensity(room, decor, Tier::High, 1.0f);
        require(decor.maxIterativePasses == expected, "pass budget duplicate/ordering semantics changed");
    }
    for (unsigned request : {0u, 2u}) {
        auto room = parseProceduralDojoUri("procedural://dojo-room?decorPasses=" + std::to_string(request));
        ProceduralRoomDecorationConfig decor;
        (void)resolveProceduralRoomRuntimePolicy(room, decor, Room01sContent::Reference, 0);
        require(decor.maxIterativePasses == std::min(request, 1u), "runtime Low must bound decoration depth");
        applyPerformanceTierAndDensity(room, decor, Tier::High, 1.0f);
        require(decor.maxIterativePasses == request, "pass intent must survive repeated tier resolution");
    }

    const auto sameGeometry = [](const auto& a, const auto& b) {
        require(a.meshes.size() == b.meshes.size() && a.materials.size() == b.materials.size() &&
                    a.objects.size() == b.objects.size() && a.textures.size() == b.textures.size(),
                "decoration omission must retain the complete primary room resource set");
        for (std::size_t i = 0; i < a.meshes.size(); ++i) {
            const auto& x = a.meshes[i]; const auto& y = b.meshes[i];
            require(x.name == y.name && x.indices == y.indices && x.vertices.size() == y.vertices.size(),
                    "pass budget changed primary indexed geometry");
            for (std::size_t v = 0; v < x.vertices.size(); ++v) {
                const auto& p = x.vertices[v]; const auto& q = y.vertices[v];
                require(p.position == q.position && p.normal == q.normal && p.uv == q.uv &&
                            p.color == q.color && p.tangent == q.tangent && p.joints == q.joints && p.weights == q.weights,
                        "pass budget changed primary vertex values");
            }
        }
        for (std::size_t i = 0; i < a.objects.size(); ++i) {
            const auto& x = a.objects[i]; const auto& y = b.objects[i];
            require(x.name == y.name && x.mesh == y.mesh && x.material == y.material &&
                        x.transform == y.transform && x.instanceTransforms == y.instanceTransforms &&
                        x.instanceTints == y.instanceTints && x.castShadows == y.castShadows,
                    "pass budget changed primary draw identity/placement");
        }
    };
    const std::string base = "procedural://dojo-room?seed=42&style=zen-temple&perf=high&mode=lean&bays=2";
    const auto baseline = buildCompleteProceduralDojoRoomFromUri(base);
    const auto explicitFull = buildCompleteProceduralDojoRoomFromUri(base + "&decorPasses=3");
    sameGeometry(baseline.scene, explicitFull.scene);
    const auto primary = buildProceduralDojoRoomResult(baseline.roomConfig);
    const auto empty = buildCompleteProceduralDojoRoomFromUri(base + "&decorPasses=0");
    sameGeometry(primary.scene, empty.scene);
    require(!empty.scene.objects.empty() && empty.decorationStats.activeIterativePasses == 0 &&
                empty.decorationStats.totalSubmittedTriangles == 0 &&
                empty.decorationStats.emittedBioluminescentLights == 0 &&
                empty.scene.lights.size() == primary.scene.lights.size(),
            "zero decoration passes must omit detail while retaining the lit primary room");
    for (std::size_t i = 0; i < empty.scene.lights.size(); ++i)
        require(sameGeneratedLight(empty.scene.lights[i], primary.scene.lights[i]),
                "decoration omission retuned primary lights");
    const auto simple = buildCompleteProceduralDojoRoomFromUri(base + "&decorPasses=1");
    require(simple.decorationStats.activeIterativePasses == 1 &&
                simple.decorationStats.totalSubmittedTriangles > 0 &&
                simple.decorationStats.totalSubmittedTriangles < baseline.decorationStats.totalSubmittedTriangles,
            "one pass must retain basic decoration and omit higher-layer geometry");

    const auto textured = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&perf=med&bays=2&decorPasses=0");
    const auto texturedPrimary = buildProceduralDojoRoomResult(textured.roomConfig);
    require(!texturedPrimary.scene.textures.empty(), "PBR omission fixture needs primary textures");
    sameGeometry(textured.scene, texturedPrimary.scene);
    checkTexturePayloads(textured.scene, texturedPrimary.scene.textures);

    auto runtime = parseProceduralDojoUri(base + "&decorPasses=0");
    ProceduralRoomDecorationConfig decor;
    (void)resolveProceduralRoomRuntimePolicy(runtime, decor, Room01sContent::Reference, 64u << 20);
    auto room = buildProceduralDojoRoomResult(runtime);
    const auto lights = room.scene.lights;
    unsigned adoptions = 0;
    auto publication = prepareProceduralRoomPublication(std::move(room), [&](const auto& built) {
        return buildProceduralRoomDecorations(built.scene, mgfx::math::mat4(1.0f), built.envelope,
                                             &built.sourceAnchors, decor);
    }, [&](mgfx::scene::Scene scene) {
        require(!scene.objects.empty(), "zero-demand detail must not reach adoption");
        return ++adoptions;
    });
    require(adoptions == 1 && !publication.decorations && publication.lights.size() == lights.size(),
            "runtime publication must adopt only the primary room when decoration passes are zero");
    decor.generateProceduralTextures = true; // Zero must suppress synthesis even when textures are permitted.
    const auto skipped = buildProceduralRoomDecorations(primary.scene, mgfx::math::mat4(1.0f), primary.envelope,
                                                       &primary.sourceAnchors, decor);
    require(skipped.scene.meshes.empty() && skipped.scene.materials.empty() && skipped.scene.textures.empty() &&
                skipped.scene.objects.empty() && skipped.scene.lights.empty() &&
                skipped.mounts.crystalMounts.empty() && skipped.mounts.alcoveSpecimenMounts.empty() &&
                skipped.stats.probedSurfaceHits == 0 && skipped.stats.activeIterativePasses == 0,
            "zero pass budget must return before mount discovery or resource synthesis");
}

void checkNurseBoulderCrownPlacement() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx::math;
    style::SourceAnchorSet anchors;
    for (std::uint32_t i = 0; i < 4; ++i) {
        style::SourceAnchor anchor;
        anchor.stableId = 901 + i;
        anchor.semantic = i < 2 ? "botany.mount" : "alcove.specimen";
        anchor.position = {i % 2 == 0 ? -6.0f : 6.0f, 1.2f, i < 2 ? -4.0f : 2.0f};
        anchor.up = i % 2 == 0 ? vec3(0, 1, 0) : glm::normalize(vec3(1, 1, 0));
        anchor.forward = {0, 0, -1};
        anchors.anchors.push_back(anchor);
    }
    ProceduralRoomDecorationConfig config;
    config.maxBotanyClusters = 2;
    config.fernsPerCluster = config.flowersPerCluster = 1;
    config.maxCrystalClusters = config.maxZenBasinClusters = 0;
    config.maxConduitVineSpans = config.maxGeodeFractures = config.maxToriiLanterns = 0;
    config.enableCrystals = config.enableStructuralOrnaments = false;
    config.enableZenGardenStones = config.enableZenAlcoveMonoliths = config.enableZenTsukubaiBasins = false;
    config.enableConduitVines = config.enableGeodeFractures = false;
    config.enableToriiLanterns = config.enableSporeTendrils = false;
    config.generateProceduralTextures = config.synthesizeBioluminescentLights = false;
    const auto build = [&](const auto& cfg) {
        return buildProceduralRoomDecorations({}, mat4(1), {}, &anchors, cfg);
    };
    const auto stoneObject = [](const auto& built) -> const mgfx::scene::SceneObject& {
        const auto found = std::find_if(built.scene.objects.begin(), built.scene.objects.end(),
            [](const auto& object) { return object.name == "procedural-decorations/planter-stones"; });
        require(found != built.scene.objects.end(), "crown fixture must emit registered nurse boulders");
        return *found;
    };
    for (auto seed : {UINT64_C(17), UINT64_C(42)}) {
        config.seed = seed;
        for (auto placementSeed : {UINT64_C(0), UINT64_C(6789)}) {
            config.placementSeed = placementSeed;
            config.maxIterativePasses = 2;
            const auto built = build(config);
            const auto& stone = stoneObject(built);
            const auto& children = built.mounts.pass2EpiphyteMounts;
            require(built.mounts.botanyMounts.size() == 2 && built.mounts.alcoveSpecimenMounts.size() == 2 &&
                        children.size() == 4 && stone.instanceTransforms.size() == children.size() &&
                        built.stats.planterStoneInstances == children.size(),
                    "crown fixture must cover ordinary and hero parent/child prefixes");
            const auto& mesh = built.scene.meshes.at(stone.mesh);
            require(!mesh.vertices.empty(), "crown oracle requires emitted mesh geometry");
            // The central cap apex is the highest actual vertex, not a copy of
            // the production attachment helper or the original discovery mount.
            const auto apex = std::max_element(mesh.vertices.begin(), mesh.vertices.end(),
                [](const auto& a, const auto& b) { return a.position.y < b.position.y; });
            const vec3 crown(apex->position);
            require(glm::length(crown - vec3(0, 0.23f, 0)) < 1e-6f,
                    "nurse-boulder prototype must retain its original central crown geometry");
            for (std::size_t i = 0; i < children.size(); ++i) {
                const auto& root = i < 2 ? built.mounts.botanyMounts[i]
                                        : built.mounts.alcoveSpecimenMounts[i - 2];
                const auto& instance = stone.instanceTransforms[i];
                const vec3 expected(stone.transform * instance * vec4(crown, 1));
                require(glm::length(children[i].position - expected) < 1e-5f,
                        "nurse-boulder child must follow the transformed emitted crown vertex");
                require(children[i].stableId == 1201 + i && children[i].passTier == 2 &&
                            children[i].isSpecimenAlcove == (i >= 2) &&
                            children[i].normal == root.normal && children[i].tangent == root.tangent,
                        "crown attachment must preserve child identity, order and orientation policy");
                const float sx = glm::length(vec3(instance[0]));
                const float sy = glm::length(vec3(instance[1]));
                require(i < 2 ? (sx >= 0.88f && sx <= 1.18f && sy >= 0.85f && sy <= 1.15f)
                              : (sx >= 0.62f && sx <= 0.78f && sy >= 0.95f && sy <= 1.18f),
                        "ordinary and hero boulders must retain their placement scale envelopes");
            }
            // Cascade depth must not change the parent prototype or placement.
            auto passOne = config;
            passOne.maxIterativePasses = 1;
            const auto shallow = build(passOne);
            const auto& shallowStone = stoneObject(shallow);
            const auto& shallowMesh = shallow.scene.meshes.at(shallowStone.mesh);
            require(stone.transform == shallowStone.transform &&
                        stone.instanceTransforms == shallowStone.instanceTransforms &&
                        stone.instanceTints == shallowStone.instanceTints && mesh.indices == shallowMesh.indices &&
                        mesh.vertices.size() == shallowMesh.vertices.size() &&
                        std::equal(mesh.vertices.begin(), mesh.vertices.end(), shallowMesh.vertices.begin(),
                            [](const auto& a, const auto& b) {
                                return std::tie(a.position, a.normal, a.uv, a.color, a.tangent, a.joints, a.weights) ==
                                       std::tie(b.position, b.normal, b.uv, b.color, b.tangent, b.joints, b.weights);
                            }),
                    "crown attachment must not vary parent geometry or placement across cascade depth");
            auto omitted = config;
            omitted.enableBotany = false;
            const auto absent = build(omitted);
            require(absent.stats.planterStoneInstances == 0 && absent.mounts.pass2EpiphyteMounts.empty(),
                    "omitted nurse-boulder parents must not emit dependent children");
        }
    }
}

void checkDependentAttachmentPlacement() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx::math;
    // Independent uint64 FNV/SplitMix calculation plus the original shape
    // equations pin these landmarks; no production attachment helper is called.
    struct ShapeReference { std::uint64_t seed; vec3 vineMidpoint; float finialY; };
    const std::array references{
        ShapeReference{17, {-0.0845447183f, -0.2649305165f, 0}, 0.6696167588f},
        ShapeReference{42, {-0.0782082751f, -0.2270723134f, 0}, 0.6598905921f}};
    const auto sameMesh = [](const auto& a, const auto& b) {
        return a.name == b.name && a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
            std::equal(a.vertices.begin(), a.vertices.end(), b.vertices.begin(), [](const auto& x, const auto& y) {
                return std::tie(x.position, x.normal, x.uv, x.color, x.tangent, x.joints, x.weights) ==
                       std::tie(y.position, y.normal, y.uv, y.color, y.tangent, y.joints, y.weights);
            });
    };
    for (bool lantern : {false, true}) {
        const std::string_view parentName = lantern ? "procedural-decorations/toro-lantern-frames"
                                                   : "procedural-decorations/epiphytic-conduit-vines";
        const auto findObject = [](const auto& built, std::string_view name) {
            return std::find_if(built.scene.objects.begin(), built.scene.objects.end(),
                [&](const auto& object) { return object.name == name; });
        };
        style::SourceAnchorSet anchors;
        for (std::uint32_t i = 0; i < 2; ++i) {
            style::SourceAnchor a;
            a.stableId = 901 + i;
            a.semantic = lantern ? "torii.lantern" : "conduit.vine";
            a.position = {i == 0 ? -6.0f : 6.0f, 3.2f, i == 0 ? -4.0f : 2.0f};
            const float upY = lantern ? -1.0f : 1.0f;
            a.up = i == 0 ? vec3(0, upY, 0) : glm::normalize(vec3(1, upY, 0));
            a.forward = {0, 0, -1};
            anchors.anchors.push_back(a);
        }
        ProceduralRoomDecorationConfig cfg;
        cfg.maxCrystalClusters = cfg.maxBotanyClusters = cfg.maxZenBasinClusters = 0;
        cfg.maxGeodeFractures = 0;
        cfg.maxConduitVineSpans = lantern ? 0 : 2;
        cfg.maxToriiLanterns = lantern ? 2 : 0;
        cfg.maxSporeTendrilClusters = 2;
        cfg.maxIterativePasses = 3;
        cfg.enableCrystals = cfg.enableStructuralOrnaments = false;
        cfg.enableZenGardenStones = cfg.enableZenAlcoveMonoliths = cfg.enableZenTsukubaiBasins = false;
        cfg.enableGeodeFractures = false;
        cfg.enableConduitVines = !lantern;
        cfg.enableToriiLanterns = lantern;
        cfg.generateProceduralTextures = cfg.synthesizeBioluminescentLights = false;
        const auto build = [&](const auto& config) {
            return buildProceduralRoomDecorations({}, mat4(1), {}, &anchors, config);
        };
        bool sawNonuniformScale = false;
        bool sawPlacementChange = false;
        mat4 firstPlacement(1);
        for (const auto& reference : references) {
            cfg.seed = reference.seed;
            for (auto placement : {UINT64_C(0), UINT64_C(42), UINT64_C(6789)}) {
                cfg.placementSeed = placement;
                const auto full = build(cfg);
                const auto parent = findObject(full, parentName);
                require(parent != full.scene.objects.end() && parent->instanceTransforms.size() == 2 &&
                            full.mounts.pass3MicroMounts.size() == 2 && full.stats.sporeTendrilInstances == 2 &&
                            (lantern ? full.stats.toriiLanternInstances : full.stats.conduitVineInstances) == 2,
                        "attachment fixture must contain two registered parents and dependent children");
                const auto& mesh = full.scene.meshes.at(parent->mesh);
                require(!mesh.vertices.empty(), "attachment oracle needs actual emitted parent geometry");
                vec3 localAnchor(0);
                if (lantern) {
                    const auto tip = std::max_element(mesh.vertices.begin(), mesh.vertices.end(),
                        [](const auto& a, const auto& b) { return a.position.y < b.position.y; });
                    localAnchor = vec3(tip->position);
                    require(glm::length(localAnchor - vec3(0, reference.finialY, 0)) < 2e-6f,
                            "lantern frame must retain its pinned seeded finial geometry");
                } else {
                    // Main-stem vertices at longitudinal UV=0.5 form two equal
                    // pentagonal sections, one for each adjacent segment. Their
                    // uniformly repeated vertices average to the centerline.
                    // Leaf colors and secondary-drop UVs exclude those meshes.
                    std::size_t count = 0;
                    for (const auto& vertex : mesh.vertices) {
                        if (vertex.uv.y == 0.5f &&
                            glm::length(vertex.color - vec4(0.18f, 0.46f, 0.21f, 1)) < 1e-6f) {
                            localAnchor += vec3(vertex.position);
                            ++count;
                        }
                    }
                    require(count == 30, "vine oracle must find both complete indexed midpoint sections");
                    localAnchor /= static_cast<float>(count);
                    require(glm::length(localAnchor - reference.vineMidpoint) < 2e-6f,
                            "vine mesh must retain its pinned seeded midpoint geometry");
                }
                const auto spores = findObject(full, "procedural-decorations/bioluminescent-spore-tendrils");
                require(spores != full.scene.objects.end() && spores->instanceTransforms.size() == 2,
                        "dependent mounts must reach the emitted spore instance batch");
                const auto& roots = lantern ? full.mounts.toriiLanternMounts : full.mounts.conduitVineMounts;
                require(roots.size() == 2, "fixture must retain both explicit source roots");
                for (std::size_t i = 0; i < 2; ++i) {
                    const auto& instance = parent->instanceTransforms[i];
                    const auto& child = full.mounts.pass3MicroMounts[i];
                    const vec3 expected(parent->transform * instance * vec4(localAnchor, 1));
                    require(glm::length(child.position - expected) < 1e-5f,
                            "dependent child must follow its transformed emitted parent landmark");
                    require(child.stableId == (lantern ? 2800u : 2500u) + i && child.passTier == 3 &&
                                child.normal == vec3(0, -1, 0) && child.tangent == roots[i].tangent,
                            "dependent children must retain stable prefix identity and gravity orientation");
                    const mat4 sporeWorld = spores->transform * spores->instanceTransforms[i];
                    require(glm::length(vec3(sporeWorld * vec4(0, 0, 0, 1)) - expected) < 1e-5f &&
                                glm::length(glm::normalize(vec3(sporeWorld[1])) - vec3(0, -1, 0)) < 1e-6f,
                            "emitted spore origin/orientation must consume the admitted child mount");
                    if (!lantern && std::abs(glm::length(vec3(instance[1])) - glm::length(vec3(instance[2]))) > 1e-3f)
                        sawNonuniformScale = true;
                }
                if (reference.seed == 17 && placement == 0) firstPlacement = parent->instanceTransforms[0];
                if (reference.seed == 17 && placement != 0 && parent->instanceTransforms[0] != firstPlacement)
                    sawPlacementChange = true;
                const auto requireSameParent = [&](const auto& candidate) {
                    const auto other = findObject(candidate, parentName);
                    require(other != candidate.scene.objects.end() && parent->transform == other->transform &&
                                parent->instanceTransforms == other->instanceTransforms &&
                                parent->instanceTints == other->instanceTints &&
                                sameMesh(mesh, candidate.scene.meshes.at(other->mesh)),
                            "child omission/budget must not change parent prototype, placement or tint");
                };
                for (std::uint32_t budget : {0u, 1u}) {
                    auto limited = cfg;
                    limited.maxSporeTendrilClusters = budget;
                    const auto capped = build(limited);
                    requireSameParent(capped);
                    require(capped.mounts.pass3MicroMounts.size() == budget && capped.stats.sporeTendrilInstances == budget,
                            "dependent child count must honor the exact spore cap");
                    for (std::size_t i = 0; i < budget; ++i) {
                        const auto& a = full.mounts.pass3MicroMounts[i];
                        const auto& b = capped.mounts.pass3MicroMounts[i];
                        require(a.stableId == b.stableId && a.position == b.position &&
                                    a.normal == b.normal && a.tangent == b.tangent && a.passTier == b.passTier,
                                "spore caps must retain the exact child prefix");
                    }
                }
                if (reference.seed == 17 && placement == 0) {
                    for (unsigned omission = 0; omission < 6; ++omission) {
                        auto omitted = cfg;
                        if (omission == 0) omitted.enableSporeTendrils = false;
                        if (omission == 1) omitted.maxIterativePasses = 2;
                        if (omission == 2) {
                            omitted.maxConduitVineSpans = omitted.maxToriiLanterns = 0;
                        }
                        if (omission == 3) omitted.enableConduitVines = omitted.enableToriiLanterns = false;
                        if (omission == 4) omitted.enableBotany = false;
                        if (omission == 5) omitted.featureDensity = 0;
                        const auto absent = build(omitted);
                        require(absent.mounts.pass3MicroMounts.empty() && absent.stats.sporeTendrilInstances == 0 &&
                                    findObject(absent, "procedural-decorations/bioluminescent-spore-tendrils") == absent.scene.objects.end(),
                                "omitted parents/pass/children must not authorize dependent spore output");
                        if (omission < 2) requireSameParent(absent);
                        else require(findObject(absent, parentName) == absent.scene.objects.end(),
                                     "parent omission fixture must actually omit the registered parent");
                    }
                }
            }
        }
        require(sawPlacementChange && (lantern || sawNonuniformScale),
                "attachment fixtures must exercise varied placement and nonuniform vine scales");
    }
}

void checkLanternLightPlacement() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using namespace mgfx::math;
    style::SourceAnchorSet anchors;
    for (std::uint32_t i = 0; i < 2; ++i) {
        style::SourceAnchor anchor;
        anchor.stableId = 901 + i;
        anchor.semantic = "torii.lantern";
        anchor.position = {i == 0 ? -6.0f : 6.0f, 3.2f, i == 0 ? -4.0f : 2.0f};
        anchor.up = i == 0 ? vec3(0, -1, 0) : glm::normalize(vec3(1, -1, 0));
        anchor.forward = {0, 0, -1};
        anchors.anchors.push_back(anchor);
    }
    ProceduralRoomDecorationConfig config;
    config.seed = 42;
    config.maxCrystalClusters = config.maxBotanyClusters = config.maxZenBasinClusters = 0;
    config.maxConduitVineSpans = config.maxGeodeFractures = 0;
    config.maxToriiLanterns = 2;
    config.maxSporeTendrilClusters = 2;
    config.maxIterativePasses = 3;
    config.maxBioluminescentLights = 2;
    config.enableCrystals = config.enableStructuralOrnaments = false;
    config.enableZenGardenStones = config.enableZenAlcoveMonoliths = config.enableZenTsukubaiBasins = false;
    config.enableGeodeFractures = config.enableConduitVines = false;
    config.generateProceduralTextures = false;
    const auto build = [&](const auto& cfg) {
        return buildProceduralRoomDecorations({}, mat4(1), {}, &anchors, cfg);
    };
    const auto verify = [&](const auto& built, std::size_t expectedLights) {
        require(built.stats.toriiLanternInstances == 2 && built.stats.sporeTendrilInstances == 2 &&
                    built.scene.objects.size() >= 3 && built.scene.lights.size() == expectedLights &&
                    built.stats.emittedBioluminescentLights == expectedLights,
                "lantern fixture must retain both cores, later child publication and the exact light cap");
        const auto core = std::find_if(built.scene.objects.begin(), built.scene.objects.end(),
            [](const auto& object) { return object.name == "procedural-decorations/toro-lantern-cores"; });
        require(core != built.scene.objects.end() && core->instanceTransforms.size() == 2,
                "lantern fixture must retain the actual registered core instances");
        const auto& mesh = built.scene.meshes.at(core->mesh);
        require(!mesh.vertices.empty(), "lantern core must have real luminous geometry");
        vec3 minimum(mesh.vertices.front().position), maximum(minimum);
        for (const auto& vertex : mesh.vertices) {
            minimum = glm::min(minimum, vertex.position);
            maximum = glm::max(maximum, vertex.position);
        }
        // Derive the oracle from emitted geometry, independently of the
        // producer's local light anchor constants or original source mounts.
        const vec3 center = (minimum + maximum) * 0.5f;
        for (std::size_t i = 0; i < expectedLights; ++i) {
            const vec3 expected(core->transform * core->instanceTransforms[i] * vec4(center, 1));
            const auto& light = built.scene.lights[i];
            require(glm::length(light.positionOrDirection - expected) < 1e-5f,
                    "lantern light must follow the transformed center of its emitted core mesh");
            require(light.label == "procedural-decor-toro-lantern-" + std::to_string(anchors.anchors[i].stableId) &&
                        light.kind == mgfx::pbr::LightKind::Point && light.isStatic &&
                        light.color == vec3(1.0f, 0.78f, 0.36f) && light.radiance == 1.25f &&
                        light.rangeMeters == 4.0f && light.falloffExponent == 2.0f,
                    "lantern light placement must retain ordered identity and authored lighting policy");
        }
    };
    for (auto seed : {UINT64_C(0), UINT64_C(42), UINT64_C(6789)}) {
        config.placementSeed = seed;
        const auto full = build(config);
        verify(full, 2);
        for (std::uint32_t budget : {0u, 1u}) {
            auto limited = config;
            limited.maxBioluminescentLights = budget;
            const auto capped = build(limited);
            verify(capped, budget);
            for (std::size_t i = 0; i < budget; ++i)
                require(sameGeneratedLight(capped.scene.lights[i], full.scene.lights[i]),
                        "lantern budget must preserve the exact emitted light prefix");
        }
        for (unsigned omission = 0; omission < 5; ++omission) {
            auto omitted = config;
            if (omission == 0) omitted.enableBotany = false;
            if (omission == 1) omitted.enableToriiLanterns = false;
            if (omission == 2) omitted.maxIterativePasses = 1;
            if (omission == 3) omitted.maxToriiLanterns = 0;
            if (omission == 4) omitted.featureDensity = 0;
            const auto absent = build(omitted);
            require(absent.stats.toriiLanternInstances == 0 && absent.scene.lights.empty(),
                    "unregistered lantern cores must never authorize lantern lights");
        }
        auto dark = config;
        dark.synthesizeBioluminescentLights = false;
        verify(build(dark), 0);
    }
}

void checkDecorationLightBudget() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    struct Tier { const char* name; unsigned cap; };
    for (const auto tier : {Tier{"low", 0}, Tier{"med", 2}, Tier{"high", 4}}) {
        for (unsigned request : {0u, 1u, 2u, 3u, 4u, 16u, 999u}) {
            auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?perf=") +
                tier.name + "&decorLights=" + std::to_string(request));
            ProceduralRoomDecorationConfig decor;
            (void)resolveProceduralRoomRuntimePolicy(room, decor, Room01sContent::Reference, 64u << 20);
            require(decor.maxBioluminescentLights == std::min(request, tier.cap),
                    "decorLights must cap decoration lights without enlarging tier budgets");
        }
    }
    for (const char* invalid : {"", "-1", "+1", "1.5", "nan", "1x", "4294967296"}) {
        auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?perf=high&decorLights=") + invalid);
        ProceduralRoomDecorationConfig decor;
        applyPerformanceTierAndDensity(room, decor, room.performanceTier, 1, room.themePreset);
        require(decor.maxBioluminescentLights == 4, "invalid budget must preserve the tier default");
    }
    for (const auto& [options, expected] : {
             std::pair{"decorLights=0&decorLights=1", 1u},
             std::pair{"decorLights=1&decorLights=0", 0u},
             std::pair{"decorLights=0&decorLights=bad", 0u},
             std::pair{"decorLights=1&perf=high", 1u},
             std::pair{"perf=high&decorLights=1", 1u}}) {
        auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?") + options);
        ProceduralRoomDecorationConfig decor;
        applyPerformanceTierAndDensity(room, decor, ProceduralPerformanceTier::High, 1, room.themePreset);
        require(decor.maxBioluminescentLights == expected, "budget ordering/duplicate semantics changed");
    }
    auto room = parseProceduralDojoUri("procedural://dojo-room?decorLights=1");
    ProceduralRoomDecorationConfig decor;
    (void)resolveProceduralRoomRuntimePolicy(room, decor, Room01sContent::Reference, 0);
    require(decor.maxBioluminescentLights == 0, "auto Low must retain its zero-light envelope");
    applyPerformanceTierAndDensity(room, decor, ProceduralPerformanceTier::High, 1, room.themePreset);
    require(decor.maxBioluminescentLights == 1, "budget must survive repeated policy resolution");

    const std::string base = "procedural://dojo-room?seed=42&perf=high&mode=lean";
    const auto reference = buildCompleteProceduralDojoRoomFromUri(base);
    require(reference.decorationStats.emittedBioluminescentLights > 1,
            "budget fixture must have multiple eligible decoration emitters");
    for (unsigned budget : {0u, 1u}) {
        const auto capped = buildCompleteProceduralDojoRoomFromUri(base + "&decorLights=" + std::to_string(budget));
        require(capped.decorationStats.emittedBioluminescentLights == budget &&
                    capped.roomStats.emittedLightCount == reference.roomStats.emittedLightCount &&
                    capped.scene.lights.size() == reference.roomStats.emittedLightCount + budget,
                "standalone composition must cap decorations without retuning room lighting");
        for (std::size_t i = 0; i < capped.scene.lights.size(); ++i)
            require(sameGeneratedLight(capped.scene.lights[i], reference.scene.lights[i]),
                    "budget must retain the exact admitted light prefix");
        require(capped.scene.meshes.size() == reference.scene.meshes.size() &&
                    capped.scene.objects.size() == reference.scene.objects.size() &&
                    capped.scene.materials.size() == reference.scene.materials.size(),
                "light budget must preserve scene topology/material count");
        for (std::size_t i = 0; i < capped.scene.meshes.size(); ++i) {
            const auto& a = capped.scene.meshes[i];
            const auto& b = reference.scene.meshes[i];
            require(a.indices == b.indices && a.vertices.size() == b.vertices.size(),
                    "light budget changed indexed geometry");
            for (std::size_t v = 0; v < a.vertices.size(); ++v) {
                const auto& x = a.vertices[v];
                const auto& y = b.vertices[v];
                require(x.position == y.position && x.normal == y.normal && x.uv == y.uv &&
                            x.color == y.color && x.tangent == y.tangent &&
                            x.joints == y.joints && x.weights == y.weights,
                        "light budget changed generated vertex attributes");
            }
        }
        for (std::size_t i = 0; i < capped.scene.objects.size(); ++i) {
            const auto& a = capped.scene.objects[i];
            const auto& b = reference.scene.objects[i];
            require(a.name == b.name && a.mesh == b.mesh && a.material == b.material &&
                        a.transform == b.transform && a.instanceTransforms == b.instanceTransforms &&
                        a.instanceTints == b.instanceTints && a.castShadows == b.castShadows,
                    "light budget changed deterministic placement or draw identity");
        }
    }
    const auto dark = buildCompleteProceduralDojoRoomFromUri(base + "&decorLights=4&lights=off");
    require(dark.scene.lights.empty(), "decorLights must not override lights=off");
}

void checkDecorationPlacementSeed() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    require(!parseProceduralDojoUri("procedural://dojo-room").decorationPlacementSeed,
            "omitted placement seed must retain historical content-seed behavior");
    for (const auto& [token, expected] : {
             std::pair{"0", UINT64_C(0)}, std::pair{"17", UINT64_C(17)},
             std::pair{"18446744073709551615", UINT64_MAX}}) {
        const auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?placementSeed=") + token);
        require(room.decorationPlacementSeed == expected && room.seed == 42 &&
                    room.subSeeds.hullSeed == ProceduralDojoConfig{}.subSeeds.hullSeed,
                "placement seed must parse independently without selecting a new room layout");
    }
    auto requested = parseProceduralDojoUri(
        "procedural://dojo-room?seed=42&decorationSeed=6789&placementSeed=lotus-7&placementSeed=0&placementSeed=");
    require(requested.decorationPlacementSeed == 0 && requested.decorationSeed == 6789,
            "zero must be explicit; last nonempty placement seed wins independently of content seed");
    const auto label = parseProceduralDojoUri("procedural://dojo-room?placementSeed=lotus-7");
    require(label.decorationPlacementSeed == ProceduralDojoRng::hashString64("lotus-7"),
            "placement seed labels must use the existing deterministic seed vocabulary");
    ProceduralRoomDecorationConfig resolved;
    for (auto tier : {ProceduralPerformanceTier::Low, ProceduralPerformanceTier::High,
                      ProceduralPerformanceTier::Med}) {
        applyPerformanceTierAndDensity(requested, resolved, tier, requested.featureDensity, requested.themePreset);
        require(resolved.placementSeed == 0 && requested.decorationPlacementSeed == 0,
                "tier re-resolution must preserve explicit zero placement intent");
    }
    auto runtimeRoom = requested;
    ProceduralRoomDecorationConfig runtime;
    (void)resolveProceduralRoomRuntimePolicy(runtimeRoom, runtime, Room01sContent::Reference, 32u << 20);
    require(runtime.placementSeed == 0 && runtime.seed == 6789,
            "live environment policy must retain independent content and placement seeds");
    auto omitted = parseProceduralDojoUri("procedural://dojo-room");
    applyPerformanceTierAndDensity(omitted, resolved, ProceduralPerformanceTier::Low, 1.0f, omitted.themePreset);
    require(!resolved.placementSeed, "resolving an omitted request must not retain a stale placement seed");

    ProceduralRoomDecorationConfig cfg;
    cfg.seed = 42;
    cfg.maxIterativePasses = 2;
    cfg.maxCrystalClusters = cfg.maxBotanyClusters = cfg.shardsPerCluster = 2;
    cfg.maxGeodeFractures = cfg.fernsPerCluster = cfg.flowersPerCluster = 1;
    cfg.maxConduitVineSpans = cfg.maxToriiLanterns = 0;
    cfg.enableStructuralOrnaments = cfg.enableZenGardenStones = false;
    cfg.enableZenAlcoveMonoliths = cfg.enableZenTsukubaiBasins = false;
    cfg.enableConduitVines = cfg.enableToriiLanterns = cfg.enableSporeTendrils = false;
    cfg.textureResolution = 16;
    cfg.synthesizeBioluminescentLights = false;
    const auto build = [&](const auto& config) {
        return buildProceduralRoomDecorations({}, mgfx::math::mat4(1), {}, nullptr, config);
    };
    const auto original = build(cfg);
    require(original.stats.crystalShardInstances > 0 && original.stats.fernRosetteInstances > 0 &&
                original.stats.glowFlowerInstances > 0 && original.stats.geodeFractureCavityCount > 0,
            "placement seed fixture must exercise primary crystals, botany and geode transforms");
    const auto sameGeometry = [](const auto& a, const auto& b) {
        return a.name == b.name && a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
            std::equal(a.vertices.begin(), a.vertices.end(), b.vertices.begin(), [](const auto& x, const auto& y) {
                return std::tie(x.position, x.normal, x.uv, x.color, x.tangent, x.joints, x.weights) ==
                       std::tie(y.position, y.normal, y.uv, y.color, y.tangent, y.joints, y.weights);
            });
    };
    const auto checkContent = [&](const auto& actual) {
        const auto& a = actual.scene;
        const auto& b = original.scene;
        require(a.meshes.size() == b.meshes.size() && a.materials.size() == b.materials.size() &&
                    a.objects.size() == b.objects.size() &&
                    actual.stats.totalVertices == original.stats.totalVertices &&
                    actual.stats.totalSubmittedTriangles == original.stats.totalSubmittedTriangles,
                "placement-only variation must retain content counts and geometry budgets");
        require(std::equal(a.meshes.begin(), a.meshes.end(), b.meshes.begin(), sameGeometry),
                "placement seed must preserve exact prototype geometry");
        checkTexturePayloads(a, b.textures);
        for (std::size_t i = 0; i < a.materials.size(); ++i) {
            const auto& x = a.materials[i];
            const auto& y = b.materials[i];
            require(std::tie(x.name, x.baseColorFactor, x.emissiveFactor, x.emissiveStrength,
                             x.metallicFactor, x.roughnessFactor, x.iridescenceFactor, x.unlit) ==
                        std::tie(y.name, y.baseColorFactor, y.emissiveFactor, y.emissiveStrength,
                                 y.metallicFactor, y.roughnessFactor, y.iridescenceFactor, y.unlit) &&
                        materialTextureBindings(x) == materialTextureBindings(y),
                    "placement seed must preserve the material palette and texture bindings");
        }
        for (std::size_t i = 0; i < a.objects.size(); ++i) {
            require(a.objects[i].name == b.objects[i].name && a.objects[i].mesh == b.objects[i].mesh &&
                        a.objects[i].material == b.objects[i].material &&
                        a.objects[i].instanceTransforms.size() == b.objects[i].instanceTransforms.size(),
                    "placement seed must retain object identity, ordering and instance membership");
        }
        const auto sameMounts = [](const auto& x, const auto& y) {
            return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](const auto& m, const auto& n) {
                return std::tie(m.stableId, m.position, m.normal, m.tangent, m.densityRank01) ==
                       std::tie(n.stableId, n.position, n.normal, n.tangent, n.densityRank01);
            });
        };
        require(sameMounts(actual.mounts.crystalMounts, original.mounts.crystalMounts) &&
                    sameMounts(actual.mounts.botanyMounts, original.mounts.botanyMounts) &&
                    sameMounts(actual.mounts.geodeFractureMounts, original.mounts.geodeFractureMounts),
                "placement seed must not change mount discovery, density selection or keepout admission");
    };
    cfg.placementSeed = cfg.seed;
    const auto explicitDefault = build(cfg);
    checkContent(explicitDefault);
    for (std::size_t i = 0; i < original.scene.objects.size(); ++i) {
        require(original.scene.objects[i].instanceTransforms == explicitDefault.scene.objects[i].instanceTransforms &&
                    original.scene.objects[i].instanceTints == explicitDefault.scene.objects[i].instanceTints,
                "explicit content seed must reproduce historical instance transforms and tint jitter");
    }
    for (auto seed : {UINT64_C(0), UINT64_C(6789)}) {
        cfg.placementSeed = seed;
        const auto changed = build(cfg);
        const auto repeated = build(cfg);
        checkContent(changed);
        checkContent(repeated);
        for (std::size_t i = 0; i < original.scene.objects.size(); ++i) {
            const auto& x = changed.scene.objects[i];
            const auto& y = repeated.scene.objects[i];
            require(x.instanceTransforms == y.instanceTransforms && x.instanceTints == y.instanceTints,
                    "placement variation must be repeatable for identical requests");
            require(x.instanceTransforms != original.scene.objects[i].instanceTransforms,
                    "independent placement seed must vary every fixture instance family");
        }
    }
    const auto complete = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&decorationSeed=6789&placementSeed=0&mode=lean&perf=low&bays=2");
    require(complete.decorationConfig.placementSeed == 0 && complete.decorationConfig.seed == 6789 &&
                complete.roomConfig.seed == 42 && complete.decorationStats.crystalShardInstances > 0,
            "complete URI composition must carry independent placement intent into nonempty decoration output");
    auto explicitDecorations = complete.decorationConfig;
    explicitDecorations.placementSeed = 17;
    const auto direct = buildCompleteProceduralDojoRoom(complete.roomConfig, explicitDecorations);
    require(direct.decorationConfig.placementSeed == 0 &&
                direct.decorationStats.totalSubmittedTriangles == complete.decorationStats.totalSubmittedTriangles,
            "direct complete-room composition must honor an explicit room placement request, including zero");
}

void checkIndependentDecorationSeed() {
    using namespace mdojo::procedural;
    const auto a = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&mode=lean&perf=low&density=0.5&decorationSeed=0");
    const auto b = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&mode=lean&perf=low&density=0.5&decorationSeed=6789");
    const auto base = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&mode=lean&perf=low&density=0.5");
    require(a.decorationConfig.seed == 0 && b.decorationConfig.seed == 6789 &&
                base.decorationConfig.seed == ProceduralDojoRng::combineSeed(42, "room.decorations"),
            "explicit decoration seeds or existing default were not propagated");
    require(a.roomStats.totalTriangles == b.roomStats.totalTriangles &&
                a.roomConfig.halfWidth == b.roomConfig.halfWidth &&
                a.roomConfig.subSeeds.hullSeed == b.roomConfig.subSeeds.hullSeed,
            "decoration seed changed room architecture");
    require(ProceduralDojoRng::anchorActivationRank01(a.decorationConfig.seed, 42) !=
                ProceduralDojoRng::anchorActivationRank01(b.decorationConfig.seed, 42),
            "decoration seed failed to vary deterministic anchor selection");
}

void checkAnimationIntensityUri() {
    using namespace mdojo::procedural;
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.5", 0.5f}, std::pair{"2", 2.0f},
             std::pair{"-1", 0.0f}, std::pair{"3", 2.0f},
             std::pair{"nan", 1.0f}, std::pair{"1x", 1.0f}}) {
        const auto config = parseProceduralDojoUri(
            std::string("procedural://dojo-room?seed=42&intensity=") + token);
        require(config.animationIntensity == expected,
                "URI intensity must use finite bounded amplitude");
        const auto state = evaluateProceduralDynamicFrame(
            3.8f, config.enableDynamicElements, config.animationIntensity,
            ProceduralPerformanceTier::Med);
        const auto reference = evaluateProceduralDynamicFrame(
            3.8f, true, expected, ProceduralPerformanceTier::Med);
        require(state.emissiveScale == reference.emissiveScale &&
                    state.sanctuaryEmissiveScale == reference.sanctuaryEmissiveScale,
                "parsed intensity must reach the dynamic presentation evaluator");
    }
    const auto defaults = parseProceduralDojoUri("procedural://dojo-room?seed=42");
    require(defaults.animationIntensity == 1.0f, "omitted intensity must preserve the default");
    const auto disabled = parseProceduralDojoUri(
        "procedural://dojo-room?seed=42&dynamic=0&intensity=2");
    const auto still = evaluateProceduralDynamicFrame(
        3.8f, disabled.enableDynamicElements, disabled.animationIntensity);
    require(!disabled.enableDynamicElements && disabled.animationIntensity == 2.0f &&
                still.emissiveScale == 1.0f && still.sanctuaryEmissiveScale == 1.0f &&
                still.luminaireTint == mgfx::math::vec4(1.0f),
            "disabled animation must remain neutral regardless of intensity");
    const auto half = evaluateProceduralDynamicFrame(3.8f, true, 0.5f);
    const auto full = evaluateProceduralDynamicFrame(3.8f, true, 1.0f);
    require(full.emissiveScale > half.emissiveScale && half.emissiveScale > 1.0f,
            "positive intensity must control breathing amplitude");
}

void checkProceduralChromaControl() {
    using namespace mdojo::procedural;
    require(parseProceduralDojoUri("procedural://dojo-room").enableDynamicChroma,
            "omitted chroma must preserve the existing animation");
    for (const auto& [token, expected] : {
             std::pair{"0", false}, std::pair{"off", false}, std::pair{"false", false},
             std::pair{"1", true}, std::pair{"on", true}, std::pair{"true", true}}) {
        const auto config = parseProceduralDojoUri(std::string("procedural://dojo-room?chroma=") + token);
        require(config.enableDynamicChroma == expected, "chroma URI choice was not retained");
    }
    auto config = parseProceduralDojoUri(
        "procedural://dojo-room?seed=42&chroma=off&style=zen-temple&chroma=invalid&perf=med");
    require(!config.enableDynamicChroma, "invalid repeated chroma must retain the last valid choice");
    ProceduralRoomDecorationConfig decoration;
    applyPerformanceTierAndDensity(config, decoration, ProceduralPerformanceTier::High,
                                   config.featureDensity, config.themePreset);
    require(!config.enableDynamicChroma, "theme and tier resolution lost the chroma choice");
    require(parseProceduralDojoUri("procedural://dojo-room?chroma=off&chroma=on").enableDynamicChroma,
            "last valid chroma choice must win");
    for (const auto tier : {ProceduralPerformanceTier::Low, ProceduralPerformanceTier::Med,
                            ProceduralPerformanceTier::High}) {
        for (const float time : {-1.0f, 0.0f, 2.5f, 5.5f}) {
            const auto original = evaluateProceduralDynamicFrame(time, true, 1.0f, tier, true, true, 9.0f);
            const auto explicitOn = evaluateProceduralDynamicFrame(time, true, 1.0f, tier, true, true, 9.0f, true);
            const auto stable = evaluateProceduralDynamicFrame(time, true, 1.0f, tier, true, true, 9.0f, false);
            require(original.luminaireTint == explicitOn.luminaireTint &&
                        original.sanctuaryTint == explicitOn.sanctuaryTint,
                    "default chroma changed existing tint behavior");
            require(stable.luminaireTint == mgfx::math::vec4(1.0f) &&
                        stable.sanctuaryTint == mgfx::math::vec4(1.0f),
                    "disabled chroma must preserve authored base colors");
            require(stable.breathingEnvelope == original.breathingEnvelope &&
                        stable.emissiveScale == original.emissiveScale &&
                        stable.sanctuaryCounterPhase == original.sanctuaryCounterPhase &&
                        stable.sanctuaryEmissiveScale == original.sanctuaryEmissiveScale &&
                        stable.tsukubaiRipplePhase == original.tsukubaiRipplePhase &&
                        stable.monolithHoverOffsetY == original.monolithHoverOffsetY &&
                        stable.monolithYawRadians == original.monolithYawRadians &&
                        stable.foliageSwayPhase == original.foliageSwayPhase &&
                        stable.toroLanternSwayRadians == original.toroLanternSwayRadians,
                    "chroma selection must not alter breathing or motion");
        }
    }
    const auto active = evaluateProceduralDynamicFrame(2.5f, true);
    require(active.luminaireTint != mgfx::math::vec4(1.0f) &&
                active.sanctuaryTint != mgfx::math::vec4(1.0f),
            "fixture must exercise the existing animated tint");
}

void checkProceduralAnimationDemand() {
    using namespace mdojo::procedural;
    for (const auto tier : {ProceduralPerformanceTier::Low,
                            ProceduralPerformanceTier::Med,
                            ProceduralPerformanceTier::High}) {
        for (const float time : {-7.0f, 0.0f, 3.8f, 6.25f}) {
            for (const float intensity : {0.0f, 0.5f, 2.0f}) {
                const auto full = evaluateProceduralDynamicFrame(time, true, intensity, tier);
                const auto roomOnly = evaluateProceduralDynamicFrame(time, true, intensity,
                                                                      tier, true, false);
                const auto presentation = evaluateProceduralDynamicFrame(time, true, intensity,
                                                                          tier, false, false);
                const auto withSanctuary = evaluateProceduralDynamicFrame(time, true, intensity,
                                                                           tier, false, true);
                require(roomOnly.breathingEnvelope == full.breathingEnvelope &&
                            roomOnly.emissiveScale == full.emissiveScale &&
                            roomOnly.luminaireTint == full.luminaireTint &&
                            roomOnly.monolithHoverOffsetY == full.monolithHoverOffsetY &&
                            roomOnly.monolithYawRadians == full.monolithYawRadians &&
                            roomOnly.foliageSwayPhase == full.foliageSwayPhase &&
                            presentation.emissiveScale == full.emissiveScale &&
                            presentation.luminaireTint == full.luminaireTint,
                        "room-only demand changed consumed room animation");
                require(roomOnly.sanctuaryCounterPhase == 0.5f &&
                            roomOnly.sanctuaryEmissiveScale == 1.0f &&
                            roomOnly.sanctuaryTint == mgfx::math::vec4(1.0f) &&
                            roomOnly.tsukubaiRipplePhase == 0.0f &&
                            roomOnly.toroLanternSwayRadians == 0.0f &&
                            presentation.monolithHoverOffsetY == 0.0f &&
                            presentation.monolithYawRadians == 0.0f &&
                            presentation.foliageSwayPhase == 0.0f,
                        "unrequested animation fields must remain neutral");
                require(withSanctuary.sanctuaryCounterPhase == full.sanctuaryCounterPhase &&
                            withSanctuary.sanctuaryEmissiveScale == full.sanctuaryEmissiveScale &&
                            withSanctuary.sanctuaryTint == full.sanctuaryTint &&
                            withSanctuary.tsukubaiRipplePhase == full.tsukubaiRipplePhase,
                        "sanctuary presentation changed when kinematics are omitted");
            }
        }
    }
}

void checkSanctuaryRippleControl() {
    using namespace mdojo::procedural;
    require(parseProceduralDojoUri("procedural://dojo-room").enableSanctuaryRipple,
            "ripple must preserve the existing default");
    for (const auto& [token, expected] : {
             std::pair{"on", true}, std::pair{"1", true}, std::pair{"true", true},
             std::pair{"off", false}, std::pair{"0", false}, std::pair{"false", false}}) {
        const auto config = parseProceduralDojoUri(std::string("procedural://dojo-room?ripple=") + token);
        require(config.enableSanctuaryRipple == expected, "ripple URI choice was not retained");
    }
    auto config = parseProceduralDojoUri(
        "procedural://dojo-room?ripple=off&style=zen-temple&perf=high&ripple=invalid"
        "&breathInhale=0.5&breathPhase=0.25&breathSeconds=8");
    require(!config.enableSanctuaryRipple &&
            parseProceduralDojoUri("procedural://dojo-room?ripple=off&ripple=on").enableSanctuaryRipple,
            "the last recognized ripple choice must win");
    ProceduralRoomDecorationConfig decorations;
    applyPerformanceTierAndDensity(config, decorations, ProceduralPerformanceTier::Med,
                                   config.featureDensity, config.themePreset);
    const auto settings = makeProceduralDynamicSettings(config, ProceduralPerformanceTier::Med);
    require(!settings.sanctuaryRipple && settings.inhaleFraction == 0.5f &&
                settings.phaseOffset == 0.25f && settings.periodSeconds == 8.0f,
            "tier resolution must retain ripple and breathing controls");
    bool sawRippleDifference = false;
    for (const auto tier : {ProceduralPerformanceTier::Low, ProceduralPerformanceTier::Med,
                            ProceduralPerformanceTier::High}) {
        auto on = settings;
        auto off = settings;
        on.tier = off.tier = tier;
        on.sanctuaryRipple = true;
        for (float time : {0.0f, 0.1f, 1.25f, 3.0f}) {
            const auto active = evaluateProceduralPresentationFrame(time, true, on, true);
            const auto calm = evaluateProceduralPresentationFrame(time, true, off, true);
            require(active.breathingEnvelope == calm.breathingEnvelope &&
                    active.emissiveScale == calm.emissiveScale &&
                    active.luminaireTint == calm.luminaireTint &&
                    active.sanctuaryCounterPhase == calm.sanctuaryCounterPhase &&
                    active.tsukubaiRipplePhase == calm.tsukubaiRipplePhase,
                    "ripple toggle must not change breathing, room tint or phase");
            if (tier == ProceduralPerformanceTier::Low)
                require(active.sanctuaryEmissiveScale == calm.sanctuaryEmissiveScale &&
                        active.sanctuaryTint == calm.sanctuaryTint,
                        "Low tier already excludes ripple modulation");
            else if (active.sanctuaryEmissiveScale != calm.sanctuaryEmissiveScale)
                sawRippleDifference = true;
            const auto direct = evaluateProceduralDynamicFrame(time, true, off.intensity, tier,
                false, true, off.periodSeconds, off.chroma, off.phaseOffset,
                off.inhaleFraction, false);
            require(calm.sanctuaryEmissiveScale == direct.sanctuaryEmissiveScale &&
                    calm.sanctuaryTint == direct.sanctuaryTint,
                    "published ripple setting must reach the presentation evaluator");
        }
    }
    require(sawRippleDifference, "fixture must exercise visible ripple modulation");
    const auto disabled = evaluateProceduralPresentationFrame(0.1f, false, settings, true);
    require(disabled.sanctuaryEmissiveScale == 1.0f,
            "ripple control must not enable disabled animation");
}

void checkSanctuaryLag() {
    using namespace mdojo::procedural;
    constexpr float defaultLag = 1.0f / 6.0f;
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.25", 0.25f},
             std::pair{"1", 1.0f}, std::pair{"-1", 0.0f},
             std::pair{"2", 1.0f}, std::pair{"nan", defaultLag},
             std::pair{"inf", defaultLag}, std::pair{"0.2junk", defaultLag}}) {
        const auto config = parseProceduralDojoUri(
            std::string("procedural://dojo-room?sanctuaryLag=") + token);
        require(config.sanctuaryLagFraction == expected, "sanctuary lag must be finite and bounded");
    }
    require(parseProceduralDojoUri("procedural://dojo-room").sanctuaryLagFraction == defaultLag &&
                parseProceduralDojoUri("procedural://dojo-room?sanctuaryLag=0.25&sanctuaryLag=bad")
                    .sanctuaryLagFraction == defaultLag,
            "omitted or malformed final lag must preserve the default");
    auto config = parseProceduralDojoUri(
        "procedural://dojo-room?style=zen-temple&perf=high&breathSeconds=8"
        "&breathInhale=0.5&breathHold=0.25&sanctuaryLag=0.25&ripple=off");
    ProceduralRoomDecorationConfig decorations;
    applyPerformanceTierAndDensity(config, decorations, ProceduralPerformanceTier::Med,
                                   config.featureDensity, config.themePreset);
    auto settings = makeProceduralDynamicSettings(config, ProceduralPerformanceTier::Med);
    require(settings.sanctuaryLagFraction == 0.25f && settings.holdFraction == 0.25f &&
                settings.periodSeconds == 8.0f && !settings.sanctuaryRipple,
            "sanctuary lag must survive theme and tier resolution");
    const auto frame = [&](float time) {
        return evaluateProceduralPresentationFrame(time, true, settings, true);
    };
    for (float time : {-1.0f, 0.0f, 2.5f, 4.5f, 7.5f}) {
        require(std::abs(frame(time + 2.0f).sanctuaryCounterPhase -
                         (1.0f - frame(time).breathingEnvelope)) < 1e-5f,
                "sanctuary must follow the configured delayed inverted breath");
        auto defaultSettings = settings;
        defaultSettings.sanctuaryLagFraction = defaultLag;
        const auto previous = evaluateProceduralPresentationFrame(time, true, defaultSettings, true);
        require(frame(time).breathingEnvelope == previous.breathingEnvelope &&
                    frame(time).emissiveScale == previous.emissiveScale &&
                    frame(time).luminaireTint == previous.luminaireTint,
                "sanctuary lag must not alter room animation");
    }
    const auto baseline = evaluateProceduralDynamicFrame(2.5f, true);
    auto invalid = ProceduralDynamicSettings{.enabled = true};
    invalid.sanctuaryLagFraction = std::numeric_limits<float>::quiet_NaN();
    const auto fallback = evaluateProceduralPresentationFrame(2.5f, true, invalid, true);
    require(fallback.sanctuaryCounterPhase == baseline.sanctuaryCounterPhase &&
                fallback.sanctuaryEmissiveScale == baseline.sanctuaryEmissiveScale,
            "non-finite lag must preserve the original default");
    for (float phase : {0.0f, 0.25f, 0.83f}) {
        settings.phaseOffset = phase;
        for (float time : {-8.2f, -0.01f, 0.0f, 0.01f, 1.3f, 2.5f, 7.9f, 8.0f}) {
            settings.sanctuaryLagFraction = 0.0f;
            const auto zero = frame(time);
            settings.sanctuaryLagFraction = 1.0f;
            const auto full = frame(time);
            require(zero.sanctuaryCounterPhase == full.sanctuaryCounterPhase &&
                        zero.sanctuaryEmissiveScale == full.sanctuaryEmissiveScale &&
                        zero.sanctuaryTint == full.sanctuaryTint,
                    "zero and one cycle of lag must produce identical sanctuary output");
        }
    }
    const auto disabled = evaluateProceduralPresentationFrame(2.5f, false, settings, true);
    require(disabled.emissiveScale == 1.0f && disabled.sanctuaryEmissiveScale == 1.0f,
            "sanctuary lag must not enable disabled animation");
}

void checkBreathingHold() {
    using namespace mdojo::procedural;
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.25", 0.25f},
             std::pair{"0.5", 0.5f}, std::pair{"-1", 0.0f},
             std::pair{"2", 0.5f}, std::pair{"nan", 0.0f},
             std::pair{"inf", 0.0f}, std::pair{"0.2junk", 0.0f}}) {
        const auto config = parseProceduralDojoUri(
            std::string("procedural://dojo-room?breathHold=") + token);
        require(config.breathingHoldFraction == expected, "breathing hold must be finite and bounded");
    }
    require(parseProceduralDojoUri("procedural://dojo-room").breathingHoldFraction == 0.0f &&
            parseProceduralDojoUri("procedural://dojo-room?breathHold=0.25&breathHold=bad")
                .breathingHoldFraction == 0.0f,
            "omitted or malformed final hold must preserve the default");
    auto config = parseProceduralDojoUri(
        "procedural://dojo-room?style=zen-temple&perf=high&breathSeconds=8"
        "&breathInhale=0.5&breathHold=0.25&ripple=off");
    ProceduralRoomDecorationConfig decorations;
    applyPerformanceTierAndDensity(config, decorations, ProceduralPerformanceTier::Med,
                                   config.featureDensity, config.themePreset);
    const auto settings = makeProceduralDynamicSettings(config, ProceduralPerformanceTier::Med);
    require(settings.holdFraction == 0.25f && settings.inhaleFraction == 0.5f &&
                settings.periodSeconds == 8.0f && !settings.sanctuaryRipple,
            "hold must survive theme and tier resolution with other controls");
    const auto frame = [&](float time) {
        return evaluateProceduralPresentationFrame(time, true, settings, true);
    };
    require(std::abs(frame(0.0f).breathingEnvelope) < 1e-6f &&
                std::abs(frame(4.0f).breathingEnvelope - 1.0f) < 1e-6f &&
                std::abs(frame(4.5f).breathingEnvelope - 1.0f) < 1e-6f &&
                std::abs(frame(5.0f).breathingEnvelope - 1.0f) < 1e-6f &&
                frame(6.0f).breathingEnvelope < 0.8f &&
                std::abs(frame(8.0f).breathingEnvelope) < 1e-6f,
            "the visual crest must hold before completing the cycle");
    for (float time : {0.0f, 3.0f, 4.5f, 5.5f, 7.5f}) {
        require(std::abs(frame(time + 8.0f / 6.0f).sanctuaryCounterPhase -
                         (1.0f - frame(time).breathingEnvelope)) < 1e-5f,
                "sanctuary must retain the delayed inverted hold envelope");
    }
    for (float boundary : {4.0f, 5.0f, 8.0f}) {
        require(std::abs(frame(boundary - 0.001f).breathingEnvelope -
                         frame(boundary + 0.001f).breathingEnvelope) < 1e-4f,
                "hold joins and wrap must be continuous");
    }
    auto shifted = settings;
    shifted.phaseOffset = 0.25f;
    const auto phase = evaluateProceduralPresentationFrame(0.0f, true, shifted, true);
    require(std::abs(phase.breathingEnvelope - frame(2.0f).breathingEnvelope) < 1e-5f &&
                std::abs(phase.sanctuaryCounterPhase - frame(2.0f).sanctuaryCounterPhase) < 1e-5f,
            "phase offset must shift both hold envelopes together");
    auto longestHold = settings;
    longestHold.inhaleFraction = 0.75f;
    longestHold.holdFraction = 0.5f;
    const auto tail = evaluateProceduralPresentationFrame(7.5f, true, longestHold, true);
    require(std::isfinite(tail.breathingEnvelope) && tail.breathingEnvelope > 0.0f &&
                tail.breathingEnvelope < 1.0f,
            "maximum hold must leave a finite, nonzero exhale interval");
    const auto disabled = evaluateProceduralPresentationFrame(4.5f, false, settings, true);
    require(disabled.emissiveScale == 1.0f && disabled.sanctuaryEmissiveScale == 1.0f,
            "hold must not enable disabled animation");
    for (float time : {-1.0f, 0.0f, 2.5f, 4.0f, 5.5f}) {
        const auto baseline = evaluateProceduralDynamicFrame(time, true);
        const auto invalid = evaluateProceduralDynamicFrame(
            time, true, 1.0f, ProceduralPerformanceTier::Med, true, true, 6.0f,
            true, 0.0f, 2.0f / 3.0f, true, std::numeric_limits<float>::quiet_NaN());
        require(baseline.breathingEnvelope == invalid.breathingEnvelope &&
                    baseline.sanctuaryCounterPhase == invalid.sanctuaryCounterPhase &&
                    baseline.emissiveScale == invalid.emissiveScale,
                "invalid hold must preserve the default animation");
    }
}

void checkBreathingInhaleFraction() {
    using namespace mdojo::procedural;
    constexpr float defaultFraction = 2.0f / 3.0f;
    for (const auto& [token, expected] : {
             std::pair{"0.25", 0.25f}, std::pair{"0.5", 0.5f},
             std::pair{"0.75", 0.75f}, std::pair{"0", 0.25f},
             std::pair{"2", 0.75f}, std::pair{"nan", defaultFraction},
             std::pair{"inf", defaultFraction}, std::pair{"0.5junk", defaultFraction}}) {
        const auto config = parseProceduralDojoUri(
            std::string("procedural://dojo-room?breathInhale=") + token);
        require(config.breathingInhaleFraction == expected, "inhale fraction must be finite and bounded");
    }
    require(parseProceduralDojoUri("procedural://dojo-room").breathingInhaleFraction == defaultFraction &&
            parseProceduralDojoUri("procedural://dojo-room?breathInhale=0.5&breathInhale=bad")
                .breathingInhaleFraction == defaultFraction,
            "omitted or invalid final inhale fraction must use the original cycle");
    auto config = parseProceduralDojoUri(
        "procedural://dojo-room?breathInhale=0.5&style=zen-temple&perf=high&breathSeconds=8");
    ProceduralRoomDecorationConfig decorations;
    applyPerformanceTierAndDensity(config, decorations, ProceduralPerformanceTier::Med,
                                   config.featureDensity, config.themePreset);
    const auto settings = makeProceduralDynamicSettings(config, ProceduralPerformanceTier::Med);
    require(settings.inhaleFraction == 0.5f && settings.periodSeconds == 8.0f,
            "resolved presentation settings must retain the inhale fraction");
    const auto start = evaluateProceduralPresentationFrame(0.0f, true, settings, true);
    const auto peak = evaluateProceduralPresentationFrame(4.0f, true, settings, true);
    const auto end = evaluateProceduralPresentationFrame(8.0f, true, settings, true);
    require(std::abs(start.breathingEnvelope) < 1e-6f &&
            std::abs(peak.breathingEnvelope - 1.0f) < 1e-6f &&
            std::abs(end.breathingEnvelope) < 1e-6f &&
            std::abs(start.sanctuaryCounterPhase - end.sanctuaryCounterPhase) < 1e-6f,
            "configured cycle must peak at its inhale boundary and wrap continuously");
    for (float time : {-1.0f, 0.0f, 2.5f, 4.0f, 5.5f, 12.0f}) {
        const auto original = evaluateProceduralDynamicFrame(time, true);
        const auto explicitDefault = evaluateProceduralDynamicFrame(
            time, true, 1.0f, ProceduralPerformanceTier::Med, true, true, 6.0f,
            true, 0.0f, defaultFraction);
        const auto invalid = evaluateProceduralDynamicFrame(
            time, true, 1.0f, ProceduralPerformanceTier::Med, true, true, 6.0f,
            true, 0.0f, std::numeric_limits<float>::quiet_NaN());
        require(original.breathingEnvelope == explicitDefault.breathingEnvelope &&
                original.sanctuaryCounterPhase == explicitDefault.sanctuaryCounterPhase &&
                original.emissiveScale == invalid.emissiveScale,
                "default and non-finite fractions must preserve the original animation");
    }
    for (float fraction : {0.25f, 0.5f, 0.75f}) {
        const auto before = evaluateProceduralDynamicFrame(
            6.0f * fraction - 0.001f, true, 1.0f, ProceduralPerformanceTier::Low,
            false, true, 6.0f, false, 0.0f, fraction);
        const auto after = evaluateProceduralDynamicFrame(
            6.0f * fraction + 0.001f, true, 1.0f, ProceduralPerformanceTier::Low,
            false, true, 6.0f, false, 0.0f, fraction);
        require(std::abs(before.breathingEnvelope - after.breathingEnvelope) < 1e-4f,
                "inhale-to-exhale transition must be continuous");
    }
    const auto disabled = evaluateProceduralPresentationFrame(4.0f, false, settings, true);
    require(disabled.emissiveScale == 1.0f && disabled.sanctuaryEmissiveScale == 1.0f,
            "inhale selection must not enable disabled animation");
}

void checkBreathingPeriod() {
    using namespace mdojo::procedural;
    for (const auto& [token, expected] : {
             std::pair{"4", 4.0f}, std::pair{"9", 9.0f},
             std::pair{"20", 12.0f}, std::pair{"-1", 4.0f},
             std::pair{"nan", 6.0f}, std::pair{"7junk", 6.0f}}) {
        const auto config = parseProceduralDojoUri(
            std::string("procedural://dojo-room?breathSeconds=") + token);
        require(config.breathingPeriodSeconds == expected,
                "breathing period must parse as a finite bounded value");
    }
    require(parseProceduralDojoUri("procedural://dojo-room").breathingPeriodSeconds == 6.0f,
            "omitted breathing period must retain the original cycle");
    for (float period : {4.0f, 6.0f, 9.0f, 12.0f}) {
        for (float fraction : {0.0f, 0.2f, 0.65f, 0.9f}) {
            const auto state = evaluateProceduralDynamicFrame(
                fraction * period, true, 1.0f, ProceduralPerformanceTier::Med,
                false, true, period);
            const auto reference = evaluateProceduralDynamicFrame(
                fraction * 6.0f, true, 1.0f, ProceduralPerformanceTier::Med,
                false, true, 6.0f);
            require(std::abs(state.breathingEnvelope - reference.breathingEnvelope) < 1e-5f &&
                        std::abs(state.sanctuaryCounterPhase - reference.sanctuaryCounterPhase) < 1e-5f,
                    "breathing and sanctuary envelopes must keep their relative phase");
        }
    }
    const auto original = evaluateProceduralDynamicFrame(2.5f, true);
    const auto explicitDefault = evaluateProceduralDynamicFrame(
        2.5f, true, 1.0f, ProceduralPerformanceTier::Med, true, true, 6.0f);
    const auto slow = evaluateProceduralDynamicFrame(
        2.5f, true, 1.0f, ProceduralPerformanceTier::Med, true, true, 12.0f);
    const auto invalid = evaluateProceduralDynamicFrame(
        2.5f, true, 1.0f, ProceduralPerformanceTier::Med, true, true,
        std::numeric_limits<float>::quiet_NaN());
    require(original.emissiveScale == explicitDefault.emissiveScale &&
                original.sanctuaryEmissiveScale == explicitDefault.sanctuaryEmissiveScale &&
                invalid.emissiveScale == original.emissiveScale &&
                slow.breathingEnvelope != original.breathingEnvelope &&
                slow.tsukubaiRipplePhase == original.tsukubaiRipplePhase &&
                slow.monolithHoverOffsetY == original.monolithHoverOffsetY,
            "period must preserve default and independent animation cadence");
    for (const float time : {10000000.0f, -10000000.0f}) {
        const auto actual = evaluateProceduralDynamicFrame(
            time, true, 1.0f, ProceduralPerformanceTier::Low, false, true, 9.0f);
        float reduced = std::fmod(time, 9.0f);
        if (reduced < 0.0f) reduced += 9.0f;
        const auto reference = evaluateProceduralDynamicFrame(
            reduced, true, 1.0f, ProceduralPerformanceTier::Low, false, true, 9.0f);
        require(actual.breathingEnvelope == reference.breathingEnvelope &&
                    actual.sanctuaryCounterPhase == reference.sanctuaryCounterPhase,
                "long-running breathing phases must match the reduced cycle time");
    }
    const auto configured = parseProceduralDojoUri("procedural://dojo-room?breathSeconds=9");
    const auto configuredFrame = evaluateProceduralDynamicFrame(
        2.0f, configured.enableDynamicElements, configured.animationIntensity,
        ProceduralPerformanceTier::Med, false, true, configured.breathingPeriodSeconds);
    const auto nineSecondFrame = evaluateProceduralDynamicFrame(
        2.0f, true, 1.0f, ProceduralPerformanceTier::Med, false, true, 9.0f);
    require(configuredFrame.breathingEnvelope == nineSecondFrame.breathingEnvelope &&
                configuredFrame.sanctuaryCounterPhase == nineSecondFrame.sanctuaryCounterPhase,
            "parsed breathing period must reach animation evaluation");
}

void checkProceduralPresentationSettings() {
    using namespace mdojo::procedural;
    for (const auto tier : {ProceduralPerformanceTier::Low, ProceduralPerformanceTier::Med,
                            ProceduralPerformanceTier::High}) {
        auto config = parseProceduralDojoUri(
            "procedural://dojo-room?breathSeconds=9&breathPhase=0.25&intensity=0.7&chroma=off");
        for (bool enabled : {false, true}) {
            config.enableDynamicElements = enabled;
            const auto settings = makeProceduralDynamicSettings(config, tier);
            require(settings.enabled == enabled && !settings.chroma && settings.intensity == 0.7f &&
                    settings.periodSeconds == 9.0f && settings.phaseOffset == 0.25f &&
                    settings.tier == tier,
                    "resolved procedural presentation settings must retain every control");
            for (bool visualAnimated : {false, true}) {
                for (bool sanctuary : {false, true}) {
                    const auto actual = evaluateProceduralPresentationFrame(
                        2.5f, visualAnimated, settings, sanctuary);
                    const auto reference = evaluateProceduralDynamicFrame(
                        2.5f, visualAnimated && enabled, config.animationIntensity, tier,
                        false, sanctuary, config.breathingPeriodSeconds,
                        config.enableDynamicChroma, config.breathingPhaseOffset);
                    require(actual.breathingEnvelope == reference.breathingEnvelope &&
                            actual.emissiveScale == reference.emissiveScale &&
                            actual.luminaireTint == reference.luminaireTint &&
                            actual.sanctuaryCounterPhase == reference.sanctuaryCounterPhase &&
                            actual.sanctuaryEmissiveScale == reference.sanctuaryEmissiveScale &&
                            actual.sanctuaryTint == reference.sanctuaryTint &&
                            actual.tsukubaiRipplePhase == reference.tsukubaiRipplePhase &&
                            actual.monolithHoverOffsetY == 0.0f && actual.foliageSwayPhase == 0.0f,
                            "grouped presentation settings must preserve prior frame outputs");
                }
            }
        }
    }
    const ProceduralDynamicSettings defaults;
    const auto neutral = evaluateProceduralPresentationFrame(2.5f, true, defaults, true);
    require(neutral.emissiveScale == 1.0f && neutral.sanctuaryEmissiveScale == 1.0f,
            "unpublished settings must keep animation disabled");
}

void checkBreathingPhase() {
    using namespace mdojo::procedural;
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.25", 0.25f},
             std::pair{"1", 1.0f}, std::pair{"3", 1.0f},
             std::pair{"-1", 0.0f}, std::pair{"nan", 0.0f},
             std::pair{"0.5junk", 0.0f}}) {
        const auto config = parseProceduralDojoUri(
            std::string("procedural://dojo-room?breathPhase=") + token);
        require(config.breathingPhaseOffset == expected,
                "breathing phase must parse as a finite bounded fraction");
    }
    require(parseProceduralDojoUri("procedural://dojo-room").breathingPhaseOffset == 0.0f &&
            parseProceduralDojoUri("procedural://dojo-room?breathPhase=0.25&breathPhase=bad").breathingPhaseOffset == 0.0f,
            "omitted and invalid final phase values must use the default");
    auto config = parseProceduralDojoUri(
        "procedural://dojo-room?breathPhase=0.25&style=zen-temple&perf=med&breathSeconds=9");
    ProceduralRoomDecorationConfig decorations;
    applyPerformanceTierAndDensity(config, decorations, ProceduralPerformanceTier::Low,
                                   config.featureDensity, config.themePreset);
    require(config.breathingPhaseOffset == 0.25f,
            "theme and tier resolution must retain the requested phase");
    const auto configured = evaluateProceduralDynamicFrame(
        0.0f, config.enableDynamicElements, config.animationIntensity,
        config.performanceTier, false, true, config.breathingPeriodSeconds,
        config.enableDynamicChroma, config.breathingPhaseOffset);
    const auto shiftedReference = evaluateProceduralDynamicFrame(
        config.breathingPeriodSeconds * 0.25f, config.enableDynamicElements,
        config.animationIntensity, config.performanceTier, false, true,
        config.breathingPeriodSeconds, config.enableDynamicChroma);
    require(std::abs(configured.breathingEnvelope - shiftedReference.breathingEnvelope) < 1e-5f &&
            std::abs(configured.sanctuaryCounterPhase - shiftedReference.sanctuaryCounterPhase) < 1e-5f,
            "parsed phase must reach both visual breathing envelopes");

    for (float period : {4.0f, 6.0f, 9.0f, 12.0f}) {
        for (float time : {-7.25f, 0.0f, 2.5f, 10.0f}) {
            for (float offset : {0.0f, 0.25f, 0.5f, 0.9f, 1.0f}) {
                const auto phase = evaluateProceduralDynamicFrame(
                    time, true, 1.0f, ProceduralPerformanceTier::Med,
                    true, true, period, true, offset);
                const auto reference = evaluateProceduralDynamicFrame(
                    time + offset * period, true, 1.0f, ProceduralPerformanceTier::Med,
                    true, true, period);
                const auto unchanged = evaluateProceduralDynamicFrame(
                    time, true, 1.0f, ProceduralPerformanceTier::Med,
                    true, true, period);
                require(std::abs(phase.breathingEnvelope - reference.breathingEnvelope) < 1e-5f &&
                        std::abs(phase.sanctuaryCounterPhase - reference.sanctuaryCounterPhase) < 1e-5f,
                        "phase offset must shift both breathing envelopes together");
                require(phase.tsukubaiRipplePhase == unchanged.tsukubaiRipplePhase &&
                        phase.monolithHoverOffsetY == unchanged.monolithHoverOffsetY &&
                        phase.foliageSwayPhase == unchanged.foliageSwayPhase,
                        "breathing phase must not shift independent motion");
                if (offset == 0.0f || offset == 1.0f)
                    require(phase.emissiveScale == unchanged.emissiveScale &&
                            phase.sanctuaryEmissiveScale == unchanged.sanctuaryEmissiveScale,
                            "zero and full-cycle phase must preserve default output exactly");
            }
        }
    }
    const auto fallback = evaluateProceduralDynamicFrame(2.0f, true);
    for (float time : {10000000.0f, -10000000.0f}) {
        const auto actual = evaluateProceduralDynamicFrame(
            time, true, 1.0f, ProceduralPerformanceTier::Low, false, true, 9.0f, true, 0.25f);
        float reduced = std::fmod(time, 9.0f);
        if (reduced < 0.0f) reduced += 9.0f;
        const auto reference = evaluateProceduralDynamicFrame(
            reduced, true, 1.0f, ProceduralPerformanceTier::Low, false, true, 9.0f, true, 0.25f);
        require(actual.breathingEnvelope == reference.breathingEnvelope &&
                actual.sanctuaryCounterPhase == reference.sanctuaryCounterPhase,
                "phase offset must retain long-session cycle precision");
    }
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        const auto state = evaluateProceduralDynamicFrame(
            2.0f, true, 1.0f, ProceduralPerformanceTier::Med, true, true, 6.0f, true, bad);
        require(state.emissiveScale == fallback.emissiveScale &&
                state.sanctuaryEmissiveScale == fallback.sanctuaryEmissiveScale,
                "non-finite direct phase must fall back to zero");
    }
    const auto inactive = evaluateProceduralDynamicFrame(
        2.0f, false, 1.0f, ProceduralPerformanceTier::Med, true, true, 6.0f, true, 0.5f);
    require(inactive.emissiveScale == 1.0f && inactive.sanctuaryEmissiveScale == 1.0f,
            "phase must not enable disabled animation");
}

void checkRandomUnitInterval() {
    using mdojo::procedural::ProceduralDojoRng;
    // SplitMix64 is bijective: these seeds yield exactly the indicated first
    // raw outputs, so the rounding edge is exercised without random sampling.
    constexpr std::uint64_t maxSeed = 0x31628af67b2131abULL;
    constexpr std::uint64_t zeroSeed = 0x61c8864680b583ebULL;
    constexpr std::uint64_t halfSeed = 0x2fedf1efce1d5545ULL;
    require(ProceduralDojoRng(maxSeed).nextU64() == UINT64_MAX &&
                ProceduralDojoRng(zeroSeed).nextU64() == 0 &&
                ProceduralDojoRng(halfSeed).nextU64() == (1ULL << 63),
            "random boundary fixture must generate its exact raw values");
    require(ProceduralDojoRng(maxSeed).nextFloat01() == 0x1.fffffep-1f &&
                ProceduralDojoRng(maxSeed).nextBool(1.0f) &&
                ProceduralDojoRng(zeroSeed).nextFloat01() == 0.0f &&
                ProceduralDojoRng(halfSeed).nextFloat01() == 0.5f,
            "random float must remain half-open without changing interior values");
    require(ProceduralDojoRng::radicalInverseVdC(UINT32_MAX) == 0x1.fffffep-1f &&
                ProceduralDojoRng::radicalInverseVdC(0) == 0.0f &&
                ProceduralDojoRng::radicalInverseVdC(1) == 0.5f,
            "radical inverse must remain half-open without changing interior values");

    // This pair produces the largest possible clamped radical inverse and
    // shift. Their sum is 2 - 2^-23, so it cannot round to 2 after clamping.
    constexpr std::uint32_t boundaryId = 0x61c88646u;
    constexpr std::uint64_t boundarySeed = 0x9dd57822337c973dULL;
    constexpr auto scramble = ProceduralDojoRng::mix64(
        boundarySeed ^ (static_cast<std::uint64_t>(boundaryId) * 0xbf58476d1ce4e5b9ULL));
    require(scramble == UINT64_MAX &&
                ProceduralDojoRng::radicalInverseVdC(boundaryId ^ 0x9e3779b9u) == 0x1.fffffep-1f &&
                ProceduralDojoRng::anchorActivationRank01(boundarySeed, boundaryId) == 0x1.fffffcp-1f,
            "maximum rank inputs must wrap to a value strictly below one");
    for (std::uint64_t seed : {std::uint64_t{0}, std::uint64_t{42}, boundarySeed}) {
        for (std::uint32_t id = 0; id < 256; ++id) {
            const float rank = ProceduralDojoRng::anchorActivationRank01(seed, id);
            require(std::isfinite(rank) && rank >= 0.0f && rank < 1.0f &&
                        rank == ProceduralDojoRng::anchorActivationRank01(seed, id),
                    "activation rank must be bounded and repeatable");
            bool active = false;
            for (float density : {0.0f, 0.2f, 0.8f, 1.2f, 1.6f}) {
                const bool next = ProceduralDojoRng::isAnchorActiveForDensity(seed, id, density);
                require(!active || next, "increasing density must not deactivate an anchor");
                active = next;
            }
            require(active, "reference density must admit every anchor");
        }
    }
}

void checkDecorationAppendTransaction() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using mgfx::math::mat4;
    const auto makeRoom = [] {
        mgfx::scene::Scene scene;
        scene.sourcePath = "append-room-fixture";
        scene.metadata.emplace("keep", "room");
        scene.textures.emplace_back();
        scene.textures.back().uri = "base-texture";
        scene.materials.emplace_back();
        scene.materials.back().name = "base-material";
        scene.meshes.emplace_back();
        auto& mesh = scene.meshes.back();
        mesh.vertices.resize(3);
        mesh.vertices[0].position = {100, 0, 0};
        mesh.vertices[1].position = {101, 0, 0};
        mesh.vertices[2].position = {100, 1, 0};
        mesh.indices = {0, 1, 2};
        scene.objects.emplace_back();
        scene.objects.back().name = "base-object";
        scene.objects.back().mesh = scene.objects.back().material = 0;
        scene.lights.emplace_back();
        scene.lights.back().radiance = 2.5f;
        return scene;
    };
    const auto reference = makeRoom();
    const auto checkPrefix = [&](const auto& room) {
        require(room.sourcePath == reference.sourcePath && room.metadata == reference.metadata &&
                    room.textures.front().uri == reference.textures.front().uri &&
                    room.materials.front().name == reference.materials.front().name &&
                    room.meshes.front().indices == reference.meshes.front().indices &&
                    room.objects.front().name == reference.objects.front().name &&
                    room.objects.front().mesh == 0 && room.objects.front().material == 0 &&
                    room.lights.front().radiance == 2.5f,
                "decoration append must preserve original room identity and index owners");
    };
    ProceduralRoomDecorationConfig cfg;
    cfg.seed = 42;
    cfg.maxIterativePasses = 1;
    cfg.maxCrystalClusters = cfg.maxBotanyClusters = 1;
    cfg.shardsPerCluster = 1;
    cfg.maxGeodeFractures = cfg.maxConduitVineSpans = cfg.maxToriiLanterns = 0;
    cfg.enableStructuralOrnaments = cfg.enableZenGardenStones = false;
    cfg.enableGeodeFractures = cfg.enableConduitVines = cfg.enableToriiLanterns = false;
    cfg.generateProceduralTextures = false;
    cfg.maxBioluminescentLights = 1;
    const DojoRoomEnvelope envelope;

    auto successful = makeRoom();
    std::size_t allocations = 0;
    {
        AppendAllocationScope scope;
        const auto stats = extendRoomSceneWithDecorations(successful, mat4(1.0f), envelope, nullptr, cfg);
        allocations = appendAllocationCount;
        require(stats.crystalClusterCount > 0 && stats.botanyClusterCount > 0,
                "append fixture must exercise both material/object families");
    }
    checkPrefix(successful);
    require(successful.objects.size() > reference.objects.size() + 1 && allocations >= 6,
            "append fixture must contain multiple appended draws and late allocations");
    require(std::is_sorted(successful.objects.begin() + 1, successful.objects.end(),
                [](const auto& a, const auto& b) { return a.material < b.material; }),
            "the producer's material order must survive rebasing and append");
    for (auto object = successful.objects.begin() + 1; object != successful.objects.end(); ++object) {
        require(object->mesh >= 1 && static_cast<std::size_t>(object->mesh) < successful.meshes.size() &&
                    object->material >= 1 && static_cast<std::size_t>(object->material) < successful.materials.size(),
                "appended objects must reference appended mesh/material owners");
    }

    // Measure the real path, then reject its last six allocation attempts.
    // stable_sort may contain a failed nothrow allocation and complete via its
    // in-place fallback. That must yield the same result, not a partial append.
    // Texture synthesis is off, so caches cannot change the allocation trace.
    std::size_t propagatedFailures = 0;
    for (std::size_t fail = allocations - 6; fail < allocations; ++fail) {
        auto room = makeRoom();
        bool rejected = false;
        {
            AppendAllocationScope scope(fail);
            try {
                (void)extendRoomSceneWithDecorations(room, mat4(1.0f), envelope, nullptr, cfg);
            } catch (const std::bad_alloc&) {
                rejected = true;
            }
        }
        if (!rejected) {
            checkPrefix(room);
            require(room.textures.size() == successful.textures.size() &&
                        room.materials.size() == successful.materials.size() &&
                        room.meshes.size() == successful.meshes.size() &&
                        room.objects.size() == successful.objects.size() &&
                        room.lights.size() == successful.lights.size() &&
                        std::equal(room.objects.begin(), room.objects.end(), successful.objects.begin(),
                            [](const auto& a, const auto& b) {
                                return std::tie(a.name, a.mesh, a.material, a.transform, a.instanceTransforms,
                                           a.instanceTints, a.instancePbrOverrides, a.castShadows, a.metadata) ==
                                       std::tie(b.name, b.mesh, b.material, b.transform, b.instanceTransforms,
                                           b.instanceTints, b.instancePbrOverrides, b.castShadows, b.metadata);
                            }), "contained allocation failure must still produce the complete equivalent append");
            continue;
        }
        ++propagatedFailures;
        require(room.textures.size() == reference.textures.size() &&
                    room.materials.size() == reference.materials.size() &&
                    room.meshes.size() == reference.meshes.size() &&
                    room.objects.size() == reference.objects.size() &&
                    room.lights.size() == reference.lights.size(),
                "late allocation failure must preserve logical room contents");
        checkPrefix(room);
    }
    require(propagatedFailures >= 4,
            "fault sweep must exercise the four nonempty destination reservations");
}

void checkTexturedDecorationAppendTransaction() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using mgfx::math::mat4;
    mgfx::scene::Scene original;
    original.sourcePath = "textured-append-fixture";
    original.metadata.emplace("keep", "textured-room");
    original.textures.push_back(makeSciFiPanelNormalTexture(16, 1234));
    original.materials.emplace_back();
    original.materials.back().name = "original-material";
    original.materials.back().normal = 0;
    original.meshes.emplace_back();
    original.meshes.back().name = "original-mesh";
    original.meshes.back().vertices.resize(3);
    original.meshes.back().vertices[0].position = {100, 0, 0};
    original.meshes.back().vertices[1].position = {101, 0, 0};
    original.meshes.back().vertices[2].position = {100, 1, 0};
    original.meshes.back().indices = {0, 1, 2};
    original.objects.emplace_back();
    original.objects.back().name = "original-object";
    original.objects.back().mesh = original.objects.back().material = 0;
    original.lights.emplace_back();
    original.lights.back().label = "original-light";
    original.lights.back().radiance = 2.5f;

    ProceduralRoomDecorationConfig cfg;
    cfg.seed = 42;
    cfg.maxIterativePasses = 1;
    cfg.maxCrystalClusters = cfg.maxBotanyClusters = cfg.shardsPerCluster = 1;
    cfg.maxGeodeFractures = cfg.maxConduitVineSpans = cfg.maxToriiLanterns = 0;
    cfg.enableStructuralOrnaments = cfg.enableZenGardenStones = false;
    cfg.enableGeodeFractures = cfg.enableConduitVines = cfg.enableToriiLanterns = false;
    cfg.generateProceduralTextures = true;
    cfg.textureResolution = 16;
    cfg.synthesizeBioluminescentLights = true;
    cfg.maxBioluminescentLights = 1;
    const DojoRoomEnvelope envelope;

    // Hold the real payloads alive and warm synthesis caches outside fault scope.
    const auto generated = buildProceduralRoomDecorations(
        original, mat4(1.0f), envelope, nullptr, cfg);
    require(generated.scene.textures.size() == 5 && generated.scene.lights.size() == 1,
            "textured append fixture must emit both texture families and a light");
    auto expectedTextures = original.textures;
    expectedTextures.insert(expectedTextures.end(), generated.scene.textures.begin(), generated.scene.textures.end());
    auto expectedObjects = original.objects;
    for (auto object : generated.scene.objects) {
        ++object.mesh;
        ++object.material;
        expectedObjects.push_back(std::move(object));
    }
    auto expectedLights = original.lights;
    expectedLights.insert(expectedLights.end(), generated.scene.lights.begin(), generated.scene.lights.end());
    const auto sizes = [](const auto& room) {
        return std::array{room.textures.size(), room.materials.size(), room.meshes.size(),
                          room.objects.size(), room.lights.size()};
    };
    const auto capacities = [](const auto& room) {
        return std::array{room.textures.capacity(), room.materials.capacity(), room.meshes.capacity(),
                          room.objects.capacity(), room.lights.capacity()};
    };
    auto expectedSizes = sizes(original);
    const auto addedSizes = sizes(generated.scene);
    for (std::size_t i = 0; i < expectedSizes.size(); ++i) expectedSizes[i] += addedSizes[i];
    const auto sameMesh = [](const auto& a, const auto& b) {
        return a.name == b.name && a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
            a.preparedTriangleSourceOrdinals == b.preparedTriangleSourceOrdinals &&
            std::equal(a.vertices.begin(), a.vertices.end(), b.vertices.begin(), [](const auto& x, const auto& y) {
                return std::tie(x.position, x.normal, x.uv, x.color, x.tangent, x.joints, x.weights) ==
                       std::tie(y.position, y.normal, y.uv, y.color, y.tangent, y.joints, y.weights);
            }) && a.chunks.size() == b.chunks.size() &&
            std::equal(a.chunks.begin(), a.chunks.end(), b.chunks.begin(), [](const auto& x, const auto& y) {
                return x.firstIndex == y.firstIndex && x.indexCount == y.indexCount &&
                    x.bounds.center == y.bounds.center && x.bounds.radius == y.bounds.radius;
            });
    };
    const auto sameObject = [](const auto& a, const auto& b) {
        return std::tie(a.name, a.mesh, a.material, a.transform, a.instanceTransforms,
                        a.instanceTints, a.instancePbrOverrides, a.castShadows, a.metadata) ==
               std::tie(b.name, b.mesh, b.material, b.transform, b.instanceTransforms,
                        b.instanceTints, b.instancePbrOverrides, b.castShadows, b.metadata);
    };
    const auto sameLight = [](const auto& a, const auto& b) {
        return std::tie(a.kind, a.label, a.positionOrDirection, a.color, a.radiance,
                        a.rangeMeters, a.falloffExponent, a.isStatic) ==
               std::tie(b.kind, b.label, b.positionOrDirection, b.color, b.radiance,
                        b.rangeMeters, b.falloffExponent, b.isStatic);
    };
    const auto checkPrefix = [&](const auto& room) {
        require(room.sourcePath == original.sourcePath && room.metadata == original.metadata &&
                    room.textures.front().uri == original.textures.front().uri &&
                    room.textures.front().preparedPayload == original.textures.front().preparedPayload &&
                    room.textures.front().verifiedContentSha256 == original.textures.front().verifiedContentSha256 &&
                    room.materials.front().name == original.materials.front().name &&
                    materialTextureBindings(room.materials.front()) == materialTextureBindings(original.materials.front()) &&
                    sameMesh(room.meshes.front(), original.meshes.front()) &&
                    sameObject(room.objects.front(), original.objects.front()) &&
                    sameLight(room.lights.front(), original.lights.front()),
                "textured append must preserve original logical contents and payload identity");
    };
    auto successful = original;
    const auto before = capacities(successful);
    std::size_t allocations = 0;
    {
        AppendAllocationScope scope;
        (void)extendRoomSceneWithDecorations(successful, mat4(1.0f), envelope, nullptr, cfg);
        allocations = appendAllocationCount;
    }
    const auto checkComplete = [&](const auto& room) {
        checkPrefix(room);
        require(sizes(room) == expectedSizes, "textured retry must publish every complete table");
        checkTexturePayloads(room, expectedTextures);
        for (std::size_t i = 0; i < generated.scene.materials.size(); ++i) {
            const auto& source = generated.scene.materials[i];
            const auto& actual = room.materials[i + 1];
            auto bindings = materialTextureBindings(source);
            for (auto& binding : bindings) if (binding >= 0) ++binding;
            require(actual.name == source.name && materialTextureBindings(actual) == bindings &&
                        actual.baseColorFactor == source.baseColorFactor &&
                        actual.emissiveFactor == source.emissiveFactor &&
                        actual.roughnessFactor == source.roughnessFactor &&
                        actual.metallicFactor == source.metallicFactor,
                    "textured append must retain factors and offset actual texture references");
        }
        require(std::equal(room.meshes.begin() + 1, room.meshes.end(), generated.scene.meshes.begin(), sameMesh) &&
                    std::equal(room.objects.begin(), room.objects.end(), expectedObjects.begin(), sameObject) &&
                    std::equal(room.lights.begin(), room.lights.end(), expectedLights.begin(), sameLight),
                "textured retry must retain exact geometry, references, order and capped lights");
    };
    const auto after = capacities(successful);
    const auto completeSizes = sizes(successful);
    const auto originalSizes = sizes(original);
    for (std::size_t table = 0; table < before.size(); ++table) {
        require(completeSizes[table] > originalSizes[table] && completeSizes[table] > before[table] &&
                    after[table] > before[table],
                "textured fixture must force growth of all five destination tables");
    }
    require(allocations >= before.size(), "textured fixture must reach five destination reservations");
    checkComplete(successful);

    // The final five allocations reserve textures/materials/meshes/objects/lights.
    // Capacity transitions identify the actual failed table, rather than merely
    // assuming any late bad_alloc exercised the intended reservation boundary.
    for (std::size_t table = 0; table < before.size(); ++table) {
        auto room = original;
        const auto initialCapacities = capacities(room);
        require(initialCapacities == before, "fault fixtures must start with identical table capacities");
        bool rejected = false;
        {
            AppendAllocationScope scope(allocations - before.size() + table);
            try {
                (void)extendRoomSceneWithDecorations(room, mat4(1.0f), envelope, nullptr, cfg);
            } catch (const std::bad_alloc&) {
                rejected = true;
            }
        }
        require(rejected, "each textured destination reservation must propagate the injected failure");
        require(sizes(room) == originalSizes, "textured reservation failure must not partially append");
        checkPrefix(room);
        const auto failedCapacities = capacities(room);
        for (std::size_t i = 0; i < before.size(); ++i) {
            require(i < table ? failedCapacities[i] > initialCapacities[i]
                              : failedCapacities[i] == initialCapacities[i],
                    "capacity transitions must identify each of the five failed reservations");
        }
        checkTexturePayloads(room, original.textures);
        (void)extendRoomSceneWithDecorations(room, mat4(1.0f), envelope, nullptr, cfg);
        checkComplete(room);
    }
}

void checkDecorationPlacementTransaction() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using mgfx::math::mat4;
    using mgfx::math::vec3;
    using mgfx::math::vec4;
    const auto makeRoom = [] {
        mgfx::scene::Scene room;
        room.sourcePath = "placement-transaction-fixture";
        room.metadata.emplace("keep", "source");
        room.textures.emplace_back();
        room.textures.back().uri = "original-texture";
        room.materials.emplace_back();
        room.materials.back().name = "original-material";
        room.materials.back().baseColor = 0;
        room.meshes.emplace_back();
        auto& mesh = room.meshes.back();
        mesh.name = "original-mesh";
        mesh.vertices.resize(3);
        mesh.vertices[0].position = {100, 0, 0};
        mesh.vertices[1].position = {101, 0, 0};
        mesh.vertices[2].position = {100, 1, 0};
        mesh.indices = {0, 1, 2}; // Outside the probe range for the ordinary placements.
        room.objects.emplace_back();
        room.objects.back().name = "original-object";
        room.objects.back().mesh = room.objects.back().material = 0;
        room.lights.emplace_back();
        room.lights.back().label = "original-light";
        room.lights.back().kind = mgfx::pbr::LightKind::Point;
        room.lights.back().positionOrDirection = {2, 3, 4};
        room.lights.back().radiance = 2.5f;
        return room;
    };
    const auto original = makeRoom();
    const auto storage = [](const auto& room) {
        return std::tuple{
            room.textures.data(), room.textures.size(), room.textures.capacity(),
            room.materials.data(), room.materials.size(), room.materials.capacity(),
            room.meshes.data(), room.meshes.size(), room.meshes.capacity(),
            room.objects.data(), room.objects.size(), room.objects.capacity(),
            room.lights.data(), room.lights.size(), room.lights.capacity()};
    };
    const auto checkPrefix = [&](const auto& room) {
        require(room.sourcePath == original.sourcePath && room.metadata == original.metadata &&
                    room.textures.front().uri == original.textures.front().uri &&
                    room.materials.front().name == original.materials.front().name &&
                    materialTextureBindings(room.materials.front()) == materialTextureBindings(original.materials.front()) &&
                    room.meshes.front().name == original.meshes.front().name &&
                    room.meshes.front().indices == original.meshes.front().indices &&
                    room.meshes.front().vertices.size() == original.meshes.front().vertices.size() &&
                    std::equal(room.meshes.front().vertices.begin(), room.meshes.front().vertices.end(),
                        original.meshes.front().vertices.begin(), [](const auto& a, const auto& b) {
                            return std::tie(a.position, a.normal, a.uv, a.color, a.tangent, a.joints, a.weights) ==
                                   std::tie(b.position, b.normal, b.uv, b.color, b.tangent, b.joints, b.weights);
                        }) &&
                    room.objects.front().name == original.objects.front().name &&
                    room.objects.front().mesh == 0 && room.objects.front().material == 0 &&
                    room.objects.front().transform == original.objects.front().transform &&
                    room.objects.front().instanceTransforms == original.objects.front().instanceTransforms &&
                    room.lights.front().label == original.lights.front().label &&
                    room.lights.front().positionOrDirection == original.lights.front().positionOrDirection &&
                    room.lights.front().radiance == original.lights.front().radiance,
                "placement transaction must preserve source table values and references");
    };
    ProceduralRoomDecorationConfig cfg;
    cfg.seed = 42;
    cfg.maxIterativePasses = 1;
    cfg.maxCrystalClusters = cfg.maxBotanyClusters = cfg.shardsPerCluster = 1;
    cfg.maxGeodeFractures = cfg.maxConduitVineSpans = cfg.maxToriiLanterns = 0;
    cfg.enableStructuralOrnaments = cfg.enableZenGardenStones = false;
    cfg.enableGeodeFractures = cfg.enableConduitVines = cfg.enableToriiLanterns = false;
    cfg.generateProceduralTextures = false;
    cfg.maxBioluminescentLights = 1;
    const DojoRoomEnvelope envelope;
    const auto reject = [&](const mat4& placement, const DojoRoomEnvelope& bounds,
                            const char* diagnostic) {
        auto room = makeRoom();
        const auto before = storage(room);
        bool rejected = false;
        try {
            (void)extendRoomSceneWithDecorations(room, placement, bounds, nullptr, cfg);
        } catch (const std::invalid_argument& error) {
            rejected = true;
            // Isolate admission vs instance vs light failure; runtime recovery
            // still uses the typed exception, never this diagnostic string.
            require(std::string_view(error.what()).find(diagnostic) != std::string_view::npos,
                    "placement fixture rejected at an unintended stage");
        }
        require(rejected, "invalid placement must reject the append transaction");
        require(storage(room) == before, "placement rejection must preserve every table's storage/size/capacity");
        checkPrefix(room);
    };

    std::vector<mat4> invalid;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity(),
                              -std::numeric_limits<float>::infinity()}) {
                mat4 placement(1.0f);
                placement[column][row] = bad;
                invalid.push_back(placement);
            }
        }
    }
    for (int column = 0; column < 4; ++column) {
        mat4 projective(1.0f);
        projective[column][3] = column == 3 ? 2.0f : 0.25f;
        invalid.push_back(projective);
    }
    for (const auto& placement : invalid) reject(placement, envelope, "finite affine");
    for (int axis = 0; axis < 3; ++axis) {
        mat4 singular(1.0f);
        singular[axis][axis] = 0.0f;
        reject(singular, envelope, "finite inverse");
        invalid.push_back(singular);
    }
    // A linear dependency with no zero column exercises a different singular shape.
    mat4 dependent(1.0f);
    dependent[1] = dependent[0];
    reject(dependent, envelope, "finite inverse");
    invalid.push_back(dependent);

    auto omitted = cfg;
    omitted.maxIterativePasses = 0;
    for (const auto& placement : invalid) {
        auto room = makeRoom();
        const auto before = storage(room);
        ProceduralRoomDecorationStats stats;
        std::size_t allocations = 0;
        {
            AppendAllocationScope scope;
            stats = extendRoomSceneWithDecorations(room, placement, envelope, nullptr, omitted);
            allocations = appendAllocationCount;
        }
        require(allocations == 0 && stats.activeIterativePasses == 0 && stats.totalVertices == 0 &&
                    stats.emittedBioluminescentLights == 0 && storage(room) == before,
                "zero-pass append must omit placement validation, allocations and target mutation");
        checkPrefix(room);
    }

    // Finite inverse (~1e30) but a room-space translation overflows on rebasing.
    mat4 instanceOverflow(1.0f);
    instanceOverflow[0][0] = 1e-30f;
    auto wide = envelope;
    wide.halfX = 1e10f;
    reject(instanceOverflow, wide, "nonfinite instance");
    // Instance y=9.95 / 3e-38 fits in float; its crystal light y=10.30 does not.
    // This must reach light validation after all object matrices were admitted.
    mat4 lightOverflow(1.0f);
    lightOverflow[1][1] = 3e-38f;
    auto raised = envelope;
    raised.floorY = 9.5f;
    raised.ceilingY = 15.0f;
    reject(lightOverflow, raised, "nonfinite light");

    // room[r] = scale[r] * scene[axis[r]] + offset[r]. Invert by scalar
    // division/permutation, independently of GLM's production matrix inverse.
    struct Placement { std::array<int, 3> axis; vec3 scale; vec3 offset; };
    const std::array placements{
        Placement{{0, 1, 2}, {1, 1, 1}, {0, 0, 0}},
        Placement{{0, 1, 2}, {1, 1, 1}, {2, -3, 1}},
        Placement{{2, 1, 0}, {-1, 1, 1}, {0, 0, 0}},
        Placement{{0, 1, 2}, {2, 4, 0.5f}, {1, -2, 3}},
        Placement{{0, 1, 2}, {-2, 1, 0.5f}, {-1, 2, -3}}};
    const auto near = [](float a, float b) {
        return std::isfinite(a) && std::isfinite(b) &&
            std::abs(a - b) <= 2e-5f * std::max(1.0f, std::abs(b));
    };
    for (const auto& spec : placements) {
        mat4 placement(0.0f);
        placement[3][3] = 1.0f;
        for (int r = 0; r < 3; ++r) {
            placement[spec.axis[r]][r] = spec.scale[r];
            placement[3][r] = spec.offset[r];
        }
        const auto unplace = [&](vec4 v) {
            vec4 result(0.0f, 0.0f, 0.0f, v.w);
            for (int r = 0; r < 3; ++r)
                result[spec.axis[r]] = (v[r] - v.w * spec.offset[r]) / spec.scale[r];
            return result;
        };
        auto room = makeRoom();
        const auto generated = buildProceduralRoomDecorations(room, placement, envelope, nullptr, cfg);
        require(generated.scene.objects.size() > 1 && generated.scene.lights.size() == 1,
                "valid-placement fixture must exercise multiple objects and a retained light");
        const auto stats = extendRoomSceneWithDecorations(room, placement, envelope, nullptr, cfg);
        checkPrefix(room);
        require(room.textures.size() == original.textures.size() &&
                    room.materials.size() == original.materials.size() + generated.scene.materials.size() &&
                    room.meshes.size() == original.meshes.size() + generated.scene.meshes.size() &&
                    room.objects.size() == original.objects.size() + generated.scene.objects.size() &&
                    room.lights.size() == original.lights.size() + generated.scene.lights.size() &&
                    stats.totalVertices == generated.stats.totalVertices &&
                    stats.totalSubmittedTriangles == generated.stats.totalSubmittedTriangles,
                "valid placement must retain complete generated tables and geometry accounting");
        for (std::size_t i = 0; i < generated.scene.objects.size(); ++i) {
            const auto& expected = generated.scene.objects[i];
            const auto& actual = room.objects[i + 1];
            require(actual.name == expected.name && actual.mesh == expected.mesh + 1 &&
                        actual.material == expected.material + 1 && actual.instanceTints == expected.instanceTints &&
                        !expected.instanceTransforms.empty() &&
                        actual.instanceTransforms.size() == expected.instanceTransforms.size(),
                    "placement must preserve object order, instance data and rebased resource references");
            for (std::size_t j = 0; j < expected.instanceTransforms.size(); ++j) {
                for (int column = 0; column < 4; ++column) {
                    const auto oracle = unplace(expected.instanceTransforms[j][column]);
                    for (int row = 0; row < 4; ++row)
                        require(near(actual.instanceTransforms[j][column][row], oracle[row]),
                                "rebased instances must match the independent scalar inverse");
                }
            }
        }
        const auto& light = room.lights.back();
        const auto& source = generated.scene.lights.front();
        const auto oracle = unplace(vec4(source.positionOrDirection, 1.0f));
        require(light.kind == source.kind && light.label == source.label && light.color == source.color &&
                    light.radiance == source.radiance && light.rangeMeters == source.rangeMeters &&
                    near(light.positionOrDirection.x, oracle.x) && near(light.positionOrDirection.y, oracle.y) &&
                    near(light.positionOrDirection.z, oracle.z),
                "retained lights must use scene coordinates while preserving authored lighting intent");
    }
}

void checkDecorationMeshDemand() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    const mgfx::scene::Scene empty;
    const DojoRoomEnvelope envelope;
    struct Observation {
        ProceduralRoomDecorationBuildResult built;
        std::size_t allocations = 0;
        std::size_t bytes = 0;
    };
    const auto measure = [&](const auto& cfg) {
        Observation observation;
        {
            AppendAllocationScope scope;
            observation.built = buildProceduralRoomDecorations(
                empty, mgfx::math::mat4(1.0f), envelope, nullptr, cfg);
            observation.allocations = appendAllocationCount;
            observation.bytes = appendAllocationBytes;
        }
        return observation;
    };
    const auto object = [](const auto& scene, std::string_view name) -> const mgfx::scene::SceneObject& {
        const auto found = std::find_if(scene.objects.begin(), scene.objects.end(),
            [&](const auto& value) { return value.name == name; });
        require(found != scene.objects.end(), "mesh-demand fixture must emit the required object");
        return *found;
    };
    const auto sameGeometry = [](const auto& a, const auto& b) {
        return a.name == b.name && a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
            std::equal(a.vertices.begin(), a.vertices.end(), b.vertices.begin(), [](const auto& x, const auto& y) {
                return std::tie(x.position, x.normal, x.uv, x.color, x.tangent, x.joints, x.weights) ==
                       std::tie(y.position, y.normal, y.uv, y.color, y.tangent, y.joints, y.weights);
            });
    };
    const auto checkAccounting = [](const auto& built) {
        const auto& scene = built.scene;
        require(!scene.objects.empty() && scene.objects.size() == scene.meshes.size() &&
                    scene.textures.empty() && scene.lights.empty(),
                "mesh-demand fixture must contain nonempty dedicated meshes without textures/lights");
        std::size_t vertices = 0, submittedTriangles = 0;
        for (const auto& value : scene.objects) {
            require(value.mesh >= 0 && static_cast<std::size_t>(value.mesh) < scene.meshes.size() &&
                        value.material >= 0 && static_cast<std::size_t>(value.material) < scene.materials.size() &&
                        !value.instanceTransforms.empty(),
                    "mesh-demand output must retain valid mesh/material references and real instances");
            const auto& mesh = scene.meshes[value.mesh];
            require(!mesh.vertices.empty() && !mesh.indices.empty(), "emitted mesh must contain geometry");
            vertices += mesh.vertices.size();
            submittedTriangles += mesh.indices.size() / 3 * value.instanceTransforms.size();
        }
        require(vertices == built.stats.totalVertices && submittedTriangles == built.stats.totalSubmittedTriangles,
                "mesh-demand output must preserve prototype and submitted geometry accounting");
    };
    constexpr std::string_view cavityName = "procedural-decorations/geode-fracture-cavities";
    constexpr std::string_view liningName = "procedural-decorations/geode-druzy-crystals";
    constexpr std::string_view shardName = "procedural-decorations/crystal-clusters";
    // Pinned independently using uint64 FNV/Murmur hashing and SplitMix arithmetic:
    // crystal-domain draw 1 selects palette, draw 2 reserves shards, draw 3 is geode.
    // Never derive this oracle by asking the current generator for its chosen seed.
    for (const auto& [seed, geodeSeed] : {
             std::pair{UINT64_C(42), UINT64_C(0x33736f76587d49e3)},
             std::pair{UINT64_C(17), UINT64_C(0x9612ac879c87fe31)}}) {
        ProceduralRoomDecorationConfig cfg;
        cfg.seed = seed;
        cfg.crystalMountDensity = 0.0f;
        cfg.maxCrystalClusters = cfg.maxGeodeFractures = cfg.shardsPerCluster = 1;
        cfg.maxBotanyClusters = cfg.maxConduitVineSpans = cfg.maxToriiLanterns = 0;
        cfg.enableBotany = cfg.enableStructuralOrnaments = false;
        cfg.enableZenGardenStones = cfg.enableZenAlcoveMonoliths = cfg.enableZenTsukubaiBasins = false;
        cfg.enableConduitVines = cfg.enableToriiLanterns = cfg.enableSporeTendrils = false;
        cfg.generateProceduralTextures = cfg.synthesizeBioluminescentLights = false;
        mgfx::scene::MeshData expectedCavity, expectedLining;
        buildCrystallineGeodeFractureMeshes(geodeSeed, expectedCavity, expectedLining);
        require(!expectedCavity.indices.empty() && !expectedLining.indices.empty(),
                "public complete geode builder must retain both nonempty prototypes");
        for (std::uint32_t passes : {1u, 2u}) {
            cfg.maxIterativePasses = passes;
            cfg.crystalRadialSides = 4;
            const auto low = measure(cfg);
            cfg.crystalRadialSides = 12;
            const auto high = measure(cfg);
            require(low.allocations > 0 && low.bytes > 0 && low.allocations == high.allocations &&
                        low.bytes == high.bytes,
                    "unused shard tessellation must not change allocation count or requested bytes");
            const auto& a = low.built;
            const auto& b = high.built;
            checkAccounting(a);
            checkAccounting(b);
            require(a.mounts.crystalMounts.empty() && a.mounts.alcoveSpecimenMounts.empty() &&
                        a.mounts.geodeFractureMounts.size() == 1 && a.stats.crystalClusterCount == 0 &&
                        a.stats.geodeFractureCavityCount == 1 && a.scene.objects.size() == passes &&
                        b.scene.objects.size() == a.scene.objects.size() &&
                        b.scene.materials.size() == a.scene.materials.size(),
                    "mesh-demand fixture must isolate one geode without primary or hero shards");
            for (std::size_t i = 0; i < a.scene.objects.size(); ++i) {
                const auto& x = a.scene.objects[i];
                const auto& y = b.scene.objects[i];
                require(std::tie(x.name, x.mesh, x.material, x.transform, x.instanceTransforms,
                                 x.instanceTints, x.instancePbrOverrides, x.castShadows, x.windSway, x.metadata) ==
                            std::tie(y.name, y.mesh, y.material, y.transform, y.instanceTransforms,
                                     y.instanceTints, y.instancePbrOverrides, y.castShadows, y.windSway, y.metadata) &&
                            sameGeometry(a.scene.meshes[x.mesh], b.scene.meshes[y.mesh]),
                        "unused shard tessellation must preserve exact emitted geometry and instance order");
                const auto& m = a.scene.materials[x.material];
                const auto& n = b.scene.materials[y.material];
                require(std::tie(m.name, m.baseColorFactor, m.emissiveFactor, m.metallicFactor,
                                 m.roughnessFactor, m.iridescenceFactor) ==
                            std::tie(n.name, n.baseColorFactor, n.emissiveFactor, n.metallicFactor,
                                     n.roughnessFactor, n.iridescenceFactor) &&
                            materialTextureBindings(m) == materialTextureBindings(n),
                        "unused shard tessellation must preserve material associations and intent");
            }
            const auto& cavity = object(a.scene, cavityName);
            require(sameGeometry(a.scene.meshes[cavity.mesh], expectedCavity),
                    "geode cavity must retain the pinned seed sequence after omitted shard synthesis");
            require(a.stats.geodeDruzyShardInstances == (passes == 2 ? 15u : 0u),
                    "only pass two may emit the geode lining's fifteen shard instances");
            if (passes == 2) {
                const auto& lining = object(a.scene, liningName);
                require(lining.instanceTransforms == cavity.instanceTransforms &&
                            sameGeometry(a.scene.meshes[lining.mesh], expectedLining),
                        "pass-two lining must retain public prototype geometry and cavity placement");
            }
        }
        // Positive control: the same tessellation knob must affect real shard
        // geometry and allocated bytes when the primary consumer is admitted.
        cfg.enableGeodeFractures = false;
        cfg.crystalMountDensity = 1.0f;
        cfg.crystalRadialSides = 4;
        const auto low = measure(cfg);
        cfg.crystalRadialSides = 12;
        const auto high = measure(cfg);
        checkAccounting(low.built);
        checkAccounting(high.built);
        const auto& lowShard = object(low.built.scene, shardName);
        const auto& highShard = object(high.built.scene, shardName);
        require(lowShard.instanceTransforms == highShard.instanceTransforms &&
                    low.built.scene.meshes[lowShard.mesh].vertices.size() <
                        high.built.scene.meshes[highShard.mesh].vertices.size() && low.bytes < high.bytes,
                "admitted shard tessellation must change geometry and validate allocation-byte sensitivity");

        cfg.enableCrystals = false;
        cfg.enableBotany = true;
        cfg.maxBotanyClusters = cfg.fernsPerCluster = cfg.flowersPerCluster = 1;
        const auto botany = measure(cfg);
        checkAccounting(botany.built);
        (void)object(botany.built.scene, "procedural-decorations/planter-stones");
        (void)object(botany.built.scene, "procedural-decorations/fern-rosettes");
    }
}

void checkIndependentGeodeEmission() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    const mgfx::scene::Scene empty;
    const DojoRoomEnvelope envelope;
    const auto findObject = [](const auto& scene, const char* name) -> const mgfx::scene::SceneObject& {
        const auto found = std::find_if(scene.objects.begin(), scene.objects.end(),
            [&](const auto& object) { return object.name == name; });
        require(found != scene.objects.end(), "independent geode fixture must contain the expected object");
        return *found;
    };
    const auto sameGeode = [&](const auto& a, const auto& b, const char* name) {
        const auto& x = findObject(a, name);
        const auto& y = findObject(b, name);
        require(x.transform == y.transform && x.instanceTransforms == y.instanceTransforms &&
                    x.instanceTints == y.instanceTints && x.instancePbrOverrides == y.instancePbrOverrides &&
                    x.castShadows == y.castShadows && x.windSway == y.windSway && x.metadata == y.metadata,
                "primary crystal thinning must preserve independent geode instances");
        const auto& xm = a.meshes.at(x.mesh);
        const auto& ym = b.meshes.at(y.mesh);
        require(xm.indices == ym.indices && xm.vertices.size() == ym.vertices.size() &&
                    std::equal(xm.vertices.begin(), xm.vertices.end(), ym.vertices.begin(),
                        [](const auto& u, const auto& v) {
                            return std::tie(u.position, u.normal, u.uv, u.color, u.tangent, u.joints, u.weights) ==
                                   std::tie(v.position, v.normal, v.uv, v.color, v.tangent, v.joints, v.weights);
                        }), "primary crystal thinning must preserve exact geode prototype geometry");
        const auto& xa = a.materials.at(x.material);
        const auto& ya = b.materials.at(y.material);
        require(std::tie(xa.name, xa.baseColorFactor, xa.metallicFactor, xa.roughnessFactor,
                         xa.emissiveFactor, xa.emissiveStrength, xa.unlit, xa.alphaMode) ==
                    std::tie(ya.name, ya.baseColorFactor, ya.metallicFactor, ya.roughnessFactor,
                         ya.emissiveFactor, ya.emissiveStrength, ya.unlit, ya.alphaMode) &&
                    materialTextureBindings(xa) == materialTextureBindings(ya),
                "primary crystal thinning must preserve geode material intent");
    };
    for (const char* mode : {"lean", "pbr"}) {
        for (std::uint32_t passes : {1u, 2u}) {
            const auto build = [&](float density, bool geodes = true) {
                auto room = parseProceduralDojoUri(
                    std::string("procedural://dojo-room?seed=42&perf=med&mode=") + mode +
                    "&crystalDensity=" + std::to_string(density));
                ProceduralRoomDecorationConfig cfg;
                const auto tier = resolveProceduralRoomRuntimePolicy(
                    room, cfg, Room01sContent::Reference, 32u << 20);
                require(tier == ProceduralPerformanceTier::Med, "geode fixture must retain its tier");
                cfg.maxIterativePasses = passes;
                cfg.maxCrystalClusters = cfg.maxGeodeFractures = 2;
                cfg.shardsPerCluster = 2;
                cfg.enableBotany = cfg.enableStructuralOrnaments = false;
                cfg.enableGeodeFractures = geodes;
                return buildProceduralRoomDecorations(
                    empty, mgfx::math::mat4(1.0f), envelope, nullptr, cfg);
            };
            const auto reference = build(1.0f);
            const auto thinned = build(0.0f);
            require(reference.mounts.alcoveSpecimenMounts.empty() && thinned.mounts.alcoveSpecimenMounts.empty() &&
                        !reference.mounts.crystalMounts.empty() && thinned.mounts.crystalMounts.empty() &&
                        !thinned.mounts.geodeFractureMounts.empty() && reference.stats.geodeFractureCavityCount > 0,
                    "geode fixture must isolate independent mounts without a hero-alcove escape path");
            require(thinned.stats.geodeFractureCavityCount == reference.stats.geodeFractureCavityCount &&
                        thinned.stats.geodeDruzyShardInstances == reference.stats.geodeDruzyShardInstances,
                    "zero primary crystal density must preserve independently enabled geode output");
            require(thinned.stats.crystalClusterCount == 0 && thinned.scene.lights.empty() &&
                        std::none_of(thinned.scene.objects.begin(), thinned.scene.objects.end(),
                            [](const auto& object) { return object.name == "procedural-decorations/crystal-clusters"; }),
                    "retaining geodes must not restore primary crystals or their point lights");
            sameGeode(reference.scene, thinned.scene, "procedural-decorations/geode-fracture-cavities");
            require(reference.scene.materials.size() == 2 &&
                        thinned.scene.materials.size() == (passes == 1 ? 1u : 2u),
                    "pass-one geode-only content must omit the unused crystal material");
            for (std::size_t i = 0; i < thinned.scene.materials.size(); ++i) {
                require(std::any_of(thinned.scene.objects.begin(), thinned.scene.objects.end(),
                            [i](const auto& object) {
                                return object.material >= 0 && static_cast<std::size_t>(object.material) == i;
                            }), "every isolated geode material must have an emitted consumer");
            }
            if (passes == 2) {
                require(thinned.stats.geodeDruzyShardInstances > 0, "pass two must actually exercise druzy emission");
                sameGeode(reference.scene, thinned.scene, "procedural-decorations/geode-druzy-crystals");
            } else {
                require(thinned.stats.geodeDruzyShardInstances == 0, "pass one must omit druzy crystals");
            }
            const auto prepared = prepareSceneForAdoption(thinned.scene);
            require(prepared && prepared->objects.size() == thinned.scene.objects.size(),
                    "independent geode output must retain its CPU preparation path");
            checkReferencedTextures(*prepared);
            const auto disabled = build(0.0f, false);
            require(disabled.stats.geodeFractureCavityCount == 0 && disabled.stats.geodeDruzyShardInstances == 0 &&
                        disabled.scene.objects.empty() && disabled.scene.materials.empty() &&
                        disabled.scene.textures.empty() && disabled.scene.lights.empty(),
                    "disabled geodes and zero primary demand must omit all fixture output");
        }
    }
}

void checkDecorationFamilyDensity() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using Mounts = std::vector<ProceduralDecorationMount>;
    const mgfx::scene::Scene empty;
    const DojoRoomEnvelope envelope;
    const std::string base = "procedural://dojo-room?seed=42&perf=med&mode=lean";
    const auto values = [](const auto& m) {
        return std::tie(m.stableId, m.position, m.normal, m.tangent,
            m.fromExplicitAnchor, m.fromSurfaceProbe, m.isSpecimenAlcove, m.isZenBasin,
            m.isConduitVine, m.isGeodeFracture, m.isToriiLantern, m.passTier, m.densityRank01);
    };
    const auto same = [&](const Mounts& a, const Mounts& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
            [&](const auto& x, const auto& y) { return values(x) == values(y); });
    };
    const auto resolve = [&](const std::string& suffix) {
        auto room = parseProceduralDojoUri(base + suffix);
        ProceduralRoomDecorationConfig decorations;
        const auto tier = resolveProceduralRoomRuntimePolicy(
            room, decorations, Room01sContent::Reference, 32u << 20);
        require(tier == ProceduralPerformanceTier::Med, "family controls must preserve selected tier");
        require(room.seed == 42 && room.featureDensity == 1.0f,
                "family density must not select another room seed or global density");
        return decorations;
    };
    const auto discover = [&](const auto& cfg) {
        return discoverRoomDecorationMounts(empty, mgfx::math::mat4(1.0f), envelope, nullptr, cfg);
    };
    const auto referenceConfig = resolve("");
    const auto reference = discover(referenceConfig);
    require(!reference.crystalMounts.empty() && !reference.botanyMounts.empty(),
            "family density fixture must contain both mount families");
    struct Family {
        const char* option;
        Mounts ProceduralRoomMountDiscoveryResult::*selected;
        Mounts ProceduralRoomMountDiscoveryResult::*other;
    };
    for (const auto& family : {
             Family{"crystalDensity", &ProceduralRoomMountDiscoveryResult::crystalMounts,
                    &ProceduralRoomMountDiscoveryResult::botanyMounts},
             Family{"planterDensity", &ProceduralRoomMountDiscoveryResult::botanyMounts,
                    &ProceduralRoomMountDiscoveryResult::crystalMounts}}) {
        Mounts previous;
        bool sawPartial = false;
        for (float fraction : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            const auto cfg = resolve("&" + std::string(family.option) + "=" + std::to_string(fraction));
            const auto actual = discover(cfg);
            const auto& selected = actual.*family.selected;
            require(fraction != 0.0f || selected.empty(),
                    "zero family density must omit the selected primary mounts");
            require(fraction != 1.0f || same(selected, reference.*family.selected),
                    "unit family density must preserve the existing selected mounts");
            auto cursor = (reference.*family.selected).begin();
            for (const auto& mount : selected) {
                cursor = std::find_if(cursor, (reference.*family.selected).end(),
                    [&](const auto& original) { return values(original) == values(mount); });
                require(cursor != (reference.*family.selected).end(),
                        "thinned mounts must remain an ordered subset of original placement");
                ++cursor;
            }
            for (const auto& retained : previous) {
                require(std::any_of(selected.begin(), selected.end(), [&](const auto& mount) {
                            return values(mount) == values(retained);
                        }), "increasing family density must retain prior mount identities and transforms");
            }
            require(same(actual.*family.other, reference.*family.other) &&
                        same(actual.alcoveSpecimenMounts, reference.alcoveSpecimenMounts) &&
                        same(actual.zenBasinMounts, reference.zenBasinMounts) &&
                        same(actual.conduitVineMounts, reference.conduitVineMounts) &&
                        same(actual.geodeFractureMounts, reference.geodeFractureMounts) &&
                        same(actual.toriiLanternMounts, reference.toriiLanternMounts),
                    "family density must not move or reselect unrelated mounts");
            require(cfg.maxCrystalClusters == referenceConfig.maxCrystalClusters &&
                        cfg.maxBotanyClusters == referenceConfig.maxBotanyClusters,
                    "family density must thin selection without increasing tier capacities");
            sawPartial |= !selected.empty() && selected.size() < (reference.*family.selected).size();
            previous = selected;
        }
        require(sawPartial, "fractional family density must exercise real selective thinning");
        for (const char* invalid : {"nan", "inf", "-inf", "1e99", "0.5junk", "garbage", ""}) {
            const auto actual = discover(resolve("&" + std::string(family.option) + "=0&" +
                                                 family.option + "=" + invalid));
            require((actual.*family.selected).empty(),
                    "invalid family density must preserve the last valid request");
        }
        require((discover(resolve("&" + std::string(family.option) + "=-1")).*family.selected).empty(),
                "negative family density must clamp to zero");
        require(same(discover(resolve("&" + std::string(family.option) + "=4")).*family.selected,
                     reference.*family.selected), "large family density must clamp to one");
        require(same(discover(resolve("&" + std::string(family.option) + "=0&" +
                                      family.option + "=1")).*family.selected, reference.*family.selected),
                "the last valid family density request must win");
        require(same(discover(resolve("&" + std::string(family.option) + "=2.5e-1")).*family.selected,
                     discover(resolve("&" + std::string(family.option) + "=0.25")).*family.selected),
                "family density must accept complete finite scientific notation");
    }

    auto retained = parseProceduralDojoUri(base + "&crystalDensity=0&planterDensity=0.5");
    for (auto tier : {ProceduralPerformanceTier::Low, ProceduralPerformanceTier::Med,
                      ProceduralPerformanceTier::High}) {
        ProceduralRoomDecorationConfig cfg;
        applyPerformanceTierAndDensity(retained, cfg, tier, retained.featureDensity, retained.themePreset);
        require(cfg.crystalMountDensity == 0.0f && cfg.planterMountDensity == 0.5f &&
                    retained.crystalMountDensity == 0.0f && retained.planterMountDensity == 0.5f &&
                    discover(cfg).crystalMounts.empty(),
                "family author intent must survive fresh Low/Med/High tier resolution");
    }
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()}) {
        auto room = parseProceduralDojoUri(base);
        room.crystalMountDensity = room.planterMountDensity = invalid;
        ProceduralRoomDecorationConfig cfg;
        applyPerformanceTierAndDensity(room, cfg, ProceduralPerformanceTier::Med);
        require(cfg.crystalMountDensity == 1.0f && cfg.planterMountDensity == 1.0f,
                "nonfinite direct family requests must use the neutral default");
    }

    // Exercise emitted geometry, not only selection. Disable independent
    // sanctuary layers so the two controlled primary families are unambiguous.
    const auto build = [&](const std::string& suffix) {
        auto cfg = resolve(suffix);
        cfg.enableStructuralOrnaments = cfg.enableZenGardenStones = false;
        cfg.enableZenAlcoveMonoliths = cfg.enableZenTsukubaiBasins = false;
        cfg.enableConduitVines = cfg.enableGeodeFractures = false;
        cfg.enableToriiLanterns = cfg.enableSporeTendrils = false;
        return buildProceduralRoomDecorations(empty, mgfx::math::mat4(1.0f), envelope, nullptr, cfg);
    };
    const auto crystals = build("&planterDensity=0");
    const auto plants = build("&crystalDensity=0");
    const auto none = build("&crystalDensity=0&planterDensity=0");
    require(crystals.stats.crystalClusterCount > 0 && crystals.stats.botanyClusterCount == 0 &&
                plants.stats.crystalClusterCount == 0 && plants.stats.botanyClusterCount > 0 &&
                !crystals.scene.objects.empty() && !plants.scene.objects.empty(),
            "family density must independently control actual primary decoration geometry");
    require(none.scene.objects.empty() && none.scene.meshes.empty() && none.scene.textures.empty() &&
                none.scene.lights.empty(), "zero primary demand must emit no geometry, textures or lights");
}

void checkDensityAdmission() {
    using namespace mdojo::procedural;
    for (const auto& [token, expected] : {
             std::pair{"-0.5", 0.0f}, std::pair{"3.5", 2.0f},
             std::pair{"1e-1", 0.1f}, std::pair{"0.75", 0.75f},
             std::pair{"1.2junk", 1.0f}, std::pair{"nan", 1.0f},
             std::pair{"inf", 1.0f}, std::pair{"1e999", 1.0f}}) {
        const auto cfg = parseProceduralDojoUri(
            std::string("procedural://dojo-room?seed=42&density=") + token);
        require(std::abs(cfg.featureDensity - expected) < 1e-6f,
                "URI density must be fully parsed, finite and clamped");
    }
    for (float density : {std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()}) {
        auto room = ProceduralDojoConfig::generate(42);
        ProceduralRoomDecorationConfig decorations;
        applyPerformanceTierAndDensity(room, decorations, ProceduralPerformanceTier::Med,
                                       density, ProceduralThemePreset::Auto);
        require(room.featureDensity == 1.0f && decorations.featureDensity == 1.0f &&
                    decorations.maxCrystalClusters == 8u && decorations.maxBotanyClusters == 6u,
                "nonfinite direct density must use the bounded default policy");
    }
    const auto empty = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&perf=low&density=-0.5");
    require(empty.roomConfig.featureDensity == 0.0f && empty.decorationConfig.featureDensity == 0.0f &&
                empty.decorationStats.crystalClusterCount == 0 &&
                empty.decorationStats.botanyClusterCount == 0,
            "negative URI density must not create density-controlled decorations");
}

void checkAccentEmissionControl() {
    using namespace mdojo::procedural;
    const std::string base =
        "procedural://dojo-room?seed=42&style=zen-temple&perf=med&mode=lean";
    const auto reference = buildCompleteProceduralDojoRoomFromUri(base);
    const auto roomFor = [](const auto& result) {
        return buildProceduralDojoRoomResult(result.roomConfig);
    };
    const auto referenceRoom = roomFor(reference);
    const auto accent = [](const auto& room) {
        for (const auto& material : room.scene.materials) {
            if (material.name == "Red Lights.001") return material.emissiveFactor;
        }
        throw std::runtime_error("procedural accent material missing");
    };
    const auto originalEmission = accent(referenceRoom);
    require(glm::length(originalEmission) > 0.0f, "fixture needs an emissive accent");
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.5", 0.5f},
             std::pair{"2", 2.0f}, std::pair{"-1", 0.0f},
             std::pair{"5", 2.0f}, std::pair{"nan", 1.0f},
             std::pair{"inf", 1.0f}, std::pair{"1x", 1.0f}}) {
        const auto built = buildCompleteProceduralDojoRoomFromUri(
            base + "&accentEmission=" + token);
        const auto room = roomFor(built);
        require(built.roomConfig.accentEmissionScale == expected &&
                    glm::length(accent(room) - originalEmission * expected) < 1e-6f,
                "accent emission must parse, clamp and reach the room material");
        require(room.stats.totalTriangles == referenceRoom.stats.totalTriangles &&
                    room.sourceAnchors.selectionSha256 == referenceRoom.sourceAnchors.selectionSha256 &&
                    room.scene.lights.size() == referenceRoom.scene.lights.size() &&
                    room.scene.lights.size() <= built.roomConfig.maxSynthesizedLights,
                "accent control must retain geometry, anchors and the light budget");
        require(room.irradiance.zenithIrradiance == referenceRoom.irradiance.zenithIrradiance,
                "accent control must not change overhead irradiance");
        const auto expectedHorizon = glm::clamp(
            built.roomConfig.luminaireEmission * 0.09f + originalEmission * expected * 0.08f +
                mgfx::math::vec3(built.roomConfig.panelColor) * 0.22f,
            mgfx::math::vec3(0.04f), mgfx::math::vec3(1.5f));
        require(glm::length(room.irradiance.horizonIrradiance - expectedHorizon) < 1e-6f,
                "accent control must reach the existing analytical irradiance");
    }
    const auto ordered = parseProceduralDojoUri(
        "procedural://dojo-room?accentEmission=0.3&style=zen-temple&accentEmission=0.7");
    require(ordered.accentEmissionScale == 0.7f,
            "the last accent emission choice must win independently of theme order");
    const std::string highBase =
        "procedural://dojo-room?seed=42&style=zen-temple&perf=high&mode=lean";
    const auto highReference = roomFor(buildCompleteProceduralDojoRoomFromUri(highBase));
    const auto warningLight = [](const auto& room) {
        for (const auto& light : room.scene.lights) {
            if (light.label == "procedural-warning-beacon-port")
                return light.color * light.radiance;
        }
        throw std::runtime_error("warning-light fixture missing");
    };
    const auto originalLight = warningLight(highReference);
    require(glm::length(originalLight) > 0.0f, "fixture needs an active warning light");
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.5", 0.5f}, std::pair{"2", 2.0f}}) {
        const auto room = roomFor(buildCompleteProceduralDojoRoomFromUri(
            highBase + "&accentEmission=" + token));
        require(glm::length(warningLight(room) - originalLight * expected) < 1e-5f &&
                    room.scene.lights.size() == highReference.scene.lights.size(),
                "accent control must scale existing warning-light output without adding lights");
    }
    auto direct = reference.roomConfig;
    direct.accentEmissionScale = std::numeric_limits<float>::quiet_NaN();
    require(glm::length(accent(buildProceduralDojoRoomResult(direct)) - originalEmission) < 1e-6f,
            "nonfinite direct accent scale must fall back to the original emission");
}

void checkLuminaireEmissionControl() {
    using namespace mdojo::procedural;
    const std::string base = "procedural://dojo-room?seed=42&style=zen-temple&perf=high&mode=lean";
    const auto referenceConfig = parseProceduralDojoUri(base);
    const auto reference = buildProceduralDojoRoomResult(referenceConfig);
    const auto luminaire = [](const auto& room) {
        for (const auto& material : room.scene.materials)
            if (material.name == "Mat.007") return material.emissiveFactor;
        throw std::runtime_error("procedural luminaire material missing");
    };
    const auto initialEmission = luminaire(reference);
    require(glm::length(initialEmission) > 0.0f && !reference.scene.lights.empty(),
            "fixture needs an emissive luminaire and lights");
    for (const auto& [token, expected] : {
             std::pair{"0", 0.0f}, std::pair{"0.5", 0.5f},
             std::pair{"2", 2.0f}, std::pair{"-1", 0.0f},
             std::pair{"5", 2.0f}, std::pair{"nan", 1.0f},
             std::pair{"inf", 1.0f}, std::pair{"1x", 1.0f}}) {
        const auto config = parseProceduralDojoUri(base + "&luminaireEmission=" + token);
        const auto room = buildProceduralDojoRoomResult(config);
        require(config.luminaireEmissionScale == expected &&
                    glm::length(luminaire(room) - initialEmission * expected) < 1e-6f,
                "luminaire scale must reach the material and remain bounded");
        const auto zenith = glm::clamp(initialEmission * expected * 0.16f +
            mgfx::math::vec3(config.structuralColor) * 0.18f,
            mgfx::math::vec3(0.05f), mgfx::math::vec3(2.0f));
        require(glm::length(room.irradiance.zenithIrradiance - zenith) < 1e-6f &&
                    room.scene.atmosphere.zenithTint == room.irradiance.zenithIrradiance,
                "luminaire scale must reach analytical ambience");
        require(room.stats.totalTriangles == reference.stats.totalTriangles &&
                    room.sourceAnchors.selectionSha256 == reference.sourceAnchors.selectionSha256 &&
                    room.scene.lights.size() == reference.scene.lights.size() &&
                    room.scene.lights.size() <= config.maxSynthesizedLights,
                "luminaire scale must retain geometry, anchors and light budget");
        bool foundOverhead = false;
        for (std::size_t i = 0; i < room.scene.lights.size(); ++i) {
            const auto& light = room.scene.lights[i];
            const auto& original = reference.scene.lights[i];
            require(light.label == original.label, "luminaire scaling reordered lights");
            if (light.label.starts_with("procedural-luminaire-")) {
                foundOverhead = true;
                require(glm::length(light.color * light.radiance -
                                    original.color * original.radiance * expected) < 1e-5f,
                        "overhead light output must follow luminaire scale");
            } else {
                require(light.color == original.color && light.radiance == original.radiance,
                        "independent lights must keep their authored output");
            }
        }
        require(foundOverhead, "fixture needs an overhead light");
    }
    const auto ordered = parseProceduralDojoUri(
        "procedural://dojo-room?luminaireEmission=0.3&style=zen-temple&luminaireEmission=0.7");
    require(ordered.luminaireEmissionScale == 0.7f,
            "last luminaire scale must win independently of theme order");
    auto resolved = parseProceduralDojoUri(base + "&luminaireEmission=0.5");
    ProceduralRoomDecorationConfig decoration;
    applyPerformanceTierAndDensity(resolved, decoration, ProceduralPerformanceTier::Med,
                                   resolved.featureDensity, resolved.themePreset);
    require(resolved.luminaireEmissionScale == 0.5f &&
                glm::length(luminaire(buildProceduralDojoRoomResult(resolved)) -
                            initialEmission * 0.5f) < 1e-6f,
            "shared theme and tier resolution must retain luminaire scale");
    auto direct = referenceConfig;
    direct.luminaireEmissionScale = std::numeric_limits<float>::quiet_NaN();
    require(luminaire(buildProceduralDojoRoomResult(direct)) == initialEmission,
            "nonfinite direct scale must retain the original emission");
    const auto disabled = parseProceduralDojoUri(base + "&lights=off&luminaireEmission=2");
    require(buildProceduralDojoRoomResult(disabled).scene.lights.empty(),
            "emission scale must not override disabled lights");
    const auto low = parseProceduralDojoUri("procedural://dojo-room?perf=low&luminaireEmission=2");
    require(buildProceduralDojoRoomResult(low).scene.lights.empty(),
            "emission scale must not override the low-tier light budget");
}

void checkUriSeedSelection() {
    using namespace mdojo::procedural;
    using SeedMember = std::uint64_t ProceduralDojoSubSeeds::*;
    struct SeedCase { const char* key; SeedMember member; };
    const SeedCase cases[] = {
        {"hullSeed", &ProceduralDojoSubSeeds::hullSeed},
        {"archSeed", &ProceduralDojoSubSeeds::archSeed},
        {"louverSeed", &ProceduralDojoSubSeeds::louverSeed},
        {"conduitSeed", &ProceduralDojoSubSeeds::conduitSeed},
        {"warnSeed", &ProceduralDojoSubSeeds::warningLightSeed},
        {"portalSeed", &ProceduralDojoSubSeeds::portalSeed},
        {"deckSeed", &ProceduralDojoSubSeeds::floorDeckSeed},
        {"lumSeed", &ProceduralDojoSubSeeds::luminaireSeed},
        {"texSeed", &ProceduralDojoSubSeeds::textureSeed},
    };
    const auto compareSeeds = [&](const ProceduralDojoSubSeeds& actual,
                                  const ProceduralDojoSubSeeds& expected) {
        for (const auto& entry : cases) {
            require(actual.*(entry.member) == expected.*(entry.member),
                    "URI sub-seed differs from the independently derived seed set");
        }
    };
    const auto compareEnvelope = [](const ProceduralDojoConfig& actual,
                                    const ProceduralDojoConfig& expected) {
        require(actual.halfWidth == expected.halfWidth && actual.floorY == expected.floorY &&
                    actual.ceilingHeight == expected.ceilingHeight &&
                    actual.bayCount == expected.bayCount && actual.bayLength == expected.bayLength &&
                    actual.forwardNudge == expected.forwardNudge &&
                    actual.baySymmetryMode == expected.baySymmetryMode &&
                    actual.alcoveBayProbability == expected.alcoveBayProbability &&
                    actual.zenBasinBayProbability == expected.zenBasinBayProbability &&
                    actual.utilityBayProbability == expected.utilityBayProbability,
                "URI unexpectedly changed the room envelope or placement policy");
    };

    constexpr std::string_view prefix = "procedural://dojo-room?";
    for (const std::uint64_t master : {0ULL, 42ULL, 98765ULL}) {
        const std::string base = std::string(prefix) + "seed=" + std::to_string(master);
        const auto derived = ProceduralDojoSubSeeds::fromMasterSeed(master);
        compareSeeds(parseProceduralDojoUri(base).subSeeds, derived);
        for (const auto& entry : cases) {
            for (const std::uint64_t value : {0ULL, 123456ULL}) {
                const std::string parameter = std::string(entry.key) + "=" + std::to_string(value);
                const auto config = parseProceduralDojoUri(base + "&" + parameter);
                auto expectedSeeds = derived;
                expectedSeeds.*(entry.member) = value;
                compareSeeds(config.subSeeds, expectedSeeds);
                compareEnvelope(config, ProceduralDojoConfig::generate(master, &expectedSeeds));
                // The last occurrence wins, even when it is zero and the
                // sub-seed appears before the master seed in the URI.
                const auto repeated = parseProceduralDojoUri(
                    std::string(prefix) + entry.key + "=77&seed=" + std::to_string(master) +
                    "&" + parameter);
                compareSeeds(repeated.subSeeds, expectedSeeds);
            }
        }
    }

    const auto defaults = parseProceduralDojoUri("procedural://dojo-room");
    for (const auto& entry : cases) {
        auto expectedSeeds = ProceduralDojoSubSeeds::fromMasterSeed(42);
        expectedSeeds.*(entry.member) = 0;
        const auto config = parseProceduralDojoUri(std::string(prefix) + entry.key + "=0");
        compareSeeds(config.subSeeds, expectedSeeds);
        compareEnvelope(config, ProceduralDojoConfig::generate(42, &expectedSeeds));
    }
    for (const std::string_view uri : {
             "procedural://dojo-room?density=0.5",
             "procedural://dojo-room?perf=low",
             "procedural://dojo-room?density=1.5&perf=high",
             "procedural://dojo-room?perf=med&density=0",
             "procedural://dojo-room?decorationSeed=0"}) {
        auto config = parseProceduralDojoUri(uri);
        compareEnvelope(config, defaults);
        compareSeeds(config.subSeeds, defaults.subSeeds);
        ProceduralRoomDecorationConfig decorations;
        applyPerformanceTierAndDensity(config, decorations, config.performanceTier,
                                       config.featureDensity, config.themePreset);
        compareEnvelope(config, defaults);
        compareSeeds(config.subSeeds, defaults.subSeeds);
    }
    const auto explicitZero = parseProceduralDojoUri("procedural://dojo-room?seed=0");
    const auto generatedZero = ProceduralDojoConfig::generate(0);
    compareEnvelope(explicitZero, generatedZero);
    compareSeeds(explicitZero.subSeeds, generatedZero.subSeeds);
    require(explicitZero.seed == 0 && explicitZero.seedLabel == "0",
            "explicit master seed zero must select the seeded room");
    const auto alias = parseProceduralDojoUri("procedural-room01");
    compareEnvelope(alias, defaults);
    compareSeeds(alias.subSeeds, defaults.subSeeds);
}

void checkUriThemePrecedence() {
    using namespace mdojo::procedural;
    for (const std::string_view uri : {
             "procedural://dojo-room?seed=42&style=zen-temple&perf=med&oculus=0&shimenawa=0&symmetry=asymmetric",
             "procedural://dojo-room?symmetry=asymmetric&shimenawa=0&oculus=0&perf=med&style=zen-temple&seed=42"}) {
        const auto parsed = parseProceduralDojoUri(uri);
        require(!parsed.enableCeilingOculus && !parsed.enableToriiShimenawa &&
                    parsed.baySymmetryMode == BaySymmetryMode::AsymmetricStochastic,
                "explicit room options must follow the theme during parsing");

        auto resolved = parsed;
        ProceduralRoomDecorationConfig decorations;
        applyPerformanceTierAndDensity(resolved, decorations, resolved.performanceTier,
                                       resolved.featureDensity, resolved.themePreset);
        require(!resolved.enableCeilingOculus && !resolved.enableToriiShimenawa &&
                    resolved.baySymmetryMode == BaySymmetryMode::AsymmetricStochastic &&
                    decorations.themePreset == ProceduralThemePreset::ZenTemple,
                "room options must survive the product's theme and tier resolution");

        const auto built = buildCompleteProceduralDojoRoomFromUri(uri);
        require(!built.roomConfig.enableCeilingOculus &&
                    !built.roomConfig.enableToriiShimenawa &&
                    built.roomConfig.baySymmetryMode == BaySymmetryMode::AsymmetricStochastic &&
                    built.roomStats.emittedCeilingOculi == 0 &&
                    built.roomStats.emittedShimenawaSpans == 0,
                "complete room must honor disabled theme geometry");
    }

    const auto defaults = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&style=zen-temple&perf=med");
    const auto enabled = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&style=zen-temple&perf=med&oculus=1&shimenawa=1");
    require(defaults.roomConfig.enableCeilingOculus && defaults.roomConfig.enableToriiShimenawa &&
                defaults.roomConfig.baySymmetryMode == BaySymmetryMode::BilateralAndLongitudinal &&
                defaults.roomStats.emittedCeilingOculi > 0 && defaults.roomStats.emittedShimenawaSpans > 0 &&
                enabled.roomStats.emittedCeilingOculi > 0 && enabled.roomStats.emittedShimenawaSpans > 0,
            "omitted or explicitly enabled theme geometry must remain present");

    const auto low = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&style=zen-temple&perf=low&shimenawa=1");
    require(!low.roomConfig.enableToriiShimenawa && low.roomStats.emittedShimenawaSpans == 0,
            "low tier must retain its shimenawa budget");

    const auto parsedHangar = parseProceduralDojoUri("procedural-hangar");
    const auto hangar = buildCompleteProceduralDojoRoomFromUri("procedural-hangar");
    require(hangar.roomConfig.themePreset == ProceduralThemePreset::Hangar &&
                parsedHangar.seedLabel.starts_with("hangar-") &&
                hangar.roomConfig.seedLabel == parsedHangar.seedLabel,
            "resolved hangar alias must not duplicate its theme prefix");

    ProceduralDojoConfig fresh;
    ProceduralRoomDecorationConfig decorations;
    applyPerformanceTierAndDensity(fresh, decorations, ProceduralPerformanceTier::Med,
                                   1.0f, ProceduralThemePreset::ZenTemple);
    require(fresh.themePreset == ProceduralThemePreset::ZenTemple &&
                fresh.enableCeilingOculus && fresh.enableToriiShimenawa &&
                decorations.themePreset == ProceduralThemePreset::ZenTemple,
            "an explicitly selected new theme must still apply its defaults");
    applyPerformanceTierAndDensity(fresh, decorations, ProceduralPerformanceTier::Med,
                                   1.0f, ProceduralThemePreset::Hangar);
    require(fresh.themePreset == ProceduralThemePreset::Hangar &&
                !fresh.enableCeilingOculus && !fresh.enableToriiShimenawa &&
                decorations.themePreset == ProceduralThemePreset::Hangar,
            "changing the selected theme must apply the new defaults");
}

void checkRoom02s1() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    auto cfg = parseProceduralDojoUri(kRoom02s1Uri);
    ProceduralRoomDecorationConfig decorations;
    const auto tier = resolveProceduralRoomRuntimePolicy(cfg, decorations,
        Room01sContent::Reference, 24u << 20);
    require(tier == ProceduralPerformanceTier::Low &&
            cfg.shadingMode == ProceduralShadingMode::LeanBakedUnlit &&
            !cfg.hasFloorDeck && !cfg.synthesizePunctualLights &&
            !cfg.enableDynamicElements && cfg.seed == 42 && decorations.seed == 42,
            "Room02s1 must resolve one static texture-free procedural recipe and floor owner");
    auto built = buildProceduralDojoRoomResult(cfg);
    require(built.stats.totalVertices > 0 && built.stats.totalTriangles > 0 &&
            built.scene.textures.empty() && built.scene.lights.empty(),
            "Room02s1 must generate actual lean room geometry without textures or punctual lights");
    auto deco = buildProceduralRoomDecorations(built.scene, mgfx::math::mat4(1),
        built.envelope, &built.sourceAnchors, decorations);
    require(!deco.scene.objects.empty() && deco.scene.textures.empty() && deco.scene.lights.empty(),
            "Room02s1 must generate its bounded lean decoration slice");
    const auto stats = built.stats;
    require(bool(prepareSceneForAdoption(std::move(built.scene))) &&
            bool(prepareSceneForAdoption(std::move(deco.scene))),
            "both Room02s1 generated slices must pass real scene preparation");
    auto facts = makeSceneAdoptionFacts("room02s1", false, false, true, false, false,
        std::string(kRoom02s1Uri));
    facts.room02s = Room02sAdoptionFacts{stats.totalVertices, stats.totalTriangles, true};
    // This line can also be consumed by the independent Python identity checker.
    std::puts(sceneWorkloadIdentityJson(adoptedSceneWorkloadIdentity(facts, {})).dump().c_str());
}

void checkRoom02s2() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    // Check tile-wrap continuity independently of the pixel loop. A repeat sampler
    // must not expose a seam, and the modulation must stay opaque and restrained.
    for (unsigned family = 0; family < static_cast<unsigned>(Room02s2Surface::Count); ++family) {
        const auto kind = static_cast<Room02s2Surface>(family);
        for (unsigned y = 0; y <= 32; ++y) {
            for (unsigned x = 0; x <= 32; ++x) {
                const float u = x / 32.0f, v = y / 32.0f;
                const float value = room02s2SurfaceShade(kind, u, v);
                require(std::isfinite(value) && value >= 0.70f && value <= 1.0f,
                        "surface modulation must remain finite, subtle and nonnegative");
                require(std::abs(value - room02s2SurfaceShade(kind, u + 1, v)) < 0.00001f &&
                        std::abs(value - room02s2SurfaceShade(kind, u, v + 1)) < 0.00001f,
                        "surface field must wrap seamlessly on both axes");
            }
        }
    }
    auto cfg = parseProceduralDojoUri(kRoom02s2Uri);
    ProceduralRoomDecorationConfig decorations;
    const auto tier = resolveProceduralRoomRuntimePolicy(cfg, decorations,
        Room01sContent::Reference, 24u << 20);
    require(tier == ProceduralPerformanceTier::Low &&
            cfg.shadingMode == ProceduralShadingMode::LeanBakedUnlit &&
            !cfg.hasFloorDeck && !cfg.synthesizePunctualLights &&
            !cfg.enableDynamicElements && cfg.seed == 42 && decorations.seed == 42,
            "Room02s2 must resolve one static texture-free procedural recipe and floor owner");
    auto built = buildProceduralDojoRoomResult(cfg);
    require(built.stats.totalVertices > 0 && built.stats.totalTriangles > 0 &&
            built.scene.textures.empty() && built.scene.lights.empty(),
            "Room02s2 must generate actual lean room geometry without textures or punctual lights");
    auto deco = buildProceduralRoomDecorations(built.scene, mgfx::math::mat4(1),
        built.envelope, &built.sourceAnchors, decorations);
    require(!deco.scene.objects.empty() && deco.scene.textures.empty() && deco.scene.lights.empty(),
            "Room02s2 must generate its bounded lean decoration slice");
    // Exercise the same cold surface stage as native publication, including
    // every referenced material and full mip payload validation.
    for (auto* scene : {&built.scene, &deco.scene}) {
        applyRoom02s2Surfaces(*scene);
        require(!scene->textures.empty() && scene->textures.size() <= 6,
                "Room02s2 must have bounded procedural color textures");
        std::size_t bytes = 0;
        for (const auto& texture : scene->textures) {
            require(texture.preparedPayload && validateTexturePayload(*texture.preparedPayload).ok &&
                    texture.preparedPayload->mipLevels() == 8 &&
                    texture.verifiedContentSha256 == texture.preparedPayload->contentSha256(),
                    "Room02s2 must publish validated immutable 128px full-mip textures");
            bytes += texture.preparedPayload->bytes().size();
        }
        require(bytes <= 524280, "Room02s2 exceeds six-tile mip budget");
        for (const auto& object : scene->objects) {
            const auto& material = scene->materials.at(object.material);
            require(material.unlit && material.baseColor >= 0 &&
                    static_cast<std::size_t>(material.baseColor) < scene->textures.size() &&
                    material.normal == mgfx::scene::kNoTexture && !object.castShadows,
                    "every Room02s2 object needs baked unlit textured shading");
        }
        require(scene->lights.empty(), "Room02s2 must not add room light passes");
    }
    const auto stats = built.stats;
    require(bool(prepareSceneForAdoption(std::move(built.scene))) &&
            bool(prepareSceneForAdoption(std::move(deco.scene))),
            "both Room02s2 generated slices must pass real scene preparation");
    auto facts = makeSceneAdoptionFacts("room02s2", false, false, true, false, false,
        std::string(kRoom02s2Uri));
    facts.room02s = Room02sAdoptionFacts{stats.totalVertices, stats.totalTriangles, true};
    // This line can also be consumed by the independent Python identity checker.
    std::puts(sceneWorkloadIdentityJson(adoptedSceneWorkloadIdentity(facts, {})).dump().c_str());
}

void checkProceduralRoomIdentity() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    for (std::string_view uri : {
             "procedural://dojo-room", "procedural://dojo-room?seed=42",
             "procedural://dojo-room01", "procedural://dojo-room01?vestibuleDepth=2",
             "procedural://room01", "procedural://room01?style=zen",
             "procedural-room01", "procedural-hangar", "procedural-zen-temple",
             "zen-temple", "procedural-bio-sanctuary", "bio-sanctuary"}) {
        require(isProceduralDojoRoomUri(uri), "documented procedural room identity rejected");
        AppOptions options;
        options.roomAsset = std::string(uri);
        const auto selection = selectSceneAssets(options);
        require(selection.usesProceduralRoom && !selection.usesForestRoom &&
                    selection.roomAssetPath == resolveProceduralDojoUriAlias(uri),
                "procedural room selection must retain its recognized identity");
    }
    for (std::string_view uri : {
             "procedural://dojo-room-extra", "procedural://dojo-room012?seed=42",
             "procedural://dojo-room/other", "procedural://room012",
             "procedural://room01/other?seed=42", "procedural://dojo-room#fragment",
             "assets/gltf/room01-complete.glb", "procedural://forest-lichtung"}) {
        require(!isProceduralDojoRoomUri(uri), "unrelated URI misidentified as a procedural dojo");
        if (uri != "procedural://forest-lichtung") {
            AppOptions options;
            options.roomAsset = std::string(uri);
            const auto selection = selectSceneAssets(options);
            require(!selection.usesProceduralRoom && selection.roomAssetPath == uri,
                    "unrecognized room must retain the ordinary asset selection path");
        }
    }
}

void checkVestibuleDepthControl() {
    using namespace mdojo::procedural;
    const std::string base = "procedural://dojo-room?seed=42&perf=med&mode=lean&density=0";
    const auto original = parseProceduralDojoUri(base);
    for (const auto& [token, expected] : {
             std::pair{"0.1", 0.3f}, std::pair{"0.8", 0.8f},
             std::pair{"2.5", 2.5f}, std::pair{"4", 3.0f}}) {
        const auto parsed = parseProceduralDojoUri(base + "&vestibuleDepth=" + token);
        require(parsed.portalVestibuleDepth == expected,
                "vestibule depth must parse and remain within its bounds");
        auto resolved = parsed;
        ProceduralRoomDecorationConfig decorations;
        applyPerformanceTierAndDensity(resolved, decorations, resolved.performanceTier,
                                       resolved.featureDensity, resolved.themePreset);
        require(resolved.portalVestibuleDepth == expected,
                "vestibule depth must survive the product tier resolver");
    }
    for (const char* token : {"nan", "inf", "1x", "1e999"}) {
        const auto parsed = parseProceduralDojoUri(base + "&vestibuleDepth=" + token);
        require(parsed.portalVestibuleDepth == original.portalVestibuleDepth,
                "invalid depth must retain the seeded default");
    }
    const auto ordered = parseProceduralDojoUri(
        "procedural://dojo-room?vestibuleDepth=0.8&seed=42&vestibuleDepth=2.5&vestibuleDepth=nan");
    require(ordered.portalVestibuleDepth == 2.5f,
            "the last valid vestibule depth must win regardless of query ordering");

    const auto shortRoom = buildCompleteProceduralDojoRoomFromUri(base + "&vestibuleDepth=0.8");
    const auto longRoom = buildCompleteProceduralDojoRoomFromUri(base + "&vestibuleDepth=2.5");
    const auto portalBounds = [](const auto& room) {
        for (const auto& mesh : room.scene.meshes) {
            if (mesh.name != "procedural-endwall-portals") continue;
            float minZ = std::numeric_limits<float>::infinity();
            float maxZ = -std::numeric_limits<float>::infinity();
            for (const auto& vertex : mesh.vertices) {
                minZ = std::min(minZ, vertex.position.z);
                maxZ = std::max(maxZ, vertex.position.z);
            }
            return std::pair{minZ, maxZ};
        }
        throw std::runtime_error("procedural portal mesh missing");
    };
    const auto [shortMin, shortMax] = portalBounds(shortRoom);
    const auto [longMin, longMax] = portalBounds(longRoom);
    require(shortRoom.roomConfig.portalVestibuleDepth == 0.8f &&
                longRoom.roomConfig.portalVestibuleDepth == 2.5f &&
                std::abs((shortMin - longMin) - 1.7f) < 1e-4f &&
                std::abs((longMax - shortMax) - 1.7f) < 1e-4f &&
                shortRoom.roomStats.endwallPortalTriangles == longRoom.roomStats.endwallPortalTriangles,
            "depth must extend both portal meshes without increasing their triangle count");
    const auto disabled = buildCompleteProceduralDojoRoomFromUri(
        base + "&vestibule=0&vestibuleDepth=2.5");
    const auto low = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&perf=low&vestibule=1&vestibuleDepth=2.5");
    require(!disabled.roomConfig.hasPortalVestibule && !low.roomConfig.hasPortalVestibule,
            "depth must not enable an explicitly disabled or Low-tier vestibule");
}

void checkVestibuleTierPrecedence() {
    using namespace mdojo::procedural;
    struct TierCase { const char* name; ProceduralPerformanceTier tier; };
    for (const TierCase tier : {
             TierCase{"low", ProceduralPerformanceTier::Low},
             TierCase{"med", ProceduralPerformanceTier::Med},
             TierCase{"high", ProceduralPerformanceTier::High}}) {
        for (const int choice : {-1, 0, 1}) {
            const std::string option = choice < 0 ? "" :
                std::string("&vestibule=") + std::to_string(choice);
            const bool expected = choice != 0 && tier.tier != ProceduralPerformanceTier::Low;
            for (const bool reverse : {false, true}) {
                const std::string uri = reverse
                    ? std::string("procedural://dojo-room?seed=42") + option + "&perf=" + tier.name
                    : std::string("procedural://dojo-room?seed=42&perf=") + tier.name + option;
                auto config = parseProceduralDojoUri(uri);
                ProceduralRoomDecorationConfig decorations;
                applyPerformanceTierAndDensity(config, decorations, tier.tier,
                                               config.featureDensity, config.themePreset);
                require(config.hasPortalVestibule == expected,
                        "vestibule choice must survive the product tier resolver");
                const auto built = buildCompleteProceduralDojoRoomFromUri(uri);
                require(built.roomConfig.hasPortalVestibule == expected,
                        "complete room must preserve vestibule tier precedence");
                auto withoutVestibule = config;
                withoutVestibule.hasPortalVestibule = false;
                const auto reference = buildProceduralDojoRoomResult(withoutVestibule);
                require(expected
                            ? built.roomStats.endwallPortalTriangles > reference.stats.endwallPortalTriangles
                            : built.roomStats.endwallPortalTriangles == reference.stats.endwallPortalTriangles,
                        "vestibule selection must control generated portal geometry");
            }
        }
        for (const int choice : {-1, 0, 1}) {
            const std::string option = choice < 0 ? "" :
                std::string("&vestibule=") + std::to_string(choice);
            auto config = parseProceduralDojoUri(
                std::string("procedural://dojo-room?seed=42&perf=auto") + option);
            ProceduralRoomDecorationConfig decorations;
            applyPerformanceTierAndDensity(config, decorations, tier.tier,
                                           config.featureDensity, config.themePreset);
            require(config.hasPortalVestibule == (choice != 0 && tier.tier != ProceduralPerformanceTier::Low),
                    "auto vestibule choice must follow the selected tier budget");
            auto direct = ProceduralDojoConfig::generate(42);
            if (choice >= 0) direct.portalVestibuleOverride = choice == 1;
            direct.applyPerformanceTier(tier.tier);
            require(direct.hasPortalVestibule == config.hasPortalVestibule,
                    "direct configuration must respect the same vestibule tier policy");
        }
    }
    const auto repeated = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&vestibule=1&perf=high&vestibule=0");
    require(!repeated.roomConfig.hasPortalVestibule,
            "last vestibule URI choice must win");
    const auto autoDefault = buildCompleteProceduralDojoRoomFromUri(
        "procedural://dojo-room?seed=42&perf=auto&vestibule=1");
    require(autoDefault.roomConfig.performanceTier == ProceduralPerformanceTier::Med &&
                autoDefault.roomConfig.hasPortalVestibule,
            "complete-room auto tier must resolve to its default Med policy");
}

void checkUriTierPrecedence() {
    using namespace mdojo::procedural;
    struct TierCase {
        const char* name;
        ProceduralPerformanceTier tier;
        unsigned roomLightCap;
        unsigned decorationLightCap;
    };
    for (const TierCase tier : {
             TierCase{"low", ProceduralPerformanceTier::Low, 0, 0},
             TierCase{"med", ProceduralPerformanceTier::Med, 4, 2},
             TierCase{"high", ProceduralPerformanceTier::High, 12, 4}}) {
        for (const char* choices : {"", "&mode=lean", "&mode=pbr", "&lights=off", "&lights=on",
                                    "&mode=lean&lights=off", "&mode=lean&lights=on",
                                    "&mode=pbr&lights=off", "&mode=pbr&lights=on",
                                    "&lights=off&mode=lean", "&lights=on&mode=pbr"}) {
            const std::string uri = std::string("procedural://dojo-room?seed=42&perf=") +
                                    tier.name + choices;
            const auto built = buildCompleteProceduralDojoRoomFromUri(uri);
            const bool leanOverride = std::string_view(choices).find("mode=lean") != std::string_view::npos;
            const bool pbrOverride = std::string_view(choices).find("mode=pbr") != std::string_view::npos;
            const bool lightsOff = std::string_view(choices).find("lights=off") != std::string_view::npos;
            const bool expectedLean = leanOverride || (tier.tier == ProceduralPerformanceTier::Low && !pbrOverride);
            const bool texturesAllowed = tier.tier != ProceduralPerformanceTier::Low && !expectedLean;
            require(built.roomConfig.performanceTier == tier.tier &&
                        built.decorationConfig.performanceTier == tier.tier &&
                        (built.roomConfig.shadingMode == ProceduralShadingMode::LeanBakedUnlit) == expectedLean,
                    "explicit shading choice must survive tier resolution");
            require(built.roomConfig.generateProceduralTextures == texturesAllowed &&
                        built.decorationConfig.generateProceduralTextures == texturesAllowed &&
                        (texturesAllowed ? !built.scene.textures.empty() : built.scene.textures.empty()),
                    "tier and shading choices must bound generated room and decoration textures");
            require(built.roomConfig.maxSynthesizedLights == tier.roomLightCap &&
                        built.decorationConfig.maxBioluminescentLights == tier.decorationLightCap &&
                        built.roomStats.emittedLightCount <= tier.roomLightCap &&
                        built.decorationStats.emittedBioluminescentLights <= tier.decorationLightCap &&
                        built.scene.lights.size() <= tier.roomLightCap + tier.decorationLightCap,
                    "explicit light choices must not enlarge tier budgets");
            if (lightsOff || tier.tier == ProceduralPerformanceTier::Low) {
                require(built.roomStats.emittedLightCount == 0 &&
                            built.decorationStats.emittedBioluminescentLights == 0 && built.scene.lights.empty(),
                        "disabled or zero-budget lights must not enter generated output");
            }
            if (!lightsOff && tier.tier != ProceduralPerformanceTier::Low) {
                require(built.roomStats.emittedLightCount > 0,
                        "enabled nonzero room light budget must produce lights in this fixture");
            }
            if (expectedLean) {
                // Inspect the room separately: decorations have their own materials.
                const auto room = buildProceduralDojoRoomResult(built.roomConfig);
                require(!room.scene.objects.empty(), "lean room must contain drawable objects");
                for (const auto& object : room.scene.objects) {
                    require(object.material >= 0 &&
                                static_cast<std::size_t>(object.material) < room.scene.materials.size() &&
                                room.scene.materials[static_cast<std::size_t>(object.material)].unlit,
                            "every generated lean room object must use an unlit material");
                }
            }
        }
    }
}

void checkRuntimeRoomPolicy() {
    using namespace mdojo;
    using namespace mdojo::procedural;
    using Tier = ProceduralPerformanceTier;
    struct Case {
        const char* options;
        Room01sContent content;
        std::size_t budget;
        Tier tier;
        bool lean;
        bool lightsOff;
        bool inspectOutput;
    };
    constexpr std::size_t mib = 1u << 20;
    for (const Case c : {
             Case{"", Room01sContent::Reference, 8 * mib, Tier::Low, true, false, false},
             Case{"", Room01sContent::Reference, 8 * mib + 1, Tier::Med, false, false, false},
             Case{"", Room01sContent::Reference, 24 * mib, Tier::Med, false, false, false},
             Case{"", Room01sContent::Reference, 24 * mib + 1, Tier::High, false, false, false},
             Case{"&mode=pbr&lights=on&perf=low", Room01sContent::Reference, 64 * mib, Tier::Low, false, false, true},
             Case{"&lights=off&mode=lean&perf=med", Room01sContent::Reference, 0, Tier::Med, true, true, true},
             Case{"&mode=lean&lights=off&perf=med", Room01sContent::Reference, 0, Tier::Med, true, true, false},
             Case{"&mode=pbr&lights=off&perf=high", Room01sContent::Lean, 0, Tier::High, true, true, true},
             Case{"&mode=pbr&lights=on", Room01sContent::Lean8, 64 * mib, Tier::Low, true, false, false},
             Case{"&lights=on&mode=pbr&perf=med", Room01sContent::Reference, 0, Tier::Med, false, false, true}}) {
        auto room = parseProceduralDojoUri(std::string("procedural://dojo-room?seed=42") + c.options);
        ProceduralRoomDecorationConfig decorations;
        const auto tier = resolveProceduralRoomRuntimePolicy(room, decorations, c.content, c.budget);
        const bool textures = tier != Tier::Low && !c.lean;
        const unsigned roomCap = tier == Tier::Low ? 0 : tier == Tier::Med ? 4 : 12;
        const unsigned decorationCap = tier == Tier::Low ? 0 : tier == Tier::Med ? 2 : 4;
        require(tier == c.tier && room.performanceTier == tier && decorations.performanceTier == tier,
                "runtime must resolve both builders to the expected tier");
        require((room.shadingMode == ProceduralShadingMode::LeanBakedUnlit) == c.lean &&
                    room.generateProceduralTextures == textures &&
                    decorations.generateProceduralTextures == textures,
                "runtime shading overrides must respect both texture budgets");
        require(room.maxSynthesizedLights == roomCap && decorations.maxBioluminescentLights == decorationCap &&
                    (!c.lightsOff || (!room.synthesizePunctualLights && !decorations.synthesizeBioluminescentLights)) &&
                    !room.hasFloorDeck && decorations.seed == 42,
                "runtime policy must preserve light limits, seed and separate deck");
        if (!c.inspectOutput) continue;
        auto built = buildProceduralDojoRoomResult(room);
        auto decor = buildProceduralRoomDecorations(built.scene, mgfx::math::mat4(1.0f),
                                                    built.envelope, &built.sourceAnchors, decorations);
        require(built.stats.emittedLightCount <= roomCap &&
                    decor.stats.emittedBioluminescentLights <= decorationCap &&
                    (!c.lightsOff || (built.scene.lights.empty() && decor.scene.lights.empty())),
                "generated lights must respect runtime policy");
        if (!c.lightsOff && tier != Tier::Low)
            require(built.stats.emittedLightCount > 0, "enabled runtime room must generate lights");
        require(textures || (built.scene.textures.empty() && decor.scene.textures.empty()),
                "texture-free runtime policy must produce no procedural textures");
    }
    auto room = parseProceduralDojoUri("procedural://dojo-room?seed=42&decorationSeed=0");
    ProceduralRoomDecorationConfig decorations;
    (void)resolveProceduralRoomRuntimePolicy(room, decorations, Room01sContent::Reference, 0);
    require(room.seed == 42 && decorations.seed == 0, "runtime must preserve an explicit zero decoration seed");
}

void checkPeriodicFieldMathAndSeedHierarchy() {
    using namespace mdojo;
    using namespace mdojo::procedural;

    // 1. Torus-periodic noise, FBM, and Worley cellular fields must be seamless across [0, 1]^2 wrap boundaries
    for (float t : {0.13f, 0.47f, 0.89f}) {
        const float n0 = math_field::periodicValueNoise2D(0.0f, t, 8, 8, 1337ULL);
        const float n1 = math_field::periodicValueNoise2D(1.0f, t, 8, 8, 1337ULL);
        require(std::abs(n0 - n1) < 1e-5f,
                "periodicValueNoise2D must wrap seamlessly across U=0 and U=1");

        const float f0 = math_field::periodicFbm2D(t, 0.0f, 6, 6, 3, 0.5f, 1337ULL);
        const float f1 = math_field::periodicFbm2D(t, 1.0f, 6, 6, 3, 0.5f, 1337ULL);
        require(std::abs(f0 - f1) < 1e-5f,
                "periodicFbm2D must wrap seamlessly across V=0 and V=1");

        const auto w0 = math_field::periodicWorley2D(0.0f, t, 6, 6, 1337ULL);
        const auto w1 = math_field::periodicWorley2D(1.0f, t, 6, 6, 1337ULL);
        require(w0.f2 >= w0.f1 && std::abs(w0.f1 - w1.f1) < 1e-5f,
                "periodicWorley2D must satisfy f2 >= f1 and wrap seamlessly across tile boundaries");
    }

    // 2. 2D Hexagon, ChamferBox & Capsule SDF + PeriodicCell2D combinator checks
    require(math_field::sdHexagon2D({0.0f, 0.0f}, 0.25f) < 0.0f &&
                math_field::sdHexagon2D({0.5f, 0.5f}, 0.25f) > 0.0f,
            "sdHexagon2D must be negative inside the hexagon and positive outside");
    require(math_field::sdChamferBox2D({0.0f, 0.0f}, {0.3f, 0.2f}, 0.05f) < 0.0f &&
                math_field::sdChamferBox2D({0.6f, 0.6f}, {0.3f, 0.2f}, 0.05f) > 0.0f,
            "sdChamferBox2D must be negative inside the chamfered plate and positive outside");
    require(math_field::sdCapsule2D({0.0f, 0.0f}, {-0.2f, 0.0f}, {0.2f, 0.0f}, 0.05f) < 0.0f,
            "sdCapsule2D must be negative along the capsule segment");

    const auto cell0 = math_field::evalPeriodicCell2D(0.05f, 0.25f, 4, 4, 1337ULL);
    const auto cell1 = math_field::evalPeriodicCell2D(1.05f, 1.25f, 4, 4, 1337ULL);
    require(cell0.cellX == cell1.cellX && cell0.cellY == cell1.cellY &&
                std::abs(cell0.rand0 - cell1.rand0) < 1e-6f,
            "evalPeriodicCell2D must wrap cell indices and per-cell stochastic hashes across [0, 1]^2");

    // 3. Seeded config determinism & variation across seeds
    const auto cfgA1 = ProceduralDojoConfig::generate(0xD0102026ULL);
    const auto cfgA2 = ProceduralDojoConfig::generate(0xD0102026ULL);
    const auto cfgB  = ProceduralDojoConfig::generate(42ULL);

    require(cfgA1.halfWidth == cfgA2.halfWidth &&
                cfgA1.bayCount == cfgA2.bayCount &&
                cfgA1.bayLength == cfgA2.bayLength &&
                cfgA1.ceilingHeight == cfgA2.ceilingHeight &&
                cfgA1.shoulderChamfer == cfgA2.shoulderChamfer &&
                cfgA1.louverSlatCount == cfgA2.louverSlatCount,
            "ProceduralDojoConfig::generate must be 100% deterministic for identical master seeds");

    require(cfgA1.halfWidth != cfgB.halfWidth ||
                cfgA1.bayLength != cfgB.bayLength ||
                cfgA1.shoulderChamfer != cfgB.shoulderChamfer,
            "different master seeds must produce distinct Room01 architectural variations");

    // 4. Independent sub-part seed override via URI (changing archSeed & louverSeed only mutates those sub-parts)
    const auto cfgUriBase = parseProceduralDojoUri("procedural://dojo-room?seed=42");
    const auto cfgUriOverride = parseProceduralDojoUri(
        "procedural://dojo-room?seed=42&archSeed=77777&louverSeed=99999&mode=lean");

    const auto gardenA = parseProceduralDojoUri("procedural://dojo-room?seed=42&decorationSeed=0");
    const auto gardenB = parseProceduralDojoUri("procedural://dojo-room?seed=42&decorationSeed=6789");
    require(!cfgUriBase.decorationSeed && gardenA.decorationSeed == 0 &&
                gardenB.decorationSeed == 6789 && gardenA.seed == gardenB.seed &&
                gardenA.halfWidth == gardenB.halfWidth && gardenA.bayLength == gardenB.bayLength &&
                gardenA.subSeeds.hullSeed == gardenB.subSeeds.hullSeed,
            "decorationSeed must accept zero and leave seeded room architecture unchanged");

    require(cfgUriOverride.seed == 42ULL &&
                cfgUriOverride.shadingMode == ProceduralShadingMode::LeanBakedUnlit,
            "parseProceduralDojoUri must parse seed and mode=lean");
    require(cfgUriOverride.panelRecess == cfgUriBase.panelRecess &&
                cfgUriOverride.conduitRadius == cfgUriBase.conduitRadius &&
                cfgUriOverride.doorHalfWidth == cfgUriBase.doorHalfWidth,
            "overriding archSeed and louverSeed must leave HullBay, WallConduit, and EndwallPortal untouched");
    require(cfgUriOverride.shoulderChamfer != cfgUriBase.shoulderChamfer ||
                cfgUriOverride.louverWarmBandRatio != cfgUriBase.louverWarmBandRatio,
            "overriding archSeed and louverSeed must mutate PortalArchStation and LouverGrille parameters");

    // 5. CLI & SceneAssetSelection integration
    const char* argv[] = {"mdojoxr", "--room=procedural://dojo-room?seed=42"};
    const AppOptions opts = parseOptions(2, const_cast<char**>(argv));
    const SceneAssetSelection sel = selectSceneAssets(opts);
    require(sel.usesProceduralRoom && !sel.usesForestRoom &&
                sel.roomAssetPath == "procedural://dojo-room?seed=42",
            "selectSceneAssets must recognize procedural://dojo-room URI as a procedural room");
}

void checkEnvironmentPulseDemand() {
    const auto both = mdojo::computeDojoEnvironmentPulse(1.0f, true);
    const auto glow = mdojo::computeDojoEnvironmentPulse(1.0f, true, true, false);
    const auto led = mdojo::computeDojoEnvironmentPulse(1.0f, true, false, true);
    const auto neither = mdojo::computeDojoEnvironmentPulse(1.0f, true, false, false);
    const auto disabled = mdojo::computeDojoEnvironmentPulse(1.0f, false, true, true);
    require(glow.glowPulse == both.glowPulse && glow.glowTint == both.glowTint &&
                glow.ledPulse == 1.0f && glow.ledTint == mgfx::math::vec4(1.0f) &&
                led.ledPulse == both.ledPulse && led.ledTint == both.ledTint &&
                led.glowPulse == 1.0f && led.glowTint == mgfx::math::vec4(1.0f) &&
                neither.glowPulse == 1.0f && neither.ledPulse == 1.0f &&
                disabled.glowPulse == 1.0f && disabled.ledPulse == 1.0f,
            "unrequested pulses must be neutral and requested pulses unchanged");
}

void checkExtremePresentationTime() {
    using namespace mdojo::procedural;
    for (float time : {std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                       std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                       std::numeric_limits<float>::quiet_NaN()}) {
        const auto dynamic = evaluateProceduralDynamicFrame(time, true, 2.0f, ProceduralPerformanceTier::High);
        const auto pulse = mdojo::computeDojoEnvironmentPulse(time, true);
        require(dynamic.emissiveScale == 1.0f && dynamic.sanctuaryEmissiveScale == 1.0f &&
                    dynamic.luminaireTint == mgfx::math::vec4(1.0f) &&
                    dynamic.sanctuaryTint == mgfx::math::vec4(1.0f) &&
                    dynamic.tsukubaiRipplePhase == 0.0f && dynamic.foliageSwayPhase == 0.0f &&
                    dynamic.monolithYawRadians == 0.0f &&
                    pulse.glowPulse == 1.0f && pulse.ledPulse == 1.0f &&
                    pulse.glowTint == mgfx::math::vec4(1.0f) && pulse.ledTint == mgfx::math::vec4(1.0f),
                "unrepresentable animation phases must produce neutral presentation");
    }
    for (float time : {std::numeric_limits<float>::max() / 32.0f,
                       -std::numeric_limits<float>::max() / 32.0f}) {
        const auto dynamic = evaluateProceduralDynamicFrame(time, true, 2.0f, ProceduralPerformanceTier::High);
        const auto pulse = mdojo::computeDojoEnvironmentPulse(time, true);
        require(std::isfinite(dynamic.emissiveScale) && std::isfinite(dynamic.sanctuaryEmissiveScale) &&
                    std::isfinite(dynamic.luminaireTint.z) && std::isfinite(dynamic.sanctuaryTint.x) &&
                    std::isfinite(dynamic.sanctuaryTint.y) && std::isfinite(dynamic.tsukubaiRipplePhase) &&
                    std::isfinite(dynamic.foliageSwayPhase) && std::isfinite(dynamic.monolithYawRadians) &&
                    std::isfinite(pulse.glowPulse) && std::isfinite(pulse.ledPulse),
                "largest admitted time must keep animation output finite");
    }
    const auto normal = mdojo::computeDojoEnvironmentPulse(1.0f, true);
    require(normal.glowPulse != 1.0f && normal.ledPulse != 1.0f,
            "ordinary finite presentation time must retain animated pulses");
}

void checkSanctuaryAnimation() {
        using namespace mdojo::procedural;
        for (float badIntensity : {std::numeric_limits<float>::quiet_NaN(),
                                   std::numeric_limits<float>::infinity(),
                                   -std::numeric_limits<float>::infinity()}) {
            const auto safe = evaluateProceduralDynamicFrame(1.0f, true, badIntensity);
            require(safe.emissiveScale == 1.0f && safe.sanctuaryEmissiveScale == 1.0f &&
                        safe.luminaireTint == mgfx::math::vec4(1.0f) &&
                        safe.sanctuaryTint == mgfx::math::vec4(1.0f),
                    "nonfinite animation intensity must retain neutral presentation");
        }
        const auto dynPeakInhale = evaluateProceduralDynamicFrame(3.8f, true, 1.0f, ProceduralPerformanceTier::High);
        const auto dynCalmExhale = evaluateProceduralDynamicFrame(5.8f, true, 1.0f, ProceduralPerformanceTier::High);
        require(dynPeakInhale.emissiveScale > 1.0f && dynCalmExhale.emissiveScale < 1.0f,
                "luminaire emissiveScale must peak during inhalation and settle below 1.0 during exhalation");
        require(dynCalmExhale.sanctuaryEmissiveScale > dynPeakInhale.sanctuaryEmissiveScale,
                "sanctuaryEmissiveScale must counter-modulate (swell during exhalation as overhead luminaires soften)");
        require(std::isfinite(dynCalmExhale.tsukubaiRipplePhase) &&
                    std::isfinite(dynCalmExhale.toroLanternSwayRadians),
                "Tsukubai ripple phase and Toro lantern sway angle must be finite");
        for (float time : {-0.25f, 0.0f, 0.75f, 2.0f, 4.0f, 5.8f, 6.0f}) {
            const auto current = evaluateProceduralDynamicFrame(time, true, 1.0f, ProceduralPerformanceTier::Low);
            const auto lagged = evaluateProceduralDynamicFrame(time - 1.0f, true, 1.0f, ProceduralPerformanceTier::Low);
            const auto cycle = evaluateProceduralDynamicFrame(time + 6.0f, true, 1.0f, ProceduralPerformanceTier::Low);
            require(std::abs(current.sanctuaryCounterPhase - (1.0f - lagged.breathingEnvelope)) < 1e-5f &&
                        std::abs(current.sanctuaryCounterPhase - cycle.sanctuaryCounterPhase) < 1e-5f,
                    "sanctuary counter-envelope must invert the one-second-lagged periodic breath");
        }
        // Check the join and wrap from both sides, including the delayed
        // sanctuary join at t=5. These values define the original curve.
        const auto reference = [](float phase, bool inverted) {
            constexpr float p = 3.14159265358979323846f;
            if (phase < 4.0f) {
                const float u = std::clamp(phase * 0.25f, 0.0f, 1.0f);
                const float c = 0.5f * std::cos(p * std::pow(u, 0.85f));
                return inverted ? 0.5f + c : 0.5f - c;
            }
            const float v = std::clamp((phase - 4.0f) * 0.5f, 0.0f, 1.0f);
            const float c = 0.5f * std::cos(p * v);
            return inverted ? 0.5f - c : 0.5f + c;
        };
        for (float time : {-1.0f, 0.0f, std::nextafter(4.0f, 0.0f), 4.0f,
                           std::nextafter(4.0f, 6.0f), std::nextafter(5.0f, 0.0f),
                           5.0f, std::nextafter(5.0f, 6.0f), std::nextafter(6.0f, 0.0f), 6.0f}) {
            float phase = std::fmod(time, 6.0f);
            if (phase < 0.0f) phase += 6.0f;
            float lagged = phase - 1.0f;
            if (lagged < 0.0f) lagged += 6.0f;
            const auto frame = evaluateProceduralDynamicFrame(time, true);
            require(frame.breathingEnvelope == reference(phase, false) &&
                        frame.sanctuaryCounterPhase == reference(lagged, true),
                    "breathing curve changed at a join or wrap");
        }
}


void checkPart1ProceduralDojoRoomSubPartsAndStyles() {
    using namespace mdojo;
    using namespace mdojo::procedural;

    const auto cfg = ProceduralDojoConfig::generate(0xD0102026ULL);
    ProceduralDojoRoomBuildResult built = buildProceduralDojoRoomResult(cfg);

    // All 8 Room01 architectural sub-parts must emit non-zero triangle geometry
    require(built.stats.hullBayTriangles > 0u, "Sub-part 1 (HullBay) must emit triangles");
    require(built.stats.portalArchTriangles > 0u, "Sub-part 2 (PortalArchStation) must emit triangles");
    require(built.stats.louverGrilleTriangles > 0u, "Sub-part 3 (LouverGrille) must emit triangles");
    require(built.stats.wallConduitTriangles > 0u, "Sub-part 4 (WallConduit) must emit triangles");
    require(built.stats.warningLightTriangles > 0u, "Sub-part 5 (WarningLight) must emit triangles");
    require(built.stats.endwallPortalTriangles > 0u, "Sub-part 6 (EndwallPortal) must emit triangles");
    require(built.stats.floorDeckTriangles > 0u, "Sub-part 7 (FloorDeck) must emit triangles");
    require(built.stats.luminaireCassetteTriangles > 0u, "Sub-part 8 (LuminaireCassette) must emit triangles");
    require(built.stats.totalTriangles > 500u && built.stats.totalTriangles < 30000u,
            "procedural Room01 total triangles must stay within compact VR budget");

    // Option 1: Material-consolidated static room sub-parts must emit 1 MeshData + 1 SceneObject
    // per material in strictly increasing material order, with complete triangle chunk partitions.
    require(built.scene.meshes.size() == built.scene.objects.size(),
            "consolidated procedural Room01 must emit a 1:1 MeshData-to-SceneObject mapping");
    for (std::size_t i = 0; i < built.scene.objects.size(); ++i) {
        if (i > 0u) {
            require(built.scene.objects[i - 1u].material < built.scene.objects[i].material,
                    "consolidated procedural Room01 objects must have strictly increasing unique material indices");
        }
        const auto& mesh = built.scene.meshes[static_cast<std::size_t>(built.scene.objects[i].mesh)];
        require(!mesh.chunks.empty(),
                "every consolidated procedural Room01 mesh must have a non-empty chunk partition");
        std::uint32_t expectedFirstIndex = 0u;
        for (const auto& chunk : mesh.chunks) {
            require(chunk.firstIndex == expectedFirstIndex && chunk.indexCount > 0u &&
                        (chunk.indexCount % 3u == 0u),
                    "consolidated mesh chunks must form a contiguous, gap-free triangle partition");
            expectedFirstIndex += chunk.indexCount;
        }
        require(expectedFirstIndex == static_cast<std::uint32_t>(mesh.indices.size()),
                "consolidated mesh chunk partition must cover 100% of mesh.indices");
    }

    checkSanctuaryAnimation();

    // Slice H & Slice I: Shadow-caster discipline & CyberTorii Shimenawa / Shide synthesis
    require(built.stats.shadowCasterTriangles > 0u &&
                built.stats.shadowCasterTriangles < built.stats.totalTriangles,
            "procedural Room01 shadow-caster discipline must exclude unlit luminaires, space backdrop, and floor receivers from ShadowPass");
    for (const auto& obj : built.scene.objects) {
        const auto& mat = built.scene.materials[static_cast<std::size_t>(obj.material)];
        if (mat.unlit) {
            require(!obj.castShadows,
                    "self-luminous unlit procedural room objects must have castShadows = false");
        }
    }
    {
        auto zenCfg = parseProceduralDojoUri("procedural://dojo-room?seed=42&style=zen-temple&perf=med");
        ProceduralDojoRoomBuildResult zenBuilt = buildProceduralDojoRoomResult(zenCfg);
        require(zenBuilt.stats.emittedShimenawaSpans >= 2u,
                "ZenTemple Med/High procedural room must synthesize braided Shimenawa sacred ropes & Shide streamers across primary CyberTorii arches");
    }

    // Verify vertex attributes (finite positions/UVs, unit normals, valid tangent handedness)
    for (const auto& mesh : built.scene.meshes) {
        require(!mesh.vertices.empty() && !mesh.indices.empty() && (mesh.indices.size() % 3u == 0u),
                "every procedural Room01 mesh must have valid indexed triangles");
        for (const auto& v : mesh.vertices) {
            require(std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z),
                    "vertex position must be finite");
            const float nLen = glm::length(v.normal);
            require(std::isfinite(nLen) && std::abs(nLen - 1.0f) < 1e-2f,
                    "vertex normal must be unit length");
            require(std::isfinite(v.uv.x) && std::isfinite(v.uv.y),
                    "vertex UV must be finite");
            require(std::abs(std::abs(v.tangent.w) - 1.0f) < 1e-2f,
                    "vertex tangent.w handedness must be +/-1");
        }
    }

    // Seed-dependent geometry decides which families exist. Exact positive and
    // absent-family manifests are covered by checkTextureDemand's fixed fixtures.
    checkReferencedTextures(built.scene);
    const std::size_t roomTextureCount = built.scene.textures.size();
    for (const auto& tex : built.scene.textures) {
        require(tex.preparedPayload != nullptr &&
                    mgfx::scene::validateTexturePayload(*tex.preparedPayload).ok,
                "procedural Room01 texture payload must be valid and mip-complete");
        require(tex.verifiedContentSha256.size() == 64u,
                "procedural Room01 texture must carry a 64-hex verifiedContentSha256 digest");
    }

    // Verify semantic SourceAnchorSet emission (crystal.mount + botany.mount)
    require(!built.sourceAnchors.anchors.empty() &&
                built.sourceAnchors.selectionSha256.size() == 64u,
            "procedural Room01 must emit a resolved SourceAnchorSet with 64-hex selectionSha256");
    std::size_t crystalMounts = 0;
    std::size_t botanyMounts  = 0;
    for (const auto& a : built.sourceAnchors.anchors) {
        if (a.semantic == "crystal.mount") ++crystalMounts;
        if (a.semantic == "botany.mount") ++botanyMounts;
    }
    require(crystalMounts >= 12u && botanyMounts >= 8u,
            "procedural Room01 must emit both crystal.mount (201..212) and botany.mount (301..) anchors");

    // Verify LitPbr ProceduralDojoRoom passes prepareSceneForAdoption directly with its synthesized PBR textures
    auto preparedPbr = prepareSceneForAdoption(std::move(built.scene));
    require(preparedPbr && !preparedPbr->meshes.empty() && preparedPbr->textures.size() == roomTextureCount,
            "LitPbr room adoption must retain its complete synthesized texture set");

    // Verify LeanBakedUnlit mode (Room01s mobile fast path)
    auto leanCfg = cfg;
    leanCfg.shadingMode = ProceduralShadingMode::LeanBakedUnlit;
    ProceduralDojoRoomBuildResult leanBuilt = buildProceduralDojoRoomResult(leanCfg);
    require(leanBuilt.scene.textures.empty(),
            "LeanBakedUnlit ProceduralDojoRoom must not allocate normal/MRAO textures");
    for (const auto& mat : leanBuilt.scene.materials) {
        if (mat.name == "Red Lights.001") continue;
        require(mat.unlit, "non-emissive materials in LeanBakedUnlit mode must set unlit = true");
    }
    auto preparedLean = prepareSceneForAdoption(std::move(leanBuilt.scene));
    require(preparedLean && !preparedLean->meshes.empty(),
            "LeanBakedUnlit ProceduralDojoRoom must pass prepareSceneForAdoption");
}

void checkPart2ProceduralRoomDecoratorCrystalsAndPlants() {
    using namespace mdojo;
    using namespace mdojo::procedural;

    // 1. Verify low-level crystal & botanical mesh builders directly
    const auto crystalMesh = buildIndoorCrystalShardMesh(1337ULL, 6u);
    const auto stoneMesh   = buildIndoorPlanterStoneMesh(1337ULL);
    const auto fernMesh    = buildIndoorFernRosetteMesh(1337ULL);
    mgfx::scene::MeshData stemMesh, corollaMesh;
    buildIndoorGlowFlowerMeshes(1337ULL, stemMesh, corollaMesh);
    require(!crystalMesh.indices.empty() && !stoneMesh.indices.empty() &&
                !fernMesh.indices.empty() && !stemMesh.indices.empty() &&
                !corollaMesh.indices.empty(),
            "crystal shard, planter stone, fern rosette, stem, and corolla meshes must all be non-empty");

    // 2. Decorate a procedural Room01 using its emitted SourceAnchorSet + BVH surface probe
    const auto roomCfg = ProceduralDojoConfig::generate(1337ULL);
    ProceduralDojoRoomBuildResult roomBuilt = buildProceduralDojoRoomResult(roomCfg);
    const std::size_t baseObjectCount = roomBuilt.scene.objects.size();

    ProceduralRoomDecorationConfig decoCfg;
    decoCfg.seed = 1337ULL;
    const ProceduralRoomDecorationStats decoStats = extendRoomSceneWithDecorations(
        roomBuilt.scene, mgfx::math::mat4(1.0f), roomBuilt.envelope, &roomBuilt.sourceAnchors, decoCfg);

    require(decoStats.crystalClusterCount > 0u && decoStats.crystalShardInstances > 0u,
            "ProceduralRoomDecorator must place faceted crystal shard clusters");
    require(decoStats.botanyClusterCount > 0u &&
                decoStats.planterStoneInstances > 0u &&
                decoStats.fernRosetteInstances > 0u &&
                decoStats.glowFlowerInstances > 0u,
            "ProceduralRoomDecorator must place indoor botanical planter stones, ferns, and glowing bell-flowers");
    require(decoStats.structuralRibInstances > 0u,
            "ProceduralRoomDecorator must place structural ribs and brackets");
    require(decoStats.shadowCasterTriangles > 0u &&
                decoStats.shadowCasterTriangles < decoStats.totalSubmittedTriangles,
            "ProceduralRoomDecorator shadow-caster discipline must exclude unlit blossoms/spores/lantern cores and recessed cavities from ShadowPass");
    require(roomBuilt.scene.objects.size() > baseObjectCount,
            "extendRoomSceneWithDecorations must append instanced decoration objects to the room scene");

    // Verify every placed decoration instance respects the central combat/portal keepout zone
    for (std::size_t i = baseObjectCount; i < roomBuilt.scene.objects.size(); ++i) {
        const auto& obj = roomBuilt.scene.objects[i];
        require(!obj.instanceTransforms.empty(),
                "decorated objects must use GPU instanceTransforms");
        for (const auto& xf : obj.instanceTransforms) {
            const mgfx::math::vec3 pos(xf[3]);
            require(!isPositionInDecorationKeepout(pos, roomBuilt.envelope, decoCfg),
                    "no decoration instance may enter the central player combat corridor or portal keepout");
        }
    }

    auto preparedDecoratedProcedural = prepareSceneForAdoption(std::move(roomBuilt.scene));
    require(preparedDecoratedProcedural && !preparedDecoratedProcedural->meshes.empty(),
            "procedural Room01 extended with crystals and plants must pass prepareSceneForAdoption");

    // 3. Decorate an existing room scene WITHOUT explicit anchors (BVH surface probe discovery)
    const auto roomCfg2 = ProceduralDojoConfig::generate(2026ULL);
    ProceduralDojoRoomBuildResult unanchoredRoom = buildProceduralDojoRoomResult(roomCfg2);
    const auto discoveredMounts = discoverRoomDecorationMounts(
        unanchoredRoom.scene, mgfx::math::mat4(1.0f), unanchoredRoom.envelope, nullptr, decoCfg);
    require(!discoveredMounts.crystalMounts.empty() && !discoveredMounts.botanyMounts.empty(),
            "discoverRoomDecorationMounts must find valid crystal and botany mounts via BVH raycasting");

    const ProceduralRoomDecorationStats probeStats = extendRoomSceneWithDecorations(
        unanchoredRoom.scene, mgfx::math::mat4(1.0f), unanchoredRoom.envelope, nullptr, decoCfg);
    require(probeStats.crystalClusterCount > 0u && probeStats.botanyClusterCount > 0u,
            "BVH-probed room decoration must place both crystal clusters and botanical planters");

    auto preparedProbeRoom = prepareSceneForAdoption(std::move(unanchoredRoom.scene));
    require(preparedProbeRoom && !preparedProbeRoom->meshes.empty(),
            "BVH-decorated existing room scene must pass prepareSceneForAdoption");

    // 4. Unified zero-GLB whole-room + decoration synthesis (`buildCompleteProceduralDojoRoom`)
    CompleteProceduralDojoRoomResult completeRoom =
        buildCompleteProceduralDojoRoomFromUri("procedural://room01?seed=cyber-hangar-2026");
    require(completeRoom.roomStats.totalTriangles > 500u &&
                completeRoom.decorationStats.crystalShardInstances > 0u &&
                completeRoom.decorationStats.planterStoneInstances > 0u &&
                completeRoom.decorationStats.fernRosetteInstances > 0u &&
                completeRoom.decorationStats.glowFlowerInstances > 0u,
            "buildCompleteProceduralDojoRoomFromUri must synthesize the complete 8-sub-part room, "
            "the configured PBR textures, and crystal/botanical/structural decorations with zero GLB files");
    checkReferencedTextures(completeRoom.scene);
    auto preparedComplete = prepareSceneForAdoption(std::move(completeRoom.scene));
    require(preparedComplete && !preparedComplete->meshes.empty(),
            "complete zero-GLB procedural room + decorations must pass prepareSceneForAdoption");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--room02s2") {
            checkRoom02s2();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--room02s1") {
            checkRoom02s1();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-placement-transaction") {
            checkDecorationPlacementTransaction();
            std::puts("decoration placement transaction contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-append-transaction") {
            checkDecorationAppendTransaction();
            std::puts("decoration append transaction contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--textured-decoration-append-transaction") {
            checkTexturedDecorationAppendTransaction();
            std::puts("textured decoration append transaction contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--independent-geodes") {
            checkIndependentGeodeEmission();
            std::puts("independent geode emission contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-mesh-demand") {
            checkDecorationMeshDemand();
            std::puts("decoration mesh demand contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-family-density") {
            checkDecorationFamilyDensity();
            std::puts("decoration family density contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-pass-budget") {
            checkDecorationPassBudget();
            std::puts("decoration pass budget contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--mount-placement") {
            checkMountPlacement();
            std::puts("mount placement contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-light-budget") {
            checkDecorationLightBudget();
            std::puts("decoration light budget contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--alcove-light-emission") {
            checkAlcoveLightEmission();
            std::puts("alcove light emission contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--ordinary-light-emission") {
            checkOrdinaryDecorationLightEmission();
            std::puts("ordinary decoration light emission contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--texture-demand") {
            checkTextureDemand();
            std::puts("procedural texture demand contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--presentation-settings") {
            checkProceduralPresentationSettings();
            std::puts("procedural presentation settings contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--breathing-phase") {
            checkBreathingPhase();
            std::puts("breathing phase contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--breathing-period") {
            checkBreathingPeriod();
            std::puts("breathing period contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--procedural-animation-demand") {
            checkProceduralAnimationDemand();
            std::puts("procedural animation demand contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--procedural-chroma") {
            checkProceduralChromaControl();
            std::puts("procedural chroma contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--environment-pulse-demand") {
            checkEnvironmentPulseDemand();
            std::puts("environment pulse demand contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--extreme-presentation-time") {
            checkExtremePresentationTime();
            std::puts("extreme presentation time contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--sanctuary-animation") {
            checkSanctuaryAnimation();
            std::puts("sanctuary animation contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-seed") {
            checkIndependentDecorationSeed();
            std::puts("decoration seed contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--decoration-placement-seed") {
            checkDecorationPlacementSeed();
            std::puts("decoration placement seed contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--lantern-light-placement") {
            checkLanternLightPlacement();
            std::puts("lantern light placement contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--nurse-boulder-crown-placement") {
            checkNurseBoulderCrownPlacement();
            std::puts("nurse boulder crown placement contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--botanical-material-demand") {
            checkBotanicalMaterialDemand();
            std::puts("botanical material demand contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--dependent-attachment-placement") {
            checkDependentAttachmentPlacement();
            std::puts("dependent attachment placement contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--animation-intensity") {
            checkAnimationIntensityUri();
            std::puts("animation intensity URI contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--random-unit-interval") {
            checkRandomUnitInterval();
            std::puts("random unit interval contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--density-admission") {
            checkDensityAdmission();
            std::puts("density admission contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--procedural-room-identity") {
            checkProceduralRoomIdentity();
        checkRoom02s1();
            std::puts("procedural room identity contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--vestibule-depth") {
            checkVestibuleDepthControl();
            std::puts("vestibule depth contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--vestibule-tier-precedence") {
            checkVestibuleTierPrecedence();
            std::puts("vestibule tier precedence contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--uri-tier-precedence") {
            checkUriTierPrecedence();
            std::puts("URI tier precedence contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--runtime-room-policy") {
            checkRuntimeRoomPolicy();
            std::puts("runtime room policy contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--uri-theme-precedence") {
            checkUriThemePrecedence();
            std::puts("URI theme precedence contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--uri-seed-selection") {
            checkUriSeedSelection();
            std::puts("URI seed selection contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--accent-emission") {
            checkAccentEmissionControl();
            std::puts("accent emission contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--breathing-inhale") {
            checkBreathingInhaleFraction();
            std::puts("breathing inhale fraction contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--breathing-hold") {
            checkBreathingHold();
            std::puts("breathing hold contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--sanctuary-lag") {
            checkSanctuaryLag();
            std::puts("sanctuary lag contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--sanctuary-ripple") {
            checkSanctuaryRippleControl();
            std::puts("sanctuary ripple contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--light-packing") {
            checkGeneratedLightPacking();
            std::puts("procedural light packing contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--luminaire-emission") {
            checkLuminaireEmissionControl();
            std::puts("luminaire emission contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--theme-allocation-failure") {
            checkThemeAllocationFailure();
            std::puts("theme allocation failure contract ok");
            return 0;
        }
        checkMountPlacement();
        checkDecorationPassBudget();
        checkDecorationLightBudget();
        checkAlcoveLightEmission();
        checkOrdinaryDecorationLightEmission();
        checkTextureDemand();
        checkEnvironmentPulseDemand();
        checkProceduralAnimationDemand();
        checkProceduralChromaControl();
        checkBreathingPeriod();
        checkBreathingInhaleFraction();
        checkBreathingHold();
        checkSanctuaryLag();
        checkSanctuaryRippleControl();
        checkSanctuaryAnimation();
        checkBreathingPhase();
        checkProceduralPresentationSettings();
        checkExtremePresentationTime();
        checkAnimationIntensityUri();
        checkRandomUnitInterval();
        checkDecorationAppendTransaction();
        checkTexturedDecorationAppendTransaction();
        checkDecorationPlacementTransaction();
        checkIndependentGeodeEmission();
        checkDecorationMeshDemand();
        checkDecorationFamilyDensity();
        checkDensityAdmission();
        checkProceduralRoomIdentity();
        checkRoom02s1();
        checkVestibuleDepthControl();
        checkVestibuleTierPrecedence();
        checkUriTierPrecedence();
        checkRuntimeRoomPolicy();
        checkUriThemePrecedence();
        checkUriSeedSelection();
        checkAccentEmissionControl();
        checkGeneratedLightPacking();
        checkLuminaireEmissionControl();
        checkThemeAllocationFailure();
        checkIndependentDecorationSeed();
        checkDecorationPlacementSeed();
        checkLanternLightPlacement();
        checkNurseBoulderCrownPlacement();
        checkBotanicalMaterialDemand();
        checkDependentAttachmentPlacement();
        checkPeriodicFieldMathAndSeedHierarchy();
        checkPart1ProceduralDojoRoomSubPartsAndStyles();
        checkPart2ProceduralRoomDecoratorCrystalsAndPlants();
        std::puts("procedural dojo room contract ok");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
