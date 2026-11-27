// shaders/lib/mesh_stage3_clustered.glsl — Shadows, Split-Sum Multi-Scatter IBL & 16x9x24 Clustered Direct Lights
//
// Owns:
//   - Vogel-disc PCF & two-pass PCSS cascade/atlas shadow filtering
//   - Stage 2/3 prefiltered cubemap IBL (Karis split-sum + Fdez-Aguera 2019 multi-scatter)
//   - Stage 3 16x9x24 clustered punctual/area direct lighting ([GFX-FIX 1] reconstructs
//     clip-space coordinates from vWorldPos when MGFX_MESH_STABLE_BASE=1 strips vClipPos,
//     restoring full local light clustering and multi-cascade PSSM shadows at zero varying cost).

#include "cluster_light_contract.glsl"
#include "cluster_depth.glsl"

vec2 vogelDisk(int i, int N, float r) {
    const float GOLDEN = 2.39996323;     // 2*pi * (3 - sqrt(5)) / 2
    float radius = sqrt((float(i) + 0.5) / float(N));
    float angle  = float(i) * GOLDEN + r;
    return vec2(radius * cos(angle), radius * sin(angle));
}

float pcfRotation() {
    return 0.0;
}

struct PCFConfig { int taps; float texelRadius; };
PCFConfig pcfConfig(int filterMode) {
    if (filterMode <= 0) return PCFConfig(1, 0.0);
#if MGFX_MESH_LIGHTING_STAGE == 1
    return PCFConfig(4, 1.15);
#else
    if (filterMode == 1) return PCFConfig(9,  1.5);    // PCF9
    if (filterMode == 2) return PCFConfig(13, 2.5);    // PCF13
    return PCFConfig(21, 3.5);                          // PCF21
#endif
}

const int   kPCSSBlockerTaps = 16;
const int   kPCSSFilterTaps  = 21;
const float kPCSSLightWidth  = 32.0;
const float kPCSSMaxRadius   = 28.0;
const float kPointLightDefaultRadius = 0.04;

float pcssBlockerSearch(sampler2DShadow sm, vec2 uv, float receiver, float searchTx,
                        vec2 txSz, float rot) {
    float sum  = 0.0;
    float wSum = 0.0;
    vec2  stepScale  = searchTx * txSz;
    float searchSpan = clamp(receiver, 0.02, 0.35);
    for (int i = 0; i < kPCSSBlockerTaps; ++i) {
        vec2  s = clamp(uv + vogelDisk(i, kPCSSBlockerTaps, rot) * stepScale,
                        vec2(0.0), vec2(1.0));
        float stratum = float(i & 3) * 0.25;
        float probeZ  = max(receiver - stratum * searchSpan, 0.0);
        float occ     = 1.0 - texture(sm, vec3(s, probeZ));
        if (occ > 0.0) {
            float blockerDepth = receiver - (stratum + 0.125 * occ) * searchSpan;
            sum  += max(blockerDepth, 0.0) * occ;
            wSum += occ;
        }
    }
    return wSum > 0.0 ? sum / wSum : -1.0;
}

float pcssBlockerSearchAtlas(vec2 atlasUV, float receiver, float searchTx,
                              vec2 lo, vec2 hi, vec2 txSz, float rot) {
    float sum  = 0.0;
    float wSum = 0.0;
    vec2  stepScale  = searchTx * txSz;
    float searchSpan = clamp(receiver, 0.02, 0.35);
    for (int i = 0; i < kPCSSBlockerTaps; ++i) {
        vec2  s = clamp(atlasUV + vogelDisk(i, kPCSSBlockerTaps, rot) * stepScale,
                        lo, hi);
        float stratum = float(i & 3) * 0.25;
        float probeZ  = max(receiver - stratum * searchSpan, 0.0);
        float occ     = 1.0 - texture(shadowAtlas, vec3(s, probeZ));
        if (occ > 0.0) {
            float blockerDepth = receiver - (stratum + 0.125 * occ) * searchSpan;
            sum  += max(blockerDepth, 0.0) * occ;
            wSum += occ;
        }
    }
    return wSum > 0.0 ? sum / wSum : -1.0;
}

