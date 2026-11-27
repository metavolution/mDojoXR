// Independent L01 room: rooml0202. Original room: room03s2.
#pragma once

// Product-private canonical identity for the three fixed, opaque static scenes.
// Integer words are little-endian u64; strings/arrays carry a u64 length. Finite
// IEEE binary32 bits occupy the low32 bits of a u64 word and normalize negative
// zero. Metadata keys are sorted. This encoding is product-specific v1.
#include "render/procedural2A/RoomL0202Facts.h"
#include "mgfx/core/Sha256.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TexturePayload.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace mdojo::rooml0202_detail {
class Writer {
    mgfx::core::Sha256 hash;
public:
    void bytes(const void* p, std::size_t n) { hash.update(static_cast<const std::uint8_t*>(p), n); }
    void u(std::uint64_t v) {
        std::uint8_t b[8]; for (unsigned i=0;i<8;++i) b[i]=static_cast<std::uint8_t>(v>>(8*i));
        bytes(b,8);
    }
    void f(float v) {
        if (!std::isfinite(v)) throw std::invalid_argument("RoomL0202 nonfinite identity value");
        u(std::bit_cast<std::uint32_t>(v==0.f ? 0.f : v));
    }
    void s(std::string_view v) { u(v.size()); bytes(v.data(),v.size()); }
    template<class V> void vec(const V& v, unsigned n) { for(unsigned i=0;i<n;++i) f(v[i]); }
    void matrix(const mgfx::math::mat4& m) { for(unsigned c=0;c<4;++c) vec(m[c],4); }
    template<class M> void metadata(const M& map) {
        std::vector<std::pair<std::string,std::string>> sorted(map.begin(),map.end());
        std::sort(sorted.begin(),sorted.end()); u(sorted.size());
        for(const auto& [k,v]:sorted) { s(k); s(v); }
    }
    std::string finish() { return mgfx::core::sha256DigestHex(hash.finish()); }
};
inline std::string hashText(std::string_view s) { Writer w; w.bytes(s.data(),s.size()); return w.finish(); }
inline std::string joinHash(std::string_view domain, std::initializer_list<std::string_view> fields) {
    std::string text(domain); text+='\n';
    for(auto f:fields) { text+=f; text+='\n'; }
    return hashText(text);
}
struct Inventory {
    std::uint64_t meshes=0, vertices=0, indices=0, objects=0;
};
inline void boundedAdd(std::uint64_t& value, std::uint64_t add, std::uint64_t limit) {
    if(value>limit || add>limit-value) throw std::invalid_argument("RoomL0202 CPU inventory budget exceeded");
    value+=add;
}
inline void material(Writer& w,const mgfx::scene::MaterialDef& m) {
    using mgfx::scene::AlphaMode;
    // The shell keeps an unused ten-entry semantic table. Its unreferenced
    // entries may remain lit; drawables are checked for unlit below.
    if(m.alphaMode!=AlphaMode::Opaque || m.metallicRoughness!=-1 || m.normal!=-1 ||
       m.occlusion!=-1 || m.emissive!=-1 || m.transmissionTex!=-1 || m.specularTex!=-1 ||
       m.specularColorTex!=-1 || m.thicknessTex!=-1 || m.iridescenceTex!=-1 ||
       m.iridescenceThicknessTex!=-1 || m.sheenColorTex!=-1 || m.sheenRoughnessTex!=-1 ||
       m.clearcoatTex!=-1 || m.clearcoatRoughnessTex!=-1 || m.clearcoatNormalTex!=-1 ||
       m.anisotropyTex!=-1 || m.transmission!=0 || m.thickness!=0 || m.clearcoat!=0 ||
       m.iridescenceFactor!=0 || m.anisotropyStrength!=0)
        throw std::invalid_argument("RoomL0202 unsupported material");
    w.s(m.name); w.s(m.sourceFormat); w.vec(m.baseColorFactor,4);
    w.f(m.metallicFactor); w.f(m.roughnessFactor); w.vec(m.emissiveFactor,3);
    w.f(m.emissiveStrength); w.f(m.normalScale); w.f(m.occlusionStrength);
    w.u(static_cast<std::uint32_t>(m.baseColor)); w.u(static_cast<unsigned>(m.alphaMode));
    w.f(m.alphaCutoff); w.u(m.doubleSided); w.u(m.unlit); w.u(m.analyticUnlitGuides);
    // Include even currently inactive factors: future renderer changes must not
    // silently make two different scene definitions share an identity.
    w.f(m.ior); w.f(m.transmission); w.f(m.thickness); w.f(m.clearcoat); w.f(m.clearcoatRoughness);
    w.f(m.iridescenceFactor); w.f(m.iridescenceIor); w.f(m.iridescenceThicknessMin); w.f(m.iridescenceThicknessMax);
    w.f(m.specularWeight); w.vec(m.specularColorFactor,3); w.vec(m.sheenColorFactor,3);
    w.f(m.sheenRoughnessFactor); w.f(m.anisotropyStrength); w.f(m.anisotropyRotation);
    w.f(m.attenuationDistance); w.vec(m.attenuationColor,3);
}
inline std::string scene(const mgfx::scene::Scene& s, RoomL0202Facts& facts, Inventory& inv) {
    if(!s.lights.empty() || !s.animations.empty() || !s.nodes.empty() || !s.rootNodes.empty() ||
       !s.skins.empty() || !s.jointMatrices.empty() || s.atmosphereAuthored)
        throw std::invalid_argument("RoomL0202 requires an opaque static scene");
    boundedAdd(inv.meshes,s.meshes.size(),kRoomL0202MeshesLimit);
    boundedAdd(inv.objects,s.objects.size(),kRoomL0202ObjectsLimit);
    std::uint64_t materials=facts.materials;
    boundedAdd(materials,s.materials.size(),kRoomL0202MaterialsLimit);
    facts.materials=static_cast<std::uint32_t>(materials);
    Writer w; w.s("rooml0202/scene/v1"); w.s(s.sourcePath); w.s(s.sourceFormat);
    w.u(s.preferStaticChunkReplay); w.metadata(s.metadata);
    w.u(s.textures.size());
    for(const auto& t:s.textures) {
        if(!t.preparedPayload || !mgfx::scene::validateTexturePayload(*t.preparedPayload).ok ||
           t.verifiedContentSha256!=t.preparedPayload->contentSha256())
            throw std::invalid_argument("RoomL0202 requires verified prepared textures");
        const auto& p=*t.preparedPayload;
        boundedAdd(facts.textureBytes,p.bytes().size(),kRoomL0202TextureBytesLimit);
        facts.textureSha256.emplace_back(p.contentSha256());
        w.s(t.uri); w.s(t.mimeType); w.s(t.verifiedContentSha256); w.u(t.sRGB);
        w.u(static_cast<unsigned>(t.role)); w.u(static_cast<unsigned>(t.wrapU)); w.u(static_cast<unsigned>(t.wrapV));
        w.u(static_cast<unsigned>(t.mag)); w.u(static_cast<unsigned>(t.min));
        w.u(static_cast<unsigned>(p.format())); w.u(static_cast<unsigned>(p.role()));
        w.u(p.width()); w.u(p.height()); w.u(p.mips().size());
        for(const auto& mip:p.mips()) { w.u(mip.level); w.u(mip.width); w.u(mip.height); w.u(mip.offset); w.u(mip.size); }
        w.u(p.bytes().size()); w.bytes(p.bytes().data(),p.bytes().size());
    }
    w.u(s.materials.size()); for(const auto& m:s.materials) material(w,m);
    w.u(s.meshes.size());
    for(const auto& m:s.meshes) {
        boundedAdd(inv.vertices,m.vertices.size(),kRoomL0202VerticesLimit);
        boundedAdd(inv.indices,m.indices.size(),kRoomL0202IndicesLimit);
        if(m.indices.size()%3) throw std::invalid_argument("RoomL0202 non-triangle mesh");
        boundedAdd(facts.uniqueTriangles,m.indices.size()/3,kRoomL0202UniqueTrianglesLimit);
        w.s(m.name); w.u(m.sourceHasNormals); w.u(m.sourceHasUv0); w.u(m.sourceHasTangents);
        w.u(m.sourceHasColors); w.u(m.sourceTangentsRepaired); w.u(m.preparedHasUv0); w.u(m.preparedHasMikkTangents);
        w.u(m.vertices.size());
        for(const auto& v:m.vertices) {
            w.vec(v.position,3); w.vec(v.normal,3); w.vec(v.uv,2); w.vec(v.color,4); w.vec(v.tangent,4);
            for(unsigned j=0;j<4;++j) w.u(v.joints[j]); w.vec(v.weights,4);
        }
        w.u(m.indices.size()); for(auto i:m.indices) { if(i>=m.vertices.size()) throw std::invalid_argument("RoomL0202 bad index"); w.u(i); }
        w.u(m.chunks.size()); for(const auto& c:m.chunks) { w.u(c.firstIndex); w.u(c.indexCount); w.vec(c.bounds.center,3); w.f(c.bounds.radius); }
        w.u(m.preparedTriangleSourceOrdinals.size()); for(auto i:m.preparedTriangleSourceOrdinals) w.u(i);
    }
    w.u(s.objects.size());
    for(const auto& o:s.objects) {
        if(o.mesh<0 || static_cast<std::size_t>(o.mesh)>=s.meshes.size() || o.material<0 ||
           static_cast<std::size_t>(o.material)>=s.materials.size() || o.windSway || o.hasSkinning ||
           o.nodePose.nodeIndex!=-1 || o.numJoints || o.skinIndex!=-1 ||
           !s.materials[o.material].unlit)
            throw std::invalid_argument("RoomL0202 unsupported object");
        const std::uint64_t count=std::max<std::size_t>(1,o.instanceTransforms.size());
        boundedAdd(facts.instances,count,kRoomL0202InstancesLimit);
        const auto tris=s.meshes[o.mesh].indices.size()/3;
        if(tris && count>(kRoomL0202ExpandedTrianglesLimit-facts.expandedTriangles)/tris)
            throw std::invalid_argument("RoomL0202 expanded triangle budget exceeded");
        facts.expandedTriangles+=count*tris;
        w.s(o.name); w.matrix(o.transform); w.u(static_cast<std::uint32_t>(o.mesh)); w.u(static_cast<std::uint32_t>(o.material));
        w.u(static_cast<std::uint32_t>(o.sourceNodeIndex)); w.u(static_cast<std::uint32_t>(o.sourceMeshIndex));
        w.u(static_cast<std::uint32_t>(o.sourcePrimitiveIndex)); w.u(static_cast<std::uint32_t>(o.sourceMaterialIndex));
        w.metadata(o.metadata); w.vec(o.baseColorTint,4);
        w.u(o.instanceTransforms.size()); for(const auto& m:o.instanceTransforms) w.matrix(m);
        w.u(o.instanceTints.size()); for(const auto& v:o.instanceTints) w.vec(v,4);
        w.u(o.instancePbrOverrides.size()); for(const auto& v:o.instancePbrOverrides) w.vec(v,4);
        w.u(o.windSway); w.u(o.castShadows); w.u(o.hasSkinning); w.u(o.jointOffset); w.u(o.numJoints);
        w.u(static_cast<std::uint32_t>(o.skinIndex)); w.u(static_cast<std::uint32_t>(o.nodePose.nodeIndex)); w.matrix(o.nodePose.sceneFromPose);
    }
    return w.finish();
}
} // namespace mdojo::rooml0202_detail
