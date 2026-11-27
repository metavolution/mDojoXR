// mgfx/vk/Mesh.h — Vertex layout + vertex+index buffer pair.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// A Mesh is a pair (VBO, IBO) plus the index count. The canonical Vertex
// is defined in scene/Vertex.h and shared by CPU assets and the renderer.
// Its layout, vertexInputDescription(), and the GLSL shader inputs must
// change together: the vertex data shape is part of the renderer's ABI.
//
// Phase 1 layout (matches glTF + the older renderer's Vertex bit-for-bit):
//
//   location 0: vec3 position   offset  0   bytes  0..11
//   location 1: vec3 normal     offset 12   bytes 12..23
//   location 2: vec2 uv         offset 24   bytes 24..31
//   location 3: vec4 color      offset 32   bytes 32..47   (COLOR_0; default white)
//   location 4: vec4 tangent    offset 48   bytes 48..63   (xyz=tangent, w=handedness ±1)
//   location 11: uvec4 joints   offset 64   bytes 64..79   (JOINTS_0)
//   location 12: vec4 weights   offset 80   bytes 80..95   (WEIGHTS_0)
//   total stride: 96 bytes
//
// The canonical Vertex is fixed in stone. Adding a new attribute means
// changing scene::Vertex, vertexInputDescription(), and the mesh shaders all
// at once — that's deliberate ABI coupling.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <span>

#include <vulkan/vulkan.h>

#include "mgfx/math/Types.h"
#include "mgfx/scene/Vertex.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Instance.h"

namespace mgfx::vk {

class Context;

using Vertex = scene::Vertex;
static_assert(sizeof(Vertex) == 96,
              "Vertex layout drift — shader vertex input depends on this");

// Renderer-derived water surface ABI. The obstacle interval is consumed only
// by presentation interpolation; it never changes scientific water state.
struct WaterVertex {
    math::vec3 position;
    math::vec3 normal;
    float obstacleLow, obstacleHigh, ground;
    float coverage, foam;
    // RGB: UNORM8 of color/1.25. High byte: bit 0 native wet,
    // bit 1 obstacle column exists (its interval may still be invalid).
    std::uint32_t colorAndWet;
};
static_assert(sizeof(WaterVertex)==48);
static_assert(offsetof(WaterVertex,position)==0 && offsetof(WaterVertex,normal)==12 &&
              offsetof(WaterVertex,obstacleLow)==24 && offsetof(WaterVertex,coverage)==36 &&
              offsetof(WaterVertex,foam)==40 && offsetof(WaterVertex,colorAndWet)==44);

// Compact 32-byte unskinned rigid vertex ABI (MNP-08: -66.7% VBO & Adreno 740
// binning/rendering attribute fetch traffic vs 96-byte skinning-ready Vertex).
// Uses 100% Vulkan-1.0-mandatory vertex buffer formats:
//   loc 0: R32G32B32_SFLOAT           position      (bytes  0..11)
//   loc 1: A2B10G10R10_UNORM_PACK32   normalPacked  (bytes 12..15, q={1,512,1023} -> {-1,0,+1})
//   loc 2: R32G32_SFLOAT              uv            (bytes 16..23)
//   loc 3: R8G8B8A8_UNORM             colorRgba8    (bytes 24..27, rgb = color.rgb / 1.5, a = color.a)
//   loc 4: A2B10G10R10_UNORM_PACK32   tangentPacked (bytes 28..31, xyz = tangent, w = handedness ±1)
struct RigidVertex32 {
    math::vec3    position{0.0f};
    std::uint32_t normalPacked = 0;
    math::vec2    uv{0.0f};
    std::uint8_t  colorRgba8[4]{170u, 170u, 170u, 255u}; // 170/255 * 1.5 == 1.0f bit-exact
    std::uint32_t tangentPacked = 0;
};
static_assert(sizeof(RigidVertex32) == 32,
              "RigidVertex32 layout drift — MGFX_MESH_RIGID32 shaders depend on 32-byte stride");
static_assert(offsetof(RigidVertex32, position)      ==  0);
static_assert(offsetof(RigidVertex32, normalPacked)  == 12);
static_assert(offsetof(RigidVertex32, uv)            == 16);
static_assert(offsetof(RigidVertex32, colorRgba8)    == 24);
static_assert(offsetof(RigidVertex32, tangentPacked) == 28);

[[nodiscard]] inline std::uint32_t packUnorm10AxisExact(
    const math::vec3& v, std::uint32_t alpha2Bits = 3u) noexcept {
    const auto q10 = [](float c) noexcept -> std::uint32_t {
        if (!std::isfinite(c)) return 512u;
        const float clamped = c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c);
        const int qi = static_cast<int>((clamped + 1.0f) * 511.0f + 0.5f) + 1;
        return static_cast<std::uint32_t>(qi < 1 ? 1 : (qi > 1023 ? 1023 : qi));
    };
    return (q10(v.x)) | (q10(v.y) << 10u) | (q10(v.z) << 20u) | ((alpha2Bits & 3u) << 30u);
}