int currentShadowFilterMode() {
    return clamp(int(view.shadowAtlasParams.y + 0.5), 0, 4);
}

float sampleShadowCascade(vec3 worldPos, int cascade, float nDotL) {
    vec4 lightSpacePos = view.lightSpaceMatrices[cascade] * vec4(worldPos, 1.0);
    vec3 ndc = lightSpacePos.xyz / max(lightSpacePos.w, EPS);
    vec2 uv  = ndc.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 ||
        uv.y < 0.0 || uv.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0) {
        return 1.0;
    }
    const float biasBase = 0.0035;
    float slope = clamp(1.0 - nDotL, 0.0, 1.0);
    float bias  = biasBase * (1.0 + 1.5 * float(cascade)) * (1.0 + 2.0 * slope);
    float currentDepth = ndc.z - bias;
    int   filterMode   = currentShadowFilterMode();

#if MGFX_MESH_LIGHTING_STAGE == 1
    if (filterMode <= 0) {
        return texture(shadowMaps[cascade], vec3(uv, currentDepth));
    }
    // Precomputed 4-tap Vogel disk (N=4, rot=0.0) eliminates per-pixel sqrt/sin/cos:
    const vec2 kStage1Vogel4[4] = vec2[4](
        vec2( 0.35355339,  0.00000000),
        vec2(-0.45154438,  0.41365164),
        vec2( 0.06911610, -0.78754236),
        vec2( 0.56914244,  0.74234553)
    );
    vec2 stepScale = 1.15 / vec2(textureSize(shadowMaps[cascade], 0));
    float sum =
        texture(shadowMaps[cascade], vec3(clamp(uv + kStage1Vogel4[0] * stepScale, vec2(0.0), vec2(1.0)), currentDepth)) +
        texture(shadowMaps[cascade], vec3(clamp(uv + kStage1Vogel4[1] * stepScale, vec2(0.0), vec2(1.0)), currentDepth)) +
        texture(shadowMaps[cascade], vec3(clamp(uv + kStage1Vogel4[2] * stepScale, vec2(0.0), vec2(1.0)), currentDepth)) +
        texture(shadowMaps[cascade], vec3(clamp(uv + kStage1Vogel4[3] * stepScale, vec2(0.0), vec2(1.0)), currentDepth));
    return sum * 0.25;
#else
    if (filterMode == 4) {
        vec2  txSz = 1.0 / vec2(textureSize(shadowMaps[cascade], 0));
        float rot  = pcfRotation();
        float avgBlocker = pcssBlockerSearch(shadowMaps[cascade], uv, currentDepth,
                                             kPCSSLightWidth, txSz, rot);
        if (avgBlocker < 0.0) return 1.0;
        float penumbraTx = clamp((currentDepth - avgBlocker) * kPCSSLightWidth,
                                  1.0, kPCSSMaxRadius);
        vec2  stepScale  = penumbraTx * txSz;
        float sum  = 0.0;
        for (int i = 0; i < kPCSSFilterTaps; ++i) {
            vec2 off = vogelDisk(i, kPCSSFilterTaps, rot) * stepScale;
            vec2 s   = clamp(uv + off, vec2(0.0), vec2(1.0));
            sum += texture(shadowMaps[cascade], vec3(s, currentDepth));
        }
        return sum / float(kPCSSFilterTaps);
    }

    PCFConfig cfg = pcfConfig(filterMode);
    if (cfg.taps == 1) {
        return texture(shadowMaps[cascade], vec3(uv, currentDepth));
    }

    vec2 texelSize = 1.0 / vec2(textureSize(shadowMaps[cascade], 0));
    vec2 stepScale = cfg.texelRadius * texelSize;
    float rot = pcfRotation();
    float sum = 0.0;
    for (int i = 0; i < cfg.taps; ++i) {
        vec2 off = vogelDisk(i, cfg.taps, rot) * stepScale;
        vec2 s   = clamp(uv + off, vec2(0.0), vec2(1.0));
        sum += texture(shadowMaps[cascade], vec3(s, currentDepth));
    }
    return sum / float(cfg.taps);
#endif
}

