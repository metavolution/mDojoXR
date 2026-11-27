#ifndef MGFX_PLANAR_REFLECTION_GLSL
#define MGFX_PLANAR_REFLECTION_GLSL

// Planar-image perturbation is a bounded screen-space approximation. No scene
// depth is available for the reflection, so distance from the eye to the water
// is used as a 2–32 m proxy, not claimed as distance to reflected geometry.
// The final lookup must remain inside the real image footprint: never clamp a
// perturbed offscreen ray onto an unrelated edge texel.
bool planarFinite1(float x) {return !isnan(x) && !isinf(x);}
bool planarFinite2(vec2 x) {return !any(isnan(x)) && !any(isinf(x));}
bool planarFinite3(vec3 x) {return !any(isnan(x)) && !any(isinf(x));}
bool planarFinite4(vec4 x) {return !any(isnan(x)) && !any(isinf(x));}
vec3 planarMirrorPoint(vec3 p,float plane) {return vec3(p.x,2.0*plane-p.y,p.z);}
bool planarProject(mat4 vp,vec3 p,out vec2 uv) {
    vec4 clip=vp*vec4(p,1.0);
    if (!planarFinite4(clip) || clip.w<=1e-4) return false;
    uv=clip.xy/clip.w*0.5+0.5;
    return planarFinite2(uv);
}

// `imageUV` is in physical texture coordinates; `reflectedRay` is suitable for
// the same sky fallback. An explicit false return means use environment/sky.
// `perturb` can disable the wave-dependent offset for an A/B comparison.
bool planarReflectionCoordinates(mat4 vp,vec3 eye,vec3 point,vec3 normal,float plane,
                                 vec2 imageScale,ivec2 imageExtent,bool perturb,
                                 out vec2 imageUV,out vec3 reflectedRay) {
    if (!planarFinite3(eye) || !planarFinite3(point) || !planarFinite3(normal) ||
        !planarFinite1(plane) || !planarFinite2(imageScale) ||
        any(lessThanEqual(imageScale,vec2(0.0))) || any(greaterThan(imageScale,vec2(1.0))) ||
        any(lessThanEqual(imageExtent,ivec2(0)))) return false;
    vec3 viewDelta=point-eye;
    float viewLength=length(viewDelta),normalLength=length(normal);
    if (!planarFinite1(viewLength) || !planarFinite1(normalLength) ||
        viewLength<=1e-4 || normalLength<=1e-4) return false;
    vec3 incident=viewDelta/viewLength;
    vec3 flatRay=reflect(incident,vec3(0.0,1.0,0.0));
    vec3 waveRay=reflect(incident,normal/normalLength);
    reflectedRay=perturb ? waveRay : flatRay;
    if (!planarFinite3(reflectedRay) || reflectedRay.y<=1e-4) return false;
    // Beyond 20 degrees the one-plane depth proxy is too unconstrained; use
    // the environment instead of extrapolating a remote reflected object.
    if (perturb && dot(flatRay,waveRay)<0.9396926) return false;
    vec2 center;
    if (!planarProject(vp,planarMirrorPoint(point,plane),center)) return false;
    if (perturb) {
        float proxyDistance=clamp(viewLength,2.0,32.0);
        vec2 flatEnd,waveEnd;
        if (!planarProject(vp,planarMirrorPoint(point+flatRay*proxyDistance,plane),flatEnd) ||
            !planarProject(vp,planarMirrorPoint(point+waveRay*proxyDistance,plane),waveEnd)) return false;
        vec2 offset=waveEnd-flatEnd;
        float magnitude=length(offset);
        if (!planarFinite1(magnitude)) return false;
        // A finite cap limits unstable grazing-angle and near-plane movement.
        if (magnitude>0.035) offset*=0.035/magnitude;
        center+=offset;
    }
    imageUV=center*imageScale;
    vec2 halfTexel=0.5/vec2(imageExtent);
    return planarFinite2(imageUV) && all(greaterThanEqual(imageUV,halfTexel)) &&
           all(lessThanEqual(imageUV,imageScale-halfTexel));
}

vec3 planarReflectionTap(sampler2D image,vec2 imageUV,vec2 imageScale,vec3 sky) {
    vec2 halfTexel=0.5/vec2(textureSize(image,0));
    if (!planarFinite2(imageUV) || any(lessThan(imageUV,halfTexel)) ||
        any(greaterThan(imageUV,imageScale-halfTexel))) return sky;
    // Coordinate and tap rejection are fragment-varying. Implicit texture
    // derivatives are undefined here; the reflection owns exactly one mip.
    vec4 sampleColor=textureLod(image,imageUV,0.0);
    if (!planarFinite4(sampleColor)) return sky;
    float coverage=clamp(sampleColor.a,0.0,1.0);
    // The target stores premultiplied HDR over clear coverage. Preserve tiny
    // covered highlights without unpremultiplying through an arbitrary floor.
    return sampleColor.rgb+sky*(1.0-coverage);
}

// One existing LOD0 sample at tiny footprint, otherwise four bounded taps.
// Premultiplied coverage is composed against sky per tap, including offscreen
// taps. This is an image-space filter, not a prefiltered microfacet lobe.
vec3 planarFilteredRadiance(sampler2D image,vec2 imageUV,vec2 imageScale,
                            float roughness,vec3 sky) {
    if (!planarFinite1(roughness)) return sky;
    float r=clamp(roughness,0.0,1.0);
    float radius=1.5*r*r;
    if (radius<=0.25) return planarReflectionTap(image,imageUV,imageScale,sky);
    vec2 texel=1.0/vec2(textureSize(image,0));
    vec2 dx=vec2(radius*texel.x,0.0),dy=vec2(0.0,radius*texel.y);
    return 0.25*(planarReflectionTap(image,imageUV+dx,imageScale,sky)+
                 planarReflectionTap(image,imageUV-dx,imageScale,sky)+
                 planarReflectionTap(image,imageUV+dy,imageScale,sky)+
                 planarReflectionTap(image,imageUV-dy,imageScale,sky));
}
#endif
