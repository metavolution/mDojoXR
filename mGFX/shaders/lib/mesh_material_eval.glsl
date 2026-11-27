// shaders/lib/mesh_material_eval.glsl — Modular PBR + KHR material & surface evaluation
//
// Extracted from mesh.frag to keep surface decoding, Parallax Occlusion Mapping,
// TBN construction, weather perturbation, and KHR extension evaluation clean,
// readable, and reusable across mesh fragment stages.

#include "normal_mean_filter.glsl"

struct MeshSurfaceState {
    vec2  uv;
    vec3  baseAlbedo;
    float baseAlpha;
    vec3  Ng;
    vec3  N;
    float normalTextureVariance;
#if !MGFX_MESH_CORE_MATERIAL
    vec3  Ncc;
    float clearcoatTextureVariance;
    vec3  T;
    vec3  B;
    bool  hasClearcoatLobe;
#endif
    bool  hasActiveWeather;
    vec4  mrSample;
#if !MGFX_MESH_CORE_MATERIAL
    vec4  terrainWeights;
    vec2  terrainVariation;
#endif
    float occlusionTex;
    float reliefCurvature;
    float metallic;
    float roughness;
    float occlusion;
    vec3  emissiveColor;
    float emissiveStr;
    float ior;
    float specWeight;
    vec3  specColor;
#if !MGFX_MESH_CORE_MATERIAL
    float ccFactor;
    float ccRoughness;
    vec3  sheenColor;
    float sheenRough;
    float iridFactor;
    float iridIor;
    float iridThickness;
    float anisoStr;
    float anisoRot;
#endif
};

// Evaluates optional per-pixel traveling Gaussian soliton pulse along normalized
// arc-length `uv.y` when `kFeatureFlagArcLengthPulse` (4096u) is active.
// Bit-identical 1.0 bypass when flag is unset.
float evaluateArcLengthSolitonMultiplier(vec2 uv, bool colorObservation) {
    if ((pc.featureFlags & 4096u) == 0u || colorObservation) {
        return 1.0;
    }
    float d = fract(uv.y - pc.extraData.x + 0.5) - 0.5;
    float env = exp(-d * d * max(pc.extraData.z, 0.0));
    return max(1.0 + pc.extraData.y * (2.0 * env - 0.35), 0.05);
}

// color.r was passed through vUV.x by mesh.vert. Use the original varying,
// not the parallax-adjusted material UV, for a stable arc coordinate.
float evaluatePathTravelMultiplier(float pathPhase) {
    // Shared bit 13 selects gusts on wind draws; it cannot also select emission.
    if ((pc.featureFlags & 8192u) == 0u || (pc.featureFlags & 256u) != 0u) {
        return 1.0;
    }
    float d = pathPhase - pc.extraData.x;
    if ((pc.featureFlags & 16384u) == 0u) {
        d = fract(d + 0.5) - 0.5;
    }
    d = abs(d);
    float halfWindow = pc.extraData.z;
    if (d >= halfWindow) return 1.0;
    return 1.0 + pc.extraData.y * 0.5 * (1.0 + cos(3.14159265358979323846 * d / halfWindow));
}

// Returns true if the fragment was handled (and outColor/G-buffer written) as unlit.
bool evaluateMeshUnlitFastPath(uint materialTextureFlags, const MeshWaterDetail waterDetail) {
    const bool callerUnlit = pc.renderMode == 2u;
    const bool unlitMaterial = mat_.mraoUnlit.w >= 0.5;
    if (!callerUnlit && !unlitMaterial) {
        return false;
    }

#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    mediump vec4 sampled = vec4(1.0);
#else
    vec4 sampled = vec4(1.0);
#endif
#if !MGFX_MESH_CORE_MATERIAL
    if (meshTerrainEnabled()) {
        vec4 weights = meshTerrainWeights(vPbrOverride);
        sampled = meshTerrainAlbedo(vUV, weights);
        sampled.rgb *= islandTerrainVariation(vWorldPos.xz, weights).x;
    } else
#endif
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_ALBEDO)) {
#if MGFX_MESH_ARRAY_MATERIAL
        sampled = texture(albedoArraySampler, vec3(vUV, mat_.waterScatter.x));
#else
        sampled = texture(albedoSampler, vUV);
#endif
    }
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    mediump vec3 baseAlbedo = sampled.rgb * mat_.baseColorFactor.rgb * waterDetail.vertexTint;
    mediump float baseAlpha = sampled.a * mat_.baseColorFactor.a * vColor.a;
