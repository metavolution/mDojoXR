// mgfx/src/Drawable.cpp
#include "mgfx/Drawable.h"
#include "mgfx/Engine.h"
#include "mgfx/FrameViewProjection.h"
#include "mgfx/vk/FrameLoop.h"
#include "MeshPass.h"
#include "TextPass.h"
#include <cstring>
#include <stdexcept>
#include <limits>
#include <utility>

namespace mgfx {

bool Drawable::tryAtomicExternalStreams(const std::function<bool()>& record) {
    return tryAtomicOwnedDraws(record);
}

bool Drawable::tryAtomicOwnedDraws(const std::function<bool()>& record) {
    if (!record || !m_engine->frameLoop().frameActive()) return false;
    DrawSelectionScope selection(m_drawSelectionScope);
    const auto before=m_dq->items().size();
    try {
        if (record()) {selection.close(true);return true;}
    } catch (...) {
        m_dq->rollbackItems(before);
        throw;
    }
    m_dq->rollbackItems(before);
    return false;
}

bool Drawable::tryOwnedAlternatives(const std::function<bool()>& fallback,
    const std::function<bool()>& candidate,bool& candidateSelected) {
    candidateSelected=false;
    if(!fallback || !candidate || !m_engine->frameLoop().frameActive())return false;
    const auto begin=m_dq->m_items.size();
    DrawSelectionScope fallbackSelection(m_drawSelectionScope);
    try {
        if(!fallback()){m_dq->rollbackItems(begin);return false;}
        const auto split=m_dq->m_items.size();
        fallbackSelection.close(true);
        DrawSelectionScope candidateSelection(m_drawSelectionScope);
        if(!candidate()){m_dq->rollbackItems(split);return true;}
        fallbackSelection.reject();
        m_dq->eraseItems(begin,split);
        candidateSelection.close(true);
        candidateSelected=true;return true;
    } catch(...) {fallbackSelection.reject();m_dq->rollbackItems(begin);throw;}
}

DrawSelection Drawable::drawSelection() {
    return m_drawSelectionScope ? m_drawSelectionScope->capture() : DrawSelection{};
}

std::optional<math::vec2> Drawable::projectToScreen(
    const math::vec3& world, std::uint32_t viewSlot) const noexcept {
    if (!m_frameViews || m_frameViews->count > m_frameViews->views.size()
        || viewSlot >= m_frameViews->count || viewSlot >= m_frameViews->views.size())
        return {};
    return projectToOutputPixels(m_frameViews->views[viewSlot], world);
}

bool Drawable::prepareMesh(std::shared_ptr<const vk::Mesh> mesh) {
    if (!mesh || !m_engine->frameLoop().frameActive()
        || !mesh->ownsBuffers() || !mesh->hasBuffers() || mesh->chunks().empty()
        || mesh->baseVertex() < 0) return false;
    const auto vertices = mesh->vertexBufferOwner();
    const auto indices = mesh->indexBufferOwner();
    const std::uint64_t vertexEndCount =
        static_cast<std::uint64_t>(mesh->baseVertex()) + mesh->vertexCount();
    const std::uint64_t indexEndCount =
        static_cast<std::uint64_t>(mesh->baseFirstIndex()) + mesh->indexCount();
    if (!vertices || !indices || !vertices->belongsTo(m_engine->context())
        || !indices->belongsTo(m_engine->context())
        || static_cast<VkDeviceSize>(vertexEndCount) * mesh->vertexStride() > vertices->size()
        || static_cast<VkDeviceSize>(indexEndCount) * sizeof(std::uint32_t) > indices->size()
        || vertices->size() > std::numeric_limits<std::uint64_t>::max() - indices->size()) return false;
    return m_engine->retainFramePayloadResources(mesh, vertices->size() + indices->size());
}

bool Drawable::prepareStream(const RenderBufferView& view,
                             std::shared_ptr<const vk::Mesh> mesh) {
    if (!view.validFor(*m_engine) || (mesh && !prepareMesh(std::move(mesh)))) return false;
    return view.retainAndDeclare(*m_engine);
}

bool Drawable::tryDrawMesh(
    std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
    const math::mat4& model, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    bool hasSkinning, const math::vec4& extraData, TemporalObjectId temporalObject) {
    if (!mesh || mesh->vertexFormat()!=vk::MeshVertexFormat::Canonical || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || !prepareMesh(mesh)) return false;
    m_dq->draw(*mesh, material, model, baseColorTint, renderMode, featureFlags,
        doubleSided, hasSkinning, extraData, temporalObject);
    return true;
}

bool Drawable::tryDrawTranslucentMesh(
    std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
    const math::mat4& model, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    bool hasSkinning, const math::vec4& extraData, TemporalObjectId temporalObject) {
    if (!mesh || mesh->vertexFormat()!=vk::MeshVertexFormat::Canonical || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || !prepareMesh(mesh)) return false;
    m_dq->drawTranslucent(*mesh, material, model, baseColorTint, renderMode, featureFlags,
        doubleSided, hasSkinning, extraData, temporalObject);
    return true;
}

bool Drawable::tryDrawInstanceStream(
    std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
    const RenderBufferView& instances, std::uint32_t firstInstance,
    std::uint32_t instanceCount, const math::mat4& groupModel,
    const math::vec4& baseColorTint, pbr::RenderMode renderMode,
    std::uint32_t featureFlags, bool doubleSided, const math::vec4& extraData,std::uint8_t viewMask) {
    const bool compact = instances.role() == RenderBufferRole::CompactInstances;
    if (!mesh || mesh->vertexFormat()!=vk::MeshVertexFormat::Canonical || (!compact && instances.role() != RenderBufferRole::Instances)
        || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || !viewMask || (viewMask & ~kDrawViewAll) || !instanceCount || firstInstance > instances.elementCount()
        || instanceCount > instances.elementCount() - firstInstance
        || !prepareStream(instances, mesh)) return false;
    const VkDeviceSize offset = static_cast<VkDeviceSize>(firstInstance)
        * RenderBufferView::elementSize(instances.role());
    if (compact)
        m_dq->drawExternalCompactInstanced(*mesh, material, instances.buffer_, offset,
            instanceCount, groupModel, baseColorTint, renderMode, featureFlags,
            doubleSided, false, extraData,viewMask);
    else
        m_dq->drawExternalInstanced(*mesh, material, instances.buffer_, offset,
            instanceCount, groupModel, baseColorTint, renderMode, featureFlags,
            doubleSided, false, extraData,viewMask);
    return true;
}

bool Drawable::tryDrawTemporalInstances(
    const std::shared_ptr<const vk::Mesh>& mesh, MaterialHandle material,
    std::span<const vk::InstanceData> instances, std::span<const TemporalObjectId> identities,
    const math::mat4& groupModel, const math::vec4& tint, bool doubleSided) {
    if (!mesh || !m_dq->canDrawTemporalInstances(*mesh, material, instances, identities, groupModel, tint)
        || !prepareMesh(mesh)) return false;
    return m_dq->drawTemporalInstances(*mesh, material, instances, identities, groupModel, tint, doubleSided);
}

bool Drawable::tryDrawVertexStream(
    std::shared_ptr<const vk::Mesh> topology, MaterialHandle material,
    const RenderBufferView& vertices, const math::mat4& groupModel,
    const math::vec4& baseColorTint, pbr::RenderMode renderMode,
    std::uint32_t featureFlags, bool doubleSided, const math::vec4& extraData) {
    if (!topology || vertices.role() != RenderBufferRole::Vertices || topology->vertexFormat()!=vk::MeshVertexFormat::Canonical
        || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || topology->vertexCount() > vertices.elementCount()
        || !prepareStream(vertices, topology)) return false;
    m_dq->drawExternalVertexStream(*topology, material, vertices.buffer_, 0U,
        groupModel, baseColorTint, renderMode, featureFlags, doubleSided, extraData);
    return true;
}

bool Drawable::tryDrawVertexIndirect(
    MaterialHandle material, const RenderBufferView& vertices,
    const RenderBufferView& command, const math::BoundingSphere& bounds,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    const math::vec4& extraData) {
    if (vertices.role() != RenderBufferRole::Vertices
        || command.role() != RenderBufferRole::DrawIndirect || command.elementCount() < 1U
        || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || !vertices.validFor(*m_engine) || !command.validFor(*m_engine)
        || !prepareStream(vertices) || !prepareStream(command)) return false;
    m_dq->drawExternalVertexIndirect(material, vertices.buffer_, 0U, command.buffer_,
        0U, bounds, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, extraData);
    return true;
}

bool Drawable::tryDrawTranslucentVertexStream(
    std::shared_ptr<const vk::Mesh> topology, MaterialHandle material,
    const RenderBufferView& vertices, const math::mat4& groupModel,
    const math::vec4& baseColorTint, pbr::RenderMode renderMode,
    std::uint32_t featureFlags, bool doubleSided, const math::vec4& extraData) {
    if (!topology || (vertices.role() != RenderBufferRole::Vertices && vertices.role()!=RenderBufferRole::WaterVertices)
        || (vertices.role()==RenderBufferRole::WaterVertices)!=(topology->vertexFormat()==vk::MeshVertexFormat::Water)
        || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || topology->vertexCount() > vertices.elementCount()
        || !prepareStream(vertices, topology)) return false;
    return m_dq->drawExternalTranslucentVertexStream(*topology, material, vertices.buffer_, 0U,
        groupModel, baseColorTint, renderMode, featureFlags, doubleSided, extraData);
}

bool Drawable::tryDrawTranslucentVertexIndirect(
    MaterialHandle material, const RenderBufferView& vertices,
    const RenderBufferView& command, const math::BoundingSphere& bounds,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    const math::vec4& extraData) {
    if (vertices.role() != RenderBufferRole::Vertices
        || command.role() != RenderBufferRole::DrawIndirect || command.elementCount() < 1U
        || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || !vertices.validFor(*m_engine) || !command.validFor(*m_engine)
        || !prepareStream(vertices) || !prepareStream(command)) return false;
    return m_dq->drawExternalTranslucentVertexIndirect(material, vertices.buffer_, 0U,
        command.buffer_, 0U, bounds, groupModel, baseColorTint, renderMode,
        featureFlags, doubleSided, extraData);
}

bool Drawable::tryDrawIndexedIndirect(
    const vk::Mesh& mesh, MaterialHandle material,
    const RenderBufferView& instances, std::uint32_t firstInstance,
    std::uint32_t instanceCapacity,
    const RenderBufferView& commands, std::uint32_t firstCommand,
    std::uint32_t drawCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    const math::vec4& extraData) {
    return tryDrawIndexedIndirectImpl(mesh, material, instances, firstInstance,
        instanceCapacity, commands, firstCommand, drawCount, groupModel,
        baseColorTint, renderMode, featureFlags, doubleSided, extraData, {});
}

bool Drawable::tryDrawIndexedIndirect(
    std::shared_ptr<const vk::Mesh> mesh, MaterialHandle material,
    const RenderBufferView& instances, std::uint32_t firstInstance,
    std::uint32_t instanceCapacity,
    const RenderBufferView& commands, std::uint32_t firstCommand,
    std::uint32_t drawCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    const math::vec4& extraData) {
    if (!mesh) return false;
    const auto& geometry = *mesh;
    return tryDrawIndexedIndirectImpl(geometry, material, instances, firstInstance,
        instanceCapacity, commands, firstCommand, drawCount, groupModel,
        baseColorTint, renderMode, featureFlags, doubleSided, extraData, std::move(mesh));
}

bool Drawable::tryDrawIndexedIndirectImpl(
    const vk::Mesh& mesh, MaterialHandle material,
    const RenderBufferView& instances, std::uint32_t firstInstance,
    std::uint32_t instanceCapacity,
    const RenderBufferView& commands, std::uint32_t firstCommand,
    std::uint32_t drawCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    const math::vec4& extraData, std::shared_ptr<const vk::Mesh> meshOwner) {
    const bool compact = instances.role() == RenderBufferRole::CompactInstances;
    // This instanced path selects the canonical vertex ABI, including shadows.
    // Water vertices require the separate translucent vertex-stream path.
    if (mesh.vertexFormat() != vk::MeshVertexFormat::Canonical
        || !mesh.hasBuffers() || mesh.chunks().empty()
        || (!compact && instances.role() != RenderBufferRole::Instances)
        || commands.role() != RenderBufferRole::DrawIndexedIndirect
        || !m_engine->materials() || !m_engine->materials()->isLive(material)
        || !instanceCapacity || !drawCount
        || firstInstance > instances.elementCount()
        || instanceCapacity > instances.elementCount() - firstInstance
        || firstCommand > commands.elementCount()
        || drawCount > commands.elementCount() - firstCommand
        || !instances.validFor(*m_engine) || !commands.validFor(*m_engine)) return false;

    const VkDeviceSize indirectOffset = static_cast<VkDeviceSize>(firstCommand)
        * sizeof(VkDrawIndexedIndirectCommand);
    if (!m_dq->canDrawIndexedIndirect(indirectOffset, drawCount,
            sizeof(VkDrawIndexedIndirectCommand))) return false;

    // Preflight both views before acquiring any lease. Resource-budget failure
    // can still retain earlier preparations, as for other composite draws.
    if (!prepareStream(instances, std::move(meshOwner)) || !prepareStream(commands))
        return false;
    const VkDeviceSize instanceOffset = static_cast<VkDeviceSize>(firstInstance)
        * RenderBufferView::elementSize(instances.role());
    m_dq->drawExternalIndexedIndirect(
        mesh, material,
        commands.buffer_, indirectOffset, drawCount, sizeof(VkDrawIndexedIndirectCommand),
        instances.buffer_, instanceOffset,
        groupModel, baseColorTint, renderMode, featureFlags,
        doubleSided, false, extraData, compact);
    return true;
}

// ─── Drawable ─────────────────────────────────────────────────────────────
// Each call records typed CPU intent into DrawQueue.  DrawQueue is the one
// boundary that translates that intent into the compact shader ABI; callers do
// not manipulate feature bits or payload lanes directly.
void Drawable::drawStaticScene(scene::StaticSceneDrawCache& cache,
                               const math::mat4& placement,
                               const math::vec4& baseColorTint,
                               float emissiveScale) {
    m_dq->drawStaticScene(cache, placement, baseColorTint, emissiveScale);
}

void Drawable::draw(const vk::Mesh& mesh,
                    MaterialHandle material,
                    const math::mat4& model,
                    const math::vec4& baseColorTint,
                    const DrawOptions& options) {
    m_dq->draw(mesh, material, model, baseColorTint, options);
}

void Drawable::draw(const vk::Mesh& mesh,
                     MaterialHandle  material,
                     const math::mat4& model,
                     const math::vec4& baseColorTint,
                     pbr::RenderMode   renderMode,
                     std::uint32_t     featureFlags,
                     bool              doubleSided,
                     bool              hasSkinning,
                     const math::vec4& extraData,
                     TemporalObjectId temporalObject) {
    m_dq->draw(mesh, material, model, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData, temporalObject);
}

void Drawable::drawRigid(const vk::Mesh& mesh,
                         MaterialHandle material,
                         const math::mat4& model,
                         TemporalObjectId temporalObject,
                         const math::vec4& baseColorTint,
                         pbr::RenderMode renderMode,
                         std::uint32_t featureFlags,
                         bool doubleSided,
                         const math::vec4& extraData) {
    draw(mesh, material, model, baseColorTint, renderMode, featureFlags,
         doubleSided, false, extraData, temporalObject);
}

void Drawable::drawCompactInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::CompactInstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    m_dq->drawCompactInstanced(
        mesh, material, instances, groupModel, baseColorTint, options);
}

