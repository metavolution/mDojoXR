// Exact CPU-record to Vulkan-vertex-input ABI contract.
//
// The record layouts carry their own static assertions; this test verifies
// that every public input description maps those records to the expected
// binding, location, format, and offset without creating a Vulkan device.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <iterator>
#include <string>

#include "mgfx/scene/Scene.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"

namespace {

using mgfx::vk::CompactInstanceData;
using mgfx::vk::InstanceData;
using mgfx::vk::Vertex;
using mgfx::vk::VertexInputDescription;

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

const VkVertexInputAttributeDescription* attributeAt(
        const VertexInputDescription& description, std::uint32_t location) {
    for (const VkVertexInputAttributeDescription& attribute : description.attributes) {
        if (attribute.location == location) return &attribute;
    }
    return nullptr;
}

bool requireBinding(const VertexInputDescription& description, std::uint32_t binding,
                    std::uint32_t stride, VkVertexInputRate inputRate,
                    const char* message) {
    if (binding >= description.bindings.size()) return require(false, message);
    const VkVertexInputBindingDescription& actual = description.bindings[binding];
    return require(actual.binding == binding && actual.stride == stride &&
                       actual.inputRate == inputRate,
                   message);
}

bool requireAttribute(const VertexInputDescription& description, std::uint32_t location,
                      std::uint32_t binding, VkFormat format, std::uint32_t offset,
                      const char* message) {
    const VkVertexInputAttributeDescription* actual = attributeAt(description, location);
    return require(actual && actual->binding == binding && actual->format == format &&
                       actual->offset == offset,
                   message);
}

std::string read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool shaderDeclaresInput(const std::string& shader, std::uint32_t location,
                         const char* type, const char* name) {
    const std::string locationToken = "layout(location = " + std::to_string(location) + ")";
    const std::size_t begin = shader.find(locationToken);
    if (begin == std::string::npos) return false;
    const std::size_t end = shader.find(';', begin);
    if (end == std::string::npos) return false;
    const std::string declaration = shader.substr(begin, end - begin + 1);
    return declaration.find("in " + std::string(type)) != std::string::npos &&
           declaration.find(name) != std::string::npos;
}

bool shaderDeclaresInputAt(const std::string& shader, std::uint32_t location) {
    const std::string locationToken = "layout(location = " + std::to_string(location) + ")";
    const std::size_t begin = shader.find(locationToken);
    if (begin == std::string::npos) return false;
    const std::size_t end = shader.find(';', begin);
    if (end == std::string::npos) return false;
    return shader.substr(begin, end - begin + 1).find(" in ") != std::string::npos;
}

struct ShaderInputExpectation {
    std::uint32_t location;
    const char* type;
    const char* name;
};

bool requireShaderInputs(const std::string& shader,
                         const ShaderInputExpectation* expectations,
                         std::size_t count, const char* label) {
    bool ok = true;
    for (std::size_t i = 0; i < count; ++i) {
        const ShaderInputExpectation& expected = expectations[i];
        const std::string message = std::string(label) + " shader input mismatch at location " +
                                    std::to_string(expected.location);
        ok &= require(shaderDeclaresInput(shader, expected.location, expected.type, expected.name),
                      message.c_str());
    }
    return ok;
}

bool requireCanonicalVertexAttributes(const VertexInputDescription& description) {
    bool ok = true;
    ok &= requireAttribute(description, 0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                           offsetof(Vertex, position), "position attribute mismatch");
    ok &= requireAttribute(description, 1, 0, VK_FORMAT_R32G32B32_SFLOAT,
                           offsetof(Vertex, normal), "normal attribute mismatch");
    ok &= requireAttribute(description, 2, 0, VK_FORMAT_R32G32_SFLOAT,
                           offsetof(Vertex, uv), "UV attribute mismatch");
    ok &= requireAttribute(description, 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(Vertex, color), "colour attribute mismatch");
    ok &= requireAttribute(description, 4, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(Vertex, tangent), "tangent attribute mismatch");
    ok &= requireAttribute(description, 11, 0, VK_FORMAT_R32G32B32A32_UINT,
                           offsetof(Vertex, joints), "joint attribute mismatch");
    ok &= requireAttribute(description, 12, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(Vertex, weights), "weight attribute mismatch");
    return ok;
}

bool requireCanonicalInstanceAttributes(const VertexInputDescription& description) {
    bool ok = true;
    const std::uint32_t model = offsetof(InstanceData, model);
    ok &= requireAttribute(description, 5, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT, model + 0U,
                           "instance model column 0 mismatch");
    ok &= requireAttribute(description, 6, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT, model + 16U,
                           "instance model column 1 mismatch");
    ok &= requireAttribute(description, 7, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT, model + 32U,
                           "instance model column 2 mismatch");
    ok &= requireAttribute(description, 8, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT, model + 48U,
                           "instance model column 3 mismatch");
    ok &= requireAttribute(description, 9, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(InstanceData, baseColorTint), "instance tint mismatch");
    ok &= requireAttribute(description, 10, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(InstanceData, pbrOverride), "instance PBR mismatch");
    return ok;
}

}  // namespace

