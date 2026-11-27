// Mesh.cpp — Vertex layout description + primitive generators + draw helper.
//
// All primitives use the outward-CCW winding convention (the same one
// `makeCube` uses). Pipeline::CreateInfo defaults to kProjectedFrontFace,
// matching this geometry with the canonical Vulkan Y-flipped projection
// and positive viewport. Keep imported topology on the same convention;
// inward-wound triangles are rejected by single-sided back-face culling.

#include "mgfx/vk/Mesh.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "mgfx/MeshDataLimits.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

namespace mgfx::vk {

namespace {

std::uint32_t checkedMeshElementCount(std::size_t count, std::size_t stride) {
    if (count == 0) {
        throw std::invalid_argument("Mesh: nonzero vertex and index counts are required");
    }
    if (!meshElementCountFits(count, stride)) {
        throw std::length_error("Mesh: element count exceeds uint32 or host byte limits");
    }
    return static_cast<std::uint32_t>(count);
}

void requireMeshChunkRanges(std::span<const MeshChunk> chunks, std::size_t indexCount) {
    for (const auto& chunk : chunks) {
        if (!meshIndexRangeFits(indexCount, chunk.firstIndex, chunk.indexCount)) {
            throw std::invalid_argument("Mesh: chunk index span exceeds index buffer");
        }
    }
}

void requireMeshBufferCoverage(const Buffer* vbo, const Buffer* ibo,
                               std::size_t vertexCount, std::size_t indexCount) {
    // Counts have already passed the shared host-byte/uint32 admission gate.
    if (!vbo || !ibo || vbo->handle() == VK_NULL_HANDLE || ibo->handle() == VK_NULL_HANDLE ||
        (vbo->usage() & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) == 0 ||
        (ibo->usage() & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) == 0 ||
        vbo->size() < vertexCount * sizeof(Vertex) ||
        ibo->size() < indexCount * sizeof(std::uint32_t)) {
        throw std::invalid_argument("Mesh: buffers lack live handles, binding usage or byte coverage");
    }
}

} // namespace

VertexInputDescription vertexInputDescription() {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(13);

    // ─── Per-vertex binding (binding 0) ───────────────────────────────────
    d.bindings[0].binding   = 0;
    d.bindings[0].stride    = sizeof(Vertex);
    d.bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, position)) };
    d.attributes[1] = { .location = 1, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, normal)) };
    d.attributes[2] = { .location = 2, .binding = 0,
                        .format   = VK_FORMAT_R32G32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, uv)) };
    d.attributes[3] = { .location = 3, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, color)) };
    d.attributes[4] = { .location = 4, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, tangent)) };

    // ─── Per-instance binding (binding 1) — Phase 2.6 ─────────────────────
    // Stride = 112 B = sizeof(InstanceData): 64 B model + 16 B tint +
    // 16 B PBR override + 16 B velocity. The shader consumes the first
    // 96 B; velocity remains part of the stable CPU record ABI.
    // The mat4 model is broken into 4×
    // vec4 attributes (locs 5-8) because Vulkan vertex attributes max out
    // at 16 B; mat4-as-attribute is by GLSL spec four contiguous vec4s.
    d.bindings[1].binding   = kInstanceBinding;
    d.bindings[1].stride    = sizeof(InstanceData);
    d.bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    const std::uint32_t modelOff = static_cast<std::uint32_t>(offsetof(InstanceData, model));
    d.attributes[5] = { .location = 5, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff +  0u };
    d.attributes[6] = { .location = 6, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff + 16u };
    d.attributes[7] = { .location = 7, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff + 32u };
    d.attributes[8] = { .location = 8, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff + 48u };
    d.attributes[9] = { .location = 9, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, baseColorTint)) };
    d.attributes[10] = { .location = 10, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, pbrOverride)) };
    d.attributes[11] = { .location = 11, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_UINT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, joints)) };
    d.attributes[12] = { .location = 12, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, weights)) };
    return d;
}

VertexInputDescription opaqueUnlitVertexInputDescription() {
    // Derive offsets/formats from the canonical mapping, rather than duplicating
    // a second storage ABI. This only narrows attributes consumed by the shader;
    // it does not assert reduced physical buffer traffic on a particular GPU.
    auto d = vertexInputDescription();
    std::erase_if(d.attributes, [](const VkVertexInputAttributeDescription& attribute) {
        return attribute.location != 0u && attribute.location != 3u &&
               (attribute.location < 5u || attribute.location > 10u);
    });
    return d;
}

VertexInputDescription waterVertexInputDescription() {
    // Canonical bindings with binding 0 re-strided to the 48-byte WaterVertex.
    // loc 0 position / loc 1 normal keep their canonical offsets (0/12);
    // loc 2 = (coverage, foam), loc 3 = packed colorAndWet (uint).
    auto d=vertexInputDescription();
    d.bindings[0].stride=sizeof(WaterVertex);
    d.attributes.erase(std::remove_if(d.attributes.begin(),d.attributes.end(),[](const auto& a) {
        return a.location==2 || a.location==3 || a.location==4 || a.location==11 || a.location==12;
    }),d.attributes.end());
    d.attributes.push_back({.location=2,.binding=0,.format=VK_FORMAT_R32G32_SFLOAT,
                            .offset=static_cast<std::uint32_t>(offsetof(WaterVertex,coverage))});
    d.attributes.push_back({.location=3,.binding=0,.format=VK_FORMAT_R32_UINT,
                            .offset=static_cast<std::uint32_t>(offsetof(WaterVertex,colorAndWet))});
    return d;
}

VertexInputDescription rigid32VertexInputDescription() {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(11);

    d.bindings[0] = {
        .binding   = 0,
        .stride    = sizeof(RigidVertex32),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    d.bindings[1] = {
        .binding   = kInstanceBinding,
        .stride    = sizeof(InstanceData),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, position)) };
    d.attributes[1] = { .location = 1, .binding = 0,
                        .format   = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, normalPacked)) };
    d.attributes[2] = { .location = 2, .binding = 0,
                        .format   = VK_FORMAT_R32G32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, uv)) };
    d.attributes[3] = { .location = 3, .binding = 0,
                        .format   = VK_FORMAT_R8G8B8A8_UNORM,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, colorRgba8)) };
    d.attributes[4] = { .location = 4, .binding = 0,
                        .format   = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, tangentPacked)) };

    const std::uint32_t modelOff = static_cast<std::uint32_t>(offsetof(InstanceData, model));
    d.attributes[5]  = { .location = 5, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff +  0u };
    d.attributes[6]  = { .location = 6, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff + 16u };
    d.attributes[7]  = { .location = 7, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff + 32u };
    d.attributes[8]  = { .location = 8, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff + 48u };
    d.attributes[9]  = { .location = 9, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                         .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, baseColorTint)) };
    d.attributes[10] = { .location = 10, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                         .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, pbrOverride)) };
    return d;
}

VertexInputDescription rigid32ShadowOpaqueVertexInputDescription() {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(6);

    d.bindings[0] = {
        .binding   = 0,
        .stride    = sizeof(RigidVertex32),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    d.bindings[1] = {
        .binding   = kInstanceBinding,
        .stride    = sizeof(InstanceData),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, position)) };
    const std::uint32_t modelOff = static_cast<std::uint32_t>(offsetof(InstanceData, model));
    d.attributes[1] = { .location = 5, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff +  0u };
    d.attributes[2] = { .location = 6, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff + 16u };
    d.attributes[3] = { .location = 7, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff + 32u };
    d.attributes[4] = { .location = 8, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = modelOff + 48u };
    d.attributes[5] = { .location = 10, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, pbrOverride)) };
    return d;
}

VertexInputDescription rigid32ShadowVertexInputDescription() {
    VertexInputDescription d = rigid32ShadowOpaqueVertexInputDescription();
    d.attributes.resize(9);
    d.attributes[6] = { .location = 2, .binding = 0,
                        .format   = VK_FORMAT_R32G32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, uv)) };
    d.attributes[7] = { .location = 3, .binding = 0,
                        .format   = VK_FORMAT_R8G8B8A8_UNORM,
                        .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, colorRgba8)) };
    d.attributes[8] = { .location = 9, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, baseColorTint)) };
    return d;
}