void Drawable::drawCompactInstanced(const vk::Mesh& mesh, MaterialHandle material, std::span<const vk::CompactInstanceData> instances, const math::mat4& groupModel, const math::vec4& baseColorTint, pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided, bool hasSkinning, const math::vec4& extraData) {
    m_dq->drawCompactInstanced(mesh, material, instances, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData);
}

void Drawable::drawInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::InstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    m_dq->drawInstanced(
        mesh, material, instances, groupModel, baseColorTint, options, precomputedBounds);
}

void Drawable::drawInstanced(const vk::Mesh& mesh,
                              MaterialHandle  material,
                              std::span<const vk::InstanceData> instances,
                              const math::mat4& groupModel,
                              const math::vec4& baseColorTint,
                              pbr::RenderMode   renderMode,
                              std::uint32_t     featureFlags,
                              bool              doubleSided,
                              bool              hasSkinning,
                              const math::vec4& extraData) {
    m_dq->drawInstanced(mesh, material, instances, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData);
}

void Drawable::drawOpaqueInstanceBatch(std::span<const DrawQueue::OpaqueInstanceGroup> groups) {
    m_dq->drawOpaqueInstanceBatch(groups);
}

std::span<vk::InstanceData> Drawable::drawInstancedDirect(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::size_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    return m_dq->drawInstancedDirect(
        mesh, material, instanceCount, groupModel, baseColorTint, options, precomputedBounds);
}