int main() {
    static_assert(sizeof(Vertex) == 96);
    static_assert(sizeof(InstanceData) == 112);
    static_assert(sizeof(CompactInstanceData) == 64);
    static_assert(sizeof(mgfx::scene::Vertex) == sizeof(Vertex));

    bool ok = true;
    ok &= require(sizeof(Vertex) == 96 && sizeof(InstanceData) == 112 &&
                      sizeof(CompactInstanceData) == 64,
                  "canonical record strides changed");
    ok &= require(offsetof(mgfx::scene::Vertex, position) == offsetof(Vertex, position) &&
                      offsetof(mgfx::scene::Vertex, normal) == offsetof(Vertex, normal) &&
                      offsetof(mgfx::scene::Vertex, uv) == offsetof(Vertex, uv) &&
                      offsetof(mgfx::scene::Vertex, color) == offsetof(Vertex, color) &&
                      offsetof(mgfx::scene::Vertex, tangent) == offsetof(Vertex, tangent) &&
                      offsetof(mgfx::scene::Vertex, joints) == offsetof(Vertex, joints) &&
                      offsetof(mgfx::scene::Vertex, weights) == offsetof(Vertex, weights),
                  "scene and Vulkan vertex records diverged");

    const VertexInputDescription canonical = mgfx::vk::vertexInputDescription();
    ok &= require(canonical.bindings.size() == 2 && canonical.attributes.size() == 13,
                  "canonical input shape mismatch");
    ok &= requireBinding(canonical, 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX,
                         "canonical vertex binding mismatch");
    ok &= requireBinding(canonical, mgfx::vk::kInstanceBinding, sizeof(InstanceData),
                         VK_VERTEX_INPUT_RATE_INSTANCE, "canonical instance binding mismatch");
    ok &= requireCanonicalVertexAttributes(canonical);
    ok &= requireCanonicalInstanceAttributes(canonical);

    // Room01s3's analytic guide shader uses the dedicated opaque-unlit
    // layout: COLOR_0 is a flat parameter block, not interpolated color.
    // Check the narrowed input against the same CPU records as the full path.
    const VertexInputDescription unlit = mgfx::vk::opaqueUnlitVertexInputDescription();
    ok &= require(unlit.bindings.size() == 2 && unlit.attributes.size() == 8,
                  "opaque unlit input shape mismatch");
    ok &= requireBinding(unlit, 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX,
                         "opaque unlit vertex binding mismatch");
    ok &= requireBinding(unlit, mgfx::vk::kInstanceBinding, sizeof(InstanceData),
                         VK_VERTEX_INPUT_RATE_INSTANCE, "opaque unlit instance binding mismatch");
    ok &= requireAttribute(unlit, 0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                           offsetof(Vertex, position), "opaque unlit position mismatch");
    ok &= requireAttribute(unlit, 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(Vertex, color), "opaque unlit guide parameter mismatch");
    ok &= requireCanonicalInstanceAttributes(unlit);
    for (std::uint32_t unused : {1u, 2u, 4u, 11u, 12u}) {
        ok &= require(attributeAt(unlit, unused) == nullptr,
                      "opaque unlit input exposed an unused vertex attribute");
    }

    const VertexInputDescription compact = mgfx::vk::compactVertexInputDescription();
    ok &= require(compact.bindings.size() == 2 && compact.attributes.size() == 11,
                  "compact input shape mismatch");
    ok &= requireBinding(compact, 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX,
                         "compact vertex binding mismatch");
    ok &= requireBinding(compact, mgfx::vk::kInstanceBinding, sizeof(CompactInstanceData),
                         VK_VERTEX_INPUT_RATE_INSTANCE, "compact instance binding mismatch");
    ok &= requireCanonicalVertexAttributes(compact);
    ok &= requireAttribute(compact, 5, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(CompactInstanceData, posRadius), "compact position/radius mismatch");
    ok &= requireAttribute(compact, 6, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(CompactInstanceData, baseColorTint), "compact tint mismatch");
    ok &= requireAttribute(compact, 7, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(CompactInstanceData, pbrOverride), "compact PBR mismatch");
    ok &= requireAttribute(compact, 8, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(CompactInstanceData, velocity), "compact velocity mismatch");
    ok &= require(attributeAt(compact, 9) == nullptr && attributeAt(compact, 10) == nullptr,
                  "compact input exposed canonical-only instance attributes");

    const VertexInputDescription shadowOpaque = mgfx::vk::shadowOpaqueVertexInputDescription();
    const VertexInputDescription shadowMasked = mgfx::vk::shadowVertexInputDescription();
    ok &= require(shadowOpaque.attributes.size() == 8 && shadowMasked.attributes.size() == 11,
                  "shadow input shapes mismatch");
    ok &= requireBinding(shadowOpaque, 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX,
                         "opaque shadow vertex binding mismatch");
    ok &= requireBinding(shadowOpaque, mgfx::vk::kInstanceBinding, sizeof(InstanceData),
                         VK_VERTEX_INPUT_RATE_INSTANCE, "opaque shadow instance binding mismatch");
    ok &= requireAttribute(shadowOpaque, 0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                           offsetof(Vertex, position), "opaque shadow position mismatch");
    ok &= requireAttribute(shadowOpaque, 5, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(InstanceData, model),
                           "opaque shadow model mismatch");
    ok &= requireAttribute(shadowMasked, 2, 0, VK_FORMAT_R32G32_SFLOAT,
                           offsetof(Vertex, uv), "masked shadow UV mismatch");
    ok &= requireAttribute(shadowMasked, 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(Vertex, color), "masked shadow colour mismatch");
    ok &= requireAttribute(shadowMasked, 9, mgfx::vk::kInstanceBinding,
                           VK_FORMAT_R32G32B32A32_SFLOAT,
                           offsetof(InstanceData, baseColorTint), "masked shadow tint mismatch");

    // The ABI ends at the shader boundary. The same location/type contract
    // must hold for the distinct canonical and compact SPIR-V source paths;
    // otherwise a valid CPU record can still become undefined shader input.
    const std::string canonicalShader = read("mGFX/shaders/mesh.vert");
    const std::string compactShader = read("mGFX/shaders/mesh_compact.vert");
    const std::string meshPass = read("mGFX/src/MeshPass.cpp");
    ok &= require(!canonicalShader.empty() && !compactShader.empty() && !meshPass.empty(),
                  "vertex ABI source files must be readable from repo root");
    const ShaderInputExpectation canonicalShaderInputs[] = {
        {0, "vec3", "inPosition"}, {1, "vec3", "inNormal"},
        {2, "vec2", "inUV"}, {3, "vec4", "inColor"},
        {4, "vec4", "inTangent"}, {5, "vec4", "inInstModel0"},
        {6, "vec4", "inInstModel1"}, {7, "vec4", "inInstModel2"},
        {8, "vec4", "inInstModel3"}, {9, "vec4", "inInstBaseColorTint"},
        {10, "vec4", "inInstPbrOverride"}, {11, "uvec4", "inJoints"},
        {12, "vec4", "inWeights"},
    };
    const ShaderInputExpectation compactShaderInputs[] = {
        {0, "vec3", "inPosition"}, {1, "vec3", "inNormal"},
        {2, "vec2", "inUV"}, {3, "vec4", "inColor"},
        {4, "vec4", "inTangent"}, {5, "vec4", "inInstPosRadius"},
        {6, "vec4", "inInstBaseColorTint"}, {7, "vec4", "inInstPbrOverride"},
        {8, "vec4", "inInstVelocity"}, {11, "uvec4", "inJoints"},
        {12, "vec4", "inWeights"},
    };
    ok &= requireShaderInputs(canonicalShader, canonicalShaderInputs,
                              std::size(canonicalShaderInputs), "canonical");
    ok &= requireShaderInputs(compactShader, compactShaderInputs,
                              std::size(compactShaderInputs), "compact");
    ok &= require(!shaderDeclaresInputAt(compactShader, 9) &&
                      !shaderDeclaresInputAt(compactShader, 10),
                  "compact shader declared canonical-only instance inputs");
    ok &= require(meshPass.find("? vk::shaderVariantPath(\"shaders/mesh_compact.vert\"") !=
                      std::string::npos &&
                      meshPass.find("isCompact ? vk::compactVertexInputDescription()") !=
                      std::string::npos,
                  "MeshPass must pair compact shader and compact vertex input");

    if (!ok) return 1;
    std::cout << "vertex input layout contract: OK\n";
    return 0;
}
