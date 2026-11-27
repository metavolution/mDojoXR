#ifndef MGFX_WATER_OPTICS_GLSL
#define MGFX_WATER_OPTICS_GLSL

// Presentation-only height-field optics. All resources/transforms are explicit;
// no domain solver, application clocks, material layout or view globals here.
#include "media_depth.glsl"

bool projectWaterPoint(mat4 viewProjection, vec3 point, out vec2 uv) {
    vec4 clip = viewProjection * vec4(point, 1.0);
    if (any(isnan(clip)) || any(isinf(clip)) || clip.w <= 1.0e-4) return false;
    vec3 ndc = clip.xyz / clip.w;
    uv = ndc.xy * 0.5 + 0.5;
    return ndc.z >= 0.0 && ndc.z < 1.0 &&
           all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
}

bool waterReceiverWithExtent(mat4 inverseViewProjection, sampler2D opaqueDepthMap, ivec2 extent,
                             vec2 uv, vec3 surface, vec3 viewRay, vec3 normal, out vec3 receiver) {
    if (any(lessThanEqual(extent, ivec2(1))) || any(isnan(uv)) || any(isinf(uv)) ||
        any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) ||
        any(isnan(surface)) || any(isinf(surface)) ||
        any(isnan(viewRay)) || any(isinf(viewRay)) ||
        any(isnan(normal)) || any(isinf(normal))) return false;
    ivec2 pixel = clamp(ivec2(uv * vec2(extent)), ivec2(0), extent - 1);
    float depth = texelFetch(opaqueDepthMap, pixel, 0).r;
    if (isnan(depth) || isinf(depth) || depth < 0.0 || depth >= 1.0) return false;
    vec2 depthUV = (vec2(pixel) + 0.5) / vec2(extent);
    if (!reconstructMediaWorldPoint(inverseViewProjection, depthUV, depth, receiver))
        return false;
    vec3 below = receiver - surface;
    // Reject foreground silhouettes and receivers above the local water plane.
    // This local tangent-plane guard is conservative on strongly curved waves.
    return dot(below, viewRay) > 0.001 && dot(below, normal) < 0.001;
}

bool waterReceiver(mat4 inverseViewProjection, sampler2D opaqueDepthMap, vec2 uv, vec3 surface, vec3 viewRay, vec3 normal,
                   out vec3 receiver) {
    return waterReceiverWithExtent(inverseViewProjection, opaqueDepthMap, textureSize(opaqueDepthMap, 0),
                                   uv, surface, viewRay, normal, receiver);
}

// An RG interval encloses all four completed-opaque raster depths. 0 is an
// invalid/discontinuous observation, 1 fails the conservative water-plane or
// forward predicate, and 2 admits a bounded center representative. The eight
// projective box corners bound every sample location/depth when homogeneous w
// retains one sign. This certifies neither object identity nor an intersection.
bool waterIntervalUnproject(vec4 h, out vec3 point) {
    if (any(isnan(h)) || any(isinf(h)) || abs(h.w)<1.0e-7) return false;
    point=h.xyz/h.w;
    return !any(isnan(point)) && !any(isinf(point));
}

