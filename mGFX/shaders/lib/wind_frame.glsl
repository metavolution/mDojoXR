// Presentation-only wind displacement and its rest-local derivative.
// No bindings or clocks: callers supply the selected frame's wind and phase.
#ifndef MGFX_SHADERS_LIB_WIND_FRAME_GLSL
#define MGFX_SHADERS_LIB_WIND_FRAME_GLSL

struct WindFrameSample {
    vec3 position;
    mat3 linearModel;
};

WindFrameSample sampleWindFrame(vec3 worldPosition, float localY,
                                mat3 linearModel, vec3 windVec, float time,
                                bool gusts, float gustStrength, bool transportFrame) {
    WindFrameSample result;
    result.position = worldPosition;
    result.linearModel = linearModel;
    float speed = length(windVec);
    // Same admission as the original speed > threshold block, including NaN.
    if (!(speed > 0.001)) return result;

    vec3 dir = windVec / speed;
    float pivot = max(localY, 0.0);
    float phase = worldPosition.x * 0.5 + worldPosition.z * 0.5 + time * speed;
    float sinPhase = sin(phase);
    float cosVerticalPhase = cos(phase * 2.5);
    float gustAmp = 1.0;
    float gustLean = 0.0;
    vec3 gradGust = vec3(0.0);
    if (gusts) {
        float gx = dir.x;
        float gz = dir.z;
        float gl = sqrt(gx * gx + gz * gz);
        if (gl > 1.0e-4) {
            gx /= gl;
            gz /= gl;
        } else {
            gx = 1.0;
            gz = 0.0;
        }
        float along = worldPosition.x * gx + worldPosition.z * gz;
        float across = worldPosition.x * -gz + worldPosition.z * gx;
        float meander = 0.045 * across + 0.07 * time;
        float theta = 0.16 * along - 0.6 * speed * time + 0.9 * sin(meander);
        float breakup = 0.031 * across - 0.05 * time;
        float crest = sin(theta);
        float g = 0.5 + 0.5 * crest;
        float breakupWeight = 0.6 + 0.4 * sin(breakup);
        if (transportFrame) {
            vec3 gradAcross = vec3(-gz, 0.0, gx);
            vec3 gradTheta = 0.16 * vec3(gx, 0.0, gz)
                           + (0.9 * 0.045 * cos(meander)) * gradAcross;
            // g^3 * breakupWeight, differentiated before overwriting g.
            gradGust = (1.5 * g * g * cos(theta) * breakupWeight) * gradTheta
                     + (g * g * g * 0.4 * 0.031 * cos(breakup)) * gradAcross;
        }
        g = g * g * g * breakupWeight;
        float fullGustAmp = 0.55 + 1.7 * g;
        gustAmp = gustStrength >= 1.0 ? fullGustAmp : mix(1.0, fullGustAmp, gustStrength);
        gustLean = (0.09 * g) * gustStrength;
        gradGust *= gustStrength;
    }

    // Preserve the existing mesh/compact/shadow/ForestOpusWind displacement.
    float sway = sinPhase * 0.1 * pivot * speed * gustAmp;
    result.position += dir * (sway + gustLean * pivot * speed);
    result.position.y += cosVerticalPhase * 0.02 * pivot * speed;
    if (!transportFrame) return result;

    vec3 gradPhase = vec3(0.5, 0.0, 0.5);
    vec3 gradHorizontal = (0.1 * pivot * speed * gustAmp * cos(phase)) * gradPhase
                       + (pivot * speed * (0.1 * sinPhase * 1.7 + 0.09)) * gradGust;
    vec3 gradVertical = (-0.05 * pivot * speed * sin(phase * 2.5)) * gradPhase;
    float horizontalPerPivot = speed * (0.1 * sinPhase * gustAmp + gustLean);
    float verticalPerPivot = 0.02 * speed * cosVerticalPhase;

    // F(q) = M*q + offset(M*q, max(q.y,0)). Chain both dependencies.
    // At q.y==0 choose the inactive-side derivative of max, matching q.y<0.
    for (int axis = 0; axis < 3; ++axis) {
        float pivotDerivative = (axis == 1 && localY > 0.0) ? 1.0 : 0.0;
        float dh = dot(gradHorizontal, linearModel[axis])
                 + horizontalPerPivot * pivotDerivative;
        float dv = dot(gradVertical, linearModel[axis])
                 + verticalPerPivot * pivotDerivative;
        vec3 column = linearModel[axis] + dh * dir;
        column.y += dv;
        result.linearModel[axis] = column;
    }
    return result;
}

#endif
