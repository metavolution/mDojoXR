#pragma once

#include "mgfx/scene/Scene.h"
#include "render/forest/ForestNoiseField.h"

namespace mdojo::forest::astra {

// Reuse the shared branching crown envelope as a placement surface. Replace
// closed lobes with small opaque leaf diamonds: geometric gaps admit daylight
// without alpha-discard textures or large overlapping translucent cards.
inline void replaceCrownWithLeaves(mgfx::scene::MeshData& mesh, std::uint32_t seed) {
    using namespace mgfx;
    scene::MeshData leaves;
    leaves.name = mesh.name;
    leaves.sourceHasNormals = leaves.sourceHasUv0 = leaves.sourceHasTangents = leaves.sourceHasColors = true;
    leaves.vertices.reserve(mesh.indices.size()*4/3);
    leaves.indices.reserve(mesh.indices.size()*2);
    for (std::size_t i=0;i+2<mesh.indices.size();i+=3) {
        const auto s=hashU32(seed+static_cast<std::uint32_t>(i));
        const auto& a=mesh.vertices[mesh.indices[i]];
        const auto& b=mesh.vertices[mesh.indices[i+1]];
        const auto& c=mesh.vertices[mesh.indices[i+2]];
        const math::vec3 center=(a.position+b.position+c.position)/3.0f;
        const float angle=hash01(s)*6.2831853f;
        const math::vec3 along(std::cos(angle),0.25f+0.55f*hash01(s+1),std::sin(angle));
        const auto u=glm::normalize(along);
        const auto v=glm::normalize(glm::cross(u,math::vec3(0,1,0)));
        const auto n=glm::normalize(glm::cross(u,v));
        const float length=0.22f+0.18f*hash01(s+2);
        const float width=length*(0.45f+0.25f*hash01(s+3));
        const math::vec3 offsets[]={-u*length,-v*width,u*length,v*width};
        const math::vec2 uvs[]={{0.5f,0},{0,0.5f},{0.5f,1},{1,0.5f}};
        const auto base=static_cast<std::uint32_t>(leaves.vertices.size());
        const auto color=glm::mix(math::vec3(0.075f,0.17f,0.035f),
                                  math::vec3(0.28f,0.42f,0.085f),hash01(s+4));
        for(int j=0;j<4;++j) {
            scene::Vertex vertex{};
            vertex.position=center+offsets[j]; vertex.normal=n;
            // UV-u follows v, while UV-v follows u. With N=cross(u,v),
            // cross(N,v)=-u, so negative handedness reconstructs UV-v.
            vertex.tangent=math::vec4(v,-1); vertex.uv=uvs[j]; vertex.color=math::vec4(color,1);
            leaves.vertices.push_back(vertex);
        }
        // -u -> -v -> +u has normal cross(u,v).
        leaves.indices.insert(leaves.indices.end(),{base,base+1,base+2,base,base+2,base+3});
    }
    mesh=std::move(leaves);
}

// Slice 77 — canopy shadow-caster discipline. `replaceCrownWithLeaves` emits
// leaves as independent 4-vertex / 6-index diamonds in crown-triangle order.
// Keep every `stride`-th diamond in `mesh` (the shadow-casting object) and
// move the others into the returned shadow-free twin mesh. Main-pass geometry
// is the exact union of both meshes (no visual change); the ShadowPass sees
// 1/stride of the leaf vertices, and ground dapple remains as leaf-gap light
// through the sparser caster set. Crown-triangle order alternates across each
// envelope quad, so a plain index stride is a uniform spatial decimation.
// Returns an empty mesh when stride <= 1 or the input is not leaf-shaped.
[[nodiscard]] inline mgfx::scene::MeshData splitLeafShadowCasters(
        mgfx::scene::MeshData& mesh, std::uint32_t stride) {
    using namespace mgfx;
    scene::MeshData shadowFree;
    constexpr std::size_t kLeafVerts = 4, kLeafIndices = 6;
    if (stride <= 1u || mesh.vertices.size() % kLeafVerts != 0u ||
        mesh.indices.size() != mesh.vertices.size() / kLeafVerts * kLeafIndices) {
        return shadowFree;
    }
    const std::size_t leafCount = mesh.vertices.size() / kLeafVerts;
    shadowFree.name = mesh.name + "-shadow-free";
    shadowFree.sourceHasNormals = mesh.sourceHasNormals;
    shadowFree.sourceHasUv0 = mesh.sourceHasUv0;
    shadowFree.sourceHasTangents = mesh.sourceHasTangents;
    shadowFree.sourceHasColors = mesh.sourceHasColors;
    scene::MeshData casters;
    casters.name = mesh.name;
    casters.sourceHasNormals = mesh.sourceHasNormals;
    casters.sourceHasUv0 = mesh.sourceHasUv0;
    casters.sourceHasTangents = mesh.sourceHasTangents;
    casters.sourceHasColors = mesh.sourceHasColors;
    const std::size_t casterLeaves = (leafCount + stride - 1u) / stride;
    casters.vertices.reserve(casterLeaves * kLeafVerts);
    casters.indices.reserve(casterLeaves * kLeafIndices);
    shadowFree.vertices.reserve((leafCount - casterLeaves) * kLeafVerts);
    shadowFree.indices.reserve((leafCount - casterLeaves) * kLeafIndices);
    for (std::size_t leaf = 0; leaf < leafCount; ++leaf) {
        auto& dst = (leaf % stride == 0u) ? casters : shadowFree;
        const auto base = static_cast<std::uint32_t>(dst.vertices.size());
        const auto srcBase = static_cast<std::uint32_t>(leaf * kLeafVerts);
        dst.vertices.insert(dst.vertices.end(),
                            mesh.vertices.begin() + static_cast<std::ptrdiff_t>(srcBase),
                            mesh.vertices.begin() + static_cast<std::ptrdiff_t>(srcBase + kLeafVerts));
        for (std::size_t k = 0; k < kLeafIndices; ++k)
            dst.indices.push_back(base + (mesh.indices[leaf * kLeafIndices + k] - srcBase));
    }
    mesh = std::move(casters);
    return shadowFree;
}

} // namespace mdojo::forest::astra
