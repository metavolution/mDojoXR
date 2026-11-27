// shaders/lib/postfx_harmonicfield.glsl
// Phase 74.0 — Harmonic Logarithmic Field / procedural ray-marched tunnel.
//
// Inspired by compact "tweet GLSL" field renderers, but expanded into a
// bounded, readable module.  The mathematical shape is built from three
// ingredients:
//
//   1. march a ray through a logarithmic radial coordinate,
//   2. bend that coordinate by cylindrical angle + time,
//   3. sum dyadic sine/cosine harmonics to obtain a dense scalar field.
//
// The result is an HDR-linear colour signal.  It intentionally does not sample
// the scene texture: callers blend it with the existing linear scene before
// tonemapping.  This keeps the module usable as either a subtle overlay or a
// complete procedural visual field.

#ifndef MGFX_SHADERS_LIB_POSTFX_HARMONICFIELD_GLSL
#define MGFX_SHADERS_LIB_POSTFX_HARMONICFIELD_GLSL

const int kHarmonicFieldRaySteps = 56;
const int kHarmonicFieldOctaves  = 8;

// HSV conversion written locally so this module has no include-order
// dependency.  Saturation is intentionally allowed outside [0,1]: the source
// idiom uses negative saturation as an extrapolating colour transform.
vec3 harmonicFieldHsv(float hue, float saturation, float value) {
    vec3 phase = abs(fract(hue + vec3(0.0, 2.0, 1.0) / 3.0) * 6.0 - 3.0);
    vec3 rgb = clamp(phase - 1.0, 0.0, 1.0);
    return mix(vec3(1.0), rgb, saturation) * value;
}

float harmonicFieldDensity(vec3 p, float radius, float animatedTime) {
    float safeRadius = max(radius, 1e-4);

    // Log-radius, vertical shell distance and cylindrical phase form a compact
    // coordinate system with scale repetition and rotational motion.
    vec3 warped = vec3(
        log2(safeRadius) - animatedTime * 1.5,
        -p.z / safeRadius - 1.3 + safeRadius,
        atan(p.x, p.y) - animatedTime * 0.25
    ) - 0.5;

    float density = warped.y;
    float frequency = 2.0;
    for (int octave = 0; octave < kHarmonicFieldOctaves; ++octave) {
        density += abs(dot(sin(warped.zyy * frequency),
                           cos(warped * frequency + safeRadius)))
                   * (0.9 / frequency);
        frequency *= 2.0;
    }
    return density;
}

vec3 renderHarmonicField(vec2 fragCoord,
                         vec2 resolution,
                         float time,
                         float scale,
                         float speed) {
    vec2 safeResolution = max(resolution, vec2(1.0));
    float fieldScale = max(scale, 0.05);
    float animatedTime = time * speed;

    // Aspect-correct screen ray.  scale=2.5 matches the characteristic field
    // of view of the compact source expression.
    vec2 centered = (fragCoord - 0.5 * safeResolution) / safeResolution.y;
    vec3 ray = vec3(centered * fieldScale, 1.0);
    vec3 position = vec3(0.0, 0.0, -1.0);

    float radius = 1.0;
    float density = 0.0;
    vec3 accumulated = vec3(0.0);

    for (int stepIndex = 0; stepIndex < kHarmonicFieldRaySteps; ++stepIndex) {
        // The field itself provides a conservative-ish forward step.  A small
        // floor guarantees progress through flat/negative-density regions.
        float stepLength = clamp(max(density, 0.01) * max(radius, 1e-3) * 0.2,
                                 0.002, 2.0);
        position += ray * stepLength;

        radius = max(length(position), 1e-4);
        density = harmonicFieldDensity(position, radius, animatedTime);

        // Preserve the source's cyan/blue hue and signed-saturation character,
        // but attenuate each contribution so the accumulated value remains a
        // useful HDR signal rather than immediately saturating the tonemapper.
        float value = min(max(density, 0.0) / 7.0, 8.0);
        float signedSaturation = clamp(-density, -4.0, 1.0);
        vec3 sampleColor = harmonicFieldHsv(0.57, signedSaturation, value);
        accumulated += max(sampleColor, vec3(0.0)) * 0.035;

        // Once the logarithmic march has escaped far from the useful domain,
        // additional iterations add cost but almost no visible structure.
        if (radius > 64.0) {
            break;
        }
    }

    return accumulated;
}

vec3 applyHarmonicField(vec3 sceneLinear,
                        vec2 fragCoord,
                        vec2 resolution,
                        float time,
                        float strength,
                        float scale,
                        float speed) {
    float mixAmount = clamp(strength, 0.0, 1.0);
    if (mixAmount <= 0.0) {
        return sceneLinear;
    }

    vec3 field = renderHarmonicField(fragCoord, resolution, time, scale, speed);
    return mix(sceneLinear, field, mixAmount);
}

#endif
