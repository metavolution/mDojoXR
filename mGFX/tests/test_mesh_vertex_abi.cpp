// GPU fetch ABI regression tests. These exercise the actual Vulkan input
// descriptions against an independent shader-facing contract.
// A wrong stride can reinterpret one instance's material values as another
// instance's transform bits, producing persistent salt-and-pepper lighting.

#include "mgfx/vk/Mesh.h"

#include <array>
#include <cstddef>
#include <iostream>
#include <type_traits>

static_assert(std::is_same_v<mgfx::scene::Vertex, mgfx::vk::Vertex>);
static_assert(std::is_same_v<mgfx::scene::InstanceData, mgfx::vk::InstanceData>);

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

const VkVertexInputAttributeDescription* attributeAt(
        const mgfx::vk::VertexInputDescription& description,
        std::uint32_t location) {
    for (const auto& attribute : description.attributes) {
        if (attribute.location == location) return &attribute;
    }
    return nullptr;
}

bool expectAttribute(const mgfx::vk::VertexInputDescription& description,
                     std::uint32_t location, std::uint32_t binding,
                     VkFormat format, std::uint32_t offset) {
    const auto* attribute = attributeAt(description, location);
    return expect(attribute != nullptr, "required shader input location is missing") &&
           expect(attribute->binding == binding, "shader input binding drifted") &&
           expect(attribute->format == format, "shader input format drifted") &&
           expect(attribute->offset == offset, "shader input byte offset drifted");
}

bool testCanonicalMeshLayout() {
    const auto description = mgfx::vk::vertexInputDescription();
    bool ok = true;
    const auto* volatile sceneIdentity = &mgfx::scene::kIdentityInstance;
    const auto* volatile vkIdentity = &mgfx::vk::kIdentityInstance;
    ok &= expect(sceneIdentity == vkIdentity,
                 "scene and Vulkan identity instances must be the same object");
    ok &= expect(description.bindings.size() == 2, "canonical mesh must expose two bindings");
    if (description.bindings.size() != 2) return false;
    ok &= expect(description.bindings[0].binding == 0 && description.bindings[1].binding == 1,
                 "canonical binding IDs must be 0 and 1");
    ok &= expect(description.bindings[0].stride == sizeof(mgfx::vk::Vertex),
                 "canonical vertex stride must use sizeof(Vertex)");
    ok &= expect(description.bindings[1].stride == sizeof(mgfx::vk::InstanceData),
                 "canonical instance stride must use sizeof(InstanceData), never a stale literal");
    ok &= expect(description.bindings[0].stride == 96 && description.bindings[1].stride == 112,
                 "canonical mesh expected 96-byte vertices and 112-byte instances");
    ok &= expect(description.bindings[0].inputRate == VK_VERTEX_INPUT_RATE_VERTEX &&
                 description.bindings[1].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE,
                 "canonical binding input rates must remain vertex/instance");
    // Independent shader-facing contract: offsets and formats are literal
    // expectations, not generated from the definitions under test.
    constexpr std::array<VkVertexInputAttributeDescription, 13> expected{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, 24},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 32},
        {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 48},
        {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
        {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
        {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32},
        {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48},
        {9, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64},
        {10, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 80},
        {11, 0, VK_FORMAT_R32G32B32A32_UINT, 64},
        {12, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 80},
    }};
    ok &= expect(description.attributes.size() == expected.size(),
                 "canonical mesh must expose exactly 13 attributes");
    for (const auto& wanted : expected) {
        std::size_t count = 0;
        for (const auto& actual : description.attributes) count += actual.location == wanted.location;
        if (count != 1) {
            std::cerr << "FAIL: canonical location " << wanted.location << " must occur exactly once\n";
            ok = false;
            continue;
        }
        const auto& actual = *attributeAt(description, wanted.location);
        if (actual.binding != wanted.binding) {
            std::cerr << "FAIL: canonical location " << wanted.location << " binding differs\n";
            ok = false;
        }
        if (actual.format != wanted.format) {
            std::cerr << "FAIL: canonical location " << wanted.location << " format differs\n";
            ok = false;
        }
        if (actual.offset != wanted.offset) {
            std::cerr << "FAIL: canonical location " << wanted.location << " offset differs\n";
            ok = false;
        }
    }
    return ok;
}

bool testCompactMeshLayout() {
    const auto description = mgfx::vk::compactVertexInputDescription();
    bool ok = true;
    ok &= expect(description.bindings.size() == 2, "compact mesh must expose two bindings");
    if (description.bindings.size() != 2) return false;
    ok &= expect(description.bindings[0].stride == sizeof(mgfx::vk::Vertex) &&
                 description.bindings[1].stride == sizeof(mgfx::vk::CompactInstanceData),
                 "compact mesh must use 96-byte vertices and 64-byte compact instances");
    ok &= expect(description.bindings[1].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE,
                 "compact record must advance per instance");
    ok &= expectAttribute(description, 5, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                          offsetof(mgfx::vk::CompactInstanceData, posRadius));
    ok &= expectAttribute(description, 6, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                          offsetof(mgfx::vk::CompactInstanceData, baseColorTint));
    ok &= expectAttribute(description, 7, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                          offsetof(mgfx::vk::CompactInstanceData, pbrOverride));
    ok &= expectAttribute(description, 8, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                          offsetof(mgfx::vk::CompactInstanceData, velocity));
    ok &= expect(attributeAt(description, 9) == nullptr && attributeAt(description, 10) == nullptr,
                 "compact layout must not expose canonical-only locations 9 or 10");
    return ok;
}

