// shaders/lib/postfx_dof.glsl
// Phase 4.1 — Depth of Field
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_DOF_GLSL
#define MGFX_SHADERS_LIB_POSTFX_DOF_GLSL

vec3 applyDepthOfField(vec3 centerColor, vec2 uv, float centerDepth) {
    if (settings.dofStrength <= 0.0) return centerColor;

    vec3 worldPos = reconstructWorldPos(uv, centerDepth);
    float distanceToCamera = length(worldPos - view.eyePosWorld.xyz);
    
    // Calculate circle of confusion (CoC)
    // dofFocusRange defines the depth slice where CoC is 0.
    float coc = abs(distanceToCamera - settings.dofFocusDistance) - settings.dofFocusRange;
    coc = clamp(coc * 0.1, 0.0, 1.0); // simple scale factor for blur amount

    float blurRadius = coc * settings.dofBlurRadius * settings.dofStrength;
    if (blurRadius < 0.001) return centerColor;

    vec3 blurColor = centerColor;
    float weightSum = 1.0;

    // Golden angle Vogel disc for bokeh-like blur
    const float theta = 2.3999632;
    const int samples = 16;
    const float totalExposure = pc.exposure * exposureData.currentExposure;
    for (int i = 1; i < samples; i++) {
        float r = sqrt(float(i) + 0.5) / sqrt(float(samples));
        float a = float(i) * theta;
        vec2 offset = vec2(cos(a), sin(a)) * r * blurRadius;
        
        vec2 sampleUV = clamp(uv + offset, 0.0, 1.0);
        
        vec4 sampleHdrRgba = texture(hdrColor, sampleUV);
        vec3 sampleColor = sampleHdrRgba.rgb;
        vec3 sampleBloom = texture(bloomColor, sampleUV).rgb * pc.bloomStrength;
        
        float sDepth = texture(depthMap, sampleUV).r;
        const bool sampleIsSky = (sDepth <= 0.001 || sDepth >= 0.9999 || isnan(sDepth) || isinf(sDepth));
        float effectiveDepth = sampleIsSky ? 1.0 : sDepth;
        vec3 sWorldPos = reconstructWorldPos(sampleUV, effectiveDepth);
        if (sampleIsSky) {
            float rad  = atmos.horizonTint.a;
            vec3 hTint = atmos.horizonTint.rgb;
            vec3 zTint = atmos.zenithTint.rgb;
            vec3 gTint = atmos.groundTint.rgb;
            if (rad > 0.001 && (length(hTint) > 0.001 || length(zTint) > 0.001 || length(gTint) > 0.001)) {
                vec3 viewDir = normalize(sWorldPos - view.eyePosWorld.xyz);
                vec3 sky = sampleAnalyticalSky(viewDir, hTint, zTint, gTint, rad);
                float mistOpacity = clamp(sampleHdrRgba.a, 0.0, 1.0);
                sampleColor = sky * (1.0 - mistOpacity) + sampleColor;
            }
        }
        float sDistance = length(sWorldPos - view.eyePosWorld.xyz);
        
        // Prevent background bleeding into sharp foreground
        float sCoc = clamp((abs(sDistance - settings.dofFocusDistance) - settings.dofFocusRange) * 0.1, 0.0, 1.0);
        float weight = mix(1.0, 0.1, step(sCoc + 0.1, coc)); // Less weight if sample is sharper than center
        
        blurColor += (sampleColor + sampleBloom) * totalExposure * weight;
        weightSum += weight;
    }
    
    return blurColor / weightSum;
}

#endif // MGFX_SHADERS_LIB_POSTFX_DOF_GLSL