VertexInputDescription affine64VertexInputDescription(bool rigid32) {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(11);

    d.bindings[0] = {
        .binding   = 0,
        .stride    = static_cast<std::uint32_t>(rigid32 ? sizeof(RigidVertex32) : sizeof(Vertex)),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    d.bindings[1] = {
        .binding   = kInstanceBinding,
        .stride    = sizeof(StaticAffineInstance64),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };

    if (rigid32) {
        d.attributes[0] = { .location = 0, .binding = 0,
                            .format   = VK_FORMAT_R32G32B32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, position)) };
        d.attributes[1] = { .location = 1, .binding = 0,
                            .format   = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, normalPacked)) };
        d.attributes[2] = { .location = 2, .binding = 0,
                            .format   = VK_FORMAT_R32G32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, uv)) };
        d.attributes[3] = { .location = 3, .binding = 0,
                            .format   = VK_FORMAT_R8G8B8A8_UNORM,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, colorRgba8)) };
        d.attributes[4] = { .location = 4, .binding = 0,
                            .format   = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, tangentPacked)) };
    } else {
        d.attributes[0] = { .location = 0, .binding = 0,
                            .format   = VK_FORMAT_R32G32B32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, position)) };
        d.attributes[1] = { .location = 1, .binding = 0,
                            .format   = VK_FORMAT_R32G32B32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, normal)) };
        d.attributes[2] = { .location = 2, .binding = 0,
                            .format   = VK_FORMAT_R32G32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, uv)) };
        d.attributes[3] = { .location = 3, .binding = 0,
                            .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, color)) };
        d.attributes[4] = { .location = 4, .binding = 0,
                            .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, tangent)) };
    }

    d.attributes[5]  = { .location = 5, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                         .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, row0)) };
    d.attributes[6]  = { .location = 6, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                         .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, row1)) };
    d.attributes[7]  = { .location = 7, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                         .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, row2)) };
    d.attributes[8]  = { .location = 8, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R32_UINT,
                         .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, materialSliceAndFlags)) };
    d.attributes[9]  = { .location = 9, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R8G8B8A8_UNORM,
                         .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, baseColorTintRgba8)) };
    d.attributes[10] = { .location = 10, .binding = kInstanceBinding,
                         .format   = VK_FORMAT_R16G16B16A16_SFLOAT,
                         .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, pbrOverrideFp16)) };
    if (!rigid32) {
        // Affine64 changes binding 1 only. The Vertex96 shader still declares
        // joints/weights at 11/12, so retain those canonical binding-0 inputs.
        // Rigid32 has no such fields and its shader compiles them out.
        d.attributes.push_back({ .location = 11, .binding = 0,
            .format = VK_FORMAT_R32G32B32A32_UINT,
            .offset = static_cast<std::uint32_t>(offsetof(Vertex, joints)) });
        d.attributes.push_back({ .location = 12, .binding = 0,
            .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = static_cast<std::uint32_t>(offsetof(Vertex, weights)) });
    }
    return d;
}

VertexInputDescription affine64ShadowOpaqueVertexInputDescription(bool rigid32) {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(5);

    d.bindings[0] = {
        .binding   = 0,
        .stride    = static_cast<std::uint32_t>(rigid32 ? sizeof(RigidVertex32) : sizeof(Vertex)),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    d.bindings[1] = {
        .binding   = kInstanceBinding,
        .stride    = sizeof(StaticAffineInstance64),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(
                            rigid32 ? offsetof(RigidVertex32, position) : offsetof(Vertex, position)) };
    d.attributes[1] = { .location = 5, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, row0)) };
    d.attributes[2] = { .location = 6, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, row1)) };
    d.attributes[3] = { .location = 7, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, row2)) };
    d.attributes[4] = { .location = 10, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R16G16B16A16_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, pbrOverrideFp16)) };
    if (!rigid32) {
        // The canonical shadow shader can still read Vertex96 skin inputs.
        d.attributes.push_back({ .location = 11, .binding = 0,
            .format = VK_FORMAT_R32G32B32A32_UINT,
            .offset = static_cast<std::uint32_t>(offsetof(Vertex, joints)) });
        d.attributes.push_back({ .location = 12, .binding = 0,
            .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = static_cast<std::uint32_t>(offsetof(Vertex, weights)) });
    }
    return d;
}

VertexInputDescription affine64ShadowVertexInputDescription(bool rigid32) {
    VertexInputDescription d = affine64ShadowOpaqueVertexInputDescription(rigid32);
    const std::size_t firstExtra = d.attributes.size();
    d.attributes.resize(firstExtra + 3);
    if (rigid32) {
        d.attributes[firstExtra] = { .location = 2, .binding = 0,
                            .format   = VK_FORMAT_R32G32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, uv)) };
        d.attributes[firstExtra + 1] = { .location = 3, .binding = 0,
                            .format   = VK_FORMAT_R8G8B8A8_UNORM,
                            .offset   = static_cast<std::uint32_t>(offsetof(RigidVertex32, colorRgba8)) };
    } else {
        d.attributes[firstExtra] = { .location = 2, .binding = 0,
                            .format   = VK_FORMAT_R32G32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, uv)) };
        d.attributes[firstExtra + 1] = { .location = 3, .binding = 0,
                            .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                            .offset   = static_cast<std::uint32_t>(offsetof(Vertex, color)) };
    }
    d.attributes[firstExtra + 2] = { .location = 9, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R8G8B8A8_UNORM,
                        .offset   = static_cast<std::uint32_t>(offsetof(StaticAffineInstance64, baseColorTintRgba8)) };
    return d;
}

VertexInputDescription compactVertexInputDescription() {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(11);

    d.bindings[0] = {
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    d.bindings[1] = {
        .binding = kInstanceBinding,
        .stride = sizeof(CompactInstanceData),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, position)) };
    d.attributes[1] = { .location = 1, .binding = 0,
                        .format = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, normal)) };
    d.attributes[2] = { .location = 2, .binding = 0,
                        .format = VK_FORMAT_R32G32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, uv)) };
    d.attributes[3] = { .location = 3, .binding = 0,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, color)) };
    d.attributes[4] = { .location = 4, .binding = 0,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, tangent)) };

    d.attributes[5] = { .location = 5, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, posRadius)) };
    d.attributes[6] = { .location = 6, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, baseColorTint)) };
    d.attributes[7] = { .location = 7, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, pbrOverride)) };
    d.attributes[8] = { .location = 8, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, velocity)) };
    d.attributes[9] = { .location = 11, .binding = 0,
                        .format = VK_FORMAT_R32G32B32A32_UINT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, joints)) };
    d.attributes[10] = { .location = 12, .binding = 0,
                         .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                         .offset = static_cast<std::uint32_t>(offsetof(Vertex, weights)) };
    return d;
}

VertexInputDescription textVertexInputDescription() {
    // text.vert reads 1 per-instance binding (binding 0, 32-byte TextGlyphInstance)
    // and generates [0,1]^2 quad corners procedurally from gl_VertexIndex (0..5):
    //   loc 0  in vec4 inInstNdcRect   (R32G32B32A32_SFLOAT, offset  0)
    //   loc 1  in vec4 inInstAtlasUv   (R16G16B16A16_UNORM,  offset 16)
    //   loc 2  in vec4 inInstColor     (R16G16B16A16_SFLOAT, offset 24)
    VertexInputDescription d{};
    d.bindings.resize(1);
    d.attributes.resize(3);

    d.bindings[0].binding   = 0;
    d.bindings[0].stride    = sizeof(TextGlyphInstance);
    d.bindings[0].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(TextGlyphInstance, ndcRect)) };
    d.attributes[1] = { .location = 1, .binding = 0,
                        .format   = VK_FORMAT_R16G16B16A16_UNORM,
                        .offset   = static_cast<std::uint32_t>(offsetof(TextGlyphInstance, uvRectUnorm)) };
    d.attributes[2] = { .location = 2, .binding = 0,
                        .format   = VK_FORMAT_R16G16B16A16_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(TextGlyphInstance, colorHalf)) };
    return d;
}

VertexInputDescription shadowOpaqueVertexInputDescription() {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(8);

    d.bindings[0].binding   = 0;
    d.bindings[0].stride    = sizeof(Vertex);          // identical stride
    d.bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    d.bindings[1].binding   = kInstanceBinding;
    d.bindings[1].stride    = sizeof(InstanceData);    // identical stride
    d.bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, position)) };

    const std::uint32_t modelOff = static_cast<std::uint32_t>(offsetof(InstanceData, model));
    d.attributes[1] = { .location = 5, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff +  0u };
    d.attributes[2] = { .location = 6, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff + 16u };
    d.attributes[3] = { .location = 7, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff + 32u };
    d.attributes[4] = { .location = 8, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = modelOff + 48u };
    d.attributes[5] = { .location = 10, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, pbrOverride)) };
    d.attributes[6] = { .location = 11, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_UINT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, joints)) };
    d.attributes[7] = { .location = 12, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, weights)) };
    return d;
}

VertexInputDescription shadowVertexInputDescription() {
    VertexInputDescription d = shadowOpaqueVertexInputDescription();
    d.attributes.resize(11);

    d.attributes[8] = { .location = 2, .binding = 0,
                        .format   = VK_FORMAT_R32G32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, uv)) };
    d.attributes[9] = { .location = 3, .binding = 0,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, color)) };
    d.attributes[10] = { .location = 9, .binding = kInstanceBinding,
                        .format   = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset   = static_cast<std::uint32_t>(offsetof(InstanceData, baseColorTint)) };
    return d;
}