std::span<vk::InstanceData> Drawable::drawInstancedDirect(
                               const vk::Mesh& mesh,
                               MaterialHandle  material,
                               std::size_t     instanceCount,
                               const math::mat4& groupModel,
                               const math::vec4& baseColorTint,
                               pbr::RenderMode   renderMode,
                               std::uint32_t     featureFlags,
                               bool              doubleSided,
                               bool              hasSkinning,
                               const math::vec4& extraData,
                               std::optional<math::BoundingSphere> groupBounds) {
    return m_dq->drawInstancedDirect(mesh, material, instanceCount, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData, groupBounds);
}

std::span<vk::CompactInstanceData> Drawable::drawCompactInstancedDirect(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::size_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    return m_dq->drawCompactInstancedDirect(
        mesh, material, instanceCount, groupModel, baseColorTint, options, precomputedBounds);
}

void Drawable::drawTranslucent(
    const vk::Mesh& mesh,
    MaterialHandle material,
    const math::mat4& model,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    m_dq->drawTranslucent(mesh, material, model, baseColorTint, options);
}

void Drawable::drawTranslucent(const vk::Mesh& mesh,
                                MaterialHandle  material,
                                const math::mat4& model,
                                const math::vec4& baseColorTint,
                                pbr::RenderMode   renderMode,
                                std::uint32_t     featureFlags,
                                bool              doubleSided,
                                bool              hasSkinning,
                               const math::vec4& extraData,
                               TemporalObjectId temporalObject) {
    m_dq->drawTranslucent(mesh, material, model, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData, temporalObject);
}

