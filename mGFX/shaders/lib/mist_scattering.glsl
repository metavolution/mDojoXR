#ifndef MGFX_MIST_SCATTERING_GLSL
#define MGFX_MIST_SCATTERING_GLSL

float hgPhase(float cosine, float g) {
    float denominator = max(1.0e-4, 1.0 + g * g - 2.0 * g * cosine);
    return 0.07957747 * (1.0 - g * g) / pow(denominator, 1.5);
}

// Geometric-optics primary-rainbow approximation. The peaks are the six-band
// counterpart of the OpenCL/CPU reference; finite width varies with droplet
// radius variance so a real mist does not produce infinitely thin colour lines.
vec3 primaryRainbowRadiance(float angle, float meanRadius, float radiusVariance,
                            float widthBase, float varianceWidth, float intensity,
                            vec3 velocity, float velocityWidthScale) {
    // The interactive off setting needs no width, velocity or six-band work.
    // Keep the enabled path and its sample-dependent broadening unchanged.
    if (intensity == 0.0) return vec3(0.0);
    // CPU reference's 256-sample deviation minimum, with its Cauchy water
    // indices at 450, 480, 510, 550, 590 and 650 nm, respectively.
    const float angles[6] = float[](0.724769498, 0.729282734, 0.733046777,
                                     0.737152531, 0.740461707, 0.744351484);
    const vec3 rgb[6] = vec3[](vec3(0.20, 0.05, 1.00), vec3(0.00, 0.42, 1.00),
                                vec3(0.00, 1.00, 0.42), vec3(0.34, 1.00, 0.00),
                                vec3(1.00, 0.62, 0.00), vec3(1.00, 0.05, 0.00));
    float coefficientOfVariation = sqrt(max(radiusVariance, 0.0)) / max(meanRadius, 1.0e-6);
    float velocitySpeed = length(velocity);
    float width = max(0.001, widthBase + coefficientOfVariation * varianceWidth + velocitySpeed * velocityWidthScale);
    vec3 result = vec3(0.0);
    for (int band = 0; band < 6; ++band) {
        float normalized = (angle - angles[band]) / width;
        result += rgb[band] * exp(-0.5 * normalized * normalized);
    }
    return result * intensity;
}

#endif
