#ifndef MGFX_WATER_RECEIVER_SUN_PATH_GLSL
#define MGFX_WATER_RECEIVER_SUN_PATH_GLSL

// Renderer-free geometry primitives for a receiver-to-water-surface SUN path.
// Caller supplies the final selected displayed triangles, not a mean plane or
// numerical field. Caller MUST attest that all mesh triangles stay within
// their indexed XZ cells and validate every loaded index and buffer extent.
// Otherwise an adjacent cell could overlap the ray without being inspected.
// The returned distance is not the camera/view attenuation distance.
const float WATER_SUN_MAX_DISTANCE = 16.0;
const uint WATER_SUN_MAX_CELLS = 8u;
const int WATER_SUN_REJECT = 0;
const int WATER_SUN_CONTINUE = 1;
const int WATER_SUN_HIT = 2;

bool waterSunFinite(float x) { return !isnan(x) && !isinf(x); }
bool waterSunFinite2(vec2 v) { return !any(isnan(v)) && !any(isinf(v)); }
bool waterSunFinite3(vec3 v) { return !any(isnan(v)) && !any(isinf(v)); }
float waterSunCross2(vec2 a,vec2 b) { return a.x*b.y-a.y*b.x; }

struct WaterSunWalk {
    vec3 origin;
    vec3 direction; // normalized; t is in world metres
    vec2 gridOrigin;
    vec2 cellSize;
    ivec2 cells;
    ivec2 cell;
    float t;
    uint visited;
};

// Direction points from the receiver toward the refracted sun. This computes
// only a nominal hint: the selected mesh's actual corners determine ownership.
bool waterSunWalkBegin(vec3 origin,vec3 direction,vec2 gridOrigin,vec2 cellSize,
                       ivec2 cellCount,out WaterSunWalk walk) {
    if (!waterSunFinite3(origin) || !waterSunFinite3(direction) ||
        !waterSunFinite2(gridOrigin) || !waterSunFinite2(cellSize) ||
        any(lessThanEqual(cellSize,vec2(0.0))) || any(lessThanEqual(cellCount,ivec2(0)))) return false;
    float n2=dot(direction,direction);
    if (!waterSunFinite(n2) || n2<1e-12) return false;
    direction*=inversesqrt(n2);
    if (!waterSunFinite3(direction) || direction.y<=1e-5) return false;
    vec2 grid=(origin.xz-gridOrigin)/cellSize;
    if (!waterSunFinite2(grid) || any(lessThan(grid,vec2(-1.0))) ||
        any(greaterThan(grid,vec2(cellCount)+1.0))) return false;
    walk.origin=origin; walk.direction=direction; walk.gridOrigin=gridOrigin;
    walk.cellSize=cellSize; walk.cells=cellCount;
    walk.cell=clamp(ivec2(floor(grid)),ivec2(0),cellCount-ivec2(1));
    walk.t=0.0; walk.visited=0u; return true;
}

// One interval at a time. Exact corner crossings advance both axes; distinct
// crossing times retain the intervening cell. False means outside the grid,
// nonfinite or nonadvancing arithmetic, or either hard cap.
bool waterSunWalkNextBounds(inout WaterSunWalk walk,vec2 actualMin,vec2 actualMax,
                            out ivec2 cell,out float begin,out float end) {
    if (walk.visited>=WATER_SUN_MAX_CELLS || walk.t>=WATER_SUN_MAX_DISTANCE ||
        any(lessThan(walk.cell,ivec2(0))) || any(greaterThanEqual(walk.cell,walk.cells)) ||
        !waterSunFinite2(actualMin) || !waterSunFinite2(actualMax) ||
        any(lessThanEqual(actualMax,actualMin))) return false;
    vec2 delta=walk.direction.xz;
    vec2 boundary=vec2(delta.x>0.0?actualMax.x:actualMin.x,
                       delta.y>0.0?actualMax.y:actualMin.y);
    float tx=abs(delta.x)>1e-12 ? (boundary.x-walk.origin.x)/delta.x : 1e30;
    float tz=abs(delta.y)>1e-12 ? (boundary.y-walk.origin.z)/delta.y : 1e30;
    if (!waterSunFinite(tx) || !waterSunFinite(tz) || tx<=walk.t || tz<=walk.t) return false;
    float boundaryT=min(tx,tz);
    cell=walk.cell; begin=walk.t; end=min(boundaryT,WATER_SUN_MAX_DISTANCE);
    if (!(end>begin)) return false;
    walk.t=end; ++walk.visited;
    if (boundaryT<WATER_SUN_MAX_DISTANCE) {
        if (tx<=tz) walk.cell.x+=delta.x>0.0?1:-1;
        if (tz<=tx) walk.cell.y+=delta.y>0.0?1:-1;
    }
    return true;
}

