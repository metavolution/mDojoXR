#pragma once
// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).
//
// mgfx/scene/Scene.h — canonical CPU-side asset output type.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// A `Scene` is what every IAssetFormatLoader produces and what `Engine`
// adopts. It is *render-API-agnostic* (no Vulkan handles, no MaterialHandle,
// no TextureId) — those live in the engine, populated when `engine.adopt(s)`
// uploads the scene's bytes to the GPU.
//
// Why a flat list of objects instead of a node tree?
//   The legacy GLTFLoader walks the glTF node tree and *bakes* world-space
//   transforms into a flat list of (mesh, material, world-transform) tuples
//   (`appendNodeMeshes`). USDLoader does the same via UsdGeomXformCache. By
//   the time a Scene reaches the renderer, the tree is gone; what we have
//   is a draw list. We preserve that invariant: Scene == draw list.
//
// Indexing convention:
//   * `Scene::meshes[i]`     — pure CPU vertex/index data, one per primitive
//   * `Scene::materials[i]`  — one per UsdShade material / glTF material
//   * `Scene::textures[i]`   — TextureSource (path/embedded URI or immutable
//                              prepared payload) + sampler hints
//   * `Scene::objects[i]`    — one per draw call (transform + mesh + material)
//   * `Scene::lights[i]`     — KHR_lights_punctual / UsdLux extracts
//
// Materials reference textures by *index*, not renderer pointers, so Scene
// copies and persistence do not inherit GPU identity. Encoded texture sources
// are paths/embedded handles; optional prepared payloads are immutable shared
// CPU data. The render side resolves either representation into vk::Image /
// pbr::MaterialHandle at adopt time.
//
// Sentinels: both equal -1; names differ by use site, not value.
//   kNoTexture    — TextureIndex fields in SceneMaterial: "slot unbound"
//   kInvalidIndex — MeshIndex / MaterialIndex in SceneObject: "absent"
//   MaterialIndex / MeshIndex == 0 is a valid index, not a sentinel.
// ───────────────────────────────────────────────────────────────────────────

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/VisibilityPolicy.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/scene/InstanceData.h"
#include "mgfx/scene/SceneOptimizationPolicy.h"
#include "mgfx/scene/Vertex.h"

namespace mgfx::scene {

class TexturePayload;

// ─── Index types (just typedefs, not strong types — kept simple) ─────────
using MeshIndex      = std::int32_t;
using MaterialIndex  = std::int32_t;
using TextureIndex   = std::int32_t;
// Both sentinels are -1. Two names exist for readability at each use site:
//   kInvalidIndex — SceneObject.mesh / .material: "no entry assigned"
//   kNoTexture    — SceneMaterial texture slots:   "slot unbound / identity"
// Do not collapse them into one name; the intent differs even though the
// value does not.
inline constexpr std::int32_t kInvalidIndex = -1;
inline constexpr std::int32_t kNoTexture    = -1;

// ─── Alpha mode (glTF + USD agree on these three names) ──────────────────
enum class AlphaMode : std::int32_t {
    Opaque = 0,
    Mask   = 1,
    Blend  = 2,
};

// ─── Texture source ───────────────────────────────────────────────────────
// Either an on-disk path (USDZ-extracted, GLTF sidecar), an embedded URI
// minted by EmbeddedImageStore for GLB-internal images, or an immutable
// prepared payload. Encoded sources are decoded into TexturePayload during
// scene adoption; prepared sources bypass decoding but still pass the same
// payload validation / device-format admission boundary.
struct TextureSource {
    enum class Role : std::int32_t {
        Color = 0,        // colour texture; sRGB decides upload format
        LinearColor = 1,  // linear RGB data that is still colour-like
        ScalarData = 2,   // packed factors / masks
        Normal = 3,       // tangent-space normal map
        Anisotropy = 4,   // KHR anisotropy direction + strength map
    };

