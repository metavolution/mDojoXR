#pragma once

#include "mgfx/Engine.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/SceneTargetLifecycle.h"
#include "mgfx/vk/Descriptor.h"
#include "MeshPass.h"
#include "PlanarReflectionPass.h"

namespace mgfx::test {

// The runner supplies unmodified construction statements from Engine.
// Only transport/view suppliers are doubles; Config and pass owners
// are real. This does not instantiate or qualify the complete Engine lifecycle.
struct RecordingPolicyOwnerFixture {
    struct View { VkDescriptorSetLayout layout() const { return reinterpret_cast<VkDescriptorSetLayout>(1); } } view;
    struct Loop {
        PresentationSurfaceState surface{1, {128, 96}, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_D32_SFLOAT};
        PresentationSurfaceState presentationSurfaceState() const { return surface; }
    } loop;
    Engine::Config m_cfg{};
    vk::Context* m_ctx;
    vk::DescriptorAllocator* m_descAlloc;
    View* m_viewOrchestrator = &view;
    Loop* m_loop = &loop;
    SceneTargetLifecycle m_sceneTargets{};
    struct { VkDescriptorSetLayout handle = reinterpret_cast<VkDescriptorSetLayout>(2); } m_materialSetLayout;
    VkDescriptorSetLayout m_digitalPanelSetLayout = VK_NULL_HANDLE;
    PresentationPathPlan m_presentationPathPlan{};
    PresentationAttachmentPlan m_presentationAttachmentPlan{};
    std::unique_ptr<MeshPass> m_meshPass;
    std::unique_ptr<PlanarReflectionPass> m_planarReflectionPass;

    RecordingPolicyOwnerFixture(vk::Context& context, vk::DescriptorAllocator& descriptors)
        : m_ctx(&context), m_descAlloc(&descriptors) {}
    void validateRecordingPolicy() const;
    void ensurePlanarReflectionPass(VkDescriptorSetLayout viewLayout);
    void constructMain();
    void constructEager();
    void constructLazy();
};

} // namespace mgfx::test
