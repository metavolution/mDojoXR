#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"

#include <memory>
#include <vector>

namespace mgfx {

class SkinningPass {
public:
    struct DispatchContext {
        std::uint32_t vertexCount;
        std::uint32_t jointOffset;
        std::uint32_t inVertexOffset;
        std::uint32_t outVertexOffset;
        VkBuffer      jointBuffer;
        VkBuffer      inVertexBuffer;
        VkBuffer      outVertexBuffer;
    };

    explicit SkinningPass(vk::Context* ctx);
    ~SkinningPass();

    void prepare(std::uint32_t framesInFlight);
    void cleanup();

    // Dynamically updates descriptors and executes the skinning dispatch
    void resetPerFrame(std::uint32_t frameIndex);
    void execute(VkCommandBuffer cmd, const DispatchContext& ctx);

private:
    vk::Context* m_ctx = nullptr;
    std::vector<std::unique_ptr<vk::DescriptorAllocator>> m_frameAllocators;
    std::vector<std::uint32_t> m_allocatedSetsPerFrame;
    std::uint32_t m_currentFrame = 0;

    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    std::unique_ptr<vk::Pipeline> m_pipeline;

    std::vector<VkDescriptorSet> m_descSets;
    std::uint32_t m_currentSetIndex = 0;
};

} // namespace mgfx
