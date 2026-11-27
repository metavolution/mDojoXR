// shaders/lib/mesh_refraction_volume.glsl — Thin-Slab IoR Refraction & Beer-Lambert Volume Attenuation
//
// Isolated to Extended/translucent materials (!MGFX_MESH_CORE_MATERIAL):
// projects world normal into clip space as a displacement direction, samples
// the captured post-opaque HDR target (`opaqueSceneMap`), and applies
// KHR_materials_volume Beer-Lambert path-length transmittance.

#if !MGFX_MESH_CORE_MATERIAL
#include "mgfx/MeshLightingContract.h"
// Surface-only is an explicit draw intent and also applies to closed particle
// surfaces. Scene-depth water separately opts into the receiver-path model.
bool surfaceWaterOpticsEnabled(uint featureFlags, float ior, float transmission) {
    return (featureFlags & 262144u) != 0u && ior > 1.001 && transmission > 0.0;
}

// View-path scattering is explicitly opt-in; tint and strength are bounded
// independently of the already-lit opaque snapshot.
vec3 naturalWaterTransport(vec3 behind, vec3 extinction, vec3 irradiance,
                           vec3 scatterTint, float scatterStrength) {
    if (any(isnan(scatterTint)) || any(isinf(scatterTint)) ||
        isnan(scatterStrength) || isinf(scatterStrength))
        return behind * extinction;
    vec3 weight = clamp(scatterTint, vec3(0.0), vec3(1.0)) * clamp(scatterStrength, 0.0, 1.0);
    vec3 scatter = min(sanitizeHdr(irradiance), vec3(64.0)) * weight;
    return behind * extinction + scatter * (vec3(1.0) - extinction);
}

// Straight-alpha output: combine the ordinary and water portions as covered
// radiance before dividing by their combined opacity. Authored alpha remains
// the outer coverage, including on wave tops.
// Returns (water fraction, output alpha, normalized water color weight).
vec3 surfaceWaterCoverage(float transmission, float foam, float alpha, float upward) {
    float water = clamp(transmission, 0.0, 1.0) * (1.0 - clamp(foam, 0.0, 1.0));
    float bodyAlpha = mix(0.24, 1.0, clamp(upward, 0.0, 1.0));
    float opacity = mix(1.0, bodyAlpha, water);
    return vec3(water, clamp(alpha, 0.0, 1.0) * opacity, water * bodyAlpha / opacity);
}

// The solid-top look interprets authored alpha as water color coverage, while
// retaining the ordinary surface unchanged when that coverage is zero.
vec3 solidTopWaterCoverage(float transmission, float foam, float alpha, float upward) {
    float coverage = clamp(transmission * clamp(alpha, 0.0, 1.0) *
                           (1.0 - clamp(foam, 0.0, 1.0)), 0.0, 1.0);
    if (coverage <= 0.0) return vec3(0.0, alpha, 0.0);
    return vec3(coverage, mix(0.24, 1.0, max(upward, 1.0 - coverage)), coverage);
}

// Follow the same admitted environment policy for both surface and
// scene-depth water. The fallback cube is black when IBL is disabled.
vec3 waterEnvironmentRadiance(vec3 reflectedRay, float roughness) {
#if MGFX_MESH_AMBIENT_PROBE == 3
    return vec3(0.0);
#else
    return (MGFX_MESH_AMBIENT_PROBE == 2 ||
            (MGFX_MESH_AMBIENT_PROBE != 1 && atmos.atmosControl.z > 0.5))
        ? textureLod(envRadianceMap, reflectedRay, roughness * atmos.atmosControl.w).rgb
        : sampleAnalyticalSky(reflectedRay);
#endif
}

float lagoonWaterCoverage(float transmission, float alpha, float foam) {
    return clamp(transmission * clamp(alpha, 0.0, 1.0) *
                 (1.0 - clamp(foam, 0.0, 1.0)), 0.0, 1.0);
}

vec3 lagoonWaterExtinction(vec3 extinction, float upward) {
    float lagoonBody = mix(0.34, 1.0, upward);
    return mix(extinction,
        pow(clamp(extinction, vec3(1.0e-4), vec3(1.0)), vec3(2.35, 0.86, 0.64)),
        lagoonBody);
}

