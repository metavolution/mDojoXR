#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#include "app/SceneAssetSelection.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/QuestRoomSelection.h"
#include "assets/ScenePreparation.h"
#include "mgfx/scene/AssetValidation.h"
#include "render/DojoForestAstraRoom.h"
#include "render/forest/astra/AstraBiome.h"
#include "render/forest/astra/AstraEcology.h"

static void require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }

static void checkBlossomExtraction() {
    using namespace mdojo;
    bool sawSingleVariant = false, sawBothVariants = false, sawShadowTwin = false;
    for (bool splitShadows : {false, true}) {
        for (unsigned flowerCount : {0u, 1u, 8u}) {
            DojoSceneProfile profile;
            auto& budget = profile.astraBudget;
            budget.terrainGridX = budget.terrainGridZ = 8;
            budget.textureEdge = 8;
            budget.maxTrees = 4;
            budget.maxBoulders = 2;
            budget.maxFerns = 8;
            budget.maxGrassClusters = 6;
            budget.flowerColonies = flowerCount == 0 ? 0 : 1;
            budget.flowersPerColony = flowerCount;
            budget.canopyShadowLeafStride = splitShadows ? 2 : 1;
            budget.fernShadowCasterRadius = splitShadows ? 9 : 64;
            const auto built = buildDojoForestAstraRoom(profile);

            // Compare the handoff to its independent shared-botany input. In
            // particular, a valid index alone cannot detect a wrong mesh remap.
            const auto cfg = forest::astra::biomeForProfile(profile);
            forest::ForestWorldField field(cfg.worldField);
            const auto ecology = forest::astra::generateEcology(field, cfg.scatter);
            const auto source = forest::buildForestBotanyScene(field, ecology, cfg.botany);
            std::size_t staticIndex = 0, detailIndex = 0;
            for (const auto& object : source.scene.objects) {
                const auto& mesh = source.scene.meshes.at(object.mesh);
                const auto tag = object.metadata.at("mdojo:surface");
                if (tag != "forest.flower.corolla") {
                    const auto& actual = built.roomScene.objects.at(staticIndex++);
                    const auto& actualMesh = built.roomScene.meshes.at(actual.mesh);
                    require(actual.name == object.name && actualMesh.name == mesh.name &&
                                actual.material == object.material && actual.metadata == object.metadata &&
                                actual.transform == object.transform,
                            "static object order and exact mesh/material identity must survive extraction");
                    if (tag != "forest.canopy") {
                        require(actualMesh.indices == mesh.indices &&
                                    actualMesh.vertices.size() == mesh.vertices.size(),
                                "static non-canopy topology must survive extraction");
                        for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
                            require(actualMesh.vertices[vi].position == mesh.vertices[vi].position,
                                    "static non-canopy positions must survive extraction");
                    }
                    continue;
                }
                const auto& prototype = built.blossomScene.objects.at(detailIndex);
                const auto& batch = built.blossoms.at(detailIndex++);
                const auto& actualMesh = built.blossomScene.meshes.at(batch.meshIndex);
                require(prototype.name == object.name && prototype.metadata == object.metadata &&
                            prototype.transform == object.transform && prototype.windSway == object.windSway &&
                            prototype.castShadows == object.castShadows && prototype.material == object.material &&
                            prototype.mesh == static_cast<mgfx::scene::MeshIndex>(batch.meshIndex) &&
                            batch.materialIndex == static_cast<std::uint32_t>(object.material),
                        "dynamic prototypes must retain object and resource identity");
                require(prototype.instanceTransforms.empty() && prototype.instanceTints.empty() &&
                            prototype.instancePbrOverrides.empty() && batch.roots == object.instanceTransforms,
                        "only the dynamic batch may retain the ordered root transforms");
                require(actualMesh.name == mesh.name && actualMesh.indices == mesh.indices &&
                            actualMesh.vertices.size() == mesh.vertices.size(),
                        "dynamic prototype topology must survive extraction");
                for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi) {
                    const auto& a = actualMesh.vertices[vi];
                    const auto& b = mesh.vertices[vi];
                    require(a.position == b.position && a.normal == b.normal && a.tangent == b.tangent &&
                                a.uv == b.uv && a.color == b.color &&
                                a.joints == b.joints && a.weights == b.weights,
                            "dynamic vertex attributes must survive extraction");
                }
                std::vector<std::uint32_t> seeds;
                for (const auto& flower : ecology.flowers)
                    if (flower.variantId % 2u == static_cast<unsigned>(object.name.back() - '0'))
                        seeds.push_back(flower.seed);
                require(batch.seeds == seeds && batch.roots.size() == seeds.size() && batch.hasBounds,
                        "dynamic roots and seeds must retain their exact source order and bounds");
                for (const auto& root : batch.roots)
                    for (const auto& vertex : actualMesh.vertices) {
                        const auto point = mgfx::math::vec3(root * mgfx::math::vec4(vertex.position, 1.0f));
                        require(glm::length(point - batch.localBounds.center) <= batch.localBounds.radius + 1e-3f,
                                "dynamic batch bounds must contain every rooted prototype vertex");
                    }
            }
            sawSingleVariant |= detailIndex == 1;
            sawBothVariants |= detailIndex == 2;
            require(detailIndex == built.blossoms.size() && detailIndex == built.blossomScene.objects.size() &&
                        detailIndex == built.blossomScene.meshes.size(),
                    "each source corolla must transfer to exactly one dynamic prototype and batch");
            for (; staticIndex < built.roomScene.objects.size(); ++staticIndex) {
                const auto& twin = built.roomScene.objects[staticIndex];
                require(splitShadows && twin.name.ends_with("-shadow-free") && !twin.castShadows,
                        "only shadow-free twins may follow the original static object sequence");
                sawShadowTwin = true;
            }
            std::size_t vertices = 0, triangles = 0, shadowTriangles = 0;
            for (const auto& object : built.roomScene.objects) {
                require(object.metadata.at("mdojo:surface") != "forest.flower.corolla",
                        "static room must not retain extracted corollas");
                const auto& mesh = built.roomScene.meshes.at(object.mesh);
                const auto count = std::max<std::size_t>(1, object.instanceTransforms.size());
                vertices += mesh.vertices.size() * count;
                triangles += mesh.indices.size() / 3 * count;
                if (object.castShadows) shadowTriangles += mesh.indices.size() / 3 * count;
            }
            for (const auto& batch : built.blossoms) {
                const auto& mesh = built.blossomScene.meshes.at(batch.meshIndex);
                vertices += mesh.vertices.size() * batch.roots.size();
                triangles += mesh.indices.size() / 3 * batch.roots.size();
            }
            require(vertices == built.stats.totalVertices && triangles == built.stats.totalTriangles &&
                        shadowTriangles == built.shadowCasterTriangles,
                    "extraction must conserve exact effective geometry and caster counts");
            require(!mgfx::scene::validateScene(built.roomScene).hasErrors() &&
                        !mgfx::scene::validateScene(built.blossomScene).hasErrors(),
                    "extracted scenes must retain valid CPU references");
        }
    }
    require(sawSingleVariant && sawBothVariants && sawShadowTwin,
            "extraction fixtures must cover single/both corolla variants and appended shadow twins");
}

