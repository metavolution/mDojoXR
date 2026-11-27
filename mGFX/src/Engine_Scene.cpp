// Engine::adopt coordinates validated scene facts; asset loading stays with the host.
// ScenePayloadAdmission charges the logical payload before candidate work, and
// AdoptionJobWindow bounds upload jobs and texture preparation reservations.
// TextureAdoptionPlan prepares textures; StaticBatchZoner builds mesh resources
// and retained replay; AdoptionTransaction quiesces workers and transfers before
// finalization, then prepares queue acquires and commits skinning/cache state.
// MaterialClassifier publishes materials after the texture facts are finalized.
//
// Declaration order keeps the job window and candidate GPU resources alive
// while the upload guard drains workers/transfers during rollback. Encoded
// sources can be released once their CPU readers have quiesced. SceneHandle
// owns meshes and material references; prepared textures may also be shared
// through the engine's weak cache. Adoption transfer retirement is separate
// from later graphics use.

#include "mgfx/Engine.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "scene_adopt/DomainTextureArrayPlanner.h"

#include "MeshPass.h"
#include "ShadowPass.h"
#include "scene_adopt/AdoptionTransaction.h"
#include "scene_adopt/AdoptionJobWindow.h"
#include "scene_adopt/MaterialClassifier.h"
#include "scene_adopt/StaticBatchZoner.h"
#include "scene_adopt/ScenePayloadAdmission.h"
#include "scene_adopt/TextureAdoptionPlan.h"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <utility>

namespace mgfx {

bool Engine::supportsTexturePayloadFormat(
    scene::TexturePayloadFormat format) const {
    if (!m_ctx) return false;
    return m_ctx->device().supportsTextureFormat(scene_adopt::toVkFormat(format), true);
}

scene::SceneHandle Engine::adopt(const scene::Scene& s) {
    // Establish source cleanup before validation diagnostics or candidate
    // allocation can throw. Even rejected scenes may own encoded store entries.
    scene::EmbeddedSceneSourcesGuard embeddedSourcesGuard(s);
    if (m_loop->frameActive())
        throw std::logic_error("Engine::adopt must run outside frame recording");
    // Candidates can coexist with accepted work. Unknown native use cannot
    // authorize publication merely because an older submission completed.
    using Completion = vk::FrameLoop::SubmissionCompletionPoll;
    const auto completion = m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial());
    if (completion != Completion::Complete && completion != Completion::Pending)
        throw std::runtime_error("Engine::adopt: unsafe renderer state for resource publication");
    const auto report = scene::validateScene(s);
    if (report.hasErrors()) {
        throw std::invalid_argument("Engine::adopt: invalid scene provided");
    }

    // Admit the complete logical payload before allocating native candidates
    // or starting upload workers. Pair probes with captured embedded inputs
    // so queued decoders use the same bytes without another store lookup.
    const auto textureDimension = std::min(
        m_cfg.maxTextureDimension, m_ctx->device().properties().limits.maxImageDimension2D);
    if (textureDimension == 0) {
        throw std::runtime_error("Engine::adopt: device has no supported texture dimension");
    }
    auto admission = scene_adopt::admitScenePayload(
        s, m_cfg.quality.refractionEnabled, m_cfg.maxSceneAdoptionPayloadBytes,
        {m_cfg.maxDecodedTextureBytes, textureDimension});

    // Reverse destruction order is deliberate: drain workers/transfers before
    // destroying candidate GPU resources or releasing their encoded inputs.
    scene::SceneHandle h;
    scene_adopt::AdoptionJobWindow uploadJobs(
        m_cfg.maxAdoptionJobs, m_cfg.maxConcurrentDecodedTextureBytes,
        m_cfg.maxTexturePreparationWorkspaceBytes);
    // Keep future-owned state alive through rollback's worker/transfer drain.
    scene_adopt::UploadQuiescenceGuard uploadGuard(*m_taskGraph, *m_asyncUploader);

    const bool directAutoOptimize =
        m_cfg.enableDirectForward && m_cfg.autoOptimizeDirectForwardScenes &&
        !m_cfg.meshRecipes.planarReflection && !m_cfg.meshRecipes.enabled;
    const bool preferCompactRigid = s.preferCompactRigidVertices || directAutoOptimize;
    const bool preferDomainArray = s.preferDomainArrayCoalescing || directAutoOptimize;