float lagoonWaterFresnel(float fresnel, float cosView, float upward) {
    float lagoonFresnel = clamp(0.40 + 0.54 * pow(1.0 - cosView, 2.1), 0.40, 0.94);
    return mix(fresnel, lagoonFresnel, upward);
}

// Read-only observations of the admitted scene-depth path. Contact reports a
// separate same-pixel camera interval and scalar-transmission fidelity; it is
// not a certified refracted hit or an applied contact blend in this shader.
vec3 waterOpticalDiagnostic(int mode, bool receiverPathFound, bool receiverFound,
                            float travel, vec3 behind, vec3 extinction,
                            ivec2 depthExtent, vec2 fragUV, vec3 viewRay, vec3 normal,
                            bool mediumEnabled, bool lagoon, float upward, bool intervalDepth) {
    if (mode == 1) return receiverFound ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    if (mode == 2) return receiverFound ? vec3(clamp(travel / 16.0, 0.0, 1.0)) : vec3(1.0, 0.0, 1.0);
    if (mode == 3) return receiverFound ? clamp(extinction, vec3(0.0), vec3(1.0)) : vec3(1.0, 0.0, 1.0);
    if (mode == 5) return receiverFound ? vec3(0.0, 1.0, 0.0)
        : receiverPathFound ? vec3(1.0, 0.5, 0.0) : vec3(1.0, 0.0, 0.0);
    if (mode == 6) return receiverFound
        ? behind * extinction + vec3(0.0, 0.0, MGFX_WATER_DIAGNOSTIC_BLUE_MARKER)
        : vec3(8.0, 0.0, 8.0);
    if (mode == 4) {
        if (receiverFound) return vec3(0.0, 1.0, 0.0);
        float distance, weight, scalar, fidelity;
        int status = waterNearContactObservationStatus(activeInvViewProjection(), opaqueDepthMap,
            depthExtent, fragUV, vWorldPos, viewRay, normal, intervalDepth, distance, weight);
        if (status == 0) return vec3(1.0, 0.0, 0.0);
        if (status == 1) return vec3(1.0, 1.0, 0.0);
        if (status == 2) return vec3(0.0, 0.0, 1.0);
        vec3 contactExtinction = mediumEnabled
            ? waterTransmittance(mat_.attenuationColor.xyz, mat_.transmissionVolume.z, distance)
            : vec3(1.0);
        if (lagoon) contactExtinction = lagoonWaterExtinction(contactExtinction, upward);
        if (!waterNearContactTransmission(contactExtinction, scalar, fidelity)) return vec3(1.0, 0.5, 0.0);
        return weight * fidelity < 0.99999 ? vec3(0.0, 1.0, 1.0) : vec3(1.0);
    }
    return vec3(0.0);
}

// Straight-alpha blending leaves coverage*(1-F) of the *actual* destination
// samples in place. No resolved foreground color or invented medium path is
// introduced when the four-sample receiver certificate is unavailable.
vec4 waterIntervalInterfaceFallback(vec3 surface, vec3 reflected, vec3 waterAdded,
                                    float coverage, float fresnel) {
    float c=clamp(coverage,0.0,1.0), f=clamp(fresnel,0.0,1.0);
    float alpha=(1.0-c)+c*f;
    vec3 numerator=(1.0-c)*surface+c*(f*reflected+waterAdded);
    return alpha>1.0e-7 ? vec4(numerator/alpha,alpha) : vec4(0.0);
}