bool testWaterMeshLayout() {
    const auto description = mgfx::vk::waterVertexInputDescription();
    bool ok = true;
    ok &= expect(description.bindings.size() == 2, "water mesh must expose two bindings");
    if (description.bindings.size() != 2) return false;
    ok &= expect(description.bindings[0].stride == sizeof(mgfx::vk::WaterVertex) &&
                 description.bindings[0].stride == 48 &&
                 description.bindings[1].stride == sizeof(mgfx::vk::InstanceData),
                 "water mesh must use 48-byte WaterVertex and 112-byte InstanceData");
    ok &= expectAttribute(description, 0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                          offsetof(mgfx::vk::WaterVertex, position));
    ok &= expectAttribute(description, 1, 0, VK_FORMAT_R32G32B32_SFLOAT,
                          offsetof(mgfx::vk::WaterVertex, normal));
    ok &= expectAttribute(description, 2, 0, VK_FORMAT_R32G32_SFLOAT,
                          offsetof(mgfx::vk::WaterVertex, coverage));
    ok &= expectAttribute(description, 3, 0, VK_FORMAT_R32_UINT,
                          offsetof(mgfx::vk::WaterVertex, colorAndWet));
    ok &= expect(attributeAt(description, 4) == nullptr &&
                 attributeAt(description, 11) == nullptr &&
                 attributeAt(description, 12) == nullptr,
                 "water layout must omit tangent and skinning attributes");
    return ok;
}

bool testOpaqueUnlitMeshLayout() {
    const auto description = mgfx::vk::opaqueUnlitVertexInputDescription();
    bool ok = true;
    ok &= expect(description.bindings.size() == 2, "opaque-unlit mesh must expose two bindings");
    if (description.bindings.size() != 2) return false;
    ok &= expect(description.bindings[0].stride == sizeof(mgfx::vk::Vertex) &&
                 description.bindings[1].stride == sizeof(mgfx::vk::InstanceData),
                 "opaque-unlit mesh must retain canonical 96/112-byte strides");
    ok &= expectAttribute(description, 0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                          offsetof(mgfx::vk::Vertex, position));
    ok &= expectAttribute(description, 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                          offsetof(mgfx::vk::Vertex, color));
    ok &= expect(attributeAt(description, 1) == nullptr &&
                 attributeAt(description, 2) == nullptr &&
                 attributeAt(description, 4) == nullptr &&
                 attributeAt(description, 11) == nullptr &&
                 attributeAt(description, 12) == nullptr,
                 "opaque-unlit layout must omit normal, uv, tangent, and skinning attributes");
    return ok;
}

bool testTextGlyphLayout() {
    const auto description = mgfx::vk::textVertexInputDescription();
    bool ok = true;
    ok &= expect(description.bindings.size() == 1, "text glyph layout must expose a single instance binding");
    if (description.bindings.size() != 1) return false;
    ok &= expect(description.bindings[0].binding == 0 &&
                 description.bindings[0].stride == sizeof(mgfx::vk::TextGlyphInstance) &&
                 description.bindings[0].stride == 32 &&
                 description.bindings[0].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE,
                 "text glyph binding must be 32-byte per-instance TextGlyphInstance");
    ok &= expectAttribute(description, 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                          offsetof(mgfx::vk::TextGlyphInstance, ndcRect));
    ok &= expectAttribute(description, 1, 0, VK_FORMAT_R16G16B16A16_UNORM,
                          offsetof(mgfx::vk::TextGlyphInstance, uvRectUnorm));
    ok &= expectAttribute(description, 2, 0, VK_FORMAT_R16G16B16A16_SFLOAT,
                          offsetof(mgfx::vk::TextGlyphInstance, colorHalf));
    return ok;
}

bool testAffine64MeshLayouts() {
    bool ok = true;
    const auto canonical = mgfx::vk::affine64VertexInputDescription(false);
    const auto rigid = mgfx::vk::affine64VertexInputDescription(true);
    ok &= expect(canonical.bindings[0].stride == 96 && rigid.bindings[0].stride == 32,
                 "affine instance packing must preserve the selected vertex stride");
    ok &= expect(canonical.bindings[1].stride == 64 && rigid.bindings[1].stride == 64,
                 "both affine instance variants must use the 64-byte instance ABI");
    ok &= expectAttribute(canonical, 11, 0, VK_FORMAT_R32G32B32A32_UINT, 64);
    ok &= expectAttribute(canonical, 12, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 80);
    ok &= expect(attributeAt(rigid, 11) == nullptr && attributeAt(rigid, 12) == nullptr,
                 "Rigid32 must not fetch nonexistent joints/weights");
    for (const auto& shadow : {mgfx::vk::affine64ShadowOpaqueVertexInputDescription(false),
                              mgfx::vk::affine64ShadowVertexInputDescription(false)}) {
        ok &= expectAttribute(shadow, 11, 0, VK_FORMAT_R32G32B32A32_UINT, 64);
        ok &= expectAttribute(shadow, 12, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 80);
    }
    for (const auto& shadow : {mgfx::vk::affine64ShadowOpaqueVertexInputDescription(true),
                              mgfx::vk::affine64ShadowVertexInputDescription(true)}) {
        ok &= expect(attributeAt(shadow, 11) == nullptr && attributeAt(shadow, 12) == nullptr,
                     "Rigid32 shadow variants must omit skin inputs");
    }
    return ok;
}

} // namespace

int main() {
    if (!testCanonicalMeshLayout() || !testCompactMeshLayout() ||
        !testAffine64MeshLayouts() || !testWaterMeshLayout() || !testOpaqueUnlitMeshLayout() || !testTextGlyphLayout()) return 1;
    std::cout << "test_mesh_vertex_abi passed\n";
    return 0;
}
