// mgfx/src/scene/gltf/GLTFLoader.cpp — see header for design.
//
// ─── FILE ORGANISATION ────────────────────────────────────────────────────
// 1. tinygltf single-TU implementation (TINYGLTF_IMPLEMENTATION + bundled
//    stb_image and json.hpp implementations).
// 2. Anonymous-namespace helpers: accessor reads, transform composition,
//    image source resolution, KHR-extension extractors.
// 3. GLTFLoader interface methods.
// ───────────────────────────────────────────────────────────────────────────

// ─── 1. tinygltf single-TU implementation ────────────────────────────────
// tinygltf bundles stb_image.h + stb_image_write.h + json.hpp. We disable
// the writer (we only read) and the experimental Draco support (not in our
// scope). One TU per implementation symbol — see header.
#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE_WRITE
#include "tiny_gltf.h"
#undef TINYGLTF_IMPLEMENTATION
#undef STB_IMAGE_IMPLEMENTATION

#include "mgfx/scene/gltf/GLTFLoader.h"
#include "GLTFUVTransform.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "mgfx/core/Log.h"
#include "mgfx/core/ScopeGuard.h"
#include "mgfx/scene/BoundaryDropLogger.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/GeometryProcessing.h"
#include "mgfx/scene/SkinningTransform.h"

namespace mgfx::scene::gltf {

namespace {

namespace tg = tinygltf;
namespace fs = std::filesystem;

constexpr std::string_view kBoundaryMaterial = "GLTFMaterial";
constexpr std::string_view kBoundaryMesh     = "GLTFMesh";
constexpr std::string_view kBoundaryNode     = "GLTFNode";
constexpr std::string_view kBoundaryTexture  = "GLTFTexture";

// ─── Accessor helpers ────────────────────────────────────────────────────
// All consumers admit references, layout and byte extent before allocation or
// decoding. The view borrows the parsed model; only typed output owns values.
[[noreturn]] void rejectAccessor(int id, const char* reason) {
    throw std::invalid_argument("glTF accessor[" + std::to_string(id) + "]: " + reason);
}

struct AccessorView {
    int id;
    const tg::Accessor& layout;
    std::span<const std::uint8_t> bytes;
    std::size_t stride;
    std::size_t components;
    std::size_t componentBytes;

    void requireType(int type) const {
        if (layout.type != type) rejectAccessor(id, "unexpected accessor shape");
    }

    bool isFloat() const noexcept {
        return layout.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT && !layout.normalized;
    }

    bool isUnsigned() const noexcept {
        return layout.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
               layout.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT ||
               layout.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT;
    }

    bool isNormalizedUnsigned() const noexcept {
        return layout.normalized &&
               (layout.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE ||
                layout.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    }

    bool isNormalizedSigned() const noexcept {
        return layout.normalized &&
               (layout.componentType == TINYGLTF_COMPONENT_TYPE_BYTE ||
                layout.componentType == TINYGLTF_COMPONENT_TYPE_SHORT);
    }

    // Callers iterate admitted count/components and choose the matching scalar
    // type. memcpy avoids assuming alignment or typed objects in byte storage.
    template <class T>
    T scalar(std::size_t element, std::size_t component) const {
        if (sizeof(T) != componentBytes || element >= layout.count || component >= components)
            rejectAccessor(id, "scalar read does not match admitted layout");
        // An omitted bufferView defines zero-initialized values in glTF.
        if (bytes.empty()) return T{};
        T value;
        std::memcpy(&value, bytes.data() + element * stride + component * componentBytes,
                    sizeof(T));
        return value;
    }

    float floating(std::size_t element, std::size_t component) const {
        switch (layout.componentType) {
            case TINYGLTF_COMPONENT_TYPE_FLOAT: {
                const float value = scalar<float>(element, component);
                if (!std::isfinite(value)) rejectAccessor(id, "contains a non-finite value");
                return value;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                return scalar<std::uint8_t>(element, component) / 255.0f;
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
                return scalar<std::uint16_t>(element, component) / 65535.0f;
            case TINYGLTF_COMPONENT_TYPE_BYTE:
                return std::max(scalar<std::int8_t>(element, component) / 127.0f, -1.0f);
            case TINYGLTF_COMPONENT_TYPE_SHORT:
                return std::max(scalar<std::int16_t>(element, component) / 32767.0f, -1.0f);
            default:
                rejectAccessor(id, "component type cannot be decoded as float");
        }
    }

    std::uint32_t unsignedValue(std::size_t element, std::size_t component) const {
        switch (layout.componentType) {
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                return scalar<std::uint8_t>(element, component);
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
                return scalar<std::uint16_t>(element, component);
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
                return scalar<std::uint32_t>(element, component);
            default:
                rejectAccessor(id, "component type cannot be decoded as unsigned integer");
        }
    }
};

AccessorView checkedAccessor(const tg::Model& model, int id) {
    if (id < 0 || static_cast<std::size_t>(id) >= model.accessors.size())
        rejectAccessor(id, "accessor index is out of range");
    const auto& acc = model.accessors[static_cast<std::size_t>(id)];
    if (acc.sparse.isSparse)
        rejectAccessor(id, "sparse accessors are not supported");
    if (acc.count == 0)
        rejectAccessor(id, "accessor contains no elements");

    std::size_t components = 0;
    switch (acc.type) {
        case TINYGLTF_TYPE_SCALAR: components = 1; break;
        case TINYGLTF_TYPE_VEC2:   components = 2; break;
        case TINYGLTF_TYPE_VEC3:   components = 3; break;
        case TINYGLTF_TYPE_VEC4:   components = 4; break;
        case TINYGLTF_TYPE_MAT4:   components = 16; break;
        default: rejectAccessor(id, "accessor shape is not supported");
    }
    static_assert(sizeof(float) == 4);
    std::size_t componentBytes = 0;
    switch (acc.componentType) {
        case TINYGLTF_COMPONENT_TYPE_BYTE:
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:  componentBytes = 1; break;
        case TINYGLTF_COMPONENT_TYPE_SHORT:
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: componentBytes = 2; break;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        case TINYGLTF_COMPONENT_TYPE_FLOAT:          componentBytes = 4; break;
        default: rejectAccessor(id, "component type is not supported");
    }
    // Only FLOAT/MAT4 is consumed. Keep matrix admission explicit rather than
    // accidentally treating additional matrix layouts as vectors.
    if (acc.type == TINYGLTF_TYPE_MAT4 &&
        (acc.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT || acc.normalized))
        rejectAccessor(id, "expected unnormalized MAT4/FLOAT");

    const std::size_t elementBytes = components * componentBytes;
    if (acc.bufferView == -1) {
        if (acc.byteOffset != 0) rejectAccessor(id, "offset requires a bufferView");
        if (acc.count > std::numeric_limits<std::size_t>::max() / elementBytes)
            rejectAccessor(id, "zero-initialized accessor extent overflows");
        return {id, acc, {}, elementBytes, components, componentBytes};
    }
    if (acc.bufferView < 0 || static_cast<std::size_t>(acc.bufferView) >= model.bufferViews.size())
        rejectAccessor(id, "bufferView index is out of range");
    const auto& view = model.bufferViews[static_cast<std::size_t>(acc.bufferView)];
    if (view.buffer < 0 || static_cast<std::size_t>(view.buffer) >= model.buffers.size())
        rejectAccessor(id, "buffer index is out of range");
    const auto& data = model.buffers[static_cast<std::size_t>(view.buffer)].data;
    if (view.byteOffset > data.size() || view.byteLength > data.size() - view.byteOffset)
        rejectAccessor(id, "bufferView exceeds its buffer");
    if (acc.byteOffset > view.byteLength)
        rejectAccessor(id, "accessor offset exceeds its bufferView");

    const std::size_t stride = view.byteStride != 0 ? view.byteStride : elementBytes;
    if (stride < elementBytes || stride % componentBytes != 0 ||
        view.byteOffset % componentBytes != 0 || acc.byteOffset % componentBytes != 0)
        rejectAccessor(id, "accessor offset/stride is invalid");
    const std::size_t available = view.byteLength - acc.byteOffset;
    // Last element must fit. Divide instead of multiplying count by stride so
    // malformed large counts cannot overflow and admit an undersized buffer.
    if (available < elementBytes || acc.count - 1 > (available - elementBytes) / stride)
        rejectAccessor(id, "element count/stride exceeds its bufferView");
    const std::size_t extent = (acc.count - 1) * stride + elementBytes;
    return {id, acc, std::span<const std::uint8_t>(data).subspan(
                        view.byteOffset + acc.byteOffset, extent),
            stride, components, componentBytes};
}

[[maybe_unused]] const std::uint8_t* accessorBytes(const tg::Model& model, int accessorId) {
    if (accessorId < 0 || static_cast<std::size_t>(accessorId) >= model.accessors.size()) return nullptr;
    const auto& acc  = model.accessors[static_cast<std::size_t>(accessorId)];
    if (acc.bufferView < 0 || static_cast<std::size_t>(acc.bufferView) >= model.bufferViews.size()) return nullptr;
    const auto& view = model.bufferViews[static_cast<std::size_t>(acc.bufferView)];
    if (view.buffer < 0 || static_cast<std::size_t>(view.buffer) >= model.buffers.size()) return nullptr;
    const auto& buf  = model.buffers[static_cast<std::size_t>(view.buffer)];
    return buf.data.data() + view.byteOffset + acc.byteOffset;
}

[[maybe_unused]] std::size_t accessorByteStride(const tg::Model& model, int accessorId, std::size_t elementSize) {
    if (accessorId < 0 || static_cast<std::size_t>(accessorId) >= model.accessors.size()) return elementSize;
    const auto& acc  = model.accessors[static_cast<std::size_t>(accessorId)];
    if (acc.bufferView < 0 || static_cast<std::size_t>(acc.bufferView) >= model.bufferViews.size()) return elementSize;
    const auto& view = model.bufferViews[static_cast<std::size_t>(acc.bufferView)];
    return view.byteStride != 0 ? view.byteStride : elementSize;
}

[[maybe_unused]] std::size_t accessorCount(const tg::Model& model, int accessorId) {
    if (accessorId < 0 || static_cast<std::size_t>(accessorId) >= model.accessors.size()) return 0;
    return model.accessors[static_cast<std::size_t>(accessorId)].count;
}

void readVec3FloatAccessor(const tg::Model& model, int id, std::vector<math::vec3>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_VEC3);
    if (!source.isFloat()) rejectAccessor(id, "expected VEC3/FLOAT");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = math::vec3(source.floating(i, 0), source.floating(i, 1), source.floating(i, 2));
}

void readVec2FloatAccessor(const tg::Model& model, int id, std::vector<math::vec2>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_VEC2);
    if (!source.isFloat() && !source.isNormalizedUnsigned())
        rejectAccessor(id, "expected VEC2/FLOAT or normalized unsigned UVs");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = math::vec2(source.floating(i, 0), source.floating(i, 1));
}

enum class Vec4Encoding { Float, Weights, InstanceRotation };

void readVec4FloatAccessor(const tg::Model& model, int id, std::vector<math::vec4>& out,
                           Vec4Encoding encoding = Vec4Encoding::Float) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_VEC4);
    const bool admittedNormalized =
        (encoding == Vec4Encoding::Weights && source.isNormalizedUnsigned()) ||
        (encoding == Vec4Encoding::InstanceRotation && source.isNormalizedSigned());
    if (!source.isFloat() && !admittedNormalized)
        rejectAccessor(id, "VEC4 component encoding does not match its semantic");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = math::vec4(source.floating(i, 0), source.floating(i, 1),
                           source.floating(i, 2), source.floating(i, 3));
}

