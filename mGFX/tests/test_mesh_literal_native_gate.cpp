// Real Pipeline shader reads and pre-native validation, with Vulkan doubles.
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {
unsigned shaderModules = 0, graphicsPipelines = 0;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}
namespace mgfx::vk {
VertexInputDescription vertexInputDescription() { return {}; }
[[noreturn]] void throwVk(const char*, VkResult result, const char*, int) {
    throw VulkanError("fixture Vulkan failure", result);
}
}
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo*,
    const VkAllocationCallbacks*, VkPipelineLayout* out) {
    *out = reinterpret_cast<VkPipelineLayout>(1); return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(VkDevice, const VkShaderModuleCreateInfo*,
    const VkAllocationCallbacks*, VkShaderModule* out) {
    *out = reinterpret_cast<VkShaderModule>(static_cast<std::uintptr_t>(++shaderModules)); return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, std::uint32_t,
    const VkGraphicsPipelineCreateInfo*, const VkAllocationCallbacks*, VkPipeline* out) {
    *out = reinterpret_cast<VkPipeline>(static_cast<std::uintptr_t>(++graphicsPipelines)); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice, VkPipeline, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyShaderModule(VkDevice, VkShaderModule, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) {}
}

int main(int argc, char** argv) {
    if (argc != 6) throw std::runtime_error("expected scratch directory and vertex/base/edit/alpha SPIR-V paths");
    namespace fs = std::filesystem;
    const fs::path scratch = argv[1];
    fs::create_directories(scratch / "shaders");
    const auto vertex = scratch / "shaders/mesh.vert.spv";
    const auto fragment = scratch / "shaders/mesh.frag.spv";
    const auto replace = [](const fs::path& from, const fs::path& to) {
        fs::copy_file(from, to, fs::copy_options::overwrite_existing);
    };
    replace(argv[2], vertex); replace(argv[3], fragment);
    mgfx::vk::Context context;
    context.shaderDirectory = scratch;
    mgfx::vk::Pipeline::CreateInfo info;
    info.vertexShaderPath = "shaders/mesh.vert.spv";
    info.fragmentShaderPath = "shaders/mesh.frag.spv";
    info.retainShaderContentIdentity = true;
    info.retainShaderWords = true;
    mgfx::vk::Pipeline original(context, info);
    check(original.hasAuthoringBaseline() && shaderModules == 2, "native baseline was not retained");
    const auto originalIdentity = original.shaderContentIdentity();
    info.authoringBaseline = &original;
    replace(argv[4], fragment);
    const auto inspected = original.inspectLiteralReload(info.vertexShaderPath, info.fragmentShaderPath,
                                                         mgfx::vk::kShaderInspectionMaxBytes);
    check(shaderModules == 2 && graphicsPipelines == 1 && inspected.valid() &&
          inspected.vertex.sha256 == originalIdentity.vertex.sha256 &&
          inspected.fragment.sha256 != originalIdentity.fragment.sha256,
          "CPU preflight did not inspect the compatible edit without native calls");
    info.expectedShaderContentIdentity = inspected;
    mgfx::vk::Pipeline edited(context, info);
    check(shaderModules == 4 && graphicsPipelines == 2 &&
          edited.shaderContentIdentity().fragment.sha256 != originalIdentity.fragment.sha256,
          "compatible coefficient edit did not reach native construction");
    const auto reject = [&](const char* reason) {
        const auto before = shaderModules;
        bool refused = false;
        try { mgfx::vk::Pipeline invalid(context, info); }
        catch (const std::runtime_error&) { refused = true; }
        // Vertex is accepted; the invalid fragment must never reach Vulkan.
        check(refused && shaderModules == before + 1U, reason);
        check(original.shaderContentIdentity().fragment.sha256 == originalIdentity.fragment.sha256,
              "rejected candidate modified original identity");
    };
    // Inspect alpha variant, then prove structurally incompatible input is refused.
    replace(argv[5], fragment);
    const auto refuseInspection = [&](const std::string& vertexPath, std::uint64_t limit) {
        bool refused = false;
        try { (void)original.inspectLiteralReload(vertexPath, info.fragmentShaderPath, limit); }
        catch (const std::runtime_error&) { refused = true; }
        check(refused && shaderModules == 4 && graphicsPipelines == 2 &&
              original.shaderContentIdentity().fragment.sha256 == originalIdentity.fragment.sha256,
              "preflight admitted invalid input or mutated the accepted pipeline");
    };
    refuseInspection(info.vertexShaderPath, mgfx::vk::kShaderInspectionMaxBytes);
    refuseInspection(info.vertexShaderPath, 4);
    refuseInspection(info.fragmentShaderPath, mgfx::vk::kShaderInspectionMaxBytes);
    const auto changedVertex = scratch / "shaders/other.vert.spv";
    replace(argv[2], changedVertex);
    {
        std::fstream file(changedVertex, std::ios::in | std::ios::out | std::ios::binary);
        std::uint32_t generator = 0;
        file.seekg(2 * sizeof(generator));
        file.read(reinterpret_cast<char*>(&generator), sizeof(generator));
        generator ^= 1U;
        file.seekp(2 * sizeof(generator));
        file.write(reinterpret_cast<const char*>(&generator), sizeof(generator));
        check(static_cast<bool>(file), "could not prepare changed vertex fixture");
    }
    refuseInspection("shaders/other.vert.spv", mgfx::vk::kShaderInspectionMaxBytes);
    info.expectedShaderContentIdentity.fragment = mgfx::vk::inspectShaderFile(fragment.string(), VK_SHADER_STAGE_FRAGMENT_BIT);
    reject("incompatible alpha shader reached native module creation");
    // Preflight the baseline, then replace its bytes before actual native read.
    replace(argv[3], fragment);
    info.expectedShaderContentIdentity.fragment = mgfx::vk::inspectShaderFile(fragment.string(), VK_SHADER_STAGE_FRAGMENT_BIT);
    replace(argv[4], fragment);
    reject("changed-after-preflight shader reached native module creation");

    info.authoringBaseline = nullptr;
    info.expectedShaderContentIdentity = {};
    info.retainShaderContentIdentity = false;
    info.retainShaderWords = false;
    mgfx::vk::Pipeline withoutBaseline(context, info);
    const auto nativeBefore = shaderModules;
    bool missingBaselineRejected = false;
    try { (void)withoutBaseline.inspectLiteralReload(info.vertexShaderPath, info.fragmentShaderPath,
                                                     mgfx::vk::kShaderInspectionMaxBytes); }
    catch (const std::runtime_error&) { missingBaselineRejected = true; }
    check(missingBaselineRejected && shaderModules == nativeBefore,
          "inspection accepted a pipeline without retained baseline words");
}