void Drawable::drawTranslucentRigid(const vk::Mesh& mesh,
                                    MaterialHandle material,
                                    const math::mat4& model,
                                    TemporalObjectId temporalObject,
                                    const math::vec4& baseColorTint,
                                    pbr::RenderMode renderMode,
                                    std::uint32_t featureFlags,
                                    bool doubleSided,
                                    const math::vec4& extraData) {
    drawTranslucent(mesh, material, model, baseColorTint, renderMode, featureFlags,
                    doubleSided, false, extraData, temporalObject);
}

void Drawable::drawTranslucentInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::InstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    m_dq->drawTranslucentInstanced(
        mesh, material, instances, groupModel, baseColorTint, options, precomputedBounds);
}

void Drawable::drawTranslucentInstanced(const vk::Mesh& mesh,
                                         MaterialHandle  material,
                                         std::span<const vk::InstanceData> instances,
                                         const math::mat4& groupModel,
                                         const math::vec4& baseColorTint,
                                         pbr::RenderMode   renderMode,
                                         std::uint32_t     featureFlags,
                                         bool              doubleSided,
                                         bool              hasSkinning,
                               const math::vec4& extraData) {
    m_dq->drawTranslucentInstanced(mesh, material, instances, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData);
}

std::span<vk::InstanceData> Drawable::drawTranslucentInstancedDirect(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::size_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    return m_dq->drawTranslucentInstancedDirect(
        mesh, material, instanceCount, groupModel, baseColorTint, options, precomputedBounds);
}

