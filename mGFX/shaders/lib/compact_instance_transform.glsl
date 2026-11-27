#ifndef MGFX_COMPACT_INSTANCE_TRANSFORM_GLSL
#define MGFX_COMPACT_INSTANCE_TRANSFORM_GLSL

#include "kinetic_frame.glsl"

// Canonical CompactInstanceData -> model transform.
//
// The main mesh and every compact shadow path call the same function so visual
// geometry and its shadow cannot drift when kinetic deformation evolves.
// Bit 10 preserves legacy compact draws; bit 11 is the typed kinetic feature.
// With neither bit, posRadius is translation plus signed uniform scale.
bool mgfxCompactKineticEnabled(uint featureFlags) {
    return (featureFlags & (1024u | 2048u)) != 0u;
}

mat4 mgfxCompactInstanceModel(
    vec4 posRadius,
    vec4 pbrOverride,
    vec4 velocity,
    uint featureFlags,
    vec4 extraData) {
    float radius = posRadius.w;

    if (mgfxCompactKineticEnabled(featureFlags)) {
        vec3 direction = pbrOverride.xyz;
        if (length(direction) < 0.1) {
            direction = vec3(0.0, 1.0, 0.0);
        }
        direction = normalize(direction);
        vec3 up = direction;

        vec3 linearVelocity = velocity.xyz;
        float velocityLength = length(linearVelocity);
        float stretchY = radius;
        float stretchX = radius;
        float stretchZ = radius;

        float audioBass = extraData.x;
        float audioMid = extraData.y;
        vec3 position = posRadius.xyz;

        // Audio-reactive displacement plus velocity-aligned squash/stretch.
        position += direction * (audioBass * radius * 2.0 + audioMid * radius);
        if (velocityLength > 0.002) {
            up = linearVelocity / velocityLength;
            stretchY = radius + velocityLength * 18.0 + audioBass * 2.0;
            stretchX = max(radius * 0.15, radius / (1.0 + velocityLength * 12.0))
                + audioMid * 0.1;
            stretchZ = stretchX;
        }

        stretchX *= 1.0 + extraData.z * 0.5;
        stretchY *= 1.0 + audioBass * 0.8;
        stretchZ *= 1.0 + extraData.z * 0.5;

        vec3 right, forward;
        kineticInstanceBasis(up, right, forward);

        return mat4(
            vec4(right * stretchX, 0.0),
            vec4(up * stretchY, 0.0),
            vec4(forward * stretchZ, 0.0),
            vec4(position, 1.0));
    }

    return mat4(
        vec4(radius, 0.0, 0.0, 0.0),
        vec4(0.0, radius, 0.0, 0.0),
        vec4(0.0, 0.0, radius, 0.0),
        vec4(posRadius.xyz, 1.0));
}

#endif
