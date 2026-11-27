// Terrain uses soil at bindings 1..3 and sand, rock, vegetation at 4..12.
// The host admits only a frozen complete extended-material recipe. Core
// variants must never refer to the extended bindings, even before specialization.
bool meshTerrainEnabled() {
#if !MGFX_MESH_CORE_MATERIAL
    return kTerrainLayeredRecipe && (pc.featureFlags & (1u << 28)) != 0u;
#else
    return false;
#endif
}

#if !MGFX_MESH_CORE_MATERIAL
#include "island_terrain_variation.glsl"

vec4 meshTerrainWeights(vec4 inputWeights) {
    // Normalizing by the largest component first also avoids overflow for
    // malformed interpolants. Unusable components contribute zero.
    vec4 w = inputWeights;
    for (int i = 0; i < 4; ++i) {
        if (isnan(w[i]) || isinf(w[i])) w[i] = 0.0;
        w[i] = max(w[i], 0.0);
    }
    float largest = max(max(w.x, w.y), max(w.z, w.w));
    if (largest <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
    w /= largest;
    return w / dot(w, vec4(1.0));
}

vec4 meshTerrainAlbedo(vec2 uv, vec4 w) {
    return texture(albedoSampler, uv) * w.w + texture(emissiveSampler, uv) * w.x +
           texture(specularSampler, uv) * w.y + texture(iridescenceSampler, uv) * w.z;
}

vec3 meshTerrainNormalMean(vec2 uv, vec4 w) {
    vec3 soil = texture(normalSampler, uv).xyz * 2.0 - 1.0;
    vec3 sand = texture(occlusionSampler, uv).xyz * 2.0 - 1.0;
    vec3 rock = texture(specularColorSampler, uv).xyz * 2.0 - 1.0;
    vec3 vegetation = texture(iridescenceThicknessSampler, uv).xyz * 2.0 - 1.0;
    return soil * w.w + sand * w.x + rock * w.y + vegetation * w.z;
}

vec4 meshTerrainMrao(vec2 uv, vec4 w, float roughnessVariation) {
    vec4 soil = texture(metallicRoughnessSampler, uv);
    vec4 sand = texture(transmissionSampler, uv);
    vec4 rock = texture(thicknessSampler, uv);
    vec4 vegetation = texture(sheenColorSampler, uv);
    vec4 mrao = soil * w.w + sand * w.x + rock * w.y + vegetation * w.z;
    float rough2 = dot(w, vec4(sand.g * sand.g, rock.g * rock.g,
                               vegetation.g * vegetation.g, soil.g * soil.g));
    mrao.g = clamp(sqrt(max(rough2, 0.0)) + roughnessVariation, 0.04, 1.0);
    return mrao;
}
#endif