// Sufficient acceptance only. This engineering margin bounds ordinary FP32
// reassociation; it is not a cross-driver exact-rounding guarantee. Extreme,
// nonfinite and near-boundary inputs retain the original corner evaluation.
bool waterIntervalFastAccept(vec4 nearH, vec4 depthSpan, vec4 stepX, vec4 stepY,
                             vec3 surface, vec3 viewRay, vec3 normal) {
    const float rounding=64.0*1.1920928955078125e-7;
    vec4 h=nearH+0.5*depthSpan;
    vec4 a=0.5*stepX,b=0.5*stepY,c=0.5*depthSpan;
    vec4 magnitude=abs(nearH)+abs(stepX)+abs(stepY)+abs(depthSpan);
    if (any(isnan(magnitude)) || any(isinf(magnitude)) || any(isnan(h)) || any(isinf(h))) return false;
    float radius=abs(a.w)+abs(b.w)+abs(c.w);
    float minW=abs(h.w)-radius,maxW=abs(h.w)+radius;
    if (isnan(minW) || isinf(minW) || isnan(maxW) || isinf(maxW) ||
        minW<=1.0e-6+rounding*magnitude.w || maxW>=1.0e6 || maxW/minW>64.0 ||
        max(magnitude.x,max(magnitude.y,magnitude.z))>1.0e12*minW ||
        max(abs(surface.x),max(abs(surface.y),abs(surface.z)))>1.0e12) return false;
    float direction=sign(h.w);
    vec3 forward=viewRay, below=-normal;
    vec4 forwardPlane=vec4(forward,-dot(forward,surface)-0.001);
    vec4 belowPlane=vec4(below,-dot(below,surface));
    float forwardMargin=direction*dot(forwardPlane,h)-abs(dot(forwardPlane,a))-
        abs(dot(forwardPlane,b))-abs(dot(forwardPlane,c));
    float belowMargin=direction*dot(belowPlane,h)-abs(dot(belowPlane,a))-
        abs(dot(belowPlane,b))-abs(dot(belowPlane,c));
    float forwardError=rounding*(dot(abs(forward),magnitude.xyz)+
        (dot(abs(forward),abs(surface))+0.001)*magnitude.w)+1.0e-30;
    float belowError=rounding*(dot(abs(below),magnitude.xyz)+
        dot(abs(below),abs(surface))*magnitude.w)+1.0e-30;
    if (isnan(forwardMargin) || isinf(forwardMargin) || isnan(belowMargin) || isinf(belowMargin) ||
        isnan(forwardError) || isinf(forwardError) || isnan(belowError) || isinf(belowError)) return false;
    return forwardMargin>forwardError && belowMargin>belowError;
}

int waterIntervalReceiverStatusImpl(mat4 inverseViewProjection, ivec2 extent, ivec2 pixel,
                                vec2 depths, vec3 surface, vec3 viewRay, vec3 normal, bool needBounds,
                                out vec3 receiver, out float nearDistance, out float farDistance) {
    receiver=vec3(0.0); nearDistance=0.0; farDistance=0.0;
    if (any(lessThanEqual(extent,ivec2(1))) || any(lessThan(pixel,ivec2(0))) ||
        any(greaterThanEqual(pixel,extent)) || any(isnan(depths)) || any(isinf(depths)) ||
        depths.x<0.0 || depths.y<depths.x || depths.y>=1.0 ||
        any(isnan(surface)) || any(isinf(surface)) || any(isnan(viewRay)) || any(isinf(viewRay)) ||
        any(isnan(normal)) || any(isinf(normal)) || dot(viewRay,viewRay)<0.99 || dot(viewRay,viewRay)>1.01 ||
        dot(normal,normal)<0.99 || dot(normal,normal)>1.01) return 0;
    vec2 centerUV=(vec2(pixel)+0.5)/vec2(extent);
    // In homogeneous coordinates the inverse projection is affine in pixel
    // position and depth. Reuse its column increments for the five center
    // observations and eight corners, keeping every original validity test.
    vec4 nearH=inverseViewProjection*vec4(centerUV*2.0-1.0,depths.x,1.0);
    vec4 depthSpan=inverseViewProjection[2]*(depths.y-depths.x);
    vec4 stepX=inverseViewProjection[0]*(2.0/float(extent.x));
    vec4 stepY=inverseViewProjection[1]*(2.0/float(extent.y));
    vec4 middleH=nearH+0.5*depthSpan;
    vec3 nearCenter,farCenter,center,xNeighbor,yNeighbor;
    if (!waterIntervalUnproject(nearH,nearCenter) ||
        !waterIntervalUnproject(nearH+depthSpan,farCenter) ||
        !waterIntervalUnproject(middleH,center) ||
        !waterIntervalUnproject(middleH+stepX,xNeighbor) ||
        !waterIntervalUnproject(middleH+stepY,yNeighbor)) return 0;
    // Metres: allow twice the world-space pixel footprint plus 5 mm, capped
    // at 5 cm. This intentionally rejects uncertain steep/discontinuous edges.
    float footprint=max(length(xNeighbor-center),length(yNeighbor-center));
    float spread=length(farCenter-nearCenter);
    if (isnan(footprint) || isinf(footprint) || isnan(spread) || isinf(spread) ||
        spread>min(0.05,0.005+2.0*footprint)) return 0;
    if (!needBounds && waterIntervalFastAccept(nearH,depthSpan,stepX,stepY,surface,viewRay,normal)) {
        receiver=center;
        return 2;
    }
    float minimum=3.402823e38, maximum=-3.402823e38, wSign=0.0;
    for (int z=0;z<2;++z) for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
        vec4 h=nearH+(float(x)-0.5)*stepX+(float(y)-0.5)*stepY+float(z)*depthSpan;
        if (any(isnan(h)) || any(isinf(h)) || abs(h.w)<1.0e-7) return 0;
        float currentSign=sign(h.w);
        if (wSign!=0.0 && currentSign!=wSign) return 0;
        wSign=currentSign;
        vec3 point=h.xyz/h.w;
        if (any(isnan(point)) || any(isinf(point))) return 0;
        float distance=dot(point-surface,viewRay), side=dot(point-surface,normal);
        if (isnan(distance) || isinf(distance) || isnan(side) || isinf(side)) return 0;
        if (distance<=0.001 || side>=0.0) return 1;
        minimum=min(minimum,distance); maximum=max(maximum,distance);
    }
    receiver=center; nearDistance=minimum; farDistance=maximum;
    return 2;
}