static void checkBlossomResourceDemand() {
    using namespace mdojo;
    DojoSceneProfile profile;
    auto& budget = profile.astraBudget;
    budget.terrainGridX = budget.terrainGridZ = 8;
    budget.textureEdge = 8;
    budget.maxTrees = budget.maxBoulders = budget.maxFerns = budget.maxGrassClusters = 1;
    for (unsigned demand : {0u, 1u, 2u}) {
        budget.flowerColonies = demand == 0 ? 0 : 2;
        budget.flowersPerColony = demand == 1 ? 0 : 1;
        const auto built = buildDojoForestAstraRoom(profile);
        require(!built.roomScene.objects.empty() && !built.roomScene.meshes.empty() &&
                    !built.roomScene.materials.empty() && !built.roomScene.textures.empty(),
                "blossom demand must retain a drawable textured primary room");
        require(!mgfx::scene::validateScene(built.roomScene).hasErrors(),
                "blossom demand must retain valid primary mesh/material references");
        require(built.blossomScene.sourceFormat == "PROCEDURAL", "blossom provenance changed");
        if (demand < 2) {
            require(built.ecology.flowers.empty() && built.blossoms.empty() &&
                        built.blossomScene.objects.empty() && built.blossomScene.meshes.empty() &&
                        built.blossomScene.materials.empty() && built.blossomScene.textures.empty(),
                    "absent Astra blossoms must retain no detail objects, meshes, materials or textures");
            continue;
        }
        require(!built.ecology.flowers.empty() && !built.blossoms.empty() &&
                    built.blossomScene.materials.size() == built.roomScene.materials.size() &&
                    built.blossomScene.textures.size() == built.roomScene.textures.size(),
                "positive blossom demand must retain its shared resource tables");
        for (std::size_t i = 0; i < built.blossomScene.textures.size(); ++i) {
            const auto& detail = built.blossomScene.textures[i];
            const auto& primary = built.roomScene.textures[i];
            require(detail.preparedPayload && detail.preparedPayload == primary.preparedPayload &&
                        detail.uri == primary.uri && detail.role == primary.role && detail.sRGB == primary.sRGB,
                    "blossom resource copies must preserve immutable payloads and texture interpretation");
        }
        std::size_t roots = 0;
        for (const auto& batch : built.blossoms) {
            require(!batch.roots.empty() && batch.roots.size() == batch.seeds.size() &&
                        batch.meshIndex < built.blossomScene.meshes.size() &&
                        batch.materialIndex < built.blossomScene.materials.size(),
                    "positive blossom resource demand must retain aligned drawable batches");
            roots += batch.roots.size();
        }
        require(roots == built.ecology.flowers.size() &&
                    !mgfx::scene::validateScene(built.blossomScene).hasErrors(),
                "positive blossoms must retain complete valid root coverage");
    }
}

