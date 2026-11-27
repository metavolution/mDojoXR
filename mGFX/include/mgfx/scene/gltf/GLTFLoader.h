#pragma once
//
// mgfx/scene/gltf/GLTFLoader.h — glTF 2.0 + GLB 2.0 loader.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Concrete IAssetFormatLoader for the glTF format family:
//
//   * GLB binary (one-file, magic `glTF` at byte 0, embedded JSON + binary
//     buffer + optionally embedded image buffers in the BIN chunk)
//   * glTF 2.0 ASCII (`{` opener, sidecar .bin + sidecar texture files)
//
// Implementation notes (file is single-TU around tinygltf):
//
//   * `TINYGLTF_IMPLEMENTATION` is `#define`d in GLTFLoader.cpp ONLY. Any
//     other TU that #includes tiny_gltf.h must skip the implementation.
//
//   * tinygltf bundles `stb_image.h` + `json.hpp`; we use those bundled
//     copies (lets us not fight version drift with the standalone stb fetch
//     used by Font.cpp).
//
//   * Embedded image bytes (GLB BIN chunk slices for texture URIs of the
//     form `data:image/...` with base64, OR bufferView-backed images) are
//     handed to EmbeddedImageStore → the engine retrieves them by
//     `embedded://N` URI at GPU upload time. **No base64 round-trip on the
//     hot path**, which is the legacy 26-second savings.
//
//   * Scene-graph: nodes are walked depth-first; per-primitive transforms
//     are baked into world space and stored on `SceneObject.transform`.
//     The node tree is also retained in Scene for animation.
//     Before copying nodes or traversing them, iterative admission requires a
//     forest with valid children, unique parent/edge ownership and no cycles.
//     Selected roots must be distinct and parentless. Every retained branch
//     has at most 256 nodes per root-to-leaf path, counting its root as one;
//     this bounds loader/Animator recursion, including unselected branches.
//     Parsed matrix/TRS data decode once into retained Scene::nodes. Present
//     shapes and finite float components are required; matrix and TRS exclude
//     each other. Nonzero rotations normalize before initial/animated use.
//     Initial globals for the full admitted forest are computed once, rejecting
//     arithmetic overflow. Objects and skin palettes borrow those same globals;
//     selected scene roots still exclusively determine emitted objects.
//
//   * Skins: inverse-bind matrices are decoded once as column-major MAT4/FLOAT
//     into Scene::skins. Initial joint poses and Animator use that same owner.
//     Missing inverse-bind accessors mean identity; invalid ranges/layouts,
//     non-finite values and unsupported sparse matrices reject extraction.
//     The registry converts content errors to diagnostic failed outcomes.
//     Skin/joint-node/skeleton references must exist; only -1 means an omitted
//     optional reference. Drawn skinned primitives require JOINTS_0/WEIGHTS_0.
//     Every joint lane fits its bound skin palette, including zero-weight lanes
//     because shaders still fetch them. Weights stay authored, nonnegative and
//     nonzero per vertex; combined palette storage fits 32-bit draw addressing.
//     Skinned mesh transforms require a finite float-representable inverse.
//     Initial palette products use double intermediates and must fit finite
//     float matrices before storage; singular/unrepresentable content rejects.
//     This does not establish numerical conditioning or later Animator safety.
//
//   * Accessors: geometry, instancing, skin and animation reads share one
//     checked borrowed byte view. References, shape, scalar width, alignment,
//     stride and last-element extent are admitted before decoding. Sparse and
//     unsupported layouts reject extraction instead of inventing default data.
//     Scalar copies avoid typed-pointer aliasing; normalized UV/color/weight
//     data decode into floats, while joint/mesh indices retain integer values.
//     Omitted bufferViews supply glTF-defined zero values. Instance rotations
//     additionally admit normalized signed BYTE/SHORT; attribute counts match.
//     TRS animation channels bind shape/value counts to ordered keyframes.
//     Animator supports STEP/LINEAR/CUBICSPLINE for TRS channels; cubic
//     tangents retain their authored derivatives per second. Morph-weight
//     channels are retained but not evaluated by the current Animator.
//
//   * Primitive admission: present consumed attributes must match POSITION
//     count and cannot use the absent-accessor sentinel. JOINTS_0/WEIGHTS_0
//     appear together. Supported triangle indices reference an admitted vertex;
//     TRIANGLES have complete triples before geometry repair or publication.
//     Defaults apply only to absent attributes, never truncated authored data.
//
//   * Triangulation: we accept the glTF spec's `mode == TRIANGLES` directly
//     and FAN-triangulate `TRIANGLE_FAN` and `TRIANGLE_STRIP`. Other modes
//     (LINES, POINTS) emit a boundary-drop and are skipped.
//
//   * KHR_lights_punctual → LightDescriptor[] (Directional/Point/Spot only;
//     Area is not in the punctual ext).
//
//   * Supported KHR_materials_* fields map into MaterialDef through the
//     scalar/vector/texture descriptor tables; unsupported fields are
//     reported through BoundaryDropLogger.
//     Consumed material/texture/image/sampler references are admitted before
//     indexing or texture-cache arithmetic. Only optional -1 IDs receive
//     absence defaults; consumed images must exist. Sampler wrap/filter intent
//     must have a supported mapping. Declared supported-extension texture
//     indices must be finite, nonnegative integral values fitting int.
//     This post-parse admission does not qualify tinygltf image byte reads.
//
//   * KHR_texture_transform: the first active texture slot supplies one baked
//     UV0 mapping (baseColor, metallicRoughness, normal, occlusion, emissive,
//     then the extension texture registry). UVs apply scale, then rotation,
//     then offset. Inactive slots do not supply recipes. Divergent active
//     mappings and unsupported effective texCoord sets use the configured
//     boundary logger; per-slot UV streams are not represented. Retained
//     extension values require finite float components and valid shapes.
//     Authored tangent frames keep their existing ownership and semantics.
// ───────────────────────────────────────────────────────────────────────────

#include <array>
#include <span>
#include <string_view>

#include "mgfx/scene/IAssetFormatLoader.h"

namespace mgfx::scene::gltf {

class GLTFLoader final : public IAssetFormatLoader {
public:
    GLTFLoader();
    ~GLTFLoader() override;

    std::string_view formatName() const noexcept override { return "GLTF"; }

    std::span<const std::string_view> extensions() const noexcept override {
        return {m_extensions.data(), m_extensions.size()};
    }

    bool canHandle(const AssetHeaderView& header) const noexcept override;

    AssetCapabilityReport staticCapabilities() const noexcept override;

    bool load(std::string_view path, FormatLoadOutcome& outResult) override;

    // Direct single-mesh loader utility
    static bool loadMeshFromGLTF(std::string_view path, MeshData& outMesh);

private:
    static constexpr std::array<std::string_view, 2> m_extensions = {".glb", ".gltf"};
};

// Standalone function matching experimental
bool loadMeshFromGLTF(std::string_view path, MeshData& outMesh);

}  // namespace mgfx::scene::gltf