#else
    vec3 baseAlbedo = sampled.rgb * mat_.baseColorFactor.rgb * waterDetail.vertexTint;
    float baseAlpha = sampled.a * mat_.baseColorFactor.a * vColor.a;
#endif
    float alphaCutoff = mat_.normalAlphaIor.y;
#if MGFX_MESH_ALPHA_MASK
    if (alphaCutoff >= 0.0 && baseAlpha < resolveMipCompensatedAlphaCutoff(alphaCutoff, vUV)) {
        discard;
    }
#endif
    baseAlpha = resolveSceneCoverage(baseAlpha, kTranslucentSurface);

    vec3 unlitColor = baseAlbedo;
    if (unlitMaterial && !callerUnlit && !meshTerrainEnabled()) {
        vec3 emissiveTex = vec3(1.0);
#if !MGFX_MESH_ARRAY_MATERIAL
        if (hasMaterialTexture(materialTextureFlags, MAT_TEX_EMISSIVE)) {
            emissiveTex = texture(emissiveSampler, vUV).rgb;
        } else
#endif
        if (!kTranslucentSurface && alphaCutoff < 0.0 &&
                   hasMaterialTexture(materialTextureFlags, MAT_TEX_ALBEDO)) {
            // Linear .a emissive mask for opaque unlit procedural surfaces
            // (1.0 on standard opaque RGBA8 textures = exact identity).
            emissiveTex = vec3(sampled.a);
        }
        const vec3 emissiveColor = mat_.emissive.rgb * emissiveTex;
        float emissiveStr = max(mat_.emissive.w, 0.0);
        if ((pc.featureFlags & 64u) != 0u) {
            emissiveStr *= max(pc.extraData.w, 0.0);
        }
        emissiveStr *= evaluateArcLengthSolitonMultiplier(vUV, waterDetail.colorObservation);
        const float instanceEmission = clamp(waterDetail.surfaceOverride.w, 0.0, 16.0);
        unlitColor += emissiveColor * emissiveStr
                    + waterDetail.vertexTint * instanceEmission;
    }
    outColor = presentOut(sanitizeHdr(unlitColor), baseAlpha);
#if MGFX_MESH_WRITE_NORMAL_GBUFFER || MGFX_MESH_WRITE_VELOCITY
    vec3 unlitNg = safeNormalizeOr(vWorldNormal, vec3(0.0, 1.0, 0.0));
    if (gl_FrontFacing == (planar.y > 0.5)) unlitNg = -unlitNg;
    writeNormalGBuffer(unlitNg, 1.0);
#endif
    return true;
}

