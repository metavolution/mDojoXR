#version 460
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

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
} view;

// Camera-independent presentation companion. The sampled field is owned by its
// producer; this block only defines how a renderer integrates that immutable
// generation into the current scene.
layout(set = 1, binding = 0) uniform sampler3D environmentTex;
layout(set = 1, binding = 1, std140) uniform EnvironmentVolumeBlock {
    vec4 worldMinimum;
    vec4 worldMaximum;
    // x = extinction scale, y = emission scale, z = sample coarsening [1,4],
    // w = maximum ray distance (<=0 means use box exit).
    vec4 integration;
    // x = layout schema version, y = logical axis, z = hard sample budget [8,128].
    uvec4 identity;
    vec4 radianceTint;
} environment;

// Renderer-owned current-eye depth, after all opaque writers. This image is
// sampled in a color-only draw; it is never a depth attachment in this scope.
layout(set = 2, binding = 0) uniform sampler2D opaqueDepth;

#include "lib/media_depth.glsl"

void main() {
    vec3 boxMin = environment.worldMinimum.xyz;
    vec3 boxMax = environment.worldMaximum.xyz;
    vec3 ro, rd;
    float visibleDistance;
    if (!visibleMediaRay(view.invViewProjection, opaqueDepth, vUV,
                         ro, rd, visibleDistance)) {
        outColor = vec4(0.0);
        return;
    }

    float tNear = 0.0;
    float tFar = 0.0;
    if (!intersectMediaBox(ro, rd, boxMin, boxMax, tNear, tFar)) {
        outColor = vec4(0.0);
        return;
    }
    tFar = min(tFar, visibleDistance);
    if (environment.integration.w > 0.0) {
        tFar = min(tFar, tNear + environment.integration.w);
    }
    if (tFar <= tNear) {
        outColor = vec4(0.0);
        return;
    }

    const uint sampleBudget = clamp(environment.identity.z, 8u, 128u);
    const float coarsening = clamp(environment.integration.z, 1.0, 4.0);
    const uint steps = clamp(uint(ceil(float(sampleBudget) / coarsening)),
                             8u, sampleBudget);
    const float intervalLength = tFar - tNear;
    // Interleaved gradient noise modulated by subpixel TAA jitter suppresses
    // wood-grain slicing bands across oblique volume bounds.
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy + view.jitterParams.xy * 64.0, vec2(0.06711056, 0.00583715))));
    vec3 radiance = vec3(0.0);
    float transmittance = 1.0;
    vec3 extent = max(boxMax - boxMin, vec3(1.0e-5));
    float sunLen = length(view.sunDirParam.xyz);
    vec3 dirToSun = (sunLen > 1.0e-5) ? (view.sunDirParam.xyz / sunLen) : vec3(0.0, 1.0, 0.0);
    float mieG = clamp(view.sunDirParam.w != 0.0 ? view.sunDirParam.w : 0.62, -0.92, 0.92);
    float cosSun = dot(rd, dirToSun);
    float hgDenom = max(1.0e-4, 1.0 + mieG * mieG - 2.0 * mieG * cosSun);
    float sunPhase = 0.07957747 * (1.0 - mieG * mieG) / pow(hgDenom, 1.5);
    vec3 sunInscatterBase = max(view.sunColorScatter.rgb, vec3(0.0))
        * max(view.sunColorScatter.w, 0.0)
        * sunPhase;

    // Density-independent emission has no declared global radiance bound.
    // A fixed transmittance cutoff could discard a bright later cell, so visit
    // the complete bounded interval instead of assuming it is negligible.
    for (uint i = 0u; i < steps; ++i) {
        float cellStart = tNear + intervalLength * (float(i) / float(steps));
        float cellEnd = (i + 1u == steps) ? tFar
            : tNear + intervalLength * (float(i + 1u) / float(steps));
        float segmentLength = cellEnd - cellStart;
        if (segmentLength <= 0.0) continue; // Collapsed floating-point cell.
        // Jitter selects a point inside a cell; its entire ds remains weighted.
        // Shared boundaries telescope to the clipped interval, with no skipped
        // prefix, overshoot or accumulated t += dt rounding drift.
        float t = cellStart + segmentLength * jitter;
        vec3 p = ro + rd * t;
        vec3 uvw = clamp((p - boxMin) / extent, vec3(0.0), vec3(1.0));
        // Smoothly feather density and emission across the outer 6% of the
        // volume AABB so grazing rays never reveal hard cubic box silhouettes.
        vec3 edgeDist = min(uvw, vec3(1.0) - uvw);
        float boundaryFeather = smoothstep(0.0, 0.06, min(min(edgeDist.x, edgeDist.y), edgeDist.z));
        vec4 field = texture(environmentTex, uvw);
        float density = max(field.a, 0.0) * boundaryFeather;
        float extinction = density * max(environment.integration.x, 0.0);
        float opticalDepth = extinction * segmentLength;
        float segmentTransmittance = exp(-opticalDepth);
        // Use dimensionless optical depth for the thin-segment limit. The
        // series avoids cancellation in 1-exp(-tau), including exactly sigma=0.
        float integratedLength = opticalDepth < 1.0e-3
            ? segmentLength * (1.0 - opticalDepth * 0.5
                              + opticalDepth * opticalDepth / 6.0)
            : (1.0 - segmentTransmittance) / extinction;
        // Beer-Powder multiple-scattering approximation highlights sunlit
        // cloud rims while preserving zero contribution when sunColorScatter is 0.
        float powder = 1.0 - exp(-extinction * segmentLength * 2.0);
        vec3 sunScatter = sunInscatterBase * extinction * (1.0 + powder) * environment.radianceTint.rgb;
        vec3 emission = max(field.rgb, vec3(0.0))
            * boundaryFeather
            * max(environment.integration.y, 0.0)
            * environment.radianceTint.rgb
            + sunScatter;
        radiance += transmittance * emission * integratedLength;
        transmittance *= segmentTransmittance;
    }

    // Integrated radiance is already weighted: PremultipliedAlphaOver composes
    // L + T*scene and Anew=(1-T)+T*Aold. Post adds the still-unrepresented sky
    // with (1-Anew) only at background depth, so it is attenuated exactly once.
    outColor = vec4(radiance, clamp(1.0 - transmittance, 0.0, 1.0));
}
