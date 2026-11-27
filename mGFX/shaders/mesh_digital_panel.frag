// Opaque, bounded glyph-panel realization of the caller's CPU cell packet.
// This shader owns no clock, seed, simulation, or presentation state.
//!variant MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_DIRECT_OUTPUT=1
//!variant MGFX_MESH_WRITE_VELOCITY=0
#version 460
precision highp float;
precision highp int;

#ifndef MGFX_MESH_WRITE_NORMAL_GBUFFER
#define MGFX_MESH_WRITE_NORMAL_GBUFFER 1
#endif
#ifndef MGFX_MESH_WRITE_VELOCITY
#define MGFX_MESH_WRITE_VELOCITY MGFX_MESH_WRITE_NORMAL_GBUFFER
#endif
#ifndef MGFX_MESH_DIRECT_OUTPUT
#define MGFX_MESH_DIRECT_OUTPUT 0
#endif
#if MGFX_MESH_DIRECT_OUTPUT && MGFX_MESH_WRITE_NORMAL_GBUFFER
#error "Direct output does not write the normal/velocity attachments"
#endif
#if MGFX_MESH_WRITE_VELOCITY && !MGFX_MESH_WRITE_NORMAL_GBUFFER
#error "Digital-panel velocity requires a normal attachment"
#endif

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec2 vUV;
layout(location = 3) in vec4 vColor;

// Exact canonical ViewBlock prefix through presentParams.
layout(set = 0, binding = 2, std140) uniform ViewBlock {
    mat4 viewProjection;
    mat4 lightSpaceMatrices[3];
    mat4 shadowLightMatrices[4];
    vec4 cascadeSplits;
    vec4 eyePosWorld;
    vec4 shadowAtlasParams;
    mat4 invViewProjection;
    vec4 volParams;
    vec4 volTint;
    vec4 sunDirParam;
    vec4 sunColorScatter;
    vec4 weatherParams;
    vec4 windParams;
    mat4 prevViewProjection;
    vec4 jitterParams;
    vec4 presentParams;
} view;

struct DigitalCell { uint glyphIndex; float intensity; uint reserved0; uint reserved1; };
layout(set = 2, binding = 0, std430) readonly buffer DigitalPanel {
    uvec4 grid;       // panel columns/rows, atlas columns/rows
    vec4 atlas;       // cell-relative inner min/max, safe max LOD, mean coverage
    vec4 foreground;  // linear RGB
    vec4 background;  // linear RGB
    vec4 motion;      // caller's reduced scan phase/pulse; reserved for operators
    DigitalCell cells[];
} panel;
layout(set = 2, binding = 1) uniform sampler2D glyphCoverage;
layout(location = 0) out vec4 outColor;
#if MGFX_MESH_WRITE_NORMAL_GBUFFER
layout(location = 1) out vec4 outNormal;
#endif
#if MGFX_MESH_WRITE_VELOCITY
layout(location = 2) out vec2 outVelocity;
#endif
#if MGFX_MESH_DIRECT_OUTPUT
#include "lib/tonemap.glsl"
#include "lib/present_direct.glsl"
#endif

vec2 boundGradient(vec2 gradient, vec2 texels, float maxFootprint) {
    float magnitude = length(gradient * texels);
    return gradient * min(1.0, maxFootprint / max(magnitude, 1.0e-8));
}

void main() {
    // Derivatives must precede the discontinuous cell and atlas remapping.
    vec2 panelDx = dFdx(vUV);
    vec2 panelDy = dFdy(vUV);
    vec2 panelSize = vec2(panel.grid.xy);
    vec2 atlasSize = vec2(panel.grid.zw);
    vec2 continuousCell = vUV * panelSize;
    vec2 cellDx = panelDx * panelSize;
    vec2 cellDy = panelDy * panelSize;
    vec2 boundedCell = clamp(continuousCell, vec2(0.0), panelSize - vec2(1.0e-5));
    uvec2 cellCoord = uvec2(floor(boundedCell));
    vec2 local = fract(boundedCell);
    DigitalCell cell = panel.cells[cellCoord.y * panel.grid.x + cellCoord.x];
    uvec2 tile = uvec2(cell.glyphIndex % panel.grid.z, cell.glyphIndex / panel.grid.z);
    float interior = panel.atlas.y - panel.atlas.x;
    vec2 atlasUv = (vec2(tile) + vec2(panel.atlas.x) + local * interior) / atlasSize;
    vec2 atlasDx = cellDx * interior / atlasSize;
    vec2 atlasDy = cellDy * interior / atlasSize;
    vec2 texels = vec2(textureSize(glyphCoverage, 0));
    float footprint = max(length(atlasDx * texels), length(atlasDy * texels));
    float requestedLod = log2(max(footprint, 1.0e-8));
    float maxFootprint = exp2(panel.atlas.z);
    // The paired sampler also caps maxLod and disables anisotropy. A bounded
    // footprint plus the validated inset keeps filtering within the tile.
    float sampled = textureGrad(glyphCoverage, atlasUv,
        boundGradient(atlasDx, texels, maxFootprint),
        boundGradient(atlasDy, texels, maxFootprint)).r;
    float coarse = smoothstep(panel.atlas.z - .5, panel.atlas.z + .5, requestedLod);
    float coverage = mix(sampled, clamp(panel.atlas.w, 0.0, 1.0), coarse);
    // The packet has no global average intensity. Once complete cells become
    // subpixel, fade their contrast rather than aliasing arbitrary cell IDs.
    float cellFootprint = max(length(cellDx), length(cellDy));
    float visible = 1.0 - smoothstep(.6, 1.5, cellFootprint);
    float amount = clamp(coverage * clamp(cell.intensity, 0.0, 1.0) * visible, 0.0, 1.0);
    vec3 color = (panel.background.rgb + panel.foreground.rgb * amount) * vColor.rgb;
    if (any(isnan(color)) || any(isinf(color))) color = vec3(0.0);
    color = clamp(color, vec3(0.0), vec3(65504.0));
#if MGFX_MESH_DIRECT_OUTPUT
    outColor = vec4(presentDirect(color, view.presentParams, gl_FragCoord.xy), 1.0);
#else
    outColor = vec4(color, 1.0);
#endif
#if MGFX_MESH_WRITE_NORMAL_GBUFFER
    vec3 normal = vWorldNormal;
    float normalLength2 = dot(normal, normal);
    normal = any(isnan(normal)) || any(isinf(normal)) || normalLength2 <= 1.0e-8
        ? vec3(0.0, 1.0, 0.0) : normal * inversesqrt(normalLength2);
    outNormal = vec4(normal, 1.0);
#endif
#if MGFX_MESH_WRITE_VELOCITY
    vec4 current = view.viewProjection * vec4(vWorldPos, 1.0);
    vec4 previous = view.prevViewProjection * vec4(vWorldPos, 1.0);
    vec2 currentNdc = current.xy / max(current.w, 1.0e-4) - view.jitterParams.xy;
    vec2 previousNdc = previous.xy / max(previous.w, 1.0e-4) - view.jitterParams.zw;
    outVelocity = (currentNdc - previousNdc) * 0.5;
#endif
}
