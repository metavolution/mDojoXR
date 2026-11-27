#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <glm/geometric.hpp>

#include "app/AppOptions.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/SceneAssetSelection.h"
#include "assets/ScenePreparation.h"
#include "render/DojoForestRoom.h"
#include "render/DojoProceduralLightPolicy.h"
#include "render/DojoSceneLayout.h"
#include "render/OptionalScenePublication.h"
#include "render/forest/ForestProceduralTextures.h"

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// Value comparisons deliberately avoid padding, cache addresses and count-only parity.
template <typename T, typename Values>
void requireSameValues(const std::vector<T>& a, const std::vector<T>& b,
                       Values values, const char* message) {
    require(a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [&](const T& x, const T& y) { return values(x) == values(y); }), message);
}

void requireSameForestScene(const mgfx::scene::Scene& a, const mgfx::scene::Scene& b) {
    require(a.sourceFormat == b.sourceFormat && a.sourcePath == b.sourcePath &&
                a.metadata == b.metadata && a.preferStaticChunkReplay == b.preferStaticChunkReplay &&
                a.meshes.size() == b.meshes.size(), "forest scene identity/mesh count changed");
    // This fixture is static, texture-free procedural content, not a general Scene comparator.
    for (const auto* scene : {&a, &b}) {
        require(scene->textures.empty() && scene->lights.empty() && !scene->atmosphereAuthored &&
                    scene->nodes.empty() && scene->rootNodes.empty() && scene->skins.empty() &&
                    scene->animations.empty() && scene->jointMatrices.empty(),
                "staged forest fixture unexpectedly acquired textures, lights or animation");
    }
    for (std::size_t i = 0; i < a.meshes.size(); ++i) {
        const auto& x = a.meshes[i];
        const auto& y = b.meshes[i];
        const auto meshFacts = [](const auto& mesh) {
            return std::tie(mesh.name, mesh.indices, mesh.preparedTriangleSourceOrdinals,
                mesh.sourceHasNormals, mesh.sourceHasUv0, mesh.sourceHasTangents,
                mesh.sourceHasColors, mesh.sourceTangentsRepaired, mesh.preparedHasUv0,
                mesh.preparedHasMikkTangents);
        };
        require(meshFacts(x) == meshFacts(y), "staged forest mesh indices/provenance changed");
        requireSameValues(x.vertices, y.vertices, [](const auto& v) {
            return std::tie(v.position, v.normal, v.uv, v.color, v.tangent, v.joints, v.weights);
        }, "staged forest vertex values changed");
        requireSameValues(x.chunks, y.chunks, [](const auto& chunk) {
            return std::tie(chunk.firstIndex, chunk.indexCount, chunk.bounds.center, chunk.bounds.radius);
        }, "staged forest chunk ranges/bounds changed");
    }
    requireSameValues(a.materials, b.materials, [](const auto& m) {
        return std::tie(m.name, m.baseColorFactor, m.metallicFactor, m.roughnessFactor,
            m.emissiveFactor, m.emissiveStrength, m.normalScale, m.occlusionStrength,
            m.baseColor, m.metallicRoughness, m.normal, m.occlusion, m.emissive,
            m.transmissionTex, m.specularTex, m.specularColorTex, m.thicknessTex,
            m.iridescenceTex, m.iridescenceThicknessTex, m.sheenColorTex, m.sheenRoughnessTex,
            m.clearcoatTex, m.clearcoatRoughnessTex, m.clearcoatNormalTex, m.anisotropyTex,
            m.alphaMode, m.alphaCutoff, m.doubleSided, m.unlit, m.ior, m.transmission,
            m.thickness, m.clearcoat, m.clearcoatRoughness, m.iridescenceFactor,
            m.iridescenceIor, m.iridescenceThicknessMin, m.iridescenceThicknessMax,
            m.specularWeight, m.specularColorFactor, m.sheenColorFactor, m.sheenRoughnessFactor,
            m.anisotropyStrength, m.anisotropyRotation, m.attenuationDistance,
            m.attenuationColor, m.sourceFormat, m.analyticUnlitGuides);
    }, "staged forest material values/bindings changed");
    requireSameValues(a.objects, b.objects, [](const auto& object) {
        return std::tie(object.name, object.transform, object.mesh, object.material,
            object.sourceNodeIndex, object.sourceMeshIndex, object.sourcePrimitiveIndex,
            object.sourceMaterialIndex, object.metadata, object.instanceTransforms,
            object.baseColorTint, object.instanceTints, object.instancePbrOverrides,
            object.windSway, object.castShadows, object.hasSkinning, object.jointOffset,
            object.numJoints, object.skinIndex, object.nodePose.nodeIndex, object.nodePose.sceneFromPose);
    }, "staged forest object placement/instances/material assignment changed");
}

