#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

#include "mgfx/FrameRenderTypes.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"

namespace mgfx::core { class TaskGraph; }
namespace mgfx::vk { class AsyncUploader; class Context; }

namespace mgfx::scene_adopt {

class AdoptionJobWindow;
struct DomainArrayCoalescingPlan;

inline constexpr VkPipelineStageFlags2 kMeshConsumerStage =
    VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
inline constexpr VkAccessFlags2 kMeshConsumerAccess =
    VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
inline constexpr VkAccessFlags2 kInstanceConsumerAccess =
    VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;

// Both stages use the same bounded job owner as texture preparation. Call from
// the adoption owner thread, not a worker of the pool being waited on.
void prepareCandidateMeshes(
    const scene::Scene& source,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    bool allowRigid32Vertices = false,
    std::vector<BufferAcquire>* bufferAcquires = nullptr);

void buildObjectsAndStaticBatches(
    const scene::Scene& source,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    bool refractionEnabled,
    std::uint32_t maxCullingDrawsPerFrame,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    bool allowAffine64Instances = false,
    const DomainArrayCoalescingPlan* domainArrayPlan = nullptr,
    std::vector<BufferAcquire>* bufferAcquires = nullptr);

} // namespace mgfx::scene_adopt