int waterIntervalReceiverStatus(mat4 inverseViewProjection, ivec2 extent, ivec2 pixel,
                                vec2 depths, vec3 surface, vec3 viewRay, vec3 normal,
                                out vec3 receiver, out float nearDistance, out float farDistance) {
    return waterIntervalReceiverStatusImpl(inverseViewProjection,extent,pixel,depths,
        surface,viewRay,normal,true,receiver,nearDistance,farDistance);
}

bool waterReceiverWithExtent(mat4 inverseViewProjection, sampler2D opaqueDepthMap, ivec2 extent,
                             vec2 uv, vec3 surface, vec3 viewRay, vec3 normal,
                             bool intervalDepth, out vec3 receiver) {
    if (!intervalDepth) return waterReceiverWithExtent(inverseViewProjection,opaqueDepthMap,extent,
        uv,surface,viewRay,normal,receiver);
    if (any(lessThanEqual(extent,ivec2(1))) || any(isnan(uv)) || any(isinf(uv)) ||
        any(lessThan(uv,vec2(0.0))) || any(greaterThan(uv,vec2(1.0)))) return false;
    ivec2 pixel=clamp(ivec2(uv*vec2(extent)),ivec2(0),extent-1);
    float nearDistance,farDistance;
    return waterIntervalReceiverStatusImpl(inverseViewProjection,extent,pixel,
        texelFetch(opaqueDepthMap,pixel,0).rg,surface,viewRay,normal,false,receiver,nearDistance,farDistance)==2;
}

// Exact same-pixel opaque depth is a separate observation from a certified
// refracted hit. Its camera-ray distance is only a near-contact approximation
// of the optical path and never certifies the rejected color footprint.
// Status is shared by beauty admission and read-only diagnostics:
// 0 invalid/unavailable observation, 1 foreground or not below the local plane,
// 2 camera interval outside the near-contact limit, 3 admitted.
int waterNearContactObservationStatus(mat4 inverseViewProjection, sampler2D opaqueDepthMap, ivec2 extent,
                                 vec2 uv, vec3 surface, vec3 viewRay, vec3 normal,
                                 out float cameraDistance, out float contactWeight) {
    cameraDistance=0.0; contactWeight=0.0;
    if (any(lessThanEqual(extent,ivec2(1))) || any(isnan(uv)) || any(isinf(uv)) ||
        any(lessThan(uv,vec2(0.0))) || any(greaterThanEqual(uv,vec2(1.0))) ||
        any(isnan(surface)) || any(isinf(surface)) || any(isnan(viewRay)) || any(isinf(viewRay)) ||
        any(isnan(normal)) || any(isinf(normal)) || dot(viewRay,viewRay)<0.99 || dot(viewRay,viewRay)>1.01 ||
        dot(normal,normal)<0.99 || dot(normal,normal)>1.01) return 0;
    ivec2 pixel=ivec2(uv*vec2(extent));
    float depth=texelFetch(opaqueDepthMap,pixel,0).r;
    if(isnan(depth) || isinf(depth) || depth<0.0 || depth>=1.0) return 0;
    vec3 receiver;
    vec2 depthUV=(vec2(pixel)+0.5)/vec2(extent);
    if(!reconstructMediaWorldPoint(inverseViewProjection,depthUV,depth,receiver)) return 0;
    vec3 delta=receiver-surface;
    float distance=dot(delta,viewRay), side=dot(delta,normal);
    if(isnan(distance) || isinf(distance) || isnan(side) || isinf(side)) return 0;
    if(distance<=0.0 || side>=0.0) return 1;
    if(distance>=0.1) return 2;
    cameraDistance=distance;
    contactWeight=1.0-smoothstep(0.02,0.1,distance);
    return 3;
}