    std::string uri;   // filesystem path or "embedded://N"; may be empty for prepared payloads
    std::string mimeType = "image/png";   // hint for encoded source decoders

    // Optional immutable, already-cooked byte/mip payload. This is the narrow
    // route used by host-cooked native textures; loaders may leave it null and
    // provide `uri` instead. Shared ownership keeps Scene copies cheap while the
    // payload itself remains immutable.
    std::shared_ptr<const TexturePayload> preparedPayload;

    // Optional stable identity for immutable prepared bytes. A non-empty value
    // means the producer has already verified this SHA-256 against the payload
    // it attached above. Engine generations may use it to reuse an equivalent
    // VkImage across independently adopted scenes; encoded/unknown sources leave
    // it empty and retain scene-local upload ownership.
    // CPU preparation and Engine cache admission check the claim against the
    // attached payload's own cooked-byte digest before accepting reuse.
    std::string verifiedContentSha256;

    bool sRGB = true;                     // baseColor/emissive=true; MR/normal/occ=false
    Role role = Role::Color;              // sampler/mip/fallback policy, not colour space

    // Sampler intent — translated to VkSampler at upload time. Kept here
    // (not on Material) because two materials may share the same image with
    // the same sampler intent (texture cache key includes sampler hash).
    enum class Wrap : std::int32_t  { Repeat = 0, ClampToEdge = 1, MirrorRepeat = 2 };
    enum class Filter : std::int32_t { Linear = 0, Nearest = 1 };
    // Independent level selection: explicit no-mip/nearest intent survives
    // loading. Adoption can conservatively retain one level for unsupported
    // texture roles/material uses even when mip filtering is requested.
    enum class MipFilter : std::int32_t { Linear = 0, Nearest = 1, Disabled = 2 };
    Wrap   wrapU = Wrap::Repeat;
    Wrap   wrapV = Wrap::Repeat;
    Filter mag   = Filter::Linear;
    Filter min   = Filter::Linear;
    MipFilter mip = MipFilter::Linear;
};

// ─── Material definition (CPU-side, render-API-agnostic) ─────────────────
// Mirrors mgfx::pbr::Material's *factor* fields exactly, but uses
// TextureIndex (into Scene::textures) instead of GPU TextureId. Translation
// to the render-side material happens in Engine::adopt(scene).
struct MaterialDef {
    std::string name;

    // PBR factors (linear). Defaults match pbr::Material identity.
    math::vec4 baseColorFactor = math::vec4(1.0f);
    float       metallicFactor  = 1.0f;
    float       roughnessFactor = 1.0f;
    math::vec3 emissiveFactor  = math::vec3(0.0f);
    float       emissiveStrength = 1.0f;
    float       normalScale     = 1.0f;
    float       occlusionStrength = 1.0f;

    // 5 standard PBR texture slots (kNoTexture = identity).
    TextureIndex baseColor          = kNoTexture;
    TextureIndex metallicRoughness  = kNoTexture;   // glTF: G=R, B=M
    TextureIndex normal             = kNoTexture;
    TextureIndex occlusion          = kNoTexture;
    TextureIndex emissive           = kNoTexture;

