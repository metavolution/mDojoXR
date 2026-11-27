// Exercise production gameplay emitters through a real, windowless DrawQueue.
// This checks submitted CPU intent and bounds, not rasterized pixels.
#include "render/DojoGameplayDraw.h"
#include "render/DojoScene.h"
#include "gameplay/BasicEncounterFrame.h"
#include "mgfx/vk/Context.h"

#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct QueueSink {
    mgfx::DrawQueue& queue;
    std::vector<mgfx::vk::InstanceData> instances;
    std::vector<std::size_t> batchSizes;

    void draw(const mgfx::vk::Mesh& mesh, mgfx::MaterialHandle material,
              const mgfx::math::mat4& model,
              const mgfx::math::vec4& tint = mgfx::math::vec4(1.0f),
              const mgfx::DrawOptions& options = {}) {
        queue.draw(mesh, material, model, tint, options);
    }

    void drawInstanced(const mgfx::vk::Mesh& mesh, mgfx::MaterialHandle material,
                       std::span<const mgfx::vk::InstanceData> records,
                       const mgfx::math::mat4& model, const mgfx::math::vec4& tint,
                       const mgfx::DrawOptions& options,
                       const mgfx::math::BoundingSphere* bounds) {
        instances.insert(instances.end(), records.begin(), records.end());
        batchSizes.push_back(records.size());
        queue.drawInstanced(mesh, material, records, model, tint, options, bounds);
    }

};

// The windowless queue has no MeshPass, which translucent admission requires.
// Record the production emitter's call without pretending it reached a queue.
struct TrailSink {
    const mgfx::vk::Mesh* mesh = nullptr;
    mgfx::MaterialHandle material{};
    mgfx::math::BoundingSphere bounds{};
    mgfx::DrawOptions options{};
    std::vector<mgfx::vk::InstanceData> instances;
    std::size_t calls = 0;
    void drawTranslucentInstanced(const mgfx::vk::Mesh& submittedMesh,
                                  mgfx::MaterialHandle submittedMaterial,
                                  std::span<const mgfx::vk::InstanceData> records,
                                  const mgfx::math::mat4&, const mgfx::math::vec4&,
                                  const mgfx::DrawOptions& submittedOptions,
                                  const mgfx::math::BoundingSphere* submittedBounds) {
        expect(submittedBounds != nullptr, "trail must supply conservative bounds");
        ++calls;
        mesh = &submittedMesh;
        material = submittedMaterial;
        options = submittedOptions;
        bounds = *submittedBounds;
        instances.insert(instances.end(), records.begin(), records.end());
    }
};

// Translucent DrawQueue admission requires a MeshPass. Record both kinds of
// target draw at the emitter boundary so ordering and glow policy stay visible.
struct TargetSink {
    struct Call {
        const mgfx::vk::Mesh* mesh;
        mgfx::MaterialHandle material;
        glm::mat4 model;
        glm::vec4 tint;
        mgfx::DrawOptions options;
        bool translucent;
    };
    std::vector<Call> calls;
    void draw(const mgfx::vk::Mesh& mesh, mgfx::MaterialHandle material,
              const glm::mat4& model, const glm::vec4& tint,
              const mgfx::DrawOptions& options) {
        calls.push_back({&mesh, material, model, tint, options, false});
    }
    void drawTranslucent(const mgfx::vk::Mesh& mesh, mgfx::MaterialHandle material,
                         const glm::mat4& model, const glm::vec4& tint = glm::vec4(1.0f),
                         const mgfx::DrawOptions& options = {}) {
        calls.push_back({&mesh, material, model, tint, options, true});
    }
};

bool encloses(const mgfx::math::BoundingSphere& bounds, const glm::vec3& point,
              float radius) {
    const glm::dvec3 delta = glm::dvec3(point) - glm::dvec3(bounds.center);
    return std::isfinite(bounds.radius) &&
        glm::length(delta) + static_cast<double>(radius) <= bounds.radius + 1.0e-5;
}

void checkGlowVisualIdentity(const mgfx::vk::Mesh& blade, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        for (const bool translucent : {false, true}) {
            // The five independent bits cover each mesh and optional material,
            // including all target/saber combinations and their independence.
            for (unsigned mask = 0; mask < 32; ++mask) {
                for (const mgfx::MaterialHandle validMaterial : {0u, 51u}) {
                    DojoGameplayDrawResources resources{};
                    resources.glowShape = shape;
                    resources.targetGlowMesh = (mask & 1u) ? &sphere : nullptr;
                    resources.targetGlowMaterial = (mask & 2u) ? validMaterial : mgfx::kInvalidMaterial;
                    resources.saberGlowRibbonMesh = (mask & 4u) ? &blade : nullptr;
                    resources.saberGlowCapMesh = (mask & 8u) ? &sphere : nullptr;
                    resources.saberGlowMaterial = (mask & 16u) ? validMaterial : mgfx::kInvalidMaterial;
                    resources.bladeMesh = &blade;
                    resources.bladeTrailMaterial = 0;
                    resources.saberTrailEnabled = true;

                    Room01sVisualIdentity identity{};
                    identity.targetGlowRevision = 99;
                    identity.saberGlowRevision = 99;
                    identity.saberTrailEligible = true;
                    identity.floorGuideCount = 7;
                    applyRoom01sGameplayVisualIdentity(identity, resources, translucent);
                    const bool targetExpected = translucent && (mask & 3u) == 3u;
                    const bool saberExpected = translucent && (mask & 28u) == 28u;
                    const auto targetRevision = shape == Room01sGlowShape::Compact
                        ? kRoom01sCompactTargetGlowRevision : kRoom01sTargetGlowRevision;
                    const auto saberRevision = shape == Room01sGlowShape::Compact
                        ? kRoom01sCompactSaberGlowRevision : kRoom01sSaberGlowRevision;
                    expect(identity.targetGlowRevision == (targetExpected ? targetRevision : 0),
                           "target glow identity must reflect its own resources and translucency");
                    expect(identity.saberGlowRevision == (saberExpected ? saberRevision : 0),
                           "saber glow identity must reflect its own resources and translucency");
                    expect(identity.saberTrailEligible == translucent && identity.floorGuideCount == 7,
                           "gameplay identity must preserve unrelated facts and respect trail translucency");

                    if (shape == Room01sGlowShape::Compact) {
                        identity.content = Room01sContent::Lean;
                        identity.contentRevision = room01sLeanContentRevision(identity.content);
                        identity.floorGuideCount = 0;
                        identity.floorUnlit = true;
                        identity.bladeRadialSegments = identity.sphereMeridians = 3;
                        identity.sphereParallels = 2;
                        const Room01sVisualStamp stamp{7, 11, identity};
                        expect(stamp.valid() == (targetExpected && saberExpected),
                               "Lean stamp must reject incomplete glow identity");
                        expect(stamp.deviceGeneration == 7 && stamp.renderer == 11,
                               "visual stamp must retain its generation and renderer");
                        expect(!Room01sVisualStamp{0, 11, identity}.valid() &&
                                   !Room01sVisualStamp{7, 0, identity}.valid(),
                               "visual stamp requires both device generation and renderer identity");
                    } else {
                        identity.floorGuideCount = 0;
                        identity.bladeRadialSegments = identity.sphereMeridians = 3;
                        identity.sphereParallels = 2;
                        expect(Room01sVisualStamp{7, 11, identity}.valid(),
                               "reference content must retain its optional glow fallback");
                    }
                }
            }
        }
    }
}

void checkGameplayResourceSlices(const mgfx::vk::Mesh& blade, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    const DojoSaberDrawResources defaults{};
    DojoGameplayDrawResources defaultBundle{};
    const auto defaultSaber = defaultBundle.saberSlice();
    expect(defaults.bladeTrailMaterial == mgfx::kInvalidMaterial &&
               defaultBundle.bladeTrailMaterial == mgfx::kInvalidMaterial &&
               defaultSaber.bladeTrailMaterial == mgfx::kInvalidMaterial,
           "trail material must default to and preserve the invalid sentinel");
    expect(defaults.bladeAuraMaterial == mgfx::kInvalidMaterial &&
               defaults.saberGlowMaterial == mgfx::kInvalidMaterial &&
               defaultBundle.bladeAuraMaterial == mgfx::kInvalidMaterial &&
               defaultBundle.saberGlowMaterial == mgfx::kInvalidMaterial &&
               defaultSaber.bladeAuraMaterial == mgfx::kInvalidMaterial &&
               defaultSaber.saberGlowMaterial == mgfx::kInvalidMaterial,
           "optional saber materials must default to and preserve the invalid sentinel");
    defaultBundle.bladeAuraMaterial = 0;
    defaultBundle.saberGlowMaterial = 0;
    const auto zeroSaber = defaultBundle.saberSlice();
    expect(zeroSaber.bladeAuraMaterial == 0 && zeroSaber.saberGlowMaterial == 0,
           "saber resource slicing must preserve valid material handle zero");
    const DojoTargetDrawResources targetDefaults{};
    expect(targetDefaults.targetGlowMaterial == mgfx::kInvalidMaterial &&
               defaultBundle.targetGlowMaterial == mgfx::kInvalidMaterial &&
               defaultBundle.targetSlice().targetGlowMaterial == mgfx::kInvalidMaterial,
           "optional target glow material must default to and preserve the invalid sentinel");
    defaultBundle.targetGlowMaterial = 0;
    expect(defaultBundle.targetSlice().targetGlowMaterial == 0,
           "target resource slicing must preserve valid material handle zero");
    LoadedAsset asset{};
    const glm::mat4 fit(1.0f);
    DojoGameplayDrawResources all{};
    all.saberAsset = &asset;
    all.saberHandleFit = &fit;
    all.fallbackCube = &sphere;
    all.bladeMesh = &blade;
    all.sphereMesh = &sphere;
    all.fallbackHandleMaterial = 11;
    all.offHandMarkerMaterial = 12;
    all.bladeMaterial = 13;
    all.bladeAuraMaterial = 14;
    all.bladeTrailMaterial = 15;
    all.saberTrailEnabled = true;
    all.targetMaterial = 16;
    all.targetHitMaterial = 17;
    all.droneMaterial = 18;
    for (std::size_t i = 0; i < all.meleeDroneGlowMaterials.size(); ++i)
        all.meleeDroneGlowMaterials[i] = static_cast<mgfx::MaterialHandle>(20 + i);
    all.boltMaterial = 30;
    for (std::size_t i = 0; i < all.returnedBoltMaterials.size(); ++i)
        all.returnedBoltMaterials[i] = static_cast<mgfx::MaterialHandle>(40 + i);
    all.targetGlowMesh = &blade;
    all.targetGlowMaterial = 50;
    all.saberGlowRibbonMesh = &sphere;
    all.saberGlowCapMesh = &blade;
    all.saberGlowMaterial = 51;
    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        all.glowShape = shape;
        all.castDynamicShadows = shape == Room01sGlowShape::Reference;
        const auto saber = all.saberSlice();
        const auto target = all.targetSlice();
        const auto combat = all.combatSlice();
        expect(saber.saberAsset == &asset && saber.saberHandleFit == &fit &&
                   saber.fallbackCube == &sphere && saber.bladeMesh == &blade &&
                   saber.fallbackHandleMaterial == 11 && saber.offHandMarkerMaterial == 12 &&
                   saber.bladeMaterial == 13 && saber.bladeAuraMaterial == 14 &&
                   saber.bladeTrailMaterial == 15 && saber.saberTrailEnabled &&
                   saber.saberGlowRibbonMesh == &sphere && saber.saberGlowCapMesh == &blade &&
                   saber.saberGlowMaterial == 51 && saber.glowShape == shape &&
                   saber.castDynamicShadows == all.castDynamicShadows,
               "saber resource slice must preserve the complete generation's bindings");
        expect(target.sphereMesh == &sphere && target.targetMaterial == 16 &&
                   target.targetHitMaterial == 17 && target.targetGlowMesh == &blade &&
                   target.targetGlowMaterial == 50 && target.glowShape == shape &&
                   target.castDynamicShadows == all.castDynamicShadows,
               "target resource slice must preserve the complete generation's bindings");
        expect(combat.sphereMesh == &sphere && combat.bladeMesh == &blade &&
                   combat.targetHitMaterial == 17 && combat.droneMaterial == 18 &&
                   combat.meleeDroneGlowMaterials == all.meleeDroneGlowMaterials &&
                   combat.boltMaterial == 30 &&
                   combat.returnedBoltMaterials == all.returnedBoltMaterials,
               "combat resource slice must preserve the complete generation's bindings");
    }
}

