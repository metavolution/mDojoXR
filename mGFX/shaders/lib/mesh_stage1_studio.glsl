// shaders/lib/mesh_stage1_studio.glsl — Stage 1 Bounded Analytical Studio PBR (Mobile / Direct)
//
// Zero-cluster-SSBO-overhead analytical PBR lighting stage for Mobile High
// (Quest 3 Adreno 740 DirectForward 4x MSAA) and Standard tiers:
//   1. Dual-directional Key + Fill Cook-Torrance GGX (view.sunDirParam + packed
//      secondary directional fill in view.shadowAtlasParams.zw).
//   2. Hemisphere Sky/Ground diffuse + specular ambient with Lagarde specular
//      occlusion and Schlick Fresnel rim highlight.
//   3. Material + per-instance emission.

#if MGFX_MESH_LIGHTING_STAGE == 1
const float kStage1FillRadianceScale = 4.0;

vec3 decodeStage1FillDirection(float packed) {
    float hi = floor(packed * (1.0 / 4096.0));
    float lo = packed - hi * 4096.0;
    vec2 p = vec2(hi, lo) * (2.0 / 4095.0) - 1.0;
    vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x >= 0.0) ? -t : t;
    n.y += (n.y >= 0.0) ? -t : t;
    return normalize(n);
}

vec3 decodeStage1FillColor(float packed) {
    float v = max(packed - 1.0, 0.0);
    float r = floor(v * (1.0 / 65536.0));
    v -= r * 65536.0;
    float g = floor(v * (1.0 / 256.0));
    float b = v - g * 256.0;
    return vec3(r, g, b) * (kStage1FillRadianceScale / 255.0);
}