int pickCascade(float viewDist) {
    if (viewDist < view.cascadeSplits.x || view.cascadeSplits.y <= view.cascadeSplits.x) return 0;
    if (viewDist < view.cascadeSplits.y || view.cascadeSplits.z <= view.cascadeSplits.y) return 1;
    return 2;
}

#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT && (MGFX_MESH_LIGHTING_STAGE == 1)
float sampleDirectStage1Cascade0(vec3 worldPos, float nDotL) {
    vec4 lightSpacePos = view.lightSpaceMatrices[0] * vec4(worldPos, 1.0);
    vec3 ndc = lightSpacePos.xyz / max(lightSpacePos.w, EPS);
    vec2 uv  = ndc.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 ||
        uv.y < 0.0 || uv.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0) {
        return 1.0;
    }
    const mediump float biasBase = 0.0035;
    mediump float slope = clamp(1.0 - nDotL, 0.0, 1.0);
    mediump float bias  = biasBase * (1.0 + 2.0 * slope);
    float currentDepth = ndc.z - bias;
    int   filterMode   = currentShadowFilterMode();
    if (filterMode <= 0) {
        return texture(shadowMaps[0], vec3(uv, currentDepth));
    }
    vec2 stepScale = 0.95 / vec2(textureSize(shadowMaps[0], 0));
    vec2 s0 = clamp(uv + vec2(-0.42, -0.18) * stepScale, vec2(0.0), vec2(1.0));
    vec2 s1 = clamp(uv + vec2( 0.42,  0.18) * stepScale, vec2(0.0), vec2(1.0));
    return 0.5 * (texture(shadowMaps[0], vec3(s0, currentDepth)) +
                  texture(shadowMaps[0], vec3(s1, currentDepth)));
}
#endif

float sampleShadow(vec3 worldPos, float viewDist, float nDotL) {
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT && (MGFX_MESH_LIGHTING_STAGE == 1)
    // Specialization-constant bypass: eliminates shadowMaps[1..2] and
    // lightSpaceMatrices[1..2] when DirectForward runs 1 shadow cascade.
    if (kDirectSingleShadowCascade) {
        return sampleDirectStage1Cascade0(worldPos, nDotL);
    }
    // Quest DirectForward fast path: strictly constant-indexed `shadowMaps[0..2]`
    // eliminates dynamic sampler array indexing from Stage-1 DirectOutput SPIR-V
    // (shrinking Adreno 740 GPR pressure), while 2-tap rotated hardware-bilinear PCF
    // samples 8 depth texels via `VK_FILTER_LINEAR` compare at 50% of 4-tap TEX cost.
    int c = pickCascade(viewDist);
    if (c == 0) {
        return sampleDirectStage1Cascade0(worldPos, nDotL);
    }
    mat4 lightMat = (c == 1) ? view.lightSpaceMatrices[1] : view.lightSpaceMatrices[2];
    vec4 lightSpacePos = lightMat * vec4(worldPos, 1.0);
    vec3 ndc = lightSpacePos.xyz / max(lightSpacePos.w, EPS);
    vec2 uv  = ndc.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 ||
        uv.y < 0.0 || uv.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0) {
        return 1.0;
    }
    const mediump float biasBase = 0.0035;
    mediump float slope = clamp(1.0 - nDotL, 0.0, 1.0);
    mediump float bias  = biasBase * (1.0 + 2.0 * slope);
    float currentDepth = ndc.z - bias;
    if (c == 1) {
        return texture(shadowMaps[1], vec3(uv, currentDepth));
    }
    return texture(shadowMaps[2], vec3(uv, currentDepth));
#else
    int c = pickCascade(viewDist);
    return sampleShadowCascade(worldPos, c, nDotL);
#endif
}

// The primary family's cascades are world-space observations. Reflected eye
// distance cannot select them: use the first admitted map covering this point.
// Outside their fitted coverage the optional reflection remains unshadowed.
float sampleReflectedCascade(vec3 worldPos, float nDotL) {
    uint mask = uint(planar.z + 0.5);
    for (int c = 0; c < 3; ++c) {
        if ((mask & (1u << uint(c))) == 0u) continue;
        vec4 lightPos = view.lightSpaceMatrices[c] * vec4(worldPos, 1.0);
        if (lightPos.w <= EPS) continue;
        vec3 ndc = lightPos.xyz / lightPos.w;
        if (all(lessThanEqual(abs(ndc.xy), vec2(1.0))) && ndc.z >= 0.0 && ndc.z <= 1.0)
            return sampleShadowCascade(worldPos, c, nDotL);
    }
    return 1.0;
}

