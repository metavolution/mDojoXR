// shaders/shadow.frag — alpha-aware fragment shader for the depth-only shadow pass.
//
// Vulkan needs a fragment stage to fire when rasterizer-discard is off,
// even though we only care about depth writes. Opaque materials fall through
// to the implicit gl_FragDepth = gl_FragCoord.z fixed-function path. Materials
// packed with alphaCutoff >= 0 sample the albedo alpha and discard masked-out
// texels so cutout assets do not cast solid-card shadows.

#version 460

#include "lib/scene_coverage.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vColor;

layout(set = 1, binding = 0, std140) uniform MaterialScalars {
    vec4 baseColorFactor;        // xyz=albedo, w=alpha
    vec4 mraoUnlit;              // x=metallic, y=roughness, z=occlusion, w=unlit
    vec4 emissive;               // xyz=color, w=emissiveStrength
    vec4 normalAlphaIor;         // x=normalScale, y=alphaCutoff, z=ior, w=specularWeight
    vec4 specularColorClearcoat; // xyz=specularColor, w=clearcoat
    vec4 ccSheenAniso;           // x=ccRoughness, y=anisoStrength, z=anisoRotation, w=ccNormalScale
    vec4 sheenColorRoughness;    // xyz=sheenColor, w=sheenRoughness
    vec4 iridescence;            // x=factor, y=ior, z=thickMin, w=thickMax
    vec4 transmissionVolume;     // x=transmission, y=thickness, z=attenDist, w=reserved
    vec4 attenuationColor;       // xyz=color, w=reserved
    vec4 waterScatter;
    vec4 waterOptics;
} mat_;

layout(set = 1, binding = 1) uniform sampler2D albedoSampler;

void main() {
    float alphaCutoff = mat_.normalAlphaIor.y;
    if (alphaCutoff >= 0.0) {
        float alpha = texture(albedoSampler, vUV).a * mat_.baseColorFactor.a * vColor.a;
        if (alpha < resolveMipCompensatedAlphaCutoff(alphaCutoff, vUV)) {
            discard;
        }
    }
}
