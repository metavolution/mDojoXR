#version 460
//!variant MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_PROCEDURAL_WRITE_VELOCITY=0

#ifndef MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
#define MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER 1
#endif
#ifndef MGFX_PROCEDURAL_WRITE_VELOCITY
#define MGFX_PROCEDURAL_WRITE_VELOCITY MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
#endif
#if MGFX_PROCEDURAL_WRITE_VELOCITY && !MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
#error "procedural velocity requires the normal G-buffer attachment"
#endif

layout(location = 0) in vec2 vUV;

layout(constant_id = 0) const uint FRACTAL_TYPE = 0;

layout(location = 0) out vec4 outColor;
#if MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
layout(location = 1) out vec4 outNormal;
#endif
#if MGFX_PROCEDURAL_WRITE_VELOCITY
layout(location = 2) out vec2 outVelocity;
#endif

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

struct InstanceData {
    mat4 model;          // 64 bytes
    vec4 baseColorTint;  // 16 bytes
    vec4 pbrOverride;    // 16 bytes
    vec4 velocity;       // 16 bytes
};

layout(set = 1, binding = 1, std430) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

layout(set = 1, binding = 2) uniform sampler3D volumeTex;

// Versioned renderer-facing experiment contract. It is always bound (ordinary
// procedural worlds use a zero record) so descriptor compatibility is stable.
layout(set = 1, binding = 3, std140) uniform MistVolumeOpticsBlock {
    uvec4 identity;
    vec4 worldMinimum;
    vec4 worldMaximum;
    vec4 sunDirectionMaximumDistance;
    vec4 sunRadiance;
    vec4 ambientRadiance;
    vec4 scatteringPerLiquidWater;
    vec4 absorptionPerLiquidWater;
    vec4 phaseRainbow;
    vec4 mistDynamics;
    vec4 samplingMinimum;
    vec4 samplingMaximum;
} mistOptics;

layout(push_constant) uniform PushConstants {
    mat4 groupModel;
    uint activeCount;
    uint colorEffect;
    uint stageMask;
    float time;
    float chromaBreath;
    float lumaDrift;
    float paletteBlend;
    float hueRotation; // 16-byte alignment explicit padding
    vec4 audioSpectrum;
    float temporalFeedbackBlend;
    uint temporalReset;
} pc;

layout(set = 2, binding = 0) uniform sampler2D prevFrameTex;

const uint kExperimentMistStage = 0x4D495354u; // "MIST"

// Ray/box interval in world metres. The experiment field is a bounded
// camera-independent volume, so samples outside this interval are exactly zero.
bool intersectExperimentMistBox(vec3 ro, vec3 rd, vec3 boxMin, vec3 boxMax,
                                out float tNear, out float tFar) {
    vec3 invDir = 1.0 / rd;
    vec3 a = (boxMin - ro) * invDir;
    vec3 b = (boxMax - ro) * invDir;
    vec3 lo = min(a, b);
    vec3 hi = max(a, b);
    tNear = max(max(lo.x, lo.y), lo.z);
    tFar = min(min(hi.x, hi.y), hi.z);
    return tFar >= max(tNear, 0.0);
}

#include "lib/mist_scattering.glsl"

#include "lib/mist_sampling.glsl"