// glTF and GLM both index MAT4 by column, then row; no vector-container cast.
void readMat4FloatAccessor(const tg::Model& model, int id, std::vector<math::mat4>& out) {
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_MAT4);
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                out[i][column][row] = source.floating(i, static_cast<std::size_t>(column * 4 + row));
}

void readUVec4Accessor(const tg::Model& model, int id, std::vector<math::uvec4>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_VEC4);
    if (source.layout.normalized ||
        (source.layout.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE &&
         source.layout.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT))
        rejectAccessor(id, "expected unnormalized unsigned byte/short joint indices");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = math::uvec4(source.unsignedValue(i, 0), source.unsignedValue(i, 1),
                            source.unsignedValue(i, 2), source.unsignedValue(i, 3));
}

// COLOR_0 permits VEC3/VEC4. Missing alpha stays one.
void readColorAccessor(const tg::Model& model, int id, std::vector<math::vec4>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    if (source.layout.type != TINYGLTF_TYPE_VEC3 && source.layout.type != TINYGLTF_TYPE_VEC4)
        rejectAccessor(id, "expected VEC3/VEC4 colors");
    if (!source.isFloat() && !source.isNormalizedUnsigned())
        rejectAccessor(id, "expected float or normalized unsigned colors");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = math::vec4(source.floating(i, 0), source.floating(i, 1), source.floating(i, 2),
                           source.components == 4 ? source.floating(i, 3) : 1.0f);
}

void readIndices(const tg::Model& model, int id, std::vector<std::uint32_t>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_SCALAR);
    if (source.layout.normalized || !source.isUnsigned())
        rejectAccessor(id, "expected unnormalized unsigned indices");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = source.unsignedValue(i, 0); // Includes declared stride.
}

void readAnimationInput(const tg::Model& model, int id, std::vector<float>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    source.requireType(TINYGLTF_TYPE_SCALAR);
    if (!source.isFloat()) rejectAccessor(id, "expected SCALAR/FLOAT animation times");
    out.resize(source.layout.count);
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = source.floating(i, 0);
        if (out[i] < 0.0f || (i > 0 && out[i] <= out[i - 1]))
            rejectAccessor(id, "animation times must be nonnegative and strictly increasing");
    }
}

void readAnimationOutput(const tg::Model& model, int id, std::vector<float>& out) {
    if (id == -1) return;
    const auto source = checkedAccessor(model, id);
    if (source.layout.type != TINYGLTF_TYPE_SCALAR && source.layout.type != TINYGLTF_TYPE_VEC2 &&
        source.layout.type != TINYGLTF_TYPE_VEC3 && source.layout.type != TINYGLTF_TYPE_VEC4)
        rejectAccessor(id, "expected scalar/vector animation values");
    if (!source.isFloat() && !source.isNormalizedUnsigned() && !source.isNormalizedSigned())
        rejectAccessor(id, "expected float or normalized integer animation values");
    // Extent admission bounds count*components; max_size also bounds expansion
    // when integer source components become float output components.
    if (source.layout.count > out.max_size() / source.components)
        rejectAccessor(id, "animation output exceeds its container limit");
    out.resize(source.layout.count * source.components);
    for (std::size_t i = 0; i < source.layout.count; ++i)
        for (std::size_t component = 0; component < source.components; ++component)
            out[i * source.components + component] = source.floating(i, component);
}

// ─── Triangulation ───────────────────────────────────────────────────────
// glTF supports POINTS, LINES, LINE_LOOP, LINE_STRIP, TRIANGLES, TRIANGLE_STRIP,
// TRIANGLE_FAN. The mGFX render pipeline is triangle-only — we expand strips
// and fans to TRIANGLES, log a boundary drop for line/point modes.
std::vector<std::uint32_t> triangulate(const std::vector<std::uint32_t>& indices,
                                        int mode,
                                        std::size_t vertexCount,
                                        std::string_view assetPath)
{
    // If no indices, the primitive is "non-indexed" — generate sequential
    // indices [0, 1, 2, ...].
    auto base = indices;
    if (base.empty()) {
        base.resize(vertexCount);
        for (std::size_t i = 0; i < vertexCount; ++i) base[i] = static_cast<std::uint32_t>(i);
    }

    std::vector<std::uint32_t> out;
    switch (mode) {
        case TINYGLTF_MODE_TRIANGLES:
            return base;
        case TINYGLTF_MODE_TRIANGLE_STRIP:
            if (base.size() < 3) return out;
            out.reserve((base.size() - 2) * 3);
            for (std::size_t i = 0; i + 2 < base.size(); ++i) {
                if ((i & 1u) == 0) {
                    out.push_back(base[i]);
                    out.push_back(base[i + 1]);
                    out.push_back(base[i + 2]);
                } else {
                    // flip winding to keep faces consistent
                    out.push_back(base[i]);
                    out.push_back(base[i + 2]);
                    out.push_back(base[i + 1]);
                }
            }
            return out;
        case TINYGLTF_MODE_TRIANGLE_FAN:
            if (base.size() < 3) return out;
            out.reserve((base.size() - 2) * 3);
            for (std::size_t i = 1; i + 1 < base.size(); ++i) {
                out.push_back(base[0]);
                out.push_back(base[i]);
                out.push_back(base[i + 1]);
            }
            return out;
        default:
            MGFX_REPORT_BOUNDARY_DROP(
                kBoundaryMesh, "primitive.mode",
                std::string(assetPath),
                "mode=" + std::to_string(mode),
                "non-triangle topology — primitive skipped");
            return out;
    }
}

// ─── Transform composition ───────────────────────────────────────────────
// Decode into the retained Node once. Both initial presentation and later
// Animator evaluation consume this same matrix/TRS representation.
[[noreturn]] void rejectNodeTransform(std::size_t nodeId, const char* reason) {
    throw std::invalid_argument("glTF node[" + std::to_string(nodeId) + "]: " + reason);
}

float nodeTransformScalar(double value, std::size_t nodeId) {
    constexpr double limit = std::numeric_limits<float>::max();
    if (!std::isfinite(value) || value < -limit || value > limit)
        rejectNodeTransform(nodeId, "transform component is not a finite float");
    return static_cast<float>(value);
}

void decodeNodeTransform(const tg::Node& source, Node& node, std::size_t nodeId) {
    if ((!source.matrix.empty() && source.matrix.size() != 16) ||
        (!source.translation.empty() && source.translation.size() != 3) ||
        (!source.rotation.empty() && source.rotation.size() != 4) ||
        (!source.scale.empty() && source.scale.size() != 3))
        rejectNodeTransform(nodeId, "transform has an invalid matrix/TRS component count");
    if (!source.matrix.empty() && (!source.translation.empty() ||
                                  !source.rotation.empty() || !source.scale.empty()))
        rejectNodeTransform(nodeId, "matrix and TRS transforms are mutually exclusive");

    if (!source.matrix.empty()) {
        node.useMatrix = true;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                node.matrix[c][r] = nodeTransformScalar(
                    source.matrix[static_cast<std::size_t>(c * 4 + r)], nodeId);
        return;
    }
    for (std::size_t component = 0; component < 3; ++component) {
        if (!source.translation.empty())
            node.translation[component] = nodeTransformScalar(source.translation[component], nodeId);
        if (!source.scale.empty())
            node.scale[component] = nodeTransformScalar(source.scale[component], nodeId);
    }
    if (!source.rotation.empty()) {
        const double x = nodeTransformScalar(source.rotation[0], nodeId);
        const double y = nodeTransformScalar(source.rotation[1], nodeId);
        const double z = nodeTransformScalar(source.rotation[2], nodeId);
        const double w = nodeTransformScalar(source.rotation[3], nodeId);
        // Squaring float-representable components in double avoids both float
        // overflow and loss of a subnormal but nonzero quaternion direction.
        const double length = std::sqrt(x*x + y*y + z*z + w*w);
        if (length <= 0.0)
            rejectNodeTransform(nodeId, "rotation has no representable quaternion direction");
        // glTF is (x,y,z,w); GLM's quaternion constructor is (w,x,y,z).
        node.rotation = math::quat(static_cast<float>(w / length), static_cast<float>(x / length),
                                   static_cast<float>(y / length), static_cast<float>(z / length));
    }
}

math::mat4 nodeLocalMatrix(const Node& node) {
    if (node.useMatrix) return node.matrix;
    auto local = glm::translate(math::mat4(1.0f), node.translation);
    local *= glm::mat4_cast(node.rotation);
    return glm::scale(local, node.scale);
}

// Count the root as depth one. This cold limit bounds the recursive import
// transform walk. Animator uses a separate node-bounded iterative traversal.
constexpr std::size_t kMaxImportedNodeDepth = 256;

std::vector<std::int32_t> admitNodeHierarchy(const tg::Model& model, const tg::Scene& scene) {
    const std::size_t count = model.nodes.size();
    if (count > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
        throw std::invalid_argument("glTF node hierarchy exceeds node index capacity");

    std::vector<std::int32_t> parents(count, -1);
    for (std::size_t parent = 0; parent < count; ++parent) {
        for (const int child : model.nodes[parent].children) {
            if (child < 0 || static_cast<std::size_t>(child) >= count)
                throw std::invalid_argument("glTF node[" + std::to_string(parent) +
                                            "]: child index is out of range");
            auto& owner = parents[static_cast<std::size_t>(child)];
            if (owner == static_cast<std::int32_t>(parent))
                throw std::invalid_argument("glTF node[" + std::to_string(parent) + "]: duplicate child");
            if (owner >= 0)
                throw std::invalid_argument("glTF node[" + std::to_string(child) + "]: multiple parents");
            owner = static_cast<std::int32_t>(parent);
        }
    }

    // Unique parent ownership makes each rooted component a tree. Consume all
    // roots iteratively; any unconsumed component contains a cycle. Inspect
    // unselected nodes too, since the exported Scene retains their hierarchy.
    std::vector<int> order;
    order.reserve(count);
    std::vector<std::size_t> depths(count, 0);
    for (std::size_t i = 0; i < count; ++i) {
        if (parents[i] < 0) {
            order.push_back(static_cast<int>(i));
            depths[i] = 1;
        }
    }
    for (std::size_t cursor = 0; cursor < order.size(); ++cursor) {
        const auto parent = static_cast<std::size_t>(order[cursor]);
        for (const int child : model.nodes[parent].children) {
            const auto index = static_cast<std::size_t>(child);
            depths[index] = depths[parent] + 1;
            if (depths[index] > kMaxImportedNodeDepth)
                throw std::invalid_argument("glTF node[" + std::to_string(child) +
                                            "]: hierarchy exceeds maximum depth of 256");
            order.push_back(child);
        }
    }
    if (order.size() != count)
        throw std::invalid_argument("glTF node hierarchy contains a node cycle");

    std::vector<bool> selectedRoots(count, false);
    for (const int root : scene.nodes) {
        if (root < 0 || static_cast<std::size_t>(root) >= count)
            throw std::invalid_argument("glTF scene root index is out of range");
        const auto index = static_cast<std::size_t>(root);
        if (parents[index] >= 0)
            throw std::invalid_argument("glTF scene root has a parent");
        if (selectedRoots[index])
            throw std::invalid_argument("glTF duplicate scene root");
        selectedRoots[index] = true;
    }
    return parents;
}

void computeNodeGlobals(Scene& scene, int nodeId, const math::mat4& parentTransform) {
    // Hierarchy admission already proves references and bounds recursion.
    auto& node = scene.nodes[static_cast<std::size_t>(nodeId)];
    node.globalTransform = parentTransform * nodeLocalMatrix(node);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(node.globalTransform[c][r]))
                rejectNodeTransform(static_cast<std::size_t>(nodeId), "composed transform is not finite");
    for (int childId : node.children) {
        computeNodeGlobals(scene, childId, node.globalTransform);
    }
}

