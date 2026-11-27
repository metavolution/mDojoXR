// shaders/mesh.vert — Phase 2.6 vertex shader (now always-instanced).
//!variant MGFX_MESH_STABLE_BASE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_RECEIVER_LIGHTING=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_RECEIVER_LIGHTING=0 MGFX_MESH_AFFINE64=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_RECEIVER_LIGHTING=0 MGFX_MESH_RIGID32=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_RECEIVER_LIGHTING=0 MGFX_MESH_RIGID32=1 MGFX_MESH_AFFINE64=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_REFLECTION_CLIP=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_WATER_COMPACT=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_WATER_COMPACT=1 MGFX_MESH_WRITE_VELOCITY=0
//
// CANONICAL ABI (matches mgfx::pbr::RenderSchema + mgfx::vk::InstanceData):
//
// Per-vertex   binding 0, 96 B stride (mgfx::vk::Vertex):
//   loc 0  vec3 position
//   loc 1  vec3 normal
//   loc 2  vec2 uv
//   loc 3  vec4 color           (COLOR_0; default white)
//   loc 4  vec4 tangent         (xyz=tangent, w=handedness)
//
// Per-instance binding 1, 112 B stride (mgfx::vk::InstanceData):
//   loc 5..8  mat4 model           (4× vec4 — GLSL spec)
//   loc 9     vec4 baseColorTint
//   loc 10    vec4 pbrOverride     (x=metallic, y=roughness; -1 = inherit;
//                                   z=jointOffset bit-cast uint, skinned draws only)
//   bytes 96..111 vec4 velocity    (reserved by this shader; retained in ABI)
//   loc 11    uvec4 joints         (JOINTS_0, per-vertex — binding 0)
//   loc 12    vec4  weights        (WEIGHTS_0, per-vertex — binding 0)
//
// Push constants (mgfx::pbr::MeshPushConstantBlock, 112 B):
//   mat4   modelMatrix          (group/parent transform; multiplied into instance.model)
//   vec4   baseColor            (per-draw tint; multiplied into instance.baseColorTint)
//   uint   renderMode           (mode enum)
//   uint   temporalTransformIndex (accepted rigid predecessor SSBO index)
//   uint   shadowMatrixSpace
//   uint   featureFlags         (bit 7=refraction, bit 8=windSway, bit 9=skinning,
//                                bit 11=accepted rigid predecessor,
//                                bit 13=windGust travelling fronts, needs bit 8)
//
// Set 0 binding 2: ViewBlock UBO (mgfx::pbr::ViewBlock, 864 B):
//   mat4 viewProjection
//   mat4 lightSpaceMatrices[3]   (per-cascade — Phase 3.1 PSSM)
//   mat4 shadowLightMatrices[4]  (per atlas tile — Phase 3.2)
//   vec4 cascadeSplits           (xyz = far view-space distances)
//   vec4 eyePosWorld
//   vec4 shadowAtlasParams       (x = tileSizeNorm, yzw reserved)
//   mat4 invViewProjection       (Phase 3.6 SSR — depth → world-pos reconstruct)
//
// Outputs (varyings) the fragment shader expects:
//   loc 0 vec3  vWorldPos
//   loc 1 vec3  vWorldNormal
//   loc 2 vec2  vUV
//   loc 3 vec4  vColor             COLOR_0 × pc.baseColor × instance.baseColorTint
//   loc 4 vec4  vTangent
//   loc 5 float vViewSpaceDist     gl_Position.w — frag picks cascade from this
//   loc 6 vec4  vPbrOverride       metallic/roughness, skinning offset, emission

#version 460

#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : enable
#include "lib/mesh_visibility.glsl"
#include "mgfx/TemporalMotionContract.h"
#include "lib/vertex_transform.glsl"
#include "lib/mesh_frame.glsl"
#include "lib/wind_frame.glsl"
#include "lib/relief_frame.glsl"

#define EPS 1e-4

#ifndef MGFX_MESH_STABLE_BASE
#define MGFX_MESH_STABLE_BASE 0
#endif
#ifndef MGFX_MESH_WRITE_VELOCITY
#define MGFX_MESH_WRITE_VELOCITY 1
#endif
#ifndef MGFX_MESH_RIGID32
#define MGFX_MESH_RIGID32 0
#endif
#ifndef MGFX_MESH_AFFINE64
#define MGFX_MESH_AFFINE64 0
#endif