int waterNearContactObservationStatus(mat4 inverseViewProjection, sampler2D opaqueDepthMap, ivec2 extent,
                                 vec2 uv, vec3 surface, vec3 viewRay, vec3 normal, bool intervalDepth,
                                 out float cameraDistance, out float contactWeight) {
    if (!intervalDepth) return waterNearContactObservationStatus(inverseViewProjection,opaqueDepthMap,
        extent,uv,surface,viewRay,normal,cameraDistance,contactWeight);
    cameraDistance=0.0; contactWeight=0.0;
    if (any(lessThanEqual(extent,ivec2(1))) || any(isnan(uv)) || any(isinf(uv)) ||
        any(lessThan(uv,vec2(0.0))) || any(greaterThanEqual(uv,vec2(1.0)))) return 0;
    ivec2 pixel=ivec2(uv*vec2(extent));
    vec3 receiver; float nearDistance,farDistance;
    int status=waterIntervalReceiverStatus(inverseViewProjection,extent,pixel,
        texelFetch(opaqueDepthMap,pixel,0).rg,surface,viewRay,normal,receiver,nearDistance,farDistance);
    if (status!=2) return status;
    if (farDistance>=0.1) return 2;
    cameraDistance=dot(receiver-surface,viewRay);
    contactWeight=1.0-smoothstep(0.02,0.1,cameraDistance);
    return 3;
}

bool waterNearContactObservation(mat4 inverseViewProjection, sampler2D opaqueDepthMap, ivec2 extent,
                                 vec2 uv, vec3 surface, vec3 viewRay, vec3 normal,
                                 out float cameraDistance, out float contactWeight) {
    return waterNearContactObservationStatus(inverseViewProjection,opaqueDepthMap,extent,
        uv,surface,viewRay,normal,cameraDistance,contactWeight)==3;
}

// Standard alpha blending has one destination multiplier. The midrange is
// the minimax scalar approximation to RGB transmission; fade it out before
// its per-channel absolute error exceeds 0.02.
bool waterNearContactTransmission(vec3 rgb, out float scalar, out float fidelity) {
    scalar=0.0; fidelity=0.0;
    if(any(isnan(rgb)) || any(isinf(rgb)) || any(lessThan(rgb,vec3(0.0))) || any(greaterThan(rgb,vec3(1.0)))) return false;
    float lo=min(rgb.r,min(rgb.g,rgb.b)),hi=max(rgb.r,max(rgb.g,rgb.b));
    scalar=0.5*(lo+hi);
    fidelity=1.0-smoothstep(0.015,0.02,0.5*(hi-lo));
    return fidelity>0.0;
}

// ScenePass linearly blits full-resolution HDR to floor-half-size mip 0.
// For an odd source extent its destination centers do not map to 2*p+0.5:
// the center's lower source texel advances by one in the latter half.
int waterBlitLowerTexel(int pixel, int sourceSize, int targetSize) {
    return 2 * pixel + ((sourceSize % 2 != 0 && pixel >= targetSize / 2) ? 1 : 0);
}