void checkPetalOrientation() {
    using namespace mdojo::forest;
    using namespace mgfx;
    constexpr float time = 0.125f; // Exact binary step, with no warmup or respawn.
    constexpr float tolerance = 2e-4f;
    for (std::uint32_t seed : {17u, 42u}) {
        ForestPetalFlurryConfig base;
        base.seed = seed;
        base.numPetals = 1;
        base.warmupSteps = 0;
        const auto initial = initializePetalFlurry(base).front();
        const math::vec3 position(initial.position);
        const math::vec3 velocity(initial.velocity);
        const float drag = initial.velocity.w;
        const float bank = std::sin(time * 4.2f + initial.baseColor.w * 6.2831853f) * 0.65f;
        const math::vec3 flutterReference(std::cos(bank), 0.25f, std::sin(bank));
        const math::vec3 turbulence = curlNoise3D(position * 0.22f, time * 0.5f, seed) * 1.65f;
        struct Fixture {
            const char* name;
            math::vec3 desiredVelocity;
            bool velocityFallback;
            bool sideFallback;
        };
        const std::array fixtures{
            Fixture{"zero", math::vec3(0.0f), true, false},
            Fixture{"small", math::vec3(1e-5f, 0.0f, 0.0f), true, false},
            Fixture{"parallel", flutterReference, false, true},
            Fixture{"antiparallel", -flutterReference, false, true},
            Fixture{"near-parallel", flutterReference + math::vec3(0.0f, 0.0f, 1e-4f), false, true},
            Fixture{"near-antiparallel", -flutterReference + math::vec3(0.0f, 0.0f, 1e-4f), false, true},
            Fixture{"ordinary", math::vec3(0.7f, -1.2f, 0.2f), false, false},
            Fixture{"squared-length-overflow", math::vec3(1e22f, 2e22f, -1e22f), true, false},
        };
        for (const auto& fixture : fixtures) {
            const auto check = [&](bool condition, const char* message) {
                if (!condition) throw std::runtime_error(std::string(fixture.name) + ": " + message);
            };
            // Solve the existing integration equation for one finite wind input.
            // Assertions below independently verify the achieved fixture domain.
            auto cfg = base;
            cfg.windAmbient = velocity + (fixture.desiredVelocity - velocity) / (drag * time) -
                              math::vec3(0.0f, -1.5f, 0.0f) / drag - turbulence;
            ForestPetalFlurrySim snapshots(cfg), direct(cfg);
            std::array<vk::InstanceData, 1> output;
            snapshots.stepToTime(time);
            direct.stepToTimeAndWriteDirect(time, output);
            const auto& particle = snapshots.particles().front();
            const math::vec3 actualVelocity(particle.velocity);
            for (int component = 0; component < 3; ++component) {
                check(std::isfinite(actualVelocity[component]) &&
                            std::abs(actualVelocity[component] - fixture.desiredVelocity[component]) <=
                                2e-5f * std::max(1.0f, std::abs(fixture.desiredVelocity[component])),
                        "controlled wind must achieve the requested finite velocity");
            }
            const float speedSquared = glm::dot(actualVelocity, actualVelocity);
            const bool velocityFallback = !std::isfinite(speedSquared) || speedSquared <= 1e-6f;
            check(velocityFallback == fixture.velocityFallback,
                    "orientation fixture did not reach the intended velocity admission boundary");
            if (!std::isfinite(glm::dot(fixture.desiredVelocity, fixture.desiredVelocity))) {
                check(!std::isfinite(speedSquared), "overflow fixture must overflow squared length");
            }
            const math::vec3 expectedU = velocityFallback ? math::vec3(0.0f, -1.0f, 0.0f)
                : actualVelocity / std::sqrt(speedSquared);
            const math::vec3 side = glm::cross(expectedU, flutterReference);
            const float sideSquared = glm::dot(side, side);
            check((sideSquared <= 1e-6f) == fixture.sideFallback,
                    "orientation fixture did not reach the intended flutter alignment boundary");

            const auto& instance = snapshots.instances().front();
            const float scale = cfg.petalSize * (0.75f + 0.55f * particle.baseColor.w);
            const math::vec3 u = math::vec3(instance.model[0]) / scale;
            const math::vec3 normal = math::vec3(instance.model[1]) / scale;
            const math::vec3 v = math::vec3(instance.model[2]) / scale;
            for (const auto& axis : {u, normal, v}) {
                check(std::isfinite(axis.x) && std::isfinite(axis.y) && std::isfinite(axis.z) &&
                            std::abs(glm::dot(axis, axis) - 1.0f) < tolerance,
                        "petal orientation axes must remain finite and unit length");
            }
            check(std::abs(glm::dot(u, normal)) < tolerance &&
                        std::abs(glm::dot(u, v)) < tolerance &&
                        std::abs(glm::dot(normal, v)) < tolerance &&
                        glm::dot(glm::cross(u, normal), v) > 1.0f - tolerance,
                    "petal U/normal/V axes must be orthogonal and positive-handed");
            check(glm::length(u - expectedU) < tolerance,
                    "petal primary axis must preserve velocity direction or its safe fallback");
            if (fixture.sideFallback) {
                // Independently derive the helper's fallback as a world-axis
                // projection, rather than calling the production TBN helper.
                const math::vec3 worldAxis = std::abs(expectedU.x) > 0.9f
                    ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f);
                const math::vec3 projected = worldAxis - expectedU * glm::dot(worldAxis, expectedU);
                const math::vec3 expectedV = projected / std::sqrt(glm::dot(projected, projected));
                check(glm::length(v - expectedV) < tolerance,
                        "degenerate flutter must use the deterministic perpendicular fallback");
            } else {
                check(std::abs(glm::dot(v, flutterReference)) < tolerance && glm::dot(v, side) > 0.0f,
                        "ordinary flutter orientation must retain its reference-plane convention");
            }
            check(instance.model[3] == math::vec4(math::vec3(particle.position), 1.0f) &&
                        instance.model[0].w == 0.0f && instance.model[1].w == 0.0f && instance.model[2].w == 0.0f,
                    "orientation repair must preserve affine placement and scale");
            check(std::tie(instance.model, instance.baseColorTint, instance.pbrOverride, instance.velocity) ==
                        std::tie(output[0].model, output[0].baseColorTint, output[0].pbrOverride, output[0].velocity),
                    "snapshot and direct paths must share the repaired orientation");
            const auto firstModel = instance.model;
            snapshots.stepToTime(time);
            check(snapshots.instances().front().model == firstModel,
                    "repeated time must retain deterministic petal roll");
        }
    }
}