// ─── Image source resolution ─────────────────────────────────────────────
// glTF images can come from three places:
//   1. URI = filesystem path (relative or absolute)        → external path
//   2. URI = "data:image/...;base64,..."                    → embedded
//   3. bufferView (no URI)                                  → embedded (GLB)
//
// For (2) and (3) we hand the *raw compressed bytes* (not decoded pixels)
// to EmbeddedImageStore. The texture cache decodes via stbi_load_from_memory
// at GPU upload time. This is the legacy 26-second-savings pattern.
std::string resolveImageSource(const tg::Model& model, int imageId,
                                const fs::path& assetDir,
                                const std::string& mimeType,
                                AssetCapabilityReport& capsExtracted)
{
    if (imageId < 0 || static_cast<std::size_t>(imageId) >= model.images.size())
        throw std::invalid_argument("glTF image source index is out of range");
    const auto& img = model.images[static_cast<std::size_t>(imageId)];

    // Case 2: data URI. Keep the compressed payload in the embedded store so
    // texture upload decodes through the same path as GLB bufferView images.
    if (!img.uri.empty() && tg::IsDataURI(img.uri)) {
        std::vector<unsigned char> bytes;
        std::string decodedMime;
        if (tg::DecodeDataURI(&bytes, decodedMime, img.uri, 0, false)) {
            capsExtracted.hasEmbeddedTextures = true;
            return EmbeddedImageStore::instance().store(
                mimeType.empty() ? decodedMime : mimeType,
                bytes.data(), bytes.size());
        }
    }

    // Case 3: bufferView-backed (most common in GLB — image bytes inside BIN).
    if (img.bufferView >= 0) {
        const auto& view = model.bufferViews[static_cast<std::size_t>(img.bufferView)];
        const auto& buf  = model.buffers[static_cast<std::size_t>(view.buffer)];
        const auto* data = buf.data.data() + view.byteOffset;
        capsExtracted.hasEmbeddedTextures = true;
        return EmbeddedImageStore::instance().store(
            mimeType.empty() ? img.mimeType : mimeType,
            data, view.byteLength);
    }

    // tinygltf decodes data URIs and external sidecar files into img.image
    // (a vector of decoded RGBA pixels). For our pipeline we want the raw
    // compressed bytes, but if tinygltf already decoded, we re-encode is
    // not worth the round-trip — we stash the decoded RGBA8 bytes with a
    // synthetic mime "image/x-mgfx-raw-rgba" the texture cache recognises.
    if (!img.image.empty()) {
        // Stash decoded RGBA8 — the engine's texture cache will detect the
        // mime and skip stbi (it already has decoded bytes).
        // We pack: 8-byte header (width:u32, height:u32) + raw RGBA8 bytes.
        const auto w = static_cast<std::uint32_t>(img.width);
        const auto h = static_cast<std::uint32_t>(img.height);
        std::vector<std::uint8_t> pack(8 + img.image.size());
        std::memcpy(pack.data() + 0, &w, 4);
        std::memcpy(pack.data() + 4, &h, 4);
        std::memcpy(pack.data() + 8, img.image.data(), img.image.size());
        capsExtracted.hasEmbeddedTextures = true;
        return EmbeddedImageStore::instance().store(
            "image/x-mgfx-raw-rgba", pack.data(), pack.size());
    }

    // Case 1: external URI — return the resolved filesystem path.
    if (!img.uri.empty()) {
        const fs::path resolved = assetDir / img.uri;
        return resolved.string();
    }
    return {};
}

// ─── Texture cascade (sampler + image) ───────────────────────────────────
const tg::Texture& checkedTexture(const tg::Model& model, int textureId) {
    if (textureId < 0 || static_cast<std::size_t>(textureId) >= model.textures.size())
        throw std::invalid_argument("glTF texture index is out of range");
    return model.textures[static_cast<std::size_t>(textureId)];
}

TextureSource buildTextureSource(const tg::Model& model,
                                   int textureId,
                                   const fs::path& assetDir,
                                   bool sRGB,
                                   TextureSource::Role role,
                                   AssetCapabilityReport& capsExtracted)
{
    TextureSource ts;
    ts.sRGB = sRGB;
    ts.role = role;
    if (textureId == -1) return ts;
    const auto& tex = checkedTexture(model, textureId);

    // Sampler resolution: glTF samplers are optional; absent = default
    // (LINEAR/LINEAR + REPEAT/REPEAT). When present, we map glTF enum
    // values to our small intent enums.
    // Validate authored intent before publishing an encoded image source.
    // Only the absent sampler receives defaults; bad references/enum values
    // are failed content, not a different sampler invented by this adapter.
    if (tex.sampler != -1) {
        if (tex.sampler < 0 || static_cast<std::size_t>(tex.sampler) >= model.samplers.size())
            throw std::invalid_argument("glTF sampler index is out of range");
        const auto& s = model.samplers[static_cast<std::size_t>(tex.sampler)];
        auto wrap = [](int gltfMode) {
            switch (gltfMode) {
                case TINYGLTF_TEXTURE_WRAP_CLAMP_TO_EDGE:   return TextureSource::Wrap::ClampToEdge;
                case TINYGLTF_TEXTURE_WRAP_MIRRORED_REPEAT: return TextureSource::Wrap::MirrorRepeat;
                case TINYGLTF_TEXTURE_WRAP_REPEAT:          return TextureSource::Wrap::Repeat;
                default: throw std::invalid_argument("glTF unsupported sampler wrap mode");
            }
        };
        ts.wrapU = wrap(s.wrapS);
        ts.wrapV = wrap(s.wrapT);

        // Missing filters retain the established LINEAR/LINEAR defaults.
        // Authored minification selects both texel and mip-level filtering.
        switch (s.magFilter) {
            case -1:
            case TINYGLTF_TEXTURE_FILTER_LINEAR: break;
            case TINYGLTF_TEXTURE_FILTER_NEAREST: ts.mag = TextureSource::Filter::Nearest; break;
            default: throw std::invalid_argument("glTF unsupported sampler magFilter");
        }
        switch (s.minFilter) {
            case -1:
            case TINYGLTF_TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR:
                ts.min = TextureSource::Filter::Linear;
                ts.mip = TextureSource::MipFilter::Linear;
                break;
            case TINYGLTF_TEXTURE_FILTER_LINEAR:
                ts.min = TextureSource::Filter::Linear;
                ts.mip = TextureSource::MipFilter::Disabled;
                break;
            case TINYGLTF_TEXTURE_FILTER_NEAREST:
                ts.min = TextureSource::Filter::Nearest;
                ts.mip = TextureSource::MipFilter::Disabled;
                break;
            case TINYGLTF_TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST:
                ts.min = TextureSource::Filter::Nearest;
                ts.mip = TextureSource::MipFilter::Nearest;
                break;
            case TINYGLTF_TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST:
                ts.min = TextureSource::Filter::Linear;
                ts.mip = TextureSource::MipFilter::Nearest;
                break;
            case TINYGLTF_TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR:
                ts.min = TextureSource::Filter::Nearest;
                ts.mip = TextureSource::MipFilter::Linear;
                break;
            default: throw std::invalid_argument("glTF unsupported sampler minFilter");
        }
    }

    ts.uri = resolveImageSource(model, tex.source, assetDir, /*mime*/{}, capsExtracted);
    core::RollbackOnThrow encodedSource([&ts]() noexcept {
        EmbeddedImageStore::instance().release(ts.uri);
    });

    // Mime hint based on extension (only used when stbi can't auto-detect).
    auto extOf = [](std::string_view uri) -> std::string {
        const auto dot = uri.find_last_of('.');
        return dot == std::string_view::npos ? std::string{} : std::string(uri.substr(dot));
    };
    const auto ext = extOf(ts.uri);
    if      (ext == ".png" ) ts.mimeType = "image/png";
    else if (ext == ".jpg" || ext == ".jpeg") ts.mimeType = "image/jpeg";
    else if (ext == ".tga" ) ts.mimeType = "image/x-tga";
    else if (ext == ".ktx" || ext == ".ktx2") ts.mimeType = "image/ktx2";
    encodedSource.commit(); // The returned TextureSource now owns its URI.
    return ts;
}

// KHR_texture_transform recipes and UV baking live in a small private helper
// so the cold-path validation and arithmetic can be tested without the loader.
using detail::UVTransform;
using detail::applyUVTransform;

// ─── KHR-extension extraction registry ───────────────────────────────────
//
// The glTF KHR_materials_* extensions all follow the same shape from the
// loader's perspective: an opt-in JSON object keyed by the extension name,
// containing a small set of scalar fields, each of which maps to one
// `MaterialDef` member. This table captures that shape declaratively so
// that:
//
//   1. `buildMaterial` extracts every supported extension in one pass over
//      the table — no copy-pasted if-blocks per extension.
//   2. The boundary-drop allowlist is auto-derived: any extension *not* in
//      the table is logged as dropped. There is no separate `||` chain to
//      keep in sync with the extraction code (which historically drifted).
//   3. Adding a new KHR_materials_* extension is a single new row here
//      (plus the unavoidable per-extension `MaterialDef` field and
//      `translateMaterial` line). The loader code itself never grows.
//
// Sister tables in the codebase that follow the same idiom:
//   - `include/mgfx/pbr/RenderSchema.h::kMaterialTextureSlots[]` — the
//     schema's per-material texture binding inventory
//   - `Engine.cpp::createMaterial` `wires[]` — the descriptor-write
//     inventory derived from the schema table
//   - `include/mgfx/scene/AssetCapabilityReport.h::kCapabilityFields[]` —
//     reflection over the capability bitset for the gate
//
// Field-presence semantics: when an extension is present but a particular
// scalar key is absent from the JSON, the `MaterialDef` field is left at
// its constructor default (the engine's identity value for "this lobe is
// off"). The `typeCoercionFallback` only kicks in when the JSON key is
// present but the value isn't a number — the same edge case the prior
// `getNum(it->second.Get(...), <fallback>)` calls covered.
struct KhrScalarField {
    const char*           jsonKey;
    float MaterialDef::*  target;
    float                 typeCoercionFallback;
};

// RGB color-factor fields (specularColorFactor, sheenColorFactor, attenuationColor).
// Fallback is stored as three component floats to avoid GLM constexpr constraints.
struct KhrVec3Field {
    const char*                jsonKey;
    math::vec3 MaterialDef::*  target;
    float                      fallbackR, fallbackG, fallbackB;
};

struct KhrExtensionDescriptor {
    const char*                          extName;
    bool AssetCapabilityReport::*        capBit;        // always set when extension present
    bool MaterialDef::*                  presenceFlag;  // optional — set true on presence; nullptr to skip
    std::span<const KhrScalarField>      scalarFields;
    std::span<const KhrVec3Field>        vec3Fields = {};  // RGB color factors; empty for scalar-only extensions
};

