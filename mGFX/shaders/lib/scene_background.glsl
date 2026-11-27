#ifndef MGFX_SCENE_BACKGROUND_GLSL
#define MGFX_SCENE_BACKGROUND_GLSL
#include "layer_clouds.glsl"

// Linear scene background shared by delayed post and refraction. Callers declare
// view/atmos and include atmosphere.glsl first. No exposure, grading or encoding:
// a consumer resolves only the uncovered fraction of its selected scene sample.
vec3 sceneBackgroundRadianceForRay(vec3 viewDir, vec3 origin) {
    float rad = atmos.horizonTint.a;
    vec3 hTint = atmos.horizonTint.rgb;
    vec3 zTint = atmos.zenithTint.rgb;
    vec3 gTint = atmos.groundTint.rgb;
    vec3 sky = vec3(0.0);
    if (rad > 0.001 && (length(hTint) > 0.001 || length(zTint) > 0.001 || length(gTint) > 0.001)) {
        sky = sampleAnalyticalSky(viewDir, hTint, zTint, gTint, rad);
        float sunLength = length(view.sunDirParam.xyz);
        if (sunLength > 1.0e-6 && length(view.sunColorScatter.rgb) > 0.01) {
            vec3 sunDir = view.sunDirParam.xyz / sunLength;
            float sunCos = dot(viewDir, sunDir);
            if (sunCos > 0.0) {
                float sunDisc = smoothstep(0.9992, 0.9996, sunCos);
                float sunHalo = pow(max(0.0, sunCos), 64.0) * 0.4 + pow(max(0.0, sunCos), 8.0) * 0.15;
                sky += view.sunColorScatter.rgb * (sunDisc * 8.0 + sunHalo * 1.5) * rad
                     * (1.0 - clamp(atmos.groundTint.a, 0.0, 1.0));
            }
        }
    }
    if (view.weatherParams.w > .001 && viewDir.y > .03 && origin.y < 650.0) {
        vec2 cloudPoint = origin.xz + viewDir.xz * ((650.0-origin.y) / viewDir.y);
        float opacity = layerCloudOpacity(cloudPoint,view.windParams.xyz,view.windParams.w,view.weatherParams.w);
        opacity *= smoothstep(.03,.18,viewDir.y);
        vec3 cloudLight = vec3(.72,.76,.8)*max(rad,.0)+view.sunColorScatter.rgb*.12;
        sky = mix(sky,cloudLight,opacity*.92);
    }
    return sky;
}

vec3 sceneBackgroundRadiance(vec2 sceneUV) {
    vec4 farPoint = view.invViewProjection * vec4(sceneUV * 2.0 - 1.0, 1.0, 1.0);
    if (any(isnan(farPoint)) || any(isinf(farPoint)) || abs(farPoint.w) < 1.0e-7)
        return vec3(0.0);
    vec3 direction = farPoint.xyz / farPoint.w - view.eyePosWorld.xyz;
    float directionLength = length(direction);
    if (isnan(directionLength) || isinf(directionLength) || directionLength <= 1.0e-6)
        return vec3(0.0);
    return sceneBackgroundRadianceForRay(direction / directionLength, view.eyePosWorld.xyz);
}

#endif