void applyMeshRefractionAndVolume(uint materialTextureFlags,
                                  const MeshSurfaceState s,
                                  const MeshWaterDetail waterDetail,
                                  vec3 V,
                                  vec3 ambientIrradiance,
                                  vec3 direct,
                                  vec3 emissive,
                                  float preparedTransmission,
                                  inout vec3 finalColor,
                                  inout float baseAlpha) {
    bool wantRefr = (pc.featureFlags & 128u) != 0u;
    float surfaceIor   = mat_.normalAlphaIor.z;
    float transmission = clamp(mat_.transmissionVolume.x, 0.0, 1.0);
    bool sceneDepthWater = (materialTextureFlags & MAT_FLAG_SCENE_DEPTH_WATER) != 0u;
    bool surfaceOnlyWater = surfaceWaterOpticsEnabled(pc.featureFlags, surfaceIor, transmission);
    if (preparedTransmission >= 0.0) {
        transmission = preparedTransmission;
    } else if ((wantRefr || surfaceOnlyWater) && transmission > 0.0 &&
        hasMaterialTexture(materialTextureFlags, MAT_TEX_TRANSMISSION)) {
        transmission *= texture(transmissionSampler, s.uv).r;
        transmission = clamp(transmission, 0.0, 1.0);
    }

    if (surfaceOnlyWater) {
        // This branch needs no opaque color or depth. The planar helper uses
        // the admitted reflection bit and falls back to environment radiance.
        if (transmission > 0.0) {
            float upward = smoothstep(0.18, 0.55, s.N.y);
            float foam = waterDetail.observedFoam;
            vec3 coverage = ((decodeMaterialExtFlags(mat_.waterOptics.w) & MAT_EXT_WATER_SOLID_TOP) != 0u)
                ? solidTopWaterCoverage(transmission, foam, baseAlpha, upward)
                : surfaceWaterCoverage(transmission, foam, baseAlpha, upward);
            if (coverage.x > 0.0 && coverage.y > 0.0) {
                float cosView = clamp(dot(s.N, V), 0.0, 1.0);
                vec3 sunDir = safeNormalizeOr(view.sunDirParam.xyz, vec3(0.0, 1.0, 0.0));
                float waveSlope = upward * clamp(1.0 - s.N.y, 0.0, 1.0);
                float crest = pow(clamp(dot(-V, sunDir) * 0.5 + 0.5, 0.0, 1.0), 3.0) * waveSlope;
                vec3 body = (min(sanitizeHdr(ambientIrradiance), vec3(64.0)) * 0.32
                           + min(sanitizeHdr(view.sunColorScatter.rgb), vec3(64.0)) * crest * 0.22
                           + vec3(0.02, 0.14, 0.24) * (0.45 + 0.55 * waveSlope))
                          * mix(vec3(0.18, 0.56, 0.78), clamp(s.baseAlbedo, vec3(0.0), vec3(1.0)), 0.65);
                vec3 env = waterEnvironmentRadiance(reflect(-V, s.N), s.roughness);
                vec3 reflected = planarReflectionRadiance(max(env, vec3(0.0)) * (1.0 - 0.55 * s.roughness), s.N, s.roughness);
                float fresnel = mix(waterFresnel(surfaceIor, cosView),
                    clamp(0.89 + 0.08 * pow(1.0 - cosView, 1.8), 0.89, 0.97), upward);
                vec3 surfaceColor = mix(body, reflected, fresnel)
                    + min(sanitizeHdr(direct), vec3(64.0)) * mix(0.36, 0.05, upward)
                    + min(sanitizeHdr(emissive), vec3(64.0));
                finalColor = mix(finalColor, surfaceColor, coverage.z);
            }
            baseAlpha = coverage.y;
        }
        return;
    }

    if (sceneDepthWater && wantRefr && surfaceIor > 1.001 && transmission > 0.0) {
        bool intervalDepth = opticalDepth.x > 0.5;
        bool lagoon = (pc.featureFlags & 524288u) != 0u;
        float lagoonCoverage = lagoon
            ? lagoonWaterCoverage(transmission, vColor.a, waterDetail.observedFoam) : 0.0;
        if (lagoon && lagoonCoverage <= 0.0) return;
        ivec2 fullDepthExtent = textureSize(opaqueDepthMap, 0);
        vec2 fragUV = all(greaterThan(fullDepthExtent, ivec2(1)))
            ? (gl_FragCoord.xy / vec2(fullDepthExtent))
            : clamp((vClipPos.xy / max(abs(vClipPos.w), EPS)) * 0.5 + 0.5, vec2(0.0), vec2(1.0));
        vec3 viewRay = -V;
        vec3 refractedRay = refract(viewRay, s.N, 1.0 / surfaceIor);
        float cosView = clamp(dot(s.N, V), 0.0, 1.0);
        float fresnel = waterFresnel(surfaceIor, cosView);

        vec2 receiverUV;
        float travel;
        bool receiverPathFound = waterReceiverPathWithExtent(
            activeViewProjection(), activeInvViewProjection(),
            opaqueDepthMap, fullDepthExtent, fragUV, vWorldPos, viewRay, s.N,
            refractedRay, intervalDepth, receiverUV, travel);
        bool receiverFound = receiverPathFound;
        ivec2 colorExtent = textureSize(opaqueSceneMap, 0);
        ivec2 colorPixel = ivec2(0);
        if (receiverFound) {
            receiverFound = waterColorFootprintValid(
                activeInvViewProjection(), opaqueDepthMap, fullDepthExtent, colorExtent,
                receiverUV, vWorldPos, viewRay, s.N, intervalDepth, colorPixel);
            if (receiverFound && intervalDepth)
                receiverFound = waterIntervalColorCovered(texelFetch(opaqueSceneMap,colorPixel,0));
        }
        if (intervalDepth && !receiverFound) {
            int opticalDebug = int(mat_.waterOptics.z + 0.5);
            float upward = smoothstep(0.18, 0.55, s.N.y);
            if (opticalDebug >= 1 && opticalDebug <= 6) {
                finalColor = waterOpticalDiagnostic(opticalDebug,receiverPathFound,false,0.0,
                    vec3(0.0),vec3(1.0),fullDepthExtent,fragUV,viewRay,s.N,
                    lagoon || mat_.waterOptics.x <= 0.5 || mat_.waterOptics.y > 0.5,
                    lagoon,upward,true);
                baseAlpha = 1.0;
                return;
            }
            vec3 env = waterEnvironmentRadiance(reflect(-V,s.N),s.roughness);
            vec3 reflected = planarReflectionRadiance(max(env,vec3(0.0))*(1.0-0.55*s.roughness),s.N,s.roughness);
            float coverage = lagoon ? lagoonCoverage : transmission*(1.0-waterDetail.observedFoam);
            float effectiveFresnel = lagoon ? lagoonWaterFresnel(fresnel,cosView,upward) : fresnel;
            vec3 added = lagoon ? min(sanitizeHdr(direct),vec3(64.0))*mix(1.0,0.46,upward)
                                + min(sanitizeHdr(emissive),vec3(64.0)) : vec3(0.0);
            vec4 fallback=waterIntervalInterfaceFallback(finalColor,reflected,added,coverage,effectiveFresnel);
            finalColor=fallback.rgb; baseAlpha=fallback.a;
            return;
        }
        if (!receiverFound) {
            receiverUV = fragUV;
            float thicknessTexel = hasMaterialTexture(materialTextureFlags, MAT_TEX_THICKNESS)
                ? texture(thicknessSampler, s.uv).g : 1.0;
            float slab = max(mat_.transmissionVolume.y * thicknessTexel, 0.0);
            travel = min(slab / max(-dot(refractedRay, s.N), 0.15), 64.0);
        }
        float refrLod = clamp((s.roughness - 0.04) * 4.0, 0.0, 2.0);
        // Receiver rejection varies within a fragment quad. Its slab fallback
        // must not use implicit derivatives; retain the explicit roughness LOD
        // and the original near-zero threshold. Certified hits stay point reads.
        vec4 captured = receiverFound
            ? texelFetch(opaqueSceneMap, colorPixel, 0)
            : textureLod(opaqueSceneMap, receiverUV, refrLod > 0.01 ? refrLod : 0.0);
        vec3 behind = captured.rgb;
        float uncovered = 1.0 - clamp(captured.a, 0.0, 1.0);
        if (uncovered > 0.0) {
            behind += uncovered * sampleAnalyticalSky(refractedRay);
        }
        vec3 through;
        if (lagoon) {
            // Named artistic lagoon optics intentionally bypass the clear
            // natural-medium profile, as in the donor. The receiver path and
            // its undistorted slab fallback remain the production contract.
            float upward = smoothstep(0.18, 0.55, s.N.y);
            float lagoonBody = mix(0.34, 1.0, upward);
            vec3 extinction = waterTransmittance(mat_.attenuationColor.xyz,
                                                  mat_.transmissionVolume.z, travel);
            extinction = lagoonWaterExtinction(extinction, upward);
            vec3 sunDir = safeNormalizeOr(view.sunDirParam.xyz, vec3(0.0, 1.0, 0.0));
            float waveSlope = upward * clamp(1.0 - s.N.y, 0.0, 1.0);
            float crest = pow(clamp(dot(-V, sunDir) * 0.5 + 0.5, 0.0, 1.0), 3.0) * waveSlope;
            vec3 scatterTint = mix(s.baseAlbedo, s.baseAlbedo * vec3(0.14, 0.78, 0.98), lagoonBody);
            vec3 scatter = (max(ambientIrradiance, vec3(0.0)) * mix(0.25, 0.42, lagoonBody)
                          + sanitizeHdr(view.sunColorScatter.rgb) * crest * mix(0.14, 0.36, upward)
                          + vec3(0.03, 0.22, 0.38) * waveSlope * upward) * scatterTint;
            through = behind * extinction + scatter * (vec3(1.0) - extinction);
            vec3 env = waterEnvironmentRadiance(reflect(-V, s.N), s.roughness);
            vec3 reflected = planarReflectionRadiance(max(env, vec3(0.0)) * (1.0 - 0.55 * s.roughness), s.N, s.roughness);
            float effectiveFresnel = lagoonWaterFresnel(fresnel, cosView, upward);
            vec3 waterDirect = min(sanitizeHdr(direct), vec3(64.0)) * mix(1.0, 0.46, upward);
            vec3 waterColor = mix(through, reflected, effectiveFresnel) + waterDirect
                            + min(sanitizeHdr(emissive), vec3(64.0));
            finalColor = mix(finalColor, waterColor, lagoonCoverage);
            baseAlpha = 1.0;
            int opticalDebug = int(mat_.waterOptics.z + 0.5);
            if (opticalDebug >= 1 && opticalDebug <= 6)
                finalColor = waterOpticalDiagnostic(opticalDebug, receiverPathFound, receiverFound,
                    travel, behind, extinction, fullDepthExtent, fragUV, viewRay, s.N, true, true, upward, intervalDepth);
            return;
        }
        vec3 appliedExtinction = vec3(1.0);
        if (mat_.waterOptics.x > 0.5) {
            if (mat_.waterOptics.y > 0.5) {
                vec3 extinction = waterTransmittance(mat_.attenuationColor.xyz,
                                                     mat_.transmissionVolume.z, travel);
                appliedExtinction = extinction;
                through = naturalWaterTransport(behind, extinction, ambientIrradiance,
                    mat_.waterScatter.xyz, mat_.waterScatter.w);
            } else {
                // Keep the dielectric interface while disabling its medium.
                through = behind;
            }
        } else {
            vec3 extinction = waterTransmittance(mat_.attenuationColor.xyz, mat_.transmissionVolume.z, travel);
            appliedExtinction = extinction;
            through = behind * extinction;
        }
        vec3 envRadSample = waterEnvironmentRadiance(reflect(-V, s.N), s.roughness);
        vec3 reflected = planarReflectionRadiance(max(envRadSample, vec3(0.0)) * (1.0 - 0.55 * s.roughness), s.N, s.roughness);
        vec3 waterColor = mix(through, reflected, fresnel);
        // The foam-adjusted surface shading is the non-transmitted fraction.
        // Native observed foam must not be overwritten by a fully
        // transmissive clear-water interface.
        finalColor = mix(finalColor, waterColor, transmission * (1.0 - waterDetail.observedFoam));
        baseAlpha = 1.0;
        int opticalDebug = int(mat_.waterOptics.z + 0.5);
        if (opticalDebug >= 1 && opticalDebug <= 6)
            finalColor = waterOpticalDiagnostic(opticalDebug, receiverPathFound, receiverFound,
                travel, behind, appliedExtinction, fullDepthExtent, fragUV, viewRay, s.N,
                mat_.waterOptics.x <= 0.5 || mat_.waterOptics.y > 0.5, false, 0.0, intervalDepth);
        return;
    }

    if (wantRefr && surfaceIor > 1.001 && transmission > 0.0) {
        vec4 nClip = activeViewProjection() * vec4(s.N, 0.0);
        vec2 dispDir = nClip.xy;
        float dispLen = length(dispDir);
        if (dispLen > 1e-4) dispDir /= dispLen;

        float thicknessTexel = 1.0;
        if (hasMaterialTexture(materialTextureFlags, MAT_TEX_THICKNESS)) {
            thicknessTexel = texture(thicknessSampler, s.uv).g;
        }
        float volumeThickness = max(mat_.transmissionVolume.y * thicknessTexel, 0.0);
        float refractionThickness = max(volumeThickness, 0.05);
        float disp = (surfaceIor - 1.0) * refractionThickness * 0.05;
        bool intervalDepth = opticalDepth.x > 0.5;
        // The opaque color may be half resolution; fragment coordinates are
        // always in the full-resolution scene/depth raster's pixel space.
        ivec2 depthExtent = textureSize(opaqueDepthMap,0);
        vec2 fragUV = all(greaterThan(depthExtent,ivec2(1)))
            ? gl_FragCoord.xy / vec2(depthExtent)
            : clamp((vClipPos.xy / max(abs(vClipPos.w), EPS)) * 0.5 + 0.5,vec2(0.0),vec2(1.0));
        vec2 distortedUV = clamp(fragUV + dispDir * disp, vec2(0.0), vec2(1.0));
        vec3 refracted;
        if (intervalDepth) {
            vec3 receiver; ivec2 colorPixel;
            bool accepted=waterReceiverWithExtent(activeInvViewProjection(),opaqueDepthMap,depthExtent,
                fragUV,vWorldPos,-V,s.N,true,receiver) &&
                waterColorFootprintValid(activeInvViewProjection(),opaqueDepthMap,depthExtent,
                    textureSize(opaqueSceneMap,0),distortedUV,vWorldPos,-V,s.N,true,colorPixel);
            vec4 captured=accepted ? texelFetch(opaqueSceneMap,colorPixel,0) : vec4(0.0);
            accepted=accepted && waterIntervalColorCovered(captured);
            if (!accepted) {
                float coverage=transmission*(1.0-waterDetail.observedFoam);
                float fresnel=waterFresnel(surfaceIor,clamp(dot(s.N,V),0.0,1.0));
                vec3 env=waterEnvironmentRadiance(reflect(-V,s.N),s.roughness);
                vec3 reflected=planarReflectionRadiance(max(env,vec3(0.0))*(1.0-0.55*s.roughness),s.N,s.roughness);
                vec4 fallback=waterIntervalInterfaceFallback(finalColor,reflected,vec3(0.0),coverage,fresnel);
                finalColor=fallback.rgb; baseAlpha=fallback.a;
                return;
            }
            refracted=captured.rgb;
        } else {
            refracted=texture(opaqueSceneMap, distortedUV).rgb;
        }

        float attenuationDistance = mat_.transmissionVolume.z;
        if (volumeThickness > 0.0 && attenuationDistance > 1e-5 &&
            attenuationDistance < 1e19) {
            vec3 attenuationColor = clamp(mat_.attenuationColor.xyz, vec3(1e-4), vec3(1.0));
            float cosView = max(abs(dot(s.N, V)), 0.2);
            float pathLength = volumeThickness / cosView;
            vec3 attenuationCoefficient = -log(attenuationColor) / attenuationDistance;
            refracted *= exp(-attenuationCoefficient * pathLength);
        }

        finalColor = mix(finalColor, refracted,
            intervalDepth ? transmission*(1.0-waterDetail.observedFoam) : transmission);
        baseAlpha = 1.0;
    }
}
#endif