[[nodiscard]] inline RigidVertex32 packRigidVertex32(const Vertex& src) noexcept {
    RigidVertex32 dst{};
    dst.position = src.position;
    dst.normalPacked = packUnorm10AxisExact(src.normal, 3u);
    dst.uv = src.uv;
    const auto qRgb = [](float c) noexcept -> std::uint8_t {
        if (!std::isfinite(c) || c <= 0.0f) return 0u;
        const float scaled = (c > 1.5f ? 1.5f : c) * (255.0f / 1.5f); // 170.0f * c
        const int qi = static_cast<int>(scaled + 0.5f);
        return static_cast<std::uint8_t>(qi < 0 ? 0 : (qi > 255 ? 255 : qi));
    };
    const auto qAlpha = [](float a) noexcept -> std::uint8_t {
        if (!std::isfinite(a) || a <= 0.0f) return 0u;
        const float scaled = (a > 1.0f ? 1.0f : a) * 255.0f;
        const int qi = static_cast<int>(scaled + 0.5f);
        return static_cast<std::uint8_t>(qi < 0 ? 0 : (qi > 255 ? 255 : qi));
    };
    dst.colorRgba8[0] = qRgb(src.color.x);
    dst.colorRgba8[1] = qRgb(src.color.y);
    dst.colorRgba8[2] = qRgb(src.color.z);
    dst.colorRgba8[3] = qAlpha(src.color.w);
    const std::uint32_t handedness2 = (std::isfinite(src.tangent.w) && src.tangent.w < 0.0f) ? 0u : 3u;
    dst.tangentPacked = packUnorm10AxisExact(math::vec3(src.tangent), handedness2);
    return dst;
}

enum class MeshVertexFormat : std::uint8_t { Canonical, Water, Rigid32 };

// Phase 1: 1 binding (per-vertex), 7 attributes.
// Phase 2.6: 2 bindings (per-vertex + per-instance), 13 attributes
//   binding 1: InstanceData (112 B), inputRate=INSTANCE
//     loc 5..8 = mat4 model        (4× vec4)
//     loc 9    = vec4 baseColorTint
//     loc 10   = vec4 pbrOverride  (x=metallic, y=roughness; -1 = inherit)
//
// Vectors (not std::array) because Phase 2.1's post pipeline uses an
// EMPTY vertex layout — its full-screen triangle is gl_VertexIndex-driven.
// Same struct, different sizes; one less type to plumb through Pipeline.
struct VertexInputDescription {
    std::vector<VkVertexInputBindingDescription>   bindings;
    std::vector<VkVertexInputAttributeDescription> attributes;
};

// Canonical mesh-pipeline vertex layout (binding 0 + binding 1, 13 attrs).
VertexInputDescription vertexInputDescription();