void checkColonyRig() {
    using namespace mdojo;
    using namespace mgfx;
    const auto colonyValues = [](const forest::ForestColonyLight& light) {
        return std::tie(light.position, light.color, light.radiance, light.rangeMeters);
    };
    const auto lightValues = [](const pbr::LightDescriptor& light) {
        return std::tie(light.kind, light.positionOrDirection, light.color, light.radiance,
            light.spotDirection, light.innerConeRadians, light.outerConeRadians,
            light.rangeMeters, light.falloffExponent, light.rightVector, light.upVector,
            light.width, light.height, light.isStatic, light.label, light.castsShadow);
    };
    const auto base = dojoForestVisualProfile();
    require(base.lights[0].kind == pbr::LightKind::Directional &&
                base.lights[0].label == "forest-canopy-sun" &&
                base.lights[1].kind == pbr::LightKind::Directional &&
                base.lights[1].label == "forest-sky-fill" &&
                base.accentLights.size() == 1 &&
                base.accentLights[0].kind == pbr::LightKind::Directional &&
                base.accentLights[0].label == "forest-moss-bounce",
            "forest profile alone must contain only the authored sun/sky/moss rig");
    const auto checkComposition = [&](const auto& projected) {
        auto profile = dojoForestVisualProfile();
        applyProceduralLightPolicy(profile, projected);
        require(lightValues(profile.lights[0]) == lightValues(base.lights[0]) &&
                    lightValues(profile.lights[1]) == lightValues(base.lights[1]) &&
                    !profile.accentLights.empty() &&
                    lightValues(profile.accentLights[0]) == lightValues(base.accentLights[0]),
                "colony composition must preserve authored directional slots and moss priority");
        const std::size_t retained = std::min<std::size_t>(projected.size(), 13);
        require(profile.accentLights.size() == 1 + retained,
                "forest composition must retain moss plus at most thirteen colony accents");
        for (std::size_t i = 0; i < retained; ++i) {
            require(lightValues(profile.accentLights[i + 1]) == lightValues(projected[i]),
                    "forest composition must preserve the actual colony prefix and all descriptor fields");
        }
    };

    std::vector<forest::ForestColonyLight> firstSeedColonies;
    for (std::uint32_t seed : {17u, 42u}) {
        for (std::uint32_t colonies : {0u, 2u}) {
            DojoForestRoomConfig cfg;
            cfg.seed = seed;
            cfg.worldField.seed = 987u;
            cfg.scatter.seed = 876u;
            cfg.botany.terrainGridX = cfg.botany.terrainGridZ = 8;
            cfg.botany.terrainSectorsX = cfg.botany.terrainSectorsZ = 1;
            cfg.botany.enableProceduralTextures = false;
            cfg.botany.includeBackdropDome = cfg.botany.includeSunbeamShafts = false;
            cfg.scatter.maxTrees = cfg.scatter.maxBoulders = cfg.scatter.maxFerns = 2;
            cfg.scatter.maxGrassClusters = 2;
            cfg.scatter.flowerColonies = colonies;
            cfg.scatter.flowersPerColony = 2;
            cfg.petalFlurry.numPetals = 0;
            const auto built = buildDojoForestRoomPrimary(cfg);
            const auto before = built.ecology.colonyLights;
            const auto projected = dojoForestColonyLights(built.ecology.colonyLights);
            require(built.recipe == forestRecipeIdentity(cfg) && built.recipe.generatorRevision == 7 &&
                        !built.roomScene.objects.empty() && built.roomScene.textures.empty(),
                    "colony rig fixture must retain the actual small texture-free primary recipe");
            require(projected.size() == before.size() && projected.size() <= colonies,
                    "colony projection must use actual demand instead of a separate default scatter");
            if (colonies == 0) {
                require(projected.empty() && built.ecology.flowers.empty() && built.stats.flowerCount == 0,
                        "zero flower demand must add no generated colony lights");
            } else {
                require(!projected.empty() && !built.ecology.flowers.empty() &&
                            built.stats.flowerCount == built.ecology.flowers.size(),
                        "positive colony fixture must exercise actual rooted flower emitters");
                if (firstSeedColonies.empty()) {
                    firstSeedColonies = before;
                } else {
                    const bool same = before.size() == firstSeedColonies.size() &&
                        std::equal(before.begin(), before.end(), firstSeedColonies.begin(),
                            [&](const auto& a, const auto& b) { return colonyValues(a) == colonyValues(b); });
                    require(!same, "nondefault seeds must exercise distinguishable colony facts");
                }
            }
            for (std::size_t i = 0; i < projected.size(); ++i) {
                const auto& point = projected[i];
                const auto& actual = before[i];
                require(point.kind == pbr::LightKind::Point &&
                            point.positionOrDirection == actual.position && point.color == actual.color &&
                            point.radiance == actual.radiance && point.rangeMeters == actual.rangeMeters &&
                            point.falloffExponent == 2.0f && point.label == "forest-flower-colony" &&
                            !point.castsShadow,
                        "colony descriptor must follow actual generated ecology");
            }
            checkComposition(projected);
            requireSameValues(built.ecology.colonyLights, before, colonyValues,
                              "colony lighting must not mutate originating ecology facts");
        }
    }

    // Exercise the forest-specific moss slot plus projected prefix without
    // synthesizing an unnecessarily large room to reach the shared cap.
    std::vector<forest::ForestColonyLight> many(20);
    for (std::size_t i = 0; i < many.size(); ++i) {
        many[i].position = math::vec3(float(i), 2.0f, -3.0f);
        many[i].color = math::vec3(0.2f + 0.01f * float(i), 0.4f, 0.6f);
        many[i].radiance = 2.0f + float(i);
        many[i].rangeMeters = 4.0f + float(i);
    }
    const auto projected = dojoForestColonyLights(many);
    require(projected.size() == many.size(), "projection must not take over the downstream rig budget");
    checkComposition(projected);
}

void checkPetalOutput() {
    using namespace mdojo::forest;
    using namespace mgfx;
    const auto particleValues = [](const ForestPetalParticle& p) {
        return std::tie(p.position, p.velocity, p.baseColor);
    };
    const auto instanceValues = [](const vk::InstanceData& v) {
        return std::tie(v.model, v.baseColorTint, v.pbrOverride, v.velocity);
    };
    const auto compactValues = [](const vk::CompactInstanceData& v) {
        return std::tie(v.posRadius, v.baseColorTint, v.pbrOverride, v.velocity);
    };
    const auto sameValues = [](const auto& a, const auto& b, auto values) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
            [&](const auto& x, const auto& y) { return values(x) == values(y); });
    };
    const auto finiteVector = [](const auto& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) &&
               std::isfinite(v.z) && std::isfinite(v.w);
    };
    vk::InstanceData sentinel{};
    sentinel.model = math::mat4(-101.0f);
    sentinel.baseColorTint = math::vec4(-102.0f);
    sentinel.pbrOverride = math::vec4(-103.0f);
    sentinel.velocity = math::vec4(-104.0f);

    for (std::uint32_t seed : {17u, 42u}) {
        for (std::uint32_t count : {0u, 1u, 4u}) {
            ForestPetalFlurryConfig cfg;
            cfg.seed = seed;
            cfg.numPetals = count;
            cfg.warmupSteps = 1;
            ForestPetalFlurrySim snapshots(cfg), direct(cfg);
            const std::vector initialDirectFull(direct.instances().begin(), direct.instances().end());
            const std::vector initialDirectCompact(
                direct.compactInstances().begin(), direct.compactInstances().end());
            const auto* fullStorage = snapshots.instances().data();
            const auto* compactStorage = snapshots.compactInstances().data();
            const auto* directFullStorage = direct.instances().data();
            const auto* directCompactStorage = direct.compactInstances().data();
            std::vector<vk::InstanceData> output(count + 2u, sentinel);
            const auto destination = std::span(output).subspan(1, count);
            const std::array times{
                0.1f, std::numeric_limits<float>::quiet_NaN(),
                std::numeric_limits<float>::infinity(),
                -std::numeric_limits<float>::infinity(), 0.1f,
                std::nextafter(0.1f, 1.0f), 0.2f};
            for (std::size_t step = 0; step < times.size(); ++step) {
                const std::vector beforeParticles(snapshots.particles().begin(), snapshots.particles().end());
                const std::vector beforeFull(snapshots.instances().begin(), snapshots.instances().end());
                const std::vector beforeCompact(
                    snapshots.compactInstances().begin(), snapshots.compactInstances().end());
                snapshots.stepToTime(times[step]);
                direct.stepToTimeAndWriteDirect(times[step], destination);
                require(sameValues(snapshots.particles(), direct.particles(), particleValues),
                        "snapshot and direct paths must advance identical particle state");
                require(sameValues(snapshots.instances(), destination, instanceValues),
                        "direct output must match accepted-time snapshot output");
                if (step > 0 && step < times.size() - 1) {
                    require(sameValues(snapshots.particles(), beforeParticles, particleValues) &&
                                sameValues(snapshots.instances(), beforeFull, instanceValues) &&
                                sameValues(snapshots.compactInstances(), beforeCompact, compactValues),
                            "rejected/repeated/sub-threshold time must retain particles and flutter phase");
                } else if (count > 0) {
                    require(!sameValues(snapshots.instances(), beforeFull, instanceValues),
                            "ordinary admitted time must still animate petal output");
                }
                require(sameValues(direct.instances(), initialDirectFull, instanceValues) &&
                            sameValues(direct.compactInstances(), initialDirectCompact, compactValues),
                        "direct writing must not refresh retained snapshots");
                require(snapshots.instances().size() == count && snapshots.compactInstances().size() == count &&
                            direct.instances().size() == count && direct.compactInstances().size() == count &&
                            snapshots.instances().data() == fullStorage &&
                            snapshots.compactInstances().data() == compactStorage &&
                            direct.instances().data() == directFullStorage &&
                            direct.compactInstances().data() == directCompactStorage,
                        "frame work must retain fixed snapshot storage");
                require(instanceValues(output.front()) == instanceValues(sentinel) &&
                            instanceValues(output.back()) == instanceValues(sentinel),
                        "direct output must preserve surrounding canaries");
                for (const auto& instance : destination) {
                    require(finiteVector(instance.model[0]) && finiteVector(instance.model[1]) &&
                                finiteVector(instance.model[2]) && finiteVector(instance.model[3]) &&
                                finiteVector(instance.baseColorTint) && finiteVector(instance.pbrOverride) &&
                                finiteVector(instance.velocity), "admitted petal instance values must be finite");
                }
            }

            // Empty/short destinations still advance the same simulation; only
            // bounded output changes. Include a suffix inside an oversized span.
            const std::array<std::size_t, 4> sizes{0u, count > 0 ? count - 1u : 0u, count, count + 2u};
            for (std::size_t size : sizes) {
                ForestPetalFlurrySim reference(cfg), bounded(cfg);
                std::vector<vk::InstanceData> guarded(size + 2u, sentinel);
                reference.stepToTime(0.125f);
                bounded.stepToTimeAndWriteDirect(0.125f, std::span(guarded).subspan(1, size));
                require(sameValues(reference.particles(), bounded.particles(), particleValues),
                        "destination size must not change particle advancement");
                const std::size_t written = std::min<std::size_t>(count, size);
                for (std::size_t i = 0; i < guarded.size(); ++i) {
                    const auto& expected = i > 0 && i <= written ? reference.instances()[i - 1] : sentinel;
                    require(instanceValues(guarded[i]) == instanceValues(expected),
                            "direct writer must fill its admitted prefix and preserve all remaining fields");
                }
            }
        }
    }
}

