// shaders/lib/postfx_outline.glsl
// Phase 4.4 — Screen Space Stylized Outlines
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_OUTLINE_GLSL
#define MGFX_SHADERS_LIB_POSTFX_OUTLINE_GLSL

vec3 applyStylizedOutlines(vec3 centerColor, vec2 uv, float centerDepth) {
    if (settings.outlineStrength <= 0.0) return centerColor;

    // Early out if we're hitting the sky
    if (centerDepth >= 0.99999) return centerColor;

    vec2 texelSize = 1.0 / vec2(textureSize(depthMap, 0));
    vec2 offset = texelSize * settings.outlineThickness;

    // Depth Roberts Cross
    float d1 = texture(depthMap, uv + vec2(-offset.x, -offset.y)).r;
    float d2 = texture(depthMap, uv + vec2( offset.x,  offset.y)).r;
    float d3 = texture(depthMap, uv + vec2(-offset.x,  offset.y)).r;
    float d4 = texture(depthMap, uv + vec2( offset.x, -offset.y)).r;

    // Linearize depth for more consistent thresholds
    // Using view projection values directly is hard without Near/Far,
    // so we just rely on standard depth difference scaled up
    float depthDiff1 = d1 - d2;
    float depthDiff2 = d3 - d4;
    float edgeDepth = sqrt(depthDiff1 * depthDiff1 + depthDiff2 * depthDiff2) * 100.0;
    
    // Normal Roberts Cross
    // Normal map contains view-space or world-space normals
    vec3 n1 = texture(normalMap, uv + vec2(-offset.x, -offset.y)).rgb;
    vec3 n2 = texture(normalMap, uv + vec2( offset.x,  offset.y)).rgb;
    vec3 n3 = texture(normalMap, uv + vec2(-offset.x,  offset.y)).rgb;
    vec3 n4 = texture(normalMap, uv + vec2( offset.x, -offset.y)).rgb;

    vec3 normalDiff1 = n1 - n2;
    vec3 normalDiff2 = n3 - n4;
    float edgeNormal = sqrt(dot(normalDiff1, normalDiff1) + dot(normalDiff2, normalDiff2));

    // Combine edges
    float edge = 0.0;
    if (edgeDepth > settings.outlineDepthThreshold || edgeNormal > settings.outlineNormalThreshold) {
        edge = 1.0;
    }

    // Smoothstep for slightly softer edges
    float edgeFactor = smoothstep(0.5, 1.0, edge) * settings.outlineStrength;
    
    // Mix the outline color based on the edge factor
    // outlineColor.a can act as opacity for the line
    return mix(centerColor, settings.outlineColor.rgb, edgeFactor * settings.outlineColor.a);
}

#endif // MGFX_SHADERS_LIB_POSTFX_OUTLINE_GLSL