// Full-instance opaque-unlit layout: retain canonical 96/112-byte strides,
// expose only position, color, model, tint and emission override attributes.
// No repacking, skinning, normal/tangent or texture-coordinate inputs.
VertexInputDescription opaqueUnlitVertexInputDescription();

// Water-surface layout: canonical bindings with binding 0 re-strided to the
// 48-byte WaterVertex (loc 0 position, loc 1 normal, loc 2 coverage/foam,
// loc 3 packed colorAndWet); uv/tangent/skinning inputs are absent.
VertexInputDescription waterVertexInputDescription();

// Unskinned 32-byte RigidVertex32 mesh layout (binding 0 = 32 B RigidVertex32,
// binding 1 = 112 B InstanceData; loc 0..4 per-vertex, loc 5..10 per-instance).
VertexInputDescription rigid32VertexInputDescription();
VertexInputDescription rigid32ShadowOpaqueVertexInputDescription();
VertexInputDescription rigid32ShadowVertexInputDescription();

// Unskinned 64-byte StaticAffineInstance64 mesh/shadow layouts (MNP-09:
// binding 0 = 32 B RigidVertex32 or 96 B Vertex, binding 1 = 64 B StaticAffineInstance64).
VertexInputDescription affine64VertexInputDescription(bool rigid32 = true);
VertexInputDescription affine64ShadowOpaqueVertexInputDescription(bool rigid32 = true);
VertexInputDescription affine64ShadowVertexInputDescription(bool rigid32 = true);

// Compact-instance mesh layout.  CompactInstanceData is a different ABI from
// InstanceData: locations 5..8 are position/radius, tint, PBR override, and
// velocity; locations 9/10 are intentionally absent.  It must be selected
// with mesh_compact.vert rather than reusing the canonical layout, otherwise
// Vulkan validates attributes against the wrong shader interface.
VertexInputDescription compactVertexInputDescription();

// Position-only opaque shadow layout. Fully opaque shadow casters cannot
// discard texels, so they do not need UV, vertex colour, or instance tint.
// Same bindings + strides as the mesh layout; exposed attrs are position
// (loc 0) and instance model (loc 5..8).
VertexInputDescription shadowOpaqueVertexInputDescription();

// Slim shadow-pass layout: same bindings + strides as the mesh layout (so
// the same VBO + instance arena bind without re-allocation), but only the
// attributes shadow.vert actually consumes: position (loc 0), UV/color for
// alpha-mask clipping (loc 2/3), instance model (loc 5..8), and instance
// tint alpha (loc 9). Eliminates the "attribute at location N not consumed"
// pipeline-creation warnings.
VertexInputDescription shadowVertexInputDescription();

// Position-only opaque shadow layout for 64-byte CompactInstanceData casters
// (shadow_compact_opaque.vert / shadow_opaque_compact.vert: loc 0 pos,
// loc 5 posRadius, loc 7 pbrOverride, loc 8 velocity, loc 11 joints,
// loc 12 weights).
VertexInputDescription compactShadowOpaqueVertexInputDescription();

// Alpha-masked shadow layout for 64-byte CompactInstanceData casters
// (shadow_compact.vert: adds loc 2 uv, loc 3 color, loc 6 baseColorTint).
VertexInputDescription compactShadowVertexInputDescription();

// Compact 32-byte per-glyph instance record for TextPass (Phase 9B).
// Replaces 112-byte InstanceData + 96-byte Vertex VBO fetch (-71.4% instance
// stride, zero VBO fetch via gl_VertexIndex procedural quad corners).
struct TextGlyphInstance {
    math::vec4    ndcRect{0.0f};     // (ndcX0, ndcY0, ndcX1, ndcY1) — loc 0, R32G32B32A32_SFLOAT
    // All zero is reserved for a solid overlay rectangle; nonempty glyphs
    // have a nonzero atlas rectangle. text.vert decodes it to negative UV.
    std::uint16_t uvRectUnorm[4]{};  // (u0, v0, u1, v1) in [0, 65535] — loc 1, R16G16B16A16_UNORM
    std::uint16_t colorHalf[4]{};    // linear/HDR RGBA16F — loc 2, R16G16B16A16_SFLOAT
};
static_assert(sizeof(TextGlyphInstance) == 32,
              "TextGlyphInstance layout drift — text.vert depends on 32-byte stride");