float sampleShadowAtlasTile(vec3 worldPos, int tile, float physLightRadius, float nDotL) {
    if (tile < 0 || tile > 3) return 1.0;
    vec4 lightSpacePos = view.shadowLightMatrices[tile] * vec4(worldPos, 1.0);
    vec3 ndc = lightSpacePos.xyz / max(lightSpacePos.w, EPS);
    vec2 tileUV = ndc.xy * 0.5 + 0.5;
    if (tileUV.x < 0.0 || tileUV.x > 1.0 ||
        tileUV.y < 0.0 || tileUV.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0) {
        return 1.0;
    }
    float tx = float(tile & 1);
    float ty = float((tile >> 1) & 1);
    vec2  tileSize    = vec2(view.shadowAtlasParams.x);
    vec2  atlasOrigin = vec2(tx, ty) * tileSize;
    vec2  atlasUV     = atlasOrigin + tileUV * tileSize;

    const float biasBase = 0.0020;
    float slope          = clamp(1.0 - nDotL, 0.0, 1.0);
    float bias           = biasBase * (1.0 + 2.0 * slope);
    float currentDepth   = ndc.z - bias;

    vec2 atlasMin  = atlasOrigin;
    vec2 atlasMax  = atlasOrigin + tileSize;
    int  filterMode = currentShadowFilterMode();

    if (filterMode == 4) {
        vec2  atlasDims = vec2(textureSize(shadowAtlas, 0));
        vec2  texelSize = 1.0 / atlasDims;
        float rot       = pcfRotation();
        float atlasHalfTexels = atlasDims.x * 0.25;
        float lightWidthTx    = clamp(physLightRadius * atlasHalfTexels, 1.0, kPCSSMaxRadius);
        float avgBlocker = pcssBlockerSearchAtlas(atlasUV, currentDepth,
                                                   lightWidthTx, atlasMin, atlasMax,
                                                   texelSize, rot);
        if (avgBlocker < 0.0) return 1.0;
        float penumbraTx = clamp((currentDepth - avgBlocker) * lightWidthTx,
                                  1.0, kPCSSMaxRadius);
        vec2  stepScale  = penumbraTx * texelSize;
        float sum = 0.0;
        for (int i = 0; i < kPCSSFilterTaps; ++i) {
            vec2 off = vogelDisk(i, kPCSSFilterTaps, rot) * stepScale;
            vec2 uv_ = clamp(atlasUV + off, atlasMin, atlasMax);
            sum += texture(shadowAtlas, vec3(uv_, currentDepth));
        }
        return sum / float(kPCSSFilterTaps);
    }

    PCFConfig cfg = pcfConfig(filterMode);
    if (cfg.taps == 1) {
        return texture(shadowAtlas, vec3(atlasUV, currentDepth));
    }
    vec2  texelSize = 1.0 / vec2(textureSize(shadowAtlas, 0));
    float rot = pcfRotation();
    float sum = 0.0;
    for (int i = 0; i < cfg.taps; ++i) {
        vec2 off = vogelDisk(i, cfg.taps, rot) * cfg.texelRadius * texelSize;
        vec2 uv  = clamp(atlasUV + off, atlasMin, atlasMax);
        sum += texture(shadowAtlas, vec3(uv, currentDepth));
    }
    return sum / float(cfg.taps);
}