// Only suitable when the mesh is exactly on the supplied mathematical grid.
// Float-exported meshes must instead provide their actual cell corner bounds.
bool waterSunWalkNext(inout WaterSunWalk walk,out ivec2 cell,out float begin,out float end) {
    vec2 lo=walk.gridOrigin+vec2(walk.cell)*walk.cellSize;
    return waterSunWalkNextBounds(walk,lo,lo+walk.cellSize,cell,begin,end);
}

// Clip a linear barycentric weight >= 0 to [lo,hi]. Exact gap comparisons
// deliberately reject uncertain joins rather than bridge a dry hole.
bool waterSunClip(float intercept,float slope,inout float lo,inout float hi,inout bool valid) {
    if (!waterSunFinite(intercept) || !waterSunFinite(slope)) {valid=false;return false;}
    if (slope==0.0) return intercept>=0.0;
    float crossing=-intercept/slope;
    if (!waterSunFinite(crossing)) {valid=false;return false;}
    if (slope>0.0) lo=max(lo,crossing); else hi=min(hi,crossing);
    return lo<=hi;
}

// Both triangles sharing an edge evaluate the SAME ordered endpoints before
// taking the ratio. This removes third-vertex-dependent rounding at their
// common crossing without bridging unrelated or genuinely uncovered gaps.
bool waterSunClipEdge(vec2 a,vec2 b,vec2 opposite,vec2 origin,vec2 direction,
                      inout float lo,inout float hi,inout bool valid) {
    if (a.x>b.x || (a.x==b.x && a.y>b.y)) {vec2 t=a;a=b;b=t;}
    vec2 edge=b-a;
    float side=waterSunCross2(edge,opposite-a);
    if (!waterSunFinite(side) || side==0.0) {valid=false;return false;}
    float sign=side>0.0 ? 1.0 : -1.0;
    float intercept=sign*waterSunCross2(edge,origin-a);
    float slope=sign*waterSunCross2(edge,direction);
    // The outer grid edges are axis aligned. Use the same coordinate ratio
    // as the DDA, so its boundary and this triangle edge are bit-identical.
    if ((edge.x==0.0 || edge.y==0.0) && slope!=0.0) {
        float crossing=edge.x==0.0 ? (a.x-origin.x)/direction.x : (a.y-origin.y)/direction.y;
        if (!waterSunFinite(crossing)) {valid=false;return false;}
        if (slope>0.0) lo=max(lo,crossing); else hi=min(hi,crossing);
        return lo<=hi;
    }
    return waterSunClip(intercept,slope,lo,hi,valid);
}

