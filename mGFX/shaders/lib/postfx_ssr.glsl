// shaders/lib/postfx_ssr.glsl — screen-space reflections for the mGFX
// HDR post-process pass (Phase 3.6 linear march + Phase 3.7+ binary
// refinement and roughness-aware mip blur).
//
// ALGORITHM — world-space ray-march:
//   1. Reconstruct world-space position and reflection vector from the
//      depth buffer + normal G-buffer.
//   2. Walk fixed-step in world space, projecting each step back to screen
//      UV via `view.viewProjection` to compare against the depth buffer.
//   3. On hit: binary-search the [prevPos, rayPos] segment (4 bisections)
//      to converge on the actual surface. NDC-Z comparison replaces the
//      former reconstructWorldPos + distance() pair — free subtraction,
//      no mat4 multiply, no sqrt.
//   4. Edge-fade the result and optionally blur by roughness using the
//      bloom mip chain.
//
// Why world-space instead of view-space?
//   The only matrix UBO available is the ViewBlock the mesh pass already
//   uses. World-space marches need only `invViewProjection` (already there);
//   view-space would need a separate view-frustum coefficient block.
//
// Cost: ~maxSteps × (1 depth-tap + 1 mat4 mult). Default 32 steps × 0.25 wu
// = 8 wu max ray length, ≈1.5 ms at 1080p on a mid dGPU. `ssrStrength == 0`
// early-returns vec3(0) — bit-identical to the pre-SSR path.
//
// SCOPE — post.frag-scoped. References:
//   sampler2D hdrColor   (binding 0)
//   sampler2D bloomColor (binding 1)
//   sampler2D depthMap   (binding 2)
//   sampler2D normalMap  (binding 3)
//   pc.ssrStrength, pc.ssrMaxRoughness, pc.ssrThickness, pc.ssrMaxStepsF,
//   pc.ssrStepSize, pc.ssrFadeEdge, pc.ssrRoughBlur  (Push constant)
//   view.eyePosWorld, view.viewProjection, view.invViewProjection (ViewBlock)
//   reconstructWorldPos(), kSsrEps (postfx_common.glsl)
//
// CROSS-FILE COUPLING — ssrSampledColor calls textureLod(bloomColor, uv, lod).
// This requires `bloomColor` to be bound to the *full mip view* (Engine's
// `BloomTarget::fullView`). Any rename or view-swap in src/Engine_Bloom.cpp
// silently breaks the roughness-blur path. Keep the two sites in sync.
//
// USAGE — include after postfx_common.glsl:
//   #include "lib/postfx_ssr.glsl"

#ifndef MGFX_SHADERS_LIB_POSTFX_SSR_GLSL
#define MGFX_SHADERS_LIB_POSTFX_SSR_GLSL

vec3 ssrSanitizeColor(vec3 c) {
    if (any(isnan(c)) || any(isinf(c))) return vec3(0.0);
    return max(c, vec3(0.0));
}

vec3 ssrClampPeak(vec3 c, float peakLimit) {
    float peak = max(max(c.r, c.g), c.b);
    return (peak > peakLimit && peak > kSsrEps) ? c * (peakLimit / peak) : c;
}

vec4 ssrFetchNormal(vec2 uv) {
    ivec2 size = textureSize(normalMap, 0);
    ivec2 p = ivec2(clamp(uv, vec2(0.0), vec2(1.0)) * vec2(size));
    p = clamp(p, ivec2(0), size - ivec2(1));
    return texelFetch(normalMap, p, 0);
}

bool ssrAcceptHit(vec2 hitUv, vec3 rayDir) {
    vec4 hitNormal = ssrFetchNormal(hitUv);
    float nLen2 = dot(hitNormal.xyz, hitNormal.xyz);
    if (nLen2 < 0.25) return false;

    vec3 Nh = hitNormal.xyz * inversesqrt(max(nLen2, kSsrEps));
    // Reject clear back-face hits. Screen-space depth can otherwise accept
    // a ray that crossed behind a silhouette, producing isolated white dots
    // when the sampled HDR/bloom texel is bright.
    return dot(Nh, -rayDir) > -0.05;
}

// Phase 3.7+ — roughness-aware highlight softening. The only mip chain
// available today is bloom's bright-pass ladder, not a full-scene colour
// pyramid. Use it as a bounded roughness glow around the sharp HDR hit
// instead of replacing the hit colour with unbounded bright-pass texels.
// This preserves the single-pass architecture while avoiding white speckles
// from isolated emissive/sun pixels in rough SSR.
vec3 ssrSampledColor(vec2 hitUv, float roughness) {
    vec3 sharp  = ssrSanitizeColor(texture(hdrColor, hitUv).rgb);
    float blurT = clamp(roughness, 0.0, 1.0) * pc.ssrRoughBlur;
    if (blurT <= 0.0) return sharp;
    int   maxMipL = max(textureQueryLevels(bloomColor) - 1, 0);
    float lod     = clamp(blurT, 0.0, 1.0) * float(maxMipL);
    vec3  blurry  = ssrSanitizeColor(textureLod(bloomColor, hitUv, lod).rgb);

    float sharpPeak = max(max(sharp.r, sharp.g), sharp.b);
    float glowLimit = max(2.0, sharpPeak * 2.0);
    vec3  glow      = ssrClampPeak(blurry, glowLimit);
    vec3  result    = sharp + glow * (0.35 * blurT);

    // Keep the SSR lobe bounded relative to the actual scene hit. This is
    // deliberately local, not a global HDR clamp: truly bright source pixels
    // remain bright in the main HDR/bloom path, while their screen-space
    // reflection cannot explode into isolated fireflies.
    return ssrClampPeak(result, max(8.0, sharpPeak * 4.0));
}