VertexInputDescription compactShadowOpaqueVertexInputDescription() {
    VertexInputDescription d{};
    d.bindings.resize(2);
    d.attributes.resize(6);

    d.bindings[0] = {
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    d.bindings[1] = {
        .binding = kInstanceBinding,
        .stride = sizeof(CompactInstanceData),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };

    d.attributes[0] = { .location = 0, .binding = 0,
                        .format = VK_FORMAT_R32G32B32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, position)) };
    d.attributes[1] = { .location = 5, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, posRadius)) };
    d.attributes[2] = { .location = 7, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, pbrOverride)) };
    d.attributes[3] = { .location = 8, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, velocity)) };
    d.attributes[4] = { .location = 11, .binding = 0,
                        .format = VK_FORMAT_R32G32B32A32_UINT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, joints)) };
    d.attributes[5] = { .location = 12, .binding = 0,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, weights)) };
    return d;
}

VertexInputDescription compactShadowVertexInputDescription() {
    VertexInputDescription d = compactShadowOpaqueVertexInputDescription();
    d.attributes.resize(9);

    d.attributes[6] = { .location = 2, .binding = 0,
                        .format = VK_FORMAT_R32G32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, uv)) };
    d.attributes[7] = { .location = 3, .binding = 0,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(Vertex, color)) };
    d.attributes[8] = { .location = 6, .binding = kInstanceBinding,
                        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                        .offset = static_cast<std::uint32_t>(offsetof(CompactInstanceData, baseColorTint)) };
    return d;
}

namespace {

// Shared by the owning constructor and updateDynamic(): bounding sphere from
// the vertex AABB centre, and a single whole-mesh chunk when none is supplied.
void computeMeshBoundsAndChunks(const Vertex* vertices,
                                std::uint32_t vertexCount,
                                std::uint32_t indexCount,
                                std::vector<MeshChunk> chunks,
                                math::BoundingSphere& outBounds,
                                std::vector<MeshChunk>& outChunks) {
    outBounds = {};
    if (vertexCount > 0 && vertices != nullptr) {
        math::vec3 minP = vertices[0].position;
        math::vec3 maxP = vertices[0].position;
        for (std::uint32_t i = 1; i < vertexCount; ++i) {
            const math::vec3& p = vertices[i].position;
            if (p.x < minP.x) minP.x = p.x;
            if (p.y < minP.y) minP.y = p.y;
            if (p.z < minP.z) minP.z = p.z;
            if (p.x > maxP.x) maxP.x = p.x;
            if (p.y > maxP.y) maxP.y = p.y;
            if (p.z > maxP.z) maxP.z = p.z;
        }
        outBounds.center = (minP + maxP) * 0.5f;
        float maxDistSq = 0.0f;
        for (std::uint32_t i = 0; i < vertexCount; ++i) {
            const math::vec3 d = vertices[i].position - outBounds.center;
            const float distSq = d.x * d.x + d.y * d.y + d.z * d.z;
            if (distSq > maxDistSq) maxDistSq = distSq;
        }
        outBounds.radius = std::sqrt(maxDistSq);
    }

    if (chunks.empty() && indexCount > 0) {
        outChunks.clear();
        outChunks.push_back({0, indexCount, outBounds});
    } else {
        outChunks = std::move(chunks);
    }
}

// Same admission as the owning constructor: non-null arrays, chunk spans
// within the index buffer and every index within the vertex array.
void requireReadableMeshArrays(const Vertex* vertices, std::size_t vertexCount,
                               const std::uint32_t* indices, std::size_t indexCount,
                               std::span<const MeshChunk> chunks) {
    if (!vertices || !indices) {
        throw std::invalid_argument("Mesh: readable vertex and index arrays are required");
    }
    requireMeshChunkRanges(chunks, indexCount);
    for (std::size_t i = 0; i < indexCount; ++i) {
        if (indices[i] >= vertexCount) {
            throw std::invalid_argument("Mesh: index exceeds vertex array");
        }
    }
}

} // namespace

Mesh::Mesh(Context& ctx,
           const Vertex* vertices, std::size_t vertexCount,
           const std::uint32_t* indices, std::size_t indexCount,
           MeshVertexFormat format,
           bool async,
           std::vector<MeshChunk> chunks)
    : m_vertexCount(checkedMeshElementCount(
          vertexCount,
          format == MeshVertexFormat::Rigid32 ? sizeof(RigidVertex32) : sizeof(Vertex))),
      m_indexCount(checkedMeshElementCount(indexCount, sizeof(std::uint32_t))),
      m_vertexFormat(format) {
    if (format != MeshVertexFormat::Canonical && format != MeshVertexFormat::Rigid32) {
        throw std::invalid_argument("Mesh: owning constructor supports Canonical or Rigid32 vertex format");
    }

    requireReadableMeshArrays(vertices, vertexCount, indices, indexCount, chunks);

    const VkDeviceSize vboBytes = static_cast<VkDeviceSize>(vertexStride()) * vertexCount;
    const VkDeviceSize iboBytes = sizeof(std::uint32_t) * indexCount;

    m_vbo = std::make_shared<Buffer>(ctx, vboBytes,
                                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                      BufferLocation::DeviceLocal);
    m_ibo = std::make_shared<Buffer>(ctx, iboBytes,
                                      VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                      BufferLocation::DeviceLocal);

    if (!async) {
        if (format == MeshVertexFormat::Rigid32) {
            std::vector<RigidVertex32> packed(vertexCount);
            for (std::size_t i = 0; i < vertexCount; ++i) {
                packed[i] = packRigidVertex32(vertices[i]);
            }
            m_vbo->uploadStaged(packed.data(), vboBytes);
        } else {
            m_vbo->uploadStaged(vertices, vboBytes);
        }
        m_ibo->uploadStaged(indices, iboBytes);
    }

    computeMeshBoundsAndChunks(vertices, m_vertexCount, m_indexCount,
                               std::move(chunks), m_bounds, m_chunks);
}

Mesh::Mesh(Context& ctx,
           std::shared_ptr<Buffer> sharedVbo,
           std::shared_ptr<Buffer> sharedIbo,
           const Vertex* vertices, std::size_t vertexCount,
           const std::uint32_t* indices, std::size_t indexCount,
           std::int32_t baseVertex,
           std::uint32_t baseFirstIndex,
           MeshVertexFormat format,
           std::vector<MeshChunk> chunks)
    : m_vbo(std::move(sharedVbo)),
      m_ibo(std::move(sharedIbo)),
      m_vertexCount(checkedMeshElementCount(
          vertexCount,
          format == MeshVertexFormat::Rigid32 ? sizeof(RigidVertex32) : sizeof(Vertex))),
      m_indexCount(checkedMeshElementCount(indexCount, sizeof(std::uint32_t))),
      m_baseVertex(baseVertex),
      m_baseFirstIndex(baseFirstIndex),
      m_vertexFormat(format) {
    if (format != MeshVertexFormat::Canonical && format != MeshVertexFormat::Rigid32) {
        throw std::invalid_argument("Mesh: suballocated constructor supports Canonical or Rigid32 vertex format");
    }
    if (baseVertex < 0 ||
        static_cast<std::uint64_t>(baseVertex) + m_vertexCount >
            static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()) ||
        baseFirstIndex > std::numeric_limits<std::uint32_t>::max() - m_indexCount) {
        throw std::invalid_argument("Mesh: suballocated baseVertex or baseFirstIndex exceeds 32-bit draw ABI");
    }
    requireReadableMeshArrays(vertices, vertexCount, indices, indexCount, chunks);
    const VkDeviceSize requiredVboEnd =
        static_cast<VkDeviceSize>(static_cast<std::uint64_t>(baseVertex) + m_vertexCount) *
        static_cast<VkDeviceSize>(vertexStride());
    const VkDeviceSize requiredIboEnd =
        static_cast<VkDeviceSize>(static_cast<std::uint64_t>(baseFirstIndex) + m_indexCount) *
        sizeof(std::uint32_t);
    if (!m_vbo || !m_ibo || !m_vbo->belongsTo(ctx) || !m_ibo->belongsTo(ctx) ||
        m_vbo->handle() == VK_NULL_HANDLE || m_ibo->handle() == VK_NULL_HANDLE ||
        (m_vbo->usage() & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) == 0 ||
        (m_ibo->usage() & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) == 0 ||
        requiredVboEnd > m_vbo->size() || requiredIboEnd > m_ibo->size()) {
        throw std::invalid_argument("Mesh: shared buffers lack live handles, binding usage or slice coverage");
    }
    computeMeshBoundsAndChunks(vertices, m_vertexCount, m_indexCount,
                               std::move(chunks), m_bounds, m_chunks);
}