// Evaluates POM, early albedo/cutout discard, TBN + base/clearcoat normals, and rain ripples.
void evaluateMeshGeometryAndNormals(uint materialTextureFlags, const MeshWaterDetail waterDetail,
                                    inout MeshSurfaceState s) {
    vec3 localT = vec3(0.0);
    vec3 localB = vec3(0.0);
#if !MGFX_MESH_CORE_MATERIAL
    s.T = vec3(0.0);
    s.B = vec3(0.0);
#endif
    mat3 TBN = mat3(1.0);
    bool tbnBuilt = false;

    s.uv = vUV;
#if !MGFX_MESH_CORE_MATERIAL
    s.terrainWeights = vec4(0.0, 0.0, 0.0, 1.0);
    s.terrainVariation = vec2(1.0, 0.0);
    if (meshTerrainEnabled()) {
        s.terrainWeights = meshTerrainWeights(vPbrOverride);
        s.terrainVariation = islandTerrainVariation(vWorldPos.xz, s.terrainWeights);
    }
#if !MGFX_MESH_DIRECT_OUTPUT
    float parallaxHeightScale = mat_.attenuationColor.w;
    if (!meshTerrainEnabled() && parallaxHeightScale > 0.0 &&
        hasMaterialTexture(materialTextureFlags, MAT_TEX_HEIGHT)) {
        vec3 pomNg = safeNormalizeOr(vWorldNormal, vec3(0.0, 1.0, 0.0));
        if (gl_FrontFacing == (planar.y > 0.5)) pomNg = -pomNg;
        localT = safeNormalizeOrOrthogonal(vTangent.xyz, pomNg);
        localT = localT - pomNg * dot(pomNg, localT);
        localT = safeNormalizeOrOrthogonal(localT, pomNg);
        float pomTangentSign = (abs(vTangent.w) > EPS) ? sign(vTangent.w) : 1.0;
        localB = safeNormalizeOrOrthogonal(cross(pomNg, localT), localT) * pomTangentSign;
        s.T = localT;
        s.B = localB;
        TBN = mat3(localT, localB, pomNg);
        tbnBuilt = true;

        vec3 viewDirWS = safeNormalizeOr(view.eyePosWorld.xyz - vWorldPos, pomNg);
        vec3 viewDirTS = normalize(vec3(dot(viewDirWS, localT), dot(viewDirWS, localB), dot(viewDirWS, pomNg)));

        float minLayers = 8.0;
        float maxLayers = 32.0;
        float numLayers = mix(maxLayers, minLayers, abs(viewDirTS.z));
        float layerDepth = 1.0 / numLayers;
        float currentLayerDepth = 0.0;

        vec2 p = viewDirTS.xy * parallaxHeightScale / max(abs(viewDirTS.z), EPS);
        vec2 deltaUV = p / numLayers;

        vec2 uv = s.uv;
        float currentDepthMapValue = 1.0 - texture(heightSampler, uv).r;

        int stepIdx = 0;
        while (currentLayerDepth < currentDepthMapValue && stepIdx < 64) {
            uv -= deltaUV;
            currentDepthMapValue = 1.0 - texture(heightSampler, uv).r;
            currentLayerDepth += layerDepth;
            stepIdx++;
        }

        vec2 prevTexCoords = uv + deltaUV;
        float afterDepth  = currentDepthMapValue - currentLayerDepth;
        float beforeDepth = (1.0 - texture(heightSampler, prevTexCoords).r) - currentLayerDepth + layerDepth;

        float weight = afterDepth / (afterDepth - beforeDepth);
        s.uv = mix(uv, prevTexCoords, clamp(weight, 0.0, 1.0));
    }
#endif
#endif

    // Early albedo fetch & cutout alpha discard
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    mediump vec4 sampled = vec4(1.0);
#else
    vec4 sampled = vec4(1.0);
#endif
#if !MGFX_MESH_CORE_MATERIAL
    if (meshTerrainEnabled()) {
        sampled = meshTerrainAlbedo(s.uv, s.terrainWeights);
        sampled.rgb *= s.terrainVariation.x;
    } else
#endif
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_ALBEDO)) {
#if MGFX_MESH_ARRAY_MATERIAL
        sampled = texture(albedoArraySampler, vec3(s.uv, mat_.waterScatter.x));
#else
        sampled = texture(albedoSampler, s.uv);
#endif
    }
    s.baseAlbedo = sampled.rgb * mat_.baseColorFactor.rgb * waterDetail.vertexTint;
    s.baseAlpha  = sampled.a   * mat_.baseColorFactor.a   * vColor.a;
    float alphaCutoff = mat_.normalAlphaIor.y;
#if MGFX_MESH_ALPHA_MASK
    if (alphaCutoff >= 0.0 && s.baseAlpha < resolveMipCompensatedAlphaCutoff(alphaCutoff, s.uv)) {
        discard;
    }
#endif
    s.baseAlpha = resolveSceneCoverage(s.baseAlpha, kTranslucentSurface);

#if MGFX_MESH_DIRECT_OUTPUT
    float ngLen2 = dot(vWorldNormal, vWorldNormal);
    s.Ng = (ngLen2 > EPS * EPS) ? (vWorldNormal * inversesqrt(ngLen2)) : vec3(0.0, 1.0, 0.0);
#else
    s.Ng = safeNormalizeOr(vWorldNormal, vec3(0.0, 1.0, 0.0));
