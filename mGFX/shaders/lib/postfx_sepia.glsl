// Phase 69.0 — Screen Space Sepia Effect

vec3 applySepia(vec3 color, float strength) {
    // Standard sepia coefficients
    vec3 sepiaColor;
    sepiaColor.r = dot(color, vec3(0.393, 0.769, 0.189));
    sepiaColor.g = dot(color, vec3(0.349, 0.686, 0.168));
    sepiaColor.b = dot(color, vec3(0.272, 0.534, 0.131));
    return mix(color, sepiaColor, strength);
}
