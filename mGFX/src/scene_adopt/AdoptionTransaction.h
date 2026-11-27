#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "TextureAdoptionPlan.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"

// Services are borrowed here; their complete definitions stay with the implementation.
namespace mgfx { class TransferAcquireQueue; }
namespace mgfx::core { class TaskGraph; }
namespace mgfx::vk { class AsyncUploader; class Context; }

namespace mgfx::scene_adopt {

class UploadQuiescenceGuard {
public:
    UploadQuiescenceGuard(core::TaskGraph& tasks, vk::AsyncUploader& uploader) noexcept
        : m_tasks(&tasks), m_uploader(&uploader) {}

    ~UploadQuiescenceGuard() noexcept;

    void retireAfterWorkers();

    UploadQuiescenceGuard(const UploadQuiescenceGuard&) = delete;
    UploadQuiescenceGuard& operator=(const UploadQuiescenceGuard&) = delete;

private:
    enum class State { Preparing, Retiring, Retired };
    core::TaskGraph* m_tasks = nullptr;
    vk::AsyncUploader* m_uploader = nullptr;
    State m_state = State::Preparing;
};

struct CandidateQueueAcquires {
    std::vector<ImageAcquire> images;
    std::vector<BufferAcquire> buffers;
};

void quiesceAndDrainUploads(
    core::TaskGraph& taskGraph,
    UploadQuiescenceGuard& uploadGuard,
    scene::EmbeddedSceneSourcesGuard& embeddedSourcesGuard,
    AdoptionJobWindow& uploadJobs);

[[nodiscard]] CandidateQueueAcquires buildCrossQueueAcquires(
    const scene::Scene& source,
    const vk::Context& ctx,
    const std::vector<std::uint8_t>& textureUploaded,
    const scene::SceneHandle& handle,
    std::vector<BufferAcquire> bufferAcquires);

void commitSkinningAndTransferAcquires(
    const scene::Scene& source,
    scene::JointMatrixArena* jointArena,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    const std::vector<std::string>& textureCacheKeys,
    const std::vector<std::uint8_t>& textureUploaded,
    CandidateQueueAcquires&& acquires,
    TransferAcquireQueue& transferAcquires,
    scene::SceneHandle& handle);

} // namespace mgfx::scene_adopt