#endif
    // Mirroring reverses raster facing without reversing authored world
    // normals. Retain the physical front/back convention for normals and TBN.
    if (gl_FrontFacing == (planar.y > 0.5)) s.Ng = -s.Ng;

#if MGFX_MESH_CORE_MATERIAL
    const bool needsTangentFrame = hasMaterialTexture(materialTextureFlags, MAT_TEX_NORMAL);
#else
    const bool needsTangentFrame =
        meshTerrainEnabled() ||
        hasMaterialTexture(materialTextureFlags, MAT_TEX_NORMAL) ||
        (mat_.ccSheenAniso.y > 0.0) ||
        (((mat_.specularColorClearcoat.w > 0.0) || (mat_.ccSheenAniso.x > 0.0)) &&
         hasMaterialTexture(materialTextureFlags, MAT_TEX_CLEARCOAT_NORMAL));
#endif
    if (!tbnBuilt && needsTangentFrame) {
#if MGFX_MESH_DIRECT_OUTPUT
        // Single-inversesqrt Gram-Schmidt orthonormalization: project vTangent
        // onto the plane orthogonal to unit s.Ng first, normalize once, and
        // form unit bitangent via cross(s.Ng, localT) with zero extra rsqrt.
        vec3 tProj = vTangent.xyz - s.Ng * dot(s.Ng, vTangent.xyz);
        float tLen2 = dot(tProj, tProj);
        localT = (tLen2 > EPS * EPS) ? (tProj * inversesqrt(tLen2)) : orthogonalTangent(s.Ng);
        float tangentSign = (vTangent.w < 0.0) ? -1.0 : 1.0;
        localB = cross(s.Ng, localT) * tangentSign;
#else
        localT = safeNormalizeOrOrthogonal(vTangent.xyz, s.Ng);
        localT = localT - s.Ng * dot(s.Ng, localT);
        localT = safeNormalizeOrOrthogonal(localT, s.Ng);
        float tangentSign = (abs(vTangent.w) > EPS) ? sign(vTangent.w) : 1.0;
        localB = safeNormalizeOrOrthogonal(cross(s.Ng, localT), localT) * tangentSign;
#endif
#if !MGFX_MESH_CORE_MATERIAL
        s.T = localT;
        s.B = localB;
#endif
        TBN = mat3(localT, localB, s.Ng);
    }

    s.normalTextureVariance = 0.0;
#if !MGFX_MESH_CORE_MATERIAL
    s.clearcoatTextureVariance = 0.0;
#endif
    s.N = s.Ng;
#if !MGFX_MESH_CORE_MATERIAL
    if (meshTerrainEnabled()) {
        vec3 nT = meshTerrainNormalMean(s.uv, s.terrainWeights);
        float normalScale = max(mat_.normalAlphaIor.x, 0.0);
        s.normalTextureVariance = normalMeanVariance(nT, normalScale);
        nT = scaledTangentNormal(stableNormalMean(nT), normalScale);
        s.N = safeNormalizeOr(TBN * nT, s.Ng);
    } else
#endif
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_NORMAL)) {
        float normalScale = max(mat_.normalAlphaIor.x, 0.0);
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
        mediump vec3 nT;
#else
        vec3 nT;
#endif
        if (hasMaterialTexture(materialTextureFlags, MAT_TEX_NORMAL_MEAN)) {
#if MGFX_MESH_ARRAY_MATERIAL
            nT = texture(normalArraySampler, vec3(s.uv, mat_.waterScatter.y)).xyz * 2.0 - 1.0;
#else
            nT = texture(normalSampler, s.uv).xyz * 2.0 - 1.0;
#endif
            s.normalTextureVariance = normalMeanVariance(nT, normalScale);
            nT = stableNormalMean(nT);
        } else {
            // Universal 2-channel tangent-space normal reconstruction for
            // EAC_R11G11_UNORM, BC5_UNORM, ASTC_4x4_UNORM, and RGBA8_UNORM.
#if MGFX_MESH_DIRECT_OUTPUT
#if MGFX_MESH_ARRAY_MATERIAL
            mediump vec2 nxy = texture(normalArraySampler, vec3(s.uv, mat_.waterScatter.y)).xy * 2.0 - 1.0;
#else
            mediump vec2 nxy = texture(normalSampler, s.uv).xy * 2.0 - 1.0;
#endif
#else
            vec2 nxy = texture(normalSampler, s.uv).xy * 2.0 - 1.0;
#endif
            nT = vec3(nxy, sqrt(max(0.0, 1.0 - dot(nxy, nxy))));
        }
        nT = scaledTangentNormal(nT, normalScale);
#if MGFX_MESH_DIRECT_OUTPUT
        vec3 worldN = TBN * nT;
        float wnLen2 = dot(worldN, worldN);
        s.N = (wnLen2 > EPS * EPS) ? (worldN * inversesqrt(wnLen2)) : s.Ng;
#else
        s.N = safeNormalizeOr(TBN * nT, s.Ng);
#endif
    }