static void checkCanopyMaterialBudget(const mgfx::scene::Scene& scene) {
    bool hasRockGlow = false;
    for (const auto& object : scene.objects) {
        if (!object.name.starts_with("forest-lichtung/boulders-v")) continue;
        for (const auto& pbr : object.instancePbrOverrides) hasRockGlow |= pbr.w > 0.0f;
    }
    require(hasRockGlow, "Astra retains authored boulder glow independently of original forest");
    std::size_t canopyObjects = 0, mappedOtherMaterials = 0;
    for (const auto& object : scene.objects) {
        const auto tag = object.metadata.find("mdojo:surface");
        if (tag == object.metadata.end() || tag->second != "forest.canopy") continue;
        const auto& material = scene.materials.at(object.material);
        require(material.normal == mgfx::scene::kNoTexture,
                "Astra canopy uses geometric normals without normal texture work");
        require(material.metallicRoughness != mgfx::scene::kNoTexture &&
                material.occlusion != mgfx::scene::kNoTexture,
                "canopy retains mapped roughness and occlusion");
        require(material.doubleSided && material.alphaMode == mgfx::scene::AlphaMode::Opaque,
                "canopy retains two-sided opaque coverage");
        ++canopyObjects;
    }
    for (const auto& material : scene.materials) {
        if (material.name == "forest-bark-trunk" || material.name == "forest-terrain-soil-moss" ||
            material.name == "forest-granite-moss-boulder" || material.name == "forest-fern-grass-foliage") {
            require(material.normal != mgfx::scene::kNoTexture, "near-surface mapped detail retained");
            ++mappedOtherMaterials;
        }
    }
    require(canopyObjects > 0 && mappedOtherMaterials == 4, "material fixture covers canopy and other surfaces");
}