void checkSatelliteBatches(QueueSink& sink, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    DojoCombatDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.droneMaterial = 41;
    resources.targetHitMaterial = 42;
    constexpr float timer = CombatArena::kMarksmanTelegraph * 0.75f;
    constexpr float orbitRadius = CombatArena::kDroneRadius * 1.65f;
    constexpr float pipRadius = 0.034f * (0.75f + 0.45f * 0.75f);

    // Each valid marksman has three satellites, so 51 and 99 are the first
    // realizable counts beyond 48 and 96 with this fixture.
    for (std::size_t count : {0u, 2u, 16u, 17u, 32u, 33u}) {
        std::vector<Drone> drones(count);
        std::vector<glm::vec3> expectedPositions;
        for (std::size_t i = 0; i < count; ++i) {
            auto& drone = drones[i];
            drone.position = {static_cast<float>(i) * 0.4f, 1.5f, -2.0f};
            drone.state = DroneState::Telegraph;
            drone.stateTimer = timer;
            for (int pip = 0; pip < 3; ++pip) {
                const auto offset = marksmanChargePipOffset(timer, pip, orbitRadius);
                expect(offset.has_value(), "valid charge offset rejected");
                expectedPositions.push_back(drone.position + *offset);
            }
        }
        sink.queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitDroneAndWaveVisuals(sink, resources, drones);
        const std::size_t expectedPips = count * 3;
        expect(sink.instances.size() == expectedPips,
               "satellite instances were dropped or duplicated");
        expect(sink.batchSizes.size() == (expectedPips + 47) / 48,
               "unexpected number of satellite batches");
        std::size_t offset = 0;
        std::size_t batch = 0;
        std::size_t bodies = 0;
        for (const auto& item : sink.queue.items()) {
            if (item.material == resources.droneMaterial) {
                ++bodies;
                continue;
            }
            expect(item.material == resources.targetHitMaterial && item.mesh == &sphere &&
                       batch < sink.batchSizes.size(),
                   "unexpected satellite submission");
            const std::size_t expectedBatch = std::min<std::size_t>(48, expectedPips - offset);
            expect(sink.batchSizes[batch] == expectedBatch && item.instanceCount == expectedBatch &&
                       (item.featureFlags & mgfx::pbr::kFeatureFlagNoShadows) != 0,
                   "satellite batch size or no-shadow policy changed");
            for (std::size_t j = 0; j < expectedBatch; ++j) {
                const auto& instance = sink.instances[offset + j];
                const glm::vec3 position(instance.model[3]);
                const glm::vec4 expectedTint(2.0f, 1.1925f, 0.32f, 1.0f);
                const bool lastPip = (offset + j) % 3 == 2;
                const float expectedRadius = pipRadius * (lastPip ? 1.028125f : 1.0f);
                const bool tintMatches = lastPip
                    ? instance.baseColorTint.r == expectedTint.r &&
                      instance.baseColorTint.g > expectedTint.g &&
                      instance.baseColorTint.b > expectedTint.b &&
                      instance.baseColorTint.a == expectedTint.a
                    : glm::length(instance.baseColorTint - expectedTint) < 1e-5f;
                const float expectedEmission = lastPip ? 0.078125f : 0.0f;
                expect(finiteSaberMatrix(instance.model) &&
                           glm::length(position - expectedPositions[offset + j]) < 1e-5f &&
                           std::abs(instance.model[0][0] - expectedRadius) < 1e-6f &&
                           std::abs(instance.pbrOverride.w - expectedEmission) < 1e-6f &&
                           instance.pbrOverride.x == -1.0f && instance.pbrOverride.y == -1.0f &&
                           instance.pbrOverride.z == 0.0f &&
                           tintMatches &&
                           encloses(item.bounds, position, expectedRadius),
                       "satellite transform, order, scale, tint or batch bounds changed");
            }
            offset += expectedBatch;
            ++batch;
        }
        expect(bodies == count && offset == expectedPips && batch == sink.batchSizes.size(),
               "drone bodies or satellite batches were lost");
    }

    std::array<Drone, 3> invalid{};
    for (auto& drone : invalid) {
        drone.state = DroneState::Telegraph;
        drone.stateTimer = timer;
    }
    invalid[0].position.x = std::numeric_limits<float>::quiet_NaN();
    invalid[1].stateTimer = std::numeric_limits<float>::infinity();
    invalid[2].stateTimer = std::numeric_limits<float>::max();
    sink.queue.resetPerFrame(0);
    sink.instances.clear();
    sink.batchSizes.clear();
    emitDroneAndWaveVisuals(sink, resources, invalid);
    expect(sink.instances.empty() && sink.batchSizes.empty() && sink.queue.items().size() == 2,
           "invalid position or timer must not emit satellite instances");
}

void checkChargeProgression(QueueSink& sink, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    const float oneThird = 1.0f / 3.0f;
    const float twoThirds = 2.0f / 3.0f;
    expect(marksmanChargePipCount(0.0f) == 0 &&
               marksmanChargePipCount(-1.0f) == 0 &&
               marksmanChargePipCount(std::numeric_limits<float>::quiet_NaN()) == 0 &&
               marksmanChargePipCount(std::numeric_limits<float>::infinity()) == 0 &&
               marksmanChargePipCount(std::nextafter(oneThird, 0.0f)) == 1 &&
               marksmanChargePipCount(oneThird) == 2 &&
               marksmanChargePipCount(std::nextafter(twoThirds, 0.0f)) == 2 &&
               marksmanChargePipCount(twoThirds) == 3 &&
               marksmanChargePipCount(2.0f) == 3,
           "charge cue stages must be bounded and deterministic at their thresholds");

    DojoCombatDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.droneMaterial = 41;
    resources.targetHitMaterial = 42;
    Drone drone{};
    drone.position = {0.0f, 1.5f, -2.0f};
    drone.state = DroneState::Telegraph;
    for (const auto& [progress, expected] : {
             std::pair{0.0f, 0u}, std::pair{0.2f, 1u},
             std::pair{0.5f, 2u}, std::pair{0.8f, 3u}}) {
        drone.stateTimer = progress * CombatArena::kMarksmanTelegraph;
        sink.queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitDroneAndWaveVisuals(sink, resources, std::span<const Drone>(&drone, 1));
        expect(sink.instances.size() == expected && sink.queue.items().size() == (expected ? 2u : 1u),
               "charge progression must reach actual satellite submissions");
        if (expected)
            expect(sink.queue.items().back().instanceCount == expected,
                   "charge cue batch must contain each visible satellite");
    }
    // The final cue brightens within the same three-instance batch as firing
    // approaches; the two earlier pips keep their common charge tint.
    drone.stateTimer = 0.95f * CombatArena::kMarksmanTelegraph;
    sink.queue.resetPerFrame(0);
    sink.instances.clear();
    sink.batchSizes.clear();
    emitDroneAndWaveVisuals(sink, resources, std::span<const Drone>(&drone, 1));
    expect(sink.instances.size() == 3 && sink.batchSizes.size() == 1 &&
               sink.queue.items().size() == 2 &&
               sink.instances[2].baseColorTint.g > sink.instances[0].baseColorTint.g &&
               sink.instances[2].baseColorTint.b > sink.instances[0].baseColorTint.b &&
               sink.instances[2].model[0][0] > sink.instances[0].model[0][0] &&
               sink.instances[0].model[0][0] == sink.instances[1].model[0][0] &&
               sink.instances[2].pbrOverride.w > 0.0f &&
               sink.instances[2].pbrOverride.w <= 0.5f &&
               sink.instances[0].pbrOverride.w == 0.0f &&
               sink.instances[1].pbrOverride.w == 0.0f &&
               sink.instances[0].baseColorTint == sink.instances[1].baseColorTint,
           "imminent fire must emphasize only the final pip without extra draws");
    drone.state = DroneState::Idle;
    sink.queue.resetPerFrame(0);
    sink.instances.clear();
    emitDroneAndWaveVisuals(sink, resources, std::span<const Drone>(&drone, 1));
    expect(sink.instances.empty(), "idle marksmen must not display a charge cue");

    // An idle/dead/invalid prefix must not interfere with the first real pip,
    // and ending that charge must not retain the previous frame's batch.
    std::array<Drone, 4> roster{};
    for (std::size_t i = 0; i < roster.size(); ++i)
        roster[i].position = {static_cast<float>(i), 1.5f, -2.0f};
    roster[1].alive = false;
    roster[1].state = DroneState::Telegraph;
    roster[1].stateTimer = 0.8f * CombatArena::kMarksmanTelegraph;
    roster[2].position.x = std::numeric_limits<float>::quiet_NaN();
    roster[2].state = DroneState::Telegraph;
    roster[2].stateTimer = 0.8f * CombatArena::kMarksmanTelegraph;
    roster[3].state = DroneState::Telegraph;
    roster[3].stateTimer = 0.5f * CombatArena::kMarksmanTelegraph;
    sink.queue.resetPerFrame(0);
    sink.instances.clear();
    sink.batchSizes.clear();
    emitDroneAndWaveVisuals(sink, resources, roster);
    expect(sink.queue.items().size() == 3 && sink.instances.size() == 2 &&
               sink.batchSizes.size() == 1 && sink.batchSizes[0] == 2 &&
               sink.queue.items()[0].material == resources.droneMaterial &&
               sink.queue.items()[1].material == resources.droneMaterial &&
               sink.queue.items()[2].material == resources.targetHitMaterial,
           "charge after idle/dead/invalid prefix must retain bodies and two pips");
    roster[3].state = DroneState::Idle;
    sink.queue.resetPerFrame(0);
    sink.instances.clear();
    sink.batchSizes.clear();
    emitDroneAndWaveVisuals(sink, resources, roster);
    expect(sink.queue.items().size() == 2 && sink.instances.empty() && sink.batchSizes.empty(),
           "ending a charge must not retain a satellite batch");
}

void checkMixedChargeBatches(QueueSink& sink, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    DojoCombatDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.droneMaterial = 41;
    resources.targetHitMaterial = 42;
    // Repeating one/two/three produces exactly 48, 49, 96 and 97 pips.
    constexpr std::array<float, 3> progress{0.2f, 0.5f, 0.8f};
    for (std::size_t count : {24u, 25u, 48u, 49u}) {
        std::vector<Drone> drones(count);
        std::vector<glm::vec3> positions;
        std::vector<float> radii;
        for (std::size_t i = 0; i < count; ++i) {
            auto& drone = drones[i];
            drone.position = {static_cast<float>(i) * 0.25f, 1.2f, -2.0f};
            drone.state = DroneState::Telegraph;
            drone.stateTimer = progress[i % 3] * CombatArena::kMarksmanTelegraph;
            const float charge = CombatArena::chargeGlow01(drone);
            for (int pip = 0; pip < static_cast<int>(i % 3) + 1; ++pip) {
                const auto orbital = marksmanChargePipOffset(
                    drone.stateTimer, pip, CombatArena::kDroneRadius * 1.65f);
                expect(orbital.has_value(), "valid mixed-stage orbit rejected");
                positions.push_back(drone.position + *orbital);
                radii.push_back(0.034f * (0.75f + 0.45f * charge) *
                                (pip == 2 ? 1.06336f : 1.0f));
            }
        }
        const std::size_t expected = (count / 3) * 6 + (count % 3 == 1 ? 1 : 0);
        expect(positions.size() == expected, "mixed-stage fixture count is incorrect");
        sink.queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitDroneAndWaveVisuals(sink, resources, drones);
        expect(sink.instances.size() == expected &&
                   sink.batchSizes.size() == (expected + 47) / 48,
               "mixed charge stages lost or duplicated instances");
        std::size_t offset = 0, batch = 0, bodies = 0;
        for (const auto& item : sink.queue.items()) {
            if (item.material == resources.droneMaterial) {
                ++bodies;
                continue;
            }
            expect(item.material == resources.targetHitMaterial && batch < sink.batchSizes.size(),
                   "unexpected mixed-stage batch");
            const auto batchSize = std::min<std::size_t>(48, expected - offset);
            expect(item.instanceCount == batchSize && sink.batchSizes[batch] == batchSize &&
                       (item.featureFlags & mgfx::pbr::kFeatureFlagNoShadows) != 0,
                   "mixed-stage batch size or no-shadow policy changed");
            for (std::size_t i = 0; i < batchSize; ++i) {
                const auto& instance = sink.instances[offset + i];
                const glm::vec3 actual(instance.model[3]);
                expect(finiteSaberMatrix(instance.model) &&
                           glm::length(actual - positions[offset + i]) < 1e-5f &&
                           std::abs(instance.model[0][0] - radii[offset + i]) < 1e-6f &&
                           encloses(item.bounds, actual, radii[offset + i]),
                       "mixed-stage order, transform, scale or bounds changed");
            }
            offset += batchSize;
            ++batch;
        }
        expect(bodies == count && offset == expected && batch == sink.batchSizes.size(),
               "mixed-stage body or satellite submission was lost");

        // Reuse the queue after every attack stops: no earlier frame's pips may
        // survive into the completed idle frame.
        for (auto& drone : drones) drone.state = DroneState::Idle;
        sink.queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitDroneAndWaveVisuals(sink, resources, drones);
        expect(sink.instances.empty() && sink.batchSizes.empty() &&
                   sink.queue.items().size() == count,
               "completed charge cue persisted into an idle frame");
    }
}

