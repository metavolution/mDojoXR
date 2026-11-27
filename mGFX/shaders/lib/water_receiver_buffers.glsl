#ifndef MGFX_WATER_RECEIVER_BUFFERS_GLSL
#define MGFX_WATER_RECEIVER_BUFFERS_GLSL

// Shared ABI for receiver-path vertex work and fragment coverage gating.
struct WaterReceiverParams { vec4 grid; uvec4 extent; uvec4 counts; vec4 extinction; };
layout(set=0,binding=16,std140) uniform PlanarReflectionParams {
    vec4 planar;
    WaterReceiverParams waterReceivers[2];
    // x: 0 = scalar opaque depth, 1 = completed-opaque RG min/max interval.
    vec4 opticalDepth;
};
layout(std430,set=0,binding=17) readonly buffer WaterReceiverVertices { uint words[]; } waterReceiverVertices[2];
layout(std430,set=0,binding=18) readonly buffer WaterReceiverIndices { uint words[]; } waterReceiverIndices[2];

// Constant descriptor subscripts avoid nonuniform descriptor indexing.
uint receiverIndex(uint body,uint offset) {
    return body==0u ? waterReceiverIndices[0].words[offset] : waterReceiverIndices[1].words[offset];
}
float receiverVertexWord(uint body,uint offset) {
    return uintBitsToFloat(body==0u ? waterReceiverVertices[0].words[offset] : waterReceiverVertices[1].words[offset]);
}
vec3 receiverVertex(uint body,uint index) {
    uint o=index*12u;
    return vec3(receiverVertexWord(body,o),receiverVertexWord(body,o+1u),receiverVertexWord(body,o+2u));
}

// Original grid vertices remain at the front of both regular and cut meshes.
// The caller must already have attested this selected mesh's XZ grid topology.
bool receiverCellBounds(uint body,WaterReceiverParams p,ivec2 cell,out vec2 lo,out vec2 hi) {
    if (p.extent.x<2u || p.extent.y<2u || any(lessThan(cell,ivec2(0))) ||
        any(greaterThanEqual(cell,ivec2(p.extent.xy)-1))) return false;
    uint corner=uint(cell.y)*p.extent.x+uint(cell.x);
    uint diagonal=(uint(cell.y)+1u)*p.extent.x+uint(cell.x)+1u;
    if (corner>=p.counts.x || diagonal>=p.counts.x) return false;
    vec3 a=receiverVertex(body,corner),b=receiverVertex(body,diagonal);
    if (any(isnan(a)) || any(isinf(a)) || any(isnan(b)) || any(isinf(b))) return false;
    lo=a.xz;hi=b.xz;
    return all(greaterThan(hi,lo));
}

// Nominal arithmetic is only a hint. Correct it using actual stored corners;
// exact grid boundaries belong to the cell the ray enters. A zero component
// uses right/north ownership, also used by the fragment coverage query.
bool receiverLocateCell(uint body,WaterReceiverParams p,vec2 point,vec2 direction,
                        out ivec2 cell,out vec2 lo,out vec2 hi) {
    if (p.extent.x<2u || p.extent.y<2u || any(isnan(point)) || any(isinf(point)) ||
        any(isnan(direction)) || any(isinf(direction)) || any(lessThanEqual(p.grid.zw,vec2(0.0)))) return false;
    ivec2 cells=ivec2(p.extent.xy)-1;
    vec2 q=(point-p.grid.xy)/p.grid.zw;
    if (any(isnan(q)) || any(isinf(q)) || any(lessThan(q,vec2(-1.0))) ||
        any(greaterThan(q,vec2(cells)+1.0))) return false;
    cell=clamp(ivec2(floor(q)),ivec2(0),cells-ivec2(1));
    for (int attempt=0;attempt<3;++attempt) {
        if (!receiverCellBounds(body,p,cell,lo,hi)) return false;
        ivec2 next=cell;
        if (point.x<lo.x || (point.x==lo.x && direction.x<0.0)) --next.x;
        else if (point.x>hi.x || (point.x==hi.x && direction.x>=0.0)) ++next.x;
        if (point.y<lo.y || (point.y==lo.y && direction.y<0.0)) --next.y;
        else if (point.y>hi.y || (point.y==hi.y && direction.y>=0.0)) ++next.y;
        if (all(equal(next,cell))) return true;
        cell=next;
    }
    return false;
}
#endif