static_assert(offsetof(TextGlyphInstance, ndcRect)     ==  0, "");
static_assert(offsetof(TextGlyphInstance, uvRectUnorm) == 16, "");
static_assert(offsetof(TextGlyphInstance, colorHalf)   == 24, "");

// Compact text-pipeline layout — Phase 9B: 1 per-instance binding (binding 0,
// 32-byte TextGlyphInstance) and 3 attributes (loc 0 ndcRect, loc 1 uvRect,
// loc 2 color). Quad corners are generated from gl_VertexIndex in text.vert.
// (Supersedes the Phase 3.3 layout that reused the canonical Vertex +
// InstanceData bindings with the unit-quad mesh.)
VertexInputDescription textVertexInputDescription();

// Empty vertex layout for full-screen-triangle / compute-tail pipelines.
inline VertexInputDescription noVertexInput() { return {}; }

inline constexpr std::uint32_t kInstanceBinding = 1;

struct MeshChunk {
    std::uint32_t firstIndex;
    std::uint32_t indexCount;
    math::BoundingSphere bounds;
};

// ───────────────────────────────────────────────────────────────────────────
class Mesh {
public:
    // Borrows externally owned GPU buffers. The caller must keep both buffers
    // alive for the mesh lifetime and GPU retirement. Handles, binding usage,
    // byte coverage and chunk spans are checked; GPU index contents and device/
    // synchronization identity remain caller assertions (no readback).
    Mesh(Context& ctx, Buffer* vboRef, Buffer* iboRef,
         std::size_t vertexCount, std::size_t indexCount,
         std::vector<MeshChunk> chunks = {});

    // Owns buffers created from CPU vertex/index data. Original host counts are
    // admitted before uint32 narrowing/byte multiplication/native allocation.
    // Requires non-null readable arrays and in-range indices/chunk spans even
    // for async creation. Caller owns readable storage for the declared lengths;
    // async creation allocates without uploading and does not borrow CPU arrays.
    Mesh(Context& ctx,
         const Vertex* vertices, std::size_t vertexCount,
         const std::uint32_t* indices, std::size_t indexCount,
         bool async = false,
         std::vector<MeshChunk> chunks = {});
    Mesh(Context& ctx,
         const Vertex* vertices, std::size_t vertexCount,
         const std::uint32_t* indices, std::size_t indexCount,
         MeshVertexFormat format,
         bool async = false,
         std::vector<MeshChunk> chunks = {});
    // Suballocated slice inside shared scene-owned VBO/IBO arenas (MNP-11).
    // Chunk spans remain mesh-local [0..indexCount); hardware draw submission
    // adds baseFirstIndex and baseVertex automatically.
    Mesh(Context& ctx,
         std::shared_ptr<Buffer> sharedVbo,
         std::shared_ptr<Buffer> sharedIbo,
         const Vertex* vertices, std::size_t vertexCount,
         const std::uint32_t* indices, std::size_t indexCount,
         std::int32_t baseVertex,
         std::uint32_t baseFirstIndex,
         MeshVertexFormat format,
         std::vector<MeshChunk> chunks = {});
    // Transferred buffers have the same coverage/usage/content contract as the
    // borrowed constructor, with native lifetime now held by this Mesh.
    Mesh(Context& ctx, std::unique_ptr<Buffer> vbo, std::unique_ptr<Buffer> ibo,
         std::size_t vertexCount, std::size_t indexCount,
         std::vector<MeshChunk> chunks = {});
    // Adopt shared native buffers, including cache-slot alias owners. The caller
    // supplies conservative local bounds and remains responsible for the
    // producer-to-index/vertex synchronization before each draw. Handles,
    // binding usage, context identity and byte coverage (per `format` stride)
    // are checked.
    Mesh(Context& ctx, std::shared_ptr<Buffer> vbo, std::shared_ptr<Buffer> ibo,
         std::uint32_t vertexCount, std::uint32_t indexCount,
         const math::BoundingSphere& bounds, MeshVertexFormat format = MeshVertexFormat::Canonical);

