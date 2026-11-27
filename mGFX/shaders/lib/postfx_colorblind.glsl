// Heuristic color-vision previews for comparison; these matrices are not a
// clinical model or a claim about any individual's color perception.

// Matrices for simulating color vision deficiency.
// The same authored coefficients are used in either linear or display RGB.
// Since GLSL matrices are column-major, these are written column by column.

// Protanopia (Red-blindness)
const mat3 CVD_PROTANOPIA = mat3(
    0.56667, 0.55833, 0.00000,  // col 0
    0.43333, 0.44167, 0.24167,  // col 1
    0.00000, 0.00000, 0.75833   // col 2
);

// Deuteranopia (Green-blindness)
const mat3 CVD_DEUTERANOPIA = mat3(
    0.62500, 0.70000, 0.00000,  // col 0
    0.37500, 0.30000, 0.30000,  // col 1
    0.00000, 0.00000, 0.70000   // col 2
);

// Tritanopia (Blue-blindness)
const mat3 CVD_TRITANOPIA = mat3(
    0.95000, 0.00000, 0.00000,  // col 0
    0.05000, 0.43333, 0.47500,  // col 1
    0.00000, 0.56667, 0.52500   // col 2
);

// Encode/decode only for the display-RGB recipe; final output encoding remains
// owned by the post pipeline. These functions expect finite values in [0,1].
#if MGFX_POST_COLORVISION_DISPLAY
float colorVisionEncode(float linear) {
    return linear <= 0.0031308 ? 12.92 * linear : 1.055 * pow(linear, 1.0 / 2.4) - 0.055;
}

float colorVisionDecode(float encoded) {
    return encoded <= 0.04045 ? encoded / 12.92 : pow((encoded + 0.055) / 1.055, 2.4);
}
#endif

float colorVisionFiniteComponent(float component) {
    return isnan(component) || isinf(component) ? 0.0 : component;
}

// type: 0 = None, 1 = Protanopia, 2 = Deuteranopia, 3 = Tritanopia.
// Preserve exact identity for disabled/invalid requests. On the normal mapped
// linear input, the linear recipe is the original matrix operation.
vec3 applyColorBlindness(vec3 color, int type, float strength) {
    if (type < 1 || type > 3 || isnan(strength) || isinf(strength) || strength <= 0.0)
        return color;
    vec3 original = vec3(colorVisionFiniteComponent(color.x), colorVisionFiniteComponent(color.y),
                         colorVisionFiniteComponent(color.z));
    vec3 inputColor = original;
#if MGFX_POST_COLORVISION_DISPLAY
    inputColor = clamp(inputColor, vec3(0.0), vec3(1.0));
    inputColor = vec3(colorVisionEncode(inputColor.x), colorVisionEncode(inputColor.y),
                      colorVisionEncode(inputColor.z));
#endif
    vec3 simulated;
    if (type == 1) {
        simulated = CVD_PROTANOPIA * inputColor;
    } else if (type == 2) {
        simulated = CVD_DEUTERANOPIA * inputColor;
    } else {
        simulated = CVD_TRITANOPIA * inputColor;
    }
#if MGFX_POST_COLORVISION_DISPLAY
    simulated = clamp(simulated, vec3(0.0), vec3(1.0));
    simulated = vec3(colorVisionDecode(simulated.x), colorVisionDecode(simulated.y),
                     colorVisionDecode(simulated.z));
#endif
    return mix(original, simulated, clamp(strength, 0.0, 1.0));
}
