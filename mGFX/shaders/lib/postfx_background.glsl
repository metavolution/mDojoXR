// Shared background evaluation for the center and uncovered FXAA neighbors.
// Requires atmosphere.glsl, postfx_common.glsl and postfx_fog.glsl.
#ifndef MGFX_POSTFX_BACKGROUND_GLSL
#define MGFX_POSTFX_BACKGROUND_GLSL
vec3 fxaaBackgroundRadiance(vec2 uv) {
    // Packed atmosphere radiance is explicit, with zero as the disabled
    // identity. A black laboratory background must not become fallback sky.
    if (atmos.horizonTint.a <= 0.0) return vec3(0.0);
    vec3 worldPosFar = reconstructWorldPos(uv, 1.0);
    vec3 viewDir = normalize(worldPosFar - view.eyePosWorld.xyz);
    vec3 hTint = (length(atmos.horizonTint.rgb) > 0.01) ? atmos.horizonTint.rgb : vec3(0.72, 0.82, 0.94);
    vec3 zTint = (length(atmos.zenithTint.rgb) > 0.01) ? atmos.zenithTint.rgb : vec3(0.18, 0.38, 0.82);
    vec3 gTint = (length(atmos.groundTint.rgb) > 0.01) ? atmos.groundTint.rgb : vec3(0.16, 0.22, 0.12);
    float rad  = (atmos.horizonTint.a > 0.01) ? atmos.horizonTint.a : 3.2;
    vec3 sky   = sampleAnalyticalSky(viewDir, hTint, zTint, gTint, rad);
    vec3 sunDir = normalize(view.sunDirParam.xyz);

    float cloudCoverage = clamp(view.weatherParams.w, 0.0, 1.0);
    if (viewDir.y > 0.02 && cloudCoverage > 0.01) {
        vec3 cloudPos = (viewDir / max(viewDir.y, 0.04)) * 24.0 + vec3(settings.time * 0.15, 0.0, settings.time * 0.08);
        float cFbm = 0.5 * fogNoise(cloudPos * 0.04) + 0.25 * fogNoise(cloudPos * 0.08) + 0.125 * fogNoise(cloudPos * 0.16);
        float cDens = max(0.0, cFbm - 0.42) * 2.0;
        float cloudAlpha = clamp(cDens * cloudCoverage, 0.0, 0.85) * smoothstep(0.02, 0.18, viewDir.y);
        vec3 cloudCol = vec3(0.95, 0.98, 1.05) * (1.0 + 0.4 * max(0.0, dot(viewDir, sunDir)));
        sky = mix(sky, cloudCol, cloudAlpha);
    }

    if (length(sunDir) > 0.5 && rad > 0.5) {
        float sunCos = dot(viewDir, sunDir);
        if (sunCos > 0.0) {
            float sunDisc = smoothstep(0.9992, 0.9996, sunCos);
            float sunHalo = pow(max(0.0, sunCos), 64.0) * 0.4 + pow(max(0.0, sunCos), 8.0) * 0.15;
            vec3 sunCol = (length(view.sunColorScatter.rgb) > 0.01) ? view.sunColorScatter.rgb : vec3(1.2, 1.15, 0.95);
            sky += sunCol * (sunDisc * 8.0 + sunHalo * 1.5);
        }
    }

    return sky;
}
#endif