void checkImpactSubmissions(QueueSink& sink, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    DojoCombatDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetHitMaterial = 53;
    GameplayImpactFx history;

    const auto emit = [&](CueId id, float x, bool assisted = false) {
        PresentationCue cue{id, {x, 1.2f, -2.0f}};
        cue.assistedContact = assisted;
        const std::array cues{cue};
        SessionReadView view;
        view.presentationCues = cues;
        history.observe(view);
    };
    const auto check = [&](std::size_t expectedCount) {
        const std::vector<GameplayImpactFxSample> before(history.samples().begin(),
                                                         history.samples().end());
        // Reference traverses every retained sample, independent of the
        // production first-visible scan. Existing policy owns each projection.
        struct Expected { glm::mat4 model; glm::vec4 tint; glm::vec3 center; float radius; };
        std::vector<Expected> expected;
        for (const auto& sample : before) {
            GameplayImpactVisual visual;
            if (!resolveGameplayImpactVisual(sample, visual)) continue;
            glm::mat4 model = glm::translate(glm::mat4(1.0f), sample.position);
            model = glm::scale(model, visual.radius * visual.axisScale);
            expected.push_back({model, visual.tint, sample.position, visual.radius});
        }
        expect(expected.size() == expectedCount, "impact fixture visibility is incorrect");
        sink.queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        drawGameplayImpactFx(sink, resources, history);
        expect(history.samples().size() == before.size(), "drawing changed impact history size");
        for (std::size_t i = 0; i < before.size(); ++i) {
            const auto& actual = history.samples()[i];
            const auto& prior = before[i];
            expect(actual.kind == prior.kind && actual.position == prior.position &&
                       actual.ageSeconds == prior.ageSeconds &&
                       actual.lifetimeSeconds == prior.lifetimeSeconds &&
                       actual.visualScale == prior.visualScale &&
                       actual.delaySeconds == prior.delaySeconds,
                   "drawing changed impact history facts");
        }
        const bool shouldSubmit = resources.sphereMesh && expectedCount != 0;
        expect(sink.queue.items().size() == (shouldSubmit ? 1u : 0u) &&
                   sink.instances.size() == (shouldSubmit ? expectedCount : 0u) &&
                   sink.batchSizes.size() == (shouldSubmit ? 1u : 0u),
               "impact emitter submitted the wrong number of batches or instances");
        if (!shouldSubmit) return;
        const auto& item = sink.queue.items().front();
        expect(item.mesh == &sphere && item.material == resources.targetHitMaterial &&
                   item.instanceCount == expectedCount && sink.batchSizes[0] == expectedCount &&
                   (item.featureFlags & mgfx::pbr::kFeatureFlagNoShadows) != 0,
               "impact batch lost mesh, material, instance count or no-shadow policy");
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto& actual = sink.instances[i];
            for (int column = 0; column < 4; ++column)
                expect(glm::length(actual.model[column] - expected[i].model[column]) < 1e-6f,
                       "impact instance transform or insertion order changed");
            expect(glm::length(actual.baseColorTint - expected[i].tint) < 1e-6f &&
                       encloses(item.bounds, expected[i].center, expected[i].radius),
                   "impact tint or conservative bounds changed");
        }
    };

    check(0);  // empty
    emit(CueId::BasicDrillComplete, 1.0f);
    check(0);  // delayed-only
    emit(CueId::PracticeTargetHit, 2.0f);
    emit(CueId::BoltDeflect, 3.0f, true);
    emit(CueId::BasicDrillComplete, 4.0f);
    emit(CueId::OffHandBlock, 5.0f);
    check(3);  // pending before and after visible samples, including a guard pulse
    resources.sphereMesh = nullptr;
    check(3);
    resources.sphereMesh = &sphere;
    history.advance(0.21f);  // visible impacts expire; both milestones remain pending
    check(0);
    history.advance(0.10f);
    check(2);  // delayed milestones become visible
    history.reset();
    check(0);  // no stale submission after reset
    emit(CueId::DroneDestroyed, 0.0f);
    emit(CueId::ModeledArcadeCut, 1.0f);
    check(2);
    if (sink.instances.size() == 2) {
        const auto& ordinary = sink.instances[0];
        const auto& modeled = sink.instances[1];
        expect(ordinary.baseColorTint.r > ordinary.baseColorTint.g &&
                   modeled.baseColorTint.g > modeled.baseColorTint.r &&
                   modeled.model[1][1] < ordinary.model[1][1],
               "modeled cut must submit its cool flattened burst beside ordinary destruction");
    }
    history.reset();
    PresentationCue weak{CueId::BoltDeflect, {0, 1, -2}};
    weak.impactMotionAvailable = weak.impactEnergyValid = true;
    PresentationCue strong = weak;
    strong.position.x = 1.0f;
    strong.impactImpulseNs = 0.20f;
    const std::array deflections{weak, strong};
    SessionReadView deflectionView;
    deflectionView.presentationCues = deflections;
    history.observe(deflectionView);
    check(2);
    if (sink.instances.size() == 2) {
        expect(sink.instances[1].baseColorTint.r > sink.instances[0].baseColorTint.r &&
                   sink.instances[1].baseColorTint.g > sink.instances[0].baseColorTint.g &&
                   sink.instances[1].baseColorTint.b > sink.instances[0].baseColorTint.b &&
                   sink.instances[1].model[0][0] > sink.instances[0].model[0][0],
               "strong deflection must submit a brighter and larger burst in the same batch");
    }
    history.reset();
    const std::array milestones{
        PresentationCue{CueId::PracticeTargetHit, {0, 1, -2}},
        PresentationCue{CueId::BasicDrillComplete, {0, 1, -2}},
        PresentationCue{CueId::PracticeRoundComplete, {0, 1, -2}},
    };
    SessionReadView milestoneView;
    milestoneView.presentationCues = milestones;
    history.observe(milestoneView);
    check(1);
    if (sink.instances.size() == 1)
        expect(sink.instances[0].baseColorTint.g > sink.instances[0].baseColorTint.r,
               "target cut must be the first visible milestone effect");
    history.advance(kPracticeTargetHitFlashSeconds + 0.001f);
    check(1);
    if (sink.instances.size() == 1)
        expect(sink.instances[0].baseColorTint.r > sink.instances[0].baseColorTint.g &&
                   sink.instances[0].baseColorTint.g > sink.instances[0].baseColorTint.b,
               "round milestone must submit its gold pulse after the target flash");
    history.advance(0.30f);
    check(1);
    if (sink.instances.size() == 1)
        expect(sink.instances[0].baseColorTint.b > sink.instances[0].baseColorTint.r &&
                   sink.instances[0].baseColorTint.r > sink.instances[0].baseColorTint.g,
               "drill milestone must submit its violet pulse after the round");
    history.reset();
    for (std::size_t i = 0; i < GameplayImpactFx::kMaxSamples; ++i)
        emit(CueId::PracticeTargetHit, static_cast<float>(i));
    check(GameplayImpactFx::kMaxSamples);
}

void checkSaberTrailSubmissions(const mgfx::vk::Mesh& blade) {
    using namespace mdojo;
    DojoSaberDrawResources resources{};
    resources.bladeMesh = &blade;
    resources.bladeTrailMaterial = 61;
    resources.saberTrailEnabled = true;
    SpatialCoachingIntent coaching;
    SaberTrail trail;
    const auto segment = [](float x) {
        return SaberSegment{{x, 1.2f, -0.4f}, {x, 1.2f, -1.2f}};
    };
    const auto check = [&](std::size_t visibleCount) {
        const std::vector<SaberTrailSample> before(trail.samples().begin(), trail.samples().end());
        struct Expected { glm::mat4 model; glm::vec4 tint; SaberSegment segment; float radius; };
        std::vector<Expected> expected;
        // Deliberately traverse the entire history, oldest first; no visible
        // prefix optimization is used in the reference.
        for (auto it = before.rbegin(); it != before.rend(); ++it) {
            const float opacity = saberTrailOpacity(*it);
            const float intensity = saberTrailIntensity(*it);
            if (opacity <= 0.0f || intensity <= 0.0f) continue;
            glm::vec4 tint(0.10f + 0.16f * intensity, 0.42f + 0.33f * intensity,
                           0.72f + 0.25f * intensity, opacity);
            float radiusScale = 0.42f + 0.18f * intensity;
            if (coaching.cue == SpatialCoachingCue::SmoothArc) {
                tint = glm::mix(tint, targetPromptTint(MovementPromptId::JerkyMotion), 0.38f);
                tint.a = opacity;
                radiusScale += 0.08f * coaching.strength01;
            }
            const float radius = kSaberVisualCoreRadius * radiusScale;
            expected.push_back({saberBladeModel(it->segment, radius), tint, it->segment, radius});
        }
        expect(expected.size() == visibleCount, "trail fixture visibility is incorrect");
        TrailSink sink;
        drawGameplaySaberTrail(sink, resources, trail, coaching);
        expect(trail.samples().size() == before.size(), "drawing changed trail history size");
        for (std::size_t i = 0; i < before.size(); ++i) {
            const auto& actual = trail.samples()[i];
            expect(actual.segment.base == before[i].segment.base &&
                       actual.segment.tip == before[i].segment.tip &&
                       actual.ageSeconds == before[i].ageSeconds &&
                       actual.motionMetersPerSecond == before[i].motionMetersPerSecond,
                   "drawing changed trail history facts");
        }
        const bool eligible = resources.saberTrailEnabled && resources.bladeMesh &&
            resources.bladeTrailMaterial != mgfx::kInvalidMaterial;
        DojoGameplayDrawResources bundle{};
        bundle.bladeMesh = resources.bladeMesh;
        bundle.bladeTrailMaterial = resources.bladeTrailMaterial;
        bundle.saberTrailEnabled = resources.saberTrailEnabled;
        for (const bool translucent : {false, true}) {
            Room01sVisualIdentity identity{};
            identity.saberTrailEligible = true;
            identity.floorGuideCount = 7;
            applyRoom01sGameplayVisualIdentity(identity, bundle, translucent);
            expect(identity.saberTrailEligible == (eligible && translucent) &&
                       identity.floorGuideCount == 7,
                   "trail identity must reflect resource eligibility and translucency");
        }
        const bool shouldSubmit = eligible && visibleCount;
        expect(sink.calls == (shouldSubmit ? 1u : 0u) &&
                   sink.instances.size() == (shouldSubmit ? visibleCount : 0u),
               "trail emitter submitted the wrong number of batches or instances");
        if (!shouldSubmit) return;
        expect(sink.mesh == &blade && sink.material == resources.bladeTrailMaterial &&
                   !sink.options.features.shadows,
               "trail batch lost its translucent mesh, material, count or no-shadow policy");
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto& instance = sink.instances[i];
            for (int column = 0; column < 4; ++column)
                expect(glm::length(instance.model[column] - expected[i].model[column]) < 1e-6f,
                       "trail transform or oldest-to-newest order changed");
            expect(glm::length(instance.baseColorTint - expected[i].tint) < 1e-6f &&
                       encloses(sink.bounds, expected[i].segment.base, expected[i].radius) &&
                       encloses(sink.bounds, expected[i].segment.tip, expected[i].radius),
                   "trail tint, opacity or conservative bounds changed");
        }
    };

    check(0); // empty
    trail.observe(segment(0.0f), true, 0.0f);
    check(0); // seed only
    for (int i = 1; i <= 4; ++i)
        trail.observe(segment(static_cast<float>(i) * 0.08f), true, 0.04f);
    check(2); // zero-age and old faded samples surround the two visible echoes
    resources.saberTrailEnabled = false;
    check(2);
    resources.saberTrailEnabled = true;
    resources.bladeMesh = nullptr;
    check(2);
    resources.bladeMesh = &blade;
    resources.bladeTrailMaterial = mgfx::kInvalidMaterial;
    check(2);
    resources.bladeTrailMaterial = 0; // Handle zero is valid.
    check(2);
    resources.bladeTrailMaterial = 61;
    coaching.cue = SpatialCoachingCue::SmoothArc;
    coaching.strength01 = 0.75f;
    check(2);
    trail.observe(segment(0.32f), true, 0.12f);
    check(0); // retained motion history is fully faded
    trail.reset();
    check(0); // no stale batch after reset
}