// Per-extension scalar-field tables. Defined separately so each row in the
// extension registry below stays one logical line.
inline constexpr KhrScalarField kKhrIorFields[] = {
    {"ior", &MaterialDef::ior, 1.5f},
};
inline constexpr KhrScalarField kKhrTransmissionFields[] = {
    {"transmissionFactor", &MaterialDef::transmission, 0.0f},
};
inline constexpr KhrScalarField kKhrClearcoatFields[] = {
    {"clearcoatFactor",          &MaterialDef::clearcoat,          0.0f},
    {"clearcoatRoughnessFactor", &MaterialDef::clearcoatRoughness, 0.03f},
};
inline constexpr KhrScalarField kKhrIridescenceFields[] = {
    // Thin-film interference: 4 scalars define the optical model.
    // - factor: lobe weight (0 = off, 1 = full).
    // - ior: thin-film index of refraction (typical 1.0–1.5).
    // - thicknessMin/Max nm: visible-spectrum interference orders 100–400 nm.
    {"iridescenceFactor",            &MaterialDef::iridescenceFactor,       0.0f},
    {"iridescenceIor",               &MaterialDef::iridescenceIor,          1.3f},
    {"iridescenceThicknessMinimum",  &MaterialDef::iridescenceThicknessMin, 100.0f},
    {"iridescenceThicknessMaximum",  &MaterialDef::iridescenceThicknessMax, 400.0f},
};

inline constexpr KhrScalarField kKhrEmissiveStrengthFields[] = {
    // Multiplies emissiveFactor; 1.0 is the identity (no change). Enables
    // HDR-range emission without re-authoring the emissiveFactor clamp.
    {"emissiveStrength", &MaterialDef::emissiveStrength, 1.0f},
};

inline constexpr KhrScalarField kKhrSpecularScalarFields[] = {
    // Scales F0 contribution: 1.0 = full Fresnel, 0 = no specular reflection.
    {"specularFactor", &MaterialDef::specularWeight, 1.0f},
};
inline constexpr KhrVec3Field kKhrSpecularVec3Fields[] = {
    // Tints the specular highlight color (default white = unmodified F0).
    {"specularColorFactor", &MaterialDef::specularColorFactor, 1.0f, 1.0f, 1.0f},
};

inline constexpr KhrScalarField kKhrSheenScalarFields[] = {
    {"sheenRoughnessFactor", &MaterialDef::sheenRoughnessFactor, 0.0f},
};
inline constexpr KhrVec3Field kKhrSheenVec3Fields[] = {
    // Velvet/fabric retroreflection tint. (0,0,0) = no sheen lobe (identity).
    {"sheenColorFactor", &MaterialDef::sheenColorFactor, 0.0f, 0.0f, 0.0f},
};

// ─── KHR per-extension TEXTURE-slot table ─────────────────────────────────
// One row per "this KHR extension carries this texture slot under this JSON
// key, intended to be uploaded with this sRGB encoding and texture role, into
// this MaterialDef field". Sister table to the scalar/vec3 registries above.
// Adding a new KHR-extension texture slot is a single new row here — the
// extraction loop in `buildMaterial` never grows.
//
// The sRGB column is load-bearing: glTF KHR specs require RGB color tints
// (specularColor, sheenColor) to be sRGB-encoded, while scalar/normal
// channels (transmission, specular factor, thickness, iridescence, sheen
// roughness) are linear. `getOrInsertTexture` keys the dedup cache by
// `(textureId, sRGB)` so the same image referenced at two encodings
// produces two distinct cache entries with correct format flags.
//
// This table is the single source of truth that ties:
//   * the `kSupportedKhrExtensions[].extName` namespace
//   * the JSON sub-object key inside the extension blob
//   * the upload-format flag (sRGB vs linear)
//   * the destination `MaterialDef::*Tex` field
// — eliminating four parallel call sites that historically drifted.
struct KhrTextureField {
    const char*                          extName;
    const char*                          texKey;
    bool                                 sRGB;
    TextureSource::Role                  role;
    TextureIndex MaterialDef::*          target;
};

inline constexpr KhrTextureField kKhrTextureSlots[] = {
    {"KHR_materials_transmission", "transmissionTexture",         /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::transmissionTex},
    {"KHR_materials_specular",     "specularTexture",             /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::specularTex},
    {"KHR_materials_specular",     "specularColorTexture",        /*sRGB*/true,  TextureSource::Role::Color,      &MaterialDef::specularColorTex},
    {"KHR_materials_volume",       "thicknessTexture",            /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::thicknessTex},
    {"KHR_materials_iridescence",  "iridescenceTexture",          /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::iridescenceTex},
    {"KHR_materials_iridescence",  "iridescenceThicknessTexture", /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::iridescenceThicknessTex},
    {"KHR_materials_sheen",        "sheenColorTexture",           /*sRGB*/true,  TextureSource::Role::Color,      &MaterialDef::sheenColorTex},
    {"KHR_materials_sheen",        "sheenRoughnessTexture",       /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::sheenRoughnessTex},
    {"KHR_materials_clearcoat",    "clearcoatTexture",            /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::clearcoatTex},
    {"KHR_materials_clearcoat",    "clearcoatRoughnessTexture",   /*sRGB*/false, TextureSource::Role::ScalarData, &MaterialDef::clearcoatRoughnessTex},
    {"KHR_materials_clearcoat",    "clearcoatNormalTexture",      /*sRGB*/false, TextureSource::Role::Normal,     &MaterialDef::clearcoatNormalTex},
    {"KHR_materials_anisotropy",   "anisotropyTexture",           /*sRGB*/false, TextureSource::Role::Anisotropy, &MaterialDef::anisotropyTex},
};

inline constexpr KhrScalarField kKhrAnisotropyFields[] = {
    // 0 = isotropic. 1 = fully anisotropic along the tangent direction.
    {"anisotropyStrength", &MaterialDef::anisotropyStrength, 0.0f},
    // Rotation of the anisotropy tangent in the UV tangent frame (radians).
    {"anisotropyRotation", &MaterialDef::anisotropyRotation, 0.0f},
};

inline constexpr KhrScalarField kKhrVolumeScalarFields[] = {
    // Thickness of the solid volume in metres; 0 = thin surface (no volume).
    {"thicknessFactor",     &MaterialDef::thickness,           0.0f},
    // Mean-free-path for Beer-Lambert decay. ∞ proxy = clear medium (no tint).
    {"attenuationDistance", &MaterialDef::attenuationDistance, 1e20f},
};
inline constexpr KhrVec3Field kKhrVolumeVec3Fields[] = {
    // Color of the scattered light at attenuationDistance (default clear white).
    {"attenuationColor", &MaterialDef::attenuationColor, 1.0f, 1.0f, 1.0f},
};

// The registry. Add a row here = one new KHR_materials_* extension supported.
// The drop-allowlist is auto-derived from this table; nothing else changes
// in this file.
inline constexpr KhrExtensionDescriptor kSupportedKhrExtensions[] = {
    // Bypasses the BRDF: the surface is `baseColorFactor` regardless of lighting.
    {"KHR_materials_unlit",        &AssetCapabilityReport::hasUnlit,        &MaterialDef::unlit, {}},
    // Overrides the default dielectric IoR (1.5) for Fresnel reflection.
    {"KHR_materials_ior",          &AssetCapabilityReport::hasIor,          nullptr, kKhrIorFields},
    // Refractive transmission lobe (frosted glass, water, gemstones).
    {"KHR_materials_transmission", &AssetCapabilityReport::hasTransmission, nullptr, kKhrTransmissionFields},
    // Second smooth specular layer over a rougher base (car paint, lacquered wood).
    {"KHR_materials_clearcoat",    &AssetCapabilityReport::hasClearcoat,    nullptr, kKhrClearcoatFields},
    // Thin-film interference (soap bubbles, beetle wings, oil-on-water).
    {"KHR_materials_iridescence",       &AssetCapabilityReport::hasIridescence,      nullptr, kKhrIridescenceFields},
    // Boosts emissiveFactor into HDR range without re-clamping the factor.
    {"KHR_materials_emissive_strength", &AssetCapabilityReport::hasEmissiveStrength, nullptr, kKhrEmissiveStrengthFields},
    // Dielectric F0 scale + tint (anisotropic highlight, gemstones, coated glass).
    {"KHR_materials_specular",          &AssetCapabilityReport::hasSpecular,         nullptr, kKhrSpecularScalarFields, kKhrSpecularVec3Fields},
    // Velvet/fabric retroreflective lobe (colour + roughness).
    {"KHR_materials_sheen",             &AssetCapabilityReport::hasSheen,            nullptr, kKhrSheenScalarFields,    kKhrSheenVec3Fields},
    // Anisotropic specular — brushed metal, satin, hair fibres.
    {"KHR_materials_anisotropy",        &AssetCapabilityReport::hasAnisotropy,       nullptr, kKhrAnisotropyFields},
    // Volumetric scattering (thickness + Beer-Lambert attenuation).
    {"KHR_materials_volume",            &AssetCapabilityReport::hasVolume,           nullptr, kKhrVolumeScalarFields,   kKhrVolumeVec3Fields},
};