    // 12 KHR extension texture slots — wired to the engine's extended bindings.
    // sRGB encoding is per glTF KHR spec (color tints are sRGB; scalar /
    // factor / normal channels are linear). The TextureSource emitted by
    // the loader carries the right `sRGB` flag per slot.
    //   transmissionTex:         linear, R = transmissionFactor multiplier
    //   specularTex:             linear, A = specularFactor multiplier
    //   specularColorTex:        sRGB,   RGB = specularColorFactor tint
    //   thicknessTex:            linear, G = thicknessFactor multiplier
    //   iridescenceTex:          linear, R = iridescenceFactor multiplier
    //   iridescenceThicknessTex: linear, G = thickness in [thicknessMin,thicknessMax]
    //   sheenColorTex:           sRGB,   RGB = sheenColorFactor tint
    //   sheenRoughnessTex:       linear, A = sheenRoughnessFactor multiplier
    //   clearcoatTex:            linear, R = clearcoatFactor multiplier
    //   clearcoatRoughnessTex:   linear, G = clearcoatRoughnessFactor multiplier
    //   clearcoatNormalTex:      linear, RGB tangent-space normal (shared TBN)
    TextureIndex transmissionTex         = kNoTexture;
    TextureIndex specularTex             = kNoTexture;
    TextureIndex specularColorTex        = kNoTexture;
    TextureIndex thicknessTex            = kNoTexture;
    TextureIndex iridescenceTex          = kNoTexture;
    TextureIndex iridescenceThicknessTex = kNoTexture;
    TextureIndex sheenColorTex           = kNoTexture;
    TextureIndex sheenRoughnessTex       = kNoTexture;
    TextureIndex clearcoatTex            = kNoTexture;
    TextureIndex clearcoatRoughnessTex   = kNoTexture;
    TextureIndex clearcoatNormalTex      = kNoTexture;
    //   anisotropyTex:           linear, R=direction-X, G=direction-Y,
    //                            B=strength multiplier (KHR_materials_anisotropy)
    TextureIndex anisotropyTex           = kNoTexture;

    // Alpha discipline (glTF spec wording):
    AlphaMode alphaMode    = AlphaMode::Opaque;
    float     alphaCutoff  = 0.5f;     // only used when alphaMode == Mask

    // Surface flags
    bool doubleSided = false;
    bool unlit       = false;          // KHR_materials_unlit / UsdPreviewSurface useSpecular=0
    bool mraoAlphaEmissiveMask = false; // Procedural ORME.a carries linear emissive mask
    bool toksvigRoughnessBaked = false; // Procedural ORME.g mips carry coupled Toksvig variance

    // KHR_materials_ior / _transmission / _clearcoat sentinels (off by default)
    float ior              = 1.5f;     // 1.5 = identity dielectric
    float transmission     = 0.0f;
    float thickness        = 0.0f;
    float clearcoat        = 0.0f;
    float clearcoatRoughness = 0.03f;

    // KHR_materials_iridescence — defaults match `pbr::kIridescence*Identity`
    // in MaterialPack.h. `factor = 0` is the identity bypass (the lobe
    // contributes nothing, so the IOR + thickness range never matter for
    // the gradient-only "no iridescence" case). The thickness defaults
    // mirror the glTF spec sample range (100..400 nm) used when the
    // asset omits explicit min/max but still sets `iridescenceFactor`.
    float iridescenceFactor       = 0.0f;
    float iridescenceIor          = 1.3f;
    float iridescenceThicknessMin = 100.0f;  // nm — glTF spec default
    float iridescenceThicknessMax = 400.0f;  // nm — glTF spec default

    // KHR_materials_specular — default 1.0/white = full dielectric F0 contribution
    float       specularWeight      = 1.0f;
    math::vec3 specularColorFactor = math::vec3(1.0f);

    // KHR_materials_sheen — default off: sheenColorFactor=(0,0,0) means no lobe
    math::vec3 sheenColorFactor     = math::vec3(0.0f);
    float       sheenRoughnessFactor = 0.0f;

    // KHR_materials_anisotropy — 0 = isotropic; rotation in radians
    float anisotropyStrength = 0.0f;
    float anisotropyRotation = 0.0f;

    // KHR_materials_volume — attenuation (`thickness` above is the shared field)
    // attenuationDistance proxy for ∞ mirrors pbr::kAttenuationDistanceInf
    float       attenuationDistance = 1e20f;
    math::vec3 attenuationColor    = math::vec3(1.0f);  // clear (no tint)

    // Boundary-drop pointer: name of the source format ("GLTF" / "USD") for
    // logger context. Set by the loader, not the user.
    std::string sourceFormat;