#if !MGFX_MESH_CORE_MATERIAL
    s.hasClearcoatLobe = !meshTerrainEnabled() &&
        ((mat_.specularColorClearcoat.w > 0.0) || (mat_.ccSheenAniso.x > 0.0));
    s.Ncc = s.Ng;
    if (s.hasClearcoatLobe && hasMaterialTexture(materialTextureFlags, MAT_TEX_CLEARCOAT_NORMAL)) {
        vec3 ccnT = texture(clearcoatNormalSampler, s.uv).xyz * 2.0 - 1.0;
        float ccNormalScale = max(mat_.ccSheenAniso.w, 0.0);
        if (hasMaterialTexture(materialTextureFlags, MAT_TEX_CLEARCOAT_NORMAL_MEAN)) {
            s.clearcoatTextureVariance = normalMeanVariance(ccnT, ccNormalScale);
            ccnT = stableNormalMean(ccnT);
        }
        ccnT = scaledTangentNormal(ccnT, ccNormalScale);
        s.Ncc = safeNormalizeOr(TBN * ccnT, s.Ng);
    }
#endif

#if MGFX_MESH_DIRECT_OUTPUT
    s.hasActiveWeather = false;
#else
    s.hasActiveWeather =
        (view.weatherParams.x > 0.0 || view.weatherParams.y > 0.0 || view.weatherParams.z > 0.0);

    if (s.hasActiveWeather && view.weatherParams.y > 0.0 && s.Ng.y > 0.1) {
        float rainIntensity = clamp(view.weatherParams.y, 0.0, 1.0);
        float time = view.windParams.w;
        vec2 rippleUV = vWorldPos.xz * 6.0;
        vec2 cell = floor(rippleUV);
        float r1 = fract(sin(dot(cell, vec2(12.9898, 78.233))) * 43758.5453);
        float r2 = fract(sin(dot(cell, vec2(39.346, 11.135))) * 43758.5453);

        vec2 localPos = fract(rippleUV) - vec2(0.5) + vec2(r1, r2) * 0.4 - 0.2;
        float dist = length(localPos);

        float rippleTime = fract(time * 2.0 + r1);
        float rippleRing = smoothstep(0.0, 0.05, abs(dist - rippleTime * 0.3));
        float rippleStrength = (1.0 - rippleRing) * (1.0 - rippleTime) * rainIntensity;

        if (dist > 0.0) {
            vec3 rippleWorld = normalize(vec3(localPos.x * 4.0, 1.0, localPos.y * 4.0));
            float blend = rippleStrength * clamp((s.Ng.y - 0.1) * 2.0, 0.0, 1.0);
            s.N = normalize(mix(s.N, rippleWorld, blend));
#if !MGFX_MESH_CORE_MATERIAL
            if (s.hasClearcoatLobe) {
                s.Ncc = normalize(mix(s.Ncc, rippleWorld, blend));
            }
#endif
        }
    }
#endif
}

// Evaluates MRAO, occlusion, relief curvature, and weather wetness/snow before specular AA.
void evaluateMeshMraoAndWeather(uint materialTextureFlags,
                                const MeshWaterDetail waterDetail,
                                inout MeshSurfaceState s,
                                inout float normalAaVariance,
                                inout float clearcoatNormalAaVariance) {
    s.mrSample = vec4(1.0, 1.0, 1.0, 0.0);
#if !MGFX_MESH_CORE_MATERIAL
    if (meshTerrainEnabled()) {
        s.mrSample = meshTerrainMrao(s.uv, s.terrainWeights, s.terrainVariation.y);
    } else
#endif
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_METALLIC_ROUGHNESS)) {
#if MGFX_MESH_ARRAY_MATERIAL
        s.mrSample = texture(metallicRoughnessArraySampler, vec3(s.uv, mat_.waterScatter.z));
#else
        s.mrSample = texture(metallicRoughnessSampler, s.uv);
#endif
    }
    s.occlusionTex = 1.0;
