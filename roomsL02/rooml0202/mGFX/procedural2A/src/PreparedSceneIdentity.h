#pragma once

#include "Canonical.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::proc2a::detail {

// Existing v1 encoding for the prepared, opaque scene subset emitted by
// EclipseSanctuary, TidalArchive and Starfield01. This is not a general Scene
// serializer: skinning, lights and additional PBR maps are outside this subset.
// Textures must already own validated payloads. The caller owns the canonical
// domain and scene ordering; adding fields here requires a versioned contract.
// Keep the frozen Room03a encoder and DigitalDojo's older encoding separate.
inline void appendPreparedSceneV1(Canonical& h, const scene::Scene& s) {
    h.text(s.sourceFormat);
    h.u64(s.meshes.size());
    for (const auto& m : s.meshes) {
        h.text(m.name);
        h.u64(m.vertices.size());
        h.u64(m.indices.size());
        for (const auto& v : m.vertices) {
            h.vector(v.position);
            h.vector(v.normal);
            h.vector(v.uv);
            h.vector(v.color);
            h.vector(v.tangent);
        }
        for (auto i : m.indices) h.u32(i);
    }
    h.u64(s.textures.size());
    for (const auto& t : s.textures) {
        h.text(t.verifiedContentSha256);
        h.u8(t.sRGB);
        h.u32(static_cast<unsigned>(t.role));
        h.u32(static_cast<unsigned>(t.wrapU));
        h.u32(static_cast<unsigned>(t.wrapV));
        h.u32(static_cast<unsigned>(t.mag));
        h.u32(static_cast<unsigned>(t.min));
        const auto& p = *t.preparedPayload;
        h.u32(static_cast<unsigned>(p.format()));
        h.u32(p.width());
        h.u32(p.height());
        h.u32(p.mipLevels());
    }
    h.u64(s.materials.size());
    for (const auto& m : s.materials) {
        h.text(m.name);
        h.vector(m.baseColorFactor);
        h.number(m.metallicFactor);
        h.number(m.roughnessFactor);
        h.vector(m.emissiveFactor);
        h.number(m.emissiveStrength);
        h.u32(static_cast<std::uint32_t>(m.baseColor));
        h.u32(static_cast<unsigned>(m.alphaMode));
        h.u8(m.unlit);
        h.u8(m.doubleSided);
    }
    h.u64(s.objects.size());
    for (const auto& o : s.objects) {
        h.text(o.name);
        h.matrix(o.transform);
        h.u32(o.mesh);
        h.u32(o.material);
        h.u8(o.castShadows);
        h.vector(o.baseColorTint);
        h.u64(o.instanceTransforms.size());
        for (const auto& x : o.instanceTransforms) h.matrix(x);
        h.u64(o.instanceTints.size());
        for (const auto& tint : o.instanceTints) h.vector(tint);
        h.u64(o.instancePbrOverrides.size());
        for (const auto& p : o.instancePbrOverrides) h.vector(p);
    }
}

} // namespace mgfx::proc2a::detail
