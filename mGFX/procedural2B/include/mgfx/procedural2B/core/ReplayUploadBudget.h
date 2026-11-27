#pragma once

// Conservative logical upload accounting for successor-owned scene partitions.
// This is not a VkDeviceMemory allocation measurement: image/buffer alignment,
// uploader slab allocation, renderer-global resources and driver memory are
// separate. Count potentially duplicated partition resources without assuming
// that the engine's weak image cache will find a reusable allocation.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "mgfx/procedural2B/core/GenerationPolicy.h"
#include "mgfx/procedural2B/core/ReplayPartition.h"
#include "mgfx/scene/DynamicInstance.h"

namespace mgfx::procedural2B {

// Copies of logical admission charges, not native memory allocations. The
// staging value is the largest single adoption, since callers drain each
// Engine::adopt before starting the next one; it is not the sum of uploads.
struct ReplayUploadSummary {
    std::size_t geometryBytes = 0;
    std::size_t textureBytes = 0;
    std::size_t instanceBytes = 0;
    std::size_t maxAdoptionStagingBytes = 0;
    std::size_t geometryByteLimit = 0;
    std::size_t textureByteLimit = 0;
    std::size_t instanceByteLimit = 0;
    std::size_t stagingByteLimit = 0;
    bool operator==(const ReplayUploadSummary&) const = default;
};

class ReplayUploadBudget {
public:
    explicit ReplayUploadBudget(const GenerationPolicy& policy)
        : m_geometryLimit(product(policy.compiler.maxGeometryBytes, 2u)),
          m_textureLimit(sum(product(policy.budget.maxTextureBytes, 2u), 4u * 1024u * 1024u)),
          m_instanceLimit(policy.compiler.maxInstances),
          m_stagingLimit(sum(sum(m_geometryLimit, m_textureLimit),
              sum(product(m_instanceLimit, sizeof(scene::InstanceData)), 1024u * 1024u))) {}

    // Same conservative envelope used by native image admission. Returning a
    // value lets hosts publish facts without borrowing this budget or its input.
    [[nodiscard]] std::size_t textureByteLimit() const noexcept { return m_textureLimit; }

    [[nodiscard]] ReplayUploadSummary summary() const noexcept {
        // The constructor has already checked this multiplication via the
        // staging limit; admitted instance count cannot exceed its limit.
        return {m_geometry, m_textures, m_instances * sizeof(scene::InstanceData),
                m_maxAdoptionStaging, m_geometryLimit, m_textureLimit,
                m_instanceLimit * sizeof(scene::InstanceData), m_stagingLimit};
    }

    // Admit all scenes in one already-built domain before its first adoption.
    // Copy only scalar budget state; scenes and immutable payloads stay borrowed.
    // A failure in a later scene cannot spend the live budget's earlier charges.
    void admitPartition(const ReplayPartition& partition) {
        ReplayUploadBudget candidate(*this);
        if (!partition.staticScene.objects.empty()) candidate.admit(partition.staticScene);
        if (!partition.dynamicScene.objects.empty()) candidate.admit(partition.dynamicScene);
        for (const auto& group : partition.livingGroups) candidate.admit(group.scene);
        m_geometry = candidate.m_geometry;
        m_textures = candidate.m_textures;
        m_instances = candidate.m_instances;
        m_maxAdoptionStaging = candidate.m_maxAdoptionStaging;
    }

    // Single-scene admission remains available; do not charge it again after
    // admitPartition. Each Engine::adopt may upload its resources concurrently.
    void admit(const scene::Scene& source) {
        std::size_t geometry = 0, textures = 0, instances = 0, staging = 0;
        const auto padded = [&](std::size_t bytes) {
            if (bytes) add(staging, sum(bytes, 15u));
        };
        for (const auto& mesh : source.meshes) {
            const auto vertices = product(mesh.vertices.size(), sizeof(scene::Vertex));
            const auto indices = product(mesh.indices.size(), sizeof(std::uint32_t));
            add(geometry, vertices); add(geometry, indices);
            padded(vertices); padded(indices);
        }
        for (const auto& texture : source.textures) {
            if (!texture.preparedPayload)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput,
                                               "successor upload requires prepared textures");
            const auto bytes = texture.preparedPayload->bytes().size();
            add(textures, bytes);
            padded(bytes);
        }
        for (const auto& object : source.objects)
            add(instances, std::max<std::size_t>(1u, scene::explicitInstanceCount(object)));
        const auto instanceBytes = product(instances, sizeof(scene::InstanceData));
        padded(instanceBytes);

        const auto nextGeometry = sum(m_geometry, geometry);
        if (nextGeometry > m_geometryLimit)
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "partition upload geometry allowance exceeded");
        const auto nextTextures = sum(m_textures, textures);
        if (nextTextures > m_textureLimit)
            throw GenerationAdmissionError(AdmissionFailure::TextureBudget, "partition upload texture allowance exceeded");
        const auto nextInstances = sum(m_instances, instances);
        if (nextInstances > m_instanceLimit)
            throw GenerationAdmissionError(AdmissionFailure::InstanceBudget, "partition upload instance allowance exceeded");
        if (staging > m_stagingLimit)
            throw GenerationAdmissionError(AdmissionFailure::ScratchBudget, "partition logical staging allowance exceeded");
        // Publish all counters only after arithmetic and every limit succeeds.
        m_geometry = nextGeometry;
        m_textures = nextTextures;
        m_instances = nextInstances;
        m_maxAdoptionStaging = std::max(m_maxAdoptionStaging, staging);
    }

private:
    static std::size_t sum(std::size_t a, std::size_t b) {
        if (b > std::numeric_limits<std::size_t>::max() - a)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "upload estimate overflow");
        return a + b;
    }
    static std::size_t product(std::size_t a, std::size_t b) {
        if (b && a > std::numeric_limits<std::size_t>::max() / b)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "upload estimate overflow");
        return a * b;
    }
    static void add(std::size_t& value, std::size_t amount) { value = sum(value, amount); }

    // Own resolved scalar limits: temporaries and later caller policy edits
    // cannot dangle or silently retune an in-progress adoption transaction.
    const std::size_t m_geometryLimit;
    const std::size_t m_textureLimit;
    const std::size_t m_instanceLimit;
    const std::size_t m_stagingLimit;
    std::size_t m_geometry = 0;
    std::size_t m_textures = 0;
    std::size_t m_instances = 0;
    std::size_t m_maxAdoptionStaging = 0;
};

} // namespace mgfx::procedural2B
