
// Marching-tetrahedra extraction over the renderer-local particle centroid field.
// Output is a non-indexed canonical mgfx::vk::Vertex stream plus one bounded
// VkDrawIndirectCommand. Neither buffer is scientific state.
#include "lib/particle_fluid_field.glsl"
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

layout(std430, set = 0, binding = 0) readonly buffer MomentGrid {
    ivec4 momentFixed[];
};
layout(std430, set = 0, binding = 1) writeonly buffer VertexOutput {
    uint vertexWords[];
};
layout(std430, set = 0, binding = 2) buffer DrawCommand {
    uint vertexCount;
    uint instanceCount;
    uint firstVertex;
    uint firstInstance;
} command;
#ifdef ISLAND_PARTICLE_TERRAIN_CLIP
// Conservative terrain floor for each extraction cell in X/Z, in the same
// tank-local metres as particle positions. +infinity marks excluded cells.
layout(std430, set = 0, binding = 3) readonly buffer TerrainFloor {
    float floorY[];
};
#endif

layout(push_constant) uniform PushConstants {
    uint gridAxis;
    uint maxVertices;
    uint fixedScale;
    float supportRadius;

    float boundsMinX;
    float boundsMinY;
    float boundsMinZ;
    float surfaceRadius;

    float stepX;
    float stepY;
    float stepZ;
    float colorExposure;
#ifdef ISLAND_PARTICLE_TERRAIN_CLIP
    uint terrainClip;
#endif
} pc;

const ivec3 kCornerOffset[8] = ivec3[8](
    ivec3(0, 0, 0), ivec3(1, 0, 0), ivec3(1, 1, 0), ivec3(0, 1, 0),
    ivec3(0, 0, 1), ivec3(1, 0, 1), ivec3(1, 1, 1), ivec3(0, 1, 1));
const ivec4 kTetra[6] = ivec4[6](
    ivec4(0, 5, 1, 6), ivec4(0, 1, 2, 6), ivec4(0, 2, 3, 6),
    ivec4(0, 3, 7, 6), ivec4(0, 7, 4, 6), ivec4(0, 4, 5, 6));

uint grid_index(uvec3 p) {
    return p.x + pc.gridAxis * (p.y + pc.gridAxis * p.z);
}

float centroid_field_at(ivec3 p) {
    p = clamp(p, ivec3(0), ivec3(int(pc.gridAxis) - 1));
    return particle_centroid_field(momentFixed[grid_index(uvec3(p))],
        float(pc.fixedScale), pc.supportRadius, pc.surfaceRadius);
}

// Four cells span grid vertices 0..4 (tile coordinates [1..5]^3 = 125 corners).
// 6-tap central-difference normals at [1..5]^3 read the 6x25 = 150 axial face
// halo nodes on {0, 6} x [1..5]^2 inside the 7^3 tile (-1..5 on each axis).
shared float smoothedTile[343];
shared vec3 cornerNormal[125];
shared uint cellOffsets[64];
shared uint tileSignMask;
shared uint groupBase;
shared uint groupCount;

vec3 world_at(vec3 gridPosition) {
    return vec3(pc.boundsMinX, pc.boundsMinY, pc.boundsMinZ)
        + gridPosition * vec3(pc.stepX, pc.stepY, pc.stepZ);
}

struct IsoVertex {
    vec3 position;
    vec3 normal;
};

IsoVertex interpolate_iso(
    vec3 pa, vec3 pb,
    vec3 na, vec3 nb,
    float da, float db,
    vec3 fallbackNormal) {
    const float denom = db - da;
    const float t = abs(denom) > 1e-6
        ? clamp((kParticleSurfaceIsoLevel - da) / denom, 0.0, 1.0) : 0.5;
    const vec3 nMix = mix(na, nb, t);
    const float nl2 = dot(nMix, nMix);
    IsoVertex v;
    v.position = mix(pa, pb, t);
    v.normal = nl2 > 1e-10 ? nMix * inversesqrt(nl2) : fallbackNormal;
    return v;
}