Mesh::Mesh(Context& ctx,
           const Vertex* vertices, std::size_t vertexCount,
           const std::uint32_t* indices, std::size_t indexCount,
           bool async,
           std::vector<MeshChunk> chunks)
    : Mesh(ctx, vertices, vertexCount, indices, indexCount,
           MeshVertexFormat::Canonical, async, std::move(chunks)) {}

void Mesh::updateDynamic(Context& ctx,
                         const Vertex* vertices, std::size_t vertexCount,
                         const std::uint32_t* indices, std::size_t indexCount,
                         std::vector<MeshChunk> chunks) {
    // Admit everything before touching any member so a rejected update leaves
    // the previous geometry intact.
    const std::uint32_t admittedVertices = checkedMeshElementCount(vertexCount, sizeof(Vertex));
    const std::uint32_t admittedIndices  = checkedMeshElementCount(indexCount, sizeof(std::uint32_t));
    requireReadableMeshArrays(vertices, vertexCount, indices, indexCount, chunks);

    const VkDeviceSize vboBytes = sizeof(Vertex) * static_cast<VkDeviceSize>(admittedVertices);
    const VkDeviceSize iboBytes = sizeof(std::uint32_t) * static_cast<VkDeviceSize>(admittedIndices);

    if (!m_vbo || m_vbo->location() != BufferLocation::HostVisible ||
        m_vbo->size() < vboBytes || !m_vbo->belongsTo(ctx)) {
        const VkDeviceSize prevCap = m_vbo ? m_vbo->size() : VkDeviceSize{0};
        const VkDeviceSize grownCap = prevCap + (prevCap / 2U);
        const VkDeviceSize minCap = sizeof(Vertex) * 512U;
        const VkDeviceSize newCap = std::max({vboBytes, grownCap, minCap});
        m_vbo = std::make_shared<Buffer>(
            ctx, newCap,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            BufferLocation::HostVisible);
    }
    m_vbo->write(vertices, vboBytes, 0);

    if (!m_ibo || m_ibo->location() != BufferLocation::HostVisible ||
        m_ibo->size() < iboBytes || !m_ibo->belongsTo(ctx)) {
        const VkDeviceSize prevCap = m_ibo ? m_ibo->size() : VkDeviceSize{0};
        const VkDeviceSize grownCap = prevCap + (prevCap / 2U);
        const VkDeviceSize minCap = sizeof(std::uint32_t) * 1536U;
        const VkDeviceSize newCap = std::max({iboBytes, grownCap, minCap});
        m_ibo = std::make_shared<Buffer>(
            ctx, newCap,
            VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            BufferLocation::HostVisible);
    }
    m_ibo->write(indices, iboBytes, 0);

    m_vboRef = nullptr;
    m_iboRef = nullptr;
    m_vertexFormat = MeshVertexFormat::Canonical;
    m_vertexCount = admittedVertices;
    m_indexCount = admittedIndices;
    m_baseVertex = 0;
    m_baseFirstIndex = 0;
    computeMeshBoundsAndChunks(vertices, m_vertexCount, m_indexCount,
                               std::move(chunks), m_bounds, m_chunks);
}

std::unique_ptr<Mesh> Mesh::makeDynamic(
    Context& ctx,
    std::span<const Vertex> vertices,
    std::span<const std::uint32_t> indices,
    std::vector<MeshChunk> chunks) {
    std::unique_ptr<Mesh> mesh(new Mesh());
    mesh->updateDynamic(ctx, vertices, indices, std::move(chunks));
    return mesh;
}

Mesh::Mesh(Context& ctx, Buffer* vboRef, Buffer* iboRef,
           std::size_t vertexCount, std::size_t indexCount,
           std::vector<MeshChunk> chunks)
    : m_vboRef(vboRef),
      m_iboRef(iboRef),
      m_vertexCount(checkedMeshElementCount(vertexCount, sizeof(Vertex))),
      m_indexCount(checkedMeshElementCount(indexCount, sizeof(std::uint32_t))),
      m_chunks(std::move(chunks)) {
    (void)ctx;
    requireMeshBufferCoverage(vboRef, iboRef, vertexCount, indexCount);
    requireMeshChunkRanges(m_chunks, indexCount);
    if (m_chunks.empty()) {
        m_chunks.push_back({0U, m_indexCount, m_bounds});
    }
}

void Mesh::draw(VkCommandBuffer cmd, std::uint32_t instanceCount) const {
    VkBuffer    vbo  = vertexBuffer();
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbo, &off);
    vkCmdBindIndexBuffer  (cmd, indexBuffer(), 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed      (cmd, m_indexCount, instanceCount, m_baseFirstIndex, m_baseVertex, 0);
}

// ─── Built-in cube ────────────────────────────────────────────────────────
// Side length 2 (vertices at ±1). 4 vertices per face × 6 faces = 24 verts;
// 2 tris × 3 indices × 6 faces = 36 indices. Each face has its own normal
// and an own corner-set of UVs (0..1 across the face).
Mesh Mesh::makeCube(Context& ctx) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    const vec4 white(1.0f);
    auto V = [&](float x, float y, float z, vec3 n, vec2 uv) {
        return Vertex{ vec3(x, y, z), n, uv, white };
    };

    const vec3 nPosX( 1,  0,  0), nNegX(-1,  0,  0);
    const vec3 nPosY( 0,  1,  0), nNegY( 0, -1,  0);
    const vec3 nPosZ( 0,  0,  1), nNegZ( 0,  0, -1);

    // For each face, list the 4 corners CCW seen from outside the cube.
    // The pipeline default front-face is CW (paired with the Vulkan
    // Y-flipped projection per principle P6). So inside the index buffer
    // we emit indices in CW order as seen from the eye.
    const std::vector<Vertex> v = {
        // +X face
        V( 1, -1, -1, nPosX, vec2(0, 0)),
        V( 1,  1, -1, nPosX, vec2(0, 1)),
        V( 1,  1,  1, nPosX, vec2(1, 1)),
        V( 1, -1,  1, nPosX, vec2(1, 0)),
        // -X face
        V(-1, -1,  1, nNegX, vec2(0, 0)),
        V(-1,  1,  1, nNegX, vec2(0, 1)),
        V(-1,  1, -1, nNegX, vec2(1, 1)),
        V(-1, -1, -1, nNegX, vec2(1, 0)),
        // +Y face
        V(-1,  1, -1, nPosY, vec2(0, 0)),
        V(-1,  1,  1, nPosY, vec2(0, 1)),
        V( 1,  1,  1, nPosY, vec2(1, 1)),
        V( 1,  1, -1, nPosY, vec2(1, 0)),
        // -Y face
        V(-1, -1,  1, nNegY, vec2(0, 0)),
        V(-1, -1, -1, nNegY, vec2(0, 1)),
        V( 1, -1, -1, nNegY, vec2(1, 1)),
        V( 1, -1,  1, nNegY, vec2(1, 0)),
        // +Z face (front, looking down -Z)
        V(-1, -1,  1, nPosZ, vec2(0, 0)),
        V(-1,  1,  1, nPosZ, vec2(0, 1)),
        V( 1,  1,  1, nPosZ, vec2(1, 1)),
        V( 1, -1,  1, nPosZ, vec2(1, 0)),
        // -Z face
        V( 1, -1, -1, nNegZ, vec2(0, 0)),
        V( 1,  1, -1, nNegZ, vec2(0, 1)),
        V(-1,  1, -1, nNegZ, vec2(1, 1)),
        V(-1, -1, -1, nNegZ, vec2(1, 0)),
    };

    // CCW winding from outside, eye sees back-of-cube as CW (after the
    // Y-flip projection). Each face is two tris: (0,1,2) and (0,2,3).
    std::vector<std::uint32_t> idx;
    idx.reserve(36);
    for (std::uint32_t f = 0; f < 6; ++f) {
        const std::uint32_t base = f * 4;
        idx.push_back(base + 0);
        idx.push_back(base + 1);
        idx.push_back(base + 2);
        idx.push_back(base + 0);
        idx.push_back(base + 2);
        idx.push_back(base + 3);
    }
    return Mesh(ctx, v, idx);
}

