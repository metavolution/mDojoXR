// shaders/lib/postfx_ssgi.glsl — Screen Space Global Illumination (Phase 13.0)
//
// Computes indirect diffuse bounce light via screen-space ray marching.
// It traces rays in a hemisphere around the fragment's normal, samples the
// scene depth and HDR color buffer upon hit, and accumulates the irradiance.
//
// SCOPE — post.frag-scoped. References:
//   sampler2D hdrColor  (binding 0)
//   sampler2D depthMap  (binding 2)
//   sampler2D normalMap (binding 3)
//   settings.ssgiStrength, settings.ssgiRadius, settings.ssgiMaxSteps (Push constant)
//   view.eyePosWorld, view.viewProjection, view.invViewProjection (ViewBlock)
//
// USAGE — include after postfx_common.glsl:
//   #include "lib/postfx_ssgi.glsl"

#ifndef MGFX_SHADERS_LIB_POSTFX_SSGI_GLSL
#define MGFX_SHADERS_LIB_POSTFX_SSGI_GLSL

// Hash function for random ray directions
float ssgiHash(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

// Cosine-weighted hemisphere sample around Z-axis
vec3 ssgiCosineSampleHemisphere(float u1, float u2) {
    float r = sqrt(u1);
    float theta = 2.0 * 3.14159265359 * u2;
    float x = r * cos(theta);
    float y = r * sin(theta);
    float z = sqrt(max(0.0, 1.0 - u1));
    return vec3(x, y, z);
}

// Generate a random vector in the hemisphere defined by normal `n`
vec3 ssgiGetRayDirection(vec3 n, vec2 uv, int index) {
    vec2 seed = uv + vec2(float(index) * 0.123, float(index) * 0.456) + view.windParams.ww;
    float u1 = ssgiHash(seed);
    float u2 = ssgiHash(seed + vec2(1.23, 4.56));
    
    vec3 localDir = ssgiCosineSampleHemisphere(u1, u2);
    vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, n));
    vec3 bitangent = cross(n, tangent);
    
    return tangent * localDir.x + bitangent * localDir.y + n * localDir.z;
}

vec3 computeSSGI(vec2 uv, float zC) {
    if (settings.ssgiStrength <= 0.0) return vec3(0.0);
    if (zC >= 0.9999) return vec3(0.0); // No SSGI on sky

    vec4 nm = texture(normalMap, uv);
    if (dot(nm.xyz, nm.xyz) < 0.25) return vec3(0.0);
    vec3 normal = normalize(nm.xyz);
    
    vec3 worldPos = reconstructWorldPos(uv, zC);
    
    vec3 indirectDiffuse = vec3(0.0);
    const int kNumRays = 8;
    const int kSteps = 8;
    
    float stepSize = settings.ssgiRadius / float(kSteps);
    
    for (int r = 0; r < kNumRays; ++r) {
        vec3 rayDir = ssgiGetRayDirection(normal, uv, r);
        vec3 marchPos = worldPos + normal * 0.01; // Bias
        
        for (int s = 0; s < kSteps; ++s) {
            marchPos += rayDir * stepSize;
            
            vec4 clipPos = view.viewProjection * vec4(marchPos, 1.0);
            vec2 marchUv = (clipPos.xy / clipPos.w) * 0.5 + 0.5;
            
            if (marchUv.x < 0.0 || marchUv.x > 1.0 || marchUv.y < 0.0 || marchUv.y > 1.0) {
                break; // Off screen
            }
            
            float depthSample = texture(depthMap, marchUv).r;
            float sampleZ = reconstructWorldPos(marchUv, depthSample).z; 
            // Better to compare NDC depth or reconstruct world pos.
            // Using a simple threshold for intersection:
            vec3 hitWorldPos = reconstructWorldPos(marchUv, depthSample);
            float distToHit = length(hitWorldPos - marchPos);
            
            if (distToHit < stepSize * 2.0 && depthSample < (clipPos.z / clipPos.w)) {
                // Hit!
                vec3 hitColor = texture(hdrColor, marchUv).rgb;
                // Avoid self-intersection and high intensity artifacts
                float hitLuma = max(max(hitColor.r, hitColor.g), hitColor.b);
                hitColor = hitColor / (1.0 + hitLuma); 
                indirectDiffuse += hitColor * max(dot(normal, rayDir), 0.0);
                break;
            }
        }
    }
    
    indirectDiffuse *= (2.0 * 3.14159265359) / float(kNumRays);
    return indirectDiffuse * settings.ssgiStrength;
}

#endif // MGFX_SHADERS_LIB_POSTFX_SSGI_GLSL