void renderExperimentMist() {
    vec2 ndc = vUV * 2.0 - 1.0;
    vec4 target = view.invViewProjection * vec4(ndc, 1.0, 1.0);
    vec3 ro = view.eyePosWorld.xyz;
    vec3 rd = normalize(target.xyz / target.w - ro);

    vec3 boxMin = mistOptics.worldMinimum.xyz;
    vec3 boxMax = mistOptics.worldMaximum.xyz;
    vec3 sunDirection = normalize(mistOptics.sunDirectionMaximumDistance.xyz);
    vec3 sunRadiance = mistOptics.sunRadiance.xyz;
    float tNear;
    float tFar;
    if (!intersectExperimentMistBox(ro, rd, boxMin, boxMax, tNear, tFar)) {
        discard;
    }

    const int maximumSteps = int(clamp(mistOptics.identity.w, 8u, 128u));
    float start = max(0.0, tNear);
    float lengthInside = max(0.0, tFar - start);
    float stepSize = lengthInside / float(maximumSteps);
    vec3 radiance = vec3(0.0);
    vec3 transmittance = vec3(1.0);
    // Incoming light travels away from the sun; scattered light travels to
    // the camera. Both directions reverse relative to sunDirection and rd.
    float cosine = dot(sunDirection, rd);
    float broadPhase = hgPhase(cosine, clamp(mistOptics.phaseRainbow.x, -0.95, 0.95));

    float jitter = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
    for (int index = 0; index < maximumSteps; ++index) {
        vec3 position = ro + rd * (start + (float(index) + jitter) * stepSize);
        
        // Analytical terrain collision check: stop raymarch once the ray hits the ground surface!
        float groundY = 0.42 * (0.55 * sin(0.46 * position.x + 0.19 * position.z)
                              + 0.28 * cos(0.91 * position.z - 0.17 * position.x)
                              + 0.17 * sin(1.57 * position.x - 1.13 * position.z) - 0.28);
        if (position.y < groundY) {
            break;
        }

        vec3 uvw = (position - boxMin) / (boxMax - boxMin);
        float advectionTime = mistOptics.mistDynamics.y;
        ExperimentMistSample mist;
        if (advectionTime > 0.001) {
            // Advection may move a dry initial sample into wet material, so
            // retain the original combined sampling path for this case.
            mist = sampleExperimentMist(uvw);
            vec3 advectedUvw = uvw - (mist.velocity.xyz * advectionTime) / (boxMax - boxMin);
            ExperimentMistSample advectedMist = sampleExperimentMist(advectedUvw);
            mist.waterMoments = advectedMist.waterMoments;
        } else {
            mist.waterMoments = sampleExperimentMistChannel(uvw, 0);
            // A zero-density sample contributes no scattering or extinction,
            // irrespective of velocity and the anisotropic-density setting.
            if (mist.waterMoments.y <= 0.0) continue;
            bool needsVelocity = mistOptics.mistDynamics.z != 0.0 ||
                (mistOptics.phaseRainbow.y != 0.0 && mistOptics.mistDynamics.x != 0.0);
            mist.velocity = needsVelocity ? sampleExperimentMistChannel(uvw, 1) : vec4(0.0);
        }

        vec4 moments = mist.waterMoments;
        float liquidWater = max(0.0, moments.y);

        vec3 toCamera = normalize(ro - position);
        float velocitySpeed = length(mist.velocity.xyz);
        if (velocitySpeed > 0.001) {
            float alignment = dot(mist.velocity.xyz / velocitySpeed, toCamera);
            liquidWater *= (1.0 + alignment * mistOptics.mistDynamics.z);
        }

        if (liquidWater <= 1.0e-8) continue;
        vec3 sigmaS = mistOptics.scatteringPerLiquidWater.xyz * liquidWater;
        vec3 sigmaT = sigmaS + mistOptics.absorptionPerLiquidWater.xyz * liquidWater;
        // Broad scattering remains spectrally neutral; the narrow caustic is
        // added separately so white spray and rainbow do not double-count.
        vec3 broad = (sunRadiance * broadPhase + mistOptics.ambientRadiance.xyz) * sigmaS;
        float rainbowAngle = acos(clamp(dot(sunDirection, toCamera), -1.0, 1.0));
        vec3 rainbow = primaryRainbowRadiance(rainbowAngle, moments.z, moments.w,
            mistOptics.phaseRainbow.z, mistOptics.phaseRainbow.w,
            mistOptics.phaseRainbow.y, mist.velocity.xyz, mistOptics.mistDynamics.x) * liquidWater * sunRadiance;
        radiance += transmittance * (broad + rainbow) * stepSize;
        transmittance *= exp(-sigmaT * stepSize);
    }

    float mistAlpha = clamp(1.0 - dot(transmittance, vec3(1.0 / 3.0)), 0.0, 1.0);
    if (mistAlpha <= 0.0001 && length(radiance) <= 0.0001) {
        discard;
    }

    outColor = vec4(radiance, mistAlpha);
#if MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
    outNormal = vec4(0.0, 1.0, 0.0, 0.0);
#endif
#if MGFX_PROCEDURAL_WRITE_VELOCITY
    outVelocity = vec2(0.0);
#endif
    // The volume must not occlude later translucent droplets; its contribution
    // belongs behind all finite-depth opaque geometry but at the far plane.
    gl_FragDepth = 1.0;
}