#if !MGFX_MESH_CORE_MATERIAL
    if (meshTerrainEnabled()) {
        s.occlusionTex = s.mrSample.r;
    } else
#endif
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_OCCLUSION) &&
        mat_.mraoUnlit.z > 0.0) {
        if (hasMaterialTexture(materialTextureFlags, MAT_TEX_OCCLUSION_SHARES_MRAO) &&
            hasMaterialTexture(materialTextureFlags, MAT_TEX_METALLIC_ROUGHNESS)) {
            s.occlusionTex = s.mrSample.r;
#if !MGFX_MESH_ARRAY_MATERIAL
        } else {
            s.occlusionTex = texture(occlusionSampler, s.uv).r;
#endif
        }
    }

    s.metallic  = clamp((waterDetail.surfaceOverride.x >= 0.0) ? waterDetail.surfaceOverride.x : mat_.mraoUnlit.x * s.mrSample.b, 0.0, 1.0);
    s.roughness = clamp((waterDetail.surfaceOverride.y >= 0.0) ? waterDetail.surfaceOverride.y : mat_.mraoUnlit.y * s.mrSample.g, 0.04, 1.0);
#if !defined(MGFX_MESH_CORE_MATERIAL) || !MGFX_MESH_CORE_MATERIAL
    s.baseAlbedo = mix(s.baseAlbedo, vec3(0.88, 0.93, 0.94), waterDetail.observedFoam);
    s.roughness = mix(s.roughness, max(s.roughness, 0.72), waterDetail.observedFoam);
#endif

#if !defined(MGFX_MESH_STABLE_BASE) || !MGFX_MESH_STABLE_BASE
    s.reliefCurvature = clamp(vReliefCurvature, 0.0, 1.0);
    s.roughness = mix(s.roughness, max(s.roughness, 0.72), s.reliefCurvature * 0.35);
#else
    s.reliefCurvature = 0.0;
#endif

#if !MGFX_MESH_DIRECT_OUTPUT
    // Authored local and world wetness remain active even with neutral weather.
    float wetness = s.hasActiveWeather ? clamp(view.weatherParams.x, 0.0, 1.0) : 0.0;
    if (!meshTerrainEnabled() && hasMaterialTexture(materialTextureFlags, MAT_TEX_MRAO_ALPHA_WETNESS)) {
        float localWetness = s.mrSample.a;
        if (!isnan(localWetness) && !isinf(localWetness))
            wetness = max(wetness, clamp(localWetness, 0.0, 1.0));
    }
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_WORLD_WETNESS) &&
        all(greaterThan(pc.extraData.zw, vec2(0.0)))) {
        vec2 wetUV = (vWorldPos.xz - pc.extraData.xy) * pc.extraData.zw;
        // Compute the footprint before lanes diverge at the field boundary.
        vec2 wetDx = dFdx(wetUV);
        vec2 wetDy = dFdy(wetUV);
        if (all(greaterThanEqual(wetUV, vec2(0.0))) && all(lessThanEqual(wetUV, vec2(1.0)))) {
            float fieldWetness = textureGrad(heightSampler, wetUV, wetDx, wetDy).r;
            if (!isnan(fieldWetness) && !isinf(fieldWetness))
                wetness = max(wetness, clamp(fieldWetness, 0.0, 1.0));
        }
    }
    if (wetness > 0.0) {
        s.baseAlbedo = mix(s.baseAlbedo, s.baseAlbedo * 0.3, wetness);
        s.roughness = mix(s.roughness, mix(0.04, 0.1, s.roughness), wetness);
    }

    if (s.hasActiveWeather) {
        float snowIntensity = clamp(view.weatherParams.z, 0.0, 1.0);
        if (snowIntensity > 0.0) {
            float upFactor = clamp(s.N.y, 0.0, 1.0);
            float snowMask = clamp((upFactor - 0.3) * 2.0, 0.0, 1.0) * snowIntensity;
            if (snowMask > 0.0) {
                s.baseAlbedo = mix(s.baseAlbedo, vec3(0.85, 0.90, 0.95), snowMask);
                s.roughness  = mix(s.roughness, 0.6, snowMask);
                s.metallic   = mix(s.metallic, 0.0, snowMask);
                s.N = normalize(mix(s.N, vec3(0.0, 1.0, 0.0), snowMask * 0.8));
#if !MGFX_MESH_CORE_MATERIAL
                if (s.hasClearcoatLobe) {
                    s.Ncc = normalize(mix(s.Ncc, vec3(0.0, 1.0, 0.0), snowMask * 0.8));
                }
#endif
                normalAaVariance = mix(normalAaVariance, 0.0, snowMask);
#if !MGFX_MESH_CORE_MATERIAL
                if (s.hasClearcoatLobe) {
                    clearcoatNormalAaVariance = mix(clearcoatNormalAaVariance, 0.0, snowMask);
                }
#endif
            }
        }
    }
