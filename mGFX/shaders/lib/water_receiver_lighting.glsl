#ifndef MGFX_WATER_RECEIVER_LIGHTING_GLSL
#define MGFX_WATER_RECEIVER_LIGHTING_GLSL
#include "water_receiver_sun_path.glsl"
#include "water_receiver_buffers.glsl"

// Optional illumination of ordinary opaque receivers beneath a selected,
// cell-local surface. A flat-interface Snell direction is an approximation;
// intersection/coverage use the actual displayed triangles and their heights.
// A rejected path preserves ordinary direct lighting. No caustic focusing,
// ambient-medium estimate, terrain readback or hidden field reconstruction.
vec3 receiverSunTransmittance(vec3 receiver,vec3 towardSun) {
    if (waterReceivers[0].extent.w==0u && waterReceivers[1].extent.w==0u) return vec3(1.0);
    if (planar.y>0.5 || !waterSunFinite3(receiver) || !waterSunFinite3(towardSun)) return vec3(1.0);
    float l2=dot(towardSun,towardSun);
    if (!waterSunFinite(l2) || l2<1e-8) return vec3(1.0);
    vec3 light=towardSun*inversesqrt(l2);
    if (light.y<=0.0) return vec3(1.0);
    for (uint body=0u;body<2u;++body) {
        WaterReceiverParams p=waterReceivers[body];
        if (p.extent.w==0u) continue;
        vec3 direction=-refract(-light,vec3(0.0,1.0,0.0),1.0/p.extinction.w);
        WaterSunWalk walk;
        if (!waterSunWalkBegin(receiver,direction,p.grid.xy,p.grid.zw,ivec2(p.extent.xy)-1,walk)) continue;
        vec2 startMin,startMax;
        if (!receiverLocateCell(body,p,receiver.xz,walk.direction.xz,walk.cell,startMin,startMax)) continue;
        for (uint step=0u;step<WATER_SUN_MAX_CELLS;++step) {
            ivec2 cell;float begin,end;
            vec2 actualMin,actualMax;
            if (!receiverCellBounds(body,p,walk.cell,actualMin,actualMax)) return vec3(1.0);
            if (!waterSunWalkNextBounds(walk,actualMin,actualMax,cell,begin,end)) return vec3(1.0);
            vec3 positions[12];bool present[4];
            uint base=(uint(cell.y)*(p.extent.x-1u)+uint(cell.x))*p.extent.z;
            if (base>p.counts.y || p.extent.z>p.counts.y-base) return vec3(1.0);
            vec2 cellLo=p.grid.xy+vec2(cell)*p.grid.zw;
            vec2 cellHi=cellLo+p.grid.zw;
            // Float export and affine transform can round the exact grid edge.
            // Global cell-local topology is attested by the selected bridge;
            // this local guard catches corrupt or unsupported loaded vertices.
            vec2 allowance=max(vec2(1e-5),p.grid.zw*1e-4);
            for (uint tri=0u;tri<4u;++tri) {
                present[tri]=false;
                for (uint k=0u;k<3u;++k) positions[tri*3u+k]=vec3(0.0);
                if (tri*3u>=p.extent.z) continue;
                uvec3 ids=uvec3(receiverIndex(body,base+tri*3u),receiverIndex(body,base+tri*3u+1u),receiverIndex(body,base+tri*3u+2u));
                if (any(greaterThanEqual(ids,uvec3(p.counts.x)))) return vec3(1.0);
                if (ids.x==ids.y || ids.x==ids.z || ids.y==ids.z) continue;
                present[tri]=true;
                for (uint k=0u;k<3u;++k) {
                    vec3 v=receiverVertex(body,ids[k]);
                    if (!waterSunFinite3(v) || any(lessThan(v.xz,cellLo-allowance)) ||
                        any(greaterThan(v.xz,cellHi+allowance))) return vec3(1.0);
                    positions[tri*3u+k]=v;
                }
            }
            float distance;
            int result=waterSunResolveCell(walk.origin,walk.direction,begin,end,positions,present,distance);
            if (result==WATER_SUN_HIT)
                return exp(-p.extinction.xyz*distance);
            if (result!=WATER_SUN_CONTINUE) return vec3(1.0);
        }
        return vec3(1.0);
    }
    return vec3(1.0);
}
#endif