void reserve_group(uint count) {
    uint observed = atomicAdd(command.vertexCount, 0u);
    for (;;) {
        if (observed >= pc.maxVertices) {
            groupBase = observed;
            groupCount = 0u;
            return;
        }
        const uint grant = min(count, ((pc.maxVertices - observed) / 3u) * 3u);
        if (grant == 0u) {
            groupBase = observed;
            groupCount = 0u;
            return;
        }
        const uint prior = atomicCompSwap(command.vertexCount, observed, observed + grant);
        if (prior == observed) {
            groupBase = observed;
            groupCount = grant;
            return;
        }
        observed = prior;
    }
}

void store_float(uint base, uint word, float value) {
    vertexWords[base + word] = floatBitsToUint(value);
}
void store_vec3(uint base, uint word, vec3 value) {
    store_float(base, word + 0u, value.x);
    store_float(base, word + 1u, value.y);
    store_float(base, word + 2u, value.z);
}
void store_vec4(uint base, uint word, vec4 value) {
    store_float(base, word + 0u, value.x);
    store_float(base, word + 1u, value.y);
    store_float(base, word + 2u, value.z);
    store_float(base, word + 3u, value.w);
}

void store_vertex(uint index, vec3 position, vec3 normal) {
    vec3 tangent = cross(vec3(0.0, 0.0, 1.0), normal);
    if (dot(tangent, tangent) < 1e-8) tangent = cross(vec3(1.0, 0.0, 0.0), normal);
    tangent = normalize(tangent);

    const float extentX = max(pc.stepX * float(pc.gridAxis - 1u), 1e-5);
    const float extentY = max(pc.stepY * float(pc.gridAxis - 1u), 1e-5);
    const float extentZ = max(pc.stepZ * float(pc.gridAxis - 1u), 1e-5);
    const vec2 uv = vec2(
        clamp((position.x - pc.boundsMinX) / extentX, 0.0, 1.0),
        clamp((position.z - pc.boundsMinZ) / extentZ, 0.0, 1.0));
    const float normalizedHeight = clamp((position.y - pc.boundsMinY) / extentY, 0.0, 1.0);
    const float steepness = clamp(1.0 - abs(normal.y), 0.0, 1.0);

    // Tank-floor & containment-wall boundary contact foam + downward caustic focus
    const float wallEdge = max(abs(uv.x * 2.0 - 1.0), abs(uv.y * 2.0 - 1.0));
    const float wallContact = smoothstep(0.84, 0.99, wallEdge) * steepness;
    const float floorContact = (1.0 - smoothstep(0.0, 0.10, normalizedHeight)) * steepness;
    const float contactFoam = clamp(max(wallContact, floorContact * 0.85), 0.0, 1.0);
    const float causticGlint = pow(clamp(max(normal.y, 0.0) * (1.0 - 0.55 * normalizedHeight), 0.0, 1.0), 3.0)
                             * smoothstep(0.05, 0.55, steepness);

    const float crest = clamp((normal.y * 0.35 + normalizedHeight * 0.45 + steepness * 0.22)
        * pc.colorExposure, 0.0, 1.0);
    const float aerationFoam = smoothstep(0.62, 0.96, normalizedHeight * 0.65 + steepness * 0.55);
    const float totalFoam = clamp(max(aerationFoam, contactFoam * 0.88), 0.0, 1.0);
    vec3 color = mix(vec3(0.035, 0.30, 0.53), vec3(0.48, 0.86, 1.0), crest);
    color += vec3(0.22, 0.54, 0.68) * (causticGlint * 0.35);
    color = mix(color, vec3(0.90, 0.97, 1.0), totalFoam * 0.58);
    const float transmittanceAlpha = clamp(1.0 - totalFoam * 0.74, 0.20, 1.0);

    const uint base = index * 24u;
    store_vec3(base, 0u, position);
    store_vec3(base, 3u, normal);
    store_float(base, 6u, uv.x);
    store_float(base, 7u, uv.y);
    store_vec4(base, 8u, vec4(color, transmittanceAlpha));
    store_vec4(base, 12u, vec4(tangent, 1.0));
    vertexWords[base + 16u] = 0u;
    vertexWords[base + 17u] = 0u;
    vertexWords[base + 18u] = 0u;
    vertexWords[base + 19u] = 0u;
    store_vec4(base, 20u, vec4(0.0));
}