#endif

    s.occlusion = mix(1.0, s.occlusionTex, clamp(mat_.mraoUnlit.z, 0.0, 1.0));
    s.occlusion *= mix(1.0, 0.82, s.reliefCurvature);
}

// Evaluates emissive & KHR optical extension inputs (Specular, Clearcoat, Sheen, Iridescence, Anisotropy).
void evaluateMeshEmissiveAndExtensions(uint materialTextureFlags, uint materialExtFlags,
                                       const MeshWaterDetail waterDetail,
                                       inout MeshSurfaceState s) {
#if !MGFX_MESH_CORE_MATERIAL
    if (meshTerrainEnabled()) {
        // Bindings 4..12 carry layers, not emissive or KHR texture roles.
        // Keep the material's scalar dielectric specular factors; all other
        // optical extensions are neutral for this opaque recipe.
        s.emissiveColor = vec3(0.0);
        s.emissiveStr = 0.0;
        s.ior = max(mat_.normalAlphaIor.z, 1.0001);
        s.specWeight = clamp(mat_.normalAlphaIor.w, 0.0, 1.0);
        s.specColor = clamp(mat_.specularColorClearcoat.rgb, vec3(0.0), vec3(1.0));
        s.ccFactor = 0.0;
        s.ccRoughness = 0.04;
        s.sheenColor = vec3(0.0);
        s.sheenRough = 0.04;
        s.iridFactor = 0.0;
        s.iridIor = 1.3;
        s.iridThickness = 400.0;
        s.anisoStr = 0.0;
        s.anisoRot = 0.0;
        return;
    }
#endif
    vec3 emissiveTex = vec3(1.0);
#if !MGFX_MESH_ARRAY_MATERIAL
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_EMISSIVE)) {
        emissiveTex = texture(emissiveSampler, s.uv).rgb;
    } else
#endif
    if ((materialExtFlags & MAT_EXT_MRAO_ALPHA_EMISSIVE) != 0u &&
               hasMaterialTexture(materialTextureFlags, MAT_TEX_METALLIC_ROUGHNESS)) {
        // Zero-extra-fetch localized emissive mask packed in ORME.a for CorePbr / ExtendedPbr.
        emissiveTex = vec3(clamp(s.mrSample.a, 0.0, 1.0));
    }
    s.emissiveColor = mat_.emissive.rgb * emissiveTex;
    s.emissiveStr   = max(mat_.emissive.w, 0.0);
    if ((pc.featureFlags & (64u | 4096u | 8192u)) != 0u) {
        if ((pc.featureFlags & 64u) != 0u) {
            s.emissiveStr *= max(pc.extraData.w, 0.0);
        }
        s.emissiveStr *= evaluateArcLengthSolitonMultiplier(s.uv, waterDetail.colorObservation);
        s.emissiveStr *= evaluatePathTravelMultiplier(vUV.x);
    }

    s.ior = max(mat_.normalAlphaIor.z, 1.0001);
