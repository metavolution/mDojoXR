#ifndef MGFX_UNLIT_MATERIAL_GLSL
#define MGFX_UNLIT_MATERIAL_GLSL

#ifdef MGFX_INLINE_UNLIT_MATERIAL
// CPU bit-casts RGBA into the four metadata words at bytes80..95. Vertex
// placement/draw tint and interpolated instance emission keep their old meaning.
vec4 directUnlitBaseColorFactor() {
    return uintBitsToFloat(uvec4(pc.renderMode, pc.shadowCascadeIdx,
                                pc.shadowMatrixSpace, pc.featureFlags));
}
vec4 directUnlitEmissive() { return vec4(pc.extraData.rgb, abs(pc.extraData.w)); }
#else
// Exact 48-byte prefix (three vec4 lanes) of the full 192-byte MaterialScalars
// UBO. Keep this view aligned with pbr::PackedMaterialUBO; it is not a second ABI.
layout(set = 1, binding = 0, std140) uniform MaterialScalars {
    vec4 baseColorFactor;
    vec4 mraoUnlit;
    vec4 emissive;
} mat_;

vec4 directUnlitBaseColorFactor() { return mat_.baseColorFactor; }
vec4 directUnlitEmissive() { return mat_.emissive; }
#endif

#endif
