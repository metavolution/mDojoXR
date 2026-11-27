#ifndef MGFX_WATER_RECEIVER_COVERAGE_GLSL
#define MGFX_WATER_RECEIVER_COVERAGE_GLSL
#include "water_receiver_buffers.glsl"

// Fragment-only selected surface coverage. This guards the interpolated vertex
// illumination at shorelines and exposed rocks; it is not a pixel sun trace.
float receiverCoverageCross(vec2 a,vec2 b) {return a.x*b.y-a.y*b.x;}
bool receiverCoverageFinite(vec3 p) {return !any(isnan(p)) && !any(isinf(p));}
bool receiverCoverageEdge(vec2 a,vec2 b,vec2 opposite,vec2 p) {
    if (a.x>b.x || (a.x==b.x && a.y>b.y)) {vec2 t=a;a=b;b=t;}
    vec2 edge=b-a;
    float side=receiverCoverageCross(edge,opposite-a),value=receiverCoverageCross(edge,p-a);
    return side>0.0 ? value>=0.0 : side<0.0 && value<=0.0;
}

bool receiverSurfaceCovered(vec3 receiver) {
    if (planar.y>0.5 || !receiverCoverageFinite(receiver)) return false;
    for (uint body=0u;body<2u;++body) {
        WaterReceiverParams p=waterReceivers[body];
        if (p.extent.w==0u || p.extent.x<2u || p.extent.y<2u) continue;
        ivec2 cell;vec2 actualMin,actualMax;
        if (!receiverLocateCell(body,p,receiver.xz,vec2(1.0),cell,actualMin,actualMax)) continue;
        uint base=(uint(cell.y)*(p.extent.x-1u)+uint(cell.x))*p.extent.z;
        if (base>p.counts.y || p.extent.z>p.counts.y-base) return false;
        vec2 cellLo=p.grid.xy+vec2(cell)*p.grid.zw,cellHi=cellLo+p.grid.zw;
        vec2 allowance=max(vec2(1e-5),p.grid.zw*1e-4);
        bool found=false;float surfaceHeight=0.0;
        for (uint tri=0u;tri<4u;++tri) {
            if (tri*3u>=p.extent.z) continue;
            uvec3 ids=uvec3(receiverIndex(body,base+tri*3u),receiverIndex(body,base+tri*3u+1u),receiverIndex(body,base+tri*3u+2u));
            if (any(greaterThanEqual(ids,uvec3(p.counts.x)))) return false;
            if (ids.x==ids.y || ids.x==ids.z || ids.y==ids.z) continue;
            vec3 a=receiverVertex(body,ids.x),b=receiverVertex(body,ids.y),c=receiverVertex(body,ids.z);
            if (!receiverCoverageFinite(a) || !receiverCoverageFinite(b) || !receiverCoverageFinite(c) ||
                any(lessThan(a.xz,cellLo-allowance)) || any(greaterThan(a.xz,cellHi+allowance)) ||
                any(lessThan(b.xz,cellLo-allowance)) || any(greaterThan(b.xz,cellHi+allowance)) ||
                any(lessThan(c.xz,cellLo-allowance)) || any(greaterThan(c.xz,cellHi+allowance))) return false;
            vec2 e0=b.xz-a.xz,e1=c.xz-a.xz;
            float det=receiverCoverageCross(e0,e1);
            if (isnan(det) || isinf(det) || abs(det)<1e-10) return false;
            if (!receiverCoverageEdge(a.xz,b.xz,c.xz,receiver.xz) ||
                !receiverCoverageEdge(b.xz,c.xz,a.xz,receiver.xz) ||
                !receiverCoverageEdge(c.xz,a.xz,b.xz,receiver.xz)) continue;
            vec2 rel=receiver.xz-a.xz;
            float u=receiverCoverageCross(rel,e1)/det,v=receiverCoverageCross(e0,rel)/det;
            float y=a.y+u*(b.y-a.y)+v*(c.y-a.y);
            if (isnan(y) || isinf(y)) return false;
            if (found && abs(surfaceHeight-y)>1e-5) return false;
            found=true;surfaceHeight=y;
        }
        // Keep the interface and an uncertainty margin unattenuated.
        if (found) return receiver.y<surfaceHeight-1e-4;
        return false;
    }
    return false;
}
#endif
