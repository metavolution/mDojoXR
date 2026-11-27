// Cold scene observation: graph registration, queue acceptance and host visibility
// are separate facts. All native staging remains bounded to one 3x3 RGBA16F probe.
#include "mgfx/Engine.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/CaptureEligibility.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "vk/RenderGraph.h"
#include <cstring>
#include <new>
#include <utility>

namespace mgfx {
bool Engine::requestSceneColorProbe() noexcept {
    if (!m_loop || m_loop->frameActive() ||
        m_loop->terminalFailure() || m_loop->retirementStarted() ||
        m_loop->presentationFault().kind != vk::FrameLoop::PresentationFaultKind::None ||
        m_sceneColorProbe.phase != SceneProbePhase::Idle || m_sceneColorProbeResult)
        return false;
    if (m_presentationPathPlan.directForward()) {
        finishSceneColorProbe(SceneColorProbeStatus::Unsupported);
        return true;
    }
    m_sceneColorProbe.phase = SceneProbePhase::Queued;
    return true;
}

bool Engine::cancelSceneColorProbe() noexcept {
    if (!m_loop || m_loop->frameActive() || m_sceneColorProbe.phase == SceneProbePhase::Idle)
        return false;
    finishSceneColorProbe(SceneColorProbeStatus::Cancelled);
    return true;
}

void Engine::finishSceneColorProbe(SceneColorProbeStatus status) noexcept {
    m_sceneColorProbe.result.status = status;
    m_sceneColorProbeResult = m_sceneColorProbe.result;
    // Recorded storage is also retained by the frame payload owner. Rejection
    // cannot destroy a buffer referenced by surviving/uncertain native work.
    m_sceneColorProbe = {};
}

void Engine::collectSceneColorProbe(std::uint64_t completedSerial) noexcept {
    if (m_sceneColorProbe.phase == SceneProbePhase::Queued &&
        (m_loop->terminalFailure() || m_loop->retirementStarted())) {
        finishSceneColorProbe(SceneColorProbeStatus::Rejected);
        return;
    }
    if (m_sceneColorProbe.phase != SceneProbePhase::Idle &&
        m_loop->presentationFault().kind == vk::FrameLoop::PresentationFaultKind::DeviceLost) {
        finishSceneColorProbe(SceneColorProbeStatus::Rejected);
        return;
    }
    if (m_sceneColorProbe.phase != SceneProbePhase::Submitted ||
        m_sceneColorProbe.result.submissionSerial > completedSerial) return;
    if (!m_sceneColorProbe.buffer || !m_sceneColorProbe.buffer->mapped()) {
        finishSceneColorProbe(SceneColorProbeStatus::Rejected);
        return;
    }
    std::memcpy(m_sceneColorProbe.result.rgba16f.data(),
                m_sceneColorProbe.buffer->mapped(), sizeof(m_sceneColorProbe.result.rgba16f));
    finishSceneColorProbe(SceneColorProbeStatus::Completed);
}

std::optional<SceneColorProbeResult> Engine::takeSceneColorProbeResult() noexcept {
    if (!m_loop || m_loop->frameActive()) return {};
    collectSceneColorProbe(m_loop->completedSubmissionSerial());
    return std::exchange(m_sceneColorProbeResult, std::nullopt);
}

void Engine::settleSceneColorProbeAttempt(std::uint64_t submittedBefore) noexcept {
    if (m_sceneColorProbe.phase == SceneProbePhase::Queued &&
        (m_loop->terminalFailure() || m_loop->retirementStarted() ||
         m_loop->presentationFault().kind == vk::FrameLoop::PresentationFaultKind::DeviceLost)) {
        finishSceneColorProbe(SceneColorProbeStatus::Rejected);
        return;
    }
    if (m_sceneColorProbe.phase != SceneProbePhase::Prepared &&
        m_sceneColorProbe.phase != SceneProbePhase::Recorded) return;
    const auto serial = m_loop->lastSubmittedSerial();
    if (m_sceneColorProbe.phase == SceneProbePhase::Recorded && serial > submittedBefore) {
        m_sceneColorProbe.result.submissionSerial = serial;
        m_sceneColorProbe.phase = SceneProbePhase::Submitted;
        if (m_loop->presentationFault().kind == vk::FrameLoop::PresentationFaultKind::DeviceLost)
            finishSceneColorProbe(SceneColorProbeStatus::Rejected);
    } else {
        finishSceneColorProbe(SceneColorProbeStatus::Rejected);
    }
}

void Engine::registerSceneColorProbePasses(vk::RenderGraph& graph, std::uint32_t hdrResource,
        VkImage image, VkExtent2D extent, VkFormat format, std::uint64_t targetGeneration) {
    // A cold, bounded pre-post diagnostic. The existing HDR allocation owns the
    // image and its transfer-source usage; frame payload leases retain staging
    // through actual completion even if later graph recording is rejected.
    if (m_sceneColorProbe.phase == SceneProbePhase::Queued) {
        auto& probe = m_sceneColorProbe;
        if (format != VK_FORMAT_R16G16B16A16_SFLOAT ||
            extent.width < 3U || extent.height < 3U ||
            probe.result.targetGeneration != targetGeneration) {
            finishSceneColorProbe(SceneColorProbeStatus::Unsupported);
        } else {
            constexpr VkDeviceSize bytes = sizeof(SceneColorProbeResult::rgba16f);
            try {
                if (!canRetainAdditionalFramePayloadResources(bytes)) {
                    finishSceneColorProbe(SceneColorProbeStatus::Rejected);
                } else {
                    auto buffer = std::make_shared<vk::Buffer>(*m_ctx, bytes,
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::BufferLocation::HostReadback);
                    if (!buffer->mapped() || !retainFramePayloadResources(buffer, bytes)) {
                        finishSceneColorProbe(SceneColorProbeStatus::Rejected);
                    } else {
                        probe.buffer = std::move(buffer);
                        probe.result.x = extent.width / 2U - 1U;
                        probe.result.y = extent.height / 2U - 1U;
                        probe.phase = SceneProbePhase::Prepared;
                    }
                }
            } catch (const vk::DeviceMemoryBudgetExceeded&) {
                finishSceneColorProbe(SceneColorProbeStatus::AllocationFailed);
            } catch (const std::bad_alloc&) {
                finishSceneColorProbe(SceneColorProbeStatus::AllocationFailed);
            } catch (const vk::VulkanError& error) {
                if (!vk::captureAllocationFailureRecoverable(error.result())) throw;
                finishSceneColorProbe(SceneColorProbeStatus::AllocationFailed);
            }
            if (probe.phase == SceneProbePhase::Prepared) {
                const auto staging = graph.registerBuffer("SceneColorProbeStaging",
                    probe.buffer->handle(), {}, 0, bytes);
                VkBufferImageCopy copy{};
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageOffset = {static_cast<std::int32_t>(probe.result.x),
                                    static_cast<std::int32_t>(probe.result.y), 0};
                copy.imageExtent = {3, 3, 1};
                graph.addPass("SceneColorProbeReadback")
                    .read(hdrResource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
                    .writeBuffer(staging, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
                    .execute([this, image, buffer=probe.buffer->handle(), copy](VkCommandBuffer cmd) {
                        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
                        m_sceneColorProbe.phase = SceneProbePhase::Recorded;
                    }).build();
                graph.addPass("SceneColorProbeHostRead")
                    .readBuffer(staging, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT)
                    .execute([](VkCommandBuffer) {}).build();
            }
        }
    }

}

} // namespace mgfx
