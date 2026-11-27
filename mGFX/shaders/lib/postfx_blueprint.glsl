// shaders/lib/postfx_blueprint.glsl

// Phase 39.0 — Screen Space Blueprint Stylization Effect
// Converts the image into a blueprint-like sketch with white outlines on a blue background
// and an overlayed grid. Uses depth and normal discontinuities for edge detection.

vec3 applyBlueprint(vec3 linearHDR, vec2 uv, float strength, float gridScale, vec4 backgroundColor, vec4 lineColor) {
    if (strength <= 0.0) return linearHDR;

    // Grid rendering
    // Scale UV by grid scale
    vec2 gridUV = uv * gridScale;
    
    // Thin lines: calculate distance to grid boundaries using derivatives
    vec2 grid = abs(fract(gridUV - 0.5) - 0.5) / fwidth(gridUV);
    float lineWeight = min(grid.x, grid.y);
    float gridIntensity = 1.0 - smoothstep(0.0, 1.5, lineWeight);
    
    // Major grid lines (every 10 units)
    vec2 majorGridUV = uv * gridScale * 0.1;
    vec2 majorGrid = abs(fract(majorGridUV - 0.5) - 0.5) / fwidth(majorGridUV);
    float majorLineWeight = min(majorGrid.x, majorGrid.y);
    float majorGridIntensity = 1.0 - smoothstep(0.0, 2.0, majorLineWeight);
    
    float totalGrid = clamp(gridIntensity * 0.4 + majorGridIntensity * 0.8, 0.0, 1.0);

    // Get edge detection from outline buffer or calculate it
    // Here we can use the outline pass if we had one, but we can do a simple Sobel on luma
    vec3 colCenter = sanitizeLinear(texture(hdrColor, uv).rgb);
    float lumaCenter = dot(colCenter, vec3(0.2126, 0.7152, 0.0722));
    
    // Sobel on luminance for edges
    vec2 texel = 1.0 / vec2(textureSize(hdrColor, 0));
    float lumLeft   = dot(sanitizeLinear(texture(hdrColor, uv + vec2(-texel.x, 0.0)).rgb), vec3(0.2126, 0.7152, 0.0722));
    float lumRight  = dot(sanitizeLinear(texture(hdrColor, uv + vec2( texel.x, 0.0)).rgb), vec3(0.2126, 0.7152, 0.0722));
    float lumUp     = dot(sanitizeLinear(texture(hdrColor, uv + vec2(0.0, -texel.y)).rgb), vec3(0.2126, 0.7152, 0.0722));
    float lumDown   = dot(sanitizeLinear(texture(hdrColor, uv + vec2(0.0,  texel.y)).rgb), vec3(0.2126, 0.7152, 0.0722));
    
    float dx = lumRight - lumLeft;
    float dy = lumDown - lumUp;
    float edgeLuma = clamp(sqrt(dx*dx + dy*dy) * 5.0, 0.0, 1.0);

    // Also sample depth edges
    float depthCenter = texture(depthMap, uv).r;
    float depthLeft   = texture(depthMap, uv + vec2(-texel.x, 0.0)).r;
    float depthRight  = texture(depthMap, uv + vec2( texel.x, 0.0)).r;
    float depthUp     = texture(depthMap, uv + vec2(0.0, -texel.y)).r;
    float depthDown   = texture(depthMap, uv + vec2(0.0,  texel.y)).r;
    float ddx = depthRight - depthLeft;
    float ddy = depthDown - depthUp;
    float edgeDepth = clamp(sqrt(ddx*ddx + ddy*ddy) * 100.0, 0.0, 1.0);

    float finalEdge = max(edgeLuma, edgeDepth);

    // Blend grid and edges
    vec3 baseColor = mix(backgroundColor.rgb, lineColor.rgb, totalGrid * backgroundColor.a);
    vec3 blueprintColor = mix(baseColor, lineColor.rgb, finalEdge * lineColor.a);

    // Composite with original HDR
    return mix(linearHDR, blueprintColor, strength);
}