vec3 evaluateCoreLight(GPULight light, vec3 N, vec3 V, vec3 worldPos,
                       vec3 albedo, vec3 F0, float metallic,
                       float rawNoV, float NoV,
                       float alpha, float a2, float ggxV_term, vec3 msEnergyScale) {
    int kind = int(light.positionKind.w);
    if (kind < 0 || rawNoV <= EPS) return vec3(0.0);

    vec3  L;
    float attenuation = 1.0;

    if (kind == 0) {
        L = normalize(light.positionKind.xyz);
        if (dot(N, L) <= EPS) return vec3(0.0);
    } else {
        vec3  toLight = light.positionKind.xyz - worldPos;
        float distSq  = dot(toLight, toLight);
        float r       = light.auxiliary.y;
        if (r > 0.0 && distSq >= r * r) return vec3(0.0);

        float dist = sqrt(distSq);
        L = toLight / max(dist, EPS);
        if (dot(N, L) <= EPS) return vec3(0.0);

        if (kind == 2) {
            float cosAngle = dot(-L, normalize(light.spotParams.xyz));
            float cosOuter = light.auxiliary.x;
            if (cosAngle <= cosOuter) return vec3(0.0);
            float cosInner = light.spotParams.w;
            attenuation   *= smoothstep(cosOuter, cosInner, cosAngle);
        }
        if (r > 0.0) {
            attenuation *= 1.0 - smoothstep(r * 0.8, r, dist);
        }
        float falloff = pow(max(dist, EPS), max(light.auxiliary.z, EPS));
        attenuation /= (1.0 + falloff);
    }

    if (attenuation <= 0.0) return vec3(0.0);
    vec3 radiance = light.colorRadiance.rgb * attenuation;
    return evaluateIsotropicCoreBRDFWithViewTerms(
               N, V, L, albedo, F0, metallic,
               rawNoV, NoV, alpha, a2, ggxV_term, msEnergyScale)
           * radiance;
}

vec3 evaluateLight(GPULight light, vec3 N, vec3 Ncc, vec3 V, vec3 worldPos,
                    vec3 albedo, vec3 F0,
                    float metallic, float roughness,
                    float ccFactor, float ccRoughness,
                    vec3 sheenColor, float sheenRoughness,
                    float iridFactor, float iridIor, float iridThickness,
                    vec3 T, vec3 B, float anisoStr, float anisoRot) {
    int kind = int(light.positionKind.w);
    if (kind < 0) return vec3(0.0);
    if (dot(N, V) <= EPS) return vec3(0.0);

    vec3  L;
    float attenuation = 1.0;

    if (kind == 0) {
        L = normalize(light.positionKind.xyz);
        if (dot(N, L) <= EPS) return vec3(0.0);
    } else {
        vec3  toLight = light.positionKind.xyz - worldPos;
        float distSq  = dot(toLight, toLight);
        float r       = light.auxiliary.y;
        if (r > 0.0 && distSq >= r * r) return vec3(0.0);

        float dist = sqrt(distSq);
        L = toLight / max(dist, EPS);
        if (dot(N, L) <= EPS) return vec3(0.0);

        if (kind == 2) {
            float cosAngle = dot(-L, normalize(light.spotParams.xyz));
            float cosOuter = light.auxiliary.x;
            if (cosAngle <= cosOuter) return vec3(0.0);
            float cosInner = light.spotParams.w;
            attenuation   *= smoothstep(cosOuter, cosInner, cosAngle);
        }
        if (r > 0.0) {
            attenuation *= 1.0 - smoothstep(r * 0.8, r, dist);
        }
        float falloff = pow(max(dist, EPS), max(light.auxiliary.z, EPS));
        attenuation /= (1.0 + falloff);
    }

    if (attenuation <= 0.0) return vec3(0.0);
    // RGB is already color * radiance; alpha is the falloff exponent.
    vec3 radiance = light.colorRadiance.rgb * attenuation;
    return evaluateBRDF(N, Ncc, V, L, albedo, F0, metallic, roughness,
                         ccFactor, ccRoughness, sheenColor, sheenRoughness,
                         iridFactor, iridIor, iridThickness,
                         T, B, anisoStr, anisoRot)
            * radiance;
}

