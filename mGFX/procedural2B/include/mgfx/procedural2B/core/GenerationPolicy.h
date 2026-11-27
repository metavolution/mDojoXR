#pragma once

// Opt-in, renderer-independent successor profile and whole-composition admission.
// Values are initial tuning ceilings, not measured device qualifications.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

#include "mgfx/procedural2B/core/CompilerAdmissionPolicy.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/scene/DynamicInstance.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::procedural2B {

struct GenerationPolicy {
    ResolvedProc2BBudget budget{};
    CompilerAdmissionPolicy compiler{};
    std::size_t maxReplayItems = 96;
    std::size_t maxLivingGroups = 4;
};

// Density controls requested content, not the hard profile envelope. Material
// capability is an independent input and never changes the selected tier.
[[nodiscard]] inline GenerationPolicy resolveGenerationPolicy(
    PerformanceTier tier, float density, bool selectiveUnlitAvailable) {
    if (!std::isfinite(density))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite feature density");
    if (tier != PerformanceTier::Low && tier != PerformanceTier::Med && tier != PerformanceTier::High)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "unknown performance tier");
    GenerationPolicy policy{};
    // Keep the legacy quality presets for representation details, but do not
    // let the legacy density-based scaling affect the successor's hard caps.
    policy.budget = resolveQualityBudget(tier, 1.0f);
    policy.budget.clampedDensity = std::clamp(density, 0.0f, 2.0f);
    policy.budget.selectiveUnlitArchitecture =
        policy.budget.selectiveUnlitArchitecture && selectiveUnlitAvailable;
    policy.compiler.strict = true;
    switch (tier) {
        case PerformanceTier::Low:
            policy.compiler.maxUniqueTriangles = 32'000;
            policy.budget.maxTriangles = 55'000;
            policy.budget.maxTextureBytes = 8u * 1024u * 1024u;
            policy.maxReplayItems = 48;
            policy.maxLivingGroups = 2;
            break;
        case PerformanceTier::Med:
            policy.compiler.maxUniqueTriangles = 70'000;
            policy.budget.maxTriangles = 110'000;
            policy.budget.maxTextureBytes = 24u * 1024u * 1024u;
            policy.maxReplayItems = 96;
            policy.maxLivingGroups = 4;
            break;
        case PerformanceTier::High:
            policy.compiler.maxUniqueTriangles = 160'000;
            policy.budget.maxTriangles = 420'000;
            policy.budget.maxTextureBytes = 96u * 1024u * 1024u;
            policy.maxReplayItems = 150;
            policy.maxLivingGroups = 8;
            break;
    }
    policy.budget.maxDrawBatches = static_cast<std::uint32_t>(policy.maxReplayItems);
    // Independent conservative host-allocation limits, also checked in aggregate.
    policy.compiler.maxVertices = policy.compiler.maxUniqueTriangles * 4u;
    policy.compiler.maxGeometryBytes = tier == PerformanceTier::Low ? 16u * 1024u * 1024u :
        tier == PerformanceTier::Med ? 32u * 1024u * 1024u : 96u * 1024u * 1024u;
    return policy;
}

struct GenerationCost {
    ConstructionCost geometry{};
    std::size_t objects = 0;
    std::size_t materials = 0;
    std::size_t logicalTextureBytes = 0;
    std::size_t uniquePreparedTextureBytes = 0;
    std::size_t directionalLights = 0;
    std::size_t punctualLights = 0;
};

namespace generation_policy_detail {
inline void add(std::size_t& total, std::size_t value, const char* what) {
    if (value > std::numeric_limits<std::size_t>::max() - total)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, std::string("overflow counting ") + what);
    total += value;
}
inline std::size_t multiply(std::size_t a, std::size_t b, const char* what) {
    if (b != 0 && a > std::numeric_limits<std::size_t>::max() / b)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, std::string("overflow counting ") + what);
    return a * b;
}
inline void limit(std::size_t actual, std::size_t cap, AdmissionFailure reason, const char* what) {
    if (actual > cap)
        throw GenerationAdmissionError(reason, std::string(what) + " exceeds limit: " +
            std::to_string(actual) + " > " + std::to_string(cap));
}
} // namespace generation_policy_detail