    // Explicit procedural material contract: vertex color contains constant
    // (outer half X, outer half Z, width, enabled), not RGBA; position.xz is
    // the metric sample coordinate. Base color is matte; emissive RGB is the
    // guide color with unit emissive strength. Only the dedicated direct unlit
    // family may consume this. All vertices in each referenced mesh must carry
    // the same finite parameters; enabled is exactly 0 or 1. Scene validation
    // rejects malformed blocks before Engine adoption allocates GPU resources.
    bool analyticUnlitGuides = false;
};

// ─── Mesh data (CPU-side) ────────────────────────────────────────────────
// Vertices use the canonical scene::Vertex layout shared with vk::Mesh.
struct MeshChunk {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    math::BoundingSphere bounds;
};

struct MeshData {
    std::string name;
    std::vector<Vertex>         vertices;
    std::vector<std::uint32_t>  indices;
    std::vector<MeshChunk>      chunks;

    // Optional cold spatial derivative provenance: prepared triangle -> triangle
    // ordinal in the mesh supplied to that preparation step. Empty means no such
    // derivative. Not a glTF accessor ID and never uploaded as a GPU attribute.
    std::vector<std::uint32_t> preparedTriangleSourceOrdinals;

    // Attribute provenance before generic render-geometry repair. Vertex has
    // defaults for some channels, so inspecting values alone cannot tell
    // whether UV0/tangents were authored by the source or synthesized later.
    // These tiny facts let higher-level preparation make that distinction
    // without learning glTF/USD accessor details. Loaders set what they know.
    bool sourceHasNormals = false;
    bool sourceHasUv0 = false;
    bool sourceHasTangents = false;
    bool sourceHasColors = false;

    // The generic render-safety pass may replace an invalid authored tangent
    // with a lightweight fallback. Keep that fact separate from
    // sourceHasTangents so an authoring pipeline never mistakes repaired bytes
    // for the tangent basis used to bake a normal map. Monotonic once true.
    bool sourceTangentsRepaired = false;

    // A reviewed private chart replaced UV0. Source flags remain provenance;
    // source tangents no longer authorize this chart. A fresh Mikk result is
    // required for tangent-space textures, including when the source had no UVs.
    bool preparedHasUv0 = false;

    // True only when the private CPU candidate has been re-indexed from the
    // reference MikkTSpace per-corner result. GeometryProcessing may still
    // synthesize fallback tangents for render safety; those must not be
    // mistaken for authoring-grade tangent space by SceneStyle.
    bool preparedHasMikkTangents = false;
};

// ─── Scene object (one draw call) ────────────────────────────────────────
struct NodePoseBinding {
    // Explicit CPU pose ownership; sourceNodeIndex remains provenance only.
    // -1 leaves the object's pre-baked transform under its existing owner.
    std::int32_t nodeIndex = -1;
    // Placement maps the retained node/joint pose coordinates into scene space.
    // A bound model is sceneFromPose * nodes[nodeIndex].globalTransform.
    math::mat4 sceneFromPose = math::mat4(1.0f);
};

struct SceneObject {
    std::string  name;
    // Scene-space model: pre-baked when unbound, evaluated output when bound.
    math::mat4   transform = math::mat4(1.0f);
    MeshIndex    mesh      = kInvalidIndex;
    MaterialIndex material = kInvalidIndex;

    // Optional source-topology identity. Generic scene preparation can use
    // these stable-within-one-source-file facts to make an explicit selection
    // before GPU adoption without parsing loader-generated display names.
    // Loaders that do not have equivalent source concepts leave them at -1.
    std::int32_t sourceNodeIndex      = -1;
    std::int32_t sourceMeshIndex      = -1;
    std::int32_t sourcePrimitiveIndex = -1;
    std::int32_t sourceMaterialIndex  = -1;

