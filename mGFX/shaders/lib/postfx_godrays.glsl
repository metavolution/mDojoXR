// shaders/lib/postfx_godrays.glsl
// Phase 4.2 — Screen Space God Rays (Volumetric Light Scattering)
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_GODRAYS_GLSL
#define MGFX_SHADERS_LIB_POSTFX_GODRAYS_GLSL

vec3 applyGodRays(vec2 uv) {
    if (settings.godRaysStrength <= 0.0) return vec3(0.0);
    if (view.sunDirParam.w == 0.0) return vec3(0.0); // No directional light
    
    // sunDirParam.xyz points TOWARD the sun.
    // In clip space, the sun is at the projection of eye + sunDir * infinity
    vec4 sunClip = view.viewProjection * vec4(view.eyePosWorld.xyz + view.sunDirParam.xyz * 1000.0, 1.0);
    
    // If sun is behind camera, early out
    if (sunClip.w <= 0.0) return vec3(0.0);
    
    vec2 sunNDC = sunClip.xy / sunClip.w;
    // NDC to UV (Vulkan: Y points down, but vUV has 0,0 at top-left)
    vec2 sunUV = sunNDC * 0.5 + 0.5;
    
    // If sun is too far off-screen, fading might be better, but we skip if it's too far
    if (sunUV.x < -1.0 || sunUV.x > 2.0 || sunUV.y < -1.0 || sunUV.y > 2.0) {
        return vec3(0.0);
    }
    
    const int NUM_SAMPLES = 64;
    float density = 0.8;
    float weight = 0.04;
    float decay = 0.96;
    
    vec2 deltaTexCoord = (uv - sunUV);
    deltaTexCoord *= 1.0 / float(NUM_SAMPLES) * density;
    
    vec3 color = vec3(0.0);
    float illuminationDecay = 1.0;
    
    vec2 sampleUV = uv;
    for (int i = 0; i < NUM_SAMPLES; i++) {
        sampleUV -= deltaTexCoord;
        
        // Sample from bloom target to get bright areas (sun / sky)
        vec3 sampleColor = textureLod(bloomColor, sampleUV, 0.0).rgb;
        
        // Mask by sky (depth = 1.0)
        float d = textureLod(depthMap, sampleUV, 0.0).r;
        float isSky = step(0.99999, d);
        sampleColor *= isSky;
        
        color += sampleColor * illuminationDecay * weight;
        illuminationDecay *= decay;
    }
    
    return color * settings.godRaysStrength;
}

#endif // MGFX_SHADERS_LIB_POSTFX_GODRAYS_GLSL