void Drawable::drawText(std::string_view text,
                        math::vec2 anchorPx,
                        float pxSize,
                        const math::vec4& color) {
    if (m_frameViews && m_frameViews->layout == PresentationLayout::XR) return;
    TextPass* textPass = m_textPass ? m_textPass : (m_engine ? m_engine->m_textPass : nullptr);
    if (!textPass) return;
    const VkExtent2D extent = (m_framebufferExtent.width > 0 && m_framebufferExtent.height > 0)
        ? m_framebufferExtent
        : (m_engine ? m_engine->m_currentFbExtent : VkExtent2D{0, 0});
    textPass->emitTextGlyphs(
        m_dq->currentFrame(), text, anchorPx, pxSize, color,
        extent, text_overlay::Scope::OutputGlobal, 0);
}

void Drawable::drawOverlayRect(math::vec2 originPx, math::vec2 sizePx,
                               const math::vec4& color) {
    if (m_frameViews && m_frameViews->layout == PresentationLayout::XR) return;
    TextPass* textPass = m_textPass ? m_textPass : (m_engine ? m_engine->m_textPass : nullptr);
    if (!textPass) return;
    const VkExtent2D extent = (m_framebufferExtent.width > 0 && m_framebufferExtent.height > 0)
        ? m_framebufferExtent
        : (m_engine ? m_engine->m_currentFbExtent : VkExtent2D{0, 0});
    textPass->emitOverlayRect(m_dq->currentFrame(), originPx, sizePx, color, extent);
}

