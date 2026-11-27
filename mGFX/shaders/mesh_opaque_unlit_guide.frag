// Texture-free hex deck and analytic guides, using the existing inline unlit ABI.
#version 460
#define MGFX_INLINE_UNLIT_MATERIAL 1

layout(location = 0) in vec2 vFloorPosition;
layout(location = 1) flat in vec4 vGuideParams;
layout(location = 2) in vec4 vTintEmission;
layout(location = 0) out vec4 outColor;

// Canonical ViewBlock prefix through presentParams (pbr::ViewBlock).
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

#include "lib/unlit_push.glsl"
#include "lib/unlit_material.glsl"
#include "lib/tonemap.glsl"
#include "lib/present_direct.glsl"

void main() {
    vec4 matte = directUnlitBaseColorFactor();
    vec4 guide = directUnlitEmissive();
    vec2 outer = vGuideParams.xy;
    float width = vGuideParams.z;
    bool valid = !any(isnan(vGuideParams)) && !any(isinf(vGuideParams)) &&
                 vGuideParams.w > 0.5 && width > 0.0 &&
                 all(greaterThan(outer, vec2(width)));

    // The intersection of the outer box and the complement of the inner box
    // forms a ring. Derivatives filter both edges in screen space.
    vec2 p = abs(vFloorPosition);
    float outerDistance = max(p.x - outer.x, p.y - outer.y);
    vec2 inner = outer - vec2(width);
    float innerDistance = max(p.x - inner.x, p.y - inner.y);
    float ringDistance = max(outerDistance, -innerDistance);
    float edge = max(fwidth(ringDistance), 1.0e-6);
    float coverage = 1.0 - smoothstep(-0.5 * edge, 0.5 * edge, ringDistance);
    // A subpixel guide fades out instead of flickering at long distances.
    float footprint = max(max(fwidth(vFloorPosition.x), fwidth(vFloorPosition.y)), 1.0e-6);
    float fade = smoothstep(0.5, 2.0, width / footprint);
    float amount = valid ? clamp(coverage * fade, 0.0, 1.0) : 0.0;

    // This opaque material reserves draw-tint alpha for guide brightness;
    // it never affects fragment opacity or the broad matte surface.
    float guideBrightness = pc.baseColor.a;
    if (isnan(guideBrightness) || isinf(guideBrightness)) guideBrightness = 1.0;
    guideBrightness = clamp(guideBrightness, 0.0, 4.0);
    // Flat-top hexes share the authored deck's 0.72 m radius. The nearest of
    // two offset rectangular lattices gives a hex cell without textures or
    // extra geometry. Distances remain in local metres for both stereo eyes.
    const float hexRadius = 0.72;
    const float root3 = 1.73205080757;
    vec2 period = hexRadius * vec2(3.0, root3);
    vec2 cellA = mod(vFloorPosition + 0.5 * period, period) - 0.5 * period;
    vec2 cellB = mod(vFloorPosition, period) - 0.5 * period;
    vec2 cell = dot(cellA, cellA) < dot(cellB, cellB) ? cellA : cellB;
    vec2 cellAbs = abs(cell);
    float seamDistance = max(0.0, hexRadius * 0.5 * root3 -
        max(cellAbs.y, dot(cellAbs, vec2(0.5 * root3, 0.5))));
    float seamEdge = max(fwidth(seamDistance), 1.0e-6);
    float seam = (1.0 - smoothstep(0.018 - seamEdge, 0.018 + seamEdge, seamDistance)) *
        smoothstep(0.25, 1.5, 0.036 / footprint);
    float seamLight = (1.0 - smoothstep(0.006 - seamEdge, 0.006 + seamEdge, seamDistance)) *
        smoothstep(0.25, 1.5, 0.012 / footprint);
    // Dark grout keeps the surface legible; a narrow cyan core restores the
    // original energy-deck cue. Only the broad guide ring breathes.
    vec3 deck = mix(matte.rgb, matte.rgb * 0.35, clamp(seam, 0.0, 1.0));
    deck = mix(deck, guide.rgb * 0.65, valid ? clamp(seamLight, 0.0, 1.0) : 0.0);
    vec3 color = mix(deck, guide.rgb * guideBrightness, amount) * vTintEmission.rgb;
    color += color * clamp(vTintEmission.w, 0.0, 16.0);
    if (any(isnan(color)) || any(isinf(color))) color = vec3(0.0);
    color = clamp(color, vec3(0.0), vec3(65504.0));
    outColor = vec4(presentDirect(color, view.presentParams, gl_FragCoord.xy), 1.0);
}