void checkStagedDetail() {
    using namespace mdojo;
    const auto scatterValues = [](const forest::ForestScatterInstance& v) {
        return std::tie(v.kind, v.position, v.groundNormal, v.scale, v.rotationY, v.tiltRadians,
                        v.spectralPhase, v.moisture, v.clearing, v.seed, v.variantId, v.colonyId);
    };
    const auto statsValues = [](const forest::ForestBotanyStats& s) {
        return std::tie(s.treeCount, s.boulderCount, s.fernCount, s.grassCount, s.flowerCount,
                        s.sunbeamCount, s.instancedObjects, s.totalVertices, s.totalTriangles);
    };
    for (std::uint32_t seed : {17u, 42u}) {
        DojoForestRoomConfig cfg;
        cfg.seed = seed;
        cfg.worldField.seed = 987u;
        cfg.scatter.seed = 876u;
        cfg.petalFlurry.seed = 765u; // Deliberately differs from the room-owned detail seed.
        cfg.botany.terrainGridX = cfg.botany.terrainGridZ = 8;
        cfg.botany.terrainSectorsX = cfg.botany.terrainSectorsZ = 1;
        cfg.botany.enableProceduralTextures = false;
        cfg.botany.includeBackdropDome = cfg.botany.includeSunbeamShafts = false;
        cfg.scatter.maxTrees = cfg.scatter.maxBoulders = cfg.scatter.maxFerns = 2;
        cfg.scatter.maxGrassClusters = 2;
        cfg.scatter.flowerColonies = cfg.scatter.flowersPerColony = 1;
        cfg.petalFlurry.warmupSteps = 1;
        for (std::uint32_t count : {0u, 1u}) {
            cfg.petalFlurry.numPetals = count;
            auto primary = buildDojoForestRoomPrimary(cfg);
            const auto complete = buildDojoForestRoom(cfg);
            require(primary.recipe == forestRecipeIdentity(cfg) && primary.recipe == complete.recipe &&
                        primary.recipe.petals == count, "staged forest lost requested recipe identity");
            require(!primary.roomScene.objects.empty() && !primary.roomScene.meshes.empty(),
                    "primary parity fixture must contain drawable room content");
            require(primary.petalFlurryScene.objects.empty() && primary.petalFlurryScene.meshes.empty() &&
                        primary.petalFlurryScene.materials.empty() && primary.petalFlurryScene.textures.empty(),
                    "primary-only builder must not generate the detail layer");
            requireSameForestScene(primary.roomScene, complete.roomScene);
            requireSameForestScene(buildDojoForestRoomScene(cfg), primary.roomScene);
            require(statsValues(primary.stats) == statsValues(complete.stats),
                    "staged forest construction changed botany statistics");
            for (auto member : {&forest::ForestEcologyScatterResult::trees,
                                &forest::ForestEcologyScatterResult::boulders,
                                &forest::ForestEcologyScatterResult::ferns,
                                &forest::ForestEcologyScatterResult::grass,
                                &forest::ForestEcologyScatterResult::flowers}) {
                requireSameValues(primary.ecology.*member, complete.ecology.*member, scatterValues,
                                  "staged forest construction changed ecology instance values");
            }
            require(!primary.ecology.trees.empty() && !primary.ecology.flowers.empty(),
                    "ecology parity fixture must exercise instances and emitters");
            requireSameValues(primary.ecology.colonyLights, complete.ecology.colonyLights,
                [](const auto& light) { return std::tie(light.position, light.color, light.radiance, light.rangeMeters); },
                "staged forest changed colony light descriptors");
            requireSameValues(primary.ecology.bounceField.emitters(), complete.ecology.bounceField.emitters(),
                [](const auto& light) { return std::tie(light.position, light.color, light.intensity, light.radius); },
                "staged forest changed bounce emitters");

            auto detailCfg = cfg.petalFlurry;
            detailCfg.seed = cfg.seed; // Same explicit override as runtime staged loading.
            const auto detail = buildDojoForestPetalFlurryScene(detailCfg);
            requireSameForestScene(complete.petalFlurryScene, detail);
            require(detail.sourceFormat == "PROCEDURAL", "empty detail must retain procedural provenance");
            if (count == 0) {
                require(detail.objects.empty() && detail.meshes.empty() &&
                            detail.materials.empty() && detail.textures.empty(),
                        "zero petals must omit all detail objects, meshes, materials and textures");
            } else {
                require(detail.objects.size() == 1 && detail.meshes.size() == 1 &&
                            detail.materials.size() == 1 && detail.objects.front().instanceTransforms.size() == 1 &&
                            !detail.meshes.front().vertices.empty() && !detail.meshes.front().indices.empty(),
                        "one requested petal must retain its drawable prototype and instance");
                const auto wrongSeed = buildDojoForestPetalFlurryScene(cfg.petalFlurry);
                require(detail.objects.front().instanceTransforms != wrongSeed.objects.front().instanceTransforms,
                        "seed fixture must distinguish the room override from the nested seed");
            }
            unsigned builds = 0, adoptions = 0;
            auto publication = prepareOptionalScenePublication(std::move(primary.roomScene), [&] {
                ++builds;
                return buildDojoForestPetalFlurryScene(detailCfg);
            }, "test forest", "test petals", [&](mgfx::scene::Scene scene) {
                ++adoptions;
                requireSameForestScene(scene, adoptions == 1 ? complete.roomScene : detail);
                return std::make_unique<unsigned>(adoptions);
            });
            require(builds == 1 && adoptions == 1 + count && publication.primary &&
                        **publication.primary == 1 && publication.detail.has_value() == (count != 0),
                    "real zero/one-petal detail must drive the existing optional adoption policy");
            if (publication.detail) require(**publication.detail == 2, "detail owner identity changed");
        }
    }
}