bool Drawable::drawTextForView(std::uint32_t viewSlot, std::string_view text,
                               math::vec2 anchorPx, float pxSize, const math::vec4& color) {
    TextPass* textPass = m_textPass ? m_textPass : (m_engine ? m_engine->m_textPass : nullptr);
    if (!textPass || !m_frameViews || m_frameViews->count > m_frameViews->views.size() ||
        viewSlot >= m_frameViews->count || viewSlot >= m_frameViews->views.size()) return false;
    const auto extent = m_frameViews->views[viewSlot].outputExtent;
    if (!extent.valid()) return false;
    textPass->emitTextGlyphs(m_dq->currentFrame(), text, anchorPx, pxSize, color,
        VkExtent2D{extent.width, extent.height}, text_overlay::Scope::ViewLocal, viewSlot);
    return true;
}

bool Drawable::drawOverlayRectForView(std::uint32_t viewSlot,
                                      math::vec2 originPx,
                                      math::vec2 sizePx,
                                      const math::vec4& color) {
    TextPass* textPass = m_textPass ? m_textPass : (m_engine ? m_engine->m_textPass : nullptr);
    if (!textPass || !m_frameViews || m_frameViews->count > m_frameViews->views.size() ||
        viewSlot >= m_frameViews->count || viewSlot >= m_frameViews->views.size()) return false;
    const auto extent = m_frameViews->views[viewSlot].outputExtent;
    if (!extent.valid()) return false;
    textPass->emitOverlayRect(m_dq->currentFrame(), originPx, sizePx, color,
        VkExtent2D{extent.width, extent.height}, text_overlay::Scope::ViewLocal, viewSlot);
    return true;
}

void Drawable::drawExternalInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    std::uint32_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    m_dq->drawExternalInstanced(
        mesh, material, instanceBuf, instanceOffset, instanceCount,
        groupModel, baseColorTint, options);
}

void Drawable::drawExternalInstanced(const vk::Mesh& mesh, MaterialHandle material,
                                     VkBuffer instanceBuf, VkDeviceSize instanceOffset, std::uint32_t instanceCount,
                                     const math::mat4& groupModel, const math::vec4& baseColorTint,
                                     pbr::RenderMode renderMode, std::uint32_t featureFlags,
                                     bool doubleSided, bool hasSkinning, const math::vec4& extraData) {
    m_dq->drawExternalInstanced(mesh, material, instanceBuf, instanceOffset, instanceCount, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData);
}

void Drawable::drawExternalInstancedBounded(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    std::uint32_t instanceCount,
    const math::BoundingSphere& bounds,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    std::uint32_t firstInstance,
    std::span<const math::BoundingSphere> chunkBounds,
    bool affine64Instances) {
    m_dq->drawExternalInstancedBounded(
        mesh, material, instanceBuf, instanceOffset, instanceCount, bounds,
        groupModel, baseColorTint, options, firstInstance, chunkBounds,
        affine64Instances);
}