    Mesh(Context& ctx,
         const std::vector<Vertex>& vertices,
         const std::vector<std::uint32_t>& indices,
         bool async = false,
         std::vector<MeshChunk> chunks = {})
        : Mesh(ctx, vertices.data(), vertices.size(),
               indices.data(), indices.size(), async, std::move(chunks)) {}

    // Updates this mesh in-place using host-visible persistently mapped buffers
    // with geometric capacity growth (1.5x), avoiding per-frame vkAllocateMemory
    // calls and mid-frame synchronous staging fence waits. Counts, index range
    // and chunk spans pass the same admission as the owning constructor. The
    // caller must ensure no in-flight GPU work still reads the previous
    // contents (single host-visible copy; no per-frame-slot ring).
    void updateDynamic(Context& ctx,
                       const Vertex* vertices, std::size_t vertexCount,
                       const std::uint32_t* indices, std::size_t indexCount,
                       std::vector<MeshChunk> chunks = {});

    void updateDynamic(Context& ctx,
                       std::span<const Vertex> vertices,
                       std::span<const std::uint32_t> indices,
                       std::vector<MeshChunk> chunks = {}) {
        updateDynamic(ctx,
                      vertices.data(), vertices.size(),
                      indices.data(), indices.size(),
                      std::move(chunks));
    }

    [[nodiscard]] static std::unique_ptr<Mesh> makeDynamic(
        Context& ctx,
        std::span<const Vertex> vertices,
        std::span<const std::uint32_t> indices,
        std::vector<MeshChunk> chunks = {});

    ~Mesh() = default;
    Mesh(const Mesh&)            = delete;
    Mesh& operator=(const Mesh&) = delete;
    Mesh(Mesh&&) noexcept        = default;
    Mesh& operator=(Mesh&&) noexcept = default;

    [[nodiscard]] bool ownsBuffers() const noexcept { return m_vbo != nullptr && m_ibo != nullptr; }
    [[nodiscard]] bool borrowsBuffers() const noexcept { return m_vboRef != nullptr && m_iboRef != nullptr; }
    [[nodiscard]] bool hasBuffers() const noexcept { return resolveVertexBuffer() && resolveIndexBuffer(); }
    VkBuffer vertexBuffer() const noexcept {
        const Buffer* buffer = resolveVertexBuffer();
        return buffer ? buffer->handle() : VK_NULL_HANDLE;
    }
    VkBuffer indexBuffer() const noexcept {
        const Buffer* buffer = resolveIndexBuffer();
        return buffer ? buffer->handle() : VK_NULL_HANDLE;
    }

    // Owned-buffer lifetime anchors. Asynchronous queue-family handoff may outlive
    // the Mesh object itself by one frame; sharing only the two Buffer owners lets
    // synchronization retain native objects without extending unrelated mesh state.
    // Borrowed/interop meshes return null because their lifetime remains external.
    [[nodiscard]] std::shared_ptr<Buffer> vertexBufferLifetime() const noexcept { return m_vbo; }
    [[nodiscard]] std::shared_ptr<Buffer> indexBufferLifetime() const noexcept { return m_ibo; }
    // EXP spelling of the same owners: owned destinations can outlive the mesh
    // during import retirement. Borrowed meshes deliberately expose no
    // fabricated ownership token.
    [[nodiscard]] std::shared_ptr<Buffer> vertexBufferOwner() const noexcept { return m_vbo; }
    [[nodiscard]] std::shared_ptr<Buffer> indexBufferOwner() const noexcept { return m_ibo; }

