#version 450

layout(location = 0) in vec3 inWorldPos;

layout(location = 0) out vec4 outColor;

// Note: set 1 binding 0 in mGFX is typically sampler2D, but we override it here. 
// A proper pipeline layout must be built in C++ to match this!
layout(set = 1, binding = 0) uniform sampler3D volumeTex;

layout(set = 0, binding = 2, std140) uniform ViewBlock {
    mat4 viewProjection;
    mat4 lightSpaceMatrices[3];
    mat4 shadowLightMatrices[4];
    vec4 cascadeSplits;
    vec4 eyePosWorld;
    vec4 shadowAtlasParams;
    mat4 invViewProjection;
    vec4 volParams;
    vec4 volTint;
    vec4 sunDirParam;
} view;

layout(push_constant) uniform PushConstants {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;
    uint shadowMatrixSpace;
    uint featureFlags;
} push;

vec2 intersectAABB(vec3 rayOrigin, vec3 rayDir, vec3 boxMin, vec3 boxMax) {
    vec3 tMin = (boxMin - rayOrigin) / rayDir;
    vec3 tMax = (boxMax - rayOrigin) / rayDir;
    vec3 t1 = min(tMin, tMax);
    vec3 t2 = max(tMin, tMax);
    float tNear = max(max(t1.x, t1.y), t1.z);
    float tFar = min(min(t2.x, t2.y), t2.z);
    return vec2(tNear, tFar);
}

void main() {
    vec3 rayOrigin = view.eyePosWorld.xyz;
    vec3 rayDir = normalize(inWorldPos - rayOrigin);

    mat4 invModelMatrix = inverse(push.modelMatrix);
    vec3 localRayOrigin = (invModelMatrix * vec4(rayOrigin, 1.0)).xyz;
    vec3 localRayDir = normalize((invModelMatrix * vec4(rayDir, 0.0)).xyz);

    vec3 boxMin = vec3(-1.0);
    vec3 boxMax = vec3(1.0);

    vec2 hit = intersectAABB(localRayOrigin, localRayDir, boxMin, boxMax);
    
    if (hit.x > hit.y || hit.y < 0.0) {
        discard;
    }

    hit.x = max(hit.x, 0.0);
    
    vec3 pos = localRayOrigin + localRayDir * hit.x;
    float t = hit.x;
    
    vec4 accumColor = vec4(0.0);
    float transmittance = 1.0;
    
    int maxSteps = 128;
    float stepDist = 0.02;
    ivec3 physSize = textureSize(volumeTex, 0);

    for (int i = 0; i < maxSteps; i++) {
        if (t >= hit.y || transmittance < 0.01) break;
        
        vec3 uvw = (pos - boxMin) / (boxMax - boxMin);
        
        // Calculate logical texel indices to avoid blending data and velocity
        vec3 logicalCoords = uvw * vec3(physSize.x * 0.5, physSize.y, physSize.z);
        ivec3 texel = clamp(ivec3(logicalCoords), ivec3(0), ivec3(physSize.x / 2 - 1, physSize.y - 1, physSize.z - 1));
        
        vec4 waterMoments = texelFetch(volumeTex, ivec3(texel.x * 2, texel.y, texel.z), 0);
        vec4 velocity = texelFetch(volumeTex, ivec3(texel.x * 2 + 1, texel.y, texel.z), 0);
        
        float baseDensity = waterMoments.r * push.baseColor.a * 10.0;
        
        // Velocity-based anisotropic density stretching:
        // We advect the sample position along the local velocity vector to simulate motion blur / stretching.
        // We take a secondary sample offset by the negative velocity.
        float density = baseDensity;
        if (baseDensity > 0.0 && length(velocity.xyz) > 0.01) {
            vec3 velOffset = velocity.xyz * 0.05; // Advection scale
            vec3 offsetUvw = uvw - velOffset;
            
            // Point sample the offset location for the stretched tail
            vec3 offsetCoords = offsetUvw * vec3(physSize.x * 0.5, physSize.y, physSize.z);
            ivec3 offsetTexel = clamp(ivec3(offsetCoords), ivec3(0), ivec3(physSize.x / 2 - 1, physSize.y - 1, physSize.z - 1));
            vec4 offsetWater = texelFetch(volumeTex, ivec3(offsetTexel.x * 2, offsetTexel.y, offsetTexel.z), 0);
            
            // Blend the base density and the stretched density
            density = mix(baseDensity, offsetWater.r * push.baseColor.a * 10.0, 0.5);
        }
        
        if (density > 0.0) {
            vec3 scatterColor = push.baseColor.rgb;
            
            float sigma_t = density * stepDist;
            float stepTransmittance = exp(-sigma_t);
            
            vec3 radiance = scatterColor * density * stepDist;
            accumColor.rgb += transmittance * radiance;
            accumColor.a += transmittance * (1.0 - stepTransmittance);
            
            transmittance *= stepTransmittance;
        }
        
        pos += localRayDir * stepDist;
        t += stepDist;
    }

    outColor = vec4(accumColor.rgb, 1.0 - transmittance);
}
