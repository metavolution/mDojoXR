#include "mgfx/RenderBufferView.h"

#include "mgfx/Engine.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"
#include "vk/RenderGraph.h"

#include <string>

namespace mgfx {

VkDeviceSize RenderBufferView::elementSize(RenderBufferRole role) noexcept {
    switch (role) {
    case RenderBufferRole::Instances: return sizeof(vk::InstanceData);
    case RenderBufferRole::CompactInstances: return sizeof(vk::CompactInstanceData);
    case RenderBufferRole::Vertices: return sizeof(vk::Vertex);
    case RenderBufferRole::WaterVertices: return sizeof(vk::WaterVertex);
    case RenderBufferRole::IndexBuffer: return sizeof(std::uint32_t);
    case RenderBufferRole::DrawIndirect: return sizeof(VkDrawIndirectCommand);
    case RenderBufferRole::DrawIndexedIndirect: return sizeof(VkDrawIndexedIndirectCommand);
    default: return 0U;
    }
}

VkDeviceSize RenderBufferView::elementCount() const noexcept {
    const auto stride = elementSize(role_);
    return stride ? bytes_ / stride : 0U;
}

bool RenderBufferView::validFor(Engine& engine) const noexcept {
    const auto stride = elementSize(role_);
    return owner_ && engine_ == &engine && buffer_ != VK_NULL_HANDLE
        && device_ == engine.context().device().logical()
        && engine.frameLoop().frameActive() && attempt_ != 0U
        && engine.activeFrameAttempt() == attempt_ && engine.activeFrameIndex() == frameSlot_
        && generation_ != 0U && liveGeneration_ && *liveGeneration_ == generation_
        && stride != 0U && bytes_ != 0U && bytes_ % stride == 0U
        && liveBytes_ && *liveBytes_ >= bytes_ && !resourceName_.empty()
        && readAttempt_ && readStage_ && readAccess_;
}

bool RenderBufferView::retainAndDeclare(Engine& engine) const {
    if (!validFor(engine) || !engine.retainFramePayloadResources(owner_, retainedBytes_)) return false;
    const bool indirect = role_ == RenderBufferRole::DrawIndirect
        || role_ == RenderBufferRole::DrawIndexedIndirect;
    const bool index = role_ == RenderBufferRole::IndexBuffer;
    const auto stage = index ? VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT : indirect ? VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT
        : VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    const auto access = index ? VK_ACCESS_2_INDEX_READ_BIT : indirect ? VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT
        : VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    // Cache propagation may already have published the same consumer boundary.
    // Share its admission facts rather than adding another empty graph pass.
    if (*readAttempt_ == attempt_ && *readStage_ == stage && *readAccess_ == access) return true;

    // [EDUCATIONAL NOTE: One physical identity]
    // Declare the complete selected graph range, even when one draw uses a
    // smaller LOD band. Registering overlapping subviews under different names
    // would split one physical hazard into unrelated synchronization records.
    // Use the same conservative entry state as the cache's upload and compute
    // producers; the pass below declares the actual view read.
    engine.deferGraphPass([view = *this, stage, access](vk::RenderGraph& graph) {
        const auto resource = graph.registerBuffer(view.resourceName_, view.buffer_,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, 0U}, 0U, view.bytes_);
        graph.addPass(std::string(view.resourceName_) + ".ViewReady."
                + std::to_string(static_cast<std::uint8_t>(view.role_)))
            .readBuffer(resource, stage, access)
            .execute([](VkCommandBuffer) {}).build();
    });
    *readAttempt_ = attempt_;
    *readStage_ = stage;
    *readAccess_ = access;
    return true;
}
} // namespace mgfx