// ─── Material extraction ─────────────────────────────────────────────────
MaterialDef buildMaterial(const tg::Model& model,
                            const tg::Material& m,
                            const fs::path& assetDir,
                            const std::string& assetPath,
                            std::vector<TextureSource>& sceneTextures,
                            std::unordered_map<std::uint64_t, TextureIndex>& texCache,
                            AssetCapabilityReport& capsExtracted,
                            UVTransform& outUVTransform)
{
    MaterialDef out;
    out.name         = m.name;
    out.sourceFormat = "GLTF";

    // Cache or upsert a TextureSource — dedups identical
    // (textureId, sRGB, role). Role is part of the key because normal maps
    // intentionally use different sampler/mip/fallback policy than scalar
    // masks even though both upload as UNORM.
    auto getOrInsertTexture = [&](int textureId, bool sRGB, TextureSource::Role role) -> TextureIndex {
        if (textureId == -1) return kNoTexture;
        checkedTexture(model, textureId); // Admit before lookup/key arithmetic.
        const std::uint64_t key = static_cast<std::uint64_t>(textureId) * 16u +
                                 static_cast<std::uint64_t>(role) * 2u +
                                 (sRGB ? 1u : 0u);
        auto it = texCache.find(key);
        if (it != texCache.end()) return it->second;
        TextureSource ts = buildTextureSource(model, textureId, assetDir, sRGB, role, capsExtracted);
        core::RollbackOnThrow encodedSource([&ts]() noexcept {
            EmbeddedImageStore::instance().release(ts.uri);
        });
        if (ts.uri.empty()) return kNoTexture;
        const auto idx = static_cast<TextureIndex>(sceneTextures.size());
        sceneTextures.push_back(std::move(ts));
        encodedSource.commit(); // Scene owns cleanup if cache insertion fails.
        texCache.emplace(key, idx);
        return idx;
    };

    // ─ PBR factors (pbrMetallicRoughness) ────────────────────────────────
    const auto& pbr = m.pbrMetallicRoughness;
    capsExtracted.hasPBRMetallicRoughness = true;
    out.baseColorFactor = math::vec4(
        static_cast<float>(pbr.baseColorFactor[0]),
        static_cast<float>(pbr.baseColorFactor[1]),
        static_cast<float>(pbr.baseColorFactor[2]),
        static_cast<float>(pbr.baseColorFactor[3]));
    out.metallicFactor  = static_cast<float>(pbr.metallicFactor);
    out.roughnessFactor = static_cast<float>(pbr.roughnessFactor);

    if (pbr.baseColorTexture.index != -1) {
        out.baseColor = getOrInsertTexture(pbr.baseColorTexture.index, /*sRGB*/true, TextureSource::Role::Color);
        capsExtracted.hasBaseColorTexture = true;
    }
    if (pbr.metallicRoughnessTexture.index != -1) {
        out.metallicRoughness = getOrInsertTexture(pbr.metallicRoughnessTexture.index, /*sRGB*/false, TextureSource::Role::ScalarData);
        capsExtracted.hasMetallicRoughnessTexture = true;
    }

    // ─ Normal / occlusion / emissive ─────────────────────────────────────
    if (m.normalTexture.index != -1) {
        out.normal = getOrInsertTexture(m.normalTexture.index, /*sRGB*/false, TextureSource::Role::Normal);
        out.normalScale = static_cast<float>(m.normalTexture.scale);
        capsExtracted.hasNormalTexture = true;
    }
    if (m.occlusionTexture.index != -1) {
        out.occlusion = getOrInsertTexture(m.occlusionTexture.index, /*sRGB*/false, TextureSource::Role::ScalarData);
        out.occlusionStrength = static_cast<float>(m.occlusionTexture.strength);
        capsExtracted.hasOcclusionTexture = true;
    }
    if (m.emissiveFactor.size() == 3 &&
        (m.emissiveFactor[0] != 0.0 || m.emissiveFactor[1] != 0.0 || m.emissiveFactor[2] != 0.0)) {
        out.emissiveFactor = math::vec3(
            static_cast<float>(m.emissiveFactor[0]),
            static_cast<float>(m.emissiveFactor[1]),
            static_cast<float>(m.emissiveFactor[2]));
        capsExtracted.hasEmissive = true;
    }
    if (m.emissiveTexture.index != -1) {
        out.emissive = getOrInsertTexture(m.emissiveTexture.index, /*sRGB*/true, TextureSource::Role::Color);
        capsExtracted.hasEmissive = true;
        capsExtracted.hasEmissiveTexture = true;
    }

    // ─ Alpha + double-sided ──────────────────────────────────────────────
    if (m.alphaMode == "MASK") {
        out.alphaMode   = AlphaMode::Mask;
        out.alphaCutoff = static_cast<float>(m.alphaCutoff);
        capsExtracted.hasAlphaMaskCutoff = true;
    } else if (m.alphaMode == "BLEND") {
        out.alphaMode = AlphaMode::Blend;
        capsExtracted.hasAlphaBlend = true;
    }
    if (m.doubleSided) {
        out.doubleSided = true;
        capsExtracted.hasDoubleSided = true;
    }

    // ─ KHR_materials_* extensions ────────────────────────────────────────
    auto getNum = [](const tg::Value& v, double fallback) -> double {
        if (v.IsReal())   return v.GetNumberAsDouble();
        if (v.IsInt())    return static_cast<double>(v.GetNumberAsInt());
        return fallback;
    };

    // Single pass over the supported-KHR registry. For each row whose
    // extension is present in the asset: optionally flip a presence bool
    // (e.g. `unlit`), always set the capability bit, then walk the row's
    // scalar fields and copy any that the JSON object actually carries.
    for (const auto& ext : kSupportedKhrExtensions) {
        const auto it = m.extensions.find(ext.extName);
        if (it == m.extensions.end()) continue;
        if (ext.presenceFlag) out.*(ext.presenceFlag) = true;
        capsExtracted.*(ext.capBit) = true;
        for (const auto& field : ext.scalarFields) {
            if (it->second.Has(field.jsonKey)) {
                out.*(field.target) = static_cast<float>(
                    getNum(it->second.Get(field.jsonKey),
                           static_cast<double>(field.typeCoercionFallback)));
            }
        }
        for (const auto& field : ext.vec3Fields) {
            if (!it->second.Has(field.jsonKey)) continue;
            const auto& arr = it->second.Get(field.jsonKey);
            if (arr.IsArray() && arr.ArrayLen() >= 3) {
                // Guard each element: a malformed GLB can embed non-number
                // values (null, string) inside a colour array. Fall through
                // to the per-component fallback rather than calling
                // GetNumberAsDouble() on a non-numeric tg::Value (UB).
                auto elemF = [&](int i, float fb) -> float {
                    const auto& v = arr.Get(i);
                    return v.IsNumber() ? static_cast<float>(v.GetNumberAsDouble()) : fb;
                };
                out.*(field.target) = math::vec3(
                    elemF(0, field.fallbackR),
                    elemF(1, field.fallbackG),
                    elemF(2, field.fallbackB));
            } else {
                out.*(field.target) = math::vec3(
                    field.fallbackR, field.fallbackG, field.fallbackB);
            }
        }
    }

    // ─ KHR extension texture extraction ─────────────────────────────────────
    // Texture infos are nested JSON objects inside the extension blob — not
    // accessible via the typed glTF material fields. We read the `index` key
    // from each sub-object directly, then resolve via `getOrInsertTexture`
    // (which keys the dedup cache by `(textureId, sRGB)`, producing two
    // distinct entries when the same image is referenced at two encodings —
    // the regression-safety net for the per-slot sRGB plumbing).
    //
    // The slot inventory itself lives in `kKhrTextureSlots[]` (above). This
    // block is therefore mechanical: walk the table, look up the extension
    // blob, read the `index` key, populate the destination field. Adding a
    // new KHR-extension texture slot is one new row in the table; this loop
    // does not change.
    {
        auto getExtTexIdx = [](const tg::Value& extObj, const char* key) -> int {
            if (!extObj.Has(key)) return -1;
            const auto& ti = extObj.Get(key);
            if (ti.IsObject() && ti.Has("index")) {
                const auto& v = ti.Get("index");
                if (v.IsInt() && v.GetNumberAsInt() >= 0) return v.GetNumberAsInt();
                if (v.IsReal()) {
                    const double value = v.GetNumberAsDouble();
                    if (std::isfinite(value) && value >= 0 &&
                        value <= std::numeric_limits<int>::max() && std::trunc(value) == value)
                        return static_cast<int>(value);
                }
            }
            throw std::invalid_argument(std::string("glTF extension texture requires a nonnegative integer index: ") + key);
        };
        for (const auto& slot : kKhrTextureSlots) {
            const auto it = m.extensions.find(slot.extName);
            if (it == m.extensions.end()) continue;
            const int idx = getExtTexIdx(it->second, slot.texKey);
            if (idx >= 0) out.*slot.target = getOrInsertTexture(idx, slot.sRGB, slot.role);
        }
    }

    // Drop-detection: anything the asset uses that isn't in the registry.
    // The membership scan is O(N×K) in (asset extensions × supported
    // extensions); both N and K are tiny (single digits in practice), so a
    // linear lookup is the right tradeoff vs. building a hash set per call.
    for (const auto& [extName, _] : m.extensions) {
        bool supported = false;
        for (const auto& ext : kSupportedKhrExtensions) {
            if (extName == ext.extName) { supported = true; break; }
        }
        if (!supported) {
            MGFX_REPORT_BOUNDARY_DROP(
                kBoundaryMaterial, extName, assetPath,
                m.name.empty() ? "(unnamed)" : m.name,
                "engine has no support — extension dropped");
        }
    }

    // Select the first active slot's recipe in this fixed order. Every active
    // slot is admitted even when boundary logging is compiled out; only the
    // selected transform can be baked into the single TEXCOORD_0 stream.
    detail::UVRecipeSelector uvSelector;
    auto noteSlot = [&](const char* slot, const detail::UVRecipe& recipe) {
        const bool differs = uvSelector.add(recipe);
#if MGFX_BOUNDARY_LOGGING
        const std::string authored = std::string(slot) + " slot of " +
            (m.name.empty() ? "(unnamed)" : m.name);
        if (differs) {
            MGFX_REPORT_BOUNDARY_DROP(
                kBoundaryMaterial, std::string("KHR_texture_transform.") + slot,
                assetPath, authored,
                "slot UV mapping differs from the first active slot; one transform is baked into TEXCOORD_0");
        }
        if (recipe.texCoord != 0) {
            MGFX_REPORT_BOUNDARY_DROP(
                kBoundaryMaterial, std::string("texCoord.") + slot,
                assetPath, authored + " selects TEXCOORD_" + std::to_string(recipe.texCoord),
                "only TEXCOORD_0 is loaded; the selected UV set is unsupported");
        }
#else
        (void)slot;
        (void)differs;
#endif
    };
    auto noteTypedSlot = [&](const auto& ti, const char* slot) {
        if (ti.index == -1) return;
        const auto it = ti.extensions.find("KHR_texture_transform");
        const tg::Value* extension = it == ti.extensions.end() ? nullptr : &it->second;
        noteSlot(slot, detail::readUVRecipe(extension, ti.texCoord));
    };
    noteTypedSlot(pbr.baseColorTexture,         "baseColor");
    noteTypedSlot(pbr.metallicRoughnessTexture, "metallicRoughness");
    noteTypedSlot(m.normalTexture,              "normal");
    noteTypedSlot(m.occlusionTexture,           "occlusion");
    noteTypedSlot(m.emissiveTexture,            "emissive");

    for (const auto& slot : kKhrTextureSlots) {
        const auto it = m.extensions.find(slot.extName);
        if (it == m.extensions.end() || !it->second.IsObject() ||
            !it->second.Has(slot.texKey)) continue;
        const auto& ti = it->second.Get(slot.texKey);
        // The texture index was admitted by the extraction loop above.
        int coord = ti.Has("texCoord") ? detail::readUVCoord(ti.Get("texCoord")) : 0;
        const tg::Value* extension = nullptr;
        if (ti.Has("extensions")) {
            const auto& extensions = ti.Get("extensions");
            if (!extensions.IsObject())
                throw std::invalid_argument(std::string("glTF texture extensions must be an object: ") + slot.texKey);
            if (extensions.Has("KHR_texture_transform"))
                extension = &extensions.Get("KHR_texture_transform");
        }
        noteSlot(slot.texKey, detail::readUVRecipe(extension, coord));
    }
    outUVTransform = uvSelector.selected.transform;

    return out;
}

// ─── Recursive node walk ─────────────────────────────────────────────────
struct WalkContext {
    const tg::Model&         model;
    const fs::path           assetDir;
    const std::string&       assetPath;

    Scene&                                       scene;
    std::vector<TextureSource>&                  sceneTextures;
    std::unordered_map<int, MaterialIndex>&      materialCache;
    std::unordered_map<std::uint64_t, TextureIndex>&       textureCache;
    // Per-material baked UV transform (populated by getOrBuildMaterial,
    // applied per-primitive in walkNode). Empty / identity entries skip
    // the UV bake step. Keyed by tg::Material index, like materialCache.
    std::unordered_map<int, UVTransform>&        uvTransformCache;
    AssetCapabilityReport&                       capsExtracted;
};

MaterialIndex getOrBuildMaterial(WalkContext& ctx, int materialId) {
    if (materialId < -1 || (materialId >= 0 &&
        static_cast<std::size_t>(materialId) >= ctx.model.materials.size()))
        throw std::invalid_argument("glTF material index is out of range");
    auto it = ctx.materialCache.find(materialId);
    if (it != ctx.materialCache.end()) return it->second;

    if (materialId == -1) {
        // glTF permits a primitive without a material. Resolve its standard
        // default once per scene so adoption sees drawable geometry, while
        // SceneObject::sourceMaterialIndex still records the absent source.
        MaterialDef fallback;
        fallback.name = "glTF default material";
        const auto idx = static_cast<MaterialIndex>(ctx.scene.materials.size());
        ctx.scene.materials.push_back(std::move(fallback));
        ctx.materialCache.emplace(materialId, idx);
        return idx;
    }

    UVTransform uvT;
    MaterialDef def = buildMaterial(
        ctx.model,
        ctx.model.materials[static_cast<std::size_t>(materialId)],
        ctx.assetDir, ctx.assetPath,
        ctx.sceneTextures, ctx.textureCache, ctx.capsExtracted, uvT);
    const auto idx = static_cast<MaterialIndex>(ctx.scene.materials.size());
    ctx.scene.materials.push_back(std::move(def));
    ctx.materialCache.emplace(materialId, idx);
    if (!uvT.isIdentity()) ctx.uvTransformCache.emplace(materialId, uvT);
    return idx;
}