// Per-vertex inputs (binding 0)
layout(location = 0) in vec3 inPosition;
#if MGFX_WATER_COMPACT
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inWaterCoverageFoam;
layout(location = 3) in uint inWaterColorWet;
#define inUV (inPosition.xz * 0.02)
#define inColor vec4(unpackUnorm4x8(inWaterColorWet).rgb * 1.25, 1.0)
#define inTangent vec4(1.0,0.0,0.0,1.0)
#define inJoints uvec4(0u)
#define inWeights vec4(inWaterCoverageFoam, float((inWaterColorWet>>24u)&1u), 0.0)
#elif MGFX_MESH_RIGID32
layout(location = 1) in vec4 inRigidNormalUnorm;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inRigidColorUnorm;
layout(location = 4) in vec4 inRigidTangentUnorm;
#define inNormal (inRigidNormalUnorm.xyz * (1023.0 / 511.0) - (512.0 / 511.0))
#define inColor vec4(inRigidColorUnorm.rgb * 1.5, inRigidColorUnorm.a)
#define inTangent vec4(inRigidTangentUnorm.xyz * (1023.0 / 511.0) - (512.0 / 511.0), inRigidTangentUnorm.w * 2.0 - 1.0)
#define inJoints uvec4(0u)
#define inWeights vec4(0.0)
#else
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inTangent;
#endif

// Per-instance inputs (binding 1)
#if MGFX_MESH_AFFINE64
layout(location = 5)  in vec4 inInstRow0;
layout(location = 6)  in vec4 inInstRow1;
layout(location = 7)  in vec4 inInstRow2;
layout(location = 8)  in uint inInstMaterialAndFlags;
layout(location = 9)  in vec4 inInstTintUnorm;
layout(location = 10) in vec4 inInstPbrOverride;
#define inInstBaseColorTint vec4(inInstTintUnorm.rgb * 1.5, inInstTintUnorm.a)
#else
layout(location = 5)  in vec4 inInstModel0;
layout(location = 6)  in vec4 inInstModel1;
layout(location = 7)  in vec4 inInstModel2;
layout(location = 8)  in vec4 inInstModel3;
layout(location = 9)  in vec4 inInstBaseColorTint;
layout(location = 10) in vec4 inInstPbrOverride;
#endif
#if !MGFX_WATER_COMPACT && !MGFX_MESH_RIGID32
layout(location = 11) in uvec4 inJoints;
layout(location = 12) in vec4  inWeights;
#endif

layout(set = 0, binding = 8, std430) readonly buffer JointBuffer {
    mat4 jointMatrices[];
};

// One matrix per renderer-admitted rigid object for this frame slot. The host
// writes only transforms from the immediately preceding accepted render.
#if MGFX_MESH_WRITE_VELOCITY
layout(set = 0, binding = 13, std430) readonly buffer TemporalRigidBuffer {
    mat4 previousModelMatrices[];
} temporalRigid;
#endif

layout(set = 0, binding = 2, std140) uniform ViewBlock {
    mat4 viewProjection;
    mat4 lightSpaceMatrices[3];
    mat4 shadowLightMatrices[4];
    vec4 cascadeSplits;
    vec4 eyePosWorld;
    vec4 shadowAtlasParams;
    mat4 invViewProjection;
    vec4 volParams;
    vec4 volTint;
    vec4 sunDirParam;
    vec4 sunColorScatter;
    vec4 weatherParams;
    vec4 windParams;
    mat4 prevViewProjection;
    vec4 jitterParams;
    vec4 presentParams;
    vec4 gustParams;
    vec4 previousWindParams;
    vec4 previousGustParams;
    vec4 stage1KeyDirValid;
    vec4 stage1KeyColor;
    vec4 stage1FillDir;
    vec4 stage1FillColor;
    mat4 rightViewProjection;
    mat4 rightInvViewProjection;
    vec4 rightEyePosWorld;
} view;
#ifndef MGFX_MESH_RECEIVER_LIGHTING
#define MGFX_MESH_RECEIVER_LIGHTING 1
#endif
#if !MGFX_WATER_COMPACT && MGFX_MESH_RECEIVER_LIGHTING
#include "lib/water_receiver_lighting.glsl"
#endif