// Certify the depth peers contributing to the selected mip-0 point fetch.
// Equal extents identify the separately copied, one-to-one reference; floor-half
// identifies the linear-blit pyramid. This proves the receiver predicate, not
// object identity or an exact refracted-ray intersection. A centered odd
// blit lands on one source texel on that axis; adjacent weights are zero.
bool waterColorFootprintValid(mat4 inverseViewProjection, sampler2D opaqueDepthMap,
                              ivec2 depthExtent, ivec2 colorExtent, vec2 uv,
                              vec3 surface, vec3 viewRay, vec3 normal, out ivec2 colorPixel) {
    if (any(lessThanEqual(depthExtent, ivec2(1))) ||
        any(isnan(uv)) || any(isinf(uv)) || any(lessThan(uv, vec2(0.0))) ||
        any(greaterThan(uv, vec2(1.0)))) return false;

    if (!any(notEqual(colorExtent, depthExtent))) {
        colorPixel = clamp(ivec2(uv * vec2(colorExtent)), ivec2(0), colorExtent - 1);
        vec2 depthUV = (vec2(colorPixel) + 0.5) / vec2(depthExtent);
        vec3 receiver;
        return waterReceiverWithExtent(inverseViewProjection, opaqueDepthMap, depthExtent,
                                       depthUV, surface, viewRay, normal, receiver);
    }
    if (any(notEqual(colorExtent, max(depthExtent / 2, ivec2(1))))) return false;
    colorPixel = clamp(ivec2(uv * vec2(colorExtent)), ivec2(0), colorExtent - 1);
    ivec2 lower = ivec2(waterBlitLowerTexel(colorPixel.x, depthExtent.x, colorExtent.x),
                        waterBlitLowerTexel(colorPixel.y, depthExtent.y, colorExtent.y));
    ivec2 upper = min(lower + ivec2(1), depthExtent - 1);
    for (int axis = 0; axis < 2; ++axis) {
        if (depthExtent[axis] % 2 != 0 && colorExtent[axis] % 2 != 0 &&
            colorPixel[axis] == colorExtent[axis] / 2)
            upper[axis] = lower[axis];
    }
    // A linear blit has at most two source contributors per axis. The
    // centered odd-size case above reduces that count to one, never three.
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 pixel = lower + ivec2(x, y);
            if (any(greaterThan(pixel, upper))) continue;
            vec2 depthUV = (vec2(pixel) + 0.5) / vec2(depthExtent);
            vec3 receiver;
            if (!waterReceiverWithExtent(inverseViewProjection, opaqueDepthMap, depthExtent,
                                         depthUV, surface, viewRay, normal, receiver)) return false;
        }
    }
    return true;
}

bool waterColorFootprintValid(mat4 inverseViewProjection, sampler2D opaqueDepthMap,
                              ivec2 depthExtent, ivec2 colorExtent, vec2 uv,
                              vec3 surface, vec3 viewRay, vec3 normal, bool intervalDepth,
                              out ivec2 colorPixel) {
    if (!intervalDepth) return waterColorFootprintValid(inverseViewProjection,opaqueDepthMap,
        depthExtent,colorExtent,uv,surface,viewRay,normal,colorPixel);
    if (any(lessThanEqual(depthExtent,ivec2(1))) || any(isnan(uv)) || any(isinf(uv)) ||
        any(lessThan(uv,vec2(0.0))) || any(greaterThan(uv,vec2(1.0)))) return false;
    if (any(notEqual(colorExtent,depthExtent)) &&
        any(notEqual(colorExtent,max(depthExtent/2,ivec2(1))))) return false;
    colorPixel=clamp(ivec2(uv*vec2(colorExtent)),ivec2(0),colorExtent-1);
    ivec2 lower=colorPixel,upper=colorPixel;
    if (any(notEqual(colorExtent,depthExtent))) {
        lower=ivec2(waterBlitLowerTexel(colorPixel.x,depthExtent.x,colorExtent.x),
                    waterBlitLowerTexel(colorPixel.y,depthExtent.y,colorExtent.y));
        upper=min(lower+ivec2(1),depthExtent-1);
        for (int axis=0;axis<2;++axis)
            if (depthExtent[axis]%2!=0 && colorExtent[axis]%2!=0 &&
                colorPixel[axis]==colorExtent[axis]/2) upper[axis]=lower[axis];
    }
    for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
        ivec2 pixel=lower+ivec2(x,y);
        if (any(greaterThan(pixel,upper))) continue;
        vec2 depthUV=(vec2(pixel)+0.5)/vec2(depthExtent); vec3 receiver;
        if (!waterReceiverWithExtent(inverseViewProjection,opaqueDepthMap,depthExtent,
            depthUV,surface,viewRay,normal,true,receiver)) return false;
    }
    return true;
}

// RG depth certifies geometry; resolved color must independently be fully
// covered. RGB remains premultiplied coverage and is fetched without filtering.
bool waterIntervalColorCovered(vec4 captured) {
    return !any(isnan(captured)) && !any(isinf(captured)) && captured.a>=0.999 && captured.a<=1.0;
}