#if !MGFX_MESH_CORE_MATERIAL
    float specTexel = 1.0;
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_SPECULAR)) {
        specTexel = texture(specularSampler, s.uv).a;
    }
    vec3 specColorTexel = vec3(1.0);
    if (hasMaterialTexture(materialTextureFlags, MAT_TEX_SPECULAR_COLOR)) {
        specColorTexel = texture(specularColorSampler, s.uv).rgb;
    }
    s.specWeight = clamp(mat_.normalAlphaIor.w * specTexel, 0.0, 1.0);
    s.specColor  = clamp(mat_.specularColorClearcoat.rgb * specColorTexel, vec3(0.0), vec3(1.0));

    float ccTexel = 1.0;
    if (mat_.specularColorClearcoat.w > 0.0 &&
        hasMaterialTexture(materialTextureFlags, MAT_TEX_CLEARCOAT)) {
        ccTexel = texture(clearcoatSampler, s.uv).r;
    }
    float ccRoughTexel = 1.0;
    if (mat_.specularColorClearcoat.w > 0.0 &&
        hasMaterialTexture(materialTextureFlags, MAT_TEX_CLEARCOAT_ROUGHNESS)) {
        ccRoughTexel = texture(clearcoatRoughnessSampler, s.uv).g;
    }
    s.ccFactor    = clamp(mat_.specularColorClearcoat.w * ccTexel, 0.0, 1.0);
    s.ccRoughness = clamp(mat_.ccSheenAniso.x * ccRoughTexel, 0.04, 1.0);

    vec3 sheenColorTexel = vec3(1.0);
    bool sheenActive = max(mat_.sheenColorRoughness.r,
                           max(mat_.sheenColorRoughness.g,
                               mat_.sheenColorRoughness.b)) > 0.0;
    if (sheenActive && hasMaterialTexture(materialTextureFlags, MAT_TEX_SHEEN_COLOR)) {
        sheenColorTexel = texture(sheenColorSampler, s.uv).rgb;
    }
    float sheenRoughTexel = 1.0;
    if (sheenActive && hasMaterialTexture(materialTextureFlags, MAT_TEX_SHEEN_ROUGHNESS)) {
        sheenRoughTexel = texture(sheenRoughnessSampler, s.uv).a;
    }
    s.sheenColor = clamp(mat_.sheenColorRoughness.rgb * sheenColorTexel, vec3(0.0), vec3(1.0));
    s.sheenRough = clamp(mat_.sheenColorRoughness.w * sheenRoughTexel, 0.04, 1.0);

    float iridTexel = 1.0;
    if (mat_.iridescence.x > 0.0 &&
        hasMaterialTexture(materialTextureFlags, MAT_TEX_IRIDESCENCE)) {
        iridTexel = texture(iridescenceSampler, s.uv).r;
    }
    float iridThickTexel = 1.0;
    if (mat_.iridescence.x > 0.0 &&
        hasMaterialTexture(materialTextureFlags, MAT_TEX_IRIDESCENCE_THICKNESS)) {
        iridThickTexel = texture(iridescenceThicknessSampler, s.uv).g;
    }
    s.iridFactor    = clamp(mat_.iridescence.x * iridTexel, 0.0, 1.0);
    s.iridIor       = max(mat_.iridescence.y, 1.0001);
    s.iridThickness = mix(mat_.iridescence.z, mat_.iridescence.w, iridThickTexel);

    s.anisoStr = mat_.ccSheenAniso.y;
    s.anisoRot = mat_.ccSheenAniso.z;
    if (s.anisoStr > 0.0 && hasMaterialTexture(materialTextureFlags, MAT_TEX_ANISOTROPY)) {
        vec3 anisoTex = texture(anisotropySampler, s.uv).rgb;
        s.anisoStr = clamp(s.anisoStr * anisoTex.b, 0.0, 0.99);
        s.anisoRot = s.anisoRot + atan(anisoTex.g * 2.0 - 1.0, anisoTex.r * 2.0 - 1.0);
    }
#else
    s.specWeight    = clamp(mat_.normalAlphaIor.w, 0.0, 1.0);
    s.specColor     = clamp(mat_.specularColorClearcoat.rgb, vec3(0.0), vec3(1.0));
#endif
}
