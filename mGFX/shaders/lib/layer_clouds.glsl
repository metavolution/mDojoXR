#ifndef MGFX_LAYER_CLOUDS_GLSL
#define MGFX_LAYER_CLOUDS_GLSL
// Bounded presentation-only cloud sheet. The same world-space field supplies
// sky coverage and directional-light attenuation; it never evolves weather or
// canonical water. windParams.w is the explicit deformation/environment phase.
float layerCloudHash(vec2 p) {
    vec3 q=fract(vec3(p.x,p.y,p.x)*.1031);
    q+=dot(q,q.yzx+33.33);
    return fract((q.x+q.y)*q.z);
}
float layerCloudNoise(vec2 p) {
    vec2 i=floor(p),f=fract(p);f=f*f*(3.0-2.0*f);
    return mix(mix(layerCloudHash(i),layerCloudHash(i+vec2(1,0)),f.x),
        mix(layerCloudHash(i+vec2(0,1)),layerCloudHash(i+vec2(1,1)),f.x),f.y);
}
float layerCloudOpacity(vec2 xz,vec3 wind,float phase,float coverage) {
    if(!(coverage>.001))return 0.0;
    vec2 p=(xz-wind.xz*phase*.3)/420.0;
    float n=.57*layerCloudNoise(p)+.28*layerCloudNoise(p*2.0)+.15*layerCloudNoise(p*4.0);
    return smoothstep(1.0-clamp(coverage,0.0,1.0),1.16-clamp(coverage,0.0,1.0),n);
}
float layerCloudSunVisibility(vec3 world,vec3 toSun,vec3 wind,float phase,float coverage) {
    if(!(coverage>.001)||toSun.y<=.03||world.y>=650.0)return 1.0;
    vec2 projected=world.xz+toSun.xz*((650.0-world.y)/toSun.y);
    return 1.0-.65*layerCloudOpacity(projected,wind,phase,coverage);
}
#endif
