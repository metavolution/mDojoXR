#ifndef MGFX_WATER_FOAM_DETAIL_GLSL
#define MGFX_WATER_FOAM_DETAIL_GLSL
// Appearance modulation of an accepted transported foam observation. No foam
// is created on a zero-coverage surface. Each octave fades to its area mean
// when its world-space frequency becomes smaller than a pixel footprint.
float waterFoamPattern(vec2 p) {
    vec2 phase=vec2(dot(p,vec2(5.3,1.7)),dot(p,vec2(-2.1,6.1)));
    vec2 footprint=vec2(length(vec2(dFdx(phase.x),dFdy(phase.x))),
                        length(vec2(dFdx(phase.y),dFdy(phase.y))));
    vec2 waves=sin(phase)*exp(-0.5*footprint*footprint);
    return 0.5+0.25*(waves.x+waves.y);
}
vec2 waterFoamComplexMultiply(vec2 a,vec2 b) { return vec2(a.x*b.x-a.y*b.y,a.x*b.y+a.y*b.x); }
float waterFoamAdvectedPattern(vec4 materialPhase,float dx,float dz,out float coherence) {
    vec2 rawX=materialPhase.xy,rawZ=materialPhase.zw;
    float lx=length(rawX),lz=length(rawZ);
    coherence=smoothstep(0.08,0.3,min(lx,lz));
    vec2 x=lx>1e-5 ? rawX/lx : vec2(1,0),z=lz>1e-5 ? rawZ/lz : vec2(1,0);
    vec2 x2=waterFoamComplexMultiply(x,x),x4=waterFoamComplexMultiply(x2,x2);
    vec2 x8=waterFoamComplexMultiply(x4,x4),x12=waterFoamComplexMultiply(x8,x4);
    vec2 x16=waterFoamComplexMultiply(x8,x8),x32=waterFoamComplexMultiply(x16,x16);
    vec2 z2=waterFoamComplexMultiply(z,z),z3=waterFoamComplexMultiply(z2,z);
    vec2 z4=waterFoamComplexMultiply(z2,z2),z8=waterFoamComplexMultiply(z4,z4);
    vec2 z16=waterFoamComplexMultiply(z8,z8),z24=waterFoamComplexMultiply(z16,z8);
    vec2 p1=waterFoamComplexMultiply(x4,z3);
    vec2 p2=waterFoamComplexMultiply(x12,vec2(z8.x,-z8.y));
    vec2 p3=waterFoamComplexMultiply(x32,z24);
    float a1=exp(-0.5*pow(4.0*dx+3.0*dz,2.0));
    float a2=exp(-0.5*pow(12.0*dx+8.0*dz,2.0));
    float a3=exp(-0.5*pow(32.0*dx+24.0*dz,2.0));
    return clamp(0.5+0.22*p1.y*a1+0.18*p2.y*a2+0.10*p3.y*a3,0.0,1.0);
}
// Native water may supply its selected accepted-observation time. Untagged
// callers retain the legacy view clock, including other hosts' extraData.
float waterPresentationTime(float time,vec4 drawData) {
    if(drawData.z==12345.0 && drawData.w==-23456.0 && !isnan(drawData.y) && !isinf(drawData.y))
        return max(drawData.y,0.0);
    return time;
}
float waterFoamCoverage(float publishedCoverage,vec2 worldXZ,vec3 wind,float time,vec4 materialPhase,float flowWeight,vec4 drawData) {
    float coverage=clamp(publishedCoverage,0.0,1.0);
    time=waterPresentationTime(time,drawData);
    // Wind drift is only a fallback for bodies without flow coordinates and
    // for the shared outer seam; accepted coastal detail uses the flow field.
    vec2 p=worldXZ-wind.xz*(0.035*time);
    float pattern=0.65*waterFoamPattern(p)+0.35*waterFoamPattern(p*3.7+vec2(1.7,4.1));
    // Derivatives run before the conditional so neighboring fragments remain
    // defined at the transition between flow-driven and fallback detail.
    float dx=max(length(dFdx(materialPhase.xy)),length(dFdy(materialPhase.xy)));
    float dz=max(length(dFdx(materialPhase.zw)),length(dFdy(materialPhase.zw)));
    if(flowWeight>0.0) {
        float coherence=0.0;
        float advected=waterFoamAdvectedPattern(materialPhase,dx,dz,coherence);
        pattern=mix(pattern,advected,clamp(flowWeight,0.0,1.0)*coherence);
    }
    return coverage*mix(0.35,1.0,pattern);
}
#endif
