#ifndef MGFX_MIST_SAMPLING_GLSL
#define MGFX_MIST_SAMPLING_GLSL

struct ExperimentMistSample {
    vec4 waterMoments;
    vec4 velocity;
};

ExperimentMistSample fetchExperimentMistVoxel(ivec3 coordinate, ivec3 logicalSize) {
    ivec3 clamped = clamp(coordinate, ivec3(0), logicalSize - ivec3(1));
    // The image stores two texels per logical voxel. Do not use hardware
    // filtering directly on its X axis: it would blend water moments with
    // velocity. A raw OpenCL/Vulkan buffer-to-image copy has this same layout.
    int physicalX = clamped.x * 2;
    ExperimentMistSample result;
    result.waterMoments = texelFetch(volumeTex, ivec3(physicalX, clamped.y, clamped.z), 0);
    result.velocity = texelFetch(volumeTex, ivec3(physicalX + 1, clamped.y, clamped.z), 0);
    return result;
}

ExperimentMistSample mixExperimentMist(ExperimentMistSample a, ExperimentMistSample b, float t) {
    ExperimentMistSample result;
    result.waterMoments = mix(a.waterMoments, b.waterMoments, t);
    result.velocity = mix(a.velocity, b.velocity, t);
    return result;
}

ExperimentMistSample sampleExperimentMist(vec3 uvw) {
    ivec3 physicalSize = textureSize(volumeTex, 0);
    ivec3 logicalSize = ivec3(physicalSize.x / 2, physicalSize.y, physicalSize.z);
    vec3 cell = clamp(uvw, vec3(0.0), vec3(1.0)) * vec3(logicalSize - ivec3(1));
    ivec3 lo = ivec3(floor(cell));
    ivec3 hi = min(lo + ivec3(1), logicalSize - ivec3(1));
    vec3 f = fract(cell);

    ExperimentMistSample c00 = mixExperimentMist(
        fetchExperimentMistVoxel(ivec3(lo.x, lo.y, lo.z), logicalSize),
        fetchExperimentMistVoxel(ivec3(hi.x, lo.y, lo.z), logicalSize), f.x);
    ExperimentMistSample c10 = mixExperimentMist(
        fetchExperimentMistVoxel(ivec3(lo.x, hi.y, lo.z), logicalSize),
        fetchExperimentMistVoxel(ivec3(hi.x, hi.y, lo.z), logicalSize), f.x);
    ExperimentMistSample c01 = mixExperimentMist(
        fetchExperimentMistVoxel(ivec3(lo.x, lo.y, hi.z), logicalSize),
        fetchExperimentMistVoxel(ivec3(hi.x, lo.y, hi.z), logicalSize), f.x);
    ExperimentMistSample c11 = mixExperimentMist(
        fetchExperimentMistVoxel(ivec3(lo.x, hi.y, hi.z), logicalSize),
        fetchExperimentMistVoxel(ivec3(hi.x, hi.y, hi.z), logicalSize), f.x);
    return mixExperimentMist(mixExperimentMist(c00, c10, f.y),
                              mixExperimentMist(c01, c11, f.y), f.z);
}

// The texture interleaves moment and velocity float4s along X. This keeps
// the exact manual trilinear interpolation while allowing either channel to
// be fetched independently for sparse cells.
vec4 sampleExperimentMistChannel(vec3 uvw, int channel) {
    ivec3 physicalSize = textureSize(volumeTex, 0);
    ivec3 logicalSize = ivec3(physicalSize.x / 2, physicalSize.y, physicalSize.z);
    vec3 cell = clamp(uvw, vec3(0.0), vec3(1.0)) * vec3(logicalSize - ivec3(1));
    ivec3 lo = ivec3(floor(cell));
    ivec3 hi = min(lo + ivec3(1), logicalSize - ivec3(1));
    vec3 f = fract(cell);
    vec4 c00 = mix(
        texelFetch(volumeTex, ivec3(lo.x * 2 + channel, lo.y, lo.z), 0),
        texelFetch(volumeTex, ivec3(hi.x * 2 + channel, lo.y, lo.z), 0), f.x);
    vec4 c10 = mix(
        texelFetch(volumeTex, ivec3(lo.x * 2 + channel, hi.y, lo.z), 0),
        texelFetch(volumeTex, ivec3(hi.x * 2 + channel, hi.y, lo.z), 0), f.x);
    vec4 c01 = mix(
        texelFetch(volumeTex, ivec3(lo.x * 2 + channel, lo.y, hi.z), 0),
        texelFetch(volumeTex, ivec3(hi.x * 2 + channel, lo.y, hi.z), 0), f.x);
    vec4 c11 = mix(
        texelFetch(volumeTex, ivec3(lo.x * 2 + channel, hi.y, hi.z), 0),
        texelFetch(volumeTex, ivec3(hi.x * 2 + channel, hi.y, hi.z), 0), f.x);
    return mix(mix(c00, c10, f.y), mix(c01, c11, f.y), f.z);
}



#endif