// Polynomial smooth minimum (IQ)
float smin(float a, float b, float k) {
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

// Blend colors based on distance (IQ)
vec3 blendColor(float d1, float d2, vec3 col1, vec3 col2, float k) {
    float h = clamp(0.5 + 0.5 * (d2 - d1) / k, 0.0, 1.0);
    return mix(col2, col1, h);
}

vec4 sampleVolume(vec3 localPos) {
    vec3 tc = localPos * 0.5 + 0.5;
    if (tc.x < 0.0 || tc.x > 1.0 || tc.y < 0.0 || tc.y > 1.0 || tc.z < 0.0 || tc.z > 1.0) return vec4(0.0);
    
    // Hardware trilinear interpolation via VkImage3D + VkSampler
    return texture(volumeTex, tc);
}

// Decoupled via include

// --- Dynamic Fractal Component Assembly ---
#include "lib/fractals/epimorph.glsl"
#include "lib/fractals/octonion.glsl"
#include "lib/fractals/mandelbulb.glsl"
#include "lib/fractals/dielectric.glsl"

struct Hit {
    float d;
    vec3 color;
};

Hit map(vec3 p) {
    Hit hit;
    hit.d = 1000.0;
    hit.color = vec3(1.0);
    
    uint count = min(pc.activeCount, 64);
    for (uint i = 0; i < count; i++) {
        vec3 center = instances[i].model[3].xyz;
        // Audio reactive radius!
        float audioBass = pc.audioSpectrum.x;
        float radiusBase = length(instances[i].model[0].xyz);
        float radius = radiusBase * (1.0 + audioBass * 0.5 + 0.1 * sin(pc.time * 2.0 + center.x * 5.0 + center.y * 5.0));
        
        float d = length(p - center) - radius;
        
        if (i == 0) {
            hit.d = d;
            hit.color = instances[i].baseColorTint.rgb;
        } else {
            hit.color = blendColor(hit.d, d, hit.color, instances[i].baseColorTint.rgb, 0.15);
            hit.d = smin(hit.d, d, 0.15);
        }
    }
    
    // Smoothly blend the selected Fractal into the instance cluster
    vec3 morphGlow;
    float morphD = 1000.0;
    
    // Extracted into lib/fractals/ for educational clarity and modularity
    if (FRACTAL_TYPE == 3) {
        morphD = mapDielectric((p - vec3(0.0, 3.0, 0.0)) / 2.5, morphGlow) * 2.5;
    } else if (FRACTAL_TYPE == 2) {
        morphD = mapMandelbulb((p - vec3(0.0, 4.0, 0.0)) / 3.0, morphGlow) * 3.0;
    } else if (FRACTAL_TYPE == 1) {
        morphD = mapOctonionG2((p - vec3(0.0, 4.0, 0.0)) / 3.0, morphGlow) * 3.0;
    } else {
        morphD = mapEpiMorph((p - vec3(0.0, 3.0, 0.0)) / 2.5, morphGlow) * 2.5;
    }
    
    if (morphD < hit.d) {
        hit.color = blendColor(hit.d, morphD, hit.color, morphGlow, 0.6);
        hit.d = smin(hit.d, morphD, 0.6);
    }
    
    // Add fluid volume SDF
    float audioMid = pc.audioSpectrum.y;
    vec4 fluidData = sampleVolume(p / 10.0);
    float fluidDensity = fluidData.w;
    // Audio expands/contracts the fluid density threshold
    float fluidSDF = (0.1 - fluidDensity * (1.0 + audioMid * 2.0)) * 5.0; // tuning: distance scale
    
    // Smooth bounded box to avoid infinite artifacts
    vec3 boxP = abs(p / 10.0) - vec3(1.0);
    float boxD = length(max(boxP, 0.0)) * 10.0;
    fluidSDF = max(fluidSDF, boxD);
    
    if (fluidSDF < hit.d) {
        vec3 fluidColor = mix(vec3(0.1, 0.5, 1.0), vec3(1.0, 0.2, 0.5), fluidDensity) * (0.8 + 0.2 * sin(pc.time * 2.0 + p.y));
        hit.color = blendColor(hit.d, fluidSDF, hit.color, fluidColor, 0.5);
        hit.d = smin(hit.d, fluidSDF, 0.3);
    }
    
    // ---------------------------------------------------------
    // Procedural Woodland World 
    // Adds scene scale and occlusion to frame the volumetric mist
    // ---------------------------------------------------------
    
    // 1. Terrain with rolling hills
    float terrainD = p.y + 2.0 
        - 1.5 * sin(p.x * 0.15) * cos(p.z * 0.15) 
        - 0.4 * sin(p.x * 0.7 + p.z * 0.4);
        
    if (terrainD < hit.d) {
        hit.color = blendColor(hit.d, terrainD, hit.color, vec3(0.06, 0.09, 0.04), 0.5);
        hit.d = smin(hit.d, terrainD, 0.5);
    }
    
    // 2. Repetitive Tree Cells
    float spacing = 12.0;
    vec2 id = floor(p.xz / spacing + 0.5);
    id = clamp(id, vec2(-5.0), vec2(5.0));
    
    // Hollow out the center cell so the sprinkler has space
    if (length(id) > 0.5) {
        vec2 q = p.xz - id * spacing;
        
        float seed = fract(sin(dot(id, vec2(12.9898, 78.233))) * 43758.5453);
        q -= vec2(sin(seed * 6.28), cos(seed * 6.28)) * 1.5;
        
        // Wind sway based on height
        float heightFactor = max(0.0, p.y + 2.0);
        float swayX = sin(pc.time * 1.5 + id.x * 3.0) * 0.05 * heightFactor;
        float swayZ = cos(pc.time * 1.2 + id.y * 3.0) * 0.05 * heightFactor;
        q -= vec2(swayX, swayZ);
        
        float trunkRadius = 0.3 + 0.2 * fract(seed * 11.0);
        float trunkD = length(q) - trunkRadius * clamp(1.0 - (p.y + 2.0) * 0.04, 0.3, 1.0);
        float treeHeight = 8.0 + seed * 6.0;
        
        float trunkDist = max(trunkD, p.y - treeHeight);
        trunkDist = max(trunkDist, -(p.y + 3.0));
        
        vec3 canopyP = vec3(q.x, p.y - treeHeight + 1.0, q.y);
        float canopyRadius = 3.0 + seed * 1.5; 
        float cNoise = 0.6 * (sin(p.x * 2.0) * cos(p.y * 2.0) * sin(p.z * 2.0));
        float canopyDist = length(canopyP) - canopyRadius + cNoise;
        
        float treeD = smin(trunkDist, canopyDist, 1.0);
        
        if (treeD < hit.d) {
            vec3 trunkCol = vec3(0.12, 0.08, 0.04);
            vec3 leafCol = vec3(0.06, 0.22 + 0.1 * fract(seed * 31.0), 0.04);
            float hMix = smoothstep(2.0, treeHeight - 2.0, p.y);
            vec3 treeCol = mix(trunkCol, leafCol, hMix);
            
            hit.color = blendColor(hit.d, treeD, hit.color, treeCol, 0.4);
            hit.d = smin(hit.d, treeD, 0.4);
        }
    }
    return hit;
}

// --- Educational Component Assembly ---
// Lighting and volumetrics are decoupled into their own modules.
// They rely on the `map()` function defined above.
#include "lib/lighting.glsl"
#include "lib/volumetrics.glsl"

void main() {
    if (pc.stageMask == kExperimentMistStage) {
        renderExperimentMist();
        return;
    }
    
    vec2 ndc = vUV * 2.0 - 1.0;
    mat4 invProj = view.invViewProjection; 
    
    vec4 target = invProj * vec4(ndc.x, ndc.y, 1.0, 1.0);
    vec3 rayDir = normalize(target.xyz / target.w - view.eyePosWorld.xyz);
    
    vec3 ro = view.eyePosWorld.xyz;
    vec3 rd = rayDir;
    
    float t = 0.0;
    const int max_iters = 128;
    const float max_t = 100.0;
    
    // Volumetric Participating Media State
    vec3 volumetricScattering = vec3(0.0);
    float transmittance = 1.0;
    vec3 lightDir = normalize(view.sunDirParam.xyz);
    vec3 lightColor = vec3(1.0, 0.9, 0.7) * view.sunDirParam.w;
    
    // Henyey-Greenstein Phase Function for forward scattering
    float phaseMie = phaseHenyeyGreenstein(dot(rd, lightDir), 0.65);
    
    for (int i = 0; i < max_iters; i++) {
        vec3 p = ro + rd * t;
        Hit hit = map(p);
        
        // --- Volumetric Light Shafts & Extinction ---
        vec4 fluidDataAtRay = sampleVolume(p / 10.0);
        float density = fluidDataAtRay.w * 0.12;
        
        // Adaptive ray step to ensure we capture volumetric structures
        float maxStep = (abs(p.x) < 10.0 && abs(p.y) < 10.0 && abs(p.z) < 10.0) ? 0.1 : 5.0;
        float stepSize = clamp(hit.d, 0.02, maxStep);
        
        // Integrate the participating medium
        integrateVolumeStep(p, lightDir, lightColor, stepSize, density, phaseMie, volumetricScattering, transmittance);
        
        if (transmittance < 0.01) {
#if MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
            outNormal = vec4(0.0, 1.0, 0.0, 0.0);
#endif
#if MGFX_PROCEDURAL_WRITE_VELOCITY
            outVelocity = vec2(0.0);
#endif
            outColor = vec4(volumetricScattering, 1.0);
            gl_FragDepth = 0.999;
            return;
        }
        
        if (hit.d < 0.001) {
            vec3 hitPos = p;
            vec3 normal = calcNormal(hitPos);
            
            // Decoupled Lighting Evaluation
            vec3 finalColor = evaluateLighting(hitPos, normal, hit.color, ro, view.sunDirParam, pc.audioSpectrum);
            
            // G-Buffer Output: Normal and Velocity
#if MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
            outNormal = vec4(normal, 0.5);
#endif
            
            // Depth & Velocity Tracking for TAA
            vec4 clipPos = view.viewProjection * vec4(hitPos, 1.0);
            vec4 prevClipPos = view.prevViewProjection * vec4(hitPos, 1.0); 
            
            vec2 currentNdc = clipPos.xy / max(clipPos.w, 0.00001) - view.jitterParams.xy;
            vec2 prevNdc    = prevClipPos.xy / max(prevClipPos.w, 0.00001) - view.jitterParams.zw;
            
            vec4 fluidDataAtHit = sampleVolume(hitPos / 10.0);
            vec2 motionVector = (currentNdc - prevNdc) * 0.5 + fluidDataAtHit.xy * 0.05;
#if MGFX_PROCEDURAL_WRITE_VELOCITY
            outVelocity = motionVector;
#endif
            
            // Apply volumetric depth extinction and add scattered light shafts
            finalColor = finalColor * transmittance + volumetricScattering;

            // Educational Annotation: Epimorphic Recursive Image Feedback
            if (pc.temporalFeedbackBlend > 0.0 && pc.temporalReset == 0) {
                vec2 reprojectedUV = vUV - motionVector;
                vec3 prevColor = texture(prevFrameTex, reprojectedUV).rgb;
                finalColor = mix(finalColor, prevColor, pc.temporalFeedbackBlend);
            }
            
            outColor = vec4(finalColor, 1.0);
            gl_FragDepth = clipPos.z / clipPos.w;
            return;
        }
        t += stepSize;
        if (t > max_t) break;
    }
    
    // Evaluate procedural skybox and composite volumetrics
#if MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER
    outNormal = vec4(0.0, 1.0, 0.0, 0.0);
#endif
#if MGFX_PROCEDURAL_WRITE_VELOCITY
    outVelocity = vec2(0.0);
#endif
    outColor = vec4(evaluateSkybox(rd, lightDir, lightColor, transmittance, volumetricScattering), 1.0);
    gl_FragDepth = 0.9999;
}