// Two bounded receiver-plane refinements, inspired by Clearwater's bottom-ray
// iterations. This is a screen-space estimate: it cannot discover hidden or
// offscreen geometry and is not a refracted-ray/mesh intersection search.
bool waterReceiverPathWithExtent(mat4 viewProjection, mat4 inverseViewProjection,
                                 sampler2D opaqueDepthMap, ivec2 depthExtent, vec2 fragUV,
                                 vec3 surface, vec3 viewRay, vec3 normal,
                                 vec3 refractedRay, out vec2 receiverUV, out float travel) {
    vec3 receiver;
    if (!waterReceiverWithExtent(inverseViewProjection, opaqueDepthMap, depthExtent, fragUV, surface, viewRay, normal, receiver)) return false;
    float forward = dot(refractedRay, viewRay);
    if (forward <= 0.15) return false;
    for (int i = 0; i < 2; ++i) {
        travel = dot(receiver - surface, viewRay) / forward;
        if (isnan(travel) || isinf(travel) || travel <= 0.0 || travel > 64.0)
            return false;
        if (!projectWaterPoint(viewProjection, surface + refractedRay * travel, receiverUV) ||
            !waterReceiverWithExtent(inverseViewProjection, opaqueDepthMap, depthExtent, receiverUV, surface, viewRay, normal, receiver)) return false;
    }
    // The final lookup and travel refer to the same selected receiver.
    travel = dot(receiver - surface, viewRay) / forward;
    return !isnan(travel) && !isinf(travel) && travel > 0.0 && travel <= 64.0;
}

bool waterReceiverPathWithExtent(mat4 viewProjection, mat4 inverseViewProjection,
                                 sampler2D opaqueDepthMap, ivec2 depthExtent, vec2 fragUV,
                                 vec3 surface, vec3 viewRay, vec3 normal,
                                 vec3 refractedRay, bool intervalDepth, out vec2 receiverUV, out float travel) {
    if (!intervalDepth) return waterReceiverPathWithExtent(viewProjection,inverseViewProjection,
        opaqueDepthMap,depthExtent,fragUV,surface,viewRay,normal,refractedRay,receiverUV,travel);
    vec3 receiver;
    if (!waterReceiverWithExtent(inverseViewProjection,opaqueDepthMap,depthExtent,fragUV,
        surface,viewRay,normal,true,receiver)) return false;
    // A certified receiver depends on its selected texel, not the fractional
    // UV within that texel. Reuse it when a refinement remains in that pixel.
    ivec2 receiverPixel=clamp(ivec2(fragUV*vec2(depthExtent)),ivec2(0),depthExtent-1);
    float forward=dot(refractedRay,viewRay);
    if (isnan(forward) || isinf(forward) || forward<=0.15) return false;
    for (int i=0;i<2;++i) {
        travel=dot(receiver-surface,viewRay)/forward;
        if (isnan(travel) || isinf(travel) || travel<=0.0 || travel>64.0) return false;
        if (!projectWaterPoint(viewProjection,surface+refractedRay*travel,receiverUV)) return false;
        ivec2 nextPixel=clamp(ivec2(receiverUV*vec2(depthExtent)),ivec2(0),depthExtent-1);
        if (any(notEqual(nextPixel,receiverPixel))) {
            if (!waterReceiverWithExtent(inverseViewProjection,opaqueDepthMap,depthExtent,receiverUV,
                surface,viewRay,normal,true,receiver)) return false;
            receiverPixel=nextPixel;
        }
    }
    travel=dot(receiver-surface,viewRay)/forward;
    return !isnan(travel) && !isinf(travel) && travel>0.0 && travel<=64.0;
}

bool waterReceiverPath(mat4 viewProjection, mat4 inverseViewProjection,
                       sampler2D opaqueDepthMap, vec2 fragUV, vec3 surface, vec3 viewRay, vec3 normal,
                       vec3 refractedRay, out vec2 receiverUV, out float travel) {
    return waterReceiverPathWithExtent(viewProjection, inverseViewProjection, opaqueDepthMap,
                                       textureSize(opaqueDepthMap, 0), fragUV, surface, viewRay,
                                       normal, refractedRay, receiverUV, travel);
}

float waterFresnel(float ior, float cosView) {
    float f0 = (ior - 1.0) / (ior + 1.0);
    return f0 * f0 + (1.0 - f0 * f0) * pow(1.0 - clamp(cosView, 0.0, 1.0), 5.0);
}

vec3 waterTransmittance(vec3 attenuationColor, float attenuationDistance, float travel) {
    // Authored color is transmittance at the authored distance, not albedo.
    return exp(log(clamp(attenuationColor, vec3(1.0e-4), vec3(1.0))) *
               (max(travel, 0.0) / max(attenuationDistance, 1.0e-4)));
}

#endif
