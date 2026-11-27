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

layout(set = 1, binding = 2) uniform sampler3D volumeTex;
// Packed field sampling stays local; support bounds describe this publication.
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
    vec4 samplingMinimum; // normalized lower bound, support state in w
    vec4 samplingMaximum; // normalized upper bound
} mistOptics;

// Completed current-eye opaque depth. This draw never attaches depth/G-buffer.
layout(set = 2, binding = 0) uniform sampler2D opaqueDepth;
#include "lib/media_depth.glsl"

#include "lib/mist_scattering.glsl"

#include "lib/mist_sampling.glsl"
#include "lib/mist_ray_support.glsl"

void main() {
    vec3 ro, rd;
    float visibleDistance;
    if (!visibleMediaRay(view.invViewProjection, opaqueDepth, vUV,
                         ro, rd, visibleDistance)) {
        outColor = vec4(0.0);
        return;
    }

    vec3 boxMin = mistOptics.worldMinimum.xyz;
    vec3 boxMax = mistOptics.worldMaximum.xyz;
    vec3 sunDirection = normalize(mistOptics.sunDirectionMaximumDistance.xyz);
    vec3 sunRadiance = mistOptics.sunRadiance.xyz;
    float tNear;
    float tFar;
    if (!intersectMediaBox(ro, rd, boxMin, boxMax, tNear, tFar)) {
        discard;
    }

    tFar = min(tFar, visibleDistance);
    if (tFar <= tNear) {
        outColor = vec4(0.0);
        return;
    }

    const int maximumSteps = int(clamp(mistOptics.identity.w, 8u, 128u));
    float start = max(0.0, tNear);
    // Maximum distance is measured from the visible box entry. With a camera
    // inside the field this is now the near plane, as for environment media.
    if (mistOptics.sunDirectionMaximumDistance.w > 0.0) {
        tFar = min(tFar, start + mistOptics.sunDirectionMaximumDistance.w);
    }
    float lengthInside = max(0.0, tFar - start);
    float stepSize = lengthInside / float(maximumSteps);

    // Support bounds never change the ray interval or its quadrature. They
    // only identify samples whose trilinear water content is exactly zero.
    // A missing, malformed, or incompatible publication takes the full path.
    bool useSupport = false;
    vec3 supportMinimum = vec3(0.0);
    vec3 supportMaximum = vec3(1.0);
    if (mistOptics.identity.x == 2u && mistOptics.identity.y == 192u &&
        mistOptics.mistDynamics.y <= 0.001) {
        float supportState = mistOptics.samplingMinimum.w;
        if (supportState == 1.0) {
            discard;
        }
        if (supportState == 2.0) {
            supportMinimum = mistOptics.samplingMinimum.xyz;
            supportMaximum = mistOptics.samplingMaximum.xyz;
            useSupport = !any(isnan(supportMinimum)) && !any(isinf(supportMinimum)) &&
                         !any(isnan(supportMaximum)) && !any(isinf(supportMaximum)) &&
                         all(lessThanEqual(supportMinimum, supportMaximum));
            // Round outward for comparisons near interpolation boundaries.
            // Sampling clamps UVW, so a bound touching a domain edge cannot
            // exclude coordinates beyond that edge.
            supportMinimum -= vec3(1.0e-5);
            supportMaximum += vec3(1.0e-5);
            supportMinimum = mix(vec3(-3.402823e38), supportMinimum,
                                 greaterThan(supportMinimum, vec3(0.0)));
            supportMaximum = mix(vec3(3.402823e38), supportMaximum,
                                 lessThan(supportMaximum, vec3(1.0)));
        }
    }
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy + view.jitterParams.xy * 64.0, vec2(0.06711056, 0.00583715))));
    if (useSupport && mistRayMissesSamplingSupport(ro, rd, boxMin, boxMax,
            start, stepSize, maximumSteps, jitter, supportMinimum, supportMaximum)) {
        discard;
    }

    vec3 radiance = vec3(0.0);
    vec3 transmittance = vec3(1.0);
    // Incoming light travels away from the sun; scattered light travels to
    // the camera. Both directions reverse relative to sunDirection and rd.
    float cosine = dot(sunDirection, rd);
    float broadPhase = hgPhase(cosine, clamp(mistOptics.phaseRainbow.x, -0.95, 0.95));
    vec3 toCamera = -rd; // Also correct for orthographic views.
    float rainbowAngle = acos(clamp(dot(sunDirection, toCamera), -1.0, 1.0));

    for (int index = 0; index < maximumSteps; ++index) {
        if (max(transmittance.x, max(transmittance.y, transmittance.z)) <= 0.002) {
            break;
        }
        vec3 position = ro + rd * (start + (float(index) + jitter) * stepSize);
        
        vec3 uvw = (position - boxMin) / (boxMax - boxMin);
        if (useSupport && (any(lessThan(uvw, supportMinimum)) ||
                           any(greaterThan(uvw, supportMaximum)))) continue;
        vec3 edgeDist = min(uvw, vec3(1.0) - uvw);
        float boundaryFeather = smoothstep(0.0, 0.05, min(min(edgeDist.x, edgeDist.y), edgeDist.z));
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
        float liquidWater = max(0.0, moments.y) * boundaryFeather;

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
        vec3 rainbow = primaryRainbowRadiance(rainbowAngle, moments.z, moments.w,
            mistOptics.phaseRainbow.z, mistOptics.phaseRainbow.w,
            mistOptics.phaseRainbow.y, mist.velocity.xyz, mistOptics.mistDynamics.x) * liquidWater * sunRadiance;
        vec3 segmentTransmittance = exp(-sigmaT * stepSize);
        vec3 effectiveStep = mix(
            vec3(stepSize),
            (vec3(1.0) - segmentTransmittance) / max(sigmaT, vec3(1.0e-5)),
            greaterThan(sigmaT, vec3(1.0e-4)));
        radiance += transmittance * (broad + rainbow) * effectiveStep;
        transmittance *= segmentTransmittance;
    }

    float mistAlpha = clamp(1.0 - dot(transmittance, vec3(1.0 / 3.0)), 0.0, 1.0);
    if (mistAlpha <= 0.0001 && length(radiance) <= 0.0001) {
        discard;
    }

    outColor = vec4(radiance, mistAlpha);
    // AdditiveWithCoverage keeps artistic RGB addition and source-over scalar
    // opacity. Mean RGB transmittance is only a deferred-sky approximation;
    // it cannot encode exact colored attenuation of the existing scene.
}

