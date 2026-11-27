#include "AdoptionTransaction.h"

#include <bit>
#include <exception>
#include <stdexcept>
#include <utility>

#include "StaticBatchZoner.h"
#include "AdoptionJobWindow.h"
#include "mgfx/TransferAcquireQueue.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Mesh.h"

namespace mgfx::scene_adopt {

UploadQuiescenceGuard::~UploadQuiescenceGuard() noexcept {
    if (m_state == State::Retired) return;
    if (m_state == State::Retiring) std::terminate();
    try {
        m_tasks->waitAll();
        retireAfterWorkers();
    } catch (...) {
        if (m_state != State::Retired) std::terminate();
    }
}

void UploadQuiescenceGuard::retireAfterWorkers() {
    if (m_state != State::Preparing)
        throw std::logic_error("Scene uploads can only be retired once");
    m_state = State::Retiring;
    try {
        m_uploader->flushAndWait();
    } catch (const vk::VulkanError& error) {
        if (error.result() == VK_ERROR_DEVICE_LOST) m_state = State::Retired;
        throw;
    }
    m_state = State::Retired;
}

void quiesceAndDrainUploads(
    core::TaskGraph& taskGraph,
    UploadQuiescenceGuard& uploadGuard,
    scene::EmbeddedSceneSourcesGuard& embeddedSourcesGuard,
    AdoptionJobWindow& uploadJobs) {
    taskGraph.waitAll();
    embeddedSourcesGuard.release();

    // Include failures from slots already reclaimed during caller backpressure.
    uploadJobs.drain();

    uploadGuard.retireAfterWorkers();
    if (const auto workerFailure = uploadJobs.failure()) {
        std::rethrow_exception(workerFailure);
    }
}

CandidateQueueAcquires buildCrossQueueAcquires(
    const scene::Scene& source,
    const vk::Context& ctx,
    const std::vector<std::uint8_t>& textureUploaded,
    const scene::SceneHandle& handle,
    std::vector<BufferAcquire> bufferAcquires) {
    (void)source;
    CandidateQueueAcquires acquires{};
    const auto& queueFamilies = ctx.device().queueFamilies();
    if (queueFamilies.transfer == queueFamilies.graphics) {
        return acquires;
    }

    acquires.images.reserve(handle.textures->size());

    for (std::size_t i = 0; i < handle.textures->size(); ++i) {
        if (!textureUploaded[i]) continue;
        const auto& image = (*handle.textures)[i];
        if (!image) continue;
        acquires.images.push_back({
            image, kTextureConsumerStage, kTextureConsumerAccess});
    }
    acquires.buffers = std::move(bufferAcquires);
    return acquires;
}

void commitSkinningAndTransferAcquires(
    const scene::Scene& source,
    scene::JointMatrixArena* jointArena,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    const std::vector<std::string>& textureCacheKeys,
    const std::vector<std::uint8_t>& textureUploaded,
    CandidateQueueAcquires&& acquires,
    TransferAcquireQueue& transferAcquires,
    scene::SceneHandle& handle) {
    scene::JointPaletteLease candidateJointPalette;
    if (!source.jointMatrices.empty()) {
        candidateJointPalette = jointArena->allocate(source.jointMatrices);
    }

    TextureCachePublicationGuard textureCachePublication(sceneTextureCache);
    for (std::size_t i = 0; i < textureCacheKeys.size(); ++i) {
        if (!textureUploaded[i] || textureCacheKeys[i].empty()) continue;
        if ((*handle.textures)[i] && (*handle.textures)[i]->isArrayLayerView()) continue;
        textureCachePublication.publish(textureCacheKeys[i], (*handle.textures)[i]);
    }

    transferAcquires.publish(
        std::move(acquires.images),
        std::move(acquires.buffers));
    textureCachePublication.dismiss();

    if (candidateJointPalette) {
        handle.jointOffset = candidateJointPalette.offset();
        handle.numJoints = candidateJointPalette.count();
        handle.jointPalette = std::move(candidateJointPalette);

        for (auto& obj : handle.objects) {
            if (!obj.hasSkinning) continue;
            for (auto& inst : obj.instances) {
                const std::uint32_t localOff =
                    std::bit_cast<std::uint32_t>(inst.pbrOverride.z);
                inst.pbrOverride.z = std::bit_cast<float>(localOff + handle.jointOffset);
            }
        }
    }
}

} // namespace mgfx::scene_adopt
