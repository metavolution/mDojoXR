#version 460

// Presentation only. The recursive field stays linear and immutable; palette,
// tone and final SDR encoding are observations of that field, never feedback.
// Canonical order: linear field -> palette -> mix -> gamma -> output encoding.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D feedbackField;
layout(push_constant) uniform Display {
    uint encodeSrgb;
    uint flipY;
    int postMode;
    int paletteLevels;
    float gamma;
    float paletteMix;
    float paletteHue;
    float paletteSpread;
} display;

vec3 rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)),
                d / (q.x + e), q.x);
}

vec3 hsv2rgb(vec3 c) {
    vec3 p = abs(fract(c.xxx + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
    return c.z * mix(vec3(1.0), clamp(p - 1.0, 0.0, 1.0), c.y);
}

vec3 pal(float t, vec3 a, vec3 b, vec3 c, vec3 d) {
    return a + b * cos(6.28318530718 * (c * t + d));
}

float quantize01(float v) {
    int safeLevels = max(2, display.paletteLevels);
    float levels = float(safeLevels - 1);
    return floor(clamp(v, 0.0, 1.0) * levels + 0.5) / levels;
}

vec4 sampleFeedback(vec2 uv) {
    vec4 sampleValue = texture(feedbackField, uv);
    if (any(isnan(sampleValue)) || any(isinf(sampleValue))) return vec4(0.0);
    return sampleValue;
}

vec3 applyPalette1d(vec3 rgb, float alpha) {
    vec3 hsv = rgb2hsv(rgb);
    float qh = quantize01(fract(hsv.x + display.paletteHue + 0.25 * alpha));
    float h0 = 0.60 + display.paletteHue;
    float h1 = h0 + 0.5 * display.paletteSpread;
    float h2 = h0 - 0.5 * display.paletteSpread;
    float levelValue = clamp(0.45 + 0.45 * display.paletteSpread, 0.10, 1.00);
    vec3 c0 = hsv2rgb(vec3(h0, 1.0, 1.0));
    vec3 c1 = hsv2rgb(vec3(h1, 1.0, levelValue));
    vec3 c2 = hsv2rgb(vec3(h2, 1.0, levelValue));

    float t = qh * 3.0;
    int segment = int(floor(t));
    float fraction = fract(t);
    vec3 r0 = c0;
    vec3 r1 = c1;
    if (segment == 1) {
        r0 = c1;
        r1 = c2;
    } else if (segment >= 2) {
        r0 = c2;
        r1 = c0;
    }
    vec3 rampHsv = rgb2hsv(mix(r0, r1, fraction));
    hsv.x = rampHsv.x;
    hsv.y = clamp(hsv.y * (0.60 + 0.80 * display.paletteSpread), 0.0, 1.0);
    return hsv2rgb(hsv);
}

vec3 applyPalette2d(vec3 rgb, float alpha) {
    vec3 hsv = rgb2hsv(rgb);
    float u = quantize01(fract(hsv.x + display.paletteHue));
    float v = quantize01(clamp(hsv.z + 0.35 * alpha, 0.0, 1.0));
    float t = fract(u + 0.35 * v + 0.2 * display.paletteSpread);

    vec3 a = vec3(0.5);
    vec3 b = vec3(0.45 + 0.35 * display.paletteSpread,
                  0.35 + 0.30 * display.paletteSpread,
                  0.45 + 0.25 * display.paletteSpread);
    vec3 c = vec3(1.0, 1.0 + display.paletteSpread,
                  1.0 + 0.5 * display.paletteSpread);
    vec3 d = vec3(0.10 + display.paletteHue, 0.33 + 0.10 * v,
                  0.67 - 0.10 * v);

    vec3 mappedHsv = rgb2hsv(pal(t, a, b, c, d));
    mappedHsv.z = hsv.z;
    mappedHsv.y = clamp(mappedHsv.y * (0.55 + 0.45 * hsv.y), 0.0, 1.0);
    return hsv2rgb(mappedHsv);
}

vec3 applyPalette3d(vec3 rgb, vec2 uv) {
    vec2 invResolution = 1.0 / vec2(textureSize(feedbackField, 0));
    vec3 dx = sampleFeedback(uv + vec2(invResolution.x, 0.0)).rgb;
    vec3 dy = sampleFeedback(uv + vec2(0.0, invResolution.y)).rgb;
    float gradient = length(dx - rgb) + length(dy - rgb);
    float magnitude = length(rgb);
    float phase = atan(rgb.y, rgb.x + 1.0e-6);

    float u = quantize01(fract(phase * 0.15915494 + 0.5 + display.paletteHue));
    float v = quantize01(clamp(gradient * (1.0 + display.paletteSpread * 2.0), 0.0, 1.0));
    float t = fract(u + 0.35 * v);

    vec3 a = vec3(0.5);
    vec3 b = vec3(0.45 + 0.35 * display.paletteSpread,
                  0.35 + 0.30 * display.paletteSpread,
                  0.45 + 0.25 * display.paletteSpread);
    vec3 c = vec3(1.0, 1.0 + display.paletteSpread,
                  1.0 + 0.5 * display.paletteSpread);
    vec3 d = vec3(0.10 + display.paletteHue, 0.33 + 0.10 * v,
                  0.67 - 0.10 * v);

    vec3 mappedHsv = rgb2hsv(pal(t, a, b, c, d));
    mappedHsv.z = clamp(magnitude * (0.8 + 0.4 * display.paletteSpread), 0.0, 1.0);
    mappedHsv.y = clamp(mappedHsv.y + gradient * 2.0, 0.0, 1.0);
    return hsv2rgb(mappedHsv);
}

vec3 applyPalette4d(vec3 rgb, vec2 uv) {
    vec3 hsv = rgb2hsv(rgb);
    vec2 spatial = uv * 2.0 - 1.0;
    float theta = atan(spatial.y, spatial.x + 1.0e-6);
    float radius = length(spatial);
    float logRadius = log(radius + 1.0e-4);

    float t = display.paletteHue;
    float spiralHue = fract(t + (0.5 / 3.14159265359) * theta
                              - 0.5 * display.paletteSpread * logRadius);
    float chromaBreath = 1.0 + 0.3 * sin(10.0 * t + 2.0 * theta);
    float spiralSaturation = clamp(hsv.y * chromaBreath, 0.0, 1.0);
    float lumaShape = 0.15 * sin(5.0 * t - 2.0 * logRadius);
    float spiralValue = clamp(hsv.z + lumaShape, 0.0, 1.0);
    return hsv2rgb(vec3(spiralHue, spiralSaturation, spiralValue));
}

vec3 applyPalette5d(vec3 rgb) {
    float l = 0.4122214708 * rgb.r + 0.5363325363 * rgb.g + 0.0514459929 * rgb.b;
    float m = 0.2119034982 * rgb.r + 0.6806995451 * rgb.g + 0.1073969566 * rgb.b;
    float s = 0.0883024619 * rgb.r + 0.2817188376 * rgb.g + 0.6299787005 * rgb.b;
    l = pow(clamp(l, 0.0, 1.0), 1.0 / 3.0);
    m = pow(clamp(m, 0.0, 1.0), 1.0 / 3.0);
    s = pow(clamp(s, 0.0, 1.0), 1.0 / 3.0);

    float L = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
    float a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    float b = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
    float theta = display.paletteHue * 2.0 * 3.14159265359;
    float cosTheta = cos(theta);
    float sinTheta = sin(theta);
    float chromaScale = 1.0 + display.paletteSpread;
    float rotatedA = (a * cosTheta - b * sinTheta) * chromaScale;
    float rotatedB = (a * sinTheta + b * cosTheta) * chromaScale;

    float ll = L + 0.3963377774 * rotatedA + 0.2158037573 * rotatedB;
    float mm = L - 0.1055613458 * rotatedA - 0.0638541728 * rotatedB;
    float ss = L - 0.0894841775 * rotatedA - 1.2914855480 * rotatedB;
    ll = ll * ll * ll;
    mm = mm * mm * mm;
    ss = ss * ss * ss;
    return clamp(vec3(
         4.0767416621 * ll - 3.3077115913 * mm + 0.2309699292 * ss,
        -1.2684380046 * ll + 2.6097574011 * mm - 0.3413193965 * ss,
        -0.0041960863 * ll - 0.7034186147 * mm + 1.7076147010 * ss),
        0.0, 1.0);
}

vec3 linearToSrgb(vec3 linearColor) {
    return mix(12.92 * linearColor,
               1.055 * pow(linearColor, vec3(1.0 / 2.4)) - 0.055,
               greaterThan(linearColor, vec3(0.0031308)));
}

void main() {
    // Flip sampling coordinates before spatial palettes so all post functions
    // observe the same canonical field orientation as the displayed image.
    vec2 uv = vec2(vUV.x, display.flipY != 0u ? 1.0 - vUV.y : vUV.y);
    vec4 raw = sampleFeedback(uv);
    vec3 color = raw.rgb;
    vec3 mapped = color;

    if (display.postMode == 1) {
        mapped = applyPalette1d(color, raw.a);
    } else if (display.postMode == 2) {
        mapped = applyPalette2d(color, raw.a);
    } else if (display.postMode == 3) {
        mapped = applyPalette3d(color, uv);
    } else if (display.postMode == 4) {
        mapped = applyPalette4d(color, uv);
    } else if (display.postMode == 5) {
        mapped = applyPalette5d(color);
    }

    color = mix(color, mapped, clamp(display.paletteMix, 0.0, 1.0));
    if (abs(display.gamma - 1.0) > 1.0e-6) {
        color = pow(max(color, vec3(0.0)), vec3(display.gamma));
    }

    // A screenshot records this bounded SDR observation, not the original
    // floating-point delivery or a recursive-field checkpoint.
    color = clamp(color, 0.0, 1.0);
    if (display.encodeSrgb != 0u) color = linearToSrgb(color);
    outColor = vec4(color, 1.0);
}