// Scene preparation deliberately receives only a tiny, product-neutral
// metadata vocabulary from glTF extras.  Do not flatten arbitrary JSON into
// the runtime scene: it makes loader behaviour hard to reason about and turns
// metadata into an accidental scripting surface. Primitive values override
// node values, matching the more-specific-source-wins rule used by authoring.
void copyMdojoExtra(const tg::Value& extras,
                    std::string_view key,
                    std::unordered_map<std::string, std::string>& metadata) {
    const std::string ownedKey(key);
    if (!extras.IsObject() || !extras.Has(ownedKey)) return;
    const auto& value = extras.Get(ownedKey);

    std::string scalar;
    if      (value.IsString()) scalar = value.Get<std::string>();
    else if (value.IsReal())   scalar = std::to_string(value.GetNumberAsDouble());
    else if (value.IsInt())    scalar = std::to_string(value.GetNumberAsInt());
    else if (value.IsBool())   scalar = value.Get<bool>() ? "true" : "false";
    if (!scalar.empty()) metadata.insert_or_assign(ownedKey, std::move(scalar));
}

void copyWhitelistedMdojoExtras(const tg::Value& extras,
                                std::unordered_map<std::string, std::string>& metadata) {
    copyMdojoExtra(extras, "mdojo:surface", metadata);
    copyMdojoExtra(extras, "mdojo:anchor", metadata);
}

void walkNode(WalkContext& ctx, int nodeId) {
    if (nodeId < 0 || nodeId >= static_cast<int>(ctx.model.nodes.size())) return;
    const auto& node  = ctx.model.nodes[static_cast<std::size_t>(nodeId)];
    const auto& world = ctx.scene.nodes[static_cast<std::size_t>(nodeId)].globalTransform;

    // Capture the index range of objects emitted by this node so a node-level
    // extension (EXT_mesh_gpu_instancing) can apply to every primitive that
    // came out of this mesh.
    const std::size_t objectsBeginIdx = ctx.scene.objects.size();

    // Emit one SceneObject per primitive of the node's mesh.
    if (node.mesh >= 0 && node.mesh < static_cast<int>(ctx.model.meshes.size())) {
        const auto& mesh = ctx.model.meshes[static_cast<std::size_t>(node.mesh)];
        for (std::size_t p = 0; p < mesh.primitives.size(); ++p) {
            const auto& prim = mesh.primitives[p];

            // Position is required; no positions = skip.
            auto posIt = prim.attributes.find("POSITION");
            if (posIt == prim.attributes.end()) {
                MGFX_REPORT_BOUNDARY_DROP(
                    kBoundaryMesh, "primitive.POSITION", ctx.assetPath,
                    mesh.name + "[" + std::to_string(p) + "]",
                    "primitive has no POSITION attribute — skipped");
                continue;
            }

            // Build the MeshData.
            MeshData md;
            md.name = mesh.name + "/" + std::to_string(p);

            // Admitted bytes are not yet an admitted primitive: every present
            // consumed attribute must describe the same POSITION population.
            // Only an absent semantic may receive defaults during vertex assembly.
            const auto positionSource = checkedAccessor(ctx.model, posIt->second);
            if (positionSource.layout.count > std::numeric_limits<std::uint32_t>::max())
                rejectAccessor(posIt->second, "POSITION count exceeds mesh index capacity");
            for (const char* semantic : {"NORMAL", "TEXCOORD_0", "TANGENT", "COLOR_0", "JOINTS_0", "WEIGHTS_0"}) {
                if (auto it = prim.attributes.find(semantic); it != prim.attributes.end()) {
                    const auto source = checkedAccessor(ctx.model, it->second);
                    if (source.layout.count != positionSource.layout.count)
                        throw std::invalid_argument("glTF primitive " + md.name + ": " + semantic +
                                                    " count must match POSITION");
                }
            }
            if (prim.attributes.contains("JOINTS_0") != prim.attributes.contains("WEIGHTS_0"))
                throw std::invalid_argument("glTF primitive " + md.name +
                                            ": JOINTS_0 and WEIGHTS_0 must appear together");

            std::vector<math::vec3> positions, normals;
            std::vector<math::vec2> uvs;
            std::vector<math::vec4> tangents, colors;
            readVec3FloatAccessor(ctx.model, posIt->second, positions);

            if (auto it = prim.attributes.find("NORMAL");   it != prim.attributes.end())
                readVec3FloatAccessor(ctx.model, it->second, normals);
            if (auto it = prim.attributes.find("TEXCOORD_0"); it != prim.attributes.end())
                readVec2FloatAccessor(ctx.model, it->second, uvs);
            if (auto it = prim.attributes.find("TANGENT");  it != prim.attributes.end())
                readVec4FloatAccessor(ctx.model, it->second, tangents);
            if (auto it = prim.attributes.find("COLOR_0");  it != prim.attributes.end())
                readColorAccessor(ctx.model, it->second, colors);
            
            std::vector<math::uvec4> joints;
            std::vector<math::vec4> weights;
            if (auto it = prim.attributes.find("JOINTS_0"); it != prim.attributes.end())
                readUVec4Accessor(ctx.model, it->second, joints);
            if (auto it = prim.attributes.find("WEIGHTS_0"); it != prim.attributes.end())
                readVec4FloatAccessor(ctx.model, it->second, weights, Vec4Encoding::Weights);

            // Geometry repair/chunking dereferences these indices before the
            // registry's final Scene validator, so prove the vertex range here.
            std::vector<std::uint32_t> rawIndices;
            readIndices(ctx.model, prim.indices, rawIndices);
            const bool triangleTopology = prim.mode == TINYGLTF_MODE_TRIANGLES ||
                prim.mode == TINYGLTF_MODE_TRIANGLE_STRIP || prim.mode == TINYGLTF_MODE_TRIANGLE_FAN;
            if (triangleTopology) {
                for (const auto index : rawIndices) {
                    if (index >= positions.size())
                        rejectAccessor(prim.indices, "primitive index exceeds POSITION count");
                }
            }
            const std::size_t indexCount = rawIndices.empty() ? positions.size() : rawIndices.size();
            if (prim.mode == TINYGLTF_MODE_TRIANGLES && indexCount % 3 != 0)
                throw std::invalid_argument("glTF primitive " + md.name +
                                            ": TRIANGLES index count must be a multiple of three");
            md.indices = triangulate(rawIndices, prim.mode, positions.size(), ctx.assetPath);
            if (md.indices.empty()) continue;

            if (node.skin >= 0) {
                const auto& skin = ctx.scene.skins[static_cast<std::size_t>(node.skin)];
                if (joints.empty() || weights.empty())
                    throw std::invalid_argument("glTF primitive " + md.name +
                                                ": skinned draws require JOINTS_0 and WEIGHTS_0");
                for (std::size_t vertex = 0; vertex < joints.size(); ++vertex) {
                    bool hasWeight = false;
                    for (int lane = 0; lane < 4; ++lane) {
                        // A zero multiplier does not suppress the shader's
                        // joint-buffer fetch: every palette-relative ID must fit.
                        if (joints[vertex][lane] >= skin.joints.size())
                            throw std::invalid_argument("glTF primitive " + md.name +
                                ": vertex[" + std::to_string(vertex) + "] joint index exceeds skin palette");
                        const float weight = weights[vertex][lane];
                        if (weight < 0.0f)
                            throw std::invalid_argument("glTF primitive " + md.name +
                                ": vertex[" + std::to_string(vertex) + "] has a negative skin weight");
                        hasWeight |= weight > 0.0f;
                    }
                    if (!hasWeight)
                        throw std::invalid_argument("glTF primitive " + md.name +
                            ": vertex[" + std::to_string(vertex) + "] has no positive skin weight");
                }
            }

            // Bake KHR_texture_transform into UVs if the primitive's material
            // selects a non-identity transform from its first active slot. This
            // must happen *after* getOrBuildMaterial populates the cache —
            // we need the material extracted first to know the transform.
            const MaterialIndex matIdxEarly = getOrBuildMaterial(ctx, prim.material);
            if (!uvs.empty()) {
                if (auto it = ctx.uvTransformCache.find(prim.material);
                    it != ctx.uvTransformCache.end()) {
                    applyUVTransform(uvs, it->second);
                }
            }

            md.vertices.resize(positions.size());
            const bool hasNormals = !normals.empty();
            const bool hasTangents = !tangents.empty();
            const bool hasJoints = !joints.empty();
            const bool hasWeights = !weights.empty();
            for (std::size_t i = 0; i < positions.size(); ++i) {
                auto& v = md.vertices[i];
                v.position = positions[i];
                v.normal   = hasNormals ? normals[i] : math::vec3(0.0f);
                v.uv       = !uvs.empty() ? uvs[i] : math::vec2(0, 0);
                v.color    = !colors.empty() ? colors[i] : math::vec4(1.0f);
                v.tangent  = hasTangents ? tangents[i] : math::vec4(0, 0, 0, 1);
                if (hasJoints) v.joints = joints[i];
                if (hasWeights) v.weights = weights[i];
            }
            md.sourceHasNormals = hasNormals;
            md.sourceHasUv0 = !uvs.empty();
            md.sourceHasTangents = hasTangents;
            md.sourceHasColors = !colors.empty();
            ctx.capsExtracted.hasVertexNormals  |= hasNormals;
            ctx.capsExtracted.hasVertexUVs      |= md.sourceHasUv0;
            ctx.capsExtracted.hasVertexTangents |= hasTangents;
            ctx.capsExtracted.hasVertexColors   |= md.sourceHasColors;

            ctx.capsExtracted.hasIndexedMeshes = true;

            // Material was resolved (and UV transform cache primed) above
            // so the UV bake step had something to look up. Reuse that.
            const MaterialIndex matIdx = matIdxEarly;

            const auto meshIdx = static_cast<MeshIndex>(ctx.scene.meshes.size());
            ctx.scene.meshes.push_back(std::move(md));

            SceneObject obj;
            obj.name      = node.name + "/" + mesh.name + "/" + std::to_string(p);
            obj.transform = world;
            // Extraction, not source metadata, establishes node pose ownership.
            // Placement starts at identity; instance-local transforms stay local.
            obj.nodePose.nodeIndex = nodeId;
            obj.mesh      = meshIdx;
            obj.material  = matIdx;
            obj.sourceNodeIndex      = nodeId;
            obj.sourceMeshIndex      = node.mesh;
            obj.sourcePrimitiveIndex = static_cast<std::int32_t>(p);
            obj.sourceMaterialIndex  = prim.material;
            copyWhitelistedMdojoExtras(node.extras, obj.metadata);
            copyWhitelistedMdojoExtras(prim.extras, obj.metadata);

            if (node.skin >= 0) {
                // Skin extraction owns the validated matrices once; initial
                // poses and later Animator updates consume the same data.
                const auto& skin = ctx.scene.skins[static_cast<std::size_t>(node.skin)];
                
                obj.hasSkinning = true;
                obj.skinIndex = node.skin;
                const std::size_t paletteLimit = std::numeric_limits<std::uint32_t>::max();
                if (skin.joints.size() > paletteLimit ||
                    ctx.scene.jointMatrices.size() > paletteLimit - skin.joints.size())
                    throw std::invalid_argument("glTF joint palettes exceed 32-bit draw addressing");
                obj.jointOffset = static_cast<std::uint32_t>(ctx.scene.jointMatrices.size());
                obj.numJoints = static_cast<std::uint32_t>(skin.joints.size());

                glm::dmat4 invWorld;
                if (!tryInvertSkinningTransform(world, invWorld))
                    rejectNodeTransform(static_cast<std::size_t>(nodeId),
                                        "skinned mesh transform has no finite float-representable inverse");
                for (std::size_t j = 0; j < skin.joints.size(); ++j) {
                    const int jointNode = skin.joints[j];
                    const math::mat4& globalJ = ctx.scene.nodes[static_cast<std::size_t>(jointNode)].globalTransform;
                    const math::mat4& ibm = skin.inverseBindMatrices[j];
                    
                    // Transform joint matrices into mesh's instance local space
                    // because the shader will apply the `model` matrix (which is `world`)
                    math::mat4 jointMat;
                    if (!tryComposeSkinningMatrix(invWorld, globalJ, ibm, jointMat))
                        throw std::invalid_argument("glTF node[" + std::to_string(nodeId) +
                            "]: skin joint[" + std::to_string(j) +
                            "] matrix is not finite and float-representable");
                    ctx.scene.jointMatrices.push_back(jointMat);
                }
            }

            ctx.scene.objects.push_back(std::move(obj));
        }
    }

    // EXT_mesh_gpu_instancing — per-instance T/R/S accessors on this node
    // multiply through every SceneObject that came out of this node's mesh.
    // The instance transform is local (in the node's frame); the renderer
    // composes `world * instanceTransforms[i]` via groupModel * instance.model.
    if (auto eit = node.extensions.find("EXT_mesh_gpu_instancing");
        eit != node.extensions.end() && eit->second.IsObject()) {
        const std::size_t objectsEndIdx = ctx.scene.objects.size();
        if (objectsEndIdx > objectsBeginIdx && eit->second.Has("attributes")) {
            const auto& attrs = eit->second.Get("attributes");
            if (!attrs.IsObject())
                throw std::invalid_argument("glTF instancing attributes must be an object");
            // All attributes, including application-specific ones, define the
            // same instance count. Default TRS applies only to absent semantics.
            std::size_t n = 0;
            for (const auto& [semantic, value] : attrs.Get<tg::Value::Object>()) {
                if (!value.IsInt())
                    throw std::invalid_argument("glTF instance attribute must reference an accessor");
                const int id = value.GetNumberAsInt();
                if (id < 0 || static_cast<std::size_t>(id) >= ctx.model.accessors.size())
                    rejectAccessor(id, "instance attribute reference is out of range");
                const auto count = ctx.model.accessors[static_cast<std::size_t>(id)].count;
                if (count == 0 || (n != 0 && count != n))
                    rejectAccessor(id, "instance attribute counts must match and be nonzero");
                n = count;
            }
            if (n == 0)
                throw std::invalid_argument("glTF instancing requires at least one attribute");
            const int tId = attrs.Has("TRANSLATION") ? attrs.Get("TRANSLATION").GetNumberAsInt() : -1;
            const int rId = attrs.Has("ROTATION")    ? attrs.Get("ROTATION").GetNumberAsInt()    : -1;
            const int sId = attrs.Has("SCALE")       ? attrs.Get("SCALE").GetNumberAsInt()       : -1;

            std::vector<math::vec3> ts;
            std::vector<math::vec4> rs;   // glTF (x,y,z,w)
            std::vector<math::vec3> ss;
            if (tId >= 0) readVec3FloatAccessor(ctx.model, tId, ts);
            if (rId >= 0) readVec4FloatAccessor(ctx.model, rId, rs, Vec4Encoding::InstanceRotation);
            if (sId >= 0) readVec3FloatAccessor(ctx.model, sId, ss);

            if (n > 0) {
                std::vector<math::mat4> instanceMats;
                if (n > instanceMats.max_size())
                    throw std::invalid_argument("glTF instance count exceeds container limit");
                instanceMats.reserve(n);
                for (std::size_t i = 0; i < n; ++i) {
                    const math::vec3 t = (i < ts.size()) ? ts[i] : math::vec3(0.0f);
                    math::vec4 q = (i < rs.size()) ? rs[i] : math::vec4(0,0,0,1);
                    const float lengthSquared = glm::dot(q, q);
                    if (!std::isfinite(lengthSquared) || lengthSquared <= 0.0f)
                        rejectAccessor(rId, "instance rotation has no finite quaternion direction");
                    q *= 1.0f / std::sqrt(lengthSquared);
                    const math::vec3 s = (i < ss.size()) ? ss[i] : math::vec3(1.0f);
                    math::mat4 M(1.0f);
                    M = glm::translate(M, t);
                    // glTF authors quaternions as (x,y,z,w); GLM's quat ctor takes (w,x,y,z).
                    M = M * glm::mat4_cast(glm::quat(q.w, q.x, q.y, q.z));
                    M = glm::scale(M, s);
                    instanceMats.push_back(M);
                }
                for (std::size_t i = objectsBeginIdx; i < objectsEndIdx; ++i) {
                    ctx.scene.objects[i].instanceTransforms = instanceMats;
                }
                ctx.capsExtracted.hasGpuInstancing = true;
            }
        }
    }

    // KHR_lights_punctual reference on this node?
    if (auto it = node.extensions.find("KHR_lights_punctual"); it != node.extensions.end()) {
        if (it->second.Has("light")) {
            const int lightId = it->second.Get("light").GetNumberAsInt();
            // Light authored on the model; we extract once at the document
            // level (see extractLights below) and stamp world-space here.
            if (lightId >= 0 && lightId < static_cast<int>(ctx.scene.lights.size())) {
                auto& L = ctx.scene.lights[static_cast<std::size_t>(lightId)];
                // Position is the node's world translation.
                L.positionOrDirection = math::vec3(world[3]);
                // Direction is the node's local -Z axis transformed to world.
                L.spotDirection = glm::normalize(math::vec3(world * math::vec4(0, 0, -1, 0)));
                if (L.kind == pbr::LightKind::Directional)
                    L.positionOrDirection = L.spotDirection;
            }
        }
    }

    for (int childId : node.children) walkNode(ctx, childId);
}