void checkNormalBakeScale() {
    using namespace mdojo::forest;
    // An affine height field has an exact, resolution-independent derivative.
    // Its constant normal also lets us check every generated mip independently.
    const auto height = [](float u, float v) { return 2.0f * u - v; };
    const auto expected = glm::normalize(mgfx::math::vec3(-0.5f, 0.25f, 1.0f));
    for (const auto edge : {16u, 32u, 64u, 128u, 256u}) {
        const auto texture = detail::makeProceduralNormalTexture(
            "test://ramp", edge, 0.25f, 1u, 1u, height);
        const auto& payload = *texture.preparedPayload;
        require(mgfx::scene::validateTexturePayload(payload).ok &&
                    payload.mips().back().width == 1u && !texture.sRGB &&
                    texture.role == mgfx::scene::TextureSource::Role::Normal,
                "normal bake must retain a valid complete linear normal mip chain");
        const auto bytes = payload.bytes();
        for (std::size_t i = 0; i < bytes.size(); i += 4) {
            const mgfx::math::vec3 normal(
                bytes[i] / 127.5f - 1.0f, bytes[i+1] / 127.5f - 1.0f,
                bytes[i+2] / 127.5f - 1.0f);
            require(glm::length(normal - expected) < 0.02f,
                    "authored normal slope must not change with texture resolution or mip");
        }
        const auto flat = detail::makeProceduralNormalTexture(
            "test://flat", edge, 0.25f, 1u, 2u,
            [](float, float) { return 0.75f; });
        const auto flatBytes = flat.preparedPayload->bytes();
        require(flatBytes[0] == 128 && flatBytes[1] == 128 && flatBytes[2] == 255,
                "constant height must produce a neutral normal");
    }

    // Preserve the established 128px calibration, including byte quantization.
    const auto wave = [](float u, float v) { return std::sin(u * 6.0f) + std::cos(v * 9.0f); };
    const auto calibrated = detail::makeProceduralNormalTexture(
        "test://calibrated", 128u, 2.4f / 64.0f, 1u, 3u, wave);
    const auto bytes = calibrated.preparedPayload->bytes();
    for (unsigned y = 0; y < 128; ++y) for (unsigned x = 0; x < 128; ++x) {
        const float u = (x + 0.5f) / 128.0f, v = (y + 0.5f) / 128.0f;
        constexpr float eps = 1.0f / 128.0f;
        const auto normal = glm::normalize(mgfx::math::vec3(
            -(wave(u+eps,v)-wave(u-eps,v))*2.4f,
            -(wave(u,v+eps)-wave(u,v-eps))*2.4f, 1.0f));
        const auto i = (y * 128 + x) * 4;
        for (unsigned c = 0; c < 3; ++c)
            require(bytes[i+c] == detail::quantizeUnorm8(normal[c]*0.5f+0.5f),
                    "128px calibration must preserve the previous baked normal bytes");
    }
}

void checkNoiseAndSpectralField() {
    using namespace mdojo::forest;

    const float n0 = fbm2D(1.25f, -3.40f, 5, 2.0f, 0.5f, 1337u);
    const float n1 = fbm2D(1.25f, -3.40f, 5, 2.0f, 0.5f, 1337u);
    require(std::isfinite(n0) && n0 == n1, "fbm2D must be finite and deterministic");

    const float e0 = erodedFbm2D(2.1f, -4.2f, 5, 2.02f, 0.5f, 0.85f, 1337u);
    require(std::isfinite(e0), "erodedFbm2D must be finite");

    const WorleySample w2 = worley2D(1.7f, -2.3f, 1337u);
    require(std::isfinite(w2.f1) && std::isfinite(w2.f2) && w2.f2 >= w2.f1,
            "worley2D must satisfy 0 <= f1 <= f2");

    const WorleySample w3 = worley3D(mgfx::math::vec3(0.8f, 1.1f, -1.9f), 1337u);
    require(std::isfinite(w3.f1) && std::isfinite(w3.f2) && w3.f2 >= w3.f1,
            "worley3D must satisfy 0 <= f1 <= f2");

    const mgfx::math::vec3 curl =
        curlNoise3D(mgfx::math::vec3(1.2f, 2.4f, -3.1f), 1.5f, 1337u);
    require(std::isfinite(curl.x) && std::isfinite(curl.y) && std::isfinite(curl.z),
            "curlNoise3D must produce finite 3D vector turbulence");

    const mgfx::math::vec3 cA = evalFlowerSpectralColor(0.15f, 0.5f);
    const mgfx::math::vec3 cB = evalFlowerSpectralColor(0.62f, 0.5f);
    require(glm::length(cA - cB) > 0.15f,
            "evalFlowerSpectralColor must vary across spectral phase");
}

void checkWorldFieldAndPathGeometry() {
    using namespace mdojo::forest;

    ForestWorldField field;
    const ForestWorldCell originCell = field.sampleCell(0.0f, 0.0f);
    require(std::fabs(originCell.position.y - mdojo::kDojoDeckY) < 0.05f,
            "player standing origin must stay anchored near kDojoDeckY");
    require(std::fabs(glm::length(originCell.normal) - 1.0f) < 1e-3f &&
                originCell.normal.y > 0.85f,
            "terrain normal at origin must be unit-length and upward-facing");

    const float centerClearing = field.clearingFactor(0.0f, -4.8f);
    const float outerClearing  = field.clearingFactor(14.5f, -18.0f);
    require(centerClearing > 0.85f, "clearing center must be open (L > 0.85)");
    require(outerClearing < 0.15f, "distant perimeter must be dense forest (L < 0.15)");

    for (float z : {-1.5f, -4.5f, -8.5f, -12.0f}) {
        const float cx = field.pathCenterX(z);
        // Distance deliberately includes edge-domain warp; the center must
        // remain inside the worn trail, not necessarily at exact zero.
        require(field.pathDistance(cx, z) < field.config().pathInnerWidth,
                "warped distance at the center must remain inside the worn trail");
        require(field.pathMask(cx, z) < 0.02f,
                "pathMask at trail centerline must be zero (bare worn earth)");
        require(field.pathMask(cx + 3.0f, z) > 0.95f,
                "pathMask 3m off trail must be full meadow/forest");
    }
}

