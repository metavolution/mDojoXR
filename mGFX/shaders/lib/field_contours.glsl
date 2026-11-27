// Screen-filtered isolines of the published field's linear luminance.
// pixelWidth is supplied explicitly so the scalar math has a device-free oracle.
#ifndef MGFX_SHADERS_LIB_FIELD_CONTOURS_GLSL
#define MGFX_SHADERS_LIB_FIELD_CONTOURS_GLSL

// Diagnostic sign is L-0.5, not height or a claim of negative physical energy.
// A wide pixel footprint fades contrast to neutral rather than amplifying it.
float fieldSignedLuminanceCoordinate(float value, float pixelWidth) {
    if (isnan(value) || isinf(value) || isnan(pixelWidth) || isinf(pixelWidth)
        || pixelWidth < 0.0) return 0.0;
    return clamp((value - 0.5) / (0.5 + pixelWidth), -1.0, 1.0);
}

float fieldContourCoverage(float value, float density, float pixelWidth) {
    if (isnan(value) || isinf(value) || isnan(density) || isinf(density)
        || isnan(pixelWidth) || isinf(pixelWidth)
        || density <= 0.0 || pixelWidth <= 1.0e-8) return 0.0;
    density = min(density, 64.0);
    float cells = value * density;
    if (isnan(cells) || isinf(cells)) return 0.0;
    float cellsPerPixel = pixelWidth * density;
    // Fade unresolved detail instead of drawing a moire pattern at minification.
    if (cellsPerPixel >= 0.75) return 0.0;
    float distanceToLevel = abs(fract(cells + 0.5) - 0.5);
    float width = max(cellsPerPixel, 1.0e-6);
    float line = 1.0 - smoothstep(0.35 * width, 1.25 * width, distanceToLevel);
    return line * (1.0 - smoothstep(0.35, 0.75, cellsPerPixel));
}

// Every fourth level is major: density/4 has precisely those same level centers.
// Filter both frequencies independently so coarse structure survives when minor
// detail becomes subpixel. A larger major footprint widens only its screen ink.
float fieldHierarchicalContourCoverage(float value, float density, float pixelWidth) {
    if (isnan(density) || isinf(density) || density <= 0.0) return 0.0;
    density = min(density, 64.0);
    float minor = 0.35 * fieldContourCoverage(value, density, pixelWidth);
    float major = fieldContourCoverage(value, density * 0.25, pixelWidth * 1.5);
    return max(minor, major);
}

#endif