// ─── UV sphere ────────────────────────────────────────────────────────────
// Spherical-coords parameterisation. We *duplicate* the seam meridian
// (j == meridians) so UVs go from 0 to 1 cleanly; without the duplicate
// you'd get a "wrap" artifact where the texture compresses to zero width.
// Pole vertices are also duplicated per-meridian to give each polar quad
// a distinct UV anchor; they all share position but not UV.
Mesh Mesh::makeSphere(Context& ctx,
                       float radius,
                       std::uint32_t meridians,
                       std::uint32_t parallels) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    if (meridians < 3 || parallels < 2) {
        throw std::runtime_error("Mesh::makeSphere: meridians >= 3 and parallels >= 2 required");
    }

    const float pi = 3.14159265358979323846f;
    const std::uint32_t cols = meridians + 1;  // +1 seam duplicate
    const std::uint32_t rows = parallels + 1;
    const vec4 white(1.0f);

    std::vector<Vertex> v;
    v.reserve(rows * cols);

    for (std::uint32_t i = 0; i < rows; ++i) {
        const float t   = float(i) / float(parallels);     // 0 = north pole, 1 = south
        const float th  = pi * t;
        const float st  = std::sin(th);
        const float ct  = std::cos(th);
        for (std::uint32_t j = 0; j < cols; ++j) {
            const float u  = float(j) / float(meridians);   // 0..1 around equator
            const float ph = 2.0f * pi * u;
            const float sp = std::sin(ph);
            const float cp = std::cos(ph);

            const vec3 nrm = vec3(st * cp, ct, st * sp);
            const vec3 pos = nrm * radius;
            const vec2 uv  = vec2(u, t);
            // Tangent is along the +φ direction; handedness +1 makes the
            // bitangent N × T (i.e. -∂/∂θ).
            const vec4 tan = vec4(-sp, 0.0f, cp, 1.0f);
            v.push_back(Vertex{ pos, nrm, uv, white, tan });
        }
    }

    std::vector<std::uint32_t> idx;
    idx.reserve(parallels * meridians * 6);
    for (std::uint32_t i = 0; i < parallels; ++i) {
        for (std::uint32_t j = 0; j < meridians; ++j) {
            const std::uint32_t a = i * cols + j;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + cols + 1;
            const std::uint32_t d = a + cols;
            // Outward-CCW: (i,j) → (i,j+1) → (i+1,j+1) → (i+1,j)
            idx.push_back(a); idx.push_back(b); idx.push_back(c);
            idx.push_back(a); idx.push_back(c); idx.push_back(d);
        }
    }
    return Mesh(ctx, v, idx);
}

// ─── Plane ────────────────────────────────────────────────────────────────
// XZ plane, normal +Y, centred at origin. `subdivisions` = 1 → a single
// quad; > 1 → an N×N grid (handy for vertex displacement experiments).
Mesh Mesh::makePlane(Context& ctx, float size, std::uint32_t subdivisions) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    if (subdivisions == 0) subdivisions = 1;

    const std::uint32_t N = subdivisions;
    const float half = 0.5f * size;
    const vec3 normal(0.0f, 1.0f, 0.0f);
    const vec4 tangent(1.0f, 0.0f, 0.0f, 1.0f);
    const vec4 white(1.0f);

    std::vector<Vertex> v;
    v.reserve((N + 1) * (N + 1));
    for (std::uint32_t iz = 0; iz <= N; ++iz) {
        const float fz = float(iz) / float(N);
        for (std::uint32_t ix = 0; ix <= N; ++ix) {
            const float fx = float(ix) / float(N);
            const vec3 p( -half + fx * size, 0.0f, -half + fz * size );
            const vec2 uv( fx, fz );
            v.push_back(Vertex{ p, normal, uv, white, tangent });
        }
    }

    std::vector<std::uint32_t> idx;
    idx.reserve(N * N * 6);
    auto vi = [&](std::uint32_t ix, std::uint32_t iz) {
        return iz * (N + 1) + ix;
    };
    // Outward-CCW seen from +Y: (ix,iz) → (ix,iz+1) → (ix+1,iz+1) → (ix+1,iz)
    for (std::uint32_t iz = 0; iz < N; ++iz) {
        for (std::uint32_t ix = 0; ix < N; ++ix) {
            const std::uint32_t a = vi(ix,     iz    );
            const std::uint32_t b = vi(ix,     iz + 1);
            const std::uint32_t c = vi(ix + 1, iz + 1);
            const std::uint32_t d = vi(ix + 1, iz    );
            idx.push_back(a); idx.push_back(b); idx.push_back(c);
            idx.push_back(a); idx.push_back(c); idx.push_back(d);
        }
    }
    return Mesh(ctx, v, idx);
}

// ─── Capped cylinder ──────────────────────────────────────────────────────
// Y-aligned. Side has its own ring of vertices (smooth normals around the
// circumference, hard crease at the cap edge); each cap also has its own
// ring (so cap normals are flat ±Y). Total verts = 4·radial + 2 (centres).
Mesh Mesh::makeCylinder(Context& ctx,
                         float radius,
                         float height,
                         std::uint32_t radialSegments) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    if (radialSegments < 3) {
        throw std::runtime_error("Mesh::makeCylinder: radialSegments >= 3 required");
    }

    const float pi = 3.14159265358979323846f;
    const float halfH = 0.5f * height;
    const std::uint32_t S = radialSegments;
    const std::uint32_t cols = S + 1;  // +1 seam duplicate for clean UVs
    const vec4 white(1.0f);

    std::vector<Vertex> v;
    v.reserve(2 * cols + 2 * cols + 2);  // side(2 rings) + caps(2 rings) + 2 centres

    // ─── Side ring vertices: bottom row first, then top row ──────────────
    const std::uint32_t sideBottomBase = 0;
    for (std::uint32_t j = 0; j < cols; ++j) {
        const float u  = float(j) / float(S);
        const float ph = 2.0f * pi * u;
        const float cp = std::cos(ph);
        const float sp = std::sin(ph);
        const vec3 n(cp, 0.0f, sp);
        const vec3 p(radius * cp, -halfH, radius * sp);
        const vec4 tan(-sp, 0.0f, cp, 1.0f);
        v.push_back(Vertex{ p, n, vec2(u, 0.0f), white, tan });
    }
    const std::uint32_t sideTopBase = static_cast<std::uint32_t>(v.size());
    for (std::uint32_t j = 0; j < cols; ++j) {
        const float u  = float(j) / float(S);
        const float ph = 2.0f * pi * u;
        const float cp = std::cos(ph);
        const float sp = std::sin(ph);
        const vec3 n(cp, 0.0f, sp);
        const vec3 p(radius * cp, halfH, radius * sp);
        const vec4 tan(-sp, 0.0f, cp, 1.0f);
        v.push_back(Vertex{ p, n, vec2(u, 1.0f), white, tan });
    }

    // ─── Top cap ring + centre (normal +Y) ───────────────────────────────
    const std::uint32_t topCapRingBase = static_cast<std::uint32_t>(v.size());
    const vec3 nUp(0.0f, 1.0f, 0.0f);
    const vec4 tanX(1.0f, 0.0f, 0.0f, 1.0f);
    for (std::uint32_t j = 0; j < cols; ++j) {
        const float u  = float(j) / float(S);
        const float ph = 2.0f * pi * u;
        const float cp = std::cos(ph);
        const float sp = std::sin(ph);
        const vec3 p(radius * cp, halfH, radius * sp);
        const vec2 uv(0.5f + 0.5f * cp, 0.5f + 0.5f * sp);
        v.push_back(Vertex{ p, nUp, uv, white, tanX });
    }
    const std::uint32_t topCenterIdx = static_cast<std::uint32_t>(v.size());
    v.push_back(Vertex{ vec3(0.0f, halfH, 0.0f), nUp, vec2(0.5f, 0.5f), white, tanX });

    // ─── Bottom cap ring + centre (normal -Y) ────────────────────────────
    const std::uint32_t botCapRingBase = static_cast<std::uint32_t>(v.size());
    const vec3 nDn(0.0f, -1.0f, 0.0f);
    for (std::uint32_t j = 0; j < cols; ++j) {
        const float u  = float(j) / float(S);
        const float ph = 2.0f * pi * u;
        const float cp = std::cos(ph);
        const float sp = std::sin(ph);
        const vec3 p(radius * cp, -halfH, radius * sp);
        const vec2 uv(0.5f + 0.5f * cp, 0.5f - 0.5f * sp);
        v.push_back(Vertex{ p, nDn, uv, white, tanX });
    }
    const std::uint32_t botCenterIdx = static_cast<std::uint32_t>(v.size());
    v.push_back(Vertex{ vec3(0.0f, -halfH, 0.0f), nDn, vec2(0.5f, 0.5f), white, tanX });

    // ─── Indices ─────────────────────────────────────────────────────────
    std::vector<std::uint32_t> idx;
    idx.reserve(S * 6 + S * 3 + S * 3);

    // Side: outward-CCW per analysis: bottom-left, top-left, top-right, top-right, bottom-right, bottom-left
    for (std::uint32_t j = 0; j < S; ++j) {
        const std::uint32_t b0 = sideBottomBase + j;
        const std::uint32_t b1 = sideBottomBase + j + 1;
        const std::uint32_t t0 = sideTopBase    + j;
        const std::uint32_t t1 = sideTopBase    + j + 1;
        idx.push_back(b0); idx.push_back(t0); idx.push_back(t1);
        idx.push_back(b0); idx.push_back(t1); idx.push_back(b1);
    }

    // Top cap: center → ring(j+1) → ring(j) is CCW seen from +Y (above).
    for (std::uint32_t j = 0; j < S; ++j) {
        const std::uint32_t r0 = topCapRingBase + j;
        const std::uint32_t r1 = topCapRingBase + j + 1;
        idx.push_back(topCenterIdx); idx.push_back(r1); idx.push_back(r0);
    }
    // Bottom cap: center → ring(j) → ring(j+1) is CCW seen from -Y (below).
    for (std::uint32_t j = 0; j < S; ++j) {
        const std::uint32_t r0 = botCapRingBase + j;
        const std::uint32_t r1 = botCapRingBase + j + 1;
        idx.push_back(botCenterIdx); idx.push_back(r0); idx.push_back(r1);
    }

    return Mesh(ctx, v, idx);
}

