// shaders/lib/postfx_stainedglass.glsl — Phase 46.0 Screen Space Stained Glass Stylization
//
// Computes a procedural 2D Voronoi cellular pattern over the screen UVs.
// Re-maps the color of each pixel to the color at the center of its Voronoi cell,
// simulating colored glass panes. Calculates the distance to the cell border
// to overlay dark lines simulating the lead caming of stained glass windows.

#ifndef POSTFX_STAINEDGLASS_GLSL
#define POSTFX_STAINEDGLASS_GLSL

// Standard 2D hash for Voronoi points
vec2 sg_hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(.1031, .1030, .0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

vec3 applyStainedGlass(vec3 linearColor, vec2 uv, sampler2D hdrColorSampler, float cellSize, float edgeThickness, float time) {
    if (cellSize <= 0.0) return linearColor;
    
    // Scale UVs based on aspect ratio to get square cells
    vec2 res = vec2(textureSize(hdrColorSampler, 0));
    float aspect = res.x / res.y;
    vec2 scaledUV = uv * vec2(aspect, 1.0) / cellSize;
    
    // Grid coords
    vec2 i_st = floor(scaledUV);
    vec2 f_st = fract(scaledUV);
    
    float minDist1 = 8.0; // Distance to closest point
    float minDist2 = 8.0; // Distance to 2nd closest point
    vec2 closestCenter = vec2(0.0);
    vec2 closestPointId = vec2(0.0);
    vec2 mr = vec2(0.0);
    
    // First pass: find closest cell center
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 neighbor = vec2(float(x), float(y));
            vec2 point = sg_hash22(i_st + neighbor);
            
            // Optional: slight animation of cell centers
            point = 0.5 + 0.5 * sin(time * 0.5 + 6.2831 * point);
            
            vec2 r = neighbor + point - f_st;
            float d = dot(r, r);
            
            if (d < minDist1) {
                minDist1 = d;
                mr = r;
                closestPointId = i_st + neighbor;
                closestCenter = point;
            }
        }
    }
    
    // Second pass: find distance to cell border (lead caming)
    float minEdgeDist = 8.0;
    for (int y = -2; y <= 2; y++) {
        for (int x = -2; x <= 2; x++) {
            vec2 neighbor = vec2(float(x), float(y));
            vec2 point = sg_hash22(i_st + neighbor);
            point = 0.5 + 0.5 * sin(time * 0.5 + 6.2831 * point);
            
            vec2 r = neighbor + point - f_st;
            
            // Skip the closest point itself
            if (dot(mr - r, mr - r) > 0.00001) {
                // Distance to the line bisecting the two points
                float edgeDist = dot(0.5 * (mr + r), normalize(r - mr));
                minEdgeDist = min(minEdgeDist, edgeDist);
            }
        }
    }
    
    // Calculate the UV coordinate of the cell's center point
    vec2 centerUV = (closestPointId + closestCenter) * cellSize / vec2(aspect, 1.0);
    centerUV = clamp(centerUV, 0.0, 1.0);
    
    // Sample the color at the cell center (the glass pane color)
    vec3 paneColor = texture(hdrColorSampler, centerUV).rgb;
    
    // Create lead caming lines (borders between cells)
    // Smoothstep for anti-aliasing the lines
    float lineDist = minEdgeDist;
    float edgeWidth = max(0.001, edgeThickness);
    float leadFactor = smoothstep(edgeWidth * 0.8, edgeWidth * 1.2, lineDist);
    
    // Optional: add a slight bump/normal map effect based on the distance to edge
    // to make the glass panes look thick and curved
    float glassCurvature = smoothstep(edgeWidth, edgeWidth + 0.2, lineDist);
    paneColor *= mix(0.7, 1.1, glassCurvature); // Darken near edges, brighten in middle
    
    // Add subtle procedural noise inside the glass pane for "frosted" / imperfect look
    vec3 glassNoise = vec3(sg_hash22(closestPointId * 13.37).x) * 0.1 - 0.05;
    paneColor += glassNoise;
    
    // Combine lead lines (black) with pane color
    // We use a dark color for lead instead of pure black to integrate better with HDR/fog
    vec3 leadColor = vec3(0.02, 0.02, 0.02);
    
    return mix(leadColor, paneColor, leadFactor);
}

#endif // POSTFX_STAINEDGLASS_GLSL