// The pointers are borrowed for this call. Every distinct CPU payload is
// counted by shared object identity, not by content hash or presumed GPU reuse.
// Unknown encoded textures are rejected because their resident bytes are unknown.
// GPU allocation, staging and final replay counts require later native admission.
[[nodiscard]] inline GenerationCost admitGeneration(
    const GenerationPolicy& policy, std::span<const CompiledWorld* const> domains) {
    using namespace generation_policy_detail;
    if (domains.empty() || domains.size() > 8u || !policy.compiler.strict)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid composition inventory or policy");
    GenerationCost total{};
    std::unordered_set<const scene::TexturePayload*> uniqueTextures;
    for (std::size_t domain = 0; domain < domains.size(); ++domain) {
        const auto* world = domains[domain];
        const auto prefix = std::string("domain ") + std::to_string(domain) + ": ";
        if (!world || !world->receipt.sceneValidationPassed || world->validation.hasErrors())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "missing or invalid compiled scene");
        const auto& source = world->scene;
        // This successor admits immutable objects and declared living material
        // channels, not arbitrary skeleton/animation payloads. Reject them
        // before the generic validator could traverse unbounded pose data.
        if (!source.animations.empty() || !source.nodes.empty() || !source.rootNodes.empty() ||
            !source.skins.empty() || !source.jointMatrices.empty() ||
            world->livingObjects.size() > source.objects.size())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "unsupported pose or living inventory");
        add(total.objects, source.objects.size(), "objects");
        add(total.materials, source.materials.size(), "materials");
        limit(total.objects, policy.compiler.maxObjects, AdmissionFailure::ObjectBudget, "objects");
        limit(total.materials, policy.compiler.maxMaterials, AdmissionFailure::MaterialBudget, "materials");
        // Each admitted mesh needs at least one triangle. Bound table sizes
        // before validating or traversing untrusted candidate storage.
        limit(source.meshes.size(), policy.compiler.maxUniqueTriangles, AdmissionFailure::GeometryBudget, "mesh table");
        const auto textureTableCap = multiply(policy.compiler.maxMaterials, 17u, "texture table limit");
        limit(source.textures.size(), textureTableCap, AdmissionFailure::TextureBudget, "texture table");
        auto lightTableLimit = static_cast<std::size_t>(policy.budget.maxPunctualLights);
        add(lightTableLimit, 1u, "light table limit");
        limit(source.lights.size(), lightTableLimit, AdmissionFailure::ObjectBudget, "light table");
        std::vector<bool> livingBindings(source.objects.size(), false);
        for (const auto& binding : world->livingObjects) {
            const auto& c = binding.channel;
            if (binding.objectIndex >= livingBindings.size() || livingBindings[binding.objectIndex] ||
                !std::isfinite(c.baseEmissive.x) || !std::isfinite(c.baseEmissive.y) || !std::isfinite(c.baseEmissive.z) ||
                c.baseEmissive.x < 0 || c.baseEmissive.y < 0 || c.baseEmissive.z < 0 ||
                !std::isfinite(c.pulseAmplitude) || c.pulseAmplitude < 0 ||
                !std::isfinite(c.pulseFrequencyHz) || c.pulseFrequencyHz < 0 ||
                !std::isfinite(c.phaseOffsetRadians) || !std::isfinite(c.solitonSpeed) ||
                !std::isfinite(c.solitonWidth) || c.solitonWidth < 0.04f || c.solitonWidth > 0.45f ||
                (c.mode != LivingAnimationMode::ArcLengthPulse && c.mode != LivingAnimationMode::Breathing))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "invalid living binding");
            livingBindings[binding.objectIndex] = true;
        }
        for (const auto& mesh : source.meshes) {
            if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3u != 0)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "mesh indices are not triangles");
            if (mesh.chunks.size() > mesh.indices.size() / 3u ||
                (!mesh.preparedTriangleSourceOrdinals.empty() &&
                 mesh.preparedTriangleSourceOrdinals.size() != mesh.indices.size() / 3u))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "invalid mesh derivative inventory");
            add(total.geometry.uniqueTriangles, mesh.indices.size() / 3u, "unique triangles");
            add(total.geometry.vertices, mesh.vertices.size(), "vertices");
            add(total.geometry.geometryBytes, multiply(mesh.vertices.size(), sizeof(scene::Vertex), "vertex bytes"), "geometry bytes");
            add(total.geometry.geometryBytes, multiply(mesh.indices.size(), sizeof(std::uint32_t), "index bytes"), "geometry bytes");
            limit(total.geometry.uniqueTriangles, policy.compiler.maxUniqueTriangles, AdmissionFailure::GeometryBudget, "unique triangles");
            limit(total.geometry.vertices, policy.compiler.maxVertices, AdmissionFailure::GeometryBudget, "vertices");
            limit(total.geometry.geometryBytes, policy.compiler.maxGeometryBytes, AdmissionFailure::GeometryBudget, "geometry bytes");
        }
        for (const auto& object : source.objects) {
            if (object.mesh < 0 || static_cast<std::size_t>(object.mesh) >= source.meshes.size())
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "invalid object mesh");
            const auto copies = std::max<std::size_t>(1u, scene::explicitInstanceCount(object));
            // Legacy overrides only apply when no rich stream was authored.
            const bool invalidLegacyAttributes = object.instanceAttributes.empty() &&
                (object.instanceTints.size() > copies || object.instancePbrOverrides.size() > copies);
            if (object.hasSkinning || object.nodePose.nodeIndex != -1 ||
                invalidLegacyAttributes)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "unsupported object animation or instance attributes");
            add(total.geometry.instances, copies, "instances");
            const auto tris = source.meshes[static_cast<std::size_t>(object.mesh)].indices.size() / 3u;
            add(total.geometry.expandedTriangles, multiply(tris, copies, "expanded triangles"), "expanded triangles");
            limit(total.geometry.instances, policy.compiler.maxInstances, AdmissionFailure::InstanceBudget, "instances");
            limit(total.geometry.expandedTriangles, policy.budget.maxTriangles, AdmissionFailure::GeometryBudget, "expanded triangles");
        }
        for (const auto& texture : source.textures) {
            const auto* payload = texture.preparedPayload.get();
            if (!payload)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "texture has no valid prepared payload");
            add(total.logicalTextureBytes, payload->bytes().size(), "logical texture bytes");
            if (uniqueTextures.insert(payload).second)
                add(total.uniquePreparedTextureBytes, payload->bytes().size(), "unique texture bytes");
            limit(total.uniquePreparedTextureBytes, policy.budget.maxTextureBytes, AdmissionFailure::TextureBudget, "unique prepared texture bytes");
            if (!scene::validateTexturePayload(*payload).ok)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "invalid prepared texture payload");
        }
        for (const auto& light : source.lights) {
            if (light.kind == pbr::LightKind::Directional) add(total.directionalLights, 1u, "directional lights");
            else if (light.kind == pbr::LightKind::Point || light.kind == pbr::LightKind::Spot ||
                     light.kind == pbr::LightKind::AreaRect || light.kind == pbr::LightKind::AreaDisk)
                add(total.punctualLights, 1u, "punctual lights");
            else throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "invalid light kind");
        }
        limit(total.directionalLights, 1u, AdmissionFailure::ObjectBudget, "directional lights");
        limit(total.punctualLights, policy.budget.maxPunctualLights, AdmissionFailure::ObjectBudget, "punctual lights");
        auto allLights = total.directionalLights;
        add(allLights, total.punctualLights, "total lights");
        limit(allLights, std::max<std::size_t>(1u, policy.budget.maxPunctualLights),
              AdmissionFailure::ObjectBudget, "total lights");
        if (!policy.budget.emitClusteredPunctualLights && total.punctualLights)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "punctual lights unsupported by profile");
        if (scene::validateScene(source).hasErrors())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, prefix + "scene no longer validates");
    }
    limit(total.geometry.uniqueTriangles, policy.compiler.maxUniqueTriangles, AdmissionFailure::GeometryBudget, "unique triangles");
    limit(total.geometry.expandedTriangles, policy.budget.maxTriangles, AdmissionFailure::GeometryBudget, "expanded triangles");
    limit(total.geometry.vertices, policy.compiler.maxVertices, AdmissionFailure::GeometryBudget, "vertices");
    limit(total.geometry.geometryBytes, policy.compiler.maxGeometryBytes, AdmissionFailure::GeometryBudget, "geometry bytes");
    limit(total.geometry.instances, policy.compiler.maxInstances, AdmissionFailure::InstanceBudget, "instances");
    limit(total.objects, policy.compiler.maxObjects, AdmissionFailure::ObjectBudget, "objects");
    limit(total.materials, policy.compiler.maxMaterials, AdmissionFailure::MaterialBudget, "materials");
    limit(total.uniquePreparedTextureBytes, policy.budget.maxTextureBytes, AdmissionFailure::TextureBudget, "unique prepared texture bytes");
    return total;
}

// Call after partition/adoption; group count and replay items are independent.
inline void admitGenerationReplay(const GenerationPolicy& policy,
                                  std::size_t replayItems, std::size_t livingGroups) {
    generation_policy_detail::limit(replayItems, policy.maxReplayItems, AdmissionFailure::ObjectBudget, "replay items");
    generation_policy_detail::limit(livingGroups, policy.maxLivingGroups, AdmissionFailure::ObjectBudget, "living groups");
}

} // namespace mgfx::procedural2B