// ─── Bottle (surface of revolution) ───────────────────────────────────────
// 5-point profile around Y-axis with smoothed per-ring normals (averaged
// from incoming + outgoing segment normals so the shoulder reads as a
// rounded transition rather than a hard crease). Bottom + mouth are closed
// flat caps so the mesh is watertight — important for translucent IoR
// refraction (an open mouth would sample the captured opaque scene
// through the inside of the neck, reading as glitchy).
Mesh Mesh::makeBottle(Context& ctx,
                       float bodyRadius,
                       float neckRadius,
                       float height,
                       std::uint32_t radialSegments) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    if (radialSegments < 3) {
        throw std::runtime_error("Mesh::makeBottle: radialSegments >= 3 required");
    }
    if (bodyRadius <= 0.0f || neckRadius <= 0.0f || height <= 0.0f) {
        throw std::runtime_error("Mesh::makeBottle: positive radii and height required");
    }

    const float pi    = 3.14159265358979323846f;
    const float halfH = 0.5f * height;
    const std::uint32_t S    = radialSegments;
    const std::uint32_t cols = S + 1;          // +1 seam duplicate for clean UVs
    const vec4 white(1.0f);

    // Profile points (radius, y), bottom → top. y in [-halfH, +halfH].
    struct P { float r; float y; };
    const std::array<P, 5> profile = {{
        { bodyRadius,         -halfH                       },  // 0: bottom edge
        { bodyRadius,         -halfH + 0.65f * height      },  // 1: top of straight body
        { neckRadius * 1.10f, -halfH + 0.78f * height      },  // 2: shoulder taper
        { neckRadius,         -halfH + 0.85f * height      },  // 3: bottom of neck
        { neckRadius,          halfH                       },  // 4: closed mouth
    }};

    // Cumulative arc length along the profile → V coordinate in [0, 1].
    std::array<float, 5> vCoord{};
    float totalLen = 0.0f;
    for (std::size_t i = 1; i < profile.size(); ++i) {
        const float dr = profile[i].r - profile[i-1].r;
        const float dy = profile[i].y - profile[i-1].y;
        totalLen += std::sqrt(dr*dr + dy*dy);
        vCoord[i] = totalLen;
    }
    if (totalLen > 0.0f) {
        for (auto& vc : vCoord) vc /= totalLen;
    }

    // Profile-space outward normal at ring i. For a segment (r0,y0)→(r1,y1)
    // the outward 2D normal is (dy, -dr) normalised; smooth-shaded rings
    // average the segments meeting at the ring.
    auto segN = [](P a, P b) {
        const float dr = b.r - a.r;
        const float dy = b.y - a.y;
        const float L  = std::sqrt(dr*dr + dy*dy);
        if (L < 1e-6f) return vec2(1.0f, 0.0f);
        return vec2(dy / L, -dr / L);
    };
    auto profileNormal = [&](std::size_t i) -> vec2 {
        if (i == 0)                     return segN(profile[0], profile[1]);
        if (i == profile.size() - 1)    return segN(profile[i-1], profile[i]);
        const vec2 a = segN(profile[i-1], profile[i]);
        const vec2 b = segN(profile[i],   profile[i+1]);
        const vec2 sum(a.x + b.x, a.y + b.y);
        const float L = std::sqrt(sum.x*sum.x + sum.y*sum.y);
        if (L < 1e-6f) return a;
        return vec2(sum.x / L, sum.y / L);
    };

    std::vector<Vertex>        v;
    std::vector<std::uint32_t> idx;
    v.reserve(profile.size() * cols + 2 * cols + 2);
    idx.reserve((profile.size() - 1) * S * 6 + S * 6);

    // ─── Side rings (one per profile point, smoothed normals) ────────────
    for (std::size_t i = 0; i < profile.size(); ++i) {
        const vec2 pn = profileNormal(i);
        for (std::uint32_t j = 0; j < cols; ++j) {
            const float u  = float(j) / float(S);
            const float ph = 2.0f * pi * u;
            const float cp = std::cos(ph);
            const float sp = std::sin(ph);
            const vec3 p(profile[i].r * cp, profile[i].y, profile[i].r * sp);
            const vec3 n(pn.x * cp,         pn.y,         pn.x * sp);
            const vec4 tan(-sp, 0.0f, cp, 1.0f);
            v.push_back(Vertex{ p, n, vec2(u, vCoord[i]), white, tan });
        }
    }
    // Side indices: between ring i and ring i+1, S quads each.
    for (std::size_t i = 0; i + 1 < profile.size(); ++i) {
        const std::uint32_t r0 = static_cast<std::uint32_t>(i * cols);
        const std::uint32_t r1 = static_cast<std::uint32_t>((i + 1) * cols);
        for (std::uint32_t j = 0; j < S; ++j) {
            idx.push_back(r0 + j);     idx.push_back(r1 + j);     idx.push_back(r1 + j + 1);
            idx.push_back(r0 + j);     idx.push_back(r1 + j + 1); idx.push_back(r0 + j + 1);
        }
    }

    // ─── Bottom cap (radius = bodyRadius, normal -Y) ─────────────────────
    const std::uint32_t botRingBase = static_cast<std::uint32_t>(v.size());
    {
        const vec3 nDn(0.0f, -1.0f, 0.0f);
        const vec4 tanX(1.0f, 0.0f, 0.0f, 1.0f);
        for (std::uint32_t j = 0; j < cols; ++j) {
            const float u  = float(j) / float(S);
            const float ph = 2.0f * pi * u;
            const float cp = std::cos(ph);
            const float sp = std::sin(ph);
            const vec3 p(bodyRadius * cp, -halfH, bodyRadius * sp);
            const vec2 uv(0.5f + 0.5f * cp, 0.5f - 0.5f * sp);
            v.push_back(Vertex{ p, nDn, uv, white, tanX });
        }
    }
    const std::uint32_t botCenterIdx = static_cast<std::uint32_t>(v.size());
    v.push_back(Vertex{
        vec3(0.0f, -halfH, 0.0f),
        vec3(0.0f, -1.0f, 0.0f),
        vec2(0.5f, 0.5f), white, vec4(1.0f, 0.0f, 0.0f, 1.0f) });
    for (std::uint32_t j = 0; j < S; ++j) {
        const std::uint32_t r0 = botRingBase + j;
        const std::uint32_t r1 = botRingBase + j + 1;
        idx.push_back(botCenterIdx); idx.push_back(r0); idx.push_back(r1);
    }

    // ─── Top (mouth) cap (radius = neckRadius, normal +Y) ────────────────
    const std::uint32_t topRingBase = static_cast<std::uint32_t>(v.size());
    {
        const vec3 nUp(0.0f, 1.0f, 0.0f);
        const vec4 tanX(1.0f, 0.0f, 0.0f, 1.0f);
        for (std::uint32_t j = 0; j < cols; ++j) {
            const float u  = float(j) / float(S);
            const float ph = 2.0f * pi * u;
            const float cp = std::cos(ph);
            const float sp = std::sin(ph);
            const vec3 p(neckRadius * cp, halfH, neckRadius * sp);
            const vec2 uv(0.5f + 0.5f * cp, 0.5f + 0.5f * sp);
            v.push_back(Vertex{ p, nUp, uv, white, tanX });
        }
    }
    const std::uint32_t topCenterIdx = static_cast<std::uint32_t>(v.size());
    v.push_back(Vertex{
        vec3(0.0f, halfH, 0.0f),
        vec3(0.0f, 1.0f, 0.0f),
        vec2(0.5f, 0.5f), white, vec4(1.0f, 0.0f, 0.0f, 1.0f) });
    for (std::uint32_t j = 0; j < S; ++j) {
        const std::uint32_t r0 = topRingBase + j;
        const std::uint32_t r1 = topRingBase + j + 1;
        idx.push_back(topCenterIdx); idx.push_back(r1); idx.push_back(r0);
    }

    return Mesh(ctx, v, idx);
}