// ─── Document-level light extraction (KHR_lights_punctual) ───────────────
// glTF authors lights at the document level (`extensions.KHR_lights_punctual.lights[]`)
// and references them per-node. We extract the document array once; the
// node walk stamps world transforms.
void extractLights(const tg::Model& model, Scene& scene, AssetCapabilityReport& caps,
                    const std::string& assetPath) {
    auto it = model.extensions.find("KHR_lights_punctual");
    if (it == model.extensions.end()) return;
    if (!it->second.Has("lights")) return;
    const auto& lights = it->second.Get("lights");
    if (!lights.IsArray()) return;

    auto getNumOr = [](const tg::Value& v, const char* key, double fallback) -> double {
        if (!v.Has(key)) return fallback;
        const auto& sub = v.Get(key);
        if (sub.IsReal()) return sub.GetNumberAsDouble();
        if (sub.IsInt())  return static_cast<double>(sub.GetNumberAsInt());
        return fallback;
    };

    const auto count = lights.ArrayLen();
    for (std::size_t i = 0; i < count; ++i) {
        const auto& L = lights.Get(static_cast<int>(i));
        pbr::LightDescriptor ld;
        const auto type = L.Has("type") ? L.Get("type").Get<std::string>() : std::string("directional");
        if      (type == "directional") { ld.kind = pbr::LightKind::Directional; caps.hasDirectionalLights = true; }
        else if (type == "point")       { ld.kind = pbr::LightKind::Point;       caps.hasPointLights = true; }
        else if (type == "spot")        { ld.kind = pbr::LightKind::Spot;        caps.hasSpotLights = true; }
        else {
            MGFX_REPORT_BOUNDARY_DROP(
                "GLTFLight", "type", assetPath, type,
                "unknown punctual light type — slot left as None");
            continue;
        }

        if (L.Has("color") && L.Get("color").IsArray() && L.Get("color").ArrayLen() == 3) {
            const auto& c = L.Get("color");
            // Per-element IsNumber() guard mirrors the material Vec3 parse pattern.
            // Malformed glTF may embed null/string inside a colour array; calling
            // GetNumberAsDouble() on a non-numeric tg::Value is undefined behaviour.
            // glTF spec default light colour is [1,1,1] — use 1.0f as fallback.
            const auto colorF = [&](int i) -> float {
                const auto& v = c.Get(i);
                return v.IsNumber() ? static_cast<float>(v.GetNumberAsDouble()) : 1.0f;
            };
            ld.color = math::vec3(colorF(0), colorF(1), colorF(2));
        }
        ld.radiance      = static_cast<float>(getNumOr(L, "intensity", 1.0));
        ld.rangeMeters   = static_cast<float>(getNumOr(L, "range", 0.0));
        ld.label         = L.Has("name") ? L.Get("name").Get<std::string>() : std::string{};
        ld.isStatic      = true;

        if (ld.kind == pbr::LightKind::Spot && L.Has("spot")) {
            const auto& s = L.Get("spot");
            ld.innerConeRadians = static_cast<float>(getNumOr(s, "innerConeAngle", 0.0));
            ld.outerConeRadians = static_cast<float>(getNumOr(s, "outerConeAngle", 0.7853981633));
        }
        scene.lights.push_back(std::move(ld));
    }
}

// ─── Metadata mapping (asset.extras → scene.metadata) ────────────────────
void mapMetadata(const tg::Model& model, Scene& scene) {
    if (!model.asset.extras.IsObject()) return;
    for (const auto& key : model.asset.extras.Keys()) {
        const auto& v = model.asset.extras.Get(key);
        std::string sval;
        if      (v.IsString()) sval = v.Get<std::string>();
        else if (v.IsReal())   sval = std::to_string(v.GetNumberAsDouble());
        else if (v.IsInt())    sval = std::to_string(v.GetNumberAsInt());
        else if (v.IsBool())   sval = v.Get<bool>() ? "true" : "false";
        if (!sval.empty()) scene.metadata.emplace("gltf:" + key, std::move(sval));
    }
}

}  // anonymous namespace

// ───────────────────────────────────────────────────────────────────────
// GLTFLoader interface
// ───────────────────────────────────────────────────────────────────────

GLTFLoader::GLTFLoader()  = default;
GLTFLoader::~GLTFLoader() = default;

bool GLTFLoader::canHandle(const AssetHeaderView& header) const noexcept {
    // GLB: first 4 bytes are "glTF". Cheap and unambiguous.
    if (header.startsWith("glTF")) return true;
    // ASCII glTF: first non-whitespace char is '{'. Header sniff already
    // skipped no whitespace — we only check the extension here, not bytes,
    // because ASCII glTF can have BOM / leading whitespace and a 16-byte
    // sniff isn't a reliable JSON detector.
    if (header.extensionIs(".gltf")) return true;
    return false;
}

AssetCapabilityReport GLTFLoader::staticCapabilities() const noexcept {
    AssetCapabilityReport r;
    // Geometry
    r.hasIndexedMeshes  = true;
    r.hasVertexNormals  = true;
    r.hasVertexTangents = true;
    r.hasVertexUVs      = true;
    r.hasVertexColors   = true;
    // Materials
    r.hasPBRMetallicRoughness     = true;
    r.hasEmissive                 = true;
    r.hasBaseColorTexture         = true;
    r.hasMetallicRoughnessTexture = true;
    r.hasNormalTexture            = true;
    r.hasOcclusionTexture         = true;
    r.hasEmissiveTexture          = true;
    r.hasAlphaMaskCutoff          = true;
    r.hasAlphaBlend               = true;
    r.hasDoubleSided              = true;
    r.hasUnlit                    = true;
    r.hasIor                      = true;
    r.hasTransmission             = true;
    r.hasClearcoat                = true;
    r.hasIridescence              = true;
    r.hasEmissiveStrength         = true;
    r.hasSpecular                 = true;
    r.hasSheen                    = true;
    r.hasAnisotropy               = true;
    r.hasVolume                   = true;
    // Lights
    r.hasDirectionalLights        = true;
    r.hasPointLights              = true;
    r.hasSpotLights               = true;
    r.hasAreaLights               = false;   // not in KHR_lights_punctual
    // Embedded
    r.hasEmbeddedTextures         = true;    // GLB BIN-chunk image bytes
    // EXT_mesh_gpu_instancing — per-node TRS arrays
    r.hasGpuInstancing            = true;
    return r;
}

