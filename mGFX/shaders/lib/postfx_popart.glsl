// Phase 52.0 — Screen Space Pop Art Stylization Effect

vec3 applyPopArt(vec3 color, vec2 uv, float strength) {
    if (strength <= 0.0) return color;
    vec2 pos = step(0.5, uv);
    vec3 popColor = color;
    
    // Base posterization
    popColor = floor(popColor * 6.0) / 6.0;
    
    if (pos.x == 0.0 && pos.y == 0.0) {
        popColor = vec3(popColor.r, popColor.b, popColor.g); // swap G/B
        popColor *= vec3(1.5, 0.8, 0.8);
    } else if (pos.x == 1.0 && pos.y == 0.0) {
        popColor = vec3(1.0 - clamp(popColor.r, 0.0, 1.0), popColor.g, popColor.b); // invert R
        popColor *= vec3(0.8, 1.5, 0.8);
    } else if (pos.x == 0.0 && pos.y == 1.0) {
        popColor = vec3(popColor.r, 1.0 - clamp(popColor.g, 0.0, 1.0), popColor.b); // invert G
        popColor *= vec3(1.2, 0.8, 1.5);
    } else {
        popColor = vec3(popColor.r, popColor.g, 1.0 - clamp(popColor.b, 0.0, 1.0)); // invert B
        popColor *= vec3(1.5, 1.5, 0.5);
    }
    
    // Saturation punch
    float luma = dot(popColor, vec3(0.299, 0.587, 0.114));
    popColor = mix(vec3(luma), popColor, 2.5);
    
    // Hard black borders separating the quadrants
    float edgeX = step(0.498, uv.x) * step(uv.x, 0.502);
    float edgeY = step(0.498, uv.y) * step(uv.y, 0.502);
    float edge = max(edgeX, edgeY);
    popColor = mix(popColor, vec3(0.0), edge);
    
    return mix(color, popColor, strength);
}