// ─── Torus ────────────────────────────────────────────────────────────────
// Lying in the XZ plane, main axis is Y. 
Mesh Mesh::makeTorus(Context& ctx,
                      float mainRadius,
                      float tubeRadius,
                      std::uint32_t mainSegments,
                      std::uint32_t tubeSegments) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    if (mainSegments < 3 || tubeSegments < 3) {
        throw std::runtime_error("Mesh::makeTorus: mainSegments >= 3 and tubeSegments >= 3 required");
    }

    const float pi = 3.14159265358979323846f;
    const std::uint32_t cols = mainSegments + 1; // +1 seam duplicate for U
    const std::uint32_t rows = tubeSegments + 1; // +1 seam duplicate for V
    const vec4 white(1.0f);

    std::vector<Vertex> v;
    v.reserve(rows * cols);

    for (std::uint32_t i = 0; i < rows; ++i) {
        const float vCoord = float(i) / float(tubeSegments); // 0..1 around the tube
        const float ph = 2.0f * pi * vCoord;
        const float cph = std::cos(ph);
        const float sph = std::sin(ph);

        for (std::uint32_t j = 0; j < cols; ++j) {
            const float uCoord = float(j) / float(mainSegments); // 0..1 around the main axis
            const float th = 2.0f * pi * uCoord;
            const float cth = std::cos(th);
            const float sth = std::sin(th);

            // Position
            const float x = (mainRadius + tubeRadius * cph) * cth;
            const float y = tubeRadius * sph;
            const float z = (mainRadius + tubeRadius * cph) * sth;
            const vec3 pos(x, y, z);

            // Normal is just the direction from the center of the tube to the surface point
            const vec3 nrm(cph * cth, sph, cph * sth);
            const vec2 uv(uCoord, vCoord);
            
            // Tangent along U direction
            const vec4 tan(-sth, 0.0f, cth, 1.0f);

            v.push_back(Vertex{ pos, nrm, uv, white, tan });
        }
    }

    std::vector<std::uint32_t> idx;
    idx.reserve(tubeSegments * mainSegments * 6);
    
    for (std::uint32_t i = 0; i < tubeSegments; ++i) {
        for (std::uint32_t j = 0; j < mainSegments; ++j) {
            const std::uint32_t a = i * cols + j;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + cols + 1;
            const std::uint32_t d = a + cols;
            // Outward-CCW: (i,j) -> (i,j+1) -> (i+1,j+1) -> (i+1,j)
            idx.push_back(a); idx.push_back(b); idx.push_back(c);
            idx.push_back(a); idx.push_back(c); idx.push_back(d);
        }
    }

    return Mesh(ctx, v, idx);
}

// ─── Torus Knot ───────────────────────────────────────────────────────────
Mesh Mesh::makeTorusKnot(Context& ctx, float mainRadius, float tubeRadius, std::uint32_t p, std::uint32_t q, std::uint32_t tubularSegments, std::uint32_t radialSegments) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    if (tubularSegments < 3 || radialSegments < 3) {
        throw std::runtime_error("Mesh::makeTorusKnot: segments >= 3 required");
    }

    const float pi = 3.14159265358979323846f;
    const vec4 white(1.0f);

    auto curve = [&](float u) -> vec3 {
        float cu = std::cos(u);
        float su = std::sin(u);
        float quOverP = (float(q) / float(p)) * u;
        float cs = std::cos(quOverP);
        float x = mainRadius * (2.0f + cs) * 0.5f * cu;
        float z = mainRadius * (2.0f + cs) * 0.5f * su;
        float y = mainRadius * std::sin(quOverP) * 0.5f;
        return vec3(x, y, z);
    };

    std::vector<vec3> positions(tubularSegments + 1);
    std::vector<vec3> tangents(tubularSegments + 1);
    std::vector<vec3> normals(tubularSegments + 1);
    std::vector<vec3> binormals(tubularSegments + 1);
    
    for (std::uint32_t i = 0; i <= tubularSegments; ++i) {
        float u = (float(i) / float(tubularSegments)) * float(p) * 2.0f * pi;
        positions[i] = curve(u);
        tangents[i] = glm::normalize(curve(u + 0.001f) - curve(u - 0.001f));
    }
    
    vec3 v1 = tangents[0];
    vec3 v2 = std::abs(v1.x) < 0.9f ? vec3(1.0f, 0.0f, 0.0f) : vec3(0.0f, 1.0f, 0.0f);
    normals[0] = glm::normalize(glm::cross(v1, v2));
    binormals[0] = glm::normalize(glm::cross(v1, normals[0]));
    
    for (std::uint32_t i = 1; i <= tubularSegments; ++i) {
        vec3 tPrev = tangents[i-1];
        vec3 tCurr = tangents[i];
        vec3 nPrev = normals[i-1];
        
        vec3 axis = glm::cross(tPrev, tCurr);
        float axisLen = glm::length(axis);
        if (axisLen > 1e-6f) {
            axis /= axisLen;
            float angle = std::acos(glm::clamp(glm::dot(tPrev, tCurr), -1.0f, 1.0f));
            math::mat4 R = glm::rotate(math::mat4(1.0f), angle, axis);
            normals[i] = vec3(R * vec4(nPrev, 0.0f));
        } else {
            normals[i] = nPrev;
        }
        binormals[i] = glm::cross(tangents[i], normals[i]);
    }
    
    float twistAngle = std::acos(glm::clamp(glm::dot(normals[0], normals[tubularSegments]), -1.0f, 1.0f));
    if (glm::dot(binormals[0], normals[tubularSegments]) < 0.0f) {
        twistAngle = -twistAngle;
    }
    for (std::uint32_t i = 1; i <= tubularSegments; ++i) {
        float theta = (float(i) / float(tubularSegments)) * twistAngle;
        math::mat4 R = glm::rotate(math::mat4(1.0f), -theta, tangents[i]);
        normals[i] = vec3(R * vec4(normals[i], 0.0f));
        binormals[i] = glm::cross(tangents[i], normals[i]);
    }

    std::vector<Vertex> v;
    std::vector<std::uint32_t> idx;
    v.reserve((tubularSegments + 1) * (radialSegments + 1));
    idx.reserve(tubularSegments * radialSegments * 6);
    
    for (std::uint32_t i = 0; i <= tubularSegments; ++i) {
        float uCoord = float(i) / float(tubularSegments);
        for (std::uint32_t j = 0; j <= radialSegments; ++j) {
            float vCoord = float(j) / float(radialSegments);
            float angle = vCoord * 2.0f * pi;
            
            float cx = std::cos(angle);
            float cy = std::sin(angle);
            
            vec3 nrm = glm::normalize(cx * normals[i] + cy * binormals[i]);
            vec3 pos = positions[i] + tubeRadius * nrm;
            vec2 uv(uCoord * float(p) * 2.0f, vCoord * 2.0f); 
            
            vec4 tan(-tangents[i].x, -tangents[i].y, -tangents[i].z, 1.0f);
            tan = vec4(tangents[i], 1.0f);

            v.push_back(Vertex{ pos, nrm, uv, white, tan });
        }
    }
    
    for (std::uint32_t i = 0; i < tubularSegments; ++i) {
        for (std::uint32_t j = 0; j < radialSegments; ++j) {
            std::uint32_t a = i * (radialSegments + 1) + j;
            std::uint32_t b = a + 1;
            std::uint32_t c = a + (radialSegments + 1) + 1;
            std::uint32_t d = a + (radialSegments + 1);
            
            idx.push_back(a); idx.push_back(b); idx.push_back(c);
            idx.push_back(a); idx.push_back(c); idx.push_back(d);
        }
    }
    
    return Mesh(ctx, v, idx);
}

// ─── Unit quad ────────────────────────────────────────────────────────────
// 2D XY-plane quad with corners at (0,0,0)..(1,1,0). Used as the per-glyph
// base mesh by the text pipeline; an N-glyph string then becomes one
// instanced draw against this mesh, where each instance's mat4 squashes
// the [0,1]² corners onto its NDC rectangle. Normals/UVs/colors/tangents
// are zeroed; only position.xy is consumed by text.vert.
Mesh Mesh::makeUnitQuad(Context& ctx) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    const vec3 zN(0.0f);
    const vec2 zUV(0.0f);
    const vec4 zC(0.0f);
    const vec4 zT(0.0f);
    const std::vector<Vertex> v = {
        Vertex{ vec3(0.0f, 0.0f, 0.0f), zN, zUV, zC, zT },
        Vertex{ vec3(1.0f, 0.0f, 0.0f), zN, zUV, zC, zT },
        Vertex{ vec3(1.0f, 1.0f, 0.0f), zN, zUV, zC, zT },
        Vertex{ vec3(0.0f, 1.0f, 0.0f), zN, zUV, zC, zT },
    };
    // Indices wound for the text pipeline's cullMode = NONE — winding
    // is irrelevant; we still pick a consistent CW order seen from -Z so
    // the same geometry is reusable in any future depth-tested overlay.
    const std::vector<std::uint32_t> idx = { 0, 1, 2, 0, 2, 3 };
    return Mesh(ctx, v, idx);
}