void checkSaberBladeSubmissions(const mgfx::vk::Mesh& blade,
                                const mgfx::vk::Mesh& ribbon) {
    using namespace mdojo;
    DojoSaberDrawResources resources{};
    resources.bladeMesh = &blade;
    resources.bladeMaterial = 91;
    resources.bladeAuraMaterial = 92;
    resources.saberGlowRibbonMesh = &ribbon;
    resources.saberGlowCapMesh = &blade;
    resources.saberGlowMaterial = 93;
    const SaberSegment saber{{0.0f, 1.0f, 0.0f}, {0.0f, 1.8f, 0.0f}};
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    const auto state = liveSaberDrawState(saber, true, tracking.rightControllerPose);
    expect(state.visible, "saber fixture must have an admitted canonical blade");

    const auto submit = [&](glm::vec3 viewer, bool tracked) {
        tracking.headsetTracked = tracked ? 1 : 0;
        for (int axis = 0; axis < 3; ++axis) tracking.headsetPose.position[axis] = viewer[axis];
        TargetSink sink;
        drawGameplaySaberBlade(sink, resources, saber, state.blade, tracking);
        expect(saber.base == glm::vec3(0.0f, 1.0f, 0.0f) &&
                   saber.tip == glm::vec3(0.0f, 1.8f, 0.0f),
               "blade presentation must not alter the canonical segment");
        expect(!sink.calls.empty(), "admitted saber must submit its core");
        const auto& core = sink.calls.back();
        expect(core.mesh == &blade && core.material == resources.bladeMaterial &&
                   !core.translucent && !core.options.features.shadows &&
                   finiteSaberMatrix(core.model) &&
                   glm::length(glm::vec3(core.model * glm::vec4(0, -0.5f, 0, 1)) - saber.base) < 1e-5f &&
                   glm::length(glm::vec3(core.model * glm::vec4(0, 0.5f, 0, 1)) - saber.tip) < 1e-5f,
               "saber core must preserve the canonical emitter-to-tip segment");
        for (const auto& call : sink.calls)
            expect(call.material != mgfx::kInvalidMaterial &&
                       finiteSaberMatrix(call.model) && std::isfinite(call.tint.w),
                   "saber submissions must have valid materials and finite transforms and opacity");
        return sink.calls;
    };
    const auto checkGlow = [&](const TargetSink::Call& call, const mgfx::vk::Mesh& mesh) {
        expect(call.mesh == &mesh && call.material == resources.saberGlowMaterial &&
                   call.translucent && !call.options.features.shadows && call.tint.w > 0.0f,
               "saber glow must retain its mesh, material, translucency and shadow policy");
    };
    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        resources.glowShape = shape;
        const auto side = submit({0, 1.4f, 2}, true);
        expect(side.size() == 2, "side-on view must emit one ribbon and core");
        checkGlow(side[0], ribbon);
        expect(glm::length(glm::vec3(side[0].model * glm::vec4(0, 0, 0, 1)) - saber.base) < 1e-5f &&
                   glm::length(glm::vec3(side[0].model * glm::vec4(0, 1, 0, 1)) - saber.tip) < 1e-5f,
               "glow ribbon must span the canonical blade");
        const auto end = submit({0, 3.0f, 0}, true);
        expect(end.size() == 2, "end-on view must emit one cap and core");
        checkGlow(end[0], blade);
        expect(glm::length(glm::vec3(end[0].model[3]) - saber.tip) < 1e-5f,
               "end-on glow cap must be anchored at the nearer tip");
        const auto oblique = submit(saber.tip + glm::normalize(glm::vec3(0.2f, 1, 0)) * 2.0f, true);
        expect(oblique.size() == 3, "transition view must emit ribbon, cap and core");
        checkGlow(oblique[0], ribbon);
        checkGlow(oblique[1], blade);
    }
    expect(submit({0, 1.4f, 2}, false).size() == 1,
           "untracked head must suppress local glow without hiding the core");
    expect(submit({std::numeric_limits<float>::quiet_NaN(), 1.4f, 2}, true).size() == 1,
           "invalid viewer must suppress local glow without hiding the core");
    resources.saberGlowCapMesh = nullptr;
    const auto fallback = submit({0, 1.4f, 2}, true);
    expect(fallback.size() == 2 && fallback[0].mesh == &blade && fallback[0].translucent &&
               fallback[0].material == resources.bladeAuraMaterial,
           "partial local glow resources must use the existing cylinder aura fallback");
    expect(glm::length(glm::vec3(fallback[0].model * glm::vec4(0, -0.5f, 0, 1)) - saber.base) < 1e-5f &&
               glm::length(glm::vec3(fallback[0].model * glm::vec4(0, 0.5f, 0, 1)) - saber.tip) < 1e-5f,
           "fallback aura must preserve the canonical blade length");

    // Independently vary the three required local bindings and the optional
    // cylinder material. A complete local set with an untracked head must not
    // fall back to the cylinder; a partial set may use it without head tracking.
    for (unsigned bindings = 0; bindings < 8; ++bindings) {
        resources.saberGlowRibbonMesh = (bindings & 1) ? &ribbon : nullptr;
        resources.saberGlowCapMesh = (bindings & 2) ? &blade : nullptr;
        resources.saberGlowMaterial = (bindings & 4) ? 0 : mgfx::kInvalidMaterial;
        for (const auto aura : {mgfx::kInvalidMaterial, mgfx::MaterialHandle{0},
                                mgfx::MaterialHandle{92}}) {
            resources.bladeAuraMaterial = aura;
            for (bool tracked : {false, true}) {
                const auto calls = submit({0, 1.4f, 2}, tracked);
                const bool local = bindings == 7;
                const bool cylinder = !local && aura != mgfx::kInvalidMaterial;
                const bool glow = cylinder || (local && tracked);
                expect(calls.size() == (glow ? 2u : 1u),
                       "saber glow admission selected the wrong fallback or draw count");
                if (!glow) continue;
                const auto& effect = calls.front();
                expect(effect.translucent && !effect.options.features.shadows &&
                           effect.mesh == (cylinder ? &blade : &ribbon) &&
                           effect.material == (cylinder ? aura : resources.saberGlowMaterial),
                       "saber glow fallback lost its mesh, material, translucency or no-shadow policy");
                if (cylinder) {
                    expect(glm::length(glm::vec3(effect.model * glm::vec4(0, -0.5f, 0, 1)) - saber.base) < 1e-5f &&
                               glm::length(glm::vec3(effect.model * glm::vec4(0, 0.5f, 0, 1)) - saber.tip) < 1e-5f,
                           "fallback cylinder must retain the canonical blade segment");
                }
            }
        }
    }
}

void checkTargetArrivalSubmission(const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetMaterial = 81;
    resources.targetHitMaterial = 82;
    Target target{{0.0f, 1.4f, -2.0f}};
    const auto submit = [&](float arrival, float flash) {
        target.arrival01 = arrival;
        TargetSink sink;
        drawGameplayTarget(sink, resources, &target, flash, 0.0f,
                           PracticeRoundModel{}, BasicDrillModel{}, false,
                           SaberSegment{}, false, SpatialCoachingIntent{}, 0.0f);
        return sink.calls;
    };
    const auto ordinary = submit(0.0f, 0.0f);
    const auto arriving = submit(1.0f, 0.0f);
    expect(ordinary.size() == 1 && arriving.size() == 1,
           "target arrival must reuse the ordinary core draw");
    if (ordinary.size() == 1 && arriving.size() == 1) {
        expect(arriving[0].material == ordinary[0].material &&
                   arriving[0].tint.a == ordinary[0].tint.a &&
                   std::abs(arriving[0].tint.r - ordinary[0].tint.r * 1.2f) < 1e-5f &&
                   std::abs(glm::length(glm::vec3(arriving[0].model[0])) -
                            target.radius * 1.12f) < 1e-5f,
               "arrival must brighten and expand only the existing target core");
    }
    const auto flashing = submit(1.0f, 0.5f);
    const auto plainFlash = submit(0.0f, 0.5f);
    expect(flashing.size() == 1 && plainFlash.size() == 1 &&
               flashing[0].material == resources.targetHitMaterial &&
               flashing[0].tint == plainFlash[0].tint &&
               flashing[0].model == plainFlash[0].model,
           "hit flash must take priority over target arrival");

    std::array<Target, 2> roster{target, target};
    roster[0].position.x = -0.5f;
    roster[1].position.x = 0.5f;
    SessionReadView session{};
    session.practiceTargets = roster;
    for (int arrivingIndex : {0, 1}) {
        roster[0].arrival01 = arrivingIndex == 0 ? 1.0f : 0.0f;
        roster[1].arrival01 = arrivingIndex == 1 ? 1.0f : 0.0f;
        TargetSink sink;
        emitCombatTargetVisuals(sink, resources, session, SpatialCoachingIntent{}, SaberTrail{});
        expect(sink.calls.size() == 2, "target roster must retain one core draw per target");
        if (sink.calls.size() == 2) {
            const auto& arrived = sink.calls[static_cast<std::size_t>(arrivingIndex)];
            const auto& idle = sink.calls[static_cast<std::size_t>(1 - arrivingIndex)];
            expect(std::abs(arrived.tint.r - idle.tint.r * 1.2f) < 1e-5f &&
                       std::abs(glm::length(glm::vec3(arrived.model[0])) -
                                glm::length(glm::vec3(idle.model[0])) * 1.12f) < 1e-5f,
                   "shared roster tint cache must not share per-target arrival emphasis");
        }
    }
}