vec3 evaluateStage2And3Ambient(const MeshSurfaceState s, vec3 V, vec3 F0,
                               out vec3 irradiance) {
    float envIBLActive = atmos.atmosControl.z;
    float envMaxLod    = atmos.atmosControl.w;
    vec3  envIrr = vec3(0.0);
    vec3  envRad;
    vec3  ambSpecular;
    vec3  ambDiffuse;
#if MGFX_MESH_AMBIENT_PROBE == 3
    ambSpecular = vec3(0.0);
    ambDiffuse  = vec3(0.0);
#else
    if (MGFX_MESH_AMBIENT_PROBE == 2 ||
        (MGFX_MESH_AMBIENT_PROBE != 1 && envIBLActive > 0.5)) {
        envIrr = texture(envIrradianceMap, s.N).rgb;
#if MGFX_MESH_AMBIENT_STAGE == 1
        ambSpecular = vec3(0.0);
        ambDiffuse  = envIrr * s.baseAlbedo * (1.0 - s.metallic) * s.occlusion;
#else
        envRad = textureLod(envRadianceMap, reflect(-V, s.N),
                             s.roughness * envMaxLod).rgb;
        float NoV_amb = max(dot(s.N, V), EPS);
        vec2  AB      = envBRDFTerms_LutFree(NoV_amb, s.roughness);
        vec3  FssEss  = envBRDF_LutFree(NoV_amb, s.roughness, F0);

        float Ess   = AB.x + AB.y;
        float Ems   = 1.0 - Ess;
        vec3  Favg  = F0 + (1.0 - F0) * (1.0 / 21.0);
        vec3  Fms   = FssEss * Favg / max(1.0 - Ems * Favg, vec3(EPS));
        vec3  kD    = s.baseAlbedo * (1.0 - FssEss - Fms * Ems)
                                   * (1.0 - s.metallic);

        ambSpecular = envRad * FssEss;
        ambDiffuse  = (kD + Fms * Ems) * envIrr * s.occlusion;
#endif
    } else {
        envIrr = sampleAnalyticalSky(s.N);
#if MGFX_MESH_AMBIENT_STAGE == 1
        ambSpecular = vec3(0.0);
        ambDiffuse  = envIrr * s.baseAlbedo * (1.0 - s.metallic) * s.occlusion;
#else
        envRad = sampleAnalyticalSky(reflect(-V, s.N));
        ambSpecular = envRad * F0 * (1.0 - s.roughness);
        ambDiffuse  = envIrr * s.baseAlbedo * (1.0 - s.metallic) * s.occlusion;
#endif
    }
#endif

#if MGFX_MESH_AMBIENT_STAGE != 1
    {
        float NoV_occ = max(dot(s.N, V), EPS);
        float specOcc = specularOcclusion(NoV_occ, s.occlusion, s.roughness);
        ambSpecular *= specOcc;
        vec3  Rspec   = reflect(-V, s.N);
        float horizon = clamp(1.0 + dot(Rspec, normalize(vWorldNormal)), 0.0, 1.0);
        ambSpecular  *= horizon * horizon;
        float fresnelRim = pow(1.0 - NoV_occ, 4.0) * (1.0 - s.roughness * 0.75) * specOcc;
        ambSpecular  += mix(F0, vec3(0.35, 0.48, 0.72), 0.35) * (fresnelRim * 0.16);
    }
#endif
    irradiance = envIrr;
    return ambDiffuse + ambSpecular;
}

