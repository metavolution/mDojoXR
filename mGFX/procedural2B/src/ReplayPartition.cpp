#include "mgfx/procedural2B/core/ReplayPartition.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include "mgfx/procedural2B/core/GenerationPolicy.h"
#include "mgfx/scene/DynamicInstance.h"

namespace mgfx::procedural2B {
namespace {

bool sameChannel(const LivingPhaseChannel& a, const LivingPhaseChannel& b) {
    return a.mode == b.mode && a.phaseGroup == b.phaseGroup &&
        a.baseEmissive.x == b.baseEmissive.x &&
        a.baseEmissive.y == b.baseEmissive.y &&
        a.baseEmissive.z == b.baseEmissive.z &&
        a.pulseAmplitude == b.pulseAmplitude &&
        a.pulseFrequencyHz == b.pulseFrequencyHz &&
        a.phaseOffsetRadians == b.phaseOffsetRadians &&
        a.solitonSpeed == b.solitonSpeed && a.solitonWidth == b.solitonWidth;
}

bool finiteChannel(const LivingPhaseChannel& c) {
    return (c.mode == LivingAnimationMode::ArcLengthPulse || c.mode == LivingAnimationMode::Breathing) &&
        std::isfinite(c.baseEmissive.x) && std::isfinite(c.baseEmissive.y) &&
        std::isfinite(c.baseEmissive.z) && std::isfinite(c.pulseAmplitude) &&
        std::isfinite(c.pulseFrequencyHz) && std::isfinite(c.phaseOffsetRadians) &&
        std::isfinite(c.solitonSpeed) && std::isfinite(c.solitonWidth);
}

// Arc pulses use normalized UV.y; breathing channels do not use UV coordinates.
// Keep materials with different baseline emission or shader capabilities apart;
// this also makes the grouping contract explicit if material families evolve.
bool sameMaterialCapability(const scene::MaterialDef& a, const scene::MaterialDef& b) {
    return a.alphaMode == b.alphaMode && a.unlit == b.unlit &&
        a.analyticUnlitGuides == b.analyticUnlitGuides &&
        (a.transmission > 0.0f) == (b.transmission > 0.0f) &&
        a.emissiveStrength == b.emissiveStrength &&
        a.emissiveFactor.x == b.emissiveFactor.x &&
        a.emissiveFactor.y == b.emissiveFactor.y &&
        a.emissiveFactor.z == b.emissiveFactor.z;
}

bool validObject(const scene::Scene& s, const scene::SceneObject& o) {
    return o.mesh >= 0 && static_cast<std::size_t>(o.mesh) < s.meshes.size() &&
        o.material >= 0 && static_cast<std::size_t>(o.material) < s.materials.size();
}

} // namespace

scene::Scene extractReplaySubScene(const scene::Scene& source,
                                  std::span<const std::size_t> objectIndices,
                                  const std::string& suffix) {
    scene::Scene out{};
    out.sourcePath = source.sourcePath + suffix;
    out.sourceFormat = source.sourceFormat;
    out.metadata = source.metadata;
    out.preferStaticChunkReplay = source.preferStaticChunkReplay;
    out.preferCompactRigidVertices = source.preferCompactRigidVertices;
    out.staticBatchRadiusScale = source.staticBatchRadiusScale;
    if (objectIndices.empty()) return out;
    // Objects retain their original pose and joint indices.
    out.nodes = source.nodes;
    out.rootNodes = source.rootNodes;
    out.skins = source.skins;
    out.animations = source.animations;
    out.jointMatrices = source.jointMatrices;

    std::vector<scene::MeshIndex> meshes(source.meshes.size(), scene::kInvalidIndex);
    std::vector<scene::MaterialIndex> materials(source.materials.size(), scene::kInvalidIndex);
    std::vector<scene::TextureIndex> textures(source.textures.size(), scene::kNoTexture);

    auto texture = [&](scene::TextureIndex index) -> scene::TextureIndex {
        if (index == scene::kNoTexture) return scene::kNoTexture;
        if (index < 0 || static_cast<std::size_t>(index) >= source.textures.size())
            throw std::invalid_argument("ReplayPartition: invalid texture index");
        auto& mapped = textures[static_cast<std::size_t>(index)];
        if (mapped == scene::kNoTexture) {
            mapped = static_cast<scene::TextureIndex>(out.textures.size());
            out.textures.push_back(source.textures[static_cast<std::size_t>(index)]);
        }
        return mapped;
    };
    auto material = [&](scene::MaterialIndex index) -> scene::MaterialIndex {
        auto& mapped = materials[static_cast<std::size_t>(index)];
        if (mapped != scene::kInvalidIndex) return mapped;
        auto m = source.materials[static_cast<std::size_t>(index)];
        m.baseColor = texture(m.baseColor);
        m.metallicRoughness = texture(m.metallicRoughness);
        m.normal = texture(m.normal);
        m.occlusion = texture(m.occlusion);
        m.emissive = texture(m.emissive);
        m.transmissionTex = texture(m.transmissionTex);
        m.specularTex = texture(m.specularTex);
        m.specularColorTex = texture(m.specularColorTex);
        m.thicknessTex = texture(m.thicknessTex);
        m.iridescenceTex = texture(m.iridescenceTex);
        m.iridescenceThicknessTex = texture(m.iridescenceThicknessTex);
        m.sheenColorTex = texture(m.sheenColorTex);
        m.sheenRoughnessTex = texture(m.sheenRoughnessTex);
        m.clearcoatTex = texture(m.clearcoatTex);
        m.clearcoatRoughnessTex = texture(m.clearcoatRoughnessTex);
        m.clearcoatNormalTex = texture(m.clearcoatNormalTex);
        m.anisotropyTex = texture(m.anisotropyTex);
        mapped = static_cast<scene::MaterialIndex>(out.materials.size());
        out.materials.push_back(std::move(m));
        return mapped;
    };
    out.objects.reserve(objectIndices.size());
    for (const auto index : objectIndices) {
        if (index >= source.objects.size() || !validObject(source, source.objects[index]))
            throw std::invalid_argument("ReplayPartition: invalid object or resource index");
        auto object = source.objects[index];
        auto& mesh = meshes[static_cast<std::size_t>(object.mesh)];
        if (mesh == scene::kInvalidIndex) {
            mesh = static_cast<scene::MeshIndex>(out.meshes.size());
            out.meshes.push_back(source.meshes[static_cast<std::size_t>(object.mesh)]);
        }
        object.mesh = mesh;
        object.material = material(object.material);
        out.objects.push_back(std::move(object));
    }
    return out;
}

ReplayPartition partitionReplay(const CompiledWorld& compiled, const GenerationPolicy* policy) {
    if (!compiled.receipt.sceneValidationPassed)
        throw std::invalid_argument("ReplayPartition: scene validation failed");
    const auto& source = compiled.scene;
    std::vector<bool> living(source.objects.size(), false);
    struct Group {
        LivingPhaseChannel channel;
        scene::MaterialIndex representative;
        std::vector<std::size_t> indices;
    };
    std::vector<Group> groups;
    for (const auto& binding : compiled.livingObjects) {
        if (binding.objectIndex >= source.objects.size() ||
            !validObject(source, source.objects[binding.objectIndex]))
            throw std::invalid_argument("ReplayPartition: invalid living binding");
        if (living[binding.objectIndex])
            throw std::invalid_argument("ReplayPartition: duplicate living binding");
        if (!finiteChannel(binding.channel))
            throw std::invalid_argument("ReplayPartition: non-finite living channel");
        living[binding.objectIndex] = true;
        const auto materialIndex = source.objects[binding.objectIndex].material;
        const auto& mat = source.materials[static_cast<std::size_t>(materialIndex)];
        std::size_t group = 0;
        for (; group < groups.size(); ++group) {
            if (sameChannel(groups[group].channel, binding.channel) &&
                sameMaterialCapability(source.materials[static_cast<std::size_t>(groups[group].representative)], mat))
                break;
        }
        if (group == groups.size()) {
            if (policy && groups.size() >= policy->maxLivingGroups)
                throw GenerationAdmissionError(AdmissionFailure::ObjectBudget, "ReplayPartition: living group limit exceeded");
            groups.push_back({binding.channel, materialIndex, {}});
        }
        groups[group].indices.push_back(binding.objectIndex);
    }
    std::vector<std::size_t> statics, dynamics;
    for (std::size_t i = 0; i < source.objects.size(); ++i) {
        if (living[i]) continue;
        const auto& object = source.objects[i];
        if (!validObject(source, object))
            throw std::invalid_argument("ReplayPartition: invalid object resource index");
        const auto wind = object.metadata.find("mgfx:wind_sway");
        const bool metadataWind = wind != object.metadata.end() &&
            (wind->second == "true" || wind->second == "1");
        const auto& mat = source.materials[static_cast<std::size_t>(object.material)];
        if (object.windSway || metadataWind || object.hasSkinning || object.nodePose.nodeIndex >= 0 ||
            mat.alphaMode != scene::AlphaMode::Opaque || mat.transmission > 0.0f)
            dynamics.push_back(i);
        else
            statics.push_back(i);
    }
    if (policy) {
        // Successor generation has no pose animation. Those tables would be
        // copied wholesale per bucket, so do not silently omit their cost.
        if (!policy->compiler.strict || !source.nodes.empty() || !source.rootNodes.empty() ||
            !source.skins.empty() || !source.animations.empty() || !source.jointMatrices.empty())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "ReplayPartition: unsupported successor pose tables");
        using namespace generation_policy_detail;
        std::size_t copiedMeshBytes = 0, copiedInstances = 0, copiedInstanceBytes = 0;
        const auto meshLimit = multiply(policy->compiler.maxGeometryBytes, 2u, "partition geometry limit");
        const auto derivativeLimit = multiply(multiply(policy->compiler.maxUniqueTriangles, 2u,
            "partition derivative count"), sizeof(scene::MeshChunk) + sizeof(std::uint32_t), "partition derivative limit");
        const auto totalMeshLimit = meshLimit > std::numeric_limits<std::size_t>::max() - derivativeLimit
            ? throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "partition geometry limit overflow")
            : meshLimit + derivativeLimit;
        std::vector<bool> seen;
        const auto inspect = [&](const std::vector<std::size_t>& indices) {
            if (indices.empty()) return;
            // Each extracted scene owns its mesh copies, so reset the scratch
            // before accounting for a different bucket.
            if (seen.empty()) seen.resize(source.meshes.size(), false);
            else std::fill(seen.begin(), seen.end(), false);
            for (const auto index : indices) {
                if (index >= source.objects.size() || !validObject(source, source.objects[index]))
                    throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "ReplayPartition: invalid source object");
                const auto& object = source.objects[index];
                const auto meshIndex = static_cast<std::size_t>(object.mesh);
                if (!seen[meshIndex]) {
                    seen[meshIndex] = true;
                    const auto& mesh = source.meshes[meshIndex];
                    add(copiedMeshBytes, multiply(mesh.vertices.size(), sizeof(scene::Vertex), "partition vertices"), "partition geometry");
                    add(copiedMeshBytes, multiply(mesh.indices.size(), sizeof(std::uint32_t), "partition indices"), "partition geometry");
                    add(copiedMeshBytes, multiply(mesh.chunks.size(), sizeof(scene::MeshChunk), "partition chunks"), "partition geometry");
                    add(copiedMeshBytes, multiply(mesh.preparedTriangleSourceOrdinals.size(), sizeof(std::uint32_t), "partition provenance"), "partition geometry");
                    limit(copiedMeshBytes, totalMeshLimit, AdmissionFailure::GeometryBudget, "partition copied mesh bytes");
                }
                const auto instances = std::max<std::size_t>(1u, scene::explicitInstanceCount(object));
                add(copiedInstances, instances, "partition instances");
                // Extraction copies the whole object, including legacy arrays
                // shadowed by the authoritative rich instance stream.
                add(copiedInstanceBytes, multiply(object.instanceAttributes.size(), sizeof(scene::InstanceData), "partition attributes"), "partition instance bytes");
                add(copiedInstanceBytes, multiply(object.instanceTransforms.size(), sizeof(math::mat4), "partition transforms"), "partition instance bytes");
                add(copiedInstanceBytes, multiply(object.instanceTints.size(), sizeof(math::vec4), "partition tints"), "partition instance bytes");
                add(copiedInstanceBytes, multiply(object.instancePbrOverrides.size(), sizeof(math::vec4), "partition overrides"), "partition instance bytes");
            }
        };
        inspect(statics); inspect(dynamics);
        for (const auto& group : groups) inspect(group.indices);
        limit(copiedInstances, policy->compiler.maxInstances, AdmissionFailure::InstanceBudget, "partition instances");
        // One canonical record per allowed instance is the copy envelope;
        // redundant legacy storage must fit inside that same envelope.
        limit(copiedInstanceBytes, multiply(policy->compiler.maxInstances,
            sizeof(scene::InstanceData), "partition instance byte limit"),
            AdmissionFailure::InstanceBudget, "partition instance bytes");
        // TextureSource copies only shared_ptrs; immutable mip bytes remain
        // shared with the source, so count each actual payload only once.
        std::unordered_set<const scene::TexturePayload*> payloads;
        std::size_t textureBytes = 0;
        for (const auto& texture : source.textures) {
            const auto* payload = texture.preparedPayload.get();
            if (!payload) throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "ReplayPartition: unprepared texture");
            if (payloads.insert(payload).second) add(textureBytes, payload->bytes().size(), "partition shared texture bytes");
        }
        limit(textureBytes, policy->budget.maxTextureBytes, AdmissionFailure::TextureBudget, "partition shared texture bytes");
    }
    ReplayPartition result{};
    result.staticScene = extractReplaySubScene(source, statics, "#static");
    result.dynamicScene = extractReplaySubScene(source, dynamics, "#dynamic");
    result.livingGroups.reserve(groups.size());
    for (const auto& group : groups) {
        result.livingGroups.push_back({extractReplaySubScene(source, group.indices, "#living"), group.channel});
    }
    return result;
}

} // namespace mgfx::procedural2B