    // Free-form metadata (USD `dojo:*` attrs, glTF `extras` flatten).
    // Loader-provided keys are documented per-loader; the engine only reads
    // a small whitelist (e.g. "mgfx:tag", "mgfx:visible").
    std::unordered_map<std::string, std::string> metadata;

    // EXT_mesh_gpu_instancing (KHR_mesh_gpu_instancing): per-instance
    // world-space transforms. Empty → single-instance draw (`transform`
    // above is the world matrix). Non-empty → instanced draw, where
    // `transform` is the *node's* world matrix (used as the groupModel
    // for the engine's instanced kernel) and each entry here is the
    // per-instance world matrix relative to that group. The render side
    // (Engine::adopt) routes non-empty entries to drawInstanced.
    // EXT_mesh_gpu_instancing: per-instance world-space transforms.
    std::vector<math::mat4> instanceTransforms;

    // Optional rich per-instance records. When non-empty these take precedence
    // over instanceTransforms, instanceTints and instancePbrOverrides. Models
    // are relative to transform, and tints are multiplied by baseColorTint.
    // PBR x/y override metallic/roughness, w carries emission or wind intent,
    // and z is reserved for the bit-packed skinning palette offset. Adoption
    // replaces z for skinned objects; velocity is retained with the record.
    std::vector<InstanceData> instanceAttributes;

    // Optional per-instance color tints and PBR overrides (`metallic`,
    // `roughness`, `reserved`, `additiveEmission`). When non-empty, entry `i`
    // modulates `instanceTransforms[i]` (or single-instance draw when size == 1).
    math::vec4 baseColorTint = math::vec4(1.0f);
    std::vector<math::vec4> instanceTints;
    std::vector<math::vec4> instancePbrOverrides;

    // Declarative vertex/pass feature hints (also inferred from metadata keys
    // "mgfx:wind_sway" == "true" and "mgfx:no_shadows" == "true").
    bool windSway    = false;
    bool castShadows = true;

    // Skinning (Phase 7)
    bool hasSkinning = false;
    // Overlap is compatible only when source-backed users produce identical
    // finite palette values. Animator re-admits that sharing for each pose.
    std::uint32_t jointOffset = 0; // Index into Scene::jointMatrices
    std::uint32_t numJoints = 0;
    // Source-backed stored entries must match the evaluated source pose at
    // validation; -1 retains the manually supplied finite/range contract.
    std::int32_t skinIndex = -1;

    // Appended CPU-only binding; does not change GPU draw-record layouts.
    // Instanced objects share this group pose and their existing local matrices.
    NodePoseBinding nodePose{};

    // Cold adoption hint: isolate this object's static batches so callers can
    // later replay them individually with external placement, tint, or selection.
    bool preserveIndividualReplay = false;
    // Survives adoption, batching and cached/individual replay.
    VisibilityPolicy visibility = VisibilityPolicy::Normal;
};

// ─── Scene Graph & Skinning (Phase 7) ────────────────────────────────────
struct Node {
    std::string name;
    // -1 is a forest root; every child's parent must name its owning node.
    // Import and animation reject contradictory or cyclic ownership.
    std::int32_t parent = -1;
    std::vector<std::int32_t> children;

    math::vec3 translation = math::vec3(0.0f);
    math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f); // (w, x, y, z)
    math::vec3 scale = math::vec3(1.0f);
    math::mat4 matrix = math::mat4(1.0f);
    bool useMatrix = false;

    // Retained evaluated pose. glTF initializes the full admitted forest at
    // import; Animator evaluates that same full forest from matrix/TRS.
    math::mat4 globalTransform = math::mat4(1.0f);
};

struct Skin {
    std::string name;
    std::vector<std::int32_t> joints; // indices into scene.nodes
    std::vector<math::mat4> inverseBindMatrices;
};

// ─── Animation (Phase 7) ─────────────────────────────────────────────────
enum class Interpolation : std::int32_t { Linear, Step, CubicSpline };
enum class TargetPath : std::int32_t { Translation, Rotation, Scale, Weights };