void checkEcologyScatterAndPetalFlurry() {
    using namespace mdojo::forest;

    ForestWorldField field;
    const ForestEcologyScatterResult scatter = generateForestEcologyScatter(field);
    require(!scatter.trees.empty(), "forest ecology scatter must place perimeter trees");
    require(!scatter.boulders.empty(), "forest ecology scatter must place mossy boulders");
    require(!scatter.ferns.empty(), "forest ecology scatter must place understory ferns");
    require(!scatter.grass.empty(), "forest ecology scatter must place meadow grass tufts");
    require(scatter.flowers.size() >= 16u,
            "forest ecology scatter must place rooted glowing bell-flower colonies");
    require(!scatter.colonyLights.empty(),
            "forest ecology scatter must emit punctual colony lights");

    for (const auto& tree : scatter.trees) {
        const ForestWorldCell cell = field.sampleCell(tree.position.x, tree.position.z);
        require(cell.pathDistance >= 2.2f, "trees must not block the winding dirt footpath");
        require(cell.clearing <= 0.65f, "trees must remain in the perimeter ring outside the glade");
    }

    for (const auto& boulder : scatter.boulders) {
        const ForestWorldCell cell = field.sampleCell(boulder.position.x, boulder.position.z);
        require(cell.pathDistance >= 1.1f, "boulders must not block the winding dirt footpath");
    }

    for (const auto& flower : scatter.flowers) {
        const ForestWorldCell cell = field.sampleCell(flower.position.x, flower.position.z);
        require(cell.pathDistance >= 0.60f,
                "rooted glowing flowers must sit in the grassy verge off the bare trail center");
        const mgfx::math::vec3 bounce =
            scatter.bounceField.evalGroundBounce(cell.position, cell.normal);
        require(glm::length(bounce) > 0.01f,
                "rooted glowing flowers must cast non-zero local bounce irradiance onto nearby ground");
    }

    ForestPetalFlurryConfig flurryCfg{};
    auto petals = initializePetalFlurry(flurryCfg);
    require(petals.size() == flurryCfg.numPetals, "petal flurry count must match config");
    updatePetalsEulerCromer(petals, 0.05f, 1.25f, flurryCfg);
    for (const auto& p : petals) {
        require(std::isfinite(p.position.x) && std::isfinite(p.position.y) &&
                    std::isfinite(p.position.z) && std::isfinite(p.position.w),
                "petal position and age must remain finite after Euler-Cromer step");
        require(p.position.w >= 0.0f && p.position.w <= 1.0f,
                "petal age must remain within [0, 1]");
        require(p.baseColor.x > 0.0f || p.baseColor.y > 0.0f || p.baseColor.z > 0.0f,
                "petal chromodynamic color must be non-zero");
    }
}

void checkSceneAdoptionPreparationAndCliSelection() {
    using namespace mdojo;

    DojoForestRoomBuildResult built = buildDojoForestRoom();
    require(built.recipe == forestRecipeIdentity(DojoForestRoomConfig{}),
            "built forest must carry its construction recipe");
    std::size_t terrainVertices = 0;
    for (const auto& mesh : built.roomScene.meshes) {
        if (!mesh.name.starts_with("forest-lichtung-terrain-s")) continue;
        for (const auto& vertex : mesh.vertices) {
            ++terrainVertices;
            for (int channel = 0; channel < 3; ++channel) {
                require(std::isfinite(vertex.color[channel]) && vertex.color[channel] >= 0.0f &&
                            vertex.color[channel] <= 0.50f,
                        "original terrain must retain bounded authored reflectance, not flower irradiance");
            }
        }
    }
    require(terrainVertices > 0, "reflectance check must cover generated terrain");
    require(built.roomScene.meshes.size() >= 10u,
            "Forest play must retain chunked terrain sectors and all botanical layers");
    require(built.roomScene.textures.size() == 8u,
            "Forest Lichtung room must synthesize all 8 procedural normal + MRAO TexturePayloads");
    require(built.stats.instancedObjects > 100u,
            "Forest Lichtung room must populate GPU instanceTransforms for trees, ferns, and grass");
    require(built.stats.sunbeamCount >= 4u,
            "Forest Lichtung room must include translucent crepuscular sunbeam shafts");

    for (const auto& mesh : built.roomScene.meshes) {
        if (mesh.name.find("forest-tree-canopy-proto") != std::string::npos) {
            const auto top = std::max_element(mesh.vertices.begin(), mesh.vertices.end(),
                [](const auto& a, const auto& b) { return a.position.y < b.position.y; });
            require(top != mesh.vertices.end() && top->normal.y > 0.0f,
                    "canopy crown normals must face out/up rather than into the leaves");
        }
        for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
            const auto& a = mesh.vertices[mesh.indices[i]];
            const auto& b = mesh.vertices[mesh.indices[i + 1]];
            const auto& c = mesh.vertices[mesh.indices[i + 2]];
            require(glm::dot(glm::cross(b.position - a.position, c.position - a.position),
                             a.normal + b.normal + c.normal) >= 0.0f,
                    "forest triangle winding must agree with its shading normals");
        }
    }

    // Verify that any backdrop mist or sunbeams use AlphaMode::Blend so they never
    // occlude directional sunlight in ShadowPass.
    for (const auto& mat : built.roomScene.materials) {
        if (mat.name == "forest-atmosphere-backdrop" ||
            mat.name == "forest-crepuscular-sunbeams") {
            require(mat.alphaMode == mgfx::scene::AlphaMode::Blend,
                    "backdrop mist and crepuscular sunbeams must use AlphaMode::Blend so ShadowPass is never occluded");
        }
    }

    const auto terrain = std::find_if(built.roomScene.materials.begin(), built.roomScene.materials.end(),
        [](const auto& mat) { return mat.name == "forest-terrain-soil-moss"; });
    require(terrain != built.roomScene.materials.end() && terrain->specularWeight < 0.25f,
            "soil must retain bounded dielectric glare rather than wash out its authored colors");
    require(built.stats.totalTriangles > 10000u,
            "Forest Lichtung room must have rich geometry across terrain, trees, boulders, and flora");

    // Both the static botanical room and the chromodynamic petal flurry must pass
    // the strict mGFX CPU scene validation & preparation boundary.
    const auto preparedRoom   = prepareSceneForAdoption(std::move(built.roomScene));
    const auto preparedFlurry = prepareSceneForAdoption(std::move(built.petalFlurryScene));
    require(preparedRoom && !preparedRoom->meshes.empty(),
            "prepared Forest Lichtung room scene must be valid for GPU adoption");
    require(preparedFlurry && !preparedFlurry->meshes.empty(),
            "prepared Forest Lichtung petal flurry scene must be valid for GPU adoption");

    // Verify quality-tier scaling via DojoSceneProfile
    const auto mobileLowProfile =
        resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low).scene;
    const auto desktopHighProfile =
        resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High).scene;

    const DojoForestRoomConfig lowCfg  = dojoForestRoomConfigForProfile(mobileLowProfile);
    const DojoForestRoomConfig highCfg = dojoForestRoomConfigForProfile(desktopHighProfile);
    require(highCfg.scatter.maxTrees > lowCfg.scatter.maxTrees &&
                highCfg.petalFlurry.numPetals > lowCfg.petalFlurry.numPetals,
            "dojoForestRoomConfigForProfile must scale ecological and petal budgets with DojoSceneProfile");

    const char* argv[] = {"mdojoxr", "--forest-room"};
    const AppOptions opts = parseOptions(2, const_cast<char**>(argv));
    require(opts.forestRoom && !opts.proceduralRoom,
            "--forest-room CLI flag must enable forestRoom mode");

    const SceneAssetSelection sel = selectSceneAssets(opts);
    require(sel.usesForestRoom && sel.usesProceduralRoom &&
                isProceduralForestRoomAssetPath(sel.roomAssetPath),
            "selectSceneAssets must map --forest-room to procedural://forest-lichtung");

    const DojoVisualProfile profile = dojoForestVisualProfile();
    require(!profile.accentLights.empty(),
            "dojoForestVisualProfile must include flower colony and moss bounce accent lights");
}

