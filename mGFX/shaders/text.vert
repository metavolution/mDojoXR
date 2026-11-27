// shaders/text.vert — compact 32-byte quad-per-glyph vertex shader (Phase 9B).
//
// Per-instance attribute layout (binding 0, 32 B TextGlyphInstance):
//   loc 0  vec4 inInstNdcRect — (ndcX0, ndcY0, ndcX1, ndcY1) in screen NDC
//   loc 1  vec4 inInstAtlasUv — (u0, v0, u1, v1) unpacked from R16G16B16A16_UNORM
//   loc 2  vec4 inInstColor   — linear/HDR RGBA unpacked from R16G16B16A16_SFLOAT
//
// Quad corners [0,1]^2 are generated procedurally from gl_VertexIndex (0..5)
// with zero per-vertex VBO or IBO fetch.
//
// TextPass supplies bounded frame-slot glyph instances. Direct scene scopes and
// composite/standalone overlays share this layout and procedural quad corners.

#version 460
#extension GL_EXT_multiview : enable

layout(location = 0) in vec4 inInstNdcRect;
layout(location = 1) in vec4 inInstAtlasUv;
layout(location = 2) in vec4 inInstColor;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vColor;

layout(push_constant, std430) uniform Push {
    float gammaPow;
    uint  activeViewMask;
    float _pad1;
    float _pad2;
} pc;

const vec2 kQuadCorners[6] = vec2[6](
    vec2(0.0, 0.0),
    vec2(1.0, 0.0),
    vec2(1.0, 1.0),
    vec2(0.0, 0.0),
    vec2(1.0, 1.0),
    vec2(0.0, 1.0)
);

void main() {
    if ((pc.activeViewMask & (1u << uint(gl_ViewIndex))) == 0u) {
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        vUV = vec2(0.0);
        vColor = vec4(0.0);
        return;
    }
    const vec2 corner = kQuadCorners[gl_VertexIndex % 6];
    gl_Position = vec4(mix(inInstNdcRect.xy, inInstNdcRect.zw, corner), 0.0, 1.0);
    // A zero UV rectangle is reserved for solid overlay rectangles; UNORM
    // instance attributes cannot encode a negative sentinel directly.
    vUV = all(equal(inInstAtlasUv, vec4(0.0)))
        ? vec2(-1.0) : mix(inInstAtlasUv.xy, inInstAtlasUv.zw, corner);
    vColor = inInstColor;
}