struct AnimationSampler {
    std::vector<float> input;       // time in seconds
    std::vector<float> output;      // flattened values (vec3, quat, or scalars)
    Interpolation interpolation = Interpolation::Linear;
};

struct AnimationChannel {
    std::int32_t samplerIndex = -1;
    std::int32_t targetNode = -1;
    TargetPath targetPath = TargetPath::Translation;
};

struct Animation {
    std::string name;
    std::vector<AnimationSampler> samplers;
    std::vector<AnimationChannel> channels;
};

// ─── The aggregate ───────────────────────────────────────────────────────
struct Scene {
    std::string sourcePath;          // file path the loader was handed
    std::string sourceFormat;        // "GLTF" / "GLB" / "USD" / "USDZ" / "PROCEDURAL"

    std::vector<MeshData>          meshes;
    std::vector<MaterialDef>       materials;
    std::vector<TextureSource>     textures;
    std::vector<SceneObject>       objects;
    std::vector<pbr::LightDescriptor> lights;

    std::vector<Animation>         animations;
    std::vector<Node>              nodes;
    // Selected roots control drawable extraction, not retained pose coverage.
    // Animator follows the complete Node parent/children forest independently.
    std::vector<std::int32_t>      rootNodes;
    std::vector<Skin>              skins;

    // Skinning (Phase 7): evaluated joint matrices ready for SSBO upload.
    std::vector<math::mat4>        jointMatrices;

    // Optional — not every format authors atmosphere. Loaders that do
    // (e.g. a mGFX-native sidecar) stamp it; consumers ignore the default.
    pbr::Atmosphere atmosphere{};
    bool atmosphereAuthored = false;

    // Cold submission preference, independent of authored appearance. Adoption
    // may retain finer bounds for eligible single-instance static batches when
    // generic GPU culling is off. Other scenes keep coarse static replay.
    bool preferStaticChunkReplay = false;

    // Cold opt-in for packing eligible unskinned opaque/alpha-masked PBR meshes
    // into 32-byte RigidVertex32 VBOs (3.0x smaller than 96-byte skinning Vertex)
    // when the active DirectForward + ShadowPass generation exposes Rigid32
    // pipelines. False by default so existing canonical scene tests stay unchanged.
    bool preferCompactRigidVertices = false;

    // Cold opt-in for coalescing uniform-resolution prepared domain PBR materials
    // into VK_IMAGE_VIEW_TYPE_2D_ARRAY descriptors indexed by per-instance
    // materialSlice on 64-byte StaticAffineInstance64 streams (MNP-11).
    bool preferDomainArrayCoalescing = false;

    // Spatial zoning threshold & cell scale (in multiples of median instance
    // radius) for static multi-instance batch partitioning during adoption.
    // Defaults to 16.0f so batch-count-constrained scenes remain unchanged;
    // scenes opting into finer per-eye frustum/LRZ culling set e.g. 3.0f..4.0f.
    float staticBatchRadiusScale = 16.0f;

    // Optional adoption-time chunk-replay pruning and contiguous static-batch
    // coalescing thresholds (0.0f disables them so canonical tests stay unchanged).
    float minChunkReplayRadius = 0.0f;
    float maxCoalescedBatchRadius = 0.0f;

    // Apply a shared SceneOptimizationPolicy preset to this Scene descriptor.
    template <typename Policy>
    void applyOptimizationPolicy(const Policy& policy) noexcept {
        Policy::applyTo(*this, policy);
    }

    // Asset-wide metadata (e.g. axis convention, asset.generator).
    std::unordered_map<std::string, std::string> metadata;

    // Lightweight stats — useful for the boundary-drop summary line.
    std::size_t triangleCount() const noexcept {
        std::size_t n = 0;
        for (const auto& m : meshes) n += m.indices.size() / 3;
        return n;
    }
};

}  // namespace mgfx::scene
