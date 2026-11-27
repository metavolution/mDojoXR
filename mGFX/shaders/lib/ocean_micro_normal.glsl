#ifndef MGFX_OCEAN_MICRO_NORMAL_GLSL
#define MGFX_OCEAN_MICRO_NORMAL_GLSL
// Shared near/far ocean shading detail. These sub-metre waves are explicitly
// presentation-only; canonical offshore bands, coast flux and displacement are
// untouched. World coordinates and supplied phase keep the horizon coherent.
// Pixel-footprint attenuation removes unresolved slopes; their lost variance
// contributes to roughness instead of flickering specular highlights.
vec3 oceanMicroNormal(vec3 normal,vec2 worldXZ,vec3 wind,float time,
                      out float unresolvedVariance) {
    float speed=length(wind.xz);
    vec2 direction=speed>1.e-5 ? wind.xz/speed : vec2(1.0,0.0);
    vec2 across=vec2(-direction.y,direction.x);
    float strength=clamp(speed/6.0,0.0,1.0);
    vec2 slope=vec2(0.0);
    unresolvedVariance=0.0;
    const vec3 wavelengths=vec3(.9,.43,.19);
    const vec3 steepness=vec3(.08,.045,.025);
    for(int i=0;i<3;++i) {
        float angle=(float(i)-1.0)*.47;
        vec2 axis=direction*cos(angle)+across*sin(angle);
        float k=6.28318530718/wavelengths[i];
        float phase=k*dot(worldXZ,axis)-sqrt(9.81*k)*time+float(i)*2.39996323;
        float footprint=length(vec2(dFdx(phase),dFdy(phase)));
        float resolved=exp(-.5*footprint*footprint);
        float amplitude=steepness[i]*strength;
        slope+=axis*(amplitude*cos(phase)*resolved);
        unresolvedVariance+=.5*amplitude*amplitude*(1.0-resolved*resolved);
    }
    return normalize(normal-vec3(slope.x,0.0,slope.y)*abs(normal.y));
}
#endif