vec3 ssrColor(vec2 uv, float centerDepth) {
    // Bypass paths — exit cheaply when SSR is off or fragment is ineligible.
    if (pc.ssrStrength <= 0.0)    return vec3(0.0);
    if (centerDepth >= 0.9999)    return vec3(0.0);   // sky

    vec4  nMap = ssrFetchNormal(uv);
    if (dot(nMap.xyz, nMap.xyz) < 0.25) return vec3(0.0); // unwritten normal
    float roughness     = clamp(nMap.a, 0.0, 1.0);
    float roughnessFade = 1.0 - smoothstep(pc.ssrMaxRoughness * 0.5,
                                            max(pc.ssrMaxRoughness, kSsrEps),
                                            roughness);
    if (roughnessFade <= 0.0) return vec3(0.0);

    vec3 worldPos = reconstructWorldPos(uv, centerDepth);
    vec3 N        = normalize(nMap.xyz);
    vec3 V        = normalize(view.eyePosWorld.xyz - worldPos);
    vec3 R        = reflect(-V, N);

    int   maxSteps = max(int(pc.ssrMaxStepsF), 1);
    float stepSize = max(pc.ssrStepSize, kSsrEps);
    // Lift ray off the surface along its normal to avoid self-hit on step 0.
    vec3  rayPos   = worldPos + N * (stepSize * 0.1);

    // Binary-search budget: 4 bisections narrows a stepSize-wide window to
    // ~6% of stepSize. Diminishing returns past 5; each iteration costs one
    // depth tap + 1 mat4 mult (NDC-Z test replaces the old reconstructWorldPos
    // + 2×distance() pair — free subtraction, no sqrt).
    const int kBinarySteps = 4;

    // `prevClip` — last known outside-surface point in homogeneous clip space.
    // Because `view.viewProjection * vec4(p0 + t * d, 1.0)` is strictly linear
    // in homogeneous coordinates, marching `clip += clipStep` and bisecting
    // `mix(loClip, hiClip, 0.5)` produces bit-identical ray intersections while
    // replacing up to 36 `mat4 * vec4` multiplies per pixel with 2 outside the loop.
    vec4 clip     = view.viewProjection * vec4(rayPos, 1.0);
    vec4 clipStep = view.viewProjection * vec4(R * stepSize, 0.0);
    vec4 prevClip = clip;

    for (int i = 0; i < maxSteps; ++i) {
        clip += clipStep;
        if (clip.w <= 0.0) break;                // behind camera
        vec3 hitNdc = clip.xyz / clip.w;
        if (any(greaterThan(abs(hitNdc.xy), vec2(1.0)))) break;  // off-screen
        if (hitNdc.z < 0.0 || hitNdc.z > 1.0)            break;  // out of z

        vec2  hitUv     = hitNdc.xy * 0.5 + 0.5;
        float sceneDepth = texture(depthMap, hitUv).r;
        if (sceneDepth >= 0.9999) {
            // Sky at this UV — ray is in front of visible scene; keep marching.
            prevClip = clip;
            continue;
        }

        // NDC-Z surface test. Vulkan [0,1] depth: larger = farther.
        // dz > 0 → ray projected depth exceeds scene depth → past the surface.
        // hitNdc.z and sceneDepth are already live; no extra mat4 needed.
        float dz = hitNdc.z - sceneDepth;
        if (dz > 0.0) {
            // ─── Binary-search refinement (homogeneous clip space) ────────
            vec4  loClip = prevClip;
            vec4  hiClip = clip;
            vec2  midUv  = hitUv;
            float midDz  = dz;
            for (int b = 0; b < kBinarySteps; ++b) {
                vec4  mClip = mix(loClip, hiClip, 0.5);
                if (mClip.w <= 0.0) break;
                vec3  mNdc  = mClip.xyz / mClip.w;
                if (any(greaterThan(abs(mNdc.xy), vec2(1.0)))) break;
                if (mNdc.z < 0.0 || mNdc.z > 1.0)              break;
                midUv = mNdc.xy * 0.5 + 0.5;
                float mSceneDepth = texture(depthMap, midUv).r;
                if (mSceneDepth >= 0.9999) { hiClip = mClip; continue; }
                // Standard root-bracketing bisection on NDC-Z.
                midDz = mNdc.z - mSceneDepth;
                if (midDz > 0.0) hiClip = mClip;
                else             loClip = mClip;
            }

            if (abs(midDz) < pc.ssrThickness && ssrAcceptHit(midUv, R)) {
                // Screen-edge fade — prevents hard reflection clip at borders.
                float edgeBand = max(pc.ssrFadeEdge, kSsrEps);
                float edge = smoothstep(0.0, edgeBand, midUv.x)
                           * smoothstep(0.0, edgeBand, 1.0 - midUv.x)
                           * smoothstep(0.0, edgeBand, midUv.y)
                           * smoothstep(0.0, edgeBand, 1.0 - midUv.y);
                return ssrSampledColor(midUv, roughness) * edge * roughnessFade;
            }
            // Refinement diverged (thin feature, or lo/hi on wrong side).
            // Continue marching — another valid surface may exist further along.
        }
        prevClip = clip;
    }
    return vec3(0.0);
}

#endif // MGFX_SHADERS_LIB_POSTFX_SSR_GLSL