void checkTargetArrivalGlow(const mgfx::vk::Mesh& sphere,
                            const mgfx::vk::Mesh& glowMesh) {
    using namespace mdojo;
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetGlowMesh = &glowMesh;
    resources.targetMaterial = 81;
    resources.targetHitMaterial = 82;
    resources.targetGlowMaterial = 83;
    resources.castDynamicShadows = false;
    Target target{{0.0f, 1.7f, -2.0f}};
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 2.4f;
    constexpr float floorY = 0.9f;
    const auto submit = [&](float arrival, float flash, bool glowAllowed = true) {
        target.arrival01 = arrival;
        TargetSink sink;
        drawGameplayTarget(sink, resources, &target, flash, 0.0f,
                           PracticeRoundModel{}, BasicDrillModel{}, false,
                           SaberSegment{}, false, SpatialCoachingIntent{}, 0.0f,
                           &tracking, glowAllowed, floorY);
        return sink.calls;
    };
    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        resources.glowShape = shape;
        for (float arrival : {0.0f, 0.5f, 1.0f}) {
            const auto calls = submit(arrival, 0.0f);
            expect(calls.size() == 3, "arrival glow must reuse the existing core and two discs");
            if (calls.size() != 3) continue;
            const float emphasis = arrival * arrival * (3.0f - 2.0f * arrival);
            const float radius = target.radius * (1.0f + 0.12f * emphasis);
            const float outer = radius * room01sGlowShapeParams(shape).targetRadiusScale;
            const auto local = room01sTargetGlowProjection(
                target.position, radius, outer, {0.0f, 2.4f, 0.0f}, shape);
            const auto ground = room01sTargetFloorGroundingProjection(
                target.position, radius, outer, shape, floorY);
            expect(local.visible && ground.visible && calls[1].translucent && calls[2].translucent &&
                       std::abs(calls[1].tint.a - (0.08f + 0.08f * emphasis) * local.opacityScale) < 1e-5f &&
                       std::abs(calls[2].tint.a - (0.26f + 0.04f * emphasis) * ground.opacityScale) < 1e-5f,
                   "arrival envelope must brighten the existing local and ground glow");
        }
        const auto invalid = submit(std::numeric_limits<float>::quiet_NaN(), 0.0f);
        const auto ordinary = submit(0.0f, 0.0f);
        const auto flashing = submit(1.0f, 0.5f);
        const auto plainFlash = submit(0.0f, 0.5f);
        expect(invalid.size() == 3 && ordinary.size() == 3 &&
                   invalid[1].tint == ordinary[1].tint && invalid[2].tint == ordinary[2].tint,
               "invalid arrival must not affect glow");
        expect(flashing.size() == 3 && plainFlash.size() == 3 &&
                   flashing[1].tint == plainFlash[1].tint && flashing[2].tint == plainFlash[2].tint,
               "hit flash must override arrival glow");
        expect(submit(1.0f, 0.0f, false).size() == 1,
               "arrival must not bypass the glow budget");
    }
}

void checkCutTargetGlowFade(const mgfx::vk::Mesh& sphere,
                            const mgfx::vk::Mesh& glowMesh) {
    using namespace mdojo;
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetGlowMesh = &glowMesh;
    resources.targetMaterial = 81;
    resources.targetHitMaterial = 82;
    resources.targetGlowMaterial = 83;
    resources.castDynamicShadows = false;
    Target target{{0.0f, 1.7f, -2.0f}};
    target.alive = false;
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 2.4f;
    constexpr float floorY = 0.9f;
    const auto near = [](float a, float b) { return std::abs(a - b) < 1.0e-5f; };

    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        resources.glowShape = shape;
        for (const float flash : {1.0f, 0.75f, 0.5f, 0.25f, 0.001f}) {
            TargetSink sink;
            expect(drawGameplayTarget(sink, resources, &target, flash, 0.0f,
                       PracticeRoundModel{}, BasicDrillModel{}, false, SaberSegment{}, false,
                       SpatialCoachingIntent{}, 0.0f, &tracking, true, floorY),
                   "cut target must remain visible during its hit flash");
            expect(sink.calls.size() == 3 && !sink.calls[0].translucent &&
                       sink.calls[0].material == resources.targetHitMaterial &&
                       sink.calls[1].translucent && sink.calls[2].translucent,
                   "cut flash must retain its core and two bounded glow draws");

            // Independent expected projection and smoothstep envelope: only
            // alpha changes; radius and material still follow the old policy.
            const float coreRadius = target.radius * (1.0f + 1.5f * (1.0f - flash));
            const float outerRadius = coreRadius * room01sGlowShapeParams(shape).targetRadiusScale;
            const auto local = room01sTargetGlowProjection(target.position, coreRadius, outerRadius,
                                                          {0.0f, 2.4f, 0.0f}, shape);
            const auto ground = room01sTargetFloorGroundingProjection(
                target.position, coreRadius, outerRadius, shape, floorY);
            const float fade = flash * flash * (3.0f - 2.0f * flash);
            expect(local.visible && ground.visible &&
                       near(sink.calls[1].tint.a, 0.24f * local.opacityScale * fade) &&
                       near(sink.calls[2].tint.a, 0.34f * ground.opacityScale * fade),
                   "cut glow must follow the bounded hit-flash fade");
            expect(near(glm::length(glm::vec3(sink.calls[1].model[0])),
                        glm::length(glm::vec3(local.model[0]))) &&
                       near(sink.calls[2].model[3].y, floorY + 0.004f),
                   "hit fade must not change the glow geometry or grounding");
        }
        TargetSink ended;
        expect(!drawGameplayTarget(ended, resources, &target, 0.0f, 0.0f,
                   PracticeRoundModel{}, BasicDrillModel{}, false, SaberSegment{}, false,
                   SpatialCoachingIntent{}, 0.0f, &tracking, true, floorY) && ended.calls.empty(),
               "expired hit flash must not submit a target or glow");

        const auto drawFlash = [&](float flash) {
            TargetSink captured;
            drawGameplayTarget(captured, resources, &target, flash, 0.0f,
                PracticeRoundModel{}, BasicDrillModel{}, false, SaberSegment{}, false,
                SpatialCoachingIntent{}, 0.0f, &tracking, true, floorY);
            return captured.calls;
        };
        const auto full = drawFlash(1.0f);
        const auto overfull = drawFlash(2.0f);
        expect(full.size() == 3 && overfull.size() == full.size(),
               "overfull flash must keep the full hit core and both glow draws");
        if (full.size() == 3 && overfull.size() == 3) {
            for (std::size_t i = 0; i < full.size(); ++i) {
                expect(overfull[i].mesh == full[i].mesh && overfull[i].material == full[i].material &&
                           overfull[i].translucent == full[i].translucent &&
                           overfull[i].tint == full[i].tint && overfull[i].model == full[i].model,
                       "overfull flash must use the same core and glow projection as full flash");
            }
        }

        std::array targets{target, target};
        targets[0].position.x = -0.3f;
        targets[1].position.x = 0.3f;
        targets[0].hitFlash01 = 1.0f;
        targets[1].hitFlash01 = 0.25f;
        SessionReadView session{};
        session.practiceTargets = targets;
        TargetSink roster;
        emitCombatTargetVisuals(roster, resources, session, SpatialCoachingIntent{},
                                SaberTrail{}, &tracking, floorY);
        expect(roster.calls.size() == 6 &&
                   roster.calls[1].translucent && roster.calls[2].translucent &&
                   roster.calls[4].translucent && roster.calls[5].translucent &&
                   roster.calls[4].tint.a < roster.calls[1].tint.a &&
                   roster.calls[5].tint.a < roster.calls[2].tint.a &&
                   targets[0].hitFlash01 == 1.0f && targets[1].hitFlash01 == 0.25f,
               "each cut target must use its own flash life without mutating the roster");

        target.alive = true;
        TargetSink liveFlash;
        drawGameplayTarget(liveFlash, resources, &target, 0.25f, 0.0f,
            PracticeRoundModel{}, BasicDrillModel{}, false, SaberSegment{}, false,
            SpatialCoachingIntent{}, 0.0f, &tracking, true, floorY);
        const float liveRadius = target.radius * room01sGlowShapeParams(shape).targetRadiusScale;
        const auto liveLocal = room01sTargetGlowProjection(
            target.position, target.radius, liveRadius, {0.0f, 2.4f, 0.0f}, shape);
        expect(liveFlash.calls.size() == 3 &&
                   near(liveFlash.calls[1].tint.a, 0.24f * liveLocal.opacityScale),
               "an alive flashing target must retain its existing glow policy");
        target.alive = false;
    }
}

void checkTargetGroundingPlacement(const mgfx::vk::Mesh& sphere,
                                   const mgfx::vk::Mesh& glowMesh) {
    using namespace mdojo;
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetGlowMesh = &glowMesh;
    resources.targetMaterial = 81;
    resources.targetHitMaterial = 82;
    resources.targetGlowMaterial = 83;
    resources.castDynamicShadows = false;
    const glm::vec3 authoredTarget(0.3f, 1.4f, -2.0f);
    const glm::vec3 authoredFloor(0.0f, kDojoDeckY, 0.0f);
    const auto near = [](float a, float b) { return std::abs(a - b) < 1.0e-5f; };

    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        resources.glowShape = shape;
        float baselineRadius = 0.0f;
        float baselineOpacity = 0.0f;
        for (const auto& placement : std::array{
                 glm::vec4(0.0f, 0.0f, 0.0f, 0.0f),
                 glm::vec4(2.0f, 0.8f, -1.0f, 0.9f),
                 glm::vec4(-1.0f, -0.7f, 3.0f, -1.1f)}) {
            TrackingFrame tracking{};
            tracking.headsetTracked = 1;
            tracking.headsetPose.position[0] = placement.x;
            tracking.headsetPose.position[1] = BasicEncounterLayout::kAuthoredHead.y + placement.y;
            tracking.headsetPose.position[2] = placement.z;
            tracking.headsetPose.orientation[1] = std::sin(placement.w * 0.5f);
            tracking.headsetPose.orientation[3] = std::cos(placement.w * 0.5f);
            BasicEncounterFrame frame;
            expect(frame.acquire(tracking), "grounding fixture could not acquire encounter frame");
            const float floorY = room01sTargetFloorWorldY(frame.worldFromAuthored());
            const float expectedFloorY = frame.toWorld(authoredFloor).y;
            expect(near(floorY, expectedFloorY), "world floor must follow the encounter frame");

            Target target{frame.toWorld(authoredTarget)};
            TargetSink sink;
            expect(drawGameplayTarget(sink, resources, &target, 0.0f, 0.0f,
                       PracticeRoundModel{}, BasicDrillModel{}, false, SaberSegment{}, false,
                       SpatialCoachingIntent{}, 0.0f, &tracking, true, floorY),
                   "translated target must remain visible");
            expect(sink.calls.size() == 3 && !sink.calls[0].translucent &&
                       sink.calls[0].material == resources.targetMaterial &&
                       sink.calls[2].translucent && sink.calls[2].material == resources.targetGlowMaterial,
                   "grounding must follow the opaque target and local glow");
            const auto& ground = sink.calls[2];
            expect(near(ground.model[3].x, target.position.x) &&
                       near(ground.model[3].y, expectedFloorY + 0.004f) &&
                       near(ground.model[3].z, target.position.z),
                   "submitted grounding disc must follow the translated room floor");
            const float radius = glm::length(glm::vec3(ground.model[0]));
            if (baselineRadius == 0.0f) {
                baselineRadius = radius;
                baselineOpacity = ground.tint.a;
            } else {
                expect(near(radius, baselineRadius) && near(ground.tint.a, baselineOpacity),
                       "yaw and translation must preserve grounding radius and opacity");
            }

            for (float rejectedFloor : {target.position.y + 1.0f,
                                        std::numeric_limits<float>::quiet_NaN(),
                                        std::numeric_limits<float>::infinity(),
                                        -std::numeric_limits<float>::infinity()}) {
                TargetSink rejected;
                drawGameplayTarget(rejected, resources, &target, 0.0f, 0.0f,
                    PracticeRoundModel{}, BasicDrillModel{}, false, SaberSegment{}, false,
                    SpatialCoachingIntent{}, 0.0f, &tracking, true, rejectedFloor);
                expect(rejected.calls.size() == 2 && !rejected.calls[0].translucent &&
                           rejected.calls[0].material == resources.targetMaterial,
                       "invalid floor must suppress only grounding, not the opaque target");
            }
        }
    }
}