void emit_triangle(IsoVertex a, IsoVertex b, IsoVertex c, vec3 outward, inout uint cursor, uint end) {
    if (cursor > end || 3u > end - cursor) return;
    // Tetrahedron case permutations do not preserve orientation. Production
    // mGFX uses outward-CCW geometry (cross product points out of the fluid).
    if (dot(cross(b.position - a.position, c.position - a.position), outward) < 0.0) {
        IsoVertex temp = b;
        b = c;
        c = temp;
    }
    const uint base = cursor;
    cursor += 3u;
    store_vertex(base + 0u, a.position, a.normal);
    store_vertex(base + 1u, b.position, b.normal);
    store_vertex(base + 2u, c.position, c.normal);
}

void polygonize_tetra(vec3 p[4], vec3 n[4], float d[4], inout uint cursor, uint end) {
    int inside[4];
    int outside[4];
    int insideCount = 0;
    int outsideCount = 0;
    for (int i = 0; i < 4; ++i) {
        if (d[i] >= kParticleSurfaceIsoLevel) inside[insideCount++] = i;
        else outside[outsideCount++] = i;
    }
    if (insideCount == 0 || insideCount == 4) return;

    // Each side is convex and separated by the tetrahedron's linear iso-plane.
    // The vector between their centroids therefore points across that plane
    // toward lower density, even when grid spacing differs on each axis.
    vec3 insideCenter = vec3(0.0);
    vec3 outsideCenter = vec3(0.0);
    for (int i = 0; i < insideCount; ++i) insideCenter += p[inside[i]];
    for (int i = 0; i < outsideCount; ++i) outsideCenter += p[outside[i]];
    const vec3 outward = outsideCenter / float(outsideCount)
                       - insideCenter / float(insideCount);
    const float outLen2 = dot(outward, outward);
    const vec3 fallbackNormal = outLen2 > 1e-12
        ? outward * inversesqrt(outLen2)
        : vec3(0.0, 1.0, 0.0);

    if (insideCount == 1) {
        const int a = inside[0];
        const int o0 = outside[0];
        const int o1 = outside[1];
        const int o2 = outside[2];
        const IsoVertex v0 = interpolate_iso(p[a], p[o0], n[a], n[o0], d[a], d[o0], fallbackNormal);
        const IsoVertex v1 = interpolate_iso(p[a], p[o1], n[a], n[o1], d[a], d[o1], fallbackNormal);
        const IsoVertex v2 = interpolate_iso(p[a], p[o2], n[a], n[o2], d[a], d[o2], fallbackNormal);
        emit_triangle(v0, v1, v2, outward, cursor, end);
        return;
    }
    if (insideCount == 3) {
        const int o = outside[0];
        const int i0 = inside[0];
        const int i1 = inside[1];
        const int i2 = inside[2];
        const IsoVertex v0 = interpolate_iso(p[o], p[i0], n[o], n[i0], d[o], d[i0], fallbackNormal);
        const IsoVertex v1 = interpolate_iso(p[o], p[i1], n[o], n[i1], d[o], d[i1], fallbackNormal);
        const IsoVertex v2 = interpolate_iso(p[o], p[i2], n[o], n[i2], d[o], d[i2], fallbackNormal);
        emit_triangle(v0, v2, v1, outward, cursor, end);
        return;
    }

    const int a = inside[0];
    const int b = inside[1];
    const int c = outside[0];
    const int d0 = outside[1];
    const IsoVertex ac = interpolate_iso(p[a], p[c], n[a], n[c], d[a], d[c], fallbackNormal);
    const IsoVertex ad = interpolate_iso(p[a], p[d0], n[a], n[d0], d[a], d[d0], fallbackNormal);
    const IsoVertex bc = interpolate_iso(p[b], p[c], n[b], n[c], d[b], d[c], fallbackNormal);
    const IsoVertex bd = interpolate_iso(p[b], p[d0], n[b], n[d0], d[b], d[d0], fallbackNormal);
    emit_triangle(ac, bc, ad, outward, cursor, end);
    emit_triangle(ad, bc, bd, outward, cursor, end);
}