void Drawable::drawExternalInstancedTranslated(
    const vk::Mesh& mesh,MaterialHandle material,
    VkBuffer instanceBuf,VkDeviceSize instanceOffset,
    const math::BoundingSphere& restBounds,math::vec2 offset,float maxOffsetMetres,
    const math::mat4& worldFromContent,const math::vec4& baseColorTint,
    const DrawOptions& options,std::uint32_t firstInstance) {
    m_dq->drawExternalInstancedTranslated(mesh,material,instanceBuf,instanceOffset,
        restBounds,offset,maxOffsetMetres,worldFromContent,baseColorTint,options,firstInstance);
}

void Drawable::drawExternalInstancedRadial(
    const vk::Mesh& mesh,MaterialHandle material,
    VkBuffer instanceBuf,VkDeviceSize instanceOffset,
    const math::BoundingSphere& restBounds,math::vec2 center,
    float factor,float minScale,float maxScale,const math::mat4& worldFromContent,
    const math::vec4& baseColorTint,const DrawOptions& options,std::uint32_t firstInstance) {
    m_dq->drawExternalInstancedRadial(mesh,material,instanceBuf,instanceOffset,
        restBounds,center,factor,minScale,maxScale,worldFromContent,baseColorTint,options,firstInstance);
}

void Drawable::drawExternalCompactInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    std::uint32_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    m_dq->drawExternalCompactInstanced(
        mesh, material, instanceBuf, instanceOffset, instanceCount,
        groupModel, baseColorTint, options);
}

void Drawable::drawExternalCompactInstanced(const vk::Mesh& mesh, MaterialHandle material,
                                     VkBuffer instanceBuf, VkDeviceSize instanceOffset, std::uint32_t instanceCount,
                                     const math::mat4& groupModel, const math::vec4& baseColorTint,
                                     pbr::RenderMode renderMode, std::uint32_t featureFlags,
                                     bool doubleSided, bool hasSkinning, const math::vec4& extraData) {
    m_dq->drawExternalCompactInstanced(mesh, material, instanceBuf, instanceOffset, instanceCount, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData);
}

void Drawable::drawExternalVertexStream(
    const vk::Mesh& topologyMesh, MaterialHandle material,
    VkBuffer vertexBuf, VkDeviceSize vertexOffset,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, const math::vec4& extraData) {
    m_dq->drawExternalVertexStream(topologyMesh, material, vertexBuf, vertexOffset,
        groupModel, baseColorTint, renderMode, featureFlags, doubleSided, extraData);
}

void Drawable::drawExternalVertexIndirect(
    MaterialHandle material, VkBuffer vertexBuf, VkDeviceSize vertexOffset,
    VkBuffer indirectBuf, VkDeviceSize indirectOffset,
    const math::BoundingSphere& bounds,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, const math::vec4& extraData) {
    m_dq->drawExternalVertexIndirect(material, vertexBuf, vertexOffset,
        indirectBuf, indirectOffset, bounds, groupModel, baseColorTint,
        renderMode, featureFlags, doubleSided, extraData);
}

void Drawable::drawExternalIndexedIndirect(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer indirectBuf,
    VkDeviceSize indirectOffset,
    std::uint32_t drawCount,
    std::uint32_t stride,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    m_dq->drawExternalIndexedIndirect(
        mesh, material, indirectBuf, indirectOffset, drawCount, stride,
        instanceBuf, instanceOffset, groupModel, baseColorTint, options);
}

void Drawable::drawExternalIndexedIndirect(const vk::Mesh& mesh, MaterialHandle material,
                                     VkBuffer indirectBuf, VkDeviceSize indirectOffset, std::uint32_t drawCount, std::uint32_t stride,
                                     VkBuffer instanceBuf, VkDeviceSize instanceOffset,
                                     const math::mat4& groupModel, const math::vec4& baseColorTint,
                                     pbr::RenderMode renderMode, std::uint32_t featureFlags,
                                     bool doubleSided, bool hasSkinning, const math::vec4& extraData,
                                     bool isCompact) {
    m_dq->drawExternalIndexedIndirect(mesh, material, indirectBuf, indirectOffset, drawCount, stride, instanceBuf, instanceOffset, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData, isCompact);
}

} // namespace mgfx