    std::uint32_t vertexCount() const noexcept { return m_vertexCount; }
    std::uint32_t indexCount()  const noexcept { return m_indexCount;  }
    [[nodiscard]] std::int32_t  baseVertex()     const noexcept { return m_baseVertex;     }
    [[nodiscard]] std::uint32_t baseFirstIndex() const noexcept { return m_baseFirstIndex; }
    [[nodiscard]] MeshVertexFormat vertexFormat() const noexcept { return m_vertexFormat; }
    [[nodiscard]] std::size_t vertexStride() const noexcept {
        return m_vertexFormat == MeshVertexFormat::Water   ? sizeof(WaterVertex)
             : m_vertexFormat == MeshVertexFormat::Rigid32 ? sizeof(RigidVertex32)
                                                           : sizeof(Vertex);
    }
    
    const math::BoundingSphere& bounds() const noexcept { return m_bounds; }
    std::span<const MeshChunk>  chunks() const noexcept { return m_chunks; }

    // Replacing one triangle-list draw with chunk draws must preserve every
    // complete triangle exactly once. Valid individual spans alone can still
    // overlap, leave gaps, or split a triangle at a draw boundary.
    [[nodiscard]] bool hasCompleteTriangleChunkPartition() const noexcept {
        if (m_chunks.empty() || m_indexCount == 0) return false;
        std::uint32_t nextIndex = 0;
        for (const auto& chunk : m_chunks) {
            if (chunk.firstIndex != nextIndex || chunk.indexCount == 0 ||
                chunk.indexCount % 3u != 0 ||
                chunk.indexCount > m_indexCount - nextIndex) {
                return false;
            }
            // The subtraction guard keeps nextIndex within the mesh and
            // makes this addition safe even at the uint32 boundary.
            nextIndex += chunk.indexCount;
        }
        return nextIndex == m_indexCount;
    }

    // Convenience: bind VBO+IBO and emit vkCmdDrawIndexed once.
    void draw(VkCommandBuffer cmd, std::uint32_t instanceCount = 1) const;

    // ─── Built-in primitives ──────────────────────────────────────────────
    // Unit cube centered at origin, side length 2 (vertices at ±1). 24
    // unique vertices (4 per face, distinct normals/UVs), 36 indices.
    static Mesh makeCube(Context& ctx);

    // UV sphere of `radius`, with `meridians` longitudinal lines and
    // `parallels` latitudinal rings. Pole-singular UVs (avoid this layout
    // for high-frequency normal maps; fine for material-only PBR demos).
    // Defaults give a smooth-but-cheap (32 × 16 = 562-vertex) sphere.
    static Mesh makeSphere(Context& ctx,
                            float radius = 1.0f,
                            std::uint32_t meridians = 32,
                            std::uint32_t parallels = 16);

    // XZ plane centred at origin, span `size` × `size`, normal +Y, single
    // UV-tile spanning the patch. `subdivisions` controls grid resolution
    // (>= 1 produces a regular triangle mesh; useful for tessellation tests).
    static Mesh makePlane(Context& ctx,
                           float size = 2.0f,
                           std::uint32_t subdivisions = 1);

    // Capped cylinder: Y-aligned, radius `r`, height `h` (extents ±h/2),
    // `radialSegments` around the circumference.
    static Mesh makeCylinder(Context& ctx,
                              float radius = 0.5f,
                              float height = 2.0f,
                              std::uint32_t radialSegments = 32);

    // Torus (donut shape) centered at origin, lying in the XZ plane.
    // `mainRadius` is the distance from the center to the middle of the tube.
    // `tubeRadius` is the radius of the tube itself.
    // `mainSegments` controls resolution around the main axis.
    // `tubeSegments` controls resolution around the tube.
    static Mesh makeTorus(Context& ctx,
                           float mainRadius = 1.0f,
                           float tubeRadius = 0.3f,
                           std::uint32_t mainSegments = 48,
                           std::uint32_t tubeSegments = 24);

