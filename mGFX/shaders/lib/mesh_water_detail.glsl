// The vertex water ABI uses vColor.rg and vPbrOverride.xy as periodic
// coordinates, vPbrOverride.z as their weight and .w as foam coverage.
// Terrain takes precedence over water in mesh.vert when both bits are set.
struct MeshWaterDetail {
    bool nativeFoam;
    bool waterIntent;
    bool colorObservation;
    vec3 vertexTint;
    vec4 surfaceOverride;
    float observedFoam;
    float oceanUnresolvedVariance;
};

float meshWaterPresentationTime(bool colorObservation) {
    float time = colorObservation && pc.extraData.w <= -2.0 &&
                 (pc.featureFlags & (1u << 27)) != 0u
        ? -pc.extraData.w - 2.0 : waterPresentationTime(view.windParams.w, pc.extraData);
    return isnan(time) || isinf(time) ? 0.0 : time;
}

MeshWaterDetail evaluateMeshWaterDetail(uint materialTextureFlags) {
    MeshWaterDetail d;
#if defined(MGFX_MESH_CORE_MATERIAL) && MGFX_MESH_CORE_MATERIAL
    // CorePbr pipelines strictly reject terrain and transmissive water at
    // admission time (MaterialLibrary / MeshPass), eliminating procedural
    // foam/wave branches and register pressure across all CorePbr draws.
    d.nativeFoam = (pc.featureFlags & (1u << 29)) != 0u;
    d.colorObservation = meshColorObservationEnabled(materialTextureFlags);
    d.waterIntent = false;
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    if (!d.nativeFoam && ((pc.featureFlags & ((31u << 22) | (3u << 30))) == 0u) && !d.colorObservation) {
        d.vertexTint = vColor.rgb;
        d.surfaceOverride = vPbrOverride;
        d.observedFoam = 0.0;
        d.oceanUnresolvedVariance = 0.0;
        return d;
    }
    float flowWeight = d.nativeFoam ? clamp(vPbrOverride.z, 0.0, 1.0) : 0.0;
#else
    float flowWeight = d.nativeFoam && !isnan(vPbrOverride.z) && !isinf(vPbrOverride.z)
        ? clamp(vPbrOverride.z, 0.0, 1.0) : 0.0;
#endif
    bool colorInspection = (pc.featureFlags & ((31u << 22) | (3u << 30))) != 0u;
    d.vertexTint = colorInspection ? vColor.rgb : mix(vColor.rgb, vec3(1.0), flowWeight);
    if (d.colorObservation && !colorInspection) d.vertexTint = observeMeshColor(d.vertexTint);
    d.surfaceOverride = d.nativeFoam ? vec4(-1.0, -1.0, -1.0, 0.0) : vPbrOverride;
    d.observedFoam = 0.0;
    d.oceanUnresolvedVariance = 0.0;
    return d;
#else
    bool terrain = (pc.featureFlags & (1u << 28)) != 0u;
    d.nativeFoam = !terrain && (pc.featureFlags & (1u << 29)) != 0u;
    d.colorObservation = meshColorObservationEnabled(materialTextureFlags);
    d.waterIntent = !terrain &&
        ((pc.featureFlags & (1u << 18)) != 0u ||
         (materialTextureFlags & MAT_FLAG_SCENE_DEPTH_WATER) != 0u) &&
        mat_.normalAlphaIor.z > 1.001 && mat_.transmissionVolume.x > 0.0;
    float flowWeight = d.nativeFoam && !isnan(vPbrOverride.z) && !isinf(vPbrOverride.z)
        ? clamp(vPbrOverride.z, 0.0, 1.0) : 0.0;
    // Inspection bits explicitly replace vColor after the flow encoding in
    // mesh.vert; retain those colors in the unlit diagnostic path.
    bool colorInspection = (pc.featureFlags & ((31u << 22) | (3u << 30))) != 0u;
    d.vertexTint = colorInspection ? vColor.rgb : mix(vColor.rgb, vec3(1.0), flowWeight);
    if (d.colorObservation && !colorInspection) d.vertexTint = observeMeshColor(d.vertexTint);
    d.surfaceOverride = (d.nativeFoam || meshTerrainEnabled())
        ? vec4(-1.0, -1.0, -1.0, 0.0) : vPbrOverride;
    d.observedFoam = 0.0;
    d.oceanUnresolvedVariance = 0.0;
    // Keep the derivative-bearing helper under draw-uniform conditions.
    if (d.nativeFoam && d.waterIntent) {
        vec4 phase = vec4(vColor.rg, vPbrOverride.xy) * 2.0 - 1.0;
        if (any(isnan(phase)) || any(isinf(phase))) {
            phase = vec4(1.0, 0.0, 1.0, 0.0);
            flowWeight = 0.0;
        }
        vec2 worldXZ = vWorldPos.xz;
        if (any(isnan(worldXZ)) || any(isinf(worldXZ))) worldXZ = vec2(0.0);
        vec3 wind = view.windParams.xyz;
        if (any(isnan(wind)) || any(isinf(wind))) wind = vec3(0.0);
        float time = meshWaterPresentationTime(d.colorObservation);
        float publishedFoam = !isnan(vPbrOverride.w) && !isinf(vPbrOverride.w)
            ? vPbrOverride.w : 0.0;
        d.observedFoam = waterFoamCoverage(publishedFoam, worldXZ, wind, time,
                                           phase, flowWeight, pc.extraData);
    }
    return d;
#endif
}

void applyMeshWaterMicroNormal(inout MeshWaterDetail d, inout vec3 normal) {
#if defined(MGFX_MESH_CORE_MATERIAL) && MGFX_MESH_CORE_MATERIAL
    return;
#else
    if (!d.waterIntent || (pc.featureFlags & (1u << 27)) == 0u) return;
    vec2 worldXZ = vWorldPos.xz;
    vec3 wind = view.windParams.xyz;
    if (any(isnan(worldXZ)) || any(isinf(worldXZ))) worldXZ = vec2(0.0);
    if (any(isnan(wind)) || any(isinf(wind))) wind = vec3(0.0);
    float time = meshWaterPresentationTime(d.colorObservation);
    normal = oceanMicroNormal(normal, worldXZ, wind, time, d.oceanUnresolvedVariance);
#endif
}