bool GLTFLoader::load(std::string_view path, FormatLoadOutcome& out) {
    out.success = false;
    out.scene = Scene{};
    core::RollbackOnThrow encodedSources([&out]() noexcept {
        for (const auto& texture : out.scene.textures) {
            EmbeddedImageStore::instance().release(texture.uri);
        }
    });
    out.scene.sourcePath   = std::string(path);
    out.scene.sourceFormat = "GLTF";

    tg::Model    model;
    tg::TinyGLTF ctx;
    std::string  err, warn;

    const std::string sPath(path);
    const bool isBinary =
        sPath.size() >= 4 &&
        (sPath[sPath.size()-4] == '.') &&
        ((sPath[sPath.size()-3] == 'g' || sPath[sPath.size()-3] == 'G')) &&
        ((sPath[sPath.size()-2] == 'l' || sPath[sPath.size()-2] == 'L')) &&
        ((sPath[sPath.size()-1] == 'b' || sPath[sPath.size()-1] == 'B'));

    bool ok = false;
    try {
        if (isBinary) {
            ok = ctx.LoadBinaryFromFile(&model, &err, &warn, sPath);
            out.scene.sourceFormat = "GLB";
        } else {
            ok = ctx.LoadASCIIFromFile(&model, &err, &warn, sPath);
        }
    } catch (const std::bad_alloc&) {
        throw; // Resource failure escaping the parser is not malformed content.
    } catch (const std::exception& e) {
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,
                                    std::string("tinygltf threw: ") + e.what()});
        return false;
    }

    if (!warn.empty())
        out.diagnostics.push_back({LoadDiagnostic::Severity::Warning, warn});
    if (!err.empty())
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,   err});
    if (!ok) {
        log::error("GLTF", "tinygltf load failed for %s : %s", sPath.c_str(), err.c_str());
        return false;
    }

    log::info("GLTF", "parsed %s : %zu nodes / %zu meshes / %zu materials / %zu textures / %zu images",
              sPath.c_str(),
              model.nodes.size(), model.meshes.size(),
              model.materials.size(), model.textures.size(), model.images.size());

    // Document-level lights first (so node walk can index into scene.lights).
    extractLights(model, out.scene, out.extractedCapabilities, sPath);
    mapMetadata(model, out.scene);

    // Walk the scenes (a glTF file may declare a default scene; we walk
    // that one — falling back to the first scene if not declared).
    int sceneId = (model.defaultScene >= 0) ? model.defaultScene : 0;
    if (sceneId < 0 || sceneId >= static_cast<int>(model.scenes.size())) {
        out.diagnostics.push_back({LoadDiagnostic::Severity::Error,
                                    "glTF document has no usable scene"});
        return false;
    }

    const auto nodeParents = admitNodeHierarchy(model, model.scenes[static_cast<std::size_t>(sceneId)]);

    const fs::path assetDir = fs::path(sPath).parent_path();
    // Build directly in the outcome: textures stay reachable by rollback even
    // if later node, animation or geometry preparation throws.
    auto&                                     sceneTextures = out.scene.textures;
    std::unordered_map<int, MaterialIndex>     materialCache;
    std::unordered_map<std::uint64_t, TextureIndex>      textureCache;
    std::unordered_map<int, UVTransform>       uvTransformCache;

    // --- Extract Nodes and Skins (Phase 7) ---
    out.scene.nodes.resize(model.nodes.size());
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        const auto& gn = model.nodes[i];
        // An absent mesh is legal, but an invalid reference must not silently
        // drop geometry while the rest of the scene reports a successful load.
        if (gn.mesh < -1 || (gn.mesh >= 0 &&
                static_cast<std::size_t>(gn.mesh) >= model.meshes.size()))
            throw std::invalid_argument("glTF node[" + std::to_string(i) +
                                        "]: mesh reference is out of range");
        if (gn.skin < -1 || (gn.skin >= 0 &&
                static_cast<std::size_t>(gn.skin) >= model.skins.size()))
            throw std::invalid_argument("glTF node[" + std::to_string(i) +
                                        "]: skin reference is out of range");
        auto& sn = out.scene.nodes[i];
        sn.name = gn.name;
        sn.parent = nodeParents[i];
        sn.children = gn.children;
        decodeNodeTransform(gn, sn, i);
    }
    out.scene.rootNodes = model.scenes[static_cast<std::size_t>(sceneId)].nodes;

    // Retained joint nodes can belong to a non-drawn branch. Initialize every
    // admitted forest root; selected rootNodes still exclusively control draws.
    // Reject composed overflow before allocating/decoding skin palettes.
    for (std::size_t i = 0; i < out.scene.nodes.size(); ++i) {
        if (out.scene.nodes[i].parent < 0)
            computeNodeGlobals(out.scene, static_cast<int>(i), math::mat4(1.0f));
    }

    out.scene.skins.resize(model.skins.size());
    for (std::size_t i = 0; i < model.skins.size(); ++i) {
        const auto& gs = model.skins[i];
        if (gs.joints.empty())
            throw std::invalid_argument("glTF skin[" + std::to_string(i) + "]: joint palette is empty");
        for (const int joint : gs.joints) {
            if (joint < 0 || static_cast<std::size_t>(joint) >= model.nodes.size())
                throw std::invalid_argument("glTF skin[" + std::to_string(i) +
                                            "]: joint node reference is out of range");
        }
        if (gs.skeleton < -1 || (gs.skeleton >= 0 &&
                static_cast<std::size_t>(gs.skeleton) >= model.nodes.size()))
            throw std::invalid_argument("glTF skin[" + std::to_string(i) +
                                        "]: skeleton node reference is out of range");
        if (gs.inverseBindMatrices < -1)
            throw std::invalid_argument("glTF skin[" + std::to_string(i) +
                                        "]: inverse-bind accessor reference is invalid");
        auto& ss = out.scene.skins[i];
        ss.name = gs.name;
        ss.joints = gs.joints;
        
        if (gs.inverseBindMatrices >= 0) {
            readMat4FloatAccessor(model, gs.inverseBindMatrices, ss.inverseBindMatrices);
            if (ss.inverseBindMatrices.size() < ss.joints.size()) {
                throw std::invalid_argument("glTF skin[" + std::to_string(i) +
                                            "]: inverse-bind accessor has fewer matrices than joints");
            }
        } else {
            ss.inverseBindMatrices.resize(gs.joints.size(), math::mat4(1.0f));
        }
    }

    WalkContext wctx{
        .model            = model,
        .assetDir         = assetDir,
        .assetPath        = sPath,
        .scene            = out.scene,
        .sceneTextures    = sceneTextures,
        .materialCache    = materialCache,
        .textureCache     = textureCache,
        .uvTransformCache = uvTransformCache,
        .capsExtracted    = out.extractedCapabilities,
    };
    for (int rootId : model.scenes[static_cast<std::size_t>(sceneId)].nodes)
        walkNode(wctx, rootId);

    // --- Extract Animations (Phase 7) ---
    for (const auto& gltfAnim : model.animations) {
        scene::Animation anim;
        anim.name = gltfAnim.name;
        
        for (const auto& gltfSampler : gltfAnim.samplers) {
            scene::AnimationSampler samp;
            if (gltfSampler.interpolation == "STEP") samp.interpolation = scene::Interpolation::Step;
            else if (gltfSampler.interpolation == "CUBICSPLINE") samp.interpolation = scene::Interpolation::CubicSpline;
            else samp.interpolation = scene::Interpolation::Linear;
            
            readAnimationInput(model, gltfSampler.input, samp.input);
            readAnimationOutput(model, gltfSampler.output, samp.output);
            if (samp.input.empty() || samp.output.empty())
                throw std::invalid_argument("glTF animation sampler requires input and output accessors");
            if (samp.interpolation == scene::Interpolation::CubicSpline && samp.input.size() < 2)
                throw std::invalid_argument("glTF cubic animation requires at least two keyframes");
            anim.samplers.push_back(std::move(samp));
        }
        
        for (const auto& gltfChannel : gltfAnim.channels) {
            scene::AnimationChannel ch;
            ch.samplerIndex = gltfChannel.sampler;
            ch.targetNode = gltfChannel.target_node;
            if (ch.samplerIndex < 0 || static_cast<std::size_t>(ch.samplerIndex) >= anim.samplers.size() ||
                ch.targetNode < 0 || static_cast<std::size_t>(ch.targetNode) >= out.scene.nodes.size())
                throw std::invalid_argument("glTF animation channel references an unavailable sampler/node");
            if (gltfChannel.target_path == "rotation") ch.targetPath = scene::TargetPath::Rotation;
            else if (gltfChannel.target_path == "scale") ch.targetPath = scene::TargetPath::Scale;
            else if (gltfChannel.target_path == "weights") ch.targetPath = scene::TargetPath::Weights;
            else if (gltfChannel.target_path == "translation") ch.targetPath = scene::TargetPath::Translation;
            else throw std::invalid_argument("glTF animation channel target path is unsupported");
            if (ch.targetPath != scene::TargetPath::Weights) {
                const auto& sampler = anim.samplers[static_cast<std::size_t>(ch.samplerIndex)];
                const auto& original = gltfAnim.samplers[static_cast<std::size_t>(ch.samplerIndex)];
                const auto values = checkedAccessor(model, original.output);
                const bool rotation = ch.targetPath == scene::TargetPath::Rotation;
                values.requireType(rotation ? TINYGLTF_TYPE_VEC4 : TINYGLTF_TYPE_VEC3);
                const std::size_t valuesPerKey = (rotation ? 4u : 3u) *
                    (sampler.interpolation == scene::Interpolation::CubicSpline ? 3u : 1u);
                if (sampler.output.size() % valuesPerKey != 0 ||
                    sampler.output.size() / valuesPerKey != sampler.input.size())
                    rejectAccessor(original.output, "animation values do not match keyframes/channel");
            }
            anim.channels.push_back(ch);
        }
        out.scene.animations.push_back(std::move(anim));
    }

    prepareSceneGeometryForRendering(out.scene, &out.extractedCapabilities);

    log::info("GLTF", "extracted %zu objects / %zu meshes / %zu materials / %zu textures / %zu lights / %zu tris",
              out.scene.objects.size(), out.scene.meshes.size(),
              out.scene.materials.size(), out.scene.textures.size(),
              out.scene.lights.size(), out.scene.triangleCount());

    out.success = !out.scene.objects.empty() || !out.scene.lights.empty();
    // Even a failed outcome may contain partial diagnostic scene data. A normal
    // return transfers its cleanup to the caller; only unwinding rolls it back.
    encodedSources.commit();
    return out.success;
}

bool GLTFLoader::loadMeshFromGLTF(std::string_view path, MeshData& outMesh) {
    GLTFLoader loader;
    FormatLoadOutcome outcome;
    if (!loader.load(path, outcome) || outcome.scene.meshes.empty()) {
        return false;
    }
    outMesh = std::move(outcome.scene.meshes.front());
    return true;
}

bool loadMeshFromGLTF(std::string_view path, MeshData& outMesh) {
    return GLTFLoader::loadMeshFromGLTF(path, outMesh);
}

}  // namespace mgfx::scene::gltf