void checkTargetPresentation(const mgfx::vk::Mesh& sphere, const mgfx::vk::Mesh& glowMesh) {
    using namespace mdojo;
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetMaterial = 81;
    resources.targetHitMaterial = 82;
    resources.targetGlowMaterial = 83;
    resources.castDynamicShadows = false;
    Target target{{0.0f, 1.4f, -2.0f}};
    const SaberSegment saber{{-0.3f, 1.4f, -2.0f}, {0.3f, 1.4f, -2.0f}};
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 1.6f;
    PracticeRoundModel round{};
    BasicDrillModel drill{};
    SpatialCoachingIntent coaching{};

    const auto run = [&](float motion, float flash, bool saberValid,
                         const TrackingFrame* viewer, bool allowGlow) {
        const auto targetBefore = target;
        const auto trackingBefore = tracking;
        TargetSink sink;
        const bool visible = drawGameplayTarget(sink, resources, &target, flash, 0.0f,
            round, drill, false, saber, saberValid, coaching, motion, viewer, allowGlow);
        expect(target.position == targetBefore.position && target.radius == targetBefore.radius &&
                   target.alive == targetBefore.alive && target.hitFlash01 == targetBefore.hitFlash01 &&
                   tracking.headsetTracked == trackingBefore.headsetTracked &&
                   tracking.headsetPose.position[1] == trackingBefore.headsetPose.position[1] &&
                   saber.base == glm::vec3(-0.3f, 1.4f, -2.0f) &&
                   saber.tip == glm::vec3(0.3f, 1.4f, -2.0f),
               "target drawing changed gameplay or tracking inputs");
        for (const auto& call : sink.calls) {
            expect(call.material != mgfx::kInvalidMaterial &&
                       finiteSaberMatrix(call.model) && std::isfinite(call.tint.x) &&
                       std::isfinite(call.tint.y) && std::isfinite(call.tint.z) &&
                       std::isfinite(call.tint.w), "target draw must use valid materials and remain finite");
        }
        return std::pair{visible, sink.calls};
    };
    const auto equivalent = [](const std::vector<TargetSink::Call>& a,
                               const std::vector<TargetSink::Call>& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].mesh != b[i].mesh || a[i].material != b[i].material ||
                a[i].translucent != b[i].translucent ||
                a[i].options.features.shadows != b[i].options.features.shadows ||
                glm::length(a[i].tint - b[i].tint) > 1e-6f) return false;
            for (int column = 0; column < 4; ++column)
                if (glm::length(a[i].model[column] - b[i].model[column]) > 1e-6f)
                    return false;
        }
        return true;
    };

    // Test both the opaque fallback and the Room01s translucent paths. The
    // expected draw count makes the clamp checks exercise the optional effect.
    for (bool localGlow : {false, true}) {
        resources.targetGlowMesh = localGlow ? &glowMesh : nullptr;
        const auto [visible, neutral] = run(0.0f, 0.0f, true, &tracking, true);
        expect(visible && neutral.size() == (localGlow ? 3u : 2u),
               "target core and optional glow draws must be admitted");
        const std::size_t coreIndex = localGlow ? 0u : 1u;
        expect(neutral[coreIndex].mesh == &sphere &&
                   neutral[coreIndex].material == resources.targetMaterial &&
                   !neutral[coreIndex].translucent && !neutral[coreIndex].options.features.shadows,
               "target core mesh, material, order or shadow policy changed");
        if (localGlow) {
            for (std::size_t i : {1u, 2u})
                expect(neutral[i].mesh == &glowMesh &&
                           neutral[i].material == resources.targetGlowMaterial &&
                           neutral[i].translucent && !neutral[i].options.features.shadows,
                       "local target glow must follow the core with no shadows");
        } else {
            expect(neutral[0].material == resources.targetHitMaterial && !neutral[0].translucent,
                   "opaque proximity halo must precede the target core");
        }
        for (float invalid : {std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity(),
                              -std::numeric_limits<float>::infinity(), -1.0f})
            expect(equivalent(neutral, run(invalid, 0.0f, true, &tracking, true).second),
                   "invalid or negative motion must equal neutral target presentation");
        const auto maximum = run(1.0f, 0.0f, true, &tracking, true).second;
        expect(equivalent(maximum, run(2.0f, 0.0f, true, &tracking, true).second),
               "motion above one must clamp to one");
        expect(!equivalent(neutral, maximum),
               "fixture must actually exercise the motion-dependent visual");
    }
    const auto neutralHalo = targetProximityHaloModel(target, 0.0f, 0.0f);
    const auto fullHalo = targetProximityHaloModel(target, 1.0f, 0.0f);
    for (float value : {std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::infinity(),
                        -std::numeric_limits<float>::infinity(), -1.0f}) {
        const auto actual = targetProximityHaloModel(target, value, 0.0f);
        for (int column = 0; column < 4; ++column)
            expect(glm::length(actual[column] - neutralHalo[column]) < 1e-6f,
                   "invalid halo proximity must use neutral proximity");
    }
    const auto clampedHalo = targetProximityHaloModel(target, 2.0f, 0.0f);
    for (int column = 0; column < 4; ++column)
        expect(glm::length(clampedHalo[column] - fullHalo[column]) < 1e-6f,
               "halo proximity above one must clamp to one");

    // Pair the optional mesh with sentinel, zero and nonzero handles; exercise
    // flash, proximity and both local-glow gates independently of that pair.
    expect(targetSaberProximity01(target, saber, true) > 0.0f,
           "target fixture must exercise the proximity fallback");
    for (bool hasMesh : {false, true}) {
        resources.targetGlowMesh = hasMesh ? &glowMesh : nullptr;
        for (const auto material : {mgfx::kInvalidMaterial, mgfx::MaterialHandle{0},
                                    mgfx::MaterialHandle{83}}) {
            resources.targetGlowMaterial = material;
            for (bool flashing : {false, true}) {
                for (bool nearSaber : {false, true}) {
                    for (bool tracked : {false, true}) {
                        tracking.headsetTracked = tracked ? 1 : 0;
                        for (bool allow : {false, true}) {
                            const auto [visible, calls] = run(
                                0.0f, flashing ? 0.5f : 0.0f, nearSaber, &tracking, allow);
                            const bool available = hasMesh && material != mgfx::kInvalidMaterial;
                            const bool halo = !available && !flashing && nearSaber;
                            const bool local = available && tracked && allow;
                            expect(visible && calls.size() == 1u + (halo ? 1u : 0u) + (local ? 2u : 0u),
                                   "target glow admission selected the wrong fallback or draw count");
                            const std::size_t core = halo ? 1u : 0u;
                            expect(calls[core].mesh == &sphere && !calls[core].translucent &&
                                       calls[core].material == (flashing ? resources.targetHitMaterial
                                                                        : resources.targetMaterial) &&
                                       !calls[core].options.features.shadows,
                                   "target fallback must preserve the opaque core and flash material");
                            if (halo) {
                                expect(calls[0].mesh == &sphere && !calls[0].translucent &&
                                           calls[0].material == resources.targetHitMaterial &&
                                           !calls[0].options.features.shadows,
                                       "partial target glow must preserve the opaque proximity halo");
                            }
                            if (local) {
                                for (std::size_t i : {1u, 2u}) {
                                    expect(calls[i].mesh == &glowMesh && calls[i].translucent &&
                                               calls[i].material == material &&
                                               !calls[i].options.features.shadows,
                                           "local target glow must retain its material and no-shadow policy");
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    tracking.headsetTracked = 1;
    resources.targetGlowMaterial = 83;

    resources.targetGlowMesh = &glowMesh;
    const auto coreOnly = [&](float flash, bool saberValid, const TrackingFrame* viewer, bool allow) {
        const auto [visible, calls] = run(0.0f, flash, saberValid, viewer, allow);
        expect(visible && calls.size() == 1 && calls[0].mesh == &sphere && !calls[0].translucent,
               "unavailable local glow must retain the target core");
        return calls[0];
    };
    coreOnly(0.0f, true, nullptr, true);
    tracking.headsetTracked = 0;
    coreOnly(0.0f, true, &tracking, true);
    tracking.headsetTracked = 1;
    coreOnly(0.0f, true, &tracking, false);
    const auto flashed = coreOnly(0.5f, true, &tracking, false);
    expect(flashed.material == resources.targetHitMaterial, "flash must select hit material");
    const auto flashWithGlow = run(0.0f, 0.5f, true, &tracking, true);
    expect(flashWithGlow.first && flashWithGlow.second.size() == 3 &&
               flashWithGlow.second[0].material == resources.targetHitMaterial,
           "flash must keep the hit core and eligible local glow");
    const auto noSaber = run(0.0f, 0.0f, false, &tracking, true);
    expect(noSaber.first && !noSaber.second.empty() &&
               noSaber.second[0].material == resources.targetMaterial,
           "untracked saber must not hide the core target");
    target.alive = false;
    expect(!run(0.0f, 0.0f, true, &tracking, true).first &&
               run(0.0f, 0.0f, true, &tracking, true).second.empty(),
           "hidden target must not emit visuals");
    target.alive = true;
    resources.sphereMesh = nullptr;
    expect(!run(0.0f, 0.0f, true, &tracking, true).first &&
               run(0.0f, 0.0f, true, &tracking, true).second.empty(),
           "missing core mesh must reject the complete target draw");
    resources.sphereMesh = &sphere;
    TargetSink missingTarget;
    expect(!drawGameplayTarget(missingTarget, resources, nullptr, 0.0f, 0.0f,
                               round, drill, false, saber, true, coaching, 0.0f, &tracking) &&
               missingTarget.calls.empty(), "missing target must submit nothing");

    // Exercise slot admission through the real multi-target wrapper: the
    // hidden prefix must not take a slot from either visible target.
    std::array<Target, 4> targets{Target{{-1.0f, 1.4f, -2.0f}},
                                  Target{{-0.5f, 1.4f, -2.0f}},
                                  Target{{0.5f, 1.4f, -2.0f}},
                                  Target{{1.0f, 1.4f, -2.0f}}};
    targets[0].alive = false;
    SessionReadView session{};
    session.practiceTargets = targets;
    session.saber = saber;
    session.saberValid = true;
    TargetSink sink;
    SaberTrail trail;
    emitCombatTargetVisuals(sink, resources, session, coaching, trail, &tracking);
    expect(sink.calls.size() == 7, "two visible targets must receive bounded glow slots");
    const std::array<bool, 7> translucent{false, true, true, false, true, true, false};
    const std::array<float, 7> positions{-0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f, 1.0f};
    for (std::size_t i = 0; i < sink.calls.size(); ++i) {
        expect(sink.calls[i].translucent == translucent[i] &&
                   std::abs(sink.calls[i].model[3].x - positions[i]) < 1e-6f &&
                   sink.calls[i].material == (translucent[i] ? resources.targetGlowMaterial
                                                             : resources.targetMaterial),
               "target glow slots, target order or materials changed");
    }

    // Even after the two local-glow slots are exhausted, an incomplete glow
    // pair retains the opaque proximity fallback for every visible target.
    auto closeTargets = targets;
    for (std::size_t i = 1; i < closeTargets.size(); ++i)
        closeTargets[i].position.x = (static_cast<float>(i) - 2.0f) * 0.1f;
    session.practiceTargets = closeTargets;
    resources.targetGlowMaterial = mgfx::kInvalidMaterial;
    sink.calls.clear();
    emitCombatTargetVisuals(sink, resources, session, coaching, trail, &tracking);
    expect(sink.calls.size() == 6,
           "partial glow pair must preserve proximity halos for all visible roster entries");
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& halo = sink.calls[2 * i];
        const auto& core = sink.calls[2 * i + 1];
        expect(halo.mesh == &sphere && !halo.translucent &&
                   halo.material == resources.targetHitMaterial && !halo.options.features.shadows &&
                   core.mesh == &sphere && !core.translucent &&
                   core.material == resources.targetMaterial && !core.options.features.shadows &&
                   std::abs(halo.model[3].x - closeTargets[i + 1].position.x) < 1e-6f &&
                   std::abs(core.model[3].x - closeTargets[i + 1].position.x) < 1e-6f,
               "partial target glow roster must retain halo/core ordering and target identity");
    }
    resources.targetGlowMaterial = 83;

    // The same completed Mixed objective drives both the target core and its
    // existing local glow. Compare against otherwise identical progress with
    // the defense goal still open; no geometry or draw count may change.
    session.practiceTargets = std::span<const Target>(&targets[1], 1);
    session.basicDrill.available = true;
    session.basicDrill.phase = BasicDrillPhase::Mixed;
    session.basicDrill.targetHitGoal = 3;
    session.basicDrill.targetHits = 1;
    session.basicDrill.defenseGoal = 2;
    session.basicDrill.defenses = 1;
    sink.calls.clear();
    emitCombatTargetVisuals(sink, resources, session, coaching, trail, &tracking);
    const auto ordinary = sink.calls;
    session.basicDrill.defenses = 2;
    sink.calls.clear();
    emitCombatTargetVisuals(sink, resources, session, coaching, trail, &tracking);
    const auto reach = sink.calls;
    expect(ordinary.size() == 3 && reach.size() == 3 &&
               reach[0].tint.b > ordinary[0].tint.b &&
               reach[1].tint.b > ordinary[1].tint.b &&
               reach[2].tint.b > ordinary[2].tint.b,
           "remaining Mixed reach must tint the core and both existing glow draws");
    for (std::size_t i = 0; i < reach.size(); ++i) {
        expect(reach[i].mesh == ordinary[i].mesh && reach[i].material == ordinary[i].material &&
                   reach[i].translucent == ordinary[i].translucent &&
                   reach[i].tint.a == ordinary[i].tint.a,
               "mixed reach cue must not alter submission identity or opacity");
        for (int column = 0; column < 4; ++column)
            expect(glm::length(reach[i].model[column] - ordinary[i].model[column]) < 1e-6f,
                   "mixed reach cue must not alter target geometry");
    }
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    sink.calls.clear();
    emitCombatTargetVisuals(sink, resources, session, coaching, trail, &tracking);
    expect(equivalent(sink.calls, ordinary), "research exercises must suppress default Mixed reach tint");
    expect(session.basicDrill.targetHits == 1 && session.basicDrill.defenses == 2 &&
               session.basicDrill.targetHitGoal == 3 && session.basicDrill.defenseGoal == 2,
           "mixed reach presentation must not change drill credits");

    // Final reach-credit tint passes through the same production emitter to
    // the core and both local glows without changing geometry or opacity.
    BasicDrillModel finalCredit{};
    finalCredit.available = true;
    finalCredit.phase = BasicDrillPhase::Reach;
    finalCredit.targetHitGoal = 5;
    finalCredit.targetHits = 4;
    const auto drawFinal = [&](bool allowGuidance) {
        TargetSink captured;
        expect(drawGameplayTarget(captured, resources, &target, 0.0f, 0.0f,
                                  round, finalCredit, allowGuidance, saber, true,
                                  coaching, 0.0f, &tracking),
               "final-credit target must remain visible");
        return captured.calls;
    };
    const auto plainCredit = drawFinal(false);
    const auto highlightedCredit = drawFinal(true);
    expect(plainCredit.size() == 3 && highlightedCredit.size() == 3,
           "final-credit cue must reuse existing target/glow submissions");
    for (std::size_t i = 0; i < plainCredit.size(); ++i) {
        expect(highlightedCredit[i].tint.g > plainCredit[i].tint.g &&
                   highlightedCredit[i].tint.a == plainCredit[i].tint.a &&
                   highlightedCredit[i].mesh == plainCredit[i].mesh &&
                   highlightedCredit[i].material == plainCredit[i].material &&
                   highlightedCredit[i].translucent == plainCredit[i].translucent,
               "final-credit tint must preserve target/glow identity and opacity");
        for (int column = 0; column < 4; ++column)
            expect(glm::length(highlightedCredit[i].model[column] - plainCredit[i].model[column]) < 1e-6f,
                   "final-credit tint must not alter target geometry");
    }
    expect(finalCredit.targetHits == 4 && finalCredit.targetHitGoal == 5,
           "final-credit presentation must not mutate curriculum progress");

    // Compare the frame-local two-color cache with independent per-target
    // projections, including hidden and flashing targets in one roster.
    targets[0].alive = false;
    targets[1].hitFlash01 = 0.5f;
    targets[2].hitFlash01 = 0.0f;
    targets[3].hitFlash01 = std::numeric_limits<float>::quiet_NaN();
    session.practiceTargets = targets;
    session.basicTraining = {};
    session.basicDrill = finalCredit;
    const auto checkRosterParity = [&](const SessionReadView& view,
                                       const SpatialCoachingIntent& intent,
                                       const TrackingFrame* viewer) {
        TargetSink cached;
        emitCombatTargetVisuals(cached, resources, view, intent, trail, viewer);
        TargetSink uncached;
        std::size_t glowSlots = 0;
        for (const Target& entry : view.practiceTargets) {
            const bool allowGlow = glowSlots < kRoom01sTargetGlowLimit;
            const float flash = view.practiceTargets.size() == 1
                ? view.targetFlash01 : entry.hitFlash01;
            if (drawGameplayTarget(uncached, resources, &entry, flash,
                                   view.targetGuidancePhase01, view.practiceRound,
                                   view.basicDrill, mixedDrillGuidanceAllowed(view.basicTraining),
                                   view.saber, view.saberValid, intent,
                                   saberTrailLatestMotion01(trail), viewer, allowGlow) && allowGlow)
                ++glowSlots;
        }
        expect(equivalent(cached.calls, uncached.calls),
               "frame-local target tint cache changed uncached draw submissions");
    };
    checkRosterParity(session, coaching, &tracking);
    session.basicDrill.phase = BasicDrillPhase::Mixed;
    session.basicDrill.defenseGoal = 2;
    session.basicDrill.defenses = 2;
    checkRosterParity(session, coaching, &tracking);
    session.basicDrill.defenses = 1;
    checkRosterParity(session, coaching, &tracking);
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    checkRosterParity(session, coaching, &tracking);
    coaching.cue = SpatialCoachingCue::TargetReach;
    coaching.prompt = MovementPromptId::ReachOverhead;
    checkRosterParity(session, coaching, &tracking);
    resources.targetGlowMesh = nullptr;
    checkRosterParity(session, coaching, &tracking);
    resources.targetGlowMesh = &glowMesh;
    session.practiceTargets = std::span<const Target>(&targets[2], 1);
    session.targetFlash01 = 0.5f;
    checkRosterParity(session, coaching, &tracking);
    checkRosterParity(session, coaching, nullptr);

    TargetPresentationTintCache lazyTint(round, finalCredit, true, coaching);
    Target hidden = target;
    hidden.alive = false;
    TargetSink lazySink;
    expect(!drawGameplayTargetWithTintCache(lazySink, resources, &hidden, 0.0f, 0.0f,
                                            lazyTint, saber, true, 0.0f, &tracking) &&
               !lazyTint.ordinary && !lazyTint.flashing,
           "hidden targets must not populate the frame-local tint cache");
    expect(drawGameplayTargetWithTintCache(lazySink, resources, &target, 0.0f, 0.0f,
                                           lazyTint, saber, true, 0.0f, &tracking) &&
               lazyTint.ordinary && !lazyTint.flashing,
           "ordinary target must populate only the ordinary tint");
    expect(drawGameplayTargetWithTintCache(lazySink, resources, &target, 0.5f, 0.0f,
                                           lazyTint, saber, true, 0.0f, &tracking) &&
               lazyTint.ordinary && lazyTint.flashing,
           "flashing target must resolve its distinct tint on demand");
}

void checkWellnessStationDispatch(QueueSink& sink, const mgfx::vk::Mesh& sphere) {
    using namespace mdojo;
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &sphere;
    resources.targetHitMaterial = 71;
    SessionReadView session{};
    session.reachFocus.valid = true;
    session.reachFocus.head = {0.0f, 1.6f, 0.0f};
    session.reachFocus.direction = {0.0f, 0.0f, -1.0f};
    session.reachFocus.confidence = 1.0f;
    TrackingFrame tracking{};
    tracking.headsetTracked = tracking.leftControllerTracked = tracking.rightControllerTracked = 1;
    tracking.headsetPose.position[1] = 1.6f;
    tracking.leftControllerPose.position[0] = -0.3f;
    tracking.leftControllerPose.position[1] = 1.1f;
    tracking.leftControllerPose.position[2] = -0.4f;
    tracking.rightControllerPose.position[1] = 1.6f;
    tracking.rightControllerPose.position[2] = -0.4f;
    SpatialCoachingIntent coaching{};
    coaching.strength01 = 0.75f;
    coaching.prompt = MovementPromptId::OffHandPassive;

    const auto check = [&](bool visible, const glm::mat4& expectedModel,
                           const glm::vec4& expectedTint) {
        const auto beforeTracking = tracking;
        const auto beforeHint = session.reachFocus;
        const auto beforeCoaching = coaching;
        sink.queue.resetPerFrame(0);
        emitWellnessStationVisuals(sink, resources, session, coaching, tracking);
        const auto items = sink.queue.items();
        expect(items.size() == (visible ? 1u : 0u),
               "wellness dispatch emitted the wrong number of stations");
        if (visible) {
            const auto& item = items.front();
            expect(item.mesh == &sphere && item.material == resources.targetHitMaterial &&
                       item.instanceCount == 1 && !item.translucent &&
                       (item.featureFlags & mgfx::pbr::kFeatureFlagNoShadows) != 0 &&
                       finiteSaberMatrix(item.groupModel),
                   "wellness station lost mesh, material or draw policy");
            for (int column = 0; column < 4; ++column)
                expect(glm::length(item.groupModel[column] - expectedModel[column]) < 1e-6f,
                       "wellness station transform differs from its selected projector");
            expect(glm::length(item.baseColorTint - expectedTint) < 1e-6f,
                   "wellness station tint differs from its selected projector");
        }
        const auto sameFloat = [](float a, float b) {
            return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
        };
        const auto samePose = [&](const TrackingPose& a, const TrackingPose& b) {
            for (int i = 0; i < 3; ++i)
                if (!sameFloat(a.position[i], b.position[i])) return false;
            for (int i = 0; i < 4; ++i)
                if (!sameFloat(a.orientation[i], b.orientation[i])) return false;
            return true;
        };
        expect(samePose(tracking.headsetPose, beforeTracking.headsetPose) &&
                   samePose(tracking.leftControllerPose, beforeTracking.leftControllerPose) &&
                   samePose(tracking.rightControllerPose, beforeTracking.rightControllerPose) &&
                   tracking.headsetTracked == beforeTracking.headsetTracked &&
                   tracking.leftControllerTracked == beforeTracking.leftControllerTracked &&
                   tracking.rightControllerTracked == beforeTracking.rightControllerTracked &&
                   session.reachFocus.valid == beforeHint.valid &&
                   sameFloat(session.reachFocus.confidence, beforeHint.confidence) &&
                   coaching.cue == beforeCoaching.cue && coaching.prompt == beforeCoaching.prompt &&
                   sameFloat(coaching.strength01, beforeCoaching.strength01),
               "wellness dispatch changed its input facts");
        for (int i = 0; i < 3; ++i)
            expect(sameFloat(session.reachFocus.head[i], beforeHint.head[i]) &&
                       sameFloat(session.reachFocus.direction[i], beforeHint.direction[i]),
                   "wellness dispatch changed the reach hint");
    };

    coaching.cue = SpatialCoachingCue::OffHandGuard;
    const auto guard = offHandGuardBeaconState(tracking);
    expect(guard.visible, "guard fixture must be visible");
    check(true, guard.model, guard.tint);
    coaching.cue = SpatialCoachingCue::OffHandMotion;
    const auto motion = offHandMotionBeaconState(tracking);
    expect(motion.visible, "motion fixture must be visible");
    check(true, motion.model, motion.tint);
    coaching.cue = SpatialCoachingCue::ReachFocus;
    const auto reach = reachFocusBeaconState(session.reachFocus, tracking);
    expect(reach.visible, "reach fixture must be visible");
    check(true, reach.model, reach.tint);

    for (const auto cue : {SpatialCoachingCue::None, SpatialCoachingCue::TargetReach,
                           SpatialCoachingCue::SmoothArc}) {
        coaching.cue = cue;
        check(false, {}, {});
    }
    for (const auto cue : {SpatialCoachingCue::OffHandGuard, SpatialCoachingCue::OffHandMotion,
                           SpatialCoachingCue::ReachFocus}) {
        coaching.cue = cue;
        resources.sphereMesh = nullptr;
        check(false, {}, {});
        resources.sphereMesh = &sphere;
    }
    coaching.cue = SpatialCoachingCue::OffHandGuard;
    tracking.headsetTracked = 0;
    check(false, {}, {});
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[0] = std::numeric_limits<float>::infinity();
    check(false, {}, {});
    tracking.headsetPose.position[0] = 0.0f;
    coaching.cue = SpatialCoachingCue::OffHandMotion;
    tracking.leftControllerTracked = 0;
    check(false, {}, {});
    tracking.leftControllerTracked = 1;
    tracking.leftControllerPose.position[0] = std::numeric_limits<float>::quiet_NaN();
    check(false, {}, {});
    tracking.leftControllerPose.position[0] = -0.3f;
    coaching.cue = SpatialCoachingCue::ReachFocus;
    tracking.rightControllerTracked = 0;
    check(false, {}, {});
    tracking.rightControllerTracked = 1;
    session.reachFocus.direction.x = std::numeric_limits<float>::infinity();
    check(false, {}, {});
}
bool checkTargetGlowSlots() {
    using mdojo::Target;
    Target invalid;
    invalid.position.x = std::numeric_limits<float>::quiet_NaN();
    Target invisible;
    invisible.alive = false;
    const Target first{{-1.0f, 1.2f, -2.0f}};
    const Target second{{1.0f, 1.2f, -2.0f}};
    const Target third{{2.0f, 1.2f, -2.0f}};

    const auto decisions = [](std::span<const Target> targets, bool hasSphere) {
        std::vector<std::pair<bool, bool>> result;
        mdojo::forEachCombatTargetGlowSlot(targets, [&](const Target& target, bool allowed) {
            // Match drawGameplayTarget's real state projection; the callback
            // represents its return value when the sphere resource is missing.
            const bool admitted = hasSphere &&
                mdojo::targetDrawState(target, target.hitFlash01).visible;
            result.emplace_back(admitted, allowed);
            return admitted;
        });
        return result;
    };
    const std::array mixed{invalid, invisible, first, second, third};
    if (decisions(mixed, true) != std::vector<std::pair<bool, bool>>{
            {false, true}, {false, true}, {true, true}, {true, true}, {true, false}}) {
        std::cerr << "rejected targets must not consume the two glow slots\n";
        return false;
    }
    const std::array ordinary{first, second, third};
    if (decisions(ordinary, true) != std::vector<std::pair<bool, bool>>{
            {true, true}, {true, true}, {true, false}}) {
        std::cerr << "glow slots must remain bounded and follow input order\n";
        return false;
    }
    if (decisions(ordinary, false) != std::vector<std::pair<bool, bool>>{
            {false, true}, {false, true}, {false, true}}) {
        std::cerr << "rejected missing-sphere targets must not spend slots\n";
        return false;
    }
    return true;
}
}

int main() {
    try {
        using namespace mdojo;
        mgfx::vk::Context::CreateInfo info;
        info.appName = "BoltSubmissionContract";
        info.nativeSurfaceMode = mgfx::vk::NativeSurfaceMode::None;
        mgfx::vk::Context context(info);
        std::array<mgfx::vk::Vertex, 3> vertices{};
        vertices[0].position = {-1, 0, 0};
        vertices[1].position = {1, 0, 0};
        vertices[2].position = {0, 1, 0};
        const std::array<std::uint32_t, 3> indices{0, 1, 2};
        mgfx::vk::Mesh sphere(context, vertices.data(), vertices.size(),
                              indices.data(), indices.size());
        mgfx::vk::Mesh blade(context, vertices.data(), vertices.size(),
                             indices.data(), indices.size());
        mgfx::DrawQueue queue(context, 1, 128, nullptr, nullptr, 128);
        QueueSink sink{queue, {}, {}};
        expect(checkTargetGlowSlots(), "target glow slot admission failed");
        checkGameplayResourceSlices(blade, sphere);
        checkGlowVisualIdentity(blade, sphere);
        DojoCombatDrawResources resources{};
        resources.boltMaterial = 7;
        for (std::size_t i = 0; i < resources.returnedBoltMaterials.size(); ++i)
            resources.returnedBoltMaterials[i] = static_cast<mgfx::MaterialHandle>(20 + i);

        Bolt bolt{};
        bolt.active = true;
        bolt.position = {0.3f, 1.4f, -2.0f};
        bolt.velocity = {0.0f, 0.0f, 5.0f};
        for (bool returned : {false, true}) {
            bolt.deflected = returned;
            bolt.kineticEnergyJ = 0.1875f;
            bolt.kineticEnergyValid = true;
            const auto state = boltDrawState(bolt.position, bolt.velocity, returned,
                                             bolt.kineticEnergyJ, bolt.kineticEnergyValid);
            const auto tracer = boltTracerDrawState(bolt.position, state);
            const auto material = returned
                ? resources.returnedBoltMaterials[boltEnergyMaterialIndex(state.energyBand)]
                : resources.boltMaterial;
            for (unsigned mask = 0; mask < 4; ++mask) {
                queue.resetPerFrame(0);
                sink.instances.clear();
                resources.sphereMesh = (mask & 1) ? &sphere : nullptr;
                resources.bladeMesh = (mask & 2) ? &blade : nullptr;
                emitBlasterBoltVisuals(sink, resources, std::span<const Bolt>(&bolt, 1));
                const auto items = queue.items();
                expect(items.size() == static_cast<std::size_t>((mask & 1 ? 1 : 0) +
                                                                (mask & 2 ? 1 : 0)),
                       "mesh availability produced the wrong number of submissions");
                expect(sink.instances.size() == items.size(), "unexpected instance count");
                for (std::size_t i = 0; i < items.size(); ++i) {
                    const auto& item = items[i];
                    expect(item.instanceCount == 1 && item.material == material &&
                           (item.featureFlags & mgfx::pbr::kFeatureFlagNoShadows) != 0 &&
                           finiteSaberMatrix(sink.instances[i].model),
                           "bolt submission lost material, transform, count or no-shadow policy");
                    if (item.mesh == &sphere) {
                        expect(encloses(item.bounds, bolt.position, state.headRadiusM),
                               "head bounds do not enclose the head");
                    } else {
                        expect(item.mesh == &blade && tracer.visible &&
                               encloses(item.bounds, tracer.segment.base, state.tracerRadiusM) &&
                               encloses(item.bounds, tracer.segment.tip, state.tracerRadiusM),
                               "tracer bounds do not enclose its endpoints");
                    }
                }
            }
        }

        resources.sphereMesh = &sphere;
        resources.bladeMesh = &blade;
        // Exercise every lazy material bucket in one frame. Each bucket keeps
        // its own tracer/head order and all instance defaults remain intact.
        std::array<Bolt, 6> spectrum{};
        constexpr std::array<float, 6> energies{0.0f, 0.0f, 0.0f, 0.125f, 0.25f, 1.0f};
        for (std::size_t i = 0; i < spectrum.size(); ++i) {
            spectrum[i].active = true;
            spectrum[i].deflected = i != 0;
            spectrum[i].kineticEnergyValid = i != 1;
            spectrum[i].kineticEnergyJ = energies[i];
            spectrum[i].position = {static_cast<float>(i), 1.4f, -2.0f};
            spectrum[i].velocity = {0.0f, 0.0f, 5.0f};
        }
        queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitBlasterBoltVisuals(sink, resources, spectrum);
        expect(queue.items().size() == 12 && sink.instances.size() == 12 &&
                   sink.batchSizes.size() == 12,
               "all six bolt palettes must submit one tracer and one head batch");
        for (std::size_t bucket = 0; bucket < spectrum.size(); ++bucket) {
            const auto material = bucket == 0 ? resources.boltMaterial
                                              : resources.returnedBoltMaterials[bucket - 1];
            for (std::size_t part = 0; part < 2; ++part) {
                const auto index = 2 * bucket + part;
                expect(queue.items()[index].material == material &&
                           queue.items()[index].mesh == (part == 0 ? &blade : &sphere) &&
                           queue.items()[index].instanceCount == 1 &&
                           sink.batchSizes[index] == 1 &&
                           sink.instances[index].pbrOverride == glm::vec4(-1, -1, 0, 0) &&
                           sink.instances[index].velocity == glm::vec4(0),
                       "lazy bolt bucket changed material, order or instance defaults");
            }
        }
        // Public spans can exceed the arena roster: the existing per-item
        // fallback must still handle the thirteenth same-material bolt.
        std::array<Bolt, CombatArena::kMaxBolts + 1> overfull{};
        for (std::size_t i = 0; i < overfull.size(); ++i) {
            overfull[i].active = true;
            overfull[i].position = {static_cast<float>(i), 1.4f, -2.0f};
            overfull[i].velocity = {0.0f, 0.0f, 5.0f};
        }
        queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitBlasterBoltVisuals(sink, resources, overfull);
        expect(queue.items().size() == 4 && sink.instances.size() == 2 * CombatArena::kMaxBolts &&
                   sink.batchSizes.size() == 2 &&
                   sink.batchSizes[0] == CombatArena::kMaxBolts &&
                   sink.batchSizes[1] == CombatArena::kMaxBolts &&
                   queue.items()[0].mesh == &blade && queue.items()[1].mesh == &sphere &&
                   queue.items()[2].mesh == &blade && queue.items()[3].mesh == &sphere,
               "overfull bolt bucket must preserve per-item fallback and bounded batches");

        bolt.velocity = {};
        queue.resetPerFrame(0);
        emitBlasterBoltVisuals(sink, resources, std::span<const Bolt>(&bolt, 1));
        expect(queue.items().size() == 1 && queue.items()[0].mesh == &sphere,
               "stationary bolt must submit only a head");
        resources.sphereMesh = nullptr;
        queue.resetPerFrame(0);
        emitBlasterBoltVisuals(sink, resources, std::span<const Bolt>(&bolt, 1));
        expect(queue.items().empty(), "stationary bolt must not invent a tracer");
        resources.sphereMesh = &sphere;
        bolt.active = false;
        queue.resetPerFrame(0);
        emitBlasterBoltVisuals(sink, resources, std::span<const Bolt>(&bolt, 1));
        expect(queue.items().empty(), "inactive bolt must not submit");
        bolt.active = true;
        bolt.position.x = std::numeric_limits<float>::quiet_NaN();
        queue.resetPerFrame(0);
        emitBlasterBoltVisuals(sink, resources, std::span<const Bolt>(&bolt, 1));
        expect(queue.items().empty(), "invalid bolt must not submit");

        // The real arena exposes a fixed roster even when every slot is idle.
        // A live bolt at the last slot must survive the inactive-prefix exit.
        std::array<Bolt, CombatArena::kMaxBolts> roster{};
        queue.resetPerFrame(0);
        sink.instances.clear();
        sink.batchSizes.clear();
        emitBlasterBoltVisuals(sink, resources, roster);
        expect(queue.items().empty() && sink.instances.empty(),
               "empty fixed bolt roster must not submit or retain instances");
        roster.back().active = true;
        roster.back().position = {0.3f, 1.4f, -2.0f};
        roster.back().velocity = {0.0f, 0.0f, 5.0f};
        queue.resetPerFrame(0);
        emitBlasterBoltVisuals(sink, resources, roster);
        expect(queue.items().size() == 2 && sink.instances.size() == 2 &&
                   queue.items()[0].mesh == &blade && queue.items()[1].mesh == &sphere,
               "live bolt after inactive prefix must submit its tracer and head");
        roster[0] = roster.back();
        roster.back().deflected = true;
        roster.back().kineticEnergyValid = true;
        roster.back().kineticEnergyJ = 0.1875f;
        queue.resetPerFrame(0);
        sink.instances.clear();
        emitBlasterBoltVisuals(sink, resources, roster);
        expect(queue.items().size() == 4 && sink.instances.size() == 4 &&
                   queue.items()[0].material == resources.boltMaterial &&
                   queue.items()[1].material == resources.boltMaterial &&
                   queue.items()[2].material == resources.returnedBoltMaterials[
                       boltEnergyMaterialIndex(BoltEnergyBand::High)] &&
                   queue.items()[3].material == resources.returnedBoltMaterials[
                       boltEnergyMaterialIndex(BoltEnergyBand::High)],
               "live bolts around inactive slots must retain their material buckets");
        checkSatelliteBatches(sink, sphere);
        checkChargeProgression(sink, sphere);
        checkMixedChargeBatches(sink, sphere);
        checkImpactSubmissions(sink, sphere);
        checkSaberTrailSubmissions(blade);
        checkWellnessStationDispatch(sink, sphere);
        checkTargetPresentation(sphere, blade);
        checkTargetGroundingPlacement(sphere, blade);
        checkTargetArrivalSubmission(sphere);
        checkTargetArrivalGlow(sphere, blade);
        checkCutTargetGlowFade(sphere, blade);
        checkSaberBladeSubmissions(blade, sphere);
        std::cout << "bolt submission contract: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "bolt submission contract: " << error.what() << '\n';
        return 1;
    }
}
