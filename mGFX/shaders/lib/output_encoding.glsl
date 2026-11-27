#ifndef MGFX_OUTPUT_ENCODING_GLSL
#define MGFX_OUTPUT_ENCODING_GLSL

// The post stack produces a display-linear value. An sRGB attachment encodes
// it in hardware; an admitted UNORM presentation target needs this same
// transfer in the shader. The caller supplies a specialization constant, so
// the hardware-encoded path has no extra transfer-function work.
vec3 encodePostOutput(vec3 color, bool softwareSrgbEncode) {
    color = clamp(color, vec3(0.0), vec3(1.0));
    if (!softwareSrgbEncode) return color;
    vec3 low = color * 12.92;
    vec3 high = 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055;
    return mix(low, high, greaterThan(color, vec3(0.0031308)));
}

#endif