layout(set = 1, binding = 18) uniform sampler2D heightSampler;

layout(push_constant, std430) uniform Push {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint temporalTransformIndex; // mesh pipeline: previous rigid model index
    uint shadowMatrixSpace;       // reserved in mesh pipeline; shadow ABI word
    uint featureFlags;
    vec4 extraData;
} pc;

layout(location = 0) out vec3  vWorldPos;
#if MGFX_MESH_RECEIVER_LIGHTING
layout(location = 10) out vec3 vReceiverSunTransmittance;
#endif
layout(location = 1) out vec3  vWorldNormal;
layout(location = 2) out vec2  vUV;
layout(location = 3) out vec4  vColor;
layout(location = 4) out vec4  vTangent;
#if !MGFX_MESH_STABLE_BASE
layout(location = 5) out float vViewSpaceDist;
#endif
layout(location = 6) out vec4  vPbrOverride;
// Current clip position serves velocity and Stage-3/implicit G-buffer readers;
// Direct-Forward Stage-1 (`MGFX_MESH_RECEIVER_LIGHTING == 0`) strips it cleanly.
#if !MGFX_MESH_STABLE_BASE || MGFX_MESH_WRITE_VELOCITY || MGFX_MESH_RECEIVER_LIGHTING
layout(location = 7) out vec4  vClipPos;
#endif
#if MGFX_MESH_WRITE_VELOCITY
layout(location = 8) out vec4  vPrevClipPos;
#endif
// Only relief draws assign this.  Keeping the default at zero makes the
// standard mesh path bit-identical while allowing the fragment stage to give
// feedback-field ridges and basins a stable material response.
#if !MGFX_MESH_STABLE_BASE
layout(location = 9) out float vReliefCurvature;
#endif