vec3 evaluateStage1StudioPbr(const MeshSurfaceState s, vec3 V, vec3 F0) {
    mediump float stage1Rough = max(s.roughness, 0.24);
    const mediump float rawNoV_s1 = dot(s.N, V);
    const mediump float NoV_s1 = brdfClampDot(rawNoV_s1);
    const mediump float stage1Alpha = stage1Rough * stage1Rough;
    const mediump float stage1A2 = stage1Alpha * stage1Alpha;
    const mediump float stage1GgxV = sqrt(NoV_s1 * NoV_s1 * (1.0 - stage1A2) + stage1A2);
    const mediump vec2 stage1SsAb = envBRDFTerms_LutFree(NoV_s1, stage1Rough);
    const mediump float stage1Ess = clamp(stage1SsAb.x + stage1SsAb.y, EPS, 1.0);
    const mediump vec3 stage1MsScale = vec3(1.0) + F0 * (1.0 / stage1Ess - 1.0);

    bool hasAuthoredSun;
    mediump vec3 L_key;
    mediump vec3 C_key;
    mediump vec3 L_fill;
    mediump vec3 C_fill;
    if (view.stage1KeyDirValid.w >= 0.0) {
        hasAuthoredSun = view.stage1KeyDirValid.w >= 0.5;
        L_key  = view.stage1KeyDirValid.xyz;
        C_key  = view.stage1KeyColor.rgb;
        L_fill = view.stage1FillDir.xyz;
        C_fill = view.stage1FillColor.rgb;
    } else {
        float sunLen2 = dot(view.sunDirParam.xyz, view.sunDirParam.xyz);
        hasAuthoredSun = sunLen2 > 0.01;
        L_key = hasAuthoredSun ? (view.sunDirParam.xyz * inversesqrt(sunLen2))
                               : vec3(0.36214298, 0.81482171, 0.45267873);
        C_key = (dot(view.sunColorScatter.rgb, view.sunColorScatter.rgb) > 0.0001)
              ? clamp(view.sunColorScatter.rgb, vec3(0.0), vec3(4.5))
              : vec3(2.2, 2.112, 1.936);
        L_fill = vec3(-0.49902629, 0.43664800, -0.74853943);
        C_fill = vec3(0.396, 0.4608, 0.6192);
        if (view.shadowAtlasParams.w >= 0.5) {
            L_fill = decodeStage1FillDirection(view.shadowAtlasParams.z);
            C_fill = decodeStage1FillColor(view.shadowAtlasParams.w);
        }
    }

    bool stage1NoShadows = (pc.featureFlags & 1u) != 0u;
    mediump float stage1NoL = max(dot(s.N, L_key), 0.0);
    mediump float stage1Shadow = 1.0;
    if (stage1NoL > 0.0 && hasAuthoredSun && !stage1NoShadows && view.cascadeSplits.x > 0.0) {
#if MGFX_MESH_DIRECT_OUTPUT
        float stage1ViewDist = (view.cascadeSplits.y <= view.cascadeSplits.x)
            ? 0.0
            : ((vViewSpaceDist > 0.0) ? vViewSpaceDist : (1.0 / max(gl_FragCoord.w, EPS)));
#else
        // Under Vulkan §27.4, gl_FragCoord.w == 1.0 / gl_Position.w, recovering exact
        // view-space cascade distance without a per-fragment 4x4 matrix multiply or varying.
        float stage1ViewDist = (vViewSpaceDist > 0.0) ? vViewSpaceDist : (1.0 / max(gl_FragCoord.w, EPS));
#endif
        stage1Shadow = sampleShadow(vWorldPos, stage1ViewDist, stage1NoL);
    }

    mediump vec3 stage1Direct = vec3(0.0);
    if (stage1NoL > 0.0 && stage1Shadow > 0.0) {
#if MGFX_MESH_CORE_MATERIAL
        stage1Direct +=
            evaluateIsotropicCoreBRDFWithViewTerms(
                s.N, V, L_key, s.baseAlbedo, F0, s.metallic,
                rawNoV_s1, NoV_s1, stage1Alpha, stage1A2, stage1GgxV, stage1MsScale)
                * (C_key * stage1Shadow);
#else
        const mediump float stage1CcRough = max(s.ccRoughness, 0.24);
        stage1Direct +=
            evaluateBRDFWithViewTerms(
                s.N, s.Ncc, V, L_key, s.baseAlbedo, F0, s.metallic,
                rawNoV_s1, NoV_s1, stage1Alpha, stage1A2, stage1GgxV, stage1MsScale,
                s.ccFactor, stage1CcRough, s.sheenColor, s.sheenRough,
                s.iridFactor, s.iridIor, s.iridThickness, s.T, s.B, s.anisoStr, s.anisoRot)
                * (C_key * stage1Shadow);
#endif
    }
#if MGFX_MESH_DIRECT_OUTPUT
    mediump float fillNoL = max(dot(s.N, L_fill), 0.0);
    if (fillNoL > 0.0) {
        stage1Direct += s.baseAlbedo * ((1.0 - s.metallic) * (1.0 / M_PI) * fillNoL) * C_fill;
    }
#else
    if (dot(s.N, L_fill) > 0.0) {
        stage1Direct +=
            evaluateIsotropicCoreBRDFWithViewTerms(
                s.N, V, L_fill, s.baseAlbedo, F0, s.metallic,
                rawNoV_s1, NoV_s1, stage1Alpha, stage1A2, stage1GgxV, stage1MsScale)
                * C_fill;
    }
#endif

    bool hasAuthoredAtmos = (atmos.horizonTint.a > 0.01);
    mediump vec3 groundAmb = hasAuthoredAtmos
        ? max(atmos.groundTint.rgb, vec3(0.08, 0.09, 0.12))
        : vec3(0.10, 0.11, 0.13);
    mediump vec3 skyAmb = hasAuthoredAtmos
        ? max(mix(atmos.horizonTint.rgb, atmos.zenithTint.rgb, 0.5) *
                  clamp(atmos.horizonTint.a, 0.5, 2.5),
              vec3(0.22, 0.26, 0.34))
        : vec3(0.26, 0.30, 0.38);

    mediump float skyMix = clamp(s.N.y * 0.5 + 0.5, 0.0, 1.0);
    mediump vec3 hemiIrr = mix(groundAmb, skyAmb, skyMix);
    mediump vec3 stage1AmbDiff = hemiIrr * s.baseAlbedo * (1.0 - s.metallic) * s.occlusion;
    mediump float specOcc_s1 = specularOcclusion(NoV_s1, s.occlusion, stage1Rough);
#if MGFX_MESH_DIRECT_OUTPUT
    mediump float reflY = 2.0 * rawNoV_s1 * s.N.y - V.y;
    mediump float reflSkyMix = clamp(reflY * 0.5 + 0.5, 0.0, 1.0);
#else
    mediump float reflSkyMix = clamp(reflect(-V, s.N).y * 0.5 + 0.5, 0.0, 1.0);
#endif
    mediump float oneMinusNoV = 1.0 - NoV_s1;
    mediump float oneMinusNoV2 = oneMinusNoV * oneMinusNoV;
    mediump float fresnelRim_s1 = (oneMinusNoV2 * oneMinusNoV2) * (1.0 - stage1Rough * 0.75);
    mediump vec3 stage1AmbSpec = (mix(groundAmb * 0.85, skyAmb * 0.95, reflSkyMix)
                                    * F0 * (1.0 - stage1Rough * 0.75)
                                  + mix(F0, vec3(0.35, 0.48, 0.72), 0.35) * (fresnelRim_s1 * 0.18))
                               * specOcc_s1;
    mediump vec3 stage1Ambient = stage1AmbDiff + stage1AmbSpec;

    mediump float stage1InstEmission = clamp(vPbrOverride.w, 0.0, 16.0);
    mediump vec3 stage1Emissive = s.emissiveColor * s.emissiveStr + vColor.rgb * stage1InstEmission;
    vec3 stage1Sum =
        clamp(stage1Ambient, vec3(0.0), vec3(64.0)) +
        clamp(stage1Direct, vec3(0.0), vec3(64.0)) +
        clamp(stage1Emissive, vec3(0.0), vec3(64.0));
#if MGFX_MESH_DIRECT_OUTPUT
    return stage1Sum;
#else
    return sanitizeHdr(stage1Sum);
#endif
}
#endif