void checkOutwardBoulderNormals() {
    using namespace mdojo::forest;
    ForestWorldField field;
    auto scatter = generateForestEcologyScatter(field);
    require(!scatter.boulders.empty(), "normal fixture needs one boulder");
    scatter.boulders.resize(1);
    scatter.trees.clear();
    scatter.ferns.clear();
    scatter.grass.clear();
    scatter.flowers.clear();
    ForestBotanyBuildConfig config;
    config.terrainGridX = config.terrainGridZ = 8;
    auto built = buildForestBotanyScene(field, scatter, config);
    const auto rock = std::find_if(built.scene.meshes.begin(), built.scene.meshes.end(),
        [](const auto& mesh) { return mesh.name.find("forest-boulder-proto-") != std::string::npos; });
    require(rock != built.scene.meshes.end(), "normal fixture must emit local-space rock prototype geometry");
    for (const auto& vertex : rock->vertices) {
        require(glm::dot(vertex.normal, vertex.position) > 0.0f,
                "local-space boulder normals must face out from the rock origin, including its poles");
    }
}

void checkFivePillarPerformanceOptimizations() {
    using namespace mdojo;
    using namespace mgfx;

    // Pillar 5: Cached procedural TexturePayloads & 64-hex verifiedContentSha256
    DojoForestRoomBuildResult builtA = buildDojoForestRoom();
    DojoForestRoomBuildResult builtB = buildDojoForestRoom();
    require(builtA.roomScene.textures.size() == 8u && builtB.roomScene.textures.size() == 8u,
            "both forest builds must contain 8 procedural textures");
    for (std::size_t i = 0; i < 8u; ++i) {
        const auto& texA = builtA.roomScene.textures[i];
        const auto& texB = builtB.roomScene.textures[i];
        require(texA.preparedPayload != nullptr &&
                    texA.preparedPayload == texB.preparedPayload,
                "cached procedural TexturePayloads must share immutable singleton pointers across builds");
        require(texA.verifiedContentSha256.size() == 64u &&
                    texA.verifiedContentSha256 == texB.verifiedContentSha256,
                "procedural textures must populate deterministic 64-hex verifiedContentSha256 cache keys");
    }

    // Pillar 1: CorePbr scalar specular demotion for terrain, boulders, and bark
    auto checkMatClass = [&](const scene::Scene& s, const char* name, MaterialExecutionClass expected) {
        const auto it = std::find_if(s.materials.begin(), s.materials.end(),
            [&](const auto& m) { return m.name == name; });
        require(it != s.materials.end(), "expected material must exist in forest scene");
        pbr::Material p{};
        p.specularWeight       = it->specularWeight;
        p.specularColorFactor  = it->specularColorFactor;
        p.clearcoatFactor      = it->clearcoat;
        p.sheenColorFactor     = it->sheenColorFactor;
        p.sheenRoughnessFactor = it->sheenRoughnessFactor;
        p.transmissionFactor   = it->transmission;
        p.thicknessFactor      = it->thickness;
        p.iridescenceFactor    = it->iridescenceFactor;
        p.iridescenceIor       = it->iridescenceIor;
        p.anisotropyStrength   = it->anisotropyStrength;
        p.anisotropyRotation   = it->anisotropyRotation;
        p.unlit                = it->unlit;
        p.doubleSided          = it->doubleSided;
        require(MaterialLibrary::classifyMaterialExecution(p) == expected,
                "material execution class did not match Pillar 1 CorePbr/ExtendedPbr assignment");
    };

    checkMatClass(builtA.roomScene, "forest-terrain-soil-moss", MaterialExecutionClass::CorePbr);
    checkMatClass(builtA.roomScene, "forest-granite-moss-boulder", MaterialExecutionClass::CorePbr);
    checkMatClass(builtA.roomScene, "forest-bark-trunk", MaterialExecutionClass::CorePbr);
    checkMatClass(builtA.roomScene, "forest-canopy-foliage", MaterialExecutionClass::ExtendedPbr);

    // On Mobile Low (allowExtendedPbrLobes = false), foliage & flowers also demote to CorePbr
    DojoSceneProfile mobileLowProfile{};
    mobileLowProfile.styleTarget = style::SurfaceTarget::Mobile;
    mobileLowProfile.maxDecorationTriangles = 5'000u;
    const DojoForestRoomConfig mobileLowCfg = dojoForestRoomConfigForProfile(mobileLowProfile);
    require(!mobileLowCfg.botany.allowExtendedPbrLobes,
            "Mobile Low profile must disable ExtendedPbr lobes for 100% CorePbr opaque pass");
    const DojoForestRoomBuildResult mobileLowBuilt = buildDojoForestRoom(mobileLowCfg);
    require(mobileLowBuilt.recipe == forestRecipeIdentity(mobileLowCfg) &&
                mobileLowBuilt.recipe.petals == mobileLowCfg.petalFlurry.numPetals &&
                !mobileLowBuilt.recipe.extendedPbr && !mobileLowBuilt.recipe.sunbeams,
            "Mobile Low recipe must describe its own construction, not defaults");
    auto customCfg = mobileLowCfg;
    customCfg.seed = 42u;
    customCfg.botany.textureEdge = 17u;
    customCfg.botany.includeBackdropDome = true;
    customCfg.petalFlurry.numPetals = 11u;
    const auto customRecipe = forestRecipeIdentity(customCfg);
    require(customRecipe != mobileLowBuilt.recipe && customRecipe.seed == 42u &&
                customRecipe.textureEdge == 17u && customRecipe.backdrop &&
                customRecipe.petals == 11u,
            "recipe must snapshot actual settings instead of re-resolving a profile");
    checkMatClass(mobileLowBuilt.roomScene, "forest-canopy-foliage", MaterialExecutionClass::CorePbr);
    checkMatClass(mobileLowBuilt.roomScene, "forest-fern-grass-foliage", MaterialExecutionClass::CorePbr);
    checkMatClass(mobileLowBuilt.roomScene, "forest-flower-corolla-emissive", MaterialExecutionClass::CorePbr);
    const mgfx::scene::Scene* canopyScenes[] = {&builtA.roomScene, &mobileLowBuilt.roomScene};
    for (const auto* scene : canopyScenes) {
        const auto canopy = std::find_if(scene->materials.begin(), scene->materials.end(),
            [](const auto& material) { return material.name == "forest-canopy-foliage"; });
        require(canopy != scene->materials.end() && canopy->normal == mgfx::scene::kNoTexture,
                "forest crowns use geometric normals without leaf-scale vein sampling");
        require(canopy->metallicRoughness != mgfx::scene::kNoTexture &&
                    canopy->occlusion != mgfx::scene::kNoTexture && canopy->doubleSided,
                "canopy simplification retains mapped surface response and two-sided coverage");
        for (const auto& material : scene->materials) {
            if (material.name == "forest-bark-trunk" ||
                material.name == "forest-fern-grass-foliage" ||
                material.name == "forest-granite-moss-boulder") {
                require(material.normal != mgfx::scene::kNoTexture,
                        "near-surface detail maps remain bound");
            }
        }
    }

    // Pillar 2: Universal GPU instancing with per-instance tints, PBR overrides, windSway, and castShadows
    bool foundInstancedBoulders = false;
    bool foundInstancedCorollas = false;
    bool foundNoShadowGrass     = false;
    for (const auto& obj : builtA.roomScene.objects) {
        if (obj.name.find("forest-lichtung/boulders-v") != std::string::npos) {
            foundInstancedBoulders = true;
            require(!obj.instanceTransforms.empty() &&
                        obj.instanceTints.size() == obj.instanceTransforms.size(),
                    "GPU-instanced boulders must carry per-instance moisture tints");
            require(obj.instancePbrOverrides.size() == obj.instanceTransforms.size(),
                    "boulder emission policy must cover every instance");
            for (const auto& tint : obj.instanceTints) {
                require(std::isfinite(tint.x) && tint.x >= 0.88f && tint.x <= 1.08f &&
                            tint.x == tint.y && tint.y == tint.z && tint.w == 1.0f,
                        "original boulder tint must contain only neutral moisture variation");
            }
            for (const auto& pbr : obj.instancePbrOverrides) {
                require(pbr.w == 0.0f,
                        "original rocks must not emit baked flower irradiance");
            }
            require(obj.castShadows && !obj.windSway,
                    "boulders must cast shadows and remain rigid");
        }
        if (obj.name.find("forest-lichtung/flower-corollas-v") != std::string::npos) {
            foundInstancedCorollas = true;
            require(!obj.instanceTransforms.empty() &&
                        obj.instanceTints.size() == obj.instanceTransforms.size() &&
                        obj.instancePbrOverrides.size() == obj.instanceTransforms.size(),
                    "GPU-instanced bell-flower corollas must carry per-instance spectral tints and emissive overrides");
            require(obj.windSway && !obj.castShadows,
                    "bell-flower corollas must enable GPU wind sway and disable shadow casting");
        }
        if (obj.name.find("forest-lichtung/grass-v") != std::string::npos) {
            foundNoShadowGrass = true;
            require(obj.windSway && !obj.castShadows,
                    "meadow grass tufts must enable GPU wind sway and disable shadow casting");
        }
    }
    require(foundInstancedBoulders && foundInstancedCorollas && foundNoShadowGrass,
            "Forest Lichtung must emit GPU-instanced boulders, bell-flower corollas, and shadow-culled grass");

    // Pillar 4: Zero-copy direct span petal flurry helper
    forest::ForestPetalFlurrySim sim(builtA.roomScene.objects.empty()
                                         ? forest::ForestPetalFlurryConfig{}
                                         : forest::ForestPetalFlurryConfig{});
    std::vector<vk::InstanceData> directScratch(sim.particleCount());
    sim.stepToTimeAndWriteDirect(1.0f, directScratch);
    require(!directScratch.empty() && directScratch[0].baseColorTint.w == 1.0f &&
                sim.clearingBounds().radius > 5.0f,
            "ForestPetalFlurrySim::stepToTimeAndWriteDirect must populate InstanceData span and clearingBounds");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--petal-orientation") {
            checkPetalOrientation();
            std::puts("forest petal orientation contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--colony-rig") {
            checkColonyRig();
            std::puts("forest colony rig contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--petal-output") {
            checkPetalOutput();
            std::puts("forest petal output contract ok");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--staged-detail") {
            checkStagedDetail();
            std::puts("forest staged detail contract ok");
            return 0;
        }
        checkPetalOrientation();
        checkColonyRig();
        checkPetalOutput();
        checkStagedDetail();
        // Preserve all four public profiles' effective construction settings.
        // Unrelated scene-style changes must not select a different recipe.
        using namespace mdojo;
        for (auto platform : {GraphicsProfile::Mobile, GraphicsProfile::Desktop}) {
            for (auto detail : {GraphicsDetail::Low, GraphicsDetail::High}) {
                auto scene = resolveGraphicsQuality(platform, detail).scene;
                const auto before = forestRecipeIdentity(dojoForestRoomConfigForProfile(scene, 17u));
                const bool desktop = platform == GraphicsProfile::Desktop;
                const forest::ForestRecipeIdentity expected{
                    .seed = 17,
                    .terrainGridX = desktop ? 104u : 56u,
                    .terrainGridZ = desktop ? 116u : 64u,
                    .terrainSectorsX = 2, .terrainSectorsZ = 2,
                    .textureEdge = desktop ? 128u : 32u,
                    .maxTrees = desktop ? 40u : 22u,
                    .maxBoulders = desktop ? 22u : 12u,
                    .maxFerns = desktop ? 76u : 36u,
                    .maxGrassClusters = desktop ? 220u : 90u,
                    .flowerColonies = desktop ? 12u : 8u,
                    .flowersPerColony = desktop ? 8u : 5u,
                    .petals = desktop ? 420u : 128u,
                    .backdrop = false, .sunbeams = false,
                    .proceduralTextures = true, .extendedPbr = desktop,
                };
                require(before == expected, "public profile changed effective forest workload");
                if (desktop && detail == GraphicsDetail::High) {
                    const auto built = buildDojoForestRoom(dojoForestRoomConfigForProfile(scene));
                    require(built.stats.sunbeamCount == 0 &&
                                std::none_of(built.roomScene.objects.begin(), built.roomScene.objects.end(),
                                    [](const auto& obj) { return obj.name == "forest-lichtung/sunbeam-shafts"; }),
                            "Desktop default must not construct the washout-producing shaft layer");
                }
                scene.styleTarget = desktop ? style::SurfaceTarget::Mobile : style::SurfaceTarget::Desktop;
                scene.maxDecorationTriangles = desktop ? 0u : 100'000u;
                scene.maxTransmissiveCrystalInstances = desktop ? 0u : 12u;
                require(forestRecipeIdentity(dojoForestRoomConfigForProfile(scene, 17u)) == before,
                        "unrelated decoration/style settings changed forest recipe");
                scene.forestBudget.petals = 23;
                scene.forestBudget.textureEdge = 16;
                const auto custom = forestRecipeIdentity(dojoForestRoomConfigForProfile(scene, 17u));
                require(custom.petals == 23 && custom.textureEdge == 16 && custom.seed == 17,
                        "composer ignored explicit forest demand");
            }
        }
        checkNormalBakeScale();
        checkNoiseAndSpectralField();
        checkWorldFieldAndPathGeometry();
        checkEcologyScatterAndPetalFlurry();
        checkSceneAdoptionPreparationAndCliSelection();
        checkOutwardBoulderNormals();
        checkFivePillarPerformanceOptimizations();
        std::puts("forest lichtung room contract ok");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
