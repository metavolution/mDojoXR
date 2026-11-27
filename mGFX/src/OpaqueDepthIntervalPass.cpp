#include "OpaqueDepthIntervalPass.h"

#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"

#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mgfx {
namespace {
constexpr std::uint32_t kGroupSize = 8;
std::uint32_t groups(std::uint32_t pixels) noexcept {
    return pixels / kGroupSize + (pixels % kGroupSize != 0);
}
bool same(const OpaqueDepthIntervalPass::Input& a, const OpaqueDepthIntervalPass::Input& b) noexcept {
    return a.rasterImage == b.rasterImage && a.rasterView == b.rasterView &&
        a.intervalImage == b.intervalImage && a.intervalView == b.intervalView &&
        a.extent.width == b.extent.width && a.extent.height == b.extent.height &&
        a.generation == b.generation;
}
}

OpaqueDepthIntervalPass::OpaqueDepthIntervalPass(vk::Context& context, std::uint32_t framesInFlight)
    : context_(&context), framesInFlight_(framesInFlight) {
    const auto count64 = std::uint64_t{framesInFlight} * PresentationResourceKey::kMaxViews;
    const auto& limits = context.device().properties().limits;
    if (!framesInFlight || count64 > std::numeric_limits<std::uint32_t>::max() ||
        limits.maxComputeWorkGroupSize[0] < kGroupSize || limits.maxComputeWorkGroupSize[1] < kGroupSize ||
        limits.maxComputeWorkGroupInvocations < kGroupSize * kGroupSize)
        throw std::invalid_argument("OpaqueDepthIntervalPass: unsupported descriptor or workgroup capacity");
    const auto count = static_cast<std::uint32_t>(count64);
    const auto device = context.device().logical();
    try {
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = VK_FILTER_NEAREST;
        samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &sampler_));
        setLayout_ = vk::DescriptorSetLayoutBuilder()
            .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT)
            .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(device);
        const std::array<VkDescriptorPoolSize, 2> sizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count}}};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = count;
        poolInfo.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
        poolInfo.pPoolSizes = sizes.data();
        VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool_));
        sets_.resize(count);
        bindings_.resize(count);
        std::vector<VkDescriptorSetLayout> layouts(count, setLayout_);
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = pool_;
        alloc.descriptorSetCount = count;
        alloc.pSetLayouts = layouts.data();
        VK_CHECK(vkAllocateDescriptorSets(device, &alloc, sets_.data()));
        vk::Pipeline::ComputeCreateInfo pipelineInfo{};
        pipelineInfo.computeShaderPath = "shaders/opaque_depth_interval.comp.spv";
        pipelineInfo.pushConstantSize = 0;
        pipelineInfo.setLayouts = {setLayout_};
        pipeline_ = std::make_unique<vk::Pipeline>(context, pipelineInfo);
        CommittedShaderArtifacts artifacts;
        artifacts.paths.push_back(pipelineInfo.computeShaderPath);
        artifacts.pipelineCount = 1;
        shaderArtifacts_ = std::move(artifacts);
    } catch (...) { cleanup(); throw; }
}

OpaqueDepthIntervalPass::~OpaqueDepthIntervalPass() { cleanup(); }
CommittedShaderArtifacts OpaqueDepthIntervalPass::shaderArtifacts() const {
    return shaderArtifacts_;
}

void OpaqueDepthIntervalPass::cleanup() noexcept {
    shaderArtifacts_.pipelineCount = 0;
    shaderArtifacts_.paths.clear();
    if (!context_) return;
    const auto device = context_->device().logical();
    pipeline_.reset();
    if (pool_) vkDestroyDescriptorPool(device, pool_, nullptr);
    if (setLayout_) vkDestroyDescriptorSetLayout(device, setLayout_, nullptr);
    if (sampler_) vkDestroySampler(device, sampler_, nullptr);
    pool_ = VK_NULL_HANDLE; setLayout_ = VK_NULL_HANDLE; sampler_ = VK_NULL_HANDLE;
}

void OpaqueDepthIntervalPass::beginFrame(std::uint32_t frameSlot) {
    const auto first = PresentationResourceKey{frameSlot, 0}.index(framesInFlight_);
    for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view)
        bindings_.at(first + view).prepared = false;
}

void OpaqueDepthIntervalPass::validateDispatch(PresentationResourceKey key, const Input& input) const {
    const auto index = key.index(framesInFlight_);
    const auto& limits = context_->device().properties().limits;
    if (bindings_.at(index).prepared) throw std::logic_error("OpaqueDepthIntervalPass: view already sealed");
    if (!pipeline_ || !input.rasterImage || !input.rasterView || !input.intervalImage || !input.intervalView ||
        input.rasterImage == input.intervalImage || input.rasterView == input.intervalView || !input.generation ||
        !input.extent.width || !input.extent.height || input.extent.width > limits.maxImageDimension2D ||
        input.extent.height > limits.maxImageDimension2D || groups(input.extent.width) > limits.maxComputeWorkGroupCount[0] ||
        groups(input.extent.height) > limits.maxComputeWorkGroupCount[1])
        throw std::invalid_argument("OpaqueDepthIntervalPass: invalid generation-qualified images or extent");
}

void OpaqueDepthIntervalPass::prepareDispatch(PresentationResourceKey key, const Input& input) {
    validateDispatch(key, input);
    const auto index = key.index(framesInFlight_);
    auto& binding = bindings_.at(index);
    if (!same(binding.input, input)) {
        const VkDescriptorImageInfo source{sampler_, input.rasterView, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
        const VkDescriptorImageInfo destination{VK_NULL_HANDLE, input.intervalView, VK_IMAGE_LAYOUT_GENERAL};
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (auto& write : writes) { write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; write.dstSet = sets_.at(index); write.descriptorCount = 1; }
        writes[0].dstBinding = 0; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[0].pImageInfo = &source;
        writes[1].dstBinding = 1; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[1].pImageInfo = &destination;
        vkUpdateDescriptorSets(context_->device().logical(), static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        binding.input = input;
    }
    binding.prepared = true;
}

void OpaqueDepthIntervalPass::execute(VkCommandBuffer cmd, PresentationResourceKey key) const {
    const auto index = key.index(framesInFlight_);
    const auto& binding = bindings_.at(index);
    if (!binding.prepared) throw std::logic_error("OpaqueDepthIntervalPass: view not sealed");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_->handle());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_->layout(), 0, 1, &sets_.at(index), 0, nullptr);
    vkCmdDispatch(cmd, groups(binding.input.extent.width), groups(binding.input.extent.height), 1);
}
} // namespace mgfx
