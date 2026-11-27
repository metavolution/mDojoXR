// -----------------------------------------------------------------------------
// [Educational Note] Physically Based & Stylized Lighting
// -----------------------------------------------------------------------------
// This module isolates the lighting and shading equations from the main raymarch
// loop. By decoupling this, we can swap out BRDFs or stylized shading models
// (like cel-shading or audio-reactive emission) without touching the core
// ray intersection logic.
// -----------------------------------------------------------------------------

#ifndef LIGHTING_GLSL
#define LIGHTING_GLSL

// Calculate normal from SDF gradient using tetrahedral sampling
vec3 calcNormal(vec3 p) {
    const float h = 0.0001;
    const vec2 k = vec2(1, -1);
    return normalize(k.xyy * map(p + k.xyy * h).d +
                     k.yyx * map(p + k.yyx * h).d +
                     k.yxy * map(p + k.yxy * h).d +
                     k.xxx * map(p + k.xxx * h).d);
}

// Calculate raymarched soft shadows
float calcSoftShadow(vec3 ro, vec3 rd, float mint, float tmax, float k) {
    float res = 1.0;
    float t = mint;
    float ph = 1e20; // previous height
    for(int i=0; i<32; i++) {
        float h = map(ro + rd*t).d;
        if( h<0.001 ) return 0.0;
        float y = h*h/(2.0*ph);
        float d = sqrt(h*h-y*y);
        res = min( res, k*d/max(0.0,t-y) );
        ph = h;
        t += h;
        if( t>tmax ) break;
    }
    return clamp(res, 0.0, 1.0);
}

// Calculate ambient occlusion using multiple taps along the normal
float calcAO(vec3 pos, vec3 nor) {
    float occ = 0.0;
    float sca = 1.0;
    for(int i=0; i<5; i++) {
        float h = 0.01 + 0.12 * float(i)/4.0;
        float d = map(pos + h*nor).d;
        occ += (h-d)*sca;
        sca *= 0.95;
    }
    return clamp(1.0 - 3.0*occ, 0.0, 1.0);
}

// Screen-space normal-derivative variance (Toksvig / Kaplanyan & Antonov)
// for suppressing subpixel specular sparkle on high-curvature SDF manifolds.
float normalDerivativeVariance(vec3 n) {
    vec3 dx = dFdxFine(n);
    vec3 dy = dFdyFine(n);
    if (any(isnan(dx)) || any(isinf(dx)) || any(isnan(dy)) || any(isinf(dy))) {
        return 0.0;
    }
    return clamp(0.5 * (dot(dx, dx) + dot(dy, dy)), 0.0, 0.5);
}

float roughnessWithNormalAA(float baseRoughness, vec3 n) {
    float r = clamp(baseRoughness, 0.04, 1.0);
    float a = r * r;
    float a2 = min(a * a + normalDerivativeVariance(n), 1.0);
    return clamp(sqrt(sqrt(a2)), r, 1.0);
}

float roughnessWithNormalAA(vec3 n, float baseRoughness) {
    return roughnessWithNormalAA(baseRoughness, n);
}

// Evaluate Blinn-Phong lighting with normal-variance Specular AA & Audio-Reactive Emission
vec3 evaluateLighting(vec3 hitPos, vec3 normal, vec3 albedoColor, vec3 viewPos, vec4 sunDirParam, vec4 audioSpectrum) {
    vec3 lightDir = normalize(sunDirParam.xyz);
    vec3 viewDir = normalize(viewPos - hitPos);
    vec3 halfDir = normalize(lightDir + viewDir);
    
    float dif = clamp(dot(normal, lightDir), 0.0, 1.0);
    float ao = calcAO(hitPos, normal);
    float shadow = calcSoftShadow(hitPos, lightDir, 0.02, 20.0, 16.0);
    
    // Base roughness 0.35 corresponds to Blinn-Phong exponent ~32 on flat surfaces,
    // automatically broadening on high-curvature subpixel SDF ridges.
    float filteredRoughness = roughnessWithNormalAA(0.35, normal);
    float a2 = max(filteredRoughness * filteredRoughness, 0.02);
    float specExp = clamp(2.0 / max(a2 * a2, 1.0e-4) - 2.0, 4.0, 32.0);
    float specNorm = (specExp + 2.0) / 34.0;
    float spec = pow(clamp(dot(normal, halfDir), 0.0, 1.0), specExp) * specNorm;
    
    vec3 ambient = vec3(0.02, 0.03, 0.05) * ao;
    vec3 diffuse = albedoColor * dif * shadow * sunDirParam.w; // w is intensity
    vec3 specular = vec3(0.5) * spec * dif * shadow;
    
    // High-saturation/audio-driven colors emit light based on Audio Treble (Z)
    float luma = dot(albedoColor, vec3(0.299, 0.587, 0.114));
    vec3 emission = albedoColor * max(0.0, luma - 0.4) * 4.0 * audioSpectrum.z;
    
    return ambient + diffuse + specular + emission;
}

#endif // LIGHTING_GLSL
