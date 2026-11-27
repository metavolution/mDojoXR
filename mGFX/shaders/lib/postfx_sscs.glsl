// shaders/lib/postfx_sscs.glsl — Screen Space Contact Shadows (Phase 16.0)
//
// A high-performance screen-space ray-march to find local occlusions that
// the main shadow map missed due to resolution limits (peter-panning).
// Runs only when `settings.contactShadowsStrength > 0`.
//
// Relies on `reconstructWorldPos` from `postfx_common.glsl`.

#ifndef MGFX_SHADERS_LIB_POSTFX_SSCS_GLSL
#define MGFX_SHADERS_LIB_POSTFX_SSCS_GLSL

// Hash for jitter (to reduce banding artifacts on low step counts).
float sscsRandom(vec2 co) {
    return fract(sin(dot(co, vec2(12.9898, 78.233))) * 43758.5453);
}

float computeSSCS(vec2 uv, float centerDepth) {
    // Fast path bypass
    if (settings.contactShadowsStrength <= 0.0 || view.sunColorScatter.w <= 0.0) return 1.0;
    if (centerDepth >= 0.9999) return 1.0;

    vec3 worldPos = reconstructWorldPos(uv, centerDepth);
    vec3 lightDir = normalize(view.sunDirParam.xyz);

    // To prevent self-shadowing immediately, offset the start position slightly.
    // Ideally we would use normal to offset, but we don't fetch normal here to save a tap if not already fetched.
    // Instead we rely on the step loop's logic to ignore extremely close depth hits.
    
    int maxSteps = max(int(settings.contactShadowsMaxSteps), 1);
    float stepSize = settings.contactShadowsRayLength / float(maxSteps);
    vec3 stepVec = lightDir * stepSize;
    
    // Jitter starting position to trade banding for noise, then hoist the
    // world->clip matrix multiply outside the loop: because viewProjection is
    // linear, each constant world-space stepVec corresponds to adding clipStep
    // in homogeneous clip space.
    vec3 currentPos = worldPos + stepVec * (sscsRandom(uv + settings.time) * 0.5);
    vec4 clipPos = view.viewProjection * vec4(currentPos, 1.0);
    vec4 clipStep = view.viewProjection * vec4(stepVec, 0.0);

    float occlusion = 0.0;
    
    for (int i = 0; i < maxSteps; i++) {
        clipPos += clipStep;
        if (clipPos.w <= 0.0) break;
        
        vec3 ndcPos = clipPos.xyz / clipPos.w;
        if (any(greaterThan(abs(ndcPos.xy), vec2(1.0)))) break;
        if (ndcPos.z < 0.0 || ndcPos.z > 1.0) break;
        
        vec2 sampleUV = ndcPos.xy * 0.5 + 0.5;
        float sampleDepth = texture(depthMap, sampleUV).r;
        
        if (sampleDepth >= 0.9999) continue;
        
        // Depth comparison (Vulkan NDC z is [0,1], larger is further)
        // If the sample depth is CLOSER to the camera than our ray position,
        // and within the thickness tolerance, it's a hit.
        float depthDiff = ndcPos.z - sampleDepth;
        
        // We only care if the ray is BEHIND the surface (depthDiff > 0)
        if (depthDiff > 0.0001 && depthDiff < settings.contactShadowsThickness) {
            // Distance-based fade
            float fade = 1.0 - smoothstep(0.0, settings.contactShadowsRayLength, float(i) * stepSize);
            occlusion = 1.0 * fade;
            break;
        }
    }
    
    return mix(1.0, 1.0 - occlusion, settings.contactShadowsStrength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_SSCS_GLSL