void main() {
    if (gl_LocalInvocationIndex == 0u) {
        tileSignMask = 0u;
    }
    barrier();

    // Phase A: Evaluate only the 5^3 = 125 cell corners ([1..5]^3 in smoothedTile,
    // < 2 nodes/thread) and test whether the iso-surface crosses this 4x4x4 tile.
    const ivec3 tileOrigin = ivec3(gl_WorkGroupID.xyz) * 4 - ivec3(1);
    uint localSignBits = 0u;
    for (uint idx = gl_LocalInvocationIndex; idx < 125u; idx += 64u) {
        const ivec3 c = ivec3(int(idx % 5u) + 1,
                              int((idx / 5u) % 5u) + 1,
                              int(idx / 25u) + 1);
        const float d = centroid_field_at(tileOrigin + c);
        smoothedTile[c.x + 7 * (c.y + 7 * c.z)] = d;
        localSignBits |= (d >= kParticleSurfaceIsoLevel) ? 1u : 2u;
    }
    if (localSignBits != 0u) {
        atomicOr(tileSignMask, localSignBits);
    }
    barrier();
    // Pure-air (tileSignMask == 2u) and deep-interior (tileSignMask == 1u) tiles
    // cannot emit any tetrahedron triangles; exit the entire workgroup early.
    if (tileSignMask != 3u) {
        return;
    }

    // Phase B: Surface-crossing tile (<30% of workgroups). Load the 6x25 = 150
    // axial face-halo nodes required by 6-tap central-difference corner normals.
    for (uint idx = gl_LocalInvocationIndex; idx < 150u; idx += 64u) {
        const uint face = idx / 25u;
        const uint rem = idx % 25u;
        const int u = int(rem % 5u) + 1;
        const int v = int(rem / 5u) + 1;
        ivec3 q;
        if      (face == 0u) q = ivec3(0, u, v);
        else if (face == 1u) q = ivec3(6, u, v);
        else if (face == 2u) q = ivec3(u, 0, v);
        else if (face == 3u) q = ivec3(u, 6, v);
        else if (face == 4u) q = ivec3(u, v, 0);
        else                 q = ivec3(u, v, 6);
        smoothedTile[q.x + 7 * (q.y + 7 * q.z)] = centroid_field_at(tileOrigin + q);
    }
    barrier();

    // Precompute C^0-continuous integer corner normals once for all [1..5]^3 corners
    // (750 shared reads/workgroup total) while counting per-cell output vertices.
    const int maxCoord = int(pc.gridAxis) - 1;
    for (uint idx = gl_LocalInvocationIndex; idx < 125u; idx += 64u) {
        const ivec3 c = ivec3(int(idx % 5u) + 1,
                              int((idx / 5u) % 5u) + 1,
                              int(idx / 25u) + 1);
        const ivec3 p = tileOrigin + c;
        const int baseTile = c.x + 7 * (c.y + 7 * c.z);
        const float dx = smoothedTile[baseTile + 1]  - smoothedTile[baseTile - 1];
        const float dy = smoothedTile[baseTile + 7]  - smoothedTile[baseTile - 7];
        const float dz = smoothedTile[baseTile + 49] - smoothedTile[baseTile - 49];
        const float spanX = float(clamp(p.x + 1, 0, maxCoord) - clamp(p.x - 1, 0, maxCoord)) * max(pc.stepX, 1e-5);
        const float spanY = float(clamp(p.y + 1, 0, maxCoord) - clamp(p.y - 1, 0, maxCoord)) * max(pc.stepY, 1e-5);
        const float spanZ = float(clamp(p.z + 1, 0, maxCoord) - clamp(p.z - 1, 0, maxCoord)) * max(pc.stepZ, 1e-5);
        const vec3 gradient = vec3(dx / max(spanX, 1e-5),
                                   dy / max(spanY, 1e-5),
                                   dz / max(spanZ, 1e-5));
        const float l2 = dot(gradient, gradient);
        cornerNormal[idx] = l2 > 1e-10 ? -gradient * inversesqrt(l2) : vec3(0.0, 1.0, 0.0);
    }

    const uvec3 cell = gl_GlobalInvocationID.xyz;
    const uint cellAxis = pc.gridAxis - 1u;
    bool cellActive = all(lessThan(cell, uvec3(cellAxis)));
#ifdef ISLAND_PARTICLE_TERRAIN_CLIP
    if (cellActive && pc.terrainClip != 0u) {
        // Cull an entire extraction cell if any of its footprint could touch
        // ground or leave the body. This deliberately favours a small gap over
        // water triangles protruding into terrain or a solid rock column.
        const float bottom = pc.boundsMinY + float(cell.y) * pc.stepY;
        cellActive = bottom > floorY[cell.x + cellAxis * cell.z];
    }
#endif

    vec3 cornerPosition[8];
    float cornerDensity[8];
    uint count = 0u;
    if (cellActive) {
        for (int i = 0; i < 8; ++i) {
            const ivec3 lc = ivec3(gl_LocalInvocationID.xyz) + kCornerOffset[i];
            const ivec3 c = lc + ivec3(1);
            cornerPosition[i] = world_at(vec3(ivec3(cell) + kCornerOffset[i]));
            cornerDensity[i] = smoothedTile[c.x + 7 * (c.y + 7 * c.z)];
        }
        for (int i = 0; i < 6; ++i) {
            const ivec4 t = kTetra[i];
            const uint inside = uint(cornerDensity[t.x] >= kParticleSurfaceIsoLevel)
                + uint(cornerDensity[t.y] >= kParticleSurfaceIsoLevel)
                + uint(cornerDensity[t.z] >= kParticleSurfaceIsoLevel)
                + uint(cornerDensity[t.w] >= kParticleSurfaceIsoLevel);
            count += inside == 2u ? 6u : (inside == 1u || inside == 3u ? 3u : 0u);
        }
    }
    cellOffsets[gl_LocalInvocationIndex] = count;
    barrier();
    if (gl_LocalInvocationIndex == 0u) {
        uint total = 0u;
        for (uint i = 0u; i < 64u; ++i) {
            const uint cellCount = cellOffsets[i];
            cellOffsets[i] = total;
            total += cellCount;
        }
        // Reserve once per workgroup. A partial grant still contains only
        // complete triangles; under pressure group scheduling selects the subset.
        if (total > 0u) reserve_group(total);
        else { groupBase = 0u; groupCount = 0u; }
    }
    barrier();
    if (!cellActive || count == 0u || cellOffsets[gl_LocalInvocationIndex] >= groupCount) return;

    vec3 cNormal[8];
    for (int i = 0; i < 8; ++i) {
        const ivec3 lc = ivec3(gl_LocalInvocationID.xyz) + kCornerOffset[i];
        cNormal[i] = cornerNormal[lc.x + 5 * (lc.y + 5 * lc.z)];
    }

    uint cursor = groupBase + cellOffsets[gl_LocalInvocationIndex];
    const uint end = groupBase + groupCount;

    for (int tetraIndex = 0; tetraIndex < 6; ++tetraIndex) {
        const ivec4 t = kTetra[tetraIndex];
        vec3 p[4] = vec3[4](cornerPosition[t.x], cornerPosition[t.y],
                             cornerPosition[t.z], cornerPosition[t.w]);
        vec3 n[4] = vec3[4](cNormal[t.x], cNormal[t.y],
                             cNormal[t.z], cNormal[t.w]);
        float d[4] = float[4](cornerDensity[t.x], cornerDensity[t.y],
                               cornerDensity[t.z], cornerDensity[t.w]);
        polygonize_tetra(p, n, d, cursor, end);
    }
}
