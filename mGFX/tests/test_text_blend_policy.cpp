#include <vulkan/vulkan.h>
#include "../include/mgfx/CommittedShaderArtifacts.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <vector>

namespace mgfx {
namespace pbr { struct TextPushConstantBlock { float gammaPow = 1.0f; std::uint32_t activeViewMask = 0xFFFFFFFFu; }; }
namespace vk {
struct Context {};
struct Pipeline {
    enum class BlendMode { Opaque, StraightAlphaOver, PremultipliedAlphaOver, Additive, AdditiveWithCoverage };
    struct CreateInfo {
        const char* vertexShaderPath = nullptr;
        const char* fragmentShaderPath = nullptr;
        VkFormat colorFormat = VK_FORMAT_UNDEFINED, depthFormat = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        bool fragmentDensityMapAttachment = false, depthTest = false, depthWrite = false;
        std::uint32_t viewMask = 0;
        VkCullModeFlags cullMode = 0;
        VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        BlendMode blendMode = BlendMode::Opaque;
        bool alphaBlend = false, additiveBlend = false, accumulateAlphaCoverage = false;
        int vertexInput = 0;
        std::size_t pushConstantSize = 0;
        VkShaderStageFlags pushConstantStages = 0;
        std::vector<VkDescriptorSetLayout> setLayouts;
    };
    CreateInfo info;
    Pipeline(Context&, const CreateInfo& value) : info(value) {}
};
int textVertexInputDescription() { return 0; }
VkPipelineColorBlendAttachmentState blendState(const Pipeline::CreateInfo& info) {
    using BlendMode = Pipeline::BlendMode;
#include "pipeline_blend.inc"
}
}
struct TextPass {
    vk::Context context, *m_ctx = &context;
    VkDescriptorSetLayout m_textSetLayout = VK_NULL_HANDLE;
    struct { VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT; bool fragmentDensityMap = false; std::uint32_t viewMask = 0; } m_cfg;
    std::unique_ptr<vk::Pipeline> createPipeline(VkFormat, VkFormat, CommittedShaderArtifacts* = nullptr) const;
};
#include "text_pipeline.inc"
}

int main() {
    try {
        mgfx::TextPass pass;
        for (auto samples : {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_4_BIT}) {
            pass.m_cfg.sampleCount = samples;
            const auto pipeline = pass.createPipeline(VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_UNDEFINED);
            const auto blend = mgfx::vk::blendState(pipeline->info);
            if (!blend.blendEnable || blend.srcColorBlendFactor != VK_BLEND_FACTOR_SRC_ALPHA ||
                blend.dstColorBlendFactor != VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ||
                blend.srcAlphaBlendFactor != VK_BLEND_FACTOR_ONE ||
                blend.dstAlphaBlendFactor != VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ||
                blend.colorBlendOp != VK_BLEND_OP_ADD || blend.alphaBlendOp != VK_BLEND_OP_ADD)
                throw std::runtime_error("text must blend straight alpha over destination coverage");
            for (float sourceAlpha : {0.0f, 0.25f, 0.5f, 1.0f}) {
                const float result = sourceAlpha + 1.0f * (1.0f - sourceAlpha);
                if (std::abs(result - 1.0f) > 0.00001f)
                    throw std::runtime_error("opaque scene acquired transparent text pixels");
            }
        }
        std::puts("text blend policy preserves opaque capture alpha");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