// Up to four triangles in the current cell (two for the uncut path). `present`
// is false for repeated-index placeholders; any other malformed geometry is a
// rejection. Intervals are merged only when they touch/overlap, and overlapping
// planes must agree within 1e-5 m. This small numerical tolerance is not a
// physical precision claim. A tiny unsupported gap remains a rejection.
int waterSunResolveCell(vec3 origin,vec3 direction,float begin,float end,
                        vec3 vertices[12],bool present[4],out float hitDistance) {
    if (!waterSunFinite3(origin) || !waterSunFinite3(direction) || direction.y<=1e-5 ||
        !waterSunFinite(dot(direction,direction)) || abs(dot(direction,direction)-1.0)>1e-4 ||
        !waterSunFinite(begin) || !waterSunFinite(end) || begin<0.0 || end<=begin ||
        end>WATER_SUN_MAX_DISTANCE) return WATER_SUN_REJECT;
    float lo[4],hi[4],gap0[4],gapSlope[4]; int count=0;
    float firstHit=end+1.0;
    for (int i=0;i<4;++i) {
        if (!present[i]) continue;
        vec3 a=vertices[i*3],b=vertices[i*3+1],c=vertices[i*3+2];
        if (!waterSunFinite3(a) || !waterSunFinite3(b) || !waterSunFinite3(c)) return WATER_SUN_REJECT;
        vec2 e0=b.xz-a.xz,e1=c.xz-a.xz,p=origin.xz-a.xz,d=direction.xz;
        float det=waterSunCross2(e0,e1);
        if (!waterSunFinite(det) || abs(det)<1e-10) return WATER_SUN_REJECT;
        float u0=waterSunCross2(p,e1)/det,du=waterSunCross2(d,e1)/det;
        float v0=waterSunCross2(e0,p)/det,dv=waterSunCross2(e0,d)/det;
        float w0=1.0-u0-v0,dw=-du-dv;
        if (!waterSunFinite(u0) || !waterSunFinite(du) || !waterSunFinite(v0) ||
            !waterSunFinite(dv) || !waterSunFinite(w0) || !waterSunFinite(dw)) return WATER_SUN_REJECT;
        float l=begin,h=end;
        bool validClip=true;
        bool inside=waterSunClipEdge(a.xz,b.xz,c.xz,origin.xz,d,l,h,validClip) &&
            waterSunClipEdge(b.xz,c.xz,a.xz,origin.xz,d,l,h,validClip) &&
            waterSunClipEdge(c.xz,a.xz,b.xz,origin.xz,d,l,h,validClip);
        if (!validClip) return WATER_SUN_REJECT;
        if (!inside) continue;
        float g0=a.y+u0*(b.y-a.y)+v0*(c.y-a.y)-origin.y;
        float dg=du*(b.y-a.y)+dv*(c.y-a.y)-direction.y;
        if (!waterSunFinite(g0) || !waterSunFinite(dg)) return WATER_SUN_REJECT;
        lo[count]=l;hi[count]=h;gap0[count]=g0;gapSlope[count]=dg;
        if (dg<0.0) {
            float hit=-g0/dg;
            if (waterSunFinite(hit) && hit>0.0 && hit>=l && hit<=h) firstHit=min(firstHit,hit);
        }
        ++count;
    }
    if (count==0) return WATER_SUN_REJECT;
    // Reject overlapping layers with incompatible heights, including shared
    // edges. This is not a general multilayer-medium selection algorithm.
    for (int i=0;i<count;++i) for (int j=i+1;j<count;++j) {
        float a=max(lo[i],lo[j]),b=min(hi[i],hi[j]);
        if (a<=b) {
            float ia=gap0[i]+gapSlope[i]*a,ja=gap0[j]+gapSlope[j]*a;
            float ib=gap0[i]+gapSlope[i]*b,jb=gap0[j]+gapSlope[j]*b;
            if (!waterSunFinite(ia) || !waterSunFinite(ja) || !waterSunFinite(ib) || !waterSunFinite(jb) ||
                abs(ia-ja)>1e-5 || abs(ib-jb)>1e-5) return WATER_SUN_REJECT;
        }
    }
    // Extend coverage greedily. A missing interval, however short, rejects.
    float target=min(firstHit,end),covered=begin;
    for (int pass=0;pass<4;++pass) {
        float next=covered;
        for (int i=0;i<count;++i) if (lo[i]<=covered && hi[i]>=covered) {
            float g=gap0[i]+gapSlope[i]*covered;
            if (!waterSunFinite(g) || g<0.0 || (begin==0.0 && covered==0.0 && g==0.0))
                return WATER_SUN_REJECT;
            next=max(next,hi[i]);
        }
        if (next>=target) {
            if (firstHit<=end) { hitDistance=firstHit; return WATER_SUN_HIT; }
            return WATER_SUN_CONTINUE;
        }
        if (next<=covered) return WATER_SUN_REJECT;
        covered=next;
    }
    return WATER_SUN_REJECT;
}
#endif