// Derive the frame from actual indexed positions/UVs, independently of the
// generator's local axis names. A neutral normal texture cannot expose this bug.
static std::size_t checkCanopyFrames(const mgfx::scene::Scene& scene) {
    std::size_t triangles = 0;
    for (const auto& mesh : scene.meshes) {
        if (!mesh.name.starts_with("forest-tree-canopy-proto-")) continue;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const auto& a = mesh.vertices.at(mesh.indices[i]);
            const auto& b = mesh.vertices.at(mesh.indices[i + 1]);
            const auto& c = mesh.vertices.at(mesh.indices[i + 2]);
            const auto e1 = b.position - a.position;
            const auto e2 = c.position - a.position;
            const auto d1 = b.uv - a.uv;
            const auto d2 = c.uv - a.uv;
            const float determinant = d1.x * d2.y - d1.y * d2.x;
            require(std::fabs(determinant) > 1e-6f, "canopy UV triangle is nondegenerate");
            const auto tangent = glm::normalize((e1 * d2.y - e2 * d1.y) / determinant);
            const auto bitangent = glm::normalize((e2 * d1.x - e1 * d2.x) / determinant);
            for (const auto* vertex : {&a, &b, &c}) {
                const auto n = glm::normalize(vertex->normal);
                const auto t = glm::normalize(mgfx::math::vec3(vertex->tangent));
                const auto reconstructedB = glm::normalize(glm::cross(n, t)) * vertex->tangent.w;
                require(glm::dot(t, tangent) > 0.9999f, "canopy tangent follows positive UV-u");
                require(glm::dot(reconstructedB, bitangent) > 0.9999f,
                        "canopy handedness reconstructs positive UV-v");
                require(glm::dot(glm::normalize(glm::cross(e1, e2)), n) > 0.9999f,
                        "canopy winding agrees with normal");
            }
            ++triangles;
        }
    }
    require(triangles > 0, "canopy frame fixture exercised production leaves");
    return triangles;
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--blossom-extraction") {
            checkBlossomExtraction();
            std::puts("Astra blossom extraction contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--blossom-resource-demand") {
            checkBlossomResourceDemand();
            std::puts("Astra blossom resource demand contract ok");
            return 0;
        }
        checkBlossomExtraction();
        checkBlossomResourceDemand();
        using namespace mdojo;
        const char* args[]={"mdojoxr","--forest-astra"};
        auto options=parseOptions(2,const_cast<char**>(args));
        require(selectSceneAssets(options).roomAssetPath==kProceduralForestAstraRoomUri,"Astra CLI selection");
        AppOptions uri; uri.roomAsset=std::string(kProceduralForestAstraRoomUri);
        require(selectSceneAssets(uri).roomAssetPath==kProceduralForestAstraRoomUri,"explicit Astra URI retained");
        const char* precedence[]={"mdojoxr","--forest-astra","--forest-room"};
        require(selectSceneAssets(parseOptions(3,const_cast<char**>(precedence))).roomAssetPath==kProceduralForestRoomUri,"original room remains selectable");
        const auto high = resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High).scene;
        for (const auto p : {GraphicsProfile::Mobile, GraphicsProfile::Desktop}) {
            for (const auto d : {GraphicsDetail::Low, GraphicsDetail::High}) {
                auto scene = resolveGraphicsQuality(p,d).scene;
                const auto recipe = forest::astra::biomeForProfile(scene);
                require(recipe.scatter.maxTrees == (p==GraphicsProfile::Mobile?30u:48u), "effective tree caps preserved");
                require(recipe.scatter.maxGrassClusters == (p==GraphicsProfile::Mobile?270u:660u), "effective grass caps preserved");
                require(recipe.botany.terrainGridX == (p==GraphicsProfile::Mobile?56u:104u), "effective terrain grid preserved");
                scene.maxDecorationTriangles = 0;
                scene.maxTransmissiveCrystalInstances = 100;
                require(forest::astra::biomeForProfile(scene).scatter.maxGrassClusters == recipe.scatter.maxGrassClusters,
                        "Astra cannot infer quality from decorations/crystals");
                AppOptions quest;
                quest.proceduralRoom = quest.forestRoom = quest.forestAstraRoom = true;
                applyQuestRoomSelection(quest,QuestRoom::ForestAstra,"/package/room01-complete.glb");
                const auto selected = selectSceneAssets(quest);
                require(selected.roomAssetPath == kProceduralForestAstraRoomUri,"Quest Astra uses shared selection");
                const auto identity = questSceneWorkloadIdentity(selected.roomAssetPath,scene);
                require(identity.room == "forest-astra" && identity.astraBudget == scene.astraBudget,"copied effective recipe identity");
                applyQuestRoomSelection(quest,QuestRoom::Room01,"/package/room01-complete.glb");
                require(selectSceneAssets(quest).roomAssetPath == "/package/room01-complete.glb","Room01 clears forest flags");
            }
        }
        QuestRoom chosen=QuestRoom::Room01;
        require(parseQuestRoom("forest-astra",chosen) && chosen==QuestRoom::ForestAstra,"allowlisted Astra launch token");
        for (auto invalid : {"", "../room01", "procedural://forest-lichtung-02-astra", "Forest-Astra", "forest-astra\n"})
            require(!parseQuestRoom(invalid,chosen) && chosen==QuestRoom::ForestAstra,"invalid room leaves choice unchanged");
        require(parseQuestRoom("room01",chosen) && chosen==QuestRoom::Room01,"allowlisted default launch token");
        require(questSceneWorkloadIdentity("/arbitrary/custom.glb",high).room.empty(),"unknown room cannot claim benchmark identity");
        auto cfg=forest::astra::biomeForProfile(high);
        require(cfg.petalFlurry.numPetals==0,"no detached petals");
        forest::ForestWorldField a(cfg.worldField), b(cfg.worldField);
        auto first=forest::astra::generateEcology(a,cfg.scatter);
        auto second=forest::astra::generateEcology(b,cfg.scatter);
        require(first.trees.size()>20 && first.ferns.size()>30 && first.grass.size()>200 && first.flowers.size()>10,"rich ecology layers");
        require(first.trees.size()==second.trees.size(),"deterministic counts");
        bool near=false,far=false;
        for(std::size_t i=0;i<first.trees.size();++i) {
            const auto& t=first.trees[i];
            require(t.position==second.trees[i].position,"deterministic anchors");
            require(a.pathDistance(t.position.x,t.position.z)>3,"tree path exclusion");
            near |= t.position.z > -7; far |= t.position.z < -14;
            for(std::size_t j=0;j<i;++j) {
                auto d=mgfx::math::vec2(t.position.x-first.trees[j].position.x,t.position.z-first.trees[j].position.z);
                require(glm::length(d)>=2.35f,"minimum tree spacing");
            }
        }
        require(near&&far,"budget spans foreground and background");
        require(first.colonyLights.empty(),"no per-flower punctual lights");
        auto built=buildDojoForestAstraRoom(high);
        checkCanopyMaterialBudget(built.roomScene);
        const auto desktopCanopyTriangles = checkCanopyFrames(built.roomScene);
        std::size_t flowers=0;
        for(const auto& batch:built.blossoms) {
            require(batch.roots.size()==batch.seeds.size(),"root/seed stream alignment");
            require(batch.meshIndex<built.blossomScene.meshes.size(),"dynamic prototype mesh");
            flowers+=batch.roots.size();
            for(auto seed:batch.seeds) {
                auto v=forest::astra::evaluateFlowerVisual(seed,12);
                require(v.emission>=0.1f&&v.emission<=0.38f,"bounded glow");
                require(v.tint==forest::astra::evaluateFlowerVisual(seed,12).tint,"repeatable visual time");
            }
        }
        require(flowers==built.ecology.flowers.size(),"all rooted blossoms rendered exactly once");
        for(const auto& f:built.ecology.flowers)
            require(std::fabs(f.position.y-a.terrainHeight(f.position.x,f.position.z))<1e-5f,"flower ground anchor");
        for(const auto& obj:built.roomScene.objects)
            require(obj.mesh>=0 && static_cast<std::size_t>(obj.mesh)<built.roomScene.meshes.size() &&
                    !built.roomScene.meshes[obj.mesh].vertices.empty(),"static mesh remapping valid");
        require(!mgfx::scene::validateScene(built.roomScene).hasErrors(),"static validation");
        require(!mgfx::scene::validateScene(built.blossomScene).hasErrors(),"blossom validation");
        const auto prepared = prepareSceneForAdoption(std::move(built.roomScene));
        require(prepared != nullptr,"static preparation");
        checkCanopyMaterialBudget(*prepared);
        require(checkCanopyFrames(*prepared) == desktopCanopyTriangles,
                "static preparation retains UV-aligned canopy frames");
        require(prepareSceneForAdoption(std::move(built.blossomScene))!=nullptr,"blossom preparation");
        require(forest::astra::biomeForProfile(DojoSceneProfile{}).scatter.maxGrassClusters<cfg.scatter.maxGrassClusters,"quality budgets");
        const auto mobileScene = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High).scene;
        auto mobileBuilt = buildDojoForestAstraRoom(mobileScene);
        checkCanopyMaterialBudget(mobileBuilt.roomScene);
        auto unsplitMobileProfile = mobileScene;
        unsplitMobileProfile.astraBudget.canopyShadowLeafStride = 1u;
        unsplitMobileProfile.astraBudget.fernShadowCasterRadius = 64u;
        auto unsplitMobileBuilt = buildDojoForestAstraRoom(unsplitMobileProfile);
        require(checkCanopyFrames(mobileBuilt.roomScene) == checkCanopyFrames(unsplitMobileBuilt.roomScene),
                "caster and shadow-free twins preserve every canopy triangle frame");
        require(mobileBuilt.stats.totalVertices == unsplitMobileBuilt.stats.totalVertices &&
                mobileBuilt.stats.totalTriangles == unsplitMobileBuilt.stats.totalTriangles,
                "Slice 77 shadow-caster split preserves exact main-pass vertex and triangle totals");
        require(mobileBuilt.shadowCasterTriangles > 0u &&
                mobileBuilt.shadowCasterTriangles < unsplitMobileBuilt.shadowCasterTriangles,
                "Slice 77 reduces Mobile ShadowPass caster triangle load while keeping primary casters");
        require(!mgfx::scene::validateScene(mobileBuilt.roomScene).hasErrors(),"mobile static validation after shadow split");
        require(glm::length(forest::astra::evaluateFlowerVisual(17,0).tint-forest::astra::evaluateFlowerVisual(17,10).tint)>0.001f,"slow color evolution");
        std::printf("forest astra contract ok: %zu trees, %zu rocks, %zu ferns, %zu grass, %zu flowers\n",
                    first.trees.size(),first.boulders.size(),first.ferns.size(),first.grass.size(),first.flowers.size());
        return 0;
    } catch(const std::exception& e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
}
