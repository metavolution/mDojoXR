// -----------------------------------------------------------------------------
// [Educational Note] Participating Media (Volumetrics)
// -----------------------------------------------------------------------------
// This module encapsulates light scattering and extinction in a participating
// medium. By keeping this logic separate, we can easily inject fluid density
// data or analytical fog models without complicating the surface shader.
// -----------------------------------------------------------------------------

#ifndef VOLUMETRICS_GLSL
#define VOLUMETRICS_GLSL

// Henyey-Greenstein Phase Function for forward scattering
float phaseHenyeyGreenstein(float cosTheta, float g) {
    return 0.079577 * (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * cosTheta, 1.5);
}

// Compute the volumetric scattering and transmittance over a single ray step
void integrateVolumeStep(
    vec3 p, 
    vec3 lightDir, 
    vec3 lightColor, 
    float stepSize, 
    float density, 
    float phaseMie, 
    inout vec3 volumetricScattering, 
    inout float transmittance
) {
    if (density > 0.005) {
        // Cheap volumetric shadow for the ray step
        float shadow = calcSoftShadow(p, lightDir, 0.05, 8.0, 4.0);
        
        vec3 S = lightColor * shadow * phaseMie * density;
        volumetricScattering += transmittance * S * stepSize;
        transmittance *= exp(-density * stepSize * 2.5);
    }
}

// Evaluate the procedural skybox with volumetric scattering applied
vec3 evaluateSkybox(vec3 rayDir, vec3 lightDir, vec3 lightColor, float transmittance, vec3 volumetricScattering) {
    vec3 skyColor = mix(vec3(0.02, 0.04, 0.08), vec3(0.1, 0.3, 0.6), clamp(rayDir.y * 0.5 + 0.5, 0.0, 1.0));
    
    // Add sun disk
    float sunDot = clamp(dot(rayDir, lightDir), 0.0, 1.0);
    skyColor += lightColor * pow(sunDot, 1500.0) * 100.0;
    skyColor += lightColor * pow(sunDot, 100.0) * 2.0;
    
    return skyColor * transmittance + volumetricScattering;
}

#endif // VOLUMETRICS_GLSL
