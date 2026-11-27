// shaders/lib/postfx_scannervision.glsl
// Phase 14.0 — Cyberpunk Scanner Vision / Pulse Ping
//
// A world-space expanding spherical pulse that highlights geometry edges 
// based on depth discontinuities and world normals, creating a sonar-like
// diagnostic or sci-fi scanner effect.

vec3 applyScannerVision(vec3 hdrColor, vec2 uv, float centerDepth) {
    if (settings.scannerVisionRadius <= 0.0) return hdrColor;
    if (centerDepth >= 1.0) return hdrColor; // Ignore sky

    vec3 worldPos = reconstructWorldPos(uv, centerDepth);
    float distToCamera = distance(worldPos, view.eyePosWorld.xyz);
    
    // Calculate distance to the expanding pulse ring
    float distToPulse = abs(distToCamera - settings.scannerVisionRadius);
    
    // Only process if within the pulse thickness to save performance
    if (distToPulse > settings.scannerVisionThickness * 50.0) {
        // Outside the active pulse area, maybe darken or desaturate
        // But for a true scanner ping, we just leave the background alone
        // or apply a very subtle scanline. Let's just return.
        return hdrColor;
    }

    // Basic edge detection using a 5-tap cross neighborhood
    vec2 texelSize = 1.0 / vec2(textureSize(depthMap, 0));
    
    float depthN = texture(depthMap, uv + vec2(0.0,  texelSize.y)).r;
    float depthS = texture(depthMap, uv + vec2(0.0, -texelSize.y)).r;
    float depthE = texture(depthMap, uv + vec2( texelSize.x, 0.0)).r;
    float depthW = texture(depthMap, uv + vec2(-texelSize.x, 0.0)).r;
    
    // Linearize depths roughly for comparison
    float dCenter = 1.0 / (1.0 - centerDepth + 0.0001);
    float dN = 1.0 / (1.0 - depthN + 0.0001);
    float dS = 1.0 / (1.0 - depthS + 0.0001);
    float dE = 1.0 / (1.0 - depthE + 0.0001);
    float dW = 1.0 / (1.0 - depthW + 0.0001);
    
    float depthDiff = abs(dCenter - dN) + abs(dCenter - dS) + abs(dCenter - dE) + abs(dCenter - dW);
    float edge = smoothstep(0.1, 0.5, depthDiff);
    
    // Also check normal discontinuities if available
    if (postDepthConsumersEnabled()) { // Using normals GBuffer if available
        vec3 nCenter = texture(normalMap, uv).xyz * 2.0 - 1.0;
        vec3 nN = texture(normalMap, uv + vec2(0.0,  texelSize.y)).xyz * 2.0 - 1.0;
        vec3 nS = texture(normalMap, uv + vec2(0.0, -texelSize.y)).xyz * 2.0 - 1.0;
        vec3 nE = texture(normalMap, uv + vec2( texelSize.x, 0.0)).xyz * 2.0 - 1.0;
        vec3 nW = texture(normalMap, uv + vec2(-texelSize.x, 0.0)).xyz * 2.0 - 1.0;
        
        float normalDiff = 4.0 - (dot(nCenter, nN) + dot(nCenter, nS) + dot(nCenter, nE) + dot(nCenter, nW));
        edge = max(edge, smoothstep(0.2, 0.8, normalDiff));
    }
    
    // Create the glowing pulse ring
    float pulseIntensity = 1.0 - smoothstep(0.0, settings.scannerVisionThickness * 10.0, distToPulse);
    
    // Combine edge detection with pulse ring
    // We want the edges to glow brightly when the pulse hits them
    // And a faint scan grid on flat surfaces
    
    // Hexagonal or grid pattern for flat surfaces
    vec2 gridUV = worldPos.xz * 2.0;
    vec2 grid = abs(fract(gridUV - 0.5) - 0.5) / fwidth(gridUV);
    float line = min(grid.x, grid.y);
    float gridPattern = 1.0 - min(line, 1.0);
    
    float highlight = max(edge * 2.0, gridPattern * 0.15) * pulseIntensity;
    
    vec3 scannerGlow = settings.scannerVisionColor.rgb * highlight * 5.0; // High intensity for bloom
    
    // Base darkening as pulse passes over
    float darken = 1.0 - (pulseIntensity * 0.5);
    
    return hdrColor * darken + scannerGlow;
}
