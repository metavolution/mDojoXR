// shaders/lib/sky_analytic.glsl — Quest analytic sky radiance (gradient + sun).
//
// Single definition shared by every consumer that must agree on the sky:
//   * mobile/post_quest.frag  (HdrComposite path: sky decided via coverage alpha)
//   * mobile/sky_quest.frag   (scene-pass SkyPass: direct-forward / B10G11R11)
// Pure function of its arguments: callers own their descriptor blocks, this
// file declares none. Requires lib/atmosphere.glsl (sampleAnalyticalSky).
//
// Tint/radiance fallbacks keep an unconfigured (all-zero) AtmosphereBlock from
// producing a black sky. Authored black backgrounds carry groundTint.w=1,
// separately from that legacy sentinel. No clouds (Quest never needs them).
#ifndef MGFX_SHADERS_LIB_SKY_ANALYTIC_GLSL
#define MGFX_SHADERS_LIB_SKY_ANALYTIC_GLSL

vec3 questSkyRadiance(vec3 viewDir,
                      vec4 horizonTintRad,   // rgb=tint, a=worldRadiance
                      vec4 zenithTint,
                      vec4 groundTint,      // rgb=tint, w=explicit black background
                      vec4 sunDirParam,      // xyz=direction (|xyz|>0.5 => sun present)
                      vec4 sunColorScatter)
{
    // Space scenes author zero tints/radiance. Do not replace those values with
    // the daytime fallback or add a sun disc/halo over the black background.
    if (groundTint.w > 0.5) return vec3(0.0);
    vec3 hTint = (length(horizonTintRad.rgb) > 0.01) ? horizonTintRad.rgb : vec3(0.72, 0.82, 0.94);
    vec3 zTint = (length(zenithTint.rgb)     > 0.01) ? zenithTint.rgb     : vec3(0.18, 0.38, 0.82);
    vec3 gTint = (length(groundTint.rgb)     > 0.01) ? groundTint.rgb     : vec3(0.16, 0.22, 0.12);
    float rad  = (horizonTintRad.a > 0.01) ? horizonTintRad.a : 3.2;
    vec3 sky   = sampleAnalyticalSky(viewDir, hTint, zTint, gTint, rad);

    vec3 sunDir = normalize(sunDirParam.xyz);
    float sunCos = dot(viewDir, sunDir);
    if (length(sunDirParam.xyz) > 0.5 && rad > 0.5 && sunCos > 0.0) {
        float sunDisc = smoothstep(0.9992, 0.9996, sunCos);
        float sunHalo = pow(sunCos, 64.0) * 0.4 + pow(sunCos, 8.0) * 0.15;
        vec3 sunCol = (length(sunColorScatter.rgb) > 0.01) ? sunColorScatter.rgb : vec3(1.2, 1.15, 0.95);
        sky += sunCol * (sunDisc * 8.0 + sunHalo * 1.5);
    }
    return sky;
}

#endif  // MGFX_SHADERS_LIB_SKY_ANALYTIC_GLSL
