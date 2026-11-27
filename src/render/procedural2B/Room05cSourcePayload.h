#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include "mgfx/procedural2B/core/CompilerAdmissionPolicy.h"
#include "mgfx/scene/DynamicInstance.h"

namespace mdojo::procedural2B {

// Logical vector element bytes only: capacities, metadata and compiler scratch
// are separate. Inputs are borrowed for this call and the result owns scalars.
struct Room05cSourcePayloadCost {
    std::size_t derivativeBytes = 0;
    std::size_t instanceStreamBytes = 0;
};

namespace room05c_source_payload_detail {
using mgfx::procedural2B::AdmissionFailure;
using mgfx::procedural2B::GenerationAdmissionError;

inline std::size_t product(std::size_t a, std::size_t b) {
    if (b && a > std::numeric_limits<std::size_t>::max() / b)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "Flow source payload arithmetic overflow");
    return a * b;
}
inline void add(std::size_t& total, std::size_t amount) {
    if (amount > std::numeric_limits<std::size_t>::max() - total)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "Flow source payload arithmetic overflow");
    total += amount;
}
inline void limit(std::size_t amount, std::size_t cap, AdmissionFailure reason, const char* message) {
    if (amount > cap) throw GenerationAdmissionError(reason, message);
}
} // namespace room05c_source_payload_detail

[[nodiscard]] inline Room05cSourcePayloadCost admitRoom05cSourcePayload(
    std::span<const mgfx::scene::Scene* const> scenes,
    std::size_t instanceCap, std::size_t derivativeByteCap) {
    using namespace room05c_source_payload_detail;
    constexpr auto stride = sizeof(mgfx::scene::InstanceData) + sizeof(mgfx::math::mat4) +
        2u * sizeof(mgfx::math::vec4);
    const auto streamCap = product(instanceCap, stride);
    Room05cSourcePayloadCost cost{};
    std::size_t copiesTotal = 0;
    for (const auto* scene : scenes) {
        if (!scene) throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "Flow source scene is null");
        for (const auto& mesh : scene->meshes) {
            add(cost.derivativeBytes, product(mesh.chunks.size(), sizeof(mgfx::scene::MeshChunk)));
            add(cost.derivativeBytes, product(mesh.preparedTriangleSourceOrdinals.size(), sizeof(std::uint32_t)));
            limit(cost.derivativeBytes, derivativeByteCap, AdmissionFailure::GeometryBudget,
                  "Flow source derivatives exceed limit");
        }
        for (const auto& object : scene->objects) {
            const auto copies = std::max<std::size_t>(1u, mgfx::scene::explicitInstanceCount(object));
            add(copiesTotal, copies);
            limit(copiesTotal, instanceCap, AdmissionFailure::InstanceBudget, "Flow source instances exceed limit");
            limit(object.instanceAttributes.size(), copies, AdmissionFailure::InstanceBudget, "Flow source attributes exceed limit");
            limit(object.instanceTransforms.size(), copies, AdmissionFailure::InstanceBudget, "Flow source transforms exceed limit");
            limit(object.instanceTints.size(), copies, AdmissionFailure::InstanceBudget, "Flow source tints exceed limit");
            limit(object.instancePbrOverrides.size(), copies, AdmissionFailure::InstanceBudget, "Flow source overrides exceed limit");
            add(cost.instanceStreamBytes, product(object.instanceAttributes.size(), sizeof(mgfx::scene::InstanceData)));
            add(cost.instanceStreamBytes, product(object.instanceTransforms.size(), sizeof(mgfx::math::mat4)));
            add(cost.instanceStreamBytes, product(object.instanceTints.size(), sizeof(mgfx::math::vec4)));
            add(cost.instanceStreamBytes, product(object.instancePbrOverrides.size(), sizeof(mgfx::math::vec4)));
            limit(cost.instanceStreamBytes, streamCap, AdmissionFailure::InstanceBudget,
                  "Flow source instance streams exceed limit");
        }
    }
    return cost;
}

} // namespace mdojo::procedural2B
