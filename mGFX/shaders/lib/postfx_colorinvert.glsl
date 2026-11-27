// postfx_colorinvert.glsl
// Phase 56.0: Screen Space Color Invert / Negative Film Effect
//
// The input and result are mapped display-linear RGB. The optional display
// recipe temporarily converts to sRGB for inversion; output encoding remains
// the responsibility of the post pipeline.

#if MGFX_POST_COLORINVERT_DISPLAY
float colorInvertEncode(float linear) {
    return linear <= 0.0031308 ? 12.92 * linear : 1.055 * pow(linear, 1.0 / 2.4) - 0.055;
}

float colorInvertDecode(float encoded) {
    return encoded <= 0.04045 ? encoded / 12.92 : pow((encoded + 0.055) / 1.055, 2.4);
}
#endif

float colorInvertFiniteComponent(float component) {
    return isnan(component) || isinf(component) ? 0.0 : component;
}

vec3 applyColorInvert(vec3 color, float strength) {
    if (isnan(strength) || isinf(strength) || strength <= 0.0) return color;
    vec3 original = vec3(colorInvertFiniteComponent(color.x), colorInvertFiniteComponent(color.y),
                         colorInvertFiniteComponent(color.z));
#if MGFX_POST_COLORINVERT_DISPLAY
    vec3 inputColor = clamp(original, vec3(0.0), vec3(1.0));
    vec3 encoded = vec3(colorInvertEncode(inputColor.x), colorInvertEncode(inputColor.y),
                        colorInvertEncode(inputColor.z));
    vec3 negative = vec3(1.0) - encoded;
    vec3 inverted = vec3(colorInvertDecode(negative.x), colorInvertDecode(negative.y),
                         colorInvertDecode(negative.z));
#else
    vec3 inverted = vec3(1.0) - original;
#endif
    return mix(original, inverted, clamp(strength, 0.0, 1.0));
}
