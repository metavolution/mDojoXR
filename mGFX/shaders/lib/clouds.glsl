// shaders/lib/clouds.glsl
// Phase 4.3 — Procedural Volumetric Clouds (Raymarched 3D)
// Upgraded from 2D skydome to true 3D volumetric raymarching.

#ifndef MGFX_SHADERS_LIB_CLOUDS_GLSL
#define MGFX_SHADERS_LIB_CLOUDS_GLSL

// Hash without sine for procedural noise
float hash13(vec3 p3) {
    p3  = fract(p3 * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// 3D value noise
float valueNoise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);

    float n000 = hash13(i);
    float n100 = hash13(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash13(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash13(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash13(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash13(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash13(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash13(i + vec3(1.0, 1.0, 1.0));

    float nx00 = mix(n000, n100, u.x);
    float nx10 = mix(n010, n110, u.x);
    float nx01 = mix(n001, n101, u.x);
    float nx11 = mix(n011, n111, u.x);

    float nxy0 = mix(nx00, nx10, u.y);
    float nxy1 = mix(nx01, nx11, u.y);

    return mix(nxy0, nxy1, u.z);
}

// Fractional Brownian Motion
float fbm(vec3 p) {
    float value = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 4; i++) {
        value += amplitude * valueNoise3D(p);
        p *= 2.0;
        amplitude *= 0.5;
    }
    return value;
}

// Sphere intersection for the atmospheric shell
vec2 raySphereIntersect(vec3 ro, vec3 rd, float radius) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - radius * radius;
    float h = b * b - c;
    if (h < 0.0) return vec2(-1.0);
    h = sqrt(h);
    return vec2(-b - h, -b + h);
}

// Henyey-Greenstein phase function for forward scattering
float henyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    float denom = 1.0 + g2 - 2.0 * g * cosTheta;
    return (1.0 - g2) / (4.0 * 3.14159265 * pow(abs(denom), 1.5));
}

// Sample cloud density at a given 3D position
float sampleCloudDensity(vec3 p, float cloudCoverage, float time) {
    // Cloud layer bounds
    const float innerRadius = 6000000.0 + 1500.0;
    const float outerRadius = 6000000.0 + 4000.0;
    float height = length(p) - innerRadius;
    float heightFraction = clamp(height / (outerRadius - innerRadius), 0.0, 1.0);

    // Height gradient (anvil shape)
    float heightMod = 4.0 * heightFraction * (1.0 - heightFraction);
    
    // Wind animation
    vec3 animatedPos = p + vec3(time * 150.0, 0.0, time * 100.0);
    
    // Low frequency shape noise
    float shapeNoise = fbm(animatedPos * 0.00015);
    
    // Coverage modifier
    float density = shapeNoise - (1.0 - cloudCoverage);
    if (density <= 0.0) return 0.0;
    
    // High frequency detail noise (only evaluated if shape is present)
    float detailNoise = fbm(animatedPos * 0.001);
    density = density - detailNoise * 0.3 * (1.0 - heightFraction);
    
    return max(density * heightMod * 2.0, 0.0);
}

vec3 applyProceduralClouds(vec3 skyColor, vec3 dirWorld, float time, float cloudCoverage, vec3 sunDir) {
    // Fail closed: a non-finite per-view value must never enable the costly
    // raymarch.  Ordered comparison intentionally rejects NaN as well as an
    // ordinary disabled coverage value.
    if (!(cloudCoverage > 0.01)) return skyColor;
    
    // Earth radius + cloud layers
    const float earthRadius = 6000000.0;
    const float innerRadius = earthRadius + 1500.0;
    const float outerRadius = earthRadius + 4000.0;
    
    vec3 ro = vec3(0.0, earthRadius, 0.0);
    vec3 rd = normalize(dirWorld);
    
    // Intersect outer and inner bounds
    vec2 tInner = raySphereIntersect(ro, rd, innerRadius);
    vec2 tOuter = raySphereIntersect(ro, rd, outerRadius);
    
    float tMin = 0.0;
    float tMax = 0.0;
    
    if (rd.y > 0.0) {
        // Looking up
        tMin = tInner.y > 0.0 ? tInner.y : 0.0;
        tMax = tOuter.y;
    } else {
        // Looking down (horizon clipping)
        tMin = tOuter.x > 0.0 ? tOuter.x : 0.0;
        tMax = tInner.x > 0.0 ? tInner.x : tOuter.y;
    }
    
    if (tMax <= 0.0 || tMin >= tMax) return skyColor;
    tMin = max(tMin, 0.0);
    
    // Raymarching parameters
    const int steps = 32;
    const int lightSteps = 4;
    float stepSize = (tMax - tMin) / float(steps);
    
    // Early exit if the ray path is too long (horizon optimization)
    if (stepSize > 300.0) stepSize = 300.0;
    
    float t = tMin;
    vec3 scatteredLight = vec3(0.0);
    float transmittance = 1.0;
    
    // Phase function
    float cosTheta = dot(rd, sunDir);
    float phaseVal = mix(henyeyGreenstein(cosTheta, 0.6), henyeyGreenstein(cosTheta, -0.2), 0.5);
    
    // Lighting parameters
    vec3 sunColor = vec3(1.0, 0.95, 0.9) * 2.0;
    vec3 ambientColor = vec3(0.4, 0.5, 0.6) * 0.3;
    float absorption = 0.01;
    
    // Main raymarch loop
    for (int i = 0; i < steps; i++) {
        vec3 p = ro + rd * t;
        float density = sampleCloudDensity(p, cloudCoverage, time);
        
        if (density > 0.0) {
            float sigmaExtinction = density * absorption;
            float sigmaScattering = sigmaExtinction * 0.8;
            
            // Light raymarching for self-shadowing
            float lightDensity = 0.0;
            float lightStepSize = 150.0;
            float lt = 0.0;
            for (int j = 0; j < lightSteps; j++) {
                vec3 lp = p + sunDir * lt;
                lightDensity += sampleCloudDensity(lp, cloudCoverage, time) * lightStepSize;
                lt += lightStepSize;
            }
            
            // Beer-Lambert attenuation for sunlight hitting this point
            float lightTransmittance = exp(-lightDensity * absorption);
            
            // In-scattered light
            vec3 S = ambientColor + sunColor * lightTransmittance * phaseVal;
            
            // Integrate
            vec3 Sint = (S - S * exp(-sigmaExtinction * stepSize)) / max(sigmaExtinction, 0.0001);
            scatteredLight += transmittance * sigmaScattering * Sint;
            transmittance *= exp(-sigmaExtinction * stepSize);
            
            // Early out if completely opaque
            if (transmittance < 0.01) break;
        }
        
        t += stepSize;
        if (t > tMax) break;
    }
    
    // Blend final result
    return skyColor * transmittance + scatteredLight;
}

#endif // MGFX_SHADERS_LIB_CLOUDS_GLSL