#if MGFX_MESH_LIGHTING_STAGE >= 3 || MGFX_MESH_LIGHTING_STAGE == 0
vec3 evaluateStage3ClusteredDirect(const MeshSurfaceState s, vec3 V, vec3 F0) {
    bool noShadows = (pc.featureFlags & 1u) != 0u;
    // [GFX-FIX 1] Under MGFX_MESH_STABLE_BASE=1, vClipPos and vViewSpaceDist are
    // stripped varyings (literal zero constants). Reconstruct clip-space position
    // directly from interpolated vWorldPos so 16x9x24 cluster froxel lookup and
    // multi-cascade PSSM shadow selection work accurately on Desktop High/Ultra
    // without adding a single vertex-to-fragment varying byte on Mobile Stage 1!
    vec4 stage3Clip = (MGFX_MESH_STABLE_BASE != 0)
        ? (activeViewProjection() * vec4(vWorldPos, 1.0))
        : vClipPos;
    float viewDist = (vViewSpaceDist > 0.0) ? vViewSpaceDist : stage3Clip.w;
    float directRoughness = max(s.roughness, 0.24);
#if MGFX_MESH_CORE_MATERIAL
    float coreRawNoV = dot(s.N, V);
    float coreNoV    = brdfClampDot(coreRawNoV);
    float coreAlpha  = directRoughness * directRoughness;
    float coreA2     = coreAlpha * coreAlpha;
    float coreGgxV   = sqrt(coreNoV * coreNoV * (1.0 - coreA2) + coreA2);
    vec2  coreSsAb   = envBRDFTerms_LutFree(coreNoV, directRoughness);
    float coreEss    = clamp(coreSsAb.x + coreSsAb.y, EPS, 1.0);
    vec3  coreMsScale = vec3(1.0) + F0 * (1.0 / coreEss - 1.0);
#else
    float directCcRoughness = max(s.ccRoughness, 0.24);
#endif
    vec3 direct = vec3(0.0);

    if (lightsData.activeCount > 0u) {
        vec2 ndc = stage3Clip.xy / max(stage3Clip.w, EPS);
        vec2 uv = ndc * 0.5 + 0.5;
        uint gx = clamp(uint(uv.x * 16.0), 0u, 15u);
        uint gy = clamp(uint(uv.y * 9.0), 0u, 8u);
        uint lightSpan = min(lightsData.activeCount, min(uint(lightsData.lights.length()), 4096u));
        uint offset = 0u;
        uint count = 0u;
        bool reflectedView = planar.y > 0.5;
        vec2 depthMapping = vec2(0.0);
        // These lists belong to the primary eye and may not even have been
        // produced yet. Do not read their metadata on the reflected route.
        if (!reflectedView)
            depthMapping = vec2(clusterIndices.depthScale, clusterIndices.depthBias);
        bool directLightLoop = reflectedView || !clusterDepthMappingValid(depthMapping) ||
            isnan(viewDist) || isinf(viewDist) || viewDist <= 0.0;
        uint clusterIdx = 0u;
        if (!directLightLoop) {
            uint gz = clusterDepthSlice(viewDist, depthMapping);
            clusterIdx = gx + gy * 16u + gz * 16u * 9u;
            directLightLoop = clusterIdx >= uint(clusterGrid.clusters.length());
        }
        if (!directLightLoop) {
            offset = clusterGrid.clusters[clusterIdx].offset;
            count = clusterGrid.clusters[clusterIdx].count;
            uint indexLength = uint(clusterIndices.indices.length());
            // Check subtraction only after validating offset to avoid uint wrap.
            directLightLoop = clusterRequiresDirectLightSpan(count) ||
                offset > indexLength || count > indexLength - offset;
        }
        if (directLightLoop) count = lightSpan;

        for (uint k = 0u; k < count; ++k) {
            uint i = directLightLoop ? k : clusterIndices.indices[offset + k];
            // The direct walk includes None holes; preserve stable registry
            // slot indices for shadows and water-receiver lighting.
            if (i >= lightSpan || lightsData.lights[i].positionKind.w < 0.0) continue;
#if MGFX_MESH_CORE_MATERIAL
            vec3 lobe = evaluateCoreLight(
                lightsData.lights[i], s.N, V, vWorldPos,
                s.baseAlbedo, F0, s.metallic,
                coreRawNoV, coreNoV, coreAlpha, coreA2, coreGgxV, coreMsScale);
#else
            vec3 lobe = evaluateLight(lightsData.lights[i], s.N, s.Ncc, V, vWorldPos,
                                       s.baseAlbedo, F0, s.metallic, directRoughness,
                                       s.ccFactor, directCcRoughness,
                                       s.sheenColor, s.sheenRough,
                                       s.iridFactor, s.iridIor, s.iridThickness,
                                       s.T, s.B, s.anisoStr, s.anisoRot);
#endif
            if (!any(greaterThan(lobe, vec3(0.0)))) continue;
            if (!noShadows) {
                if (i == 0u && int(lightsData.lights[0].positionKind.w) == 0) {
                    float shadowNoL = max(dot(s.N, normalize(lightsData.lights[0].positionKind.xyz)), 0.0);
                    lobe *= reflectedView ? sampleReflectedCascade(vWorldPos, shadowNoL)
                                          : sampleShadow(vWorldPos, viewDist, shadowNoL);
                }
                float atlasIdxF = lightsData.lights[i].areaUp.w;
                if (atlasIdxF >= 0.0 && any(greaterThan(lobe, vec3(0.0))) &&
                    (!reflectedView || planar.w > 0.5)) {
                    float physR = max(lightsData.lights[i].auxiliary.w, kPointLightDefaultRadius);
                    vec4 pk = lightsData.lights[i].positionKind;
                    vec3 Latlas = (int(pk.w) == 0)
                        ? normalize(pk.xyz)
                        : normalize(pk.xyz - vWorldPos);
                    float atlasNoL = max(dot(s.N, Latlas), 0.0);
                    lobe *= sampleShadowAtlasTile(vWorldPos, int(atlasIdxF), physR, atlasNoL);
                }
            }
            // Only the selected directional sun's direct lobe traverses the
            // admitted water body. Ambient, emission, other lights and the
            // view/refraction path keep their separate optical meanings.
            if (!kTranslucentSurface && i == 0u && int(lightsData.lights[i].positionKind.w) == 0 &&
                mat_.transmissionVolume.x <= 0.0 &&
                any(lessThan(vReceiverSunTransmittance, vec3(0.999999))) &&
                receiverSurfaceCovered(vWorldPos)) {
                lobe *= clamp(vReceiverSunTransmittance, vec3(0.0), vec3(1.0));
            }
            direct += lobe;
        }
    } else {
        GPULight key  = GPULight(vec4(normalize(vec3( 0.4,  0.9,  0.5)), 0.0),
                                 vec4(vec3(1.0, 0.96, 0.88) * 2.5, 2.0),
                                 vec4(0,0,0,1), vec4(0,0,0,0),
                                 vec4(0,0,0,0), vec4(0,0,0,0));
        GPULight fill = GPULight(vec4(normalize(vec3(-0.4,  0.3, -0.6)), 0.0),
                                 vec4(vec3(0.55, 0.62, 0.85) * 0.6, 2.0),
                                 vec4(0,0,0,1), vec4(0,0,0,0),
                                 vec4(0,0,0,0), vec4(0,0,0,0));
        GPULight top  = GPULight(vec4(vec3( 0.0,  1.0,  0.0), 0.0),
                                 vec4(vec3(1.0) * 0.4, 2.0),
                                 vec4(0,0,0,1), vec4(0,0,0,0),
                                 vec4(0,0,0,0), vec4(0,0,0,0));
#if MGFX_MESH_CORE_MATERIAL
        direct += evaluateCoreLight(key,  s.N, V, vWorldPos, s.baseAlbedo, F0, s.metallic, coreRawNoV, coreNoV, coreAlpha, coreA2, coreGgxV, coreMsScale);
        direct += evaluateCoreLight(fill, s.N, V, vWorldPos, s.baseAlbedo, F0, s.metallic, coreRawNoV, coreNoV, coreAlpha, coreA2, coreGgxV, coreMsScale);
        direct += evaluateCoreLight(top,  s.N, V, vWorldPos, s.baseAlbedo, F0, s.metallic, coreRawNoV, coreNoV, coreAlpha, coreA2, coreGgxV, coreMsScale);
#else
        direct += evaluateLight(key,  s.N, s.Ncc, V, vWorldPos, s.baseAlbedo, F0, s.metallic, directRoughness, s.ccFactor, directCcRoughness, s.sheenColor, s.sheenRough, s.iridFactor, s.iridIor, s.iridThickness, s.T, s.B, s.anisoStr, s.anisoRot);
        direct += evaluateLight(fill, s.N, s.Ncc, V, vWorldPos, s.baseAlbedo, F0, s.metallic, directRoughness, s.ccFactor, directCcRoughness, s.sheenColor, s.sheenRough, s.iridFactor, s.iridIor, s.iridThickness, s.T, s.B, s.anisoStr, s.anisoRot);
        direct += evaluateLight(top,  s.N, s.Ncc, V, vWorldPos, s.baseAlbedo, F0, s.metallic, directRoughness, s.ccFactor, directCcRoughness, s.sheenColor, s.sheenRough, s.iridFactor, s.iridIor, s.iridThickness, s.T, s.B, s.anisoStr, s.anisoRot);
#endif
    }
    return direct;
}
#endif
