#pragma once

// HISTORICAL / NOT A LIVE PRODUCT FEATURE.
// This dormant B2b authoring utility is not included by presentation code.
// Current melee visuals use one existing sphere and finite HDR state materials
// (MeleeDroneGlow.h) plus the already-existing High bloom. No visible knives,
// rotor animation, fragment meshes or debris are part of the live renderer.
// Exact-solid gameplay keeps its own shell/knife collision geometry in C++.

// Cold, generation-owned GPU meshes from the exact same immutable faces as
// melee collision. No draw-time topology generation, shader ABI change, or
// presentation-selected collision dimensions. The float conversion is solely
// the existing packed GPU vertex representation; contact remains double.

#include <cstdint>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "gameplay/combat/MeleeSolidGeometry.h"
#include "mgfx/vk/Mesh.h"

namespace mdojo {

template<std::size_t Vertices, std::size_t Faces>
[[nodiscard]] inline mgfx::vk::Mesh makeMeleeSolidPresentationMesh(
    mgfx::vk::Context& context, const MeleeConvexSolid<Vertices, Faces>& solid) {
    std::vector<mgfx::vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve(Faces * 3);
    indices.reserve(Faces * 3);
    for (const auto& face : solid.faces) {
        const auto a = solid.vertices[face[0]];
        const auto b = solid.vertices[face[1]];
        const auto c = solid.vertices[face[2]];
        const auto normal = glm::normalize(glm::cross(b - a, c - a));
        const auto tangent = glm::normalize(b - a);
        const auto bitangent = glm::cross(normal, tangent);
        for (std::uint8_t corner = 0; corner < 3; ++corner) {
            const auto point = solid.vertices[face[corner]];
            mgfx::vk::Vertex vertex{};
            vertex.position = glm::vec3(point);
            vertex.normal = glm::vec3(normal);
            vertex.uv = glm::vec2(glm::dot(point - a, tangent),
                                  glm::dot(point - a, bitangent));
            vertex.tangent = glm::vec4(glm::vec3(tangent), 1.0f);
            indices.push_back(static_cast<std::uint32_t>(vertices.size()));
            vertices.push_back(vertex);
        }
    }
    return mgfx::vk::Mesh(context, vertices, indices);
}

[[nodiscard]] inline glm::mat4 meleeSolidPartPresentationModel(
    const MeleeSolidPose& pose, std::uint8_t part) noexcept {
    const glm::dquat source = meleeSolidPartRotation(pose, part);
    const glm::quat q(float(source.w), float(source.x),
                      float(source.y), float(source.z));
    return glm::translate(glm::mat4(1.0f), glm::vec3(pose.position)) *
           glm::mat4_cast(q);
}

} // namespace mdojo