// ─── Procedural Tree ──────────────────────────────────────────────────────
Mesh Mesh::makeTree(Context& ctx, float height, float baseRadius, std::uint32_t iterations) {
    using math::vec2;
    using math::vec3;
    using math::vec4;

    std::vector<Vertex> v;
    std::vector<std::uint32_t> idx;
    
    // A recursive lambda to build branches.
    // Each branch is a cylinder. We append the geometry to v and idx.
    auto buildBranch = [&](auto& self, const vec3& startPos, const vec3& dir, float length, float radius, std::uint32_t currentIter) -> void {
        const std::uint32_t radialSegments = 8;
        const vec4 white(1.0f);
        
        // Construct branch geometry
        vec3 up = glm::normalize(dir);
        vec3 right = std::abs(up.y) < 0.999f ? glm::normalize(glm::cross(vec3(0.0f, 1.0f, 0.0f), up)) : glm::normalize(glm::cross(vec3(1.0f, 0.0f, 0.0f), up));
        vec3 forward = glm::cross(up, right);
        
        std::uint32_t baseVertex = static_cast<std::uint32_t>(v.size());
        
        // Vertices
        for(std::uint32_t r = 0; r <= 1; ++r) { // base and top
            float branchPos = r == 0 ? 0.0f : length;
            float currentRadius = r == 0 ? radius : radius * 0.6f;
            vec3 center = startPos + up * branchPos;
            
            for(std::uint32_t s = 0; s <= radialSegments; ++s) {
                float angle = (float(s) / float(radialSegments)) * 2.0f * 3.14159265f;
                float c = std::cos(angle);
                float s_sin = std::sin(angle);
                
                vec3 normal = right * c + forward * s_sin;
                vec3 pos = center + normal * currentRadius;
                vec2 uv(float(s) / float(radialSegments), r == 0 ? 0.0f : 1.0f);
                vec4 tan = vec4(-normal.z, 0.0f, normal.x, 1.0f);
                v.push_back(Vertex{pos, normal, uv, white, tan});
            }
        }
        
        // Indices
        std::uint32_t vertsPerRing = radialSegments + 1;
        for(std::uint32_t s = 0; s < radialSegments; ++s) {
            std::uint32_t i0 = baseVertex + s;
            std::uint32_t i1 = baseVertex + s + 1;
            std::uint32_t i2 = baseVertex + vertsPerRing + s;
            std::uint32_t i3 = baseVertex + vertsPerRing + s + 1;
            
            // Outward-CCW triangles
            idx.push_back(i0); idx.push_back(i1); idx.push_back(i2);
            idx.push_back(i2); idx.push_back(i1); idx.push_back(i3);
        }
        
        if (currentIter < iterations) {
            // Spawn child branches
            vec3 endPos = startPos + up * length;
            
            // 3 child branches
            for(int i = 0; i < 3; ++i) {
                float yaw = (float(i) / 3.0f) * 2.0f * 3.14159265f;
                float pitch = 0.6f + (float(i) * 0.1f); // lean angle
                
                // rotate up vector around local up (yaw)
                vec3 localRight = right * std::cos(yaw) + forward * std::sin(yaw);
                // rotate dir around localRight (pitch)
                vec3 childDir = vec3(glm::rotate(glm::mat4(1.0f), pitch, localRight) * glm::vec4(up, 0.0f));
                
                self(self, endPos, childDir, length * 0.7f, radius * 0.6f, currentIter + 1);
            }
        }
    };
    
    buildBranch(buildBranch, vec3(0.0f), vec3(0.0f, 1.0f, 0.0f), height, baseRadius, 0);
    
    return Mesh(ctx, v, idx);
}



Mesh Mesh::makeDenseGrid(Context& ctx, std::uint32_t gridResX, std::uint32_t gridResY) {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    const std::uint32_t vertsX = gridResX + 1;
    const std::uint32_t vertsY = gridResY + 1;
    vertices.reserve(vertsX * vertsY);
    indices.reserve(gridResX * gridResY * 6);

    for (std::uint32_t y = 0; y < vertsY; ++y) {
        for (std::uint32_t x = 0; x < vertsX; ++x) {
            float u = static_cast<float>(x) / static_cast<float>(gridResX);
            float v = static_cast<float>(y) / static_cast<float>(gridResY);
            
            // Map to [-1, 1] for x and y
            float px = u * 2.0f - 1.0f;
            float py = v * 2.0f - 1.0f;

            Vertex vert{};
            vert.position = math::vec3(px, py, 0.0f);
            vert.normal = math::vec3(0.0f, 0.0f, 1.0f);
            vert.uv = math::vec2(u, v);
            vert.color = math::vec4(1.0f);
            vert.tangent = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);
            vertices.push_back(vert);
        }
    }

    for (std::uint32_t y = 0; y < gridResY; ++y) {
        for (std::uint32_t x = 0; x < gridResX; ++x) {
            std::uint32_t i0 = y * vertsX + x;
            std::uint32_t i1 = i0 + 1;
            std::uint32_t i2 = (y + 1) * vertsX + x;
            std::uint32_t i3 = i2 + 1;

            indices.push_back(i0);
            indices.push_back(i1);
            indices.push_back(i2);
            indices.push_back(i2);
            indices.push_back(i1);
            indices.push_back(i3);
        }
    }

    math::BoundingSphere bounds{};
    bounds.center = math::vec3(0.0f);
    bounds.radius = 1.415f; // sqrt(1^2 + 1^2)

    return Mesh(ctx, vertices, indices, false,
                {MeshChunk{0, checkedMeshElementCount(indices.size(), sizeof(std::uint32_t)), bounds}});
}


Mesh::Mesh(Context& ctx, std::unique_ptr<Buffer> vbo, std::unique_ptr<Buffer> ibo,
           std::size_t vertexCount, std::size_t indexCount,
           std::vector<MeshChunk> chunks)
    : m_vbo(std::move(vbo)),
      m_ibo(std::move(ibo)),
      m_vertexCount(checkedMeshElementCount(vertexCount, sizeof(Vertex))),
      m_indexCount(checkedMeshElementCount(indexCount, sizeof(std::uint32_t))),
      m_chunks(std::move(chunks))
{
    (void)ctx;
    requireMeshBufferCoverage(m_vbo.get(), m_ibo.get(), vertexCount, indexCount);
    requireMeshChunkRanges(m_chunks, indexCount);
    if (m_chunks.empty() && m_indexCount > 0) {
        m_chunks.push_back({0U, m_indexCount, m_bounds});
    }
}

Mesh::Mesh(Context& ctx, std::shared_ptr<Buffer> vbo, std::shared_ptr<Buffer> ibo,
           std::uint32_t vertexCount, std::uint32_t indexCount,
           const math::BoundingSphere& bounds, MeshVertexFormat format)
    : m_vbo(std::move(vbo)), m_ibo(std::move(ibo)),
      m_vertexCount(vertexCount), m_indexCount(indexCount), m_bounds(bounds), m_vertexFormat(format) {
    if (!m_vbo || !m_ibo || !m_vbo->belongsTo(ctx) || !m_ibo->belongsTo(ctx) ||
        m_vbo->handle() == VK_NULL_HANDLE || m_ibo->handle() == VK_NULL_HANDLE ||
        (m_vbo->usage() & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) == 0 ||
        (m_ibo->usage() & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) == 0 ||
        !vertexCount || !indexCount || !std::isfinite(bounds.radius) || bounds.radius < 0.0f ||
        !std::isfinite(bounds.center.x) || !std::isfinite(bounds.center.y) || !std::isfinite(bounds.center.z) ||
        (format!=MeshVertexFormat::Canonical && format!=MeshVertexFormat::Water &&
         format!=MeshVertexFormat::Rigid32) ||
        VkDeviceSize(vertexCount)*vertexStride()>m_vbo->size() ||
        VkDeviceSize(indexCount)*sizeof(std::uint32_t)>m_ibo->size())
        throw std::invalid_argument("Mesh: invalid shared buffers or bounds");
    m_chunks.push_back({0U,indexCount,bounds});
}
} // namespace mgfx::vk