void main() {
#if MGFX_MESH_AFFINE64
    mat4 instModel = transpose(mat4(inInstRow0, inInstRow1, inInstRow2, vec4(0.0, 0.0, 0.0, 1.0)));
#else
    mat4 instModel = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
#endif
    mat4 model     = ((pc.featureFlags & 8u) != 0u) ? instModel : (pc.modelMatrix * instModel);

    vec4 localPos = vec4(inPosition, 1.0);
    vec3 localNormal = inNormal;
    vec3 localTangent = inTangent.xyz;
    float reliefCurvature = 0.0;

    // Relief Displacement (Phase 22.0 — excluded from DirectForward MGFX_MESH_RECEIVER_LIGHTING=0)
#if MGFX_MESH_RECEIVER_LIGHTING
    if ((pc.featureFlags & 1024u) != 0u) {
        float heightScale = pc.extraData.x;
        float curvaturePower = pc.extraData.y;
        float applyPoincareDisk = pc.extraData.z;
        
        vec2 texSize = textureSize(heightSampler, 0);
        vec2 uv_c = inUV;
        vec4 col_c = texture(heightSampler, uv_c);
        float h_c = dot(col_c.rgb, vec3(0.2126, 0.7152, 0.0722));
        
        vec2 texelSize = 1.0 / texSize;
        float h_l = dot(texture(heightSampler, uv_c + vec2(-texelSize.x, 0.0)).rgb, vec3(0.2126, 0.7152, 0.0722));
        float h_r = dot(texture(heightSampler, uv_c + vec2( texelSize.x, 0.0)).rgb, vec3(0.2126, 0.7152, 0.0722));
        float h_d = dot(texture(heightSampler, uv_c + vec2(0.0, -texelSize.y)).rgb, vec3(0.2126, 0.7152, 0.0722));
        float h_u = dot(texture(heightSampler, uv_c + vec2(0.0,  texelSize.y)).rgb, vec3(0.2126, 0.7152, 0.0722));

        // A bounded five-tap Laplacian measures local height bending.  It is
        // presentation-only: the OpenCL feedback field remains immutable and
        // is never recomputed or fed back from Vulkan.
        float heightLaplacian = h_l + h_r + h_d + h_u - 4.0 * h_c;
        reliefCurvature = clamp(abs(heightLaplacian) * curvaturePower * 4.0,
                                 0.0, 1.0);
        
        localPos.z += h_c * heightScale;
        vec2 poincareGradient = vec2(0.0);
        bool flattenedDisk = false;
        
        if (applyPoincareDisk > 0.5) {
            float r2 = localPos.x * localPos.x + localPos.y * localPos.y;
            if (r2 < 1.0) {
                float z_poincare = sqrt(1.0 - r2);
                localPos.z += z_poincare * curvaturePower;
                // z = curvaturePower * sqrt(1 - x^2 - y^2).  Include its
                // analytic gradient in the tangent frame so the Poincare
                // lift receives physically coherent GPU lighting instead of
                // being shaded like a flat feedback displacement.
                poincareGradient = -curvaturePower * localPos.xy
                    / max(z_poincare, 1e-4);
            } else {
                localPos.z = 0.0;
                flattenedDisk = true;
            }
        }
        
        buildReliefMeshFrame(
            texelSize, heightScale, h_l, h_r, h_d, h_u,
            poincareGradient, flattenedDisk, localNormal, localTangent);
    }
#endif

    mat3 frameLinearModel = mat3(model);

    // Compute skinning (Phase 76): the host packs the per-instance joint
    // palette offset into inInstPbrOverride.z (bit-cast uint; see
    // Engine_Scene.cpp) whenever the draw's hasSkinning flag is set, which
    // MeshPass mirrors into featureFlags bit 9 (kFeatureFlagSkinning).
    // Per-vertex-per-instance evaluation here (rather than a compute
    // pre-pass into a shared buffer) is what lets each instance play back
    // a distinct pose. Sentinel discipline: bit off -> block skipped
    // entirely, zero cost, untouched rest-pose geometry.
#if !MGFX_MESH_RIGID32
    if ((pc.featureFlags & 512u) != 0u && mgfxHasValidSkinWeights(inWeights)) {
        uint jointOffset = floatBitsToUint(inInstPbrOverride.z);
        mat4 skinMat =
            inWeights.x * jointMatrices[jointOffset + inJoints.x] +
            inWeights.y * jointMatrices[jointOffset + inJoints.y] +
            inWeights.z * jointMatrices[jointOffset + inJoints.z] +
            inWeights.w * jointMatrices[jointOffset + inJoints.w];

        localPos = skinMat * localPos;
        if ((pc.featureFlags & (256u | 1024u)) == 0u) {
            // Frozen per-vertex affine LBS: normals use the inverse transpose
            // of the complete map; tangents use its forward map. The shared
            // cofactor helper carries the total orientation exactly once.
            // This does not differentiate spatially varying joint weights.
            frameLinearModel = mat3(model) * mat3(skinMat);
        } else {
            // Wind/relief combinations retain their existing frame convention
            // until their deformation derivatives are explicitly supported.
            localNormal  = mat3(skinMat) * localNormal;
            localTangent = mat3(skinMat) * localTangent;
        }
    }
#endif

    vec4 worldPos    = model * localPos;
#if MGFX_MESH_WRITE_VELOCITY
    vec4 previousWorldPos = worldPos;
    if ((pc.featureFlags & 2048u) != 0u) {
        bool perInstance = (pc.temporalTransformIndex & MGFX_TEMPORAL_INSTANCE_INDEX_BIT) != 0u;
        uint previousIndex = pc.temporalTransformIndex & MGFX_TEMPORAL_MATRIX_INDEX_MASK;
        mat4 previousModel = perInstance
            ? temporalRigid.previousModelMatrices[previousIndex + uint(gl_InstanceIndex)]
            : temporalRigid.previousModelMatrices[previousIndex] * instModel;
        previousWorldPos = previousModel * localPos;
    }
#endif

    // Procedural Wind Foliage Sway (Phase 4.4+)
    if ((pc.featureFlags & 256u) != 0u) {
        // Differentiate only the supported unskinned/non-relief map. Other
        // combinations retain displacement and their existing shading frame.
        bool transportFrame = (pc.featureFlags & (512u | 1024u)) == 0u;
        WindFrameSample windFrame = sampleWindFrame(
            worldPos.xyz, inPosition.y, frameLinearModel,
            // Reserved negative emission encodes a non-emissive bank's speed
            // cap. It needs no draw-feature bit or additional vertex stream.
#if MGFX_MESH_AFFINE64
            inInstPbrOverride.w <= -64.0 ? view.windParams.xyz *
                min(1.0, max(-inInstPbrOverride.w - 64.0, 0.0) / max(length(view.windParams.xyz), 1e-6)) : view.windParams.xyz,
#else
            inInstPbrOverride.w<=-10000.0 ? view.windParams.xyz*
                min(1.0,max(-inInstPbrOverride.w-10000.0,0.0)/max(length(view.windParams.xyz),1e-6)) : view.windParams.xyz,
#endif
            view.windParams.w,
            (pc.featureFlags & 8192u) != 0u, view.gustParams.x, transportFrame);
        worldPos.xyz = windFrame.position;
        frameLinearModel = windFrame.linearModel;
#if MGFX_MESH_WRITE_VELOCITY
        if ((pc.featureFlags & 2048u) != 0u) {
            vec3 previousWind = inInstPbrOverride.w <= -10000.0
                ? view.previousWindParams.xyz * min(1.0, max(-inInstPbrOverride.w - 10000.0, 0.0) /
                    max(length(view.previousWindParams.xyz), 1e-6))
                : view.previousWindParams.xyz;
            // The previous group model must be applied before world-space wind.
            previousWorldPos.xyz = sampleWindFrame(previousWorldPos.xyz, inPosition.y,
                mat3(1.0), previousWind, view.previousWindParams.w,
                (pc.featureFlags & 8192u) != 0u, view.previousGustParams.x, false).position;
        }
#endif
    }

    // A small presentation lift separates the observed wet-mask sheet from
    // the terrain bed; it does not change the producer's metric positions.
    if ((pc.featureFlags & (1u<<26)) != 0u) worldPos.y+=0.08;
    vWorldPos        = worldPos.xyz;
#if MGFX_MESH_AFFINE64
    if ((inInstMaterialAndFlags & 0x10000u) != 0u &&
        (pc.featureFlags & (4u | 256u | 1024u)) == 4u) {
        vec3 n = frameLinearModel * localNormal;
        float lenSq = dot(n, n);
        vWorldNormal = lenSq > 1e-12 ? n * inversesqrt(lenSq) : vec3(0.0, 1.0, 0.0);
    } else {
        vWorldNormal = transformWorldNormalCofactor(frameLinearModel, localNormal, EPS);
    }
#else
    vWorldNormal     = transformWorldNormalCofactor(frameLinearModel, localNormal, EPS);
#endif
    vTangent         = vec4(frameLinearModel * localTangent, inTangent.w);
    vUV              = inUV;
    vColor           = inColor * pc.baseColor * inInstBaseColorTint;
#if MGFX_WATER_COMPACT
    bool waterFlow=(inWaterColorWet&0x04000000u)!=0u;
    float waterPhaseX=6.28318530718*float(inWaterColorWet&4095u)/4095.0;
    float waterPhaseZ=6.28318530718*float((inWaterColorWet>>12u)&4095u)/4095.0;
    // The compact water payload carries two periodic material coordinates.
    // Send circle coordinates rather than angles across raster interpolation.
    if (waterFlow) vColor=vec4(vec2(cos(waterPhaseX),sin(waterPhaseX))*0.5+0.5,1.0,1.0);
#endif
    if ((pc.featureFlags & (1u<<30)) != 0u) {
#if MGFX_WATER_COMPACT
        vColor=vec4(unpackUnorm4x8(inWaterColorWet).rgb,1.0);
#else
        vColor=vec4(1.0,0.0,1.0,1.0);
#endif
    } else if ((pc.featureFlags & (1u<<31)) != 0u) {
        // Accepted producer clock minus displayed observation, in seconds.
        // Negative is an explicitly unavailable or incompatible reference.
        float age=pc.extraData.x;
        vColor=age<0.0 ? vec4(1.0,0.0,1.0,1.0) :
            vec4(mix(vec3(0.05,0.85,0.30),vec3(0.95,0.08,0.04),clamp(age,0.0,1.0)),1.0);
    } else if ((pc.featureFlags & (1u<<22)) != 0u) {
        // Island body classification packed in the non-skinned joint slot.
        vColor=vec4(inJoints.x==0u ? vec3(0.36,0.25,0.12) :
                    inJoints.x==1u ? vec3(0.06,0.25,0.95) : vec3(0.04,0.85,0.75),1.0);
    } else if ((pc.featureFlags & (1u<<23)) != 0u) {
        // RGB = bank, meadow, rock habitat suitability, respectively.
        vColor=vec4(clamp(inWeights.xyz,0.0,1.0),1.0);
    } else if ((pc.featureFlags & (1u<<24)) != 0u) {
        vColor=vec4(inInstBaseColorTint.rgb,1.0);
    } else if ((pc.featureFlags & (1u<<25)) != 0u) {
        // Metres of conservative terrain-contact error, green=0, red>=1 m.
        float error=clamp(pc.extraData.x,0.0,1.0);
        vColor=vec4(error,1.0-error,0.0,1.0);
    } else if ((pc.featureFlags & (1u<<26)) != 0u) {
        vColor=vec4(mix(vec3(0.52,0.25,0.08),vec3(0.04,0.38,0.95),clamp(inWeights.z,0.0,1.0)),1.0);
    }
    vPbrOverride     = inInstPbrOverride;
#if MGFX_MESH_AFFINE64
    {
        uint matSlice = inInstMaterialAndFlags & 0xFFFFu;
        if (matSlice != 0xFFFFu) {
            vPbrOverride.z = float(matSlice);
        }
    }
#endif
    if ((pc.featureFlags & (1u<<28)) != 0u)
        vPbrOverride=unpackUnorm4x8(inJoints.y); // sand, rock, vegetation, soil
    else if ((pc.featureFlags & (1u<<29)) != 0u) {
#if MGFX_WATER_COMPACT
        vPbrOverride=waterFlow ? vec4(vec2(cos(waterPhaseZ),sin(waterPhaseZ))*0.5+0.5,1.0,clamp(inWeights.y,0.0,1.0)) :
                                  vec4(0.5,0.5,0.0,clamp(inWeights.y,0.0,1.0));
#else
        vPbrOverride=vec4(0.5,0.5,0.0,clamp(inWeights.y,0.0,1.0));
#endif
    }
    // Light-path work follows mesh sampling rather than output pixel count.
    // Fragment coverage still rejects dry/exposed receivers. Interpolated Beer
    // factors are a bounded vertex approximation, not exact pixel ray tracing.
#if MGFX_MESH_RECEIVER_LIGHTING
    vReceiverSunTransmittance=vec3(1.0);
#if !MGFX_WATER_COMPACT
    if(pc.renderMode==0u)
        vReceiverSunTransmittance=receiverSunTransmittance(worldPos.xyz,view.sunDirParam.xyz);
#endif
#endif
#if MGFX_MESH_REFLECTION_CLIP
    // Clip the final world position, after skinning/group/instance deformation
    // and wind. Positive is the physical above-water half-space; the reflected
    // view owns the same plane in binding 16 as the legacy fragment fallback.
    float planeDistance = worldPos.y - planar.x;
    gl_ClipDistance[0] = (isnan(planeDistance) || isinf(planeDistance)) ? -1.0 : planeDistance;
#endif
    mat4 activeVP    = (gl_ViewIndex != 0) ? view.rightViewProjection : view.viewProjection;
    gl_Position      = applyMeshVisibility(activeVP * worldPos, pc.featureFlags);
    // gl_Position.w under a perspective projection equals the view-space
    // distance along the camera-forward axis — exactly the quantity the
#if !MGFX_MESH_STABLE_BASE
    vViewSpaceDist   = gl_Position.w;
#endif
#if !MGFX_MESH_STABLE_BASE || MGFX_MESH_WRITE_VELOCITY || MGFX_MESH_RECEIVER_LIGHTING
    vClipPos = gl_Position;
#endif
#if MGFX_MESH_WRITE_VELOCITY
    // Rigid draws with an accepted stable object identity use the exact previous
    // model matrix. Unsupported skinning/procedural/external routes never receive
    // the temporal-rigid feature bit and remain on the conservative camera-only
    // value; frame-level admission prevents TAA from sampling that as full history.
    vPrevClipPos = applyMeshVisibility(view.prevViewProjection * previousWorldPos, pc.featureFlags);
#endif
#if !MGFX_MESH_STABLE_BASE
    vReliefCurvature = reliefCurvature;
#endif
}
