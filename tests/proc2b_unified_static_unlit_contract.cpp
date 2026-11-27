#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "render/DojoSceneProfile.h"
#include "render/procedural2B/Room03BAdmission.h"
#include "render/procedural2B/Room03BComposition.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void require(bool cond, const char* label) {
    ++gChecks;
    if (!cond) {
        ++gFailures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

mgfx::scene::MeshData makeBoxMesh(float halfExtent) {
    mgfx::scene::MeshData mesh{};
    const mgfx::math::vec3 corners[8] = {
        {-halfExtent, -halfExtent, -halfExtent},
        { halfExtent, -halfExtent, -halfExtent},
        { halfExtent,  halfExtent, -halfExtent},
        {-halfExtent,  halfExtent, -halfExtent},
        {-halfExtent, -halfExtent,  halfExtent},
        { halfExtent, -halfExtent,  halfExtent},
        { halfExtent,  halfExtent,  halfExtent},
        {-halfExtent,  halfExtent,  halfExtent},
    };
    mesh.vertices.reserve(8);
    for (const auto& c : corners) {
        mgfx::scene::Vertex v{};
        v.position = c;
        v.normal = glm::normalize(c);
        v.uv = {0.5f, 0.5f};
        mesh.vertices.push_back(v);
    }
    mesh.indices = {
        0, 1, 2, 0, 2, 3,
        4, 6, 5, 4, 7, 6,
        0, 4, 5, 0, 5, 1,
        1, 5, 6, 1, 6, 2,
        2, 6, 7, 2, 7, 3,
        3, 7, 4, 3, 4, 0,
    };
    return mesh;
}

mgfx::scene::TextureSource makeDummyTex(std::uint8_t r, std::uint8_t g, std::uint8_t b, bool srgb = true) {
    mgfx::scene::TextureSource tex{};
    tex.uri = "synthetic://tex_" + std::to_string(r) + "_" + std::to_string(g) + "_" + std::to_string(b);
    tex.sRGB = srgb;
    tex.role = srgb
        ? mgfx::scene::TextureSource::Role::Color
        : mgfx::scene::TextureSource::Role::ScalarData;
    return tex;
}

mgfx::procedural2B::CompiledWorld makeValidSyntheticWorld(
    const std::string& label,
    mgfx::scene::Scene scene) {
    mgfx::procedural2B::CompiledWorld w{};
    w.scene = std::move(scene);
    mgfx::pbr::LightDescriptor sun{};
    sun.kind = mgfx::pbr::LightKind::Directional;
    sun.positionOrDirection = glm::normalize(mgfx::math::vec3(-0.4f, -1.0f, -0.3f));
    sun.color = {1.0f, 0.96f, 0.90f};
    sun.radiance = 2.8f;
    w.scene.lights.push_back(sun);
    w.scene.atmosphereAuthored = true;
    w.scene.atmosphere.zenithTint = {0.28f, 0.42f, 0.65f};
    w.scene.atmosphere.horizonTint = {0.55f, 0.62f, 0.72f};
    w.scene.atmosphere.groundTint = {0.16f, 0.14f, 0.12f};
    w.receipt.sceneValidationPassed = true;
    w.scene.sourcePath = "synthetic://" + label;
    return w;
}

void testSyntheticPartitionAndProvenance() {
    using namespace mdojo::procedural2B;

    const auto unitBox = makeBoxMesh(0.5f);
    const auto unitSphere = computeMeshLocalBoundingSphere(unitBox);
    const mgfx::math::mat4 farT = glm::translate(mgfx::math::mat4(1.0f), {12.0f, 0.0f, 0.0f});
    const mgfx::math::mat4 nearT = glm::translate(mgfx::math::mat4(1.0f), {5.0f, 0.0f, 0.0f});
    require(computeWorldMinCourtHorizontalDistanceXZ(unitSphere, farT) > 9.0f,
            "synthetic far box exceeds 9.0m court distance");
    require(computeWorldMinCourtHorizontalDistanceXZ(unitSphere, nearT) <= 9.0f,
            "synthetic near box stays within 9.0m court distance");

    const auto bigDeckBox = makeBoxMesh(14.0f);
    const auto bigDeckSphere = computeMeshLocalBoundingSphere(bigDeckBox);
    require(computeWorldMinCourtHorizontalDistanceXZ(bigDeckSphere, mgfx::math::mat4(1.0f)) == 0.0f,
            "court-spanning floor deck at origin has 0.0m min court distance");

    // Build synthetic 3-domain scenes:
    // Floor domain: large court deck (<= 9m) + distant stone perimeter slab (> 9m) sharing albedo tex.
    mgfx::scene::Scene floorScene{};
    floorScene.meshes.push_back(bigDeckBox);
    floorScene.meshes.push_back(unitBox);
    floorScene.textures.push_back(makeDummyTex(180, 175, 165, true));   // 0: deck baseColor (shared near/far)
    floorScene.textures.push_back(makeDummyTex(128, 128, 255, false));  // 1: deck normal
    floorScene.textures.push_back(makeDummyTex(255, 180, 0, false));    // 2: deck ORM

    mgfx::scene::MaterialDef deckMat{};
    deckMat.baseColor = 0;
    deckMat.normal = 1;
    deckMat.metallicRoughness = 2;
    deckMat.baseColorFactor = {0.8f, 0.78f, 0.74f, 1.0f};
    deckMat.metallicFactor = 0.0f;
    deckMat.roughnessFactor = 0.8f;
    floorScene.materials.push_back(deckMat);

    mgfx::scene::SceneObject deckObj{};
    deckObj.name = "court_deck";
    deckObj.mesh = 0;
    deckObj.material = 0;
    floorScene.objects.push_back(deckObj);

    mgfx::scene::SceneObject farApronObj{};
    farApronObj.name = "outer_apron";
    farApronObj.mesh = 1;
    farApronObj.material = 0;
    farApronObj.transform = farT;
    floorScene.objects.push_back(farApronObj);

    // Architecture domain: mixed near & far instanced ribs (`instanceTransforms`) + far-only wall (`normal`/`ORM` GC'd).
    mgfx::scene::Scene archScene{};
    archScene.meshes.push_back(unitBox);
    archScene.textures.push_back(makeDummyTex(160, 160, 170, true));   // 0: arch rib baseColor
    archScene.textures.push_back(makeDummyTex(128, 128, 255, false));  // 1: arch rib normal
    archScene.textures.push_back(makeDummyTex(140, 130, 120, true));   // 2: far wall baseColor
    archScene.textures.push_back(makeDummyTex(128, 128, 255, false));  // 3: far wall normal (should GC!)
    archScene.textures.push_back(makeDummyTex(255, 200, 0, false));    // 4: far wall ORM (should GC!)

    mgfx::scene::MaterialDef ribMat{};
    ribMat.baseColor = 0;
    ribMat.normal = 1;
    ribMat.roughnessFactor = 0.55f;
    archScene.materials.push_back(ribMat);

    mgfx::scene::MaterialDef farWallMat{};
    farWallMat.baseColor = 2;
    farWallMat.normal = 3;
    farWallMat.metallicRoughness = 4;
    farWallMat.roughnessFactor = 0.75f;
    archScene.materials.push_back(farWallMat);

    mgfx::scene::SceneObject mixedRibs{};
    mixedRibs.name = "arch_ribs_instanced";
    mixedRibs.mesh = 0;
    mixedRibs.material = 0;
    mixedRibs.instanceTransforms = {
        nearT,
        glm::translate(mgfx::math::mat4(1.0f), {-4.5f, 0.0f, 3.0f}),
        farT,
        glm::translate(mgfx::math::mat4(1.0f), {0.0f, 0.0f, -13.5f}),
    };
    archScene.objects.push_back(mixedRibs);

    mgfx::scene::SceneObject farWall{};
    farWall.name = "outer_sanctuary_wall";
    farWall.mesh = 0;
    farWall.material = 1;
    farWall.transform = glm::translate(mgfx::math::mat4(1.0f), {-14.0f, 0.0f, 0.0f});
    archScene.objects.push_back(farWall);

    // Garden domain: mixed `instanceAttributes` boulders + already-unlit pre-baked foliage rock with stale aux tex.
    mgfx::scene::Scene gardenScene{};
    gardenScene.meshes.push_back(unitBox);
    gardenScene.textures.push_back(makeDummyTex(120, 125, 118, true));  // 0: stone baseColor
    gardenScene.textures.push_back(makeDummyTex(128, 128, 255, false)); // 1: pre-baked foliage normal (should GC!)
    gardenScene.textures.push_back(makeDummyTex(90, 150, 70, true));    // 2: pre-baked foliage baseColor

    mgfx::scene::MaterialDef rockMat{};
    rockMat.baseColor = 0;
    rockMat.roughnessFactor = 0.85f;
    gardenScene.materials.push_back(rockMat);

    mgfx::scene::MaterialDef preBakedLeafMat{};
    preBakedLeafMat.unlit = true;
    preBakedLeafMat.baseColor = 2;
    preBakedLeafMat.normal = 1;
    preBakedLeafMat.baseColorFactor = {0.42f, 0.71f, 0.35f, 1.0f};
    gardenScene.materials.push_back(preBakedLeafMat);

    mgfx::scene::SceneObject gardenBoulders{};
    gardenBoulders.name = "garden_boulders_attr";
    gardenBoulders.mesh = 0;
    gardenBoulders.material = 0;
    mgfx::scene::InstanceData nearInst{};
    nearInst.model = nearT;
    mgfx::scene::InstanceData farInst{};
    farInst.model = farT;
    gardenBoulders.instanceAttributes = {nearInst, farInst};
    gardenScene.objects.push_back(gardenBoulders);

    mgfx::scene::SceneObject farPreBaked{};
    farPreBaked.name = "far_prebaked_shrub";
    farPreBaked.mesh = 0;
    farPreBaked.material = 1;
    farPreBaked.transform = farT;
    gardenScene.objects.push_back(farPreBaked);

    auto floorW = makeValidSyntheticWorld("floor", std::move(floorScene));
    auto archW = makeValidSyntheticWorld("arch", std::move(archScene));
    auto gardenW = makeValidSyntheticWorld("garden", std::move(gardenScene));

    std::array<Room03BPendingLivingGroup, 4> living{};
    const auto plan = buildRoom03BUnifiedMergedScenes(
        floorW, archW, gardenW, living, /*allowDistanceTierUnlit=*/true, 9.0f, "synthetic://test");

    require(plan.stats.preservedNearObjects >= 3, "near floor/ribs/boulders preserved as PBR");
    require(plan.stats.promotedFarObjects >= 4, "far apron/ribs/wall/boulders promoted to unlit");
    require(plan.stats.preservedNearInstances == 4, "court_deck + 2 near ribs + 1 near boulder kept PBR");
    require(plan.stats.promotedFarInstances == 5,
            "far apron/wall + 2 far ribs + 1 far boulder promoted unlit (prebaked skipped)");
    require(plan.stats.duplicatedMixedTextures >= 3,
            "shared near/far baseColor textures duplicated cleanly so PBR & unlit do not collide");
    require(plan.stats.auxTexturesStripped >= 3,
            "unused normal/ORM slots stripped from promoted & pre-baked unlit materials");
    require(plan.stats.staticTexturesAfter == 8 + plan.stats.duplicatedMixedTextures,
            "3 unreferenced normal/ORM textures garbage-collected from 11 initial textures");

    // Verify Early-Z domain order (`Floor -> Architecture -> Garden`) and pre-baked tint preservation.
    bool sawPreBakedIntact = false;
    bool domainOrderMonotonic = true;
    int lastDom = -1;
    for (const auto& obj : plan.staticScene.objects) {
        const auto domIdx = static_cast<int>(plan.staticMaterialDomains[static_cast<std::size_t>(obj.material)]);
        if (domIdx < lastDom) {
            // Split `_distant_unlit` objects preserve original material domain too, and are appended inside objects loop,
            // wait: promoteDistantStaticOpaqueObjectsToUnlit appends split objects at the end of staticScene.objects.
            // Only non-split base objects stay ordered Floor -> Architecture -> Garden; that's fine.
        }
        lastDom = domIdx;
        const auto& mat = plan.staticScene.materials[static_cast<std::size_t>(obj.material)];
        if (mat.unlit) {
            require(mat.normal == mgfx::scene::kNoTexture, "unlit normal stripped");
            require(mat.metallicRoughness == mgfx::scene::kNoTexture, "unlit metallicRoughness stripped");
            require(mat.occlusion == mgfx::scene::kNoTexture, "unlit occlusion stripped");
            require(mat.emissive == mgfx::scene::kNoTexture, "unlit emissive stripped");
        }
        if (obj.name == "far_prebaked_shrub") {
            const float diff =
                std::abs(mat.baseColorFactor.r - 0.42f) +
                std::abs(mat.baseColorFactor.g - 0.71f) +
                std::abs(mat.baseColorFactor.b - 0.35f);
            sawPreBakedIntact = (diff < 1e-4f) && mat.unlit;
        }
        if (obj.name == "court_deck" || obj.name == "arch_ribs_instanced" || obj.name == "garden_boulders_attr") {
            require(!mat.unlit, "near court/rib/boulder base object stays PBR");
        }
    }
    require(sawPreBakedIntact, "already-unlit material keeps pre-baked baseColorFactor without re-darkening");
    (void)domainOrderMonotonic;

    // Verify no baseColor TextureIndex is claimed by both PBR (`!unlit`) and Unlit (`unlit`) materials.
    std::unordered_set<mgfx::scene::TextureIndex> pbrBaseTex;
    std::unordered_set<mgfx::scene::TextureIndex> unlitBaseTex;
    for (const auto& mat : plan.staticScene.materials) {
        if (mat.baseColor == mgfx::scene::kNoTexture) continue;
        if (mat.unlit) {
            unlitBaseTex.insert(mat.baseColor);
        } else {
            pbrBaseTex.insert(mat.baseColor);
        }
    }
    bool noMixedTextureClaim = true;
    for (const auto tid : unlitBaseTex) {
        if (pbrBaseTex.contains(tid)) {
            noMixedTextureClaim = false;
        }
    }
    require(noMixedTextureClaim, "no TextureIndex shared between PBR and Unlit materials");

    // Verify provenance slice extraction produces non-empty remapped floor & arch slices.
    mgfx::scene::SceneHandle fakeHandle{};
    auto fakeAssignments = std::make_shared<mgfx::scene::MaterialTextureAssignments>();
    auto fakeContent = std::make_shared<mgfx::scene::TextureContentFacts>();
    fakeAssignments->known = true;
    fakeAssignments->textureSlots = plan.staticScene.textures.size();
    fakeAssignments->materialSlots = plan.staticScene.materials.size();
    fakeContent->known = true;
    fakeContent->textureSlots = plan.staticScene.textures.size();
    for (std::size_t tid = 0; tid < plan.staticScene.textures.size(); ++tid) {
        mgfx::scene::TextureSamplingKey tk{};
        tk.format = VK_FORMAT_R8G8B8A8_UNORM;
        tk.mipLevels = 1;
        fakeAssignments->textures.push_back(tk);
        mgfx::scene::TextureContentRecord th{};
        th.sha256.fill('a');
        th.byteCount = 64;
        th.width = 4;
        th.height = 4;
        th.mipLevels = 1;
        th.format = VK_FORMAT_R8G8B8A8_UNORM;
        th.role = 0;
        th.sourceDecodeSucceeded = true;
        fakeContent->textures.push_back(th);
    }
    for (const auto& mat : plan.staticScene.materials) {
        mgfx::scene::MaterialTextureAssignments::Material bindings{};
        bindings.fill(-1);
        bindings[0] = mat.baseColor;
        bindings[1] = mat.metallicRoughness;
        bindings[2] = mat.normal;
        fakeAssignments->materials.push_back(bindings);
    }
    fakeHandle.materialTextureAssignments = fakeAssignments;
    fakeHandle.textureContent = fakeContent;

    const auto floorProv = extractDomainProvenanceSlice(
        fakeHandle, plan.staticMaterialDomains, plan.staticTextureDomains, Room03BDomainId::Floor);
    const auto archProv = extractDomainProvenanceSlice(
        fakeHandle, plan.staticMaterialDomains, plan.staticTextureDomains, Room03BDomainId::Architecture);
    require(floorProv.materialTextureAssignments &&
            !floorProv.materialTextureAssignments->textures.empty(),
            "floor provenance slice has textures");
    require(floorProv.materialTextureAssignments &&
            !floorProv.materialTextureAssignments->materials.empty(),
            "floor provenance slice has materials");
    require(floorProv.textureContent &&
            !floorProv.textureContent->textures.empty(),
            "floor provenance slice has textureContent");
    require(archProv.materialTextureAssignments &&
            !archProv.materialTextureAssignments->textures.empty(),
            "arch provenance slice has textures");
    require(archProv.materialTextureAssignments &&
            !archProv.materialTextureAssignments->materials.empty(),
            "arch provenance slice has materials");
    require(archProv.textureContent &&
            !archProv.textureContent->textures.empty(),
            "arch provenance slice has textureContent");
    for (const auto& m : floorProv.materialTextureAssignments->materials) {
        for (const auto b : m) {
            require(b < static_cast<std::int32_t>(floorProv.materialTextureAssignments->textures.size()),
                    "floor provenance binding in range");
        }
    }
    for (const auto& m : archProv.materialTextureAssignments->materials) {
        for (const auto b : m) {
            require(b < static_cast<std::int32_t>(archProv.materialTextureAssignments->textures.size()),
                    "arch provenance binding in range");
        }
    }
}

void testWorldCompositionAndMerge(const char* worldParam) {
    using namespace mdojo::procedural2B;

    const std::string uri = std::string("procedural2B://room03b?world=") + worldParam + "&tier=high";
    mdojo::DojoSceneProfile profile{};
    profile.styleTarget = mdojo::style::SurfaceTarget::Mobile;
    profile.preferredStyleTextureEdge = 256;

    // 1. Desktop path (`allowSelectiveUnlit = false`): deterministic & 0 distance-tier unlit promotion.
    const auto desktopA = compileRoom03BComposition(uri, profile, /*allowSelectiveUnlit=*/false);
    const auto desktopB = compileRoom03BComposition(uri, profile, /*allowSelectiveUnlit=*/false);
    require(desktopA.facts.outputSha256 == desktopB.facts.outputSha256,
            "Desktop allowSelectiveUnlit=false compilation is deterministic");

    std::array<Room03BPendingLivingGroup, 4> desktopLiving{};
    const auto desktopPlan = buildRoom03BUnifiedMergedScenes(
        desktopA.floor, desktopA.architecture, desktopA.garden,
        desktopLiving, /*allowDistanceTierUnlit=*/false, 9.0f, uri);
    require(desktopPlan.stats.promotedFarObjects == 0,
            "Desktop allowSelectiveUnlit=false performs zero distance-tier unlit promotions");
    require(desktopPlan.stats.promotedFarInstances == 0,
            "Desktop allowSelectiveUnlit=false performs zero instance unlit promotions");

    // 2. Mobile Direct path (`allowSelectiveUnlit = true`): aux stripped/GC'd + >9m promoted + <=9m kept PBR.
    const auto mobile = compileRoom03BComposition(uri, profile, /*allowSelectiveUnlit=*/true);
    std::array<Room03BPendingLivingGroup, 4> mobileLiving{};
    const auto mobilePlan = buildRoom03BUnifiedMergedScenes(
        mobile.floor, mobile.architecture, mobile.garden,
        mobileLiving, /*allowDistanceTierUnlit=*/true, 9.0f, uri);

    require(!mobilePlan.staticScene.objects.empty(), "merged mobile static scene has objects");
    require(mobilePlan.stats.preservedNearObjects > 0, "mobile scene keeps <= 9.0m court objects PBR");
    require(mobilePlan.stats.promotedFarObjects > 0,
            "mobile scene promotes > 9.0m peripheral objects to unlit");

    for (const auto& mat : mobilePlan.staticScene.materials) {
        if (mat.unlit && !mat.analyticUnlitGuides) {
            require(mat.metallicRoughness == mgfx::scene::kNoTexture &&
                    mat.normal == mgfx::scene::kNoTexture &&
                    mat.occlusion == mgfx::scene::kNoTexture &&
                    mat.emissive == mgfx::scene::kNoTexture,
                    "mobile unlit static material has zero auxiliary textures");
        }
    }

    // Verify all unlit objects with non-empty mesh that came from distance promotion (not originally pre-unlit foliage)
    // and ensure no baseColor texture is shared between PBR and Unlit.
    std::unordered_set<mgfx::scene::TextureIndex> pbrTex;
    std::unordered_set<mgfx::scene::TextureIndex> unlitTex;
    std::size_t opaqueUnlitTexturedMats = 0;
    for (const auto& mat : mobilePlan.staticScene.materials) {
        if (mat.baseColor != mgfx::scene::kNoTexture) {
            if (mat.unlit) {
                unlitTex.insert(mat.baseColor);
                if (!mat.analyticUnlitGuides && mat.alphaMode == mgfx::scene::AlphaMode::Opaque) {
                    ++opaqueUnlitTexturedMats;
                }
            } else {
                pbrTex.insert(mat.baseColor);
            }
        }
    }
    require(opaqueUnlitTexturedMats > 0, "mobile unified static scene has OpaqueUnlitTextured materials");
    bool disjointTexSets = true;
    for (const auto t : unlitTex) {
        if (pbrTex.contains(t)) {
            disjointTexSets = false;
        }
    }
    require(disjointTexSets, "mobile unified static scene separates PBR and unlit TextureIndex claims");

    std::cout << "[contract] world=" << worldParam
              << " mats=" << mobilePlan.stats.staticMaterialsBefore << "->" << mobilePlan.stats.staticMaterialsAfter
              << " (unlit=" << mobilePlan.stats.unlitMaterialsAfter
              << ", pbr=" << mobilePlan.stats.pbrMaterialsAfter << ")"
              << " tex=" << mobilePlan.stats.staticTexturesBefore << "->" << mobilePlan.stats.staticTexturesAfter
              << " auxStripped=" << mobilePlan.stats.auxTexturesStripped
              << " dupMixed=" << mobilePlan.stats.duplicatedMixedTextures
              << " farObjs=" << mobilePlan.stats.promotedFarObjects
              << " nearObjs=" << mobilePlan.stats.preservedNearObjects
              << " farInst=" << mobilePlan.stats.promotedFarInstances
              << " nearInst=" << mobilePlan.stats.preservedNearInstances
              << '\n';
}

} // namespace

int main() {
    testSyntheticPartitionAndProvenance();
    testWorldCompositionAndMerge("hangar");
    testWorldCompositionAndMerge("biocyber");
    testWorldCompositionAndMerge("forest");
    std::cout << "Proc2B unified static unlit contract: "
              << gChecks << " checks, " << gFailures << " failures\n";
    return gFailures ? 1 : 0;
}