    const bool allowRigid32Vertices =
        preferCompactRigid &&
        m_meshPass && m_meshPass->rigid32DirectPipelinesAvailable() &&
        (!m_shadowPass || !m_shadowPass->config().shadowsEnabled ||
         m_shadowPass->rigid32ShadowPipelinesAvailable()) &&
        !m_planarReflectionPass && !m_planarReflectionPlane.has_value();
    const bool allowAffine64Instances =
        preferCompactRigid &&
        m_meshPass && m_meshPass->affine64DirectPipelinesAvailable() &&
        (!m_shadowPass || !m_shadowPass->config().shadowsEnabled ||
         m_shadowPass->affine64ShadowPipelinesAvailable()) &&
        !m_planarReflectionPass && !m_planarReflectionPlane.has_value();
    const bool allowDomainArrayCoalescing =
        allowAffine64Instances && preferDomainArray &&
        m_meshPass && m_meshPass->arrayMaterialDirectPipelinesAvailable();
    const bool allowTexturedUnlitArrayCoalescing =
        allowAffine64Instances && preferDomainArray &&
        m_meshPass && m_meshPass->texturedUnlitArrayDirectPipelinesAvailable();

    const scene_adopt::TextureAdoptionLimits texLimits{
        m_cfg.maxDecodedTextureBytes, m_cfg.maxTextureDimension,
        m_cfg.adoptNormalMeanMips};
    auto domainArrayPlan = scene_adopt::buildDomainTextureArrayPlan(
        s, *m_ctx, m_cfg.quality.tier, texLimits,
        allowDomainArrayCoalescing, allowTexturedUnlitArrayCoalescing);

    // 1. Candidate texture resources (cache lookup + async mip uploads)
    auto texState = scene_adopt::prepareAdmittedCandidateTextures(
        s, *m_ctx, *m_taskGraph, *m_asyncUploader,
        m_cfg.quality.tier, texLimits,
        m_sceneTextureCache, h, uploadJobs, std::move(admission.textureInputs),
        &domainArrayPlan);

    // Each upload retains its exact release range for graphics acquisition.
    std::vector<BufferAcquire> bufferAcquires;

    // 2. Candidate mesh resources (async VBO/IBO uploads)
    scene_adopt::prepareCandidateMeshes(
        s, *m_ctx, *m_taskGraph, *m_asyncUploader, h, uploadJobs, allowRigid32Vertices, &bufferAcquires);

    // 3. Candidate CPU replay + spatially zoned static opaque batching
    scene_adopt::buildObjectsAndStaticBatches(
        s, *m_ctx, *m_taskGraph, *m_asyncUploader,
        m_cfg.quality.refractionEnabled, m_cfg.maxCullingDrawsPerFrame,
        h, uploadJobs, allowAffine64Instances, &domainArrayPlan, &bufferAcquires);

    h.lights             = s.lights;
    h.atmosphere         = s.atmosphere;
    h.atmosphereAuthored = s.atmosphereAuthored;

    // 4. Quiesce preparation workers and flush the transfer batch
    scene_adopt::quiesceAndDrainUploads(
        *m_taskGraph, uploadGuard, embeddedSourcesGuard, uploadJobs);

    // 5. Finalize adopted textures (alias resolution + sampling/content facts)
    scene_adopt::finalizeAdoptedTextures(texState, h);

    // 6. Build cross-family queue acquire records before committing materials
    auto candidateAcquires = scene_adopt::buildCrossQueueAcquires(
        s, *m_ctx, texState.textureUploaded, h, std::move(bufferAcquires));

    // 7. Publish complete materials exactly once with final texture dependencies
    scene_adopt::publishAdoptedMaterials(
        s, materials(), h,
        texState.textureNormalEncodings
            ? std::span<const scene::TextureNormalEncoding>(*texState.textureNormalEncodings)
            : std::span<const scene::TextureNormalEncoding>{},
        &domainArrayPlan);

    // 8. Reserve skinning palette storage, publish weak texture cache entries,
    //    and atomically publish queue ownership handoffs.
    scene_adopt::commitSkinningAndTransferAcquires(
        s, m_jointArena.get(), m_sceneTextureCache,
        texState.textureCacheKeys, texState.textureUploaded,
        std::move(candidateAcquires), m_transferAcquires, h);

    return h;
}

} // namespace mgfx