    // Procedural Torus Knot mesh.
    // `p` and `q` determine the knot shape (e.g. p=2, q=3 is a trefoil knot).
    // `mainRadius` is the scale of the knot.
    // `tubeRadius` is the thickness of the tube.
    // `tubularSegments` is the number of segments along the knot path.
    // `radialSegments` is the number of segments around the tube circumference.
    static Mesh makeTorusKnot(Context& ctx,
                               float mainRadius = 1.0f,
                               float tubeRadius = 0.3f,
                               std::uint32_t p = 2,
                               std::uint32_t q = 3,
                               std::uint32_t tubularSegments = 128,
                               std::uint32_t radialSegments = 32);

    // Closed water-bottle silhouette — surface of revolution around the Y
    // axis. 5-point profile: straight body for ~65% of `height`, a short
    // shoulder taper, and a straight neck up to the closed mouth. Bottom
    // and mouth are closed with flat ±Y caps so the mesh is watertight
    // (suitable for translucent IoR refraction without seeing through to
    // an open interior). `radialSegments` controls circumferential density.
    static Mesh makeBottle(Context& ctx,
                            float bodyRadius   = 0.45f,
                            float neckRadius   = 0.18f,
                            float height       = 1.40f,
                            std::uint32_t radialSegments = 48);

    // 2D unit quad in the XY plane — 4 vertices at (0,0,0), (1,0,0),
    // (1,1,0), (0,1,0); 6 indices. The text pipeline (Phase 3.3) uses
    // this as a per-glyph base mesh whose corners get scaled+translated
    // to NDC per-instance via the instance model matrix. Normals/UVs/
    // colors/tangents are zeroed; only `position.xy` is meaningful. UI
    // overlay passes can reuse it the same way.
    static Mesh makeUnitQuad(Context& ctx);

    // Procedural 3D Fractal Tree mesh. Generates a trunk with recursively smaller branches,
    // using a simple L-system-like approach. Returns a single concatenated mesh of all branches.
    static Mesh makeTree(Context& ctx, float height = 4.0f, float baseRadius = 0.4f, std::uint32_t iterations = 4);

    // Static un-displaced grid mesh for GPU-side relief displacement.
    // Maps [-1, 1] in XY, used as base geometry for the vertex shader.
    static Mesh makeDenseGrid(Context& ctx,
                              std::uint32_t gridResX = 128,
                              std::uint32_t gridResY = 128);

private:
    // Empty shell for makeDynamic(); filled by updateDynamic() before return.
    Mesh() = default;

    [[nodiscard]] const Buffer* resolveVertexBuffer() const noexcept {
        return m_vbo ? m_vbo.get() : m_vboRef;
    }
    [[nodiscard]] const Buffer* resolveIndexBuffer() const noexcept {
        return m_ibo ? m_ibo.get() : m_iboRef;
    }

    // Shared ownership is intentionally limited to the native buffers. The Mesh
    // itself remains move-only; deferred synchronization can retain exactly the
    // objects named by a pending Vulkan barrier.
    std::shared_ptr<Buffer> m_vbo;
    std::shared_ptr<Buffer> m_ibo;
    Buffer* m_vboRef = nullptr;
    Buffer* m_iboRef = nullptr;
    std::uint32_t           m_vertexCount = 0;
    std::uint32_t           m_indexCount  = 0;
    std::int32_t            m_baseVertex  = 0;
    std::uint32_t           m_baseFirstIndex = 0;
    math::BoundingSphere    m_bounds{};
    std::vector<MeshChunk>  m_chunks;
    MeshVertexFormat m_vertexFormat = MeshVertexFormat::Canonical;
};

}  // namespace mgfx::vk
